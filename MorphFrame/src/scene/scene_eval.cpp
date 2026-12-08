// ===========================================================================
// scene_eval.cpp —— 求值：场景 + 帧号 → DrawList
// ===========================================================================
//
// 每帧六步（scene-model §4）在这里的样子：
//
//   ① 属性求值    sampleXxx(轨道, t) —— 常量直接给值，轨道按关键帧插值
//   ② 变换累乘    collect() 往下传「局部 → 设计空间」的矩阵和继承的 alpha
//   ③ 几何生成    emitXxx() 按节点类型吐指令（文字排版在 D2D 那边做）
//   ④ 立即式钩子  这一版没有（粒子/场只留插头，§15）
//   ⑤ 排序        按 (图层, z, 声明顺序) 稳定排序
//   ⑥ 输出        DrawList
//
// 叶子的坐标一律是**节点局部坐标**，变换在每条指令前 push/pop 一次。
// 这样渲染端不用维护变换栈（draw_list.hpp 的约定 2）。
// ===========================================================================

#include "scene_eval.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace mf {
namespace scene {
namespace {

constexpr double kPi = 3.14159265358979323846;

// 图层顺序：back → main → front（scene-model §3.4）
enum LayerIndex : int { LayerBack = 0, LayerMain = 1, LayerFront = 2 };

// bleed：主题的套印错位要不要也画一份影子。auto = 大字才画（见主题的 misregMinSize）。
enum class BleedMode : int { Off = 0, Auto = 1, On = 2 };

struct Ctx {
    const Theme& th;
    double t = 0.0;
    long long frame = 0;
    double fps = 60.0;
    const TextMetrics* metrics = nullptr;  // 公式排版用；空 = 按字宽估算

    // 求值错误：getter 是 const 的（一路传下去），所以这里用 mutable 攒着。
    // 第一个错误胜出 —— 后面那些通常是同一个原因带出来的噪声。
    mutable std::string error;
    void fail(const std::string& msg) const {
        if (error.empty()) error = msg;
    }
};

// ---------------------------------------------------------------------------
// 取值：常量 / 轨道 → 具体值
// ---------------------------------------------------------------------------
const PropDecl* findProp(const NodeDecl& n, const char* key) {
    for (const PropDecl& p : n.props) {
        if (p.key == key) return &p;
    }
    return nullptr;
}

Color resolveColorValue(const Value& v, const Theme& th) {
    return v.color.role == ColorRole::None ? v.color.rgb : roleColor(th, v.color.role);
}

double sampleNumber(const Track& tr, double t) {
    const Sample s = sampleAt(tr, t);
    const double a = s.a->number.value;
    if (s.b == nullptr) return a;
    const double b = s.b->number.value;
    return a + (b - a) * s.u;
}

float sampleWidth(const Track& tr, double t, const Theme& th) {
    const Sample s = sampleAt(tr, t);
    const auto resolve = [&th](const Value& v) {
        return v.number.role == WidthRole::None ? static_cast<float>(v.number.value)
                                                : roleWidth(th, v.number.role);
    };
    const float a = resolve(*s.a);
    if (s.b == nullptr) return a;
    const float b = resolve(*s.b);
    return static_cast<float>(a + (b - a) * static_cast<float>(s.u));
}

Vec2 sampleVec2(const Track& tr, double t) {
    const Sample s = sampleAt(tr, t);
    const Vec2 a = s.a->vec;
    if (s.b == nullptr) return a;
    const Vec2 b = s.b->vec;
    return Vec2{static_cast<float>(a.x + (b.x - a.x) * static_cast<float>(s.u)),
                static_cast<float>(a.y + (b.y - a.y) * static_cast<float>(s.u))};
}

Color sampleColor(const Track& tr, double t, const Theme& th) {
    const Sample s = sampleAt(tr, t);
    const Color a = resolveColorValue(*s.a, th);
    if (s.b == nullptr) return a;
    const Color b = resolveColorValue(*s.b, th);
    const float u = static_cast<float>(s.u);
    return Color{a.r + (b.r - a.r) * u, a.g + (b.g - a.g) * u, a.b + (b.b - a.b) * u,
                 a.a + (b.a - a.a) * u};
}

// 字符串 / 名字 / 开关按**阶梯**取（scene-model §5.1：布尔和枚举到点才变）。
std::string sampleWord(const Track& tr, double t) {
    const Sample s = sampleAt(tr, t);
    return s.a->text;
}

// 名字 / 开关一律按阶梯取（scene-model §5.1：布尔和枚举到点才变）。
std::string wordValue(const NodeDecl& n, const char* key, const char* def, const Ctx& c) {
    const PropDecl* p = findProp(n, key);
    if (p == nullptr) return def;
    return sampleWord(p->track, c.t);
}

// 表达式的报错要带上下文（「节点 X 的属性 Y 的表达式：除了 0」）。
// Ctx 是 const 传下去的，所以错误用 mutable 攒着，第一个错误胜出。
std::string failNode(const NodeDecl& n, const std::string& message);  // 后面定义

// 运行期错误也带行号：和链接期报错长得像，用户不用猜是哪一行。
std::string withLine(int line, const std::string& message) {
    return line > 0 ? "第 " + std::to_string(line) + " 行：" + message : message;
}

bool evalNumberTrack(const Track& tr, const NodeDecl& n, const char* key, const Ctx& c,
                     double& out) {
    ExprValue v;
    std::string err;
    if (!evalExpr(tr.expr, ExprVars{c.t, c.frame, c.fps}, v, err)) {
        c.fail(withLine(tr.line, failNode(n, std::string("属性 `") + key + "` 的表达式：" + err)));
        return false;
    }
    if (v.type != ExprType::Number) {
        c.fail(withLine(tr.line, failNode(n, std::string("属性 `") + key +
                                                      "` 的表达式算出来是向量，这里要数字")));
        return false;
    }
    out = v.x;
    return true;
}

// 带完整 ExprVars 的求值：particles 的逐实例属性要绑 `idx`，所以不能走 evalNumberTrack
// （那个只给 t/frame/fps）。
bool evalNumberVars(const Track& tr, const NodeDecl& n, const char* key, const ExprVars& vars,
                    const Ctx& c, double& out) {
    ExprValue v;
    std::string err;
    if (!evalExpr(tr.expr, vars, v, err)) {
        c.fail(withLine(tr.line, failNode(n, std::string("属性 `") + key + "` 的表达式：" + err)));
        return false;
    }
    if (v.type != ExprType::Number) {
        c.fail(withLine(tr.line, failNode(n, std::string("属性 `") + key +
                                                     "` 的表达式算出来是向量，这里要数字")));
        return false;
    }
    out = v.x;
    return true;
}

bool evalVec2Track(const Track& tr, const NodeDecl& n, const char* key, const Ctx& c, Vec2& out) {
    ExprValue v;
    std::string err;
    if (!evalExpr(tr.expr, ExprVars{c.t, c.frame, c.fps}, v, err)) {
        c.fail(withLine(tr.line, failNode(n, std::string("属性 `") + key + "` 的表达式：" + err)));
        return false;
    }
    if (v.type == ExprType::Vec2) {
        out = Vec2{static_cast<float>(v.x), static_cast<float>(v.y)};
        return true;
    }
    out = Vec2{static_cast<float>(v.x), static_cast<float>(v.x)};  // 数字 = 等比
    return true;
}

double numOr(const NodeDecl& n, const char* key, double def, const Ctx& c) {
    const PropDecl* p = findProp(n, key);
    if (p == nullptr) return def;
    if (p->track.isExpr) {
        double v = def;
        return evalNumberTrack(p->track, n, key, c, v) ? v : def;
    }
    return sampleNumber(p->track, c.t);
}

Vec2 vecOr(const NodeDecl& n, const char* key, Vec2 def, const Ctx& c) {
    const PropDecl* p = findProp(n, key);
    if (p == nullptr) return def;
    if (p->track.isExpr) {
        Vec2 v = def;
        return evalVec2Track(p->track, n, key, c, v) ? v : def;
    }
    return sampleVec2(p->track, c.t);
}

// curve 的 x / y：`u` 是**绑定变量**（沿曲线 0..1），每帧、每个采样点都重算。
// 没有缓存、没有「上一帧的点」—— 这条就是帧结构的底线。
bool curveCoord(const NodeDecl& n, const char* key, double u, const Ctx& c, std::string& error,
                double& out) {
    const PropDecl* p = findProp(n, key);
    if (p == nullptr || !p->track.isExpr) {
        error = failNode(n, std::string("属性 `") + key + "` 要写成表达式（curve 必须有 x / y）");
        return false;
    }
    ExprVars vars{c.t, c.frame, c.fps, u};
    ExprValue v;
    std::string err;
    if (!evalExpr(p->track.expr, vars, v, err)) {
        error = withLine(p->line, failNode(n, std::string("属性 `") + key + "` 的表达式：" + err));
        return false;
    }
    if (v.type != ExprType::Number) {
        error = withLine(p->line,
                         failNode(n, std::string("属性 `") + key + "` 要数字，算出来是向量"));
        return false;
    }
    out = v.x;
    return true;
}

float widthOr(const NodeDecl& n, const char* key, WidthRole def, const Ctx& c) {
    const PropDecl* p = findProp(n, key);
    if (p == nullptr) return roleWidth(c.th, def);
    if (p->track.isExpr) {
        double v = 0.0;
        return evalNumberTrack(p->track, n, key, c, v) ? static_cast<float>(v)
                                                      : roleWidth(c.th, def);
    }
    return sampleWidth(p->track, c.t, c.th);
}

Color colorOr(const NodeDecl& n, const char* key, ColorRole def, const Ctx& c) {
    const PropDecl* p = findProp(n, key);
    return p == nullptr ? roleColor(c.th, def) : sampleColor(p->track, c.t, c.th);
}

bool flagOr(const NodeDecl& n, const char* key, bool def, const Ctx& c) {
    const PropDecl* p = findProp(n, key);
    if (p == nullptr) return def;
    return sampleWord(p->track, c.t) == "on";
}

std::string familyFromWord(const std::string& w, const Theme& th) {
    if (w.empty() || w == "body") return th.fontBody;
    if (w == "mono") return th.fontMono;
    return w;  // 带引号的族名：原样传下去
}

std::string fontFamily(const NodeDecl& n, const Ctx& c) {
    const PropDecl* p = findProp(n, "font");
    if (p == nullptr) return c.th.fontBody;
    return familyFromWord(sampleWord(p->track, c.t), c.th);
}

int alignValue(const std::string& w) {
    if (w == "center") return 1;
    if (w == "right") return 2;
    return 0;
}

int valignValue(const std::string& w) {
    if (w == "middle") return 1;
    if (w == "bottom") return 2;
    return 0;
}

int layerValue(const std::string& w) {
    if (w == "back") return LayerBack;
    if (w == "front") return LayerFront;
    return LayerMain;
}

Color withAlpha(Color c, double alpha) {
    return Color{c.r, c.g, c.b, static_cast<float>(c.a * alpha)};
}

// 套印的「第二块版」：偏左上、次强调色、半透明（和 poster.cpp 的规则一致）。
Color ghostColor(const Theme& th, double alpha) {
    return Color{th.accent2.r, th.accent2.g, th.accent2.b,
                 static_cast<float>(0.45 * alpha)};
}

std::string failNode(const NodeDecl& n, const std::string& message) {
    if (n.name.empty()) return "`" + n.type + "` 节点：" + message;
    return "节点 `" + n.name + "`（" + n.type + "）：" + message;
}

// ---------------------------------------------------------------------------
// 叶子
// ---------------------------------------------------------------------------
struct Leaf {
    const NodeDecl* node = nullptr;
    Mat3x2 toDesign;
    Vec2 size{};
    double alpha = 1.0;
    int layer = LayerMain;
    double z = 0.0;
    int order = 0;
};

// ---------------------------------------------------------------------------
// ① ② ③ 的入口：往下走，把要画的节点收集成扁平的表
// ---------------------------------------------------------------------------
// 节点局部变换。
//
// 顺序是 **缩放 → 旋转 → 平移**（scene-model §6 的「平移 * 旋转 * 缩放」）：
// 先绕轴心把形状缩放/转好，再摆到 `at` 上去。
//
// 注意 draw_list 的 Mat3x2 是**行向量 + 「先 A 后 B」**的乘法约定
// （`A * B` 表示先做 A 再做 B），所以这里的写法是反过来的：
// `rotate * scale * translate`。写成 `translate * ...` 会把 `at` 也一起缩放，
// 表现是「元素一缩放就往原点跑」——踩过一次。
Mat3x2 localTransform(const NodeDecl& n, const Vec2& size, const Ctx& c) {
    const Vec2 at = vecOr(n, "at", Vec2{0.0f, 0.0f}, c);
    Vec2 pivot = Vec2{size.x * 0.5f, size.y * 0.5f};
    if (findProp(n, "pivot") != nullptr) pivot = vecOr(n, "pivot", pivot, c);

    const double rotDeg = numOr(n, "rot", 0.0, c);
    const Vec2 scale = vecOr(n, "scale", Vec2{1.0f, 1.0f}, c);

    Mat3x2 m = Mat3x2::identity();
    if (rotDeg != 0.0) {
        m = m * Mat3x2::rotate(static_cast<float>(rotDeg * kPi / 180.0), pivot);
    }
    if (scale.x != 1.0f || scale.y != 1.0f) {
        m = m * Mat3x2::scale(scale.x, scale.y, pivot);
    }
    return m * Mat3x2::translate(at);
}

void collect(const NodeDecl& n, const Mat3x2& parentToDesign, double parentAlpha, const Ctx& c,
             std::vector<Leaf>& leaves) {
    if (!flagOr(n, "visible", true, c)) return;

    const Vec2 size = vecOr(n, "size", Vec2{0.0f, 0.0f}, c);
    // 注意顺序：`Mat3x2::operator*` 是「先左后右」，所以「先本节点、再父链」要写成
    // `local * parentToDesign`。写反了不会报错，只会让子节点的坐标被父节点**外面**
    // 的变换再作用一次（典型症状：父节点一缩放，子节点就往原点跑）。
    const Mat3x2 toDesign = localTransform(n, size, c) * parentToDesign;
    const double alpha = parentAlpha * std::clamp(numOr(n, "alpha", 1.0, c), 0.0, 1.0);

    if (n.type != "group" && alpha > 0.0) {
        Leaf leaf;
        leaf.node = &n;
        leaf.toDesign = toDesign;
        leaf.size = size;
        leaf.alpha = alpha;
        leaf.layer = layerValue(wordValue(n, "layer", "main", c));
        leaf.z = numOr(n, "z", 0.0, c);
        leaf.order = n.order;
        leaves.push_back(leaf);
    }

    for (const NodeDecl& child : n.children) {
        collect(child, toDesign, alpha, c, leaves);
    }
}

// ---------------------------------------------------------------------------
// ③ 几何生成
// ---------------------------------------------------------------------------
void emitDashed(DrawList& dl, Vec2 a, Vec2 b, double on, double off, float width, Color color) {    const double dx = static_cast<double>(b.x - a.x);
    const double dy = static_cast<double>(b.y - a.y);
    const double len = std::sqrt(dx * dx + dy * dy);
    if (!(on > 0.0)) {
        dl.line(a, b, width, color);
        return;
    }
    const double period = on + std::max(off, 0.0);
    if (period <= 0.0 || len <= 0.0) return;
    const double ux = dx / len;
    const double uy = dy / len;
    const long long steps = static_cast<long long>(len / period) + 1;
    for (long long i = 0; i < steps && i < 20000; ++i) {
        const double s0 = static_cast<double>(i) * period;
        const double s1 = std::min(s0 + on, len);
        if (s0 >= len) break;
        dl.line(Vec2{static_cast<float>(a.x + ux * s0), static_cast<float>(a.y + uy * s0)},
                Vec2{static_cast<float>(a.x + ux * s1), static_cast<float>(a.y + uy * s1)}, width,
                color);
    }
}

// ===========================================================================
// 公式排版：两趟递归 —— 先量（measure）得到盒宽/上下高，再画（draw）。
// 和 `curve` 一样是「封闭节点」的内部实现：脚本里只有一句 formula，摆位在这里。
// ===========================================================================
struct FormulaBox {
    float w = 0.0f;
    float asc = 0.0f;   // 基线以上多高
    float desc = 0.0f;  // 基线以下多深
};

// 数学惯例：单个拉丁字母排斜体（变量），其余（数字、函数名、中文、Δ θ 之类）排正体。
bool isVariableLetter(const std::string& s) {
    if (s.size() != 1) return false;
    const unsigned char c = static_cast<unsigned char>(s[0]);
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

// **公式间距只有一张表**：先给每个字分类，再按「相邻两类的组合」给一个空。
//
// 以前是两张半表（关系符、运算符、外加一条 `,` 特例），漏了 `⇒` 和括号 ——
// 症状是 `x = 1/t ⇒I = …` 粘在一起、`1/x²(` 括号直接贴上去，用户只能靠插 `·` 糊。
// 现在补的是**规则**不是补丁：新符号只要落到某类里，间距自动对。
enum class TokClass { Other, Relation, Binary, Comma, Opener, Closer };

TokClass classifyGlyph(const FormulaNode& n) {
    if (n.kind != FKind::Text) return TokClass::Other;
    static const char* const relations[] = {"=", "<", ">", "≤", "≥", "≈", "≠", "≡", "∝",
                                            "→",  "⇒", "⇔", "←", "∣"};
    static const char* const binaries[] = {"+", "-", "−", "/", "×", "·", "÷", "±"};
    if (n.text == ",") return TokClass::Comma;
    if (n.text == "(" || n.text == "[") return TokClass::Opener;
    if (n.text == ")" || n.text == "]") return TokClass::Closer;
    for (const char* s : relations) {
        if (n.text == s) return TokClass::Relation;
    }
    for (const char* s : binaries) {
        if (n.text == s) return TokClass::Binary;
    }
    return TokClass::Other;
}

// 相邻两类之间留多少空（单位：字号）—— 规则只有这一条，补的是**规则**不是补丁。
float spaceBetween(TokClass a, TokClass b, float px) {
    if (a == TokClass::Relation || b == TokClass::Relation) return 0.30f * px;
    if (a == TokClass::Binary || b == TokClass::Binary) return 0.18f * px;
    if (a == TokClass::Comma) return 0.22f * px;
    if (b == TokClass::Opener) return 0.14f * px;  // 需要时再由 gapBetween 抹掉（`f(x)`）
    return 0.0f;                                    // 括号里面、闭括号前面不留空
}

// 纯字母串（`f` / `sin` / `arctan`）：函数名和括号**贴住**，`f (x)` 是错的
bool isLetterRun(const std::string& s) {
    if (s.empty()) return false;
    for (char ch : s) {
        if (ch < 'A' || (ch > 'Z' && ch < 'a') || ch > 'z') return false;
    }
    return true;
}

// 导数撇号：贴两边（`f′(x)`），不参与任何间距规则
bool isPrimeGlyph(const FormulaNode& n) {
    return n.kind == FKind::Text && (n.text == "′" || n.text == "″" || n.text == "'");
}

// 中文原子（公式里夹的中文说明）：和公式之间要多留一点空，中文和中文之间不留。
// 粗判就够：CJK 统一表意文字的 UTF-8 首字节是 E4..E9。
bool isCjkAtom(const FormulaNode& n) {
    if (n.kind != FKind::Text || n.text.empty()) return false;
    const unsigned char c0 = static_cast<unsigned char>(n.text[0]);
    return c0 >= 0xE4 && c0 <= 0xE9;
}

class FormulaPainter {
public:
    FormulaPainter(DrawList& dl, const TextMetrics* metrics, float size, Color color,
                   std::string family)
        : dl_(dl), metrics_(metrics), size_(size), color_(color), family_(std::move(family)) {}

    FormulaBox measure(const FormulaNode& n, float px) {
        const auto key = std::make_pair(&n, static_cast<int>(px * 4.0f + 0.5f));
        const auto it = cache_.find(key);
        if (it != cache_.end()) return it->second;
        const FormulaBox box = measureUncached(n, px);
        cache_.emplace(key, box);
        return box;
    }

    // 从 (x, baseline) 开始画，返回右边界 x
    float draw(const FormulaNode& n, float px, float x, float baseline);

    // 多行公式：只画前 n 行（逐行显示用）。**只影响画，不影响排版位置**，
    // 所以逐行出现时下面的行不会跳。
    void setMaxLines(int n) { maxLines_ = n; }

    const std::string& family() const { return family_; }

private:
    float widthOf(const std::string& s, float px, bool italic) const;
    FormulaBox measureUncached(const FormulaNode& n, float px);
    float gapBetween(const FormulaNode& a, const FormulaNode& b, float px) const;

    DrawList& dl_;
    const TextMetrics* metrics_;
    float size_;
    Color color_;
    std::string family_;
    int maxLines_ = 1 << 30;  // 多行公式最多画几行（默认全画）
    std::map<std::pair<const FormulaNode*, int>, FormulaBox> cache_;
};

float FormulaPainter::widthOf(const std::string& s, float px, bool italic) const {
    if (metrics_ != nullptr) return metrics_->width(s, px, italic);
    // 没有渲染器（--check / --check-frames）：按平均字宽估一个，只影响排版位置，不出图。
    float w = 0.0f;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if ((c & 0xC0) == 0x80) continue;  // UTF-8 续字节不算宽度
        w += (c < 0x80 ? 0.55f : 1.0f) * px;
    }
    return w;
}

float FormulaPainter::gapBetween(const FormulaNode& a, const FormulaNode& b, float px) const {
    if (isPrimeGlyph(a) || isPrimeGlyph(b)) return 0.0f;
    const TokClass na = classifyGlyph(a);
    const TokClass nb = classifyGlyph(b);
    float gap = spaceBetween(na, nb, px);
    // 函数名后面紧跟括号不留空：`f(x)` / `sin(θ)`
    if (nb == TokClass::Opener && a.kind == FKind::Text && isLetterRun(a.text)) gap = 0.0f;
    // 中文和公式混排：只在**跨界**那一处多留空（中文挨着中文照常紧排）
    if (isCjkAtom(a) != isCjkAtom(b)) gap = std::max(gap, 0.5f * px);
    // 源码里写了空格的地方至少留一个词距（0.25em）——「下限」而不是「相加」：
    // `frac(1, 2)` 里逗号后面本来就有空，再叠一层就松得难看。
    if (a.spaceAfter && nb != TokClass::Closer && nb != TokClass::Comma) {
        gap = std::max(gap, 0.25f * px);
    }
    return gap;
}

FormulaBox FormulaPainter::measureUncached(const FormulaNode& n, float px) {
    FormulaBox box;
    switch (n.kind) {
        case FKind::Text: {
            box.w = widthOf(n.text, px, isVariableLetter(n.text));
            box.asc = 0.78f * px;
            box.desc = 0.24f * px;
            return box;
        }
        case FKind::Row: {
            for (std::size_t i = 0; i < n.kids.size(); ++i) {
                const FormulaBox c = measure(*n.kids[i], px);
                box.w += c.w;
                if (i + 1 < n.kids.size()) box.w += gapBetween(*n.kids[i], *n.kids[i + 1], px);
                box.asc = std::max(box.asc, c.asc);
                box.desc = std::max(box.desc, c.desc);
            }
            return box;
        }
        case FKind::Script: {
            const FormulaBox base = measure(*n.kids[0], px);
            const FormulaBox sc = measure(*n.kids[1], px * 0.72f);
            const float raise = n.sup ? 0.40f * px : -0.20f * px;  // 正数 = 往上
            box.w = base.w + std::max(0.0f, sc.w - 0.04f * px);
            box.asc = std::max(base.asc, raise + sc.asc);
            box.desc = std::max(base.desc, -raise + sc.desc);
            return box;
        }
        case FKind::Limits: {
            // 上下限竖着叠在底右边，**整摞的中心 = 底的中心**：∫ 和 ] 都靠这条对齐
            const FormulaBox base = measure(*n.kids[0], px);
            const FormulaBox lo = measure(*n.kids[1], px * 0.72f);
            const FormulaBox hi = measure(*n.kids[2], px * 0.72f);
            const float kern = 0.06f * px;
            const float gapv = 0.06f * px;
            box.w = base.w + kern + std::max(lo.w, hi.w);
            const float stack = hi.asc + hi.desc + gapv + lo.asc + lo.desc;
            const float centerUp = 0.5f * (base.asc - base.desc);
            box.asc = std::max(base.asc, centerUp + 0.5f * stack);
            box.desc = std::max(base.desc, -centerUp + 0.5f * stack);
            return box;
        }
        case FKind::Frac: {
            const float innerPx = px * 0.92f;
            const FormulaBox num = measure(*n.kids[0], innerPx);
            const FormulaBox den = measure(*n.kids[1], innerPx);
            const float pad = 0.16f * px;
            const float gapv = 0.14f * px;
            box.w = std::max(num.w, den.w) + 2.0f * pad;
            // 分数线在基线上方 0.28px 处
            box.asc = std::max(0.28f * px + gapv + num.desc + num.asc, 0.28f * px);
            box.desc = std::max(0.0f, gapv + den.asc + den.desc - 0.28f * px);
            return box;
        }
        case FKind::Sqrt: {
            const FormulaBox body = measure(*n.kids[0], px);
            box.w = 0.56f * px + body.w + 0.08f * px;
            box.asc = body.asc + 0.14f * px;
            box.desc = body.desc;
            return box;
        }
        case FKind::Lines: {
            // 行高按每行自己的 asc/desc 算：带分数的那行就自动更高，不会压到下一行
            const float gap = 0.45f * px;
            float baselineY = 0.0f;  // 相对**首行基线**的位移
            float prevDesc = 0.0f;
            float maxW = 0.0f;
            for (std::size_t i = 0; i < n.kids.size(); ++i) {
                const FormulaBox b = measure(*n.kids[i], px);
                const float indent = i < n.indents.size() ? n.indents[i] * px : 0.0f;
                maxW = std::max(maxW, indent + b.w);
                if (i == 0) {
                    baselineY = 0.0f;
                    box.asc = b.asc;
                } else {
                    baselineY += prevDesc + gap + b.asc;
                }
                prevDesc = b.desc;
            }
            box.w = maxW;
            box.desc = std::max(0.0f, baselineY + prevDesc - box.asc);
            return box;
        }
    }
    return box;
}

float FormulaPainter::draw(const FormulaNode& n, float px, float x, float baseline) {
    switch (n.kind) {
        case FKind::Text: {
            const bool italic = isVariableLetter(n.text);
            // 基线靠「盒子顶端 = 基线 - 0.78px」对上（和 measure 里的 asc 用同一个数）
            dl_.textAnchored(Rect{x, baseline - 0.78f * px, 0.0f, 0.0f}, n.text, px, color_,
                             family_, 0, 0, 0, 0, true, italic);
            return x + widthOf(n.text, px, italic);
        }
        case FKind::Row: {
            float cx = x;
            for (std::size_t i = 0; i < n.kids.size(); ++i) {
                cx = draw(*n.kids[i], px, cx, baseline);
                if (i + 1 < n.kids.size()) cx += gapBetween(*n.kids[i], *n.kids[i + 1], px);
            }
            return cx;
        }
        case FKind::Script: {
            const float baseEnd = draw(*n.kids[0], px, x, baseline);
            const float raise = n.sup ? 0.40f * px : -0.20f * px;
            const float childX = baseEnd - 0.02f * px;
            draw(*n.kids[1], px * 0.72f, childX, baseline - raise);
            return childX + measure(*n.kids[1], px * 0.72f).w;
        }
        case FKind::Limits: {
            const FormulaBox base = measure(*n.kids[0], px);
            const FormulaBox lo = measure(*n.kids[1], px * 0.72f);
            const FormulaBox hi = measure(*n.kids[2], px * 0.72f);
            draw(*n.kids[0], px, x, baseline);
            const float kern = 0.06f * px;
            const float gapv = 0.06f * px;
            const float stack = hi.asc + hi.desc + gapv + lo.asc + lo.desc;
            const float centerUp = 0.5f * (base.asc - base.desc);
            const float top = baseline - (centerUp + 0.5f * stack);  // 屏幕坐标：越上 y 越小
            const float hiBaseline = top + hi.asc;
            const float loBaseline = top + hi.asc + hi.desc + gapv + lo.asc;
            const float limitX = x + base.w + kern;
            draw(*n.kids[2], px * 0.72f, limitX, hiBaseline);
            draw(*n.kids[1], px * 0.72f, limitX, loBaseline);
            return limitX + std::max(lo.w, hi.w);
        }
        case FKind::Frac: {
            const float innerPx = px * 0.92f;
            const FormulaBox num = measure(*n.kids[0], innerPx);
            const FormulaBox den = measure(*n.kids[1], innerPx);
            const float pad = 0.16f * px;
            const float gapv = 0.14f * px;
            const float w =std::max(num.w, den.w) + 2.0f * pad;
            const float axisY = baseline - 0.28f * px;
            const float numBaseline = axisY - gapv - num.desc;
            const float denBaseline = axisY + gapv + den.asc;
            draw(*n.kids[0], innerPx, x + (w - num.w) * 0.5f, numBaseline);
            draw(*n.kids[1], innerPx, x + (w - den.w) * 0.5f, denBaseline);
            dl_.line(Vec2{x, axisY}, Vec2{x + w, axisY}, std::max(1.0f, 0.05f * px), color_);
            return x + w;
        }
        case FKind::Sqrt: {
            const FormulaBox body = measure(*n.kids[0], px);
            const float radW = 0.56f * px;
            const float top = baseline - body.asc - 0.14f * px;
            // 根号用一个放大的 √ 字形（DWrite 不拉伸字形，放大字号是最接近的做法）
            dl_.textAnchored(Rect{x, top, 0.0f, 0.0f}, "√", px * 1.12f, color_, family_, 0, 0, 0,
                             0, true, false);
            draw(*n.kids[0], px, x + radW, baseline);
            dl_.line(Vec2{x + radW - 0.06f * px, top}, Vec2{x + radW + body.w + 0.06f * px, top},
                     std::max(1.0f, 0.05f * px), color_);
            return x + radW + body.w + 0.08f * px;
        }
        case FKind::Lines: {
            const float gap = 0.45f * px;
            float lineBaseline = baseline;
            float prevDesc = 0.0f;
            int shown = 0;
            for (std::size_t i = 0; i < n.kids.size() && shown < maxLines_; ++i) {
                const FormulaBox b = measure(*n.kids[i], px);
                if (i > 0) lineBaseline += prevDesc + gap + b.asc;
                prevDesc = b.desc;
                const float indent = i < n.indents.size() ? n.indents[i] * px : 0.0f;
                draw(*n.kids[i], px, x + indent, lineBaseline);
                ++shown;
            }
            return x + measure(n, px).w;
        }
    }
    return x;
}

// 箭头：两条短线组成的 V。故意不新增绘制指令（多边形/填充要动渲染层），
// 现在的样子在制图/蓝图风格里是合适的；要实心三角以后单独决定。
void emitArrowHead(DrawList& dl, Vec2 tail, Vec2 tip, float headLen, float width, Color color) {
    const float dx = tip.x - tail.x;
    const float dy = tip.y - tail.y;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len < 1e-3f) return;
    const float ux = dx / len;
    const float uy = dy / len;
    const float ang = 0.4887f;  // 28°
    const float c1 = std::cos(ang);
    const float s1 = std::sin(ang);
    for (int side = -1; side <= 1; side += 2) {
        const float s = s1 * static_cast<float>(side);
        // 朝后、再往两边各偏 28°
        const float bx = -(ux * c1 - uy * s);
        const float by = -(ux * s + uy * c1);
        dl.line(tip, Vec2{tip.x + bx * headLen, tip.y + by * headLen}, width, color);
    }
}

bool emitLeaf(const Leaf& l, const Mat3x2& world, bool ghost, const Ctx& c, DrawList& dl,
              std::string& error) {
    const NodeDecl& n = *l.node;
    const Rect box{0.0f, 0.0f, l.size.x, l.size.y};

    // ---- rect ----
    if (n.type == "rect") {
        dl.pushTransform(world);
        if (ghost) {
            const Color gc = ghostColor(c.th, l.alpha);
            if (findProp(n, "fill") != nullptr) dl.rect(box, gc);
            if (findProp(n, "stroke") != nullptr) {
                dl.rectOutline(box, widthOr(n, "width", WidthRole::Hair, c), gc);
            }
        } else {
            if (findProp(n, "fill") != nullptr) {
                dl.rect(box, withAlpha(colorOr(n, "fill", ColorRole::Accent, c), l.alpha));
            }
            if (findProp(n, "stroke") != nullptr) {
                dl.rectOutline(box, widthOr(n, "width", WidthRole::Hair, c),
                               withAlpha(colorOr(n, "stroke", ColorRole::Accent, c), l.alpha));
            }
        }
        dl.popTransform();
        return true;
    }

    // ---- roundrect（只有填色；draw_list 里没有圆角矩形的描边指令）----
    if (n.type == "roundrect") {
        const float radius = static_cast<float>(numOr(n, "radius", 0.0, c));
        const Color col = ghost ? ghostColor(c.th, l.alpha)
                                : withAlpha(colorOr(n, "fill", ColorRole::Surface, c), l.alpha);
        dl.pushTransform(world);
        dl.roundRect(box, radius, col);
        dl.popTransform();
        return true;
    }

    // ---- ellipse ----
    if (n.type == "ellipse") {
        dl.pushTransform(world);
        if (ghost) {
            const Color gc = ghostColor(c.th, l.alpha);
            if (findProp(n, "fill") != nullptr) dl.ellipse(box, gc);
            if (findProp(n, "stroke") != nullptr) {
                dl.ellipseOutline(box, widthOr(n, "width", WidthRole::Hair, c), gc);
            }
        } else {
            if (findProp(n, "fill") != nullptr) {
                dl.ellipse(box, withAlpha(colorOr(n, "fill", ColorRole::Accent, c), l.alpha));
            }
            if (findProp(n, "stroke") != nullptr) {
                dl.ellipseOutline(box, widthOr(n, "width", WidthRole::Hair, c),
                                  withAlpha(colorOr(n, "stroke", ColorRole::Accent, c), l.alpha));
            }
        }
        dl.popTransform();
        return true;
    }

    // ---- line ----
    if (n.type == "line") {
        const Vec2 p0 = vecOr(n, "from", Vec2{0.0f, 0.0f}, c);
        const Vec2 p1 = vecOr(n, "to", Vec2{0.0f, 0.0f}, c);
        const float width = widthOr(n, "width", WidthRole::Hair, c);
        const Color col = ghost ? ghostColor(c.th, l.alpha)
                                : withAlpha(colorOr(n, "color", ColorRole::Ink, c), l.alpha);
        dl.pushTransform(world);
        if (const PropDecl* dash = findProp(n, "dash")) {
            const Vec2 d = vecOr(n, "dash", Vec2{0.0f, 0.0f}, c);
            emitDashed(dl, p0, p1, d.x, d.y, width, col);
        } else {
            dl.line(p0, p1, width, col);
        }
        const std::string arrow = wordValue(n, "arrow", "none", c);
        if (arrow != "none") {
            const float arrowSize = std::max(2.0f, static_cast<float>(numOr(n, "arrow-size", 12.0, c)));
            if (arrow == "end" || arrow == "both") emitArrowHead(dl, p0, p1, arrowSize, width, col);
            if (arrow == "start" || arrow == "both") emitArrowHead(dl, p1, p0, arrowSize, width, col);
        }
        dl.popTransform();
        return true;
    }

    // ---- glow：一团光（径向渐变，中心 color → radius 处透明）----
    //
    // 「观赏性」那条线的基本笔刷：黑底上叠几层就是发光/光晕。两件事记住：
    //   · 它画的是**普通半透明叠加**（source-over），不是加法混合。黑底上叠加会自然
    //     变亮（两层 30% 白 ≈ 51%），所以 L0 的「假光照」够用；真加法等看出假了再说。
    //   · 它是纯函数：位置/大小/alpha 全都是属性，没有上一帧。
    if (n.type == "glow") {
        const float r = std::max(1.0f, static_cast<float>(numOr(n, "radius", 120.0, c)));
        const Color inner = ghost ? ghostColor(c.th, l.alpha)
                                  : withAlpha(colorOr(n, "color", ColorRole::Accent, c), l.alpha);
        Color outer = inner;
        outer.a = 0.0f;
        dl.pushTransform(world);
        dl.radial(Rect{-r, -r, 2.0f * r, 2.0f * r}, Vec2{0.0f, 0.0f}, r, inner, outer);
        dl.popTransform();
        return true;
    }

    // ---- particles：N 个点，逐实例按 `idx` 求值（无状态）----
    //
    // 帧结构的底线（和 `curve` 同一条）：位置 = f(idx, t)，**没有积分、没有上一帧**。
    // 拖影也走同一条规矩 —— 残影不是「记住上一帧」，而是把同一批表达式在
    // `t - m*trail-dt` 上再算一遍（scene-model §1.1 认可的写法）。
    if (n.type == "particles") {
        const long long count = std::clamp<long long>(
            static_cast<long long>(std::llround(numOr(n, "count", 0.0, c))), 0, 100000);
        const int trail = std::clamp(static_cast<int>(std::llround(numOr(n, "trail", 0.0, c))), 0, 8);
        const long long total = count * (static_cast<long long>(trail) + 1);
        if (total > 50000) {
            error = failNode(n, "particles 要画 " + std::to_string(total) +
                                     " 个点，超过上限 50000（count × (trail+1)）");
            return false;
        }
        if (count <= 0) return true;

        const PropDecl* px = findProp(n, "x");
        const PropDecl* py = findProp(n, "y");
        const PropDecl* ps = findProp(n, "dot-size");
        const PropDecl* pf = findProp(n, "fade");
        const std::string shape = wordValue(n, "shape", "dot", c);
        const Color col = ghost ? ghostColor(c.th, l.alpha)
                                : withAlpha(colorOr(n, "color", ColorRole::Accent, c), l.alpha);
        const double trailDt = numOr(n, "trail-dt", 0.03, c);
        const double trailFade = std::clamp(numOr(n, "trail-fade", 0.45, c), 0.0, 1.0);

        dl.pushTransform(world);
        for (int m = trail; m >= 0; --m) {  // 残影从旧到新画（新的压在上面）
            ExprVars vars{};
            vars.t = c.t - static_cast<double>(m) * trailDt;
            vars.frame = c.frame;
            vars.fps = c.fps;
            vars.u = 0.0;
            const double fadeM = std::pow(trailFade, static_cast<double>(m));
            for (long long i = 0; i < count; ++i) {
                vars.idx = static_cast<double>(i);
                double x = 0.0;
                double y = 0.0;
                double s = 4.0;
                double f = 1.0;
                if (px == nullptr || !evalNumberVars(px->track, n, "x", vars, c, x)) {
                    error = failNode(n, "属性 `x` 要写成 `idx` 的表达式");
                    dl.popTransform();
                    return false;
                }
                if (py == nullptr || !evalNumberVars(py->track, n, "y", vars, c, y)) {
                    error = failNode(n, "属性 `y` 要写成 `idx` 的表达式");
                    dl.popTransform();
                    return false;
                }
                if (ps != nullptr && !evalNumberVars(ps->track, n, "size", vars, c, s)) {
                    dl.popTransform();
                    return false;
                }
                if (pf != nullptr && !evalNumberVars(pf->track, n, "fade", vars, c, f)) {
                    dl.popTransform();
                    return false;
                }
                f = std::clamp(f * fadeM, 0.0, 1.0);
                if (f <= 0.0 || s <= 0.0) continue;
                Color cc = col;
                cc.a = static_cast<float>(static_cast<double>(cc.a) * f);
                const float r = static_cast<float>(s);
                const Rect box{static_cast<float>(x) - r, static_cast<float>(y) - r, 2.0f * r,
                               2.0f * r};
                if (shape == "glow") {
                    Color outer = cc;
                    outer.a = 0.0f;
                    dl.radial(box, Vec2{static_cast<float>(x), static_cast<float>(y)}, r, cc,
                              outer);
                } else {
                    dl.ellipse(box, cc);
                }
            }
        }
        dl.popTransform();
        return true;
    }

    // ---- dim：尺寸标注 ----
    //
    // 教科书里「这一段有多长」的画法：两条 witness 线 + 一条带端刻度的尺寸线 + 居中标签。
    // 以前只能拿 line + text 手拼，标签宽度还得靠猜；现在标签自动量宽（textAnchored）。
    if (n.type == "dim") {
        const Vec2 a = vecOr(n, "from", Vec2{0.0f, 0.0f}, c);
        const Vec2 b = vecOr(n, "to", Vec2{0.0f, 0.0f}, c);
        const float gap = static_cast<float>(numOr(n, "gap", 0.0, c));
        const float tickLen = std::max(2.0f, static_cast<float>(numOr(n, "tick-length", 8.0, c)));
        const std::string style = wordValue(n, "style", "tick", c);
        const float width = widthOr(n, "width", WidthRole::Hair, c);
        const Color col = ghost ? ghostColor(c.th, l.alpha)
                                : withAlpha(colorOr(n, "color", ColorRole::InkDim, c), l.alpha);

        float dx = b.x - a.x;
        float dy = b.y - a.y;
        float len = std::sqrt(dx * dx + dy * dy);
        if (len < 1e-4f) {
            dx = 1.0f;
            dy = 0.0f;
            len = 1.0f;
        }
        const Vec2 u{dx / len, dy / len};
        const Vec2 nrm{-u.y, u.x};  // 尺寸线往哪边偏
        const Vec2 a2{a.x + nrm.x * gap, a.y + nrm.y * gap};
        const Vec2 b2{b.x + nrm.x * gap, b.y + nrm.y * gap};

        dl.pushTransform(world);
        if (gap != 0.0f && flagOr(n, "witness", "on", c)) {
            dl.line(a, a2, width, col);
            dl.line(b, b2, width, col);
        }
        dl.line(a2, b2, width, col);
        if (style == "tick") {
            const Vec2 t{nrm.x * tickLen * 0.5f, nrm.y * tickLen * 0.5f};
            dl.line(Vec2{a2.x - t.x, a2.y - t.y}, Vec2{a2.x + t.x, a2.y + t.y}, width, col);
            dl.line(Vec2{b2.x - t.x, b2.y - t.y}, Vec2{b2.x + t.x, b2.y + t.y}, width, col);
        } else if (style == "arrow") {
            const float head = std::max(6.0f, tickLen * 1.5f);
            emitArrowHead(dl, b2, a2, head, width, col);  // 箭头朝外
            emitArrowHead(dl, a2, b2, head, width, col);
        }
        if (const PropDecl* lp = findProp(n, "label")) {
            const std::string label = lp->track.constant.text;
            if (!label.empty()) {
                const float size = static_cast<float>(numOr(n, "label-size", 18.0, c));
                const float lgap = static_cast<float>(numOr(n, "label-gap", 14.0, c));
                const Vec2 mid{(a2.x + b2.x) * 0.5f, (a2.y + b2.y) * 0.5f};
                const Vec2 at{mid.x + nrm.x * lgap, mid.y + nrm.y * lgap};
                dl.textAnchored(Rect{at.x, at.y, 0.0f, 0.0f}, label, size, col, fontFamily(n, c),
                                0, 0, 1, 1, true);
            }
        }
        dl.popTransform();
        return true;
    }

    // ---- angle：角弧（顶点 = at，from / to 是两条边的方向向量）----
    //
    // 弧折成折线（每 0.05 弧度一段，最多 128 段）—— 画布没有 arc 指令，
    // 但和 `curve` 一样，折线在 1080p 下完全看不出是折的。
    if (n.type == "angle") {
        const Vec2 va = vecOr(n, "from", Vec2{1.0f, 0.0f}, c);
        const Vec2 vb = vecOr(n, "to", Vec2{0.0f, 1.0f}, c);
        const float r = std::max(2.0f, static_cast<float>(numOr(n, "radius", 60.0, c)));
        const float width = widthOr(n, "width", WidthRole::Hair, c);
        const Color col = ghost ? ghostColor(c.th, l.alpha)
                                : withAlpha(colorOr(n, "color", ColorRole::InkDim, c), l.alpha);

        const float a0 = std::atan2(va.y, va.x);
        float sweep = std::atan2(vb.y, vb.x) - a0;
        const float pi = static_cast<float>(kPi);
        while (sweep > pi) sweep -= 2.0f * pi;   // 取**短**的那一段弧
        while (sweep < -pi) sweep += 2.0f * pi;
        const int segs = std::clamp(static_cast<int>(std::fabs(sweep) / 0.05f), 8, 128);

        dl.pushTransform(world);
        float prev = a0;
        for (int i = 1; i <= segs; ++i) {
            const float ang = a0 + sweep * static_cast<float>(i) / static_cast<float>(segs);
            dl.line(Vec2{r * std::cos(prev), r * std::sin(prev)},
                    Vec2{r * std::cos(ang), r * std::sin(ang)}, width, col);
            prev = ang;
        }
        if (const PropDecl* lp = findProp(n, "label")) {
            const std::string label = lp->track.constant.text;
            if (!label.empty()) {
                const float size = static_cast<float>(numOr(n, "label-size", 18.0, c));
                const float lgap = static_cast<float>(numOr(n, "label-gap", 12.0, c));
                const float mid = a0 + sweep * 0.5f;
                const float rr = r + lgap;
                dl.textAnchored(Rect{rr * std::cos(mid), rr * std::sin(mid), 0.0f, 0.0f}, label,
                                size, col, fontFamily(n, c), 0, 0, 1, 1, true);
            }
        }
        dl.popTransform();
        return true;
    }

    // ---- math：公式 ----
    //
    // 加载期已经解析成语法树（scene_formula.hpp），这里只排版：
    // 每个原子量出宽度，按基线拼起来；分数画横线，上标缩小上移，根号加横线。
    // 真实字宽来自 params.metrics（渲染器实现）；没有渲染器时按字宽估算。
    if (n.type == "math") {
        if (!n.formula) {
            error = failNode(n, "公式没有解析出来（内部错误）");
            return false;
        }
        const float size = static_cast<float>(numOr(n, "font-size", 26.0, c));
        const std::string family = fontFamily(n, c);
        const Color col = ghost ? ghostColor(c.th, l.alpha)
                                : withAlpha(colorOr(n, "color", ColorRole::Ink, c), l.alpha);

        dl.pushTransform(world);
        FormulaPainter painter(dl, c.metrics, size, col, family);
        // 逐行显示：`lines` 是数字属性（可以走轨道/表达式），只影响画几行，不影响排版位置
        const int totalLines =
            n.formula->kind == FKind::Lines ? static_cast<int>(n.formula->kids.size()) : 1;
        const double shownLines = numOr(n, "lines", static_cast<double>(totalLines), c);
        painter.setMaxLines(std::clamp(static_cast<int>(std::floor(shownLines)), 0, totalLines));
        const FormulaBox box = painter.measure(*n.formula, size);

        // 盒子宽度：给了 size 就按它对齐（和 text 一样），否则就是内容宽度。
        float boxW = box.w;
        int align = 0;
        {
            const std::string a = wordValue(n, "align", "left", c);
            if (a == "center") align = 1;
            else if (a == "right") align = 2;
        }
        float boxH = 0.0f;  // 0 = 没给 size，高度就是内容高度
        if (findProp(n, "size") != nullptr) {
            const Vec2 sz = vecOr(n, "size", Vec2{0.0f, 0.0f}, c);
            boxW = sz.x;
            boxH = sz.y;
        }
        float x0 = 0.0f;
        if (align == 1) x0 = (boxW - box.w) * 0.5f;
        else if (align == 2) x0 = boxW - box.w;

        int anchorX = 0;
        int anchorY = 0;
        {
            const std::string anch = wordValue(n, "anchor", "left-top", c);
            const std::size_t dash = anch.find('-');
            const std::string hx = dash == std::string::npos ? anch : anch.substr(0, dash);
            const std::string vy = dash == std::string::npos ? "top" : anch.substr(dash + 1);
            if (hx == "center") anchorX = 1;
            else if (hx == "right") anchorX = 2;
            if (vy == "middle") anchorY = 1;
            else if (vy == "bottom") anchorY = 2;
        }
        // 和 `text` 对齐：给了 size 之后，`valign` 决定这一列公式在盒子里的垂直位置
        // （`anchor` 管的是「盒子哪个点落在 at 上」，两件事别混）。
        const float contentH = box.asc + box.desc;
        float y0 = 0.0f;
        if (boxH > 0.0f) {
            const std::string v = wordValue(n, "valign", "top", c);
            if (v == "middle") y0 = (boxH - contentH) * 0.5f;
            else if (v == "bottom") y0 = boxH - contentH;
        }
        const float h = contentH;
        const float dx = -boxW * (0.5f * static_cast<float>(anchorX));
        const float dy = -h * (0.5f * static_cast<float>(anchorY));
        painter.draw(*n.formula, size, x0 + dx, y0 + box.asc + dy);
        dl.popTransform();
        return true;
    }

    // ---- text ----
    if (n.type == "text") {
        std::string content;
        if (const PropDecl* f = findProp(n, "format")) {
            TextVars vars;
            vars.t = c.t;
            vars.frame = c.frame;
            vars.fps = c.fps;
            if (const PropDecl* val = findProp(n, "value")) {
                (void)val;
                vars.value = numOr(n, "value", 0.0, c);  // 也接受表达式（`= 6.4 * frac(t/6)`)
                vars.hasValue = true;
            }
            std::string err;
            content = expandTextTemplate(f->track.constant.text, vars, err);
            if (!err.empty()) {
                error = failNode(n, err);
                return false;
            }
        } else {
            content = sampleWord(findProp(n, "text")->track, c.t);
        }

        const float fontSize = static_cast<float>(numOr(n, "font-size", 18.0, c));
        const int align = alignValue(wordValue(n, "align", "left", c));
        const int valign = valignValue(wordValue(n, "valign", "top", c));
        const std::string family = fontFamily(n, c);
        const Color col = ghost ? ghostColor(c.th, l.alpha)
                                : withAlpha(colorOr(n, "color", ColorRole::Ink, c), l.alpha);

        // 省略 size = 自动尺寸（后端按实测文字宽高填）；anchor 决定盒子的哪个点落在 at 上。
        // 有这两条，标签才能「贴在点的左边、垂直居中」，而不需要猜文字有多宽。
        const bool autoSize = findProp(n, "size") == nullptr;
        int anchorX = 0;
        int anchorY = 0;
        {
            const std::string anch = wordValue(n, "anchor", "left-top", c);
            const std::size_t dash = anch.find('-');
            const std::string hx = dash == std::string::npos ? anch : anch.substr(0, dash);
            const std::string vy = dash == std::string::npos ? "top" : anch.substr(dash + 1);
            if (hx == "center") anchorX = 1;
            else if (hx == "right") anchorX = 2;
            if (vy == "middle") anchorY = 1;
            else if (vy == "bottom") anchorY = 2;
        }

        dl.pushTransform(world);
        dl.textAnchored(box, content, fontSize, col, family, align, valign, anchorX, anchorY,
                        autoSize);
        dl.popTransform();
        return true;
    }

    // ---- curve（参数曲线：x / y 是 `u` 的表达式，每帧从零重算点集）----
    //
    // 帧结构的底线（改这里之前先读一遍）：
    //   · 没有任何跨帧缓存：点集每帧重建，第 1000 帧和第 0 帧同代价。
    //   · `.progress` 是**属性**，轨道/表达式都行；画的段数 = f(progress)，纯函数。
    //   · 采样数固定（`.samples`），不做自适应细分 —— 同一个场景在任何机器上点集相同。
    if (n.type == "curve") {
        const long long samples = std::clamp<long long>(
            static_cast<long long>(std::llround(numOr(n, "samples", 240.0, c))), 2, 4096);
        const double progress = std::clamp(numOr(n, "progress", 1.0, c), 0.0, 1.0);
        const float width = widthOr(n, "width", WidthRole::Body, c);
        const Color col = ghost ? ghostColor(c.th, l.alpha)
                                : withAlpha(colorOr(n, "color", ColorRole::Accent, c), l.alpha);

        std::vector<Vec2> pts(static_cast<std::size_t>(samples) + 1);
        for (long long i = 0; i <= samples; ++i) {
            const double u = static_cast<double>(i) / static_cast<double>(samples);
            double px = 0.0;
            double py = 0.0;
            if (!curveCoord(n, "x", u, c, error, px)) return false;
            if (!curveCoord(n, "y", u, c, error, py)) return false;
            pts[static_cast<std::size_t>(i)] = Vec2{static_cast<float>(px), static_cast<float>(py)};
        }

        dl.pushTransform(world);
        const double drawn = progress * static_cast<double>(samples);
        const long long full = static_cast<long long>(std::floor(drawn + 1e-9));
        for (long long i = 0; i < full && i < samples; ++i) {
            dl.line(pts[static_cast<std::size_t>(i)], pts[static_cast<std::size_t>(i) + 1], width,
                    col);
        }
        const double frac = drawn - static_cast<double>(full);
        if (frac > 1e-6 && full < samples) {  // 画到一半的那一段
            const Vec2 a = pts[static_cast<std::size_t>(full)];
            const Vec2 b = pts[static_cast<std::size_t>(full) + 1];
            const float f = static_cast<float>(frac);
            dl.line(a, Vec2{a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f}, width, col);
        }

        if (!ghost && findProp(n, "cursor") != nullptr) {
            const double cu = std::clamp(numOr(n, "cursor", 0.0, c), 0.0, 1.0);
            double px = 0.0;
            double py = 0.0;
            if (!curveCoord(n, "x", cu, c, error, px)) return false;
            if (!curveCoord(n, "y", cu, c, error, py)) return false;
            const double r = std::max(0.5, numOr(n, "cursor-size", 9.0, c));
            const Color cc =
                withAlpha(colorOr(n, "cursor-color", ColorRole::Accent2, c), l.alpha);
            dl.ellipse({static_cast<float>(px - r), static_cast<float>(py - r),
                        static_cast<float>(2.0 * r), static_cast<float>(2.0 * r)},
                       cc);
            const double hole = std::clamp(numOr(n, "cursor-hole", 0.44, c), 0.0, 1.0);
            if (hole > 0.0) {
                const double hr = r * hole;
                dl.ellipse({static_cast<float>(px - hr), static_cast<float>(py - hr),
                            static_cast<float>(2.0 * hr), static_cast<float>(2.0 * hr)},
                           withAlpha(c.th.bg, l.alpha));
            }
        }
        dl.popTransform();
        return true;
    }

    // ---- grid（封闭节点：一次调用，C++ 里摊开成一堆线）----
    if (n.type == "grid") {
        const double step = numOr(n, "step", 48.0, c);
        if (!(step > 0.0)) {
            error = failNode(n, "`step` 要大于 0（现在是 0，画不出网格）");
            return false;
        }
        const double nx = std::floor(static_cast<double>(l.size.x) / step) + 1.0;
        const double ny = std::floor(static_cast<double>(l.size.y) / step) + 1.0;
        if (nx + ny > 20000.0) {
            error = failNode(n, "`step` 太小了：一个网格节点要画 " +
                                    std::to_string(static_cast<long long>(nx + ny)) + " 条线");
            return false;
        }
        const float width = widthOr(n, "width", WidthRole::Hair, c);
        const Color col = ghost ? ghostColor(c.th, l.alpha)
                                : withAlpha(colorOr(n, "color", ColorRole::InkDim, c), l.alpha);
        dl.pushTransform(world);
        for (double x = 0.0; x <= static_cast<double>(l.size.x) + 0.5; x += step) {
            dl.line(Vec2{static_cast<float>(x), 0.0f},
                    Vec2{static_cast<float>(x), l.size.y}, width, col);
        }
        for (double y = 0.0; y <= static_cast<double>(l.size.y) + 0.5; y += step) {
            dl.line(Vec2{0.0f, static_cast<float>(y)},
                    Vec2{l.size.x, static_cast<float>(y)}, width, col);
        }
        dl.popTransform();
        return true;
    }

    // ---- ticks（刻度：沿一根轴等距的短线段）----
    if (n.type == "ticks") {
        const bool alongY = wordValue(n, "axis", "x", c) == "y";
        const double count = std::floor(numOr(n, "count", 0.0, c));
        const double step = numOr(n, "step", 0.0, c);
        const double length = numOr(n, "length", 7.0, c);
        if (count <= 0.0) {
            error = failNode(n, "`count` 要大于 0");
            return false;
        }
        if (count > 10000.0) {
            error = failNode(n, "`count` 超过 10000 了");
            return false;
        }
        if (step == 0.0) {
            error = failNode(n, "`step` 不能是 0");
            return false;
        }
        const float width = widthOr(n, "width", WidthRole::Hair, c);
        const Color col = ghost ? ghostColor(c.th, l.alpha)
                                : withAlpha(colorOr(n, "color", ColorRole::InkDim, c), l.alpha);
        dl.pushTransform(world);
        for (long long i = 0; i < static_cast<long long>(count); ++i) {
            const double d = static_cast<double>(i) * step;
            if (alongY) {
                dl.line(Vec2{0.0f, static_cast<float>(d)}, Vec2{static_cast<float>(length),
                                                                static_cast<float>(d)},
                        width, col);
            } else {
                dl.line(Vec2{static_cast<float>(d), 0.0f}, Vec2{static_cast<float>(d),
                                                                static_cast<float>(length)},
                        width, col);
            }
        }

        // 刻度数字：和刻度同一套几何（`ticks` 自己知道每根在哪），所以标签也在这里画。
        // 值 = label-start + label-step * i，模板复用文字模板（`{v}` 是这根刻度的值）。
        // 位置：落在刻度**末端**再出去 label-gap；gap 写负数就翻到另一侧（P1 的数字在尺子上方）。
        if (flagOr(n, "tick-labels", false, c)) {
            const PropDecl* fmtProp = findProp(n, "tick-format");
            const std::string pattern =
                fmtProp != nullptr ? fmtProp->track.constant.text : std::string("{v:.0f}");
            const double labelStart = numOr(n, "tick-start", 0.0, c);
            const double labelStep = numOr(n, "tick-step", 1.0, c);
            const float gap = static_cast<float>(numOr(n, "tick-gap", 10.0, c));
            const float labelSize = static_cast<float>(numOr(n, "tick-size", 18.0, c));
            const Color labelCol = ghost ? ghostColor(c.th, l.alpha)
                                         : withAlpha(colorOr(n, "tick-color", ColorRole::InkDim, c),
                                                     l.alpha);
            const std::string labelFamily = familyFromWord(
                wordValue(n, "tick-font", "mono", c), c.th);
            const float out = gap >= 0.0f ? static_cast<float>(length) + gap : gap;
            for (long long i = 0; i < static_cast<long long>(count); ++i) {
                const double d = static_cast<double>(i) * step;
                TextVars vars;
                vars.t = c.t;
                vars.frame = c.frame;
                vars.fps = c.fps;
                vars.value = labelStart + labelStep * static_cast<double>(i);
                vars.hasValue = true;
                std::string err;
                const std::string text = expandTextTemplate(pattern, vars, err);
                if (!err.empty()) {
                    error = failNode(n, err);
                    dl.popTransform();
                    return false;
                }
                if (text.empty()) continue;
                // 轴 x：刻度朝 +y，标签在下、居中；轴 y：刻度朝 +x，标签在右、垂直居中。
                // gap 为负时 out 是负数，锚点翻到另一侧 —— 「尺子上方写数字」就是这个。
                const Vec2 at = alongY ? Vec2{out, static_cast<float>(d)}
                                       : Vec2{static_cast<float>(d), out};
                const int anchorX = alongY ? (gap >= 0.0f ? 0 : 2) : 1;
                const int anchorY = alongY ? 1 : (gap >= 0.0f ? 0 : 2);
                dl.textAnchored(Rect{at.x, at.y, 0.0f, 0.0f}, text, labelSize, labelCol,
                                labelFamily, 0, 0, anchorX, anchorY, true);
            }
        }
        dl.popTransform();
        return true;
    }

    // ---- plot（封闭节点：内建函数曲线 + 当前点 + 引导虚线）----
    if (n.type == "plot") {
        const std::string fn = wordValue(n, "fn", "sin", c);
        const double amp = numOr(n, "amp", 1.0, c);
        const double cycles = numOr(n, "cycles", 1.0, c);
        const double phase = numOr(n, "phase", 0.0, c);
        const double baseline = std::clamp(numOr(n, "baseline", 0.5, c), 0.0, 1.0);
        const long long segments = std::clamp<long long>(
            static_cast<long long>(numOr(n, "samples", 120.0, c)), 2, 4096);
        const float width = widthOr(n, "width", WidthRole::Body, c);
        const Color col = ghost ? ghostColor(c.th, l.alpha)
                                : withAlpha(colorOr(n, "color", ColorRole::Accent, c), l.alpha);

        const auto curveY = [&](double u) {
            const double s = fn == "cos" ? std::cos(2.0 * kPi * cycles * u + phase)
                                         : std::sin(2.0 * kPi * cycles * u + phase);
            return static_cast<double>(l.size.y) * baseline + amp * s;
        };
        const auto curveX = [&](double u) { return static_cast<double>(l.size.x) * u; };

        dl.pushTransform(world);
        for (long long i = 1; i <= segments; ++i) {
            const double u0 = static_cast<double>(i - 1) / static_cast<double>(segments);
            const double u1 = static_cast<double>(i) / static_cast<double>(segments);
            dl.line(Vec2{static_cast<float>(curveX(u0)), static_cast<float>(curveY(u0))},
                    Vec2{static_cast<float>(curveX(u1)), static_cast<float>(curveY(u1))}, width,
                    col);
        }

        if (!ghost) {
            if (findProp(n, "cursor") != nullptr) {
                const double u = std::clamp(numOr(n, "cursor", 0.0, c), 0.0, 1.0);
                const double px = curveX(u);
                const double py = curveY(u);
                const double r = std::max(0.5, numOr(n, "cursor-size", 9.0, c));

                // 引导虚线：从当前点往盒底，段长 9 / 间隔 9（poster 的竖虚线就是它）
                if (flagOr(n, "guide", false, c)) {
                    const double ga = std::clamp(numOr(n, "guide-alpha", 0.65, c), 0.0, 1.0);
                    const Color gc = withAlpha(colorOr(n, "guide-color", ColorRole::InkDim, c),
                                               l.alpha * ga);
                    const double y0 = py + r + 3.0;
                    const double y1 = static_cast<double>(l.size.y);
                    if (y1 > y0) {
                        emitDashed(dl, Vec2{static_cast<float>(px), static_cast<float>(y0)},
                                   Vec2{static_cast<float>(px), static_cast<float>(y1)}, 9.0, 9.0,
                                   c.th.hair, gc);
                    }
                }

                const Color curCol = withAlpha(colorOr(n, "cursor-color", ColorRole::Accent2, c),
                                               l.alpha);
                dl.ellipse({static_cast<float>(px - r), static_cast<float>(py - r),
                            static_cast<float>(2.0 * r), static_cast<float>(2.0 * r)},
                           curCol);

                // 内孔：用背景色挖一个洞，看起来就是一个环（"当前点"的记号）
                const double hole = std::clamp(numOr(n, "cursor-hole", 0.44, c), 0.0, 1.0);
                if (hole > 0.0) {
                    const double hr = r * hole;
                    dl.ellipse({static_cast<float>(px - hr), static_cast<float>(py - hr),
                                static_cast<float>(2.0 * hr), static_cast<float>(2.0 * hr)},
                               withAlpha(c.th.bg, l.alpha));
                }
            }
        }
        dl.popTransform();
        return true;
    }

    error = failNode(n, "这个类型还没有求值器");
    return false;
}

bool wantsGhost(const NodeDecl& n, const Ctx& c) {
    if (!c.th.misregistration) return false;

    BleedMode mode = BleedMode::Auto;
    if (const PropDecl* p = findProp(n, "bleed")) {
        const std::string w = sampleWord(p->track, c.t);
        mode = w == "off" ? BleedMode::Off : (w == "on" ? BleedMode::On : BleedMode::Auto);
    }
    if (mode == BleedMode::Off) return false;
    if (mode == BleedMode::On) return true;
    // auto：只有 text 才自动套印，而且只给大字（小字加 1px 偏移就只是糊）
    if (n.type != "text") return false;
    const double size = numOr(n, "font-size", 18.0, c);
    return size >= static_cast<double>(c.th.misregMinSize);
}

bool isGhostCapable(const std::string& type) {
    return type == "rect" || type == "roundrect" || type == "ellipse" || type == "line" ||
           type == "text" || type == "curve" || type == "plot";
}

Mat3x2 cameraMatrix(const SceneDecl& s, const EvalParams& p) {
    const double sx = static_cast<double>(p.renderW) / s.canvasW;
    const double sy = static_cast<double>(p.renderH) / s.canvasH;
    const double scale = std::min(sx, sy);
    const double ox = (static_cast<double>(p.renderW) - s.canvasW * scale) * 0.5;
    const double oy = (static_cast<double>(p.renderH) - s.canvasH * scale) * 0.5;
    // 先缩放、再平移到画面中间：偏移量是**像素**，不能跟着缩放走。
    // （`Mat3x2` 的乘法约定是「先左后右」，所以 `scale * translate` 才是这个意思。
    //  写成 `translate * scale` 时，16:9 输出看不出问题（偏移是 0），
    //  一换方图/竖版内容就贴到一边去 —— poster.cpp / testcard.cpp 里踩过同一条。）
    return Mat3x2::scale(static_cast<float>(scale), static_cast<float>(scale)) *
           Mat3x2::translate(Vec2{static_cast<float>(ox), static_cast<float>(oy)});
}

}  // namespace

bool evaluateScene(const SceneDecl& scene, const EvalParams& params, DrawList& out,
                   std::string& error, EvalStats* stats) {
    error.clear();
    const Theme& theme = params.theme != nullptr ? *params.theme : defaultTheme();

    Ctx c{theme, static_cast<double>(params.frame) / params.fps, params.frame, params.fps,
          params.metrics};
    const Mat3x2 camera = cameraMatrix(scene, params);

    out.clear();

    // 材质层（中心提亮 / 噪点 / 暗角）属于主题，不属于场景：换 --theme 它会自己变。
    // 必须在相机变换之后画，这样质感跟着分辨率一起缩放。
    out.pushTransform(camera);
    drawBackdrop(out, theme);
    out.popTransform();

    std::vector<Leaf> leaves;
    leaves.reserve(64);
    for (const NodeDecl& n : scene.children) collect(n, Mat3x2::identity(), 1.0, c, leaves);
    if (!c.error.empty()) {  // 变换 / 图层 / 可见性上的表达式出错
        error = c.error;
        return false;
    }

    std::stable_sort(leaves.begin(), leaves.end(), [](const Leaf& a, const Leaf& b) {
        if (a.layer != b.layer) return a.layer < b.layer;
        if (a.z != b.z) return a.z < b.z;
        return a.order < b.order;
    });

    if (leaves.size() > 200000) {
        error = "节点数超过上限 200000";
        return false;
    }

    const float mis = theme.misregistration ? theme.misregOffset : 0.0f;
    for (const Leaf& leaf : leaves) {
        // 这一圈记「这个节点贡献了几条指令」：进/出各取一次表长，差值就是它。
        // 同一个节点可能有多张 leaf（例如被 repeat 展开过），所以按节点指针累加。
        const std::size_t before = out.cmds().size();
        if (theme.misregistration && isGhostCapable(leaf.node->type) && wantsGhost(*leaf.node, c)) {
            const Mat3x2 ghostDesign =
                leaf.toDesign * Mat3x2::translate(Vec2{-mis, -mis});
            if (!emitLeaf(leaf, ghostDesign * camera, true, c, out, error)) return false;
        }
        if (!emitLeaf(leaf, leaf.toDesign * camera, false, c, out, error)) return false;
        if (!c.error.empty()) {  // 几何/文字模板/表达式上的错误
            error = c.error;
            return false;
        }
        if (stats != nullptr) {
            const long long n = static_cast<long long>(out.cmds().size() - before);
            bool merged = false;
            for (auto& entry : stats->perNode) {
                if (entry.first == leaf.node) {
                    entry.second += n;
                    merged = true;
                    break;
                }
            }
            if (!merged) stats->perNode.emplace_back(leaf.node, n);
        }
    }

    if (out.cmds().size() > 200000) {
        error = "这一帧要画 " + std::to_string(out.cmds().size()) + " 条指令，超过上限 200000";
        return false;
    }
    if (stats != nullptr) {
        stats->totalCommands = static_cast<long long>(out.cmds().size());
    }
    return true;
}

}  // namespace scene
}  // namespace mf
