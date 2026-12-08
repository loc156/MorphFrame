#pragma once

// ===========================================================================
// renderer_d2d.hpp —— Direct2D 离屏渲染后端
// ===========================================================================
//
// 这一层的形状和 remix 的 ui_v1_renderer 是同一个思路，只是这里只做离屏：
//
//   场景/脚本 ──> DrawList ──> Renderer::render() ──> PixelBuffer（BGRA 字节）
//                                    │
//                                    └─ 内部：DIB 位图 + 内存 DC + D2D DC 渲染目标
//
// 关键概念（学 D2D 要记住的就这几条）：
//
//   · ID2D1Factory        「工厂」，进程里只需要一个，创建各种资源，贵。
//   · ID2D1RenderTarget   「画布」，所有绘制调用都发到它身上。
//                         它可以是窗口（HwndRenderTarget），也可以是内存（DC/Bitmap）。
//                         **同一份绘制代码，换个 target 就能从「预览」变成「存盘」**。
//   · ID2D1Brush          「画笔」，实色笔只要一支，改颜色用 SetColor，别每笔 Create。
//   · IDWriteFactory      「排版工厂」，负责字体、字号、对齐、字形。
//   · 预乘 alpha           D2D 内部用预乘（premultiplied）颜色。本后端在
//                         不透明背景下工作，最后会把 alpha 强制刷成 255，
//                         所以对外永远是「非预乘 sRGB」，不需要调用方操心。
//
// 头文件里**不出现 Windows 类型**：D2D 接口用前置声明挡住，实现全在 .cpp。
// ===========================================================================

#include <cstdint>
#include <map>
#include <tuple>
#include <utility>
#include <string>
#include <vector>

#include "draw_list.hpp"

struct ID2D1Factory;
struct ID2D1RenderTarget;
struct ID2D1HwndRenderTarget;
struct ID2D1SolidColorBrush;
struct ID2D1StrokeStyle;
struct ID2D1DeviceContext;
struct ID2D1Image;
struct ID2D1Brush;
struct ID2D1Bitmap;
struct IDWriteFactory;
struct IDWriteTextFormat;

namespace mf {

// 一帧的像素结果：BGRA、行优先、top-down、**非预乘**、alpha 恒为 255。
struct PixelBuffer {
    int width = 0;
    int height = 0;
    int stride = 0;  // 字节，通常 = width * 4
    std::vector<std::uint8_t> bgra;

    std::size_t byteSize() const { return static_cast<std::size_t>(stride) * height; }
};

class Renderer {
public:
    Renderer() = default;
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    // 建 D2D / DWrite 工厂。进程里只调一次。
    bool init(std::string& error);
    void shutdown();
    bool ready() const { return factory_ != nullptr && dwrite_ != nullptr; }

    // 把一帧指令表画成像素。内部每次新建 DIB 和渲染目标（便宜），
    // 工厂和排版缓存复用（贵）。这样帧与帧之间不会有状态泄漏。
    //
    // software = true 走 WARP（D2D 自带的软件光栅）：慢一些，但不依赖显卡驱动，
    // 换机器输出也基本一致 —— 以后做「可复现导出」时用得上。
    bool render(const DrawList& dl, int widthPx, int heightPx, Color background,
                PixelBuffer& out, std::string& error, bool software = false);

    // v1 的 blur 通道：给一个设备上下文，带 `Cmd.blur` 的指令就渲染进命令列表再套高斯模糊，
    // 然后合成回来（附录 D·D2）。不给（nullptr）时 blur 指令按普通指令画 —— 老路径一个字节都不变。
    bool paintWithEffects(ID2D1DeviceContext* dc, const DrawList& dl, std::string& error);

    // 定位时用的信息，出问题时打日志。
    const std::string& lastStats() const { return stats_; }

    // ---- 窗口预览（第 2 步的播放器用）----
    //
    // 和第 1 条约定配套：**同一张 DrawList，换一个 target 就能从「存盘」变成「预览」**。
    // 差别只在渲染目标：导出用内存 DC，窗口用 HwndRenderTarget；绘制代码是同一份
    // （paint()）。所以预览和导出不会各画各的。
    //
    // hwnd 就是 HWND，这里写成 void* 是为了头文件里不出现 Windows 类型。
    bool createWindowTarget(void* hwnd, int widthPx, int heightPx, std::string& error);
    void destroyWindowTarget();
    bool hasWindowTarget() const { return window_ != nullptr; }
    bool resizeWindowTarget(int widthPx, int heightPx, std::string& error);

    // 画一帧到窗口：Clear(background) → scene → hud（可选，可以是 nullptr）。
    // 返回 false 时 error 里是什么原因（设备丢失会顺手释放 target，下一帧重建即可）。
    // 预览里画**已经渲染好的像素**（v1 的 blur 场景走这条：设备上下文出图 → 贴到窗口上）。
    // 和 drawWindow 的区别只有一个：画面不是重新画一遍，而是从一张 BGRA 位图贴上来。
    bool drawWindowPixels(const PixelBuffer& frame, const DrawList* hud, Color background,
                          std::string& error);

    bool drawWindow(const DrawList& scene, const DrawList* hud, Color background,
                    std::string& error);

    // 量一段文字有多宽（像素）。公式排版要用：分数要对齐、上标要贴边，
    // 没有真宽度就只能瞎猜。italic = 数学变量用斜体。
    // family 默认 Segoe UI（公式和界面正文都用它）；编辑器量代码区的字宽时传等宽字体名。
    float measureText(std::string_view utf8, float sizePx, bool italic,
                      std::string_view family = "Segoe UI");

private:
    // 把指令表画到任意 D2D 渲染目标上（两种 target 共用这一份）。
    // 调用方负责 BeginDraw / EndDraw。
    bool paint(ID2D1RenderTarget* rt, const DrawList& dl, std::string& error);
    bool paintInternal(ID2D1RenderTarget* rt, const DrawList& dl, ID2D1DeviceContext* effects,
                       std::string& error);
    // 一条 blur 指令：画进命令列表 → 高斯模糊 → DrawImage 合成回主目标。
    bool drawBlurred(ID2D1DeviceContext* dc, ID2D1Image* mainTarget, const Cmd& cmd,
                     const std::vector<ClipShape>* clips, std::string& error);
    struct FormatKey {
        std::string family;
        int size = 16;  // 取整到像素，避免缓存里塞满 16.0001 这种浮点尾巴
        int align = 0;
        int valign = 0;
        int weight = 400;
        int italic = 0;
        // 0 = 按盒子宽度折行（场景的 `size` 是「排版盒」，要保留这个语义）
        // 1 = 不折行（界面文字：面板一窄就折行，折出来的那半行会画到下一行上）
        int nowrap = 0;
        // v1：uniform 行距（像素）。0 = 用字体自然行高。取整进 key，避免缓存被浮点尾巴撑爆。
        int lineSpacing = 0;

        bool operator<(const FormatKey& o) const {
            if (family != o.family) return family < o.family;
            if (size != o.size) return size < o.size;
            if (align != o.align) return align < o.align;
            if (valign != o.valign) return valign < o.valign;
            if (weight != o.weight) return weight < o.weight;
            if (italic != o.italic) return italic < o.italic;
            return lineSpacing < o.lineSpacing;
        }
    };

    IDWriteTextFormat* formatFor(const FormatKey& key, std::string& error);
    // v1 的 cap / join（§A3）：按 (cap, join) 缓存，dash 在求值层拆段，这里不需要虚线样式。
    // 描边样式按「工厂 + cap/join」缓存：v1 的设备上下文和老的工厂不是同一个工厂，
    // 样式对象不能跨工厂混用（混了就是 D2DERR_WRONG_FACTORY）。
    ID2D1StrokeStyle* strokeStyleFor(ID2D1Factory* factory, int cap, int join, std::string& error);
    void drawCmd(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const Cmd& cmd,
                 const std::vector<ClipShape>* clips, std::string& error);

    ID2D1Factory* factory_ = nullptr;
    IDWriteFactory* dwrite_ = nullptr;
    ID2D1HwndRenderTarget* window_ = nullptr;
    std::map<std::tuple<ID2D1Factory*, int, int>, ID2D1StrokeStyle*> strokes_;
    ID2D1Bitmap* windowBitmap_ = nullptr;  // 预览贴图（按尺寸复用，见 shutdown 释放）
    int windowBitmapSize_ = 0;
    int windowBitmapSizeH_ = 0;
    std::map<FormatKey, IDWriteTextFormat*> formats_;
    std::string stats_;
    int clipDepth_ = 0;  // 每帧清零：push/pop 不平衡时不至于把裁剪漏到下一帧
};

}  // namespace mf
