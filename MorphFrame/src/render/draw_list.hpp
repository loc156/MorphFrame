#pragma once

// ===========================================================================
// draw_list.hpp —— 一帧的绘制指令表（引擎内部唯一的美术接口）
// ===========================================================================
//
// 三条设计约定，以后别破：
//
//  1. 这里只允许 std:: 类型，**不 include 任何 Windows / D2D 头**。
//     渲染后端可以是 D2D、软件光栅、D3D11；指令表本身不关心谁来画。
//     这是「渲染层可替换」的全部前提。
//
//  2. 每条指令**自带自己的变换矩阵**（build 时把变换栈烘焙进去）。
//     于是渲染端不用维护状态栈，将来还能把指令按区间切给多线程。
//
//  3. 所有形状统一用「包围盒 + 变换」表达：矩形、圆角矩形、椭圆都取 rect，
//     椭圆是 rect 的内切椭圆。要旋转就压变换，不改形状。
//
// 坐标系：左上角原点、y 向下（和屏幕一致）。单位是「像素」还是「世界单位」
// 由压进来的变换决定 —— 指令表自己不知道。
// ===========================================================================

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace mf {

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;
};

struct Rect {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;

    float right() const { return x + w; }
    float bottom() const { return y + h; }
    float cx() const { return x + w * 0.5f; }
    float cy() const { return y + h * 0.5f; }
};

// 颜色一律是 **sRGB、非预乘、0..1**。预乘只在渲染后端内部出现（见 renderer）。
struct Color {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;

    // 0xC0392B 这种写法比 (0.75, 0.22, 0.17) 好读，也不容易抄错。
    static Color rgb(std::uint32_t hex, float alpha = 1.0f) {
        return Color{static_cast<float>((hex >> 16) & 0xFFu) / 255.0f,
                     static_cast<float>((hex >> 8) & 0xFFu) / 255.0f,
                     static_cast<float>(hex & 0xFFu) / 255.0f, alpha};
    }
    static Color gray(float v, float alpha = 1.0f) { return Color{v, v, v, alpha}; }

    Color fade(float alpha) const { return Color{r, g, b, alpha}; }
};

// 2x3 仿射矩阵，行向量约定，字段与 D2D1_MATRIX_3X2_F 一一对应：
//   x' = x*m11 + y*m21 + dx
//   y' = x*m12 + y*m22 + dy
// 故意和 D2D 对齐，后端转过去就是 memcpy，不会因为转置把画面翻反。
struct Mat3x2 {
    float m11 = 1.0f, m12 = 0.0f;
    float m21 = 0.0f, m22 = 1.0f;
    float dx = 0.0f, dy = 0.0f;

    static Mat3x2 identity() { return Mat3x2{}; }

    static Mat3x2 translate(Vec2 t) {
        Mat3x2 m;
        m.dx = t.x;
        m.dy = t.y;
        return m;
    }

    static Mat3x2 scale(float sx, float sy, Vec2 pivot = Vec2{}) {
        Mat3x2 m;
        m.m11 = sx;
        m.m22 = sy;
        m.dx = pivot.x - pivot.x * sx;
        m.dy = pivot.y - pivot.y * sy;
        return m;
    }

    static Mat3x2 rotate(float radians, Vec2 pivot = Vec2{}) {
        const float c = std::cos(radians);
        const float s = std::sin(radians);
        Mat3x2 m;
        m.m11 = c;
        m.m12 = s;
        m.m21 = -s;
        m.m22 = c;
        m.dx = pivot.x - (c * pivot.x - s * pivot.y);
        m.dy = pivot.y - (s * pivot.x + c * pivot.y);
        return m;
    }

    // A * B = 「先做 A 再做 B」（行向量，所以顺序是从左往右读）。
    Mat3x2 operator*(const Mat3x2& o) const {
        Mat3x2 r;
        r.m11 = m11 * o.m11 + m12 * o.m21;
        r.m12 = m11 * o.m12 + m12 * o.m22;
        r.m21 = m21 * o.m11 + m22 * o.m21;
        r.m22 = m21 * o.m12 + m22 * o.m22;
        r.dx = dx * o.m11 + dy * o.m21 + o.dx;
        r.dy = dx * o.m12 + dy * o.m22 + o.dy;
        return r;
    }

    Vec2 apply(Vec2 p) const {
        return Vec2{p.x * m11 + p.y * m21 + dx, p.x * m12 + p.y * m22 + dy};
    }
};

// v1 的裁剪区域（§10）：载体是**有形状的节点**的自身轮廓（含圆角，**不含描边**，§A3）。
// 形状存在**局部坐标**里，`xform` 是它的世界变换 —— 后端把它当 `maskTransform` 用，
// 于是旋转过的圆角矩形也能裁得准（轴对齐矩形裁剪做不到这一点）。
struct ClipShape {
    enum class Kind : std::uint8_t { Rect, Ellipse, Path };
    Kind kind = Kind::Rect;
    Rect box{};                // Rect / Ellipse
    float radius = 0.0f;       // Rect 的圆角
    std::vector<Vec2> points;  // Path
    bool closed = false;       // Path
    Mat3x2 xform{};
};
enum class CmdKind : std::uint8_t {
    Rect,
    RoundRect,
    Ellipse,
    Line,
    // v1 的 `path`：一条折线/多边形。**平滑与虚线已经在求值层做完了**，
    // 到这里就只剩"把这些点连起来"—— 这样后端的语义面最小，也不会两处各实现一遍。
    Path,
    Text,
    Radial,
    Grain,
    // 裁剪：push/pop 之间画的指令只落在矩形里。
    // 以前面板靠「后面那块盖住前面溢出的字」，自由布局之后面板右边可能什么都没有，
    // 溢出的字就会直接画到邻居家 —— 所以裁剪必须是渲染端的能力，不能靠遮挡。
    ClipPush,
    ClipPop
};

struct Cmd {
    CmdKind kind = CmdKind::Rect;
    Mat3x2 xform{};  // 已烘焙：这条指令在世界里的最终位置

    Rect box{};      // Rect / RoundRect / Ellipse(内切) / Text 的包围盒
    Vec2 p0{};       // Line
    Vec2 p1{};       // Line
    float radius = 0.0f;  // RoundRect

    bool hasFill = false;
    Color fill{};
    Color color2{};  // 渐变的第二个停靠色（Radial 用）
    bool hasStroke = false;
    Color stroke{};
    float strokeWidth = 1.0f;

    // v1 的 `path`：局部坐标里的折线。closed = 闭合（非零环绕填充，§9.4）。
    std::vector<Vec2> points;
    bool closed = false;
    // 描边端头 / 连接（§A3）：0 butt / 1 round / 2 square；0 miter / 1 round / 2 bevel。
    int cap = 0;
    int join = 0;

    // v1 的**填充渐变**（§A2）：0 = 纯色 `fill`；1 = linear（`p0` → `p1`）；2 = radial（`p0` 圆心 + `radius`）。
    // 渐变只作用于填充，描边永远纯色（A2）。`brushXform` 把「brush 空间」映射到局部空间 ——
    // `gradientUnits = object` 时它就是 bbox 的映射，于是**非方盒把圆拉成椭圆**（A2 的期望行为）。
    int fillGradient = 0;
    Mat3x2 brushXform{};

    // v1 的 `stack.blur`（附录 D·D2）：这条指令要套的高斯模糊半径（屏幕像素，0 = 不模糊）。
    // 实现方式是"画进命令列表 → GaussianBlur → 合成回来"，所以只有设备上下文后端认它。
    float blur = 0.0f;

    // v1 的裁剪（§10）：这条指令落在哪些裁剪区域里（索引指向 DrawList::clips()）。
    // 用列表而不是单个 id，是因为 clip 可以嵌套（父节点裁、子节点再裁）。
    std::vector<int> clipIds;

    // Text：UTF-8 进，后端转 UTF-16。中文要能直接写在场景里。
    std::string text;
    float fontSize = 16.0f;
    // v1 的 `type.lineHeight`：行距 = 字号 × 这个倍数。0 = 用字体自然行高（历史行为）。
    // §B2·3 要求行距恒为 `字号 × lineHeight`（这样第 k 行的 y 可以手算），
    // 而 D2D 默认是"字体自然行高"，所以必须显式设成 uniform 行距。
    float lineHeight = 0.0f;
    int align = 0;   // 0=左 1=中 2=右
    int valign = 0;  // 0=上 1=中 2=下
    std::string family = "Segoe UI";

    // Text 的锚点：决定「box 的哪个点」落在节点位置上（0=左/上 1=中 2=右/下）。
    // 默认 (0,0) = 左上角对齐，和以前一样。
    int anchorX = 0;
    int anchorY = 0;
    // 为真时 box 的宽高由后端按**实测文字尺寸**填（场景里省略 size 就是这种情况）。
    // 有了它，标签才能「贴在某个点的左边 / 右边」而不用猜文字有多宽。
    bool autoSize = false;
    bool italic = false;  // 数学变量用斜体（公式排版用）
    // 为真时**不折行**：文字超出盒子就溢出（由裁剪挡住），不往下折。
    // 场景的 `size` 是「排版盒」，折行是它的语义；界面文字反过来 —— 面板一窄就折行，
    // 折出来的那半行画在下一行上，看着像「两行字叠在一起」。
    bool noWrap = false;

    // v1 的 `type.lines`（§B2·8）：`text` 仍然是全文（排版位置按全文算），
    // 但只画前 N 行。`textClip` 是**局部坐标**的裁剪矩形（行顶到第 N 行行底），
    // 后端用 layer 蒙版裁掉后面的行 —— 不能把文字串截短，否则 valign 会把
    // 剩下的行重新居中/贴底（§B2·8："下面的行不跳"）。
    bool hasTextClip = false;
    Rect textClip{};
};

// canvas（场景坐标系，`global.canvas`）→ 输出像素的相机：等比缩放 + 居中，
// 留出来的边由调用方用主题底色填。`--size` 换输出分辨率时用它，播放器窗口也用它，
// 这样"预览"和"出图"不会一个裁、一个缩。
// 1:1 时 `identity()` 为真 —— 默认路径必须和以前逐字节一样，所以恒等时调用方直接跳过。
struct CanvasCamera {
    Mat3x2 xform{};
    float scale = 1.0f;
    bool identity() const { return scale == 1.0f; }
};

inline CanvasCamera cameraForCanvas(double canvasW, double canvasH, int targetW, int targetH) {
    CanvasCamera cam;
    if (!(canvasW > 0.0) || !(canvasH > 0.0) || targetW <= 0 || targetH <= 0) return cam;
    // 不用 std::min：这个头会被 include 进定义了 windows.h 的 TU，min/max 是宏。
    const double sx = static_cast<double>(targetW) / canvasW;
    const double sy = static_cast<double>(targetH) / canvasH;
    const double s = (sx < sy) ? sx : sy;
    if (!(s > 0.0) || std::fabs(s - 1.0) < 1e-9) return cam;
    cam.scale = static_cast<float>(s);
    const double dx = (static_cast<double>(targetW) - canvasW * s) * 0.5;
    const double dy = (static_cast<double>(targetH) - canvasH * s) * 0.5;
    cam.xform = Mat3x2::scale(cam.scale, cam.scale) *
                Mat3x2::translate(Vec2{static_cast<float>(dx), static_cast<float>(dy)});
    return cam;
}

// 立即模式的绘制列表：脚本（或 C++ 场景代码）每帧从空表开始往里塞指令。
class DrawList {
public:
    // 裁剪一团绘制：`box` 用当前坐标系（和别的指令一样，push 时就烘焙好变换）
    void pushClip(Rect box) {
        Cmd c;
        c.kind = CmdKind::ClipPush;
        c.xform = top();
        c.box = box;
        cmds_.push_back(std::move(c));
    }
    void popClip() {
        Cmd c;
        c.kind = CmdKind::ClipPop;
        c.xform = top();
        cmds_.push_back(std::move(c));
    }

    void clear() {
        cmds_.clear();
        clips_.clear();
        xform_.clear();
        xform_.push_back(Mat3x2::identity());
    }

    const std::vector<Cmd>& cmds() const { return cmds_; }
    bool empty() const { return cmds_.empty(); }

    // 把另一张表的指令接在后面（两边都在设备像素空间）。
    // 用途：离屏合成 —— 场景 + 编辑器界面 / HUD 拼成一帧（`--editor-shot` 就是这么出图的）。
    void append(const DrawList& other) {
        cmds_.insert(cmds_.end(), other.cmds_.begin(), other.cmds_.end());
    }

    // 把整张表平移。用途：编辑器把「按视口尺寸算好的场景」搬进预览矩形，
    // 免得场景被左右面板盖住（相机只会等比缩放居中，没有偏移参数）。
    //
    // **乘在右边**（`xform * t`）：`Mat3x2` 的约定是「先左后右」，平移要在指令自己的
    // 变换**之后**做，偏移量才是**屏幕像素**。写成 `t * xform` 时偏移会被相机缩放掉
    // （0.3 倍的相机把 272px 变成 82px），症状是「画面没落在预览框里，被文本面板盖住」。
    void translateAll(float dx, float dy) {
        const Mat3x2 t = Mat3x2::translate(Vec2{dx, dy});
        for (Cmd& c : cmds_) c.xform = c.xform * t;
    }

    // 套相机（场景 canvas 与输出分辨率不同时用，例如 `--size 1280x720`）。
    // 相机右乘（`xform * camera`）：指令自己的变换先做、相机后做，和 translateAll 一个道理。
    // 裁剪形状的变换也要跟着搬，否则「旋转过的圆角矩形」会裁错地方。
    // `blur` 的单位是**输出像素**，所以半径按相机的等比比例一起缩。
    void applyCamera(const CanvasCamera& camera) {
        if (camera.identity()) return;
        for (Cmd& c : cmds_) {
            c.xform = c.xform * camera.xform;
            c.blur *= camera.scale;
        }
        for (ClipShape& clip : clips_) clip.xform = clip.xform * camera.xform;
    }

    void pushTransform(const Mat3x2& m) { xform_.push_back(top() * m); }
    void popTransform() {
        if (xform_.size() > 1) xform_.pop_back();
    }

    void rect(Rect box, Color fill) {
        Cmd c;
        c.kind = CmdKind::Rect;
        c.xform = top();
        c.box = box;
        c.hasFill = true;
        c.fill = fill;
        cmds_.push_back(std::move(c));
    }

    void rectOutline(Rect box, float width, Color stroke) {
        Cmd c;
        c.kind = CmdKind::Rect;
        c.xform = top();
        c.box = box;
        c.hasStroke = true;
        c.stroke = stroke;
        c.strokeWidth = width;
        cmds_.push_back(std::move(c));
    }

    void roundRect(Rect box, float radius, Color fill) {
        Cmd c;
        c.kind = CmdKind::RoundRect;
        c.xform = top();
        c.box = box;
        c.radius = radius;
        c.hasFill = true;
        c.fill = fill;
        cmds_.push_back(std::move(c));
    }

    void ellipse(Rect box, Color fill) {
        Cmd c;
        c.kind = CmdKind::Ellipse;
        c.xform = top();
        c.box = box;
        c.hasFill = true;
        c.fill = fill;
        cmds_.push_back(std::move(c));
    }

    void ellipseOutline(Rect box, float width, Color stroke) {
        Cmd c;
        c.kind = CmdKind::Ellipse;
        c.xform = top();
        c.box = box;
        c.hasStroke = true;
        c.stroke = stroke;
        c.strokeWidth = width;
        cmds_.push_back(std::move(c));
    }

    // 径向渐变填充：中心 inner 色 → radius 处 outer 色，之外保持 outer。
    void radial(Rect box, Vec2 center, float radius, Color inner, Color outer) {
        Cmd c;
        c.kind = CmdKind::Radial;
        c.xform = top();
        c.box = box;
        c.p0 = center;
        c.radius = radius;
        c.hasFill = true;
        c.fill = inner;
        c.color2 = outer;
        cmds_.push_back(std::move(c));
    }

    // 平铺噪点（纸纹/胶片颗粒）。light / dark 是两种斑点色，light.a 是整体不透明度。
    // **两者必须相对背景对称取值**，否则"加纹理"会变成"把画面压暗"：
    // 黑点在浅纸上一下就能压掉 6% 的亮度，白点却顶不回来。
    void grain(Rect box, float tileSize, Color light, Color dark) {
        Cmd c;
        c.kind = CmdKind::Grain;
        c.xform = top();
        c.box = box;
        c.radius = tileSize;
        c.hasFill = true;
        c.fill = light;
        c.color2 = dark;
        cmds_.push_back(std::move(c));
    }

    void line(Vec2 a, Vec2 b, float width, Color stroke) {
        Cmd c;
        c.kind = CmdKind::Line;
        c.xform = top();
        c.p0 = a;
        c.p1 = b;
        c.hasStroke = true;
        c.stroke = stroke;
        c.strokeWidth = width;
        cmds_.push_back(std::move(c));
    }

    // 文字：UTF-8 进，后端转 UTF-16。
    void text(Rect box, std::string_view utf8, float sizePx, Color color, int align = 0,
              int valign = 0, std::string_view family = "Segoe UI") {
        Cmd c;
        c.kind = CmdKind::Text;
        c.xform = top();
        c.box = box;
        c.text.assign(utf8);
        c.fontSize = sizePx;
        c.hasFill = true;
        c.fill = color;
        c.align = align;
        c.valign = valign;
        c.family.assign(family);
        c.noWrap = noWrap_;
        cmds_.push_back(std::move(c));
    }

    // 带锚点的文字：`anchorX/anchorY` 说「box 的哪个点落在 at 上」，
    // `autoSize` 说「宽高不用管，后端按实测文字尺寸填」。
    // 标注（dim / angle / 手写标签）全靠这两个参数，否则就得猜文字宽度。
    void textAnchored(Rect box, std::string_view utf8, float sizePx, Color color,
                      std::string_view family, int align, int valign, int anchorX, int anchorY,
                      bool autoSize, bool italic = false) {
        Cmd c;
        c.kind = CmdKind::Text;
        c.xform = top();
        c.box = box;
        c.text.assign(utf8);
        c.fontSize = sizePx;
        c.hasFill = true;
        c.fill = color;
        c.align = align;
        c.valign = valign;
        c.family.assign(family);
        c.anchorX = anchorX;
        c.anchorY = anchorY;
        c.autoSize = autoSize;
        c.italic = italic;
        c.noWrap = noWrap_;
        cmds_.push_back(std::move(c));
    }

    // 「之后塞进来的文字都不折行」。界面层在画之前开一次，场景层不开 ——
    // 这样两边的语义各归各的，谁也不影响谁的出图。
    void setTextNoWrap(bool on) { noWrap_ = on; }

    // ---- v1 求值层用 ----
    // 塞一条**已经准备好**的指令：xform 已经是世界坐标、颜色已经乘过 alpha。
    // 为什么要这个入口：v1 的 `stack.z` / `stack.layer` 要求全局排序（§10），
    // 而指令的变换是逐条烘焙的，所以「先全算出来、按 (layer, z) 稳定排序、再拼表」
    // 是唯一不会破坏嵌套变换的顺序。一条指令可以同时有 fill 和 stroke ——
    // 后端本来就是「先填后描」（renderer_d2d.cpp 的 Rect 分支）。
    void push(Cmd c) { cmds_.push_back(std::move(c)); }
    void reserve(std::size_t n) { cmds_.reserve(n); }

    // v1 的裁剪区域表：指令只存索引，形状在这里统一收着（一帧一张，逐帧重建）。
    int addClip(ClipShape shape) {
        clips_.push_back(std::move(shape));
        return static_cast<int>(clips_.size()) - 1;
    }
    const std::vector<ClipShape>& clips() const { return clips_; }
    void clearClips() { clips_.clear(); }

private:
    const Mat3x2& top() const { return xform_.back(); }

    std::vector<Cmd> cmds_;
    std::vector<ClipShape> clips_;
    std::vector<Mat3x2> xform_{Mat3x2::identity()};
    bool noWrap_ = false;
};

}  // namespace mf
