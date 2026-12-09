// ===========================================================================
// renderer_d2d.cpp —— Direct2D 离屏后端的实现
// ===========================================================================
//
// 这是整个引擎里唯一 include <d2d1.h> / <dwrite.h> 的地方之一（另一个是 image_io）。
// 也就是说：**换渲染后端只需要重写这两个 .cpp**，上层一行不用改。
//
// 一次 render() 的完整动作序列：
//
//   CreateDIBSection        在内存里要一块 BGRA 位图（我们自己能读的那种）
//   CreateCompatibleDC + SelectObject   给它配一个内存 DC（GDI 里「画的表面」就是 DC）
//   CreateDCRenderTarget + BindDC       D2D 把这块位图当作画布
//   BeginDraw / Clear / 逐条指令 / EndDraw
//   memcpy 到 PixelBuffer，强制 alpha=255
//   释放顺序：D2D 资源 → DC → 位图
//
// 两个必须记住的坑：
//   · DIB 的 biHeight 要给**负数**才是 top-down；给正数会上下翻转，且症状是
//     「图能出来但反了」，很容易以为是 PNG 编码器的问题。
//   · D2D 内部用预乘 alpha。我们画在不透明背景上，所以每个像素最终 alpha 都是
//     1.0，RGB 也就等于非预乘值；最后再统一刷一遍 255 兜底。
// ===========================================================================

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <d2d1.h>
#include <d2d1_1.h>
#include <d2d1helper.h>
#include <d2derr.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>

#include "renderer_d2d.hpp"

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")

using Microsoft::WRL::ComPtr;

namespace mf {
namespace {

// 1 DIP = 1 像素。以后接上「世界单位 → 像素」的相机，换算统一由变换矩阵承担，
// 这里就固定 96，不做 DPI 自适应。
constexpr float kDpi = 96.0f;

D2D1_COLOR_F toD2D(const Color& c) { return D2D1::ColorF(c.r, c.g, c.b, c.a); }

D2D1_MATRIX_3X2_F toD2D(const Mat3x2& m) {
    D2D1_MATRIX_3X2_F r;
    r.m11 = m.m11;
    r.m12 = m.m12;
    r.m21 = m.m21;
    r.m22 = m.m22;
    r.dx = m.dx;
    r.dy = m.dy;
    return r;
}

D2D1_RECT_F toD2D(const Rect& b) { return D2D1::RectF(b.x, b.y, b.right(), b.bottom()); }

std::string hrText(const char* what, HRESULT hr) {
    char buf[192];
    std::snprintf(buf, sizeof buf, "%s 失败（HRESULT 0x%08lX）", what,
                  static_cast<unsigned long>(hr));
    return buf;
}

std::wstring widen(const std::string& utf8) {
    if (utf8.empty()) return std::wstring();
    const int n = ::MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                                        nullptr, 0);
    if (n <= 0) return std::wstring();
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), w.data(), n);
    return w;
}

// 内存位图 + 内存 DC。析构负责回收，避免中途 return 漏掉资源。
struct DibSurface {
    HDC dc = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ oldBmp = nullptr;
    void* bits = nullptr;
    int width = 0;
    int height = 0;
    int stride = 0;

    ~DibSurface() { destroy(); }

    bool create(int w, int h, std::string& error) {
        BITMAPINFO bmi = {};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h;  // 负数 = top-down
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        HDC screen = ::GetDC(nullptr);
        bmp = ::CreateDIBSection(screen, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        dc = ::CreateCompatibleDC(screen);
        if (screen != nullptr) ::ReleaseDC(nullptr, screen);

        if (bmp == nullptr || dc == nullptr || bits == nullptr) {
            error = "创建 DIB 位图失败（可能是尺寸太大）";
            return false;
        }
        oldBmp = ::SelectObject(dc, bmp);
        width = w;
        height = h;
        stride = w * 4;
        return true;
    }

    void destroy() {
        if (dc != nullptr && oldBmp != nullptr) ::SelectObject(dc, oldBmp);
        if (bmp != nullptr) ::DeleteObject(bmp);
        if (dc != nullptr) ::DeleteDC(dc);
        dc = nullptr;
        bmp = nullptr;
        oldBmp = nullptr;
        bits = nullptr;
    }
};

DWRITE_TEXT_ALIGNMENT toAlign(int v) {
    switch (v) {
        case 1: return DWRITE_TEXT_ALIGNMENT_CENTER;
        case 2: return DWRITE_TEXT_ALIGNMENT_TRAILING;
        default: return DWRITE_TEXT_ALIGNMENT_LEADING;
    }
}

DWRITE_PARAGRAPH_ALIGNMENT toValign(int v) {
    switch (v) {
        case 1: return DWRITE_PARAGRAPH_ALIGNMENT_CENTER;
        case 2: return DWRITE_PARAGRAPH_ALIGNMENT_FAR;
        default: return DWRITE_PARAGRAPH_ALIGNMENT_NEAR;
    }
}

constexpr int kNoiseSize = 256;

}  // namespace

Renderer::~Renderer() { shutdown(); }

bool Renderer::init(std::string& error) {
    if (ready()) return true;

    // 单线程工厂：我们只在渲染线程用它。多线程渲染时每个线程各建一个工厂，
    // 或者改用 D2D1_FACTORY_TYPE_MULTI_THREADED（有锁开销）。
    HRESULT hr = ::D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &factory_);
    if (FAILED(hr) || factory_ == nullptr) {
        error = hrText("D2D1CreateFactory", hr);
        return false;
    }

    hr = ::DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                               reinterpret_cast<IUnknown**>(&dwrite_));
    if (FAILED(hr) || dwrite_ == nullptr) {
        error = hrText("DWriteCreateFactory", hr);
        return false;
    }
    return true;
}

void Renderer::shutdown() {
    destroyWindowTarget();
    for (auto& kv : formats_) {
        if (kv.second != nullptr) kv.second->Release();
    }
    formats_.clear();
    if (windowBitmap_ != nullptr) {
        windowBitmap_->Release();
        windowBitmap_ = nullptr;
    }
    windowBitmapSize_ = 0;
    windowBitmapSizeH_ = 0;
    for (auto& kv : strokes_) {
        if (kv.second != nullptr) kv.second->Release();
    }
    strokes_.clear();
    if (dwrite_ != nullptr) {
        dwrite_->Release();
        dwrite_ = nullptr;
    }
    if (factory_ != nullptr) {
        factory_->Release();
        factory_ = nullptr;
    }
}

bool Renderer::render(const DrawList& dl, int widthPx, int heightPx, Color background,
                      PixelBuffer& out, std::string& error, bool software) {
    if (!ready()) {
        error = "渲染器未初始化";
        return false;
    }
    if (widthPx <= 0 || heightPx <= 0) {
        error = "输出尺寸非法";
        return false;
    }

    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();
    auto msBetween = [](Clock::time_point a, Clock::time_point b) {
        return static_cast<long long>(
            std::chrono::duration_cast<std::chrono::microseconds>(b - a).count() / 1000);
    };

    DibSurface surface;
    if (!surface.create(widthPx, heightPx, error)) return false;
    const auto t1 = Clock::now();

    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        software ? D2D1_RENDER_TARGET_TYPE_SOFTWARE : D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), kDpi,
        kDpi);

    ComPtr<ID2D1DCRenderTarget> rt;
    HRESULT hr = factory_->CreateDCRenderTarget(&props, rt.GetAddressOf());
    if (FAILED(hr) || !rt) {
        error = hrText("CreateDCRenderTarget", hr);
        return false;
    }

    const RECT rc = {0, 0, widthPx, heightPx};
    hr = rt->BindDC(surface.dc, &rc);
    if (FAILED(hr)) {
        error = hrText("BindDC", hr);
        return false;
    }
    const auto t2 = std::chrono::steady_clock::now();

    // 文字用灰度抗锯齿，不用 ClearType：ClearType 依赖具体的亚像素排列，
    // 在离屏位图上既不准也不可复现，做视频时还会导致缩放后出现彩边。
    // （这套设置现在统一在 paint() 里，窗口预览走同一条路。）
    rt->BeginDraw();
    rt->Clear(toD2D(background));
    if (!paint(rt.Get(), dl, error)) {
        rt->EndDraw();
        return false;
    }
    hr = rt->EndDraw();
    if (!error.empty()) return false;
    if (FAILED(hr)) {
        error = hrText("EndDraw", hr);
        return false;
    }
    const auto t3 = std::chrono::steady_clock::now();

    // 拷出来。必须在 surface 析构之前。
    out.width = widthPx;
    out.height = heightPx;
    out.stride = surface.stride;
    const std::size_t bytes = static_cast<std::size_t>(surface.stride) * heightPx;
    out.bgra.resize(bytes);
    std::memcpy(out.bgra.data(), surface.bits, bytes);

    // 兜底：把 alpha 统一刷成 255。这样对外永远是「不透明 BGRA」，
    // PNG 编码和以后的 ffmpeg 管道都不用再关心预乘。
    for (std::size_t i = 3; i < bytes; i += 4) out.bgra[i] = 255;

    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - t0)
                        .count();
    const auto t4 = Clock::now();
    char buf[256];
    std::snprintf(buf, sizeof buf,
                  "%dx%d / %d 条指令 / %lld ms〔表面 %lld · 目标 %lld · 绘制 %lld · 回读 %lld〕",
                  widthPx, heightPx, static_cast<int>(dl.cmds().size()),
                  static_cast<long long>(ms), msBetween(t0, t1), msBetween(t1, t2),
                  msBetween(t2, t3), msBetween(t3, t4));
    stats_ = buf;
    return true;
}

// ---------------------------------------------------------------------------
// 公共绘制路径：一张 DrawList → 任意 D2D 渲染目标
// ---------------------------------------------------------------------------
// 导出（内存 DC）和窗口预览（HwndRenderTarget）都走这里，所以两者不会画出两套东西。
// 调用方负责 BeginDraw / Clear / EndDraw；这里只管指令。
// d2d1effects.h 里没有高斯模糊的 CLSID（它只在第三方的 effect 头里），本地定一份。
// 属性号来自 D2D1_GAUSSIANBLUR_PROP：0 = 标准差，2 = 边缘模式。
namespace {
const GUID kCLSID_D2D1GaussianBlur = {0x1feb6d69,
                                      0x2fe6,
                                      0x4ac9,
                                      {0x8c, 0x58, 0x1d, 0x7f, 0x93, 0xe7, 0xa6, 0xa5}};
constexpr UINT32 kGaussianBlurStdDev = 0;
constexpr UINT32 kGaussianBlurBorderMode = 2;
}  // namespace

bool Renderer::paint(ID2D1RenderTarget* rt, const DrawList& dl, std::string& error) {
    return paintInternal(rt, dl, nullptr, error);
}

bool Renderer::paintWithEffects(ID2D1DeviceContext* dc, const DrawList& dl, std::string& error) {
    return paintInternal(dc, dl, dc, error);
}

bool Renderer::paintInternal(ID2D1RenderTarget* rt, const DrawList& dl, ID2D1DeviceContext* effects,
                             std::string& error) {
    if (rt == nullptr) {
        error = "渲染目标为空";
        return false;
    }
    // 文字用灰度抗锯齿，不用 ClearType：依赖亚像素排列的渲染在离屏位图上既不准也不
    // 可复现，做视频时缩放后还会出现彩边。窗口预览故意和导出用同一套设置。
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    // 一支实色笔，全场复用，只改颜色。每笔都 CreateSolidColorBrush 是新手常见浪费。
    ComPtr<ID2D1SolidColorBrush> brush;
    const HRESULT hr = rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f),
                                                 brush.GetAddressOf());
    if (FAILED(hr) || !brush) {
        error = hrText("CreateSolidColorBrush", hr);
        return false;
    }
    clipDepth_ = 0;
    if (effects == nullptr) {
        for (const Cmd& cmd : dl.cmds()) {
            drawCmd(rt, brush.Get(), cmd, &dl.clips(), error);
            if (!error.empty()) break;
        }
    } else {
        // 带 effect 时没法把整帧放在一个 BeginDraw 里：模糊要求"把目标切到命令列表"，
        // 所以按「连续的非模糊段」成批，模糊指令单独处理（每段一次 BeginDraw/EndDraw）。
        ComPtr<ID2D1Image> mainTarget;
        effects->GetTarget(mainTarget.GetAddressOf());
        const std::vector<Cmd>& cmds = dl.cmds();
        std::size_t i = 0;
        while (i < cmds.size() && error.empty()) {
            if (cmds[i].blur > 0.0f) {
                drawBlurred(effects, mainTarget.Get(), cmds[i], &dl.clips(), error);
                ++i;
                continue;
            }
            std::size_t j = i;
            effects->BeginDraw();  // BeginDraw 不返回 HRESULT，出错从 EndDraw 报
            while (j < cmds.size() && cmds[j].blur <= 0.0f) {
                drawCmd(rt, brush.Get(), cmds[j], &dl.clips(), error);
                if (!error.empty()) break;
                ++j;
            }
            const HRESULT endHr = effects->EndDraw();
            if (FAILED(endHr) && error.empty()) error = hrText("EndDraw", endHr);
            i = j;
        }
    }
    // 列表里 push 了没 pop（写错的时候）：收尾补齐，别让裁剪漏到下一帧
    while (clipDepth_ > 0) {
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        rt->PopAxisAlignedClip();
        --clipDepth_;
    }
    return error.empty();
}

bool Renderer::createWindowTarget(void* hwnd, int widthPx, int heightPx, std::string& error) {
    if (!ready()) {
        error = "渲染器未初始化";
        return false;
    }
    if (hwnd == nullptr || widthPx <= 0 || heightPx <= 0) {
        error = "窗口句柄或尺寸非法";
        return false;
    }
    destroyWindowTarget();

    const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), kDpi, kDpi);

    // PRESENT_OPTIONS_IMMEDIATELY：不排队等 vsync。拖进度条时「立刻看到」比不撕裂重要
    // （预览本来就是静止画面居多，逐帧步进也不会连播）。
    const D2D1_HWND_RENDER_TARGET_PROPERTIES wprops = D2D1::HwndRenderTargetProperties(
        static_cast<HWND>(hwnd),
        D2D1::SizeU(static_cast<UINT32>(widthPx), static_cast<UINT32>(heightPx)),
        D2D1_PRESENT_OPTIONS_IMMEDIATELY);

    const HRESULT hr = factory_->CreateHwndRenderTarget(props, wprops, &window_);
    if (FAILED(hr) || window_ == nullptr) {
        window_ = nullptr;
        error = hrText("CreateHwndRenderTarget", hr);
        return false;
    }
    return true;
}

void Renderer::destroyWindowTarget() {
    if (window_ != nullptr) {
        window_->Release();
        window_ = nullptr;
    }
}

bool Renderer::resizeWindowTarget(int widthPx, int heightPx, std::string& error) {
    if (window_ == nullptr) {
        error = "窗口渲染目标未创建";
        return false;
    }
    if (widthPx <= 0 || heightPx <= 0) return true;
    const HRESULT hr = window_->Resize(
        D2D1::SizeU(static_cast<UINT32>(widthPx), static_cast<UINT32>(heightPx)));
    if (FAILED(hr)) {
        error = hrText("Resize（窗口）", hr);
        return false;
    }
    return true;
}

// 量一段文字有多宽。公式排版专用（分数对齐、上标贴边都靠它）。
float Renderer::measureText(std::string_view utf8, float sizePx, bool italic,
                            std::string_view family) {
    if (dwrite_ == nullptr || sizePx <= 0.0f) return 0.0f;
    FormatKey key;
    key.family.assign(family.data(), family.size());
    key.size = static_cast<int>(sizePx + 0.5f);
    key.italic = italic ? 1 : 0;

    std::string error;
    IDWriteTextFormat* fmt = formatFor(key, error);
    if (fmt == nullptr) return 0.0f;

    const std::wstring text = widen(std::string(utf8));
    ComPtr<IDWriteTextLayout> layout;
    const HRESULT hr = dwrite_->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()),
                                                 fmt, 1.0e6f, 1.0e6f, layout.GetAddressOf());
    if (FAILED(hr) || !layout) return 0.0f;
    DWRITE_TEXT_METRICS metrics = {};
    if (FAILED(layout->GetMetrics(&metrics))) return 0.0f;
    return metrics.width;
}

bool Renderer::drawWindow(const DrawList& scene, const DrawList* hud, Color background,
                          std::string& error) {    if (window_ == nullptr) {
        error = "窗口渲染目标未创建";
        return false;
    }
    window_->BeginDraw();
    window_->Clear(toD2D(background));
    bool ok = paint(window_, scene, error);
    if (ok && hud != nullptr) ok = paint(window_, *hud, error);
    const HRESULT hr = window_->EndDraw();

    if (hr == D2DERR_RECREATE_TARGET) {
        // 驱动重置 / 远程桌面切换 / 显示器热插拔：把设备扔掉，下一帧重建。
        destroyWindowTarget();
        error = "窗口设备丢失（下一帧重建）";
        return false;
    }
    if (!ok) return false;
    if (FAILED(hr)) {
        error = hrText("EndDraw（窗口）", hr);
        return false;
    }
    return true;
}

bool Renderer::drawWindowPixels(const PixelBuffer& frame, const DrawList* hud, Color background,
                                std::string& error) {
    if (window_ == nullptr) {
        error = "窗口渲染目标未创建";
        return false;
    }
    if (frame.width <= 0 || frame.height <= 0) {
        error = "要贴的像素是空的";
        return false;
    }

    window_->BeginDraw();
    window_->Clear(toD2D(background));

    // 位图按窗口尺寸复用：每帧只是 CopyFromMemory（尺寸变了才重建）。
    if (windowBitmap_ == nullptr || windowBitmapSize_ != frame.width ||
        windowBitmapSizeH_ != frame.height) {
        if (windowBitmap_ != nullptr) {
            windowBitmap_->Release();
            windowBitmap_ = nullptr;
        }
        const D2D1_SIZE_U size = D2D1::SizeU(static_cast<UINT32>(frame.width),
                                            static_cast<UINT32>(frame.height));
        const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.0f, 96.0f);
        const HRESULT createHr =
            window_->CreateBitmap(size, frame.bgra.data(), static_cast<UINT32>(frame.stride), &props,
                                  &windowBitmap_);
        if (FAILED(createHr) || !windowBitmap_) {
            window_->EndDraw();
            error = hrText("CreateBitmap（预览贴图）", createHr);
            return false;
        }
        windowBitmapSize_ = frame.width;
        windowBitmapSizeH_ = frame.height;
    } else {
        const D2D1_RECT_U rect = D2D1::RectU(0, 0, static_cast<UINT32>(frame.width),
                                            static_cast<UINT32>(frame.height));
        const HRESULT copyHr = windowBitmap_->CopyFromMemory(&rect, frame.bgra.data(),
                                                             static_cast<UINT32>(frame.stride));
        if (FAILED(copyHr)) {
            window_->EndDraw();
            error = hrText("CopyFromMemory（预览贴图）", copyHr);
            return false;
        }
    }

    const D2D1_RECT_F dest = D2D1::RectF(0.0f, 0.0f, static_cast<float>(frame.width),
                                        static_cast<float>(frame.height));
    window_->DrawBitmap(windowBitmap_, dest, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);

    bool ok = true;
    if (hud != nullptr) ok = paint(window_, *hud, error);
    const HRESULT hr = window_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        destroyWindowTarget();
        error = "窗口设备丢失（下一帧重建）";
        return false;
    }
    if (!ok) return false;
    if (FAILED(hr)) {
        error = hrText("EndDraw（预览贴图）", hr);
        return false;
    }
    return true;
}
IDWriteTextFormat* Renderer::formatFor(const FormatKey& key, std::string& error) {
    auto it = formats_.find(key);
    if (it != formats_.end()) return it->second;

    const std::wstring family = widen(key.family);
    IDWriteTextFormat* fmt = nullptr;
    HRESULT hr = dwrite_->CreateTextFormat(
        family.c_str(), nullptr, DWRITE_FONT_WEIGHT_NORMAL,
        key.italic != 0 ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, static_cast<float>(key.size), L"zh-CN", &fmt);
    if (FAILED(hr) || fmt == nullptr) {
        error = hrText("CreateTextFormat（字体名可能不存在）", hr);
        return nullptr;
    }
    fmt->SetTextAlignment(toAlign(key.align));
    fmt->SetParagraphAlignment(toValign(key.valign));
    // 行距固定成字号，避免不同字体自带的行高把多行文本挤出盒子。
    // v1 的 `type.lineHeight`（cmd.lineHeight，0 = 用自然行高）会把它覆盖成 uniform：
    // 行距 = 字号 × lineHeight，这是 §B2·3 那条"第 k 行的 y 可以手算"的地基。
    if (key.lineSpacing > 0) {
        const float baseline = static_cast<float>(key.size) * 0.8f;
        fmt->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM,
                            static_cast<float>(key.lineSpacing), baseline);
    } else {
        fmt->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_DEFAULT, 0.0f, 0.0f);
    }
    // 界面文字不折行（盒子给窄了会折行，多出来的那半行画在下一行上）。
    // 场景里的 `text` 保留「按排版盒折行」的语义，所以这件事由指令自己说了算。
    if (key.nowrap != 0) fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    formats_.emplace(key, fmt);
    return fmt;
}

namespace {
// layer 的压栈必须配对：drawCmd 里出错会走很多早退路径，靠析构统一弹。
struct LayerGuard {
    ID2D1RenderTarget* rt = nullptr;
    int count = 0;
    ~LayerGuard() {
        for (int i = 0; i < count; ++i) rt->PopLayer();
    }
};

// v1 的裁剪几何（§10）：形状在局部坐标里，world 变换交给 maskTransform。
bool buildClipGeometry(ID2D1Factory* factory, const ClipShape& shape, ComPtr<ID2D1Geometry>& out,
                       std::string& error) {
    HRESULT hr = E_FAIL;
    switch (shape.kind) {
        case ClipShape::Kind::Rect: {
            if (shape.radius > 0.0f) {
                ComPtr<ID2D1RoundedRectangleGeometry> geo;
                hr = factory->CreateRoundedRectangleGeometry(
                    D2D1::RoundedRect(toD2D(shape.box), shape.radius, shape.radius),
                    geo.GetAddressOf());
                if (SUCCEEDED(hr)) out = geo;
            } else {
                ComPtr<ID2D1RectangleGeometry> geo;
                hr = factory->CreateRectangleGeometry(toD2D(shape.box), geo.GetAddressOf());
                if (SUCCEEDED(hr)) out = geo;
            }
            break;
        }
        case ClipShape::Kind::Ellipse: {
            ComPtr<ID2D1EllipseGeometry> geo;
            const D2D1_ELLIPSE e = D2D1::Ellipse(D2D1::Point2F(shape.box.cx(), shape.box.cy()),
                                                 shape.box.w * 0.5f, shape.box.h * 0.5f);
            hr = factory->CreateEllipseGeometry(e, geo.GetAddressOf());
            if (SUCCEEDED(hr)) out = geo;
            break;
        }
        case ClipShape::Kind::Path: {
            if (shape.points.size() < 2) return false;
            ComPtr<ID2D1PathGeometry> geo;
            hr = factory->CreatePathGeometry(geo.GetAddressOf());
            if (FAILED(hr) || !geo) break;
            ComPtr<ID2D1GeometrySink> sink;
            hr = geo->Open(sink.GetAddressOf());
            if (FAILED(hr) || !sink) break;
            // §9.4：路径填充用 nonzero。裁剪载体是"path 自己的轮廓"，必须和
            // 它自己填出来的形状一致（自交路径在 alternate 下会挖出洞）。
            sink->SetFillMode(D2D1_FILL_MODE_WINDING);
            sink->BeginFigure(D2D1::Point2F(shape.points[0].x, shape.points[0].y),
                              D2D1_FIGURE_BEGIN_FILLED);
            for (std::size_t i = 1; i < shape.points.size(); ++i) {
                sink->AddLine(D2D1::Point2F(shape.points[i].x, shape.points[i].y));
            }
            sink->EndFigure(shape.closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
            hr = sink->Close();
            if (SUCCEEDED(hr)) out = geo;
            break;
        }
    }
    if (FAILED(hr) || !out) {
        error = hrText("生成裁剪几何", hr);
        return false;
    }
    return true;
}
}  // namespace
namespace {
// 两色标（§A2：色标固定 2 个）+ 一支渐变笔。笔的空间由 cmd.brushXform 从 brush 空间映射到局部空间。
// 返回 false 表示出错（error 已写）。
bool makeGradientBrush(ID2D1RenderTarget* rt, const Cmd& cmd, ComPtr<ID2D1Brush>& out,
                       std::string& error) {
    const D2D1_GRADIENT_STOP stops[2] = {{0.0f, D2D1::ColorF(cmd.fill.r, cmd.fill.g, cmd.fill.b,
                                                             cmd.fill.a)},
                                         {1.0f, D2D1::ColorF(cmd.color2.r, cmd.color2.g,
                                                             cmd.color2.b, cmd.color2.a)}};
    ComPtr<ID2D1GradientStopCollection> collection;
    HRESULT hr = rt->CreateGradientStopCollection(stops, 2, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP,
                                                  collection.GetAddressOf());
    if (FAILED(hr) || !collection) {
        error = "CreateGradientStopCollection 失败";
        return false;
    }

    if (cmd.fillGradient == 1) {
        ComPtr<ID2D1LinearGradientBrush> brush;
        const D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES props =
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(cmd.p0.x, cmd.p0.y),
                                                D2D1::Point2F(cmd.p1.x, cmd.p1.y));
        hr = rt->CreateLinearGradientBrush(props, collection.Get(), brush.GetAddressOf());
        if (FAILED(hr) || !brush) {
            error = "CreateLinearGradientBrush 失败";
            return false;
        }
        ComPtr<ID2D1LinearGradientBrush> b2 = brush;
        b2->SetTransform(toD2D(cmd.brushXform));
        out = b2;
        return true;
    }

    ComPtr<ID2D1RadialGradientBrush> brush;
    const D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES props = D2D1::RadialGradientBrushProperties(
        D2D1::Point2F(cmd.p0.x, cmd.p0.y), D2D1::Point2F(0.0f, 0.0f), cmd.radius, cmd.radius);
    hr = rt->CreateRadialGradientBrush(props, collection.Get(), brush.GetAddressOf());
    if (FAILED(hr) || !brush) {
        error = "CreateRadialGradientBrush 失败";
        return false;
    }
    brush->SetTransform(toD2D(cmd.brushXform));
    out = brush;
    return true;
}
}  // namespace
ID2D1StrokeStyle* Renderer::strokeStyleFor(ID2D1Factory* factory, int cap, int join,
                                        std::string& error) {
    if (factory == nullptr) {
        error = "没有工厂，建不了描边样式";
        return nullptr;
    }
    const std::tuple<ID2D1Factory*, int, int> key{factory, cap, join};
    const auto it = strokes_.find(key);
    if (it != strokes_.end()) return it->second;

    D2D1_CAP_STYLE c = D2D1_CAP_STYLE_FLAT;
    if (cap == 1) c = D2D1_CAP_STYLE_ROUND;
    if (cap == 2) c = D2D1_CAP_STYLE_SQUARE;

    D2D1_LINE_JOIN j = D2D1_LINE_JOIN_MITER;
    if (join == 1) j = D2D1_LINE_JOIN_ROUND;
    if (join == 2) j = D2D1_LINE_JOIN_BEVEL;

    // §A3：`miterLimit` 不暴露，**写死 4**。虚线在求值层已经拆成小段了，这里永远 SOLID。
    const D2D1_STROKE_STYLE_PROPERTIES props =
        D2D1::StrokeStyleProperties(c, c, D2D1_CAP_STYLE_FLAT, j, 4.0f, D2D1_DASH_STYLE_SOLID, 0.0f);
    ID2D1StrokeStyle* style = nullptr;
    const HRESULT hr = factory->CreateStrokeStyle(props, nullptr, 0, &style);
    if (FAILED(hr) || style == nullptr) {
        error = hrText("CreateStrokeStyle", hr);
        return nullptr;
    }
    strokes_.emplace(key, style);
    return style;
}

// 附录 D·D2 的 blur：把**这一条指令**画进命令列表，套高斯模糊，再合成回主目标。
// 关键点是"只画这一条"——模糊的证据单位是节点，不是整帧。
bool Renderer::drawBlurred(ID2D1DeviceContext* dc, ID2D1Image* mainTarget, const Cmd& cmd,
                           const std::vector<ClipShape>* clips, std::string& error) {
    ComPtr<ID2D1CommandList> list;
    HRESULT hr = dc->CreateCommandList(list.GetAddressOf());
    if (FAILED(hr) || !list) {
        error = hrText("CreateCommandList", hr);
        return false;
    }

    // 1) 录一条指令
    dc->SetTarget(list.Get());
    dc->BeginDraw();  // BeginDraw 不返回 HRESULT
    dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    ComPtr<ID2D1SolidColorBrush> brush;
    hr = dc->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), brush.GetAddressOf());
    if (FAILED(hr) || !brush) {
        dc->EndDraw();
        error = hrText("CreateSolidColorBrush", hr);
        return false;
    }
    Cmd plain = cmd;
    plain.blur = 0.0f;  // 防止自己调自己
    drawCmd(dc, brush.Get(), plain, clips, error);
    const HRESULT recordHr = dc->EndDraw();
    if (!error.empty()) return false;
    if (FAILED(recordHr)) {
        error = hrText("EndDraw（命令列表）", recordHr);
        return false;
    }
    list->Close();  // 不 Close 就不能当 effect 的输入
    dc->SetTarget(mainTarget);

    // 2) 高斯模糊（半径 → 标准差取一半，和探针的口径一致）
    ComPtr<ID2D1Effect> blurEffect;
    hr = dc->CreateEffect(kCLSID_D2D1GaussianBlur, blurEffect.GetAddressOf());
    if (FAILED(hr) || !blurEffect) {
        error = hrText("CreateEffect(GaussianBlur)", hr);
        return false;
    }
    blurEffect->SetInput(0, list.Get());
    blurEffect->SetValue(kGaussianBlurStdDev, cmd.blur * 0.5f);
    const UINT32 border = D2D1_BORDER_MODE_SOFT;  // 边缘软处理：模糊不会被画布边界切一刀
    blurEffect->SetValue(kGaussianBlurBorderMode, D2D1_PROPERTY_TYPE_ENUM,
                         reinterpret_cast<const BYTE*>(&border), sizeof(border));

    // 3) 合成回来（DrawImage 要在自己的批里；变换归零，别带上最后一条指令的变换）
    dc->BeginDraw();
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    dc->DrawImage(blurEffect.Get(), D2D1_INTERPOLATION_MODE_LINEAR, D2D1_COMPOSITE_MODE_SOURCE_OVER);
    const HRESULT composeHr = dc->EndDraw();
    if (FAILED(composeHr)) {
        error = hrText("EndDraw（合成）", composeHr);
        return false;
    }
    return true;
}
void Renderer::drawCmd(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const Cmd& cmd,
                       const std::vector<ClipShape>* clips, std::string& error) {
    // 裁剪：先把盒子的四个角变换到设备空间取包围盒，再在**单位变换**下压裁剪 ——
    // PushAxisAlignedClip 的矩形是渲染目标坐标（不受当前变换影响），所以顺序不能反。
    if (cmd.kind == CmdKind::ClipPush) {
        const Vec2 corners[4] = {{cmd.box.x, cmd.box.y},
                                 {cmd.box.right(), cmd.box.y},
                                 {cmd.box.x, cmd.box.bottom()},
                                 {cmd.box.right(), cmd.box.bottom()}};
        float minX = corners[0].x;
        float minY = corners[0].y;
        float maxX = corners[0].x;
        float maxY = corners[0].y;
        for (const Vec2& p : corners) {
            const Vec2 q = cmd.xform.apply(p);
            minX = std::min(minX, q.x);
            minY = std::min(minY, q.y);
            maxX = std::max(maxX, q.x);
            maxY = std::max(maxY, q.y);
        }
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        rt->PushAxisAlignedClip(D2D1::RectF(minX, minY, maxX, maxY),
                                D2D1_ANTIALIAS_MODE_ALIASED);
        ++clipDepth_;
        return;
    }
    if (cmd.kind == CmdKind::ClipPop) {
        if (clipDepth_ > 0) {
            rt->SetTransform(D2D1::Matrix3x2F::Identity());
            rt->PopAxisAlignedClip();
            --clipDepth_;
        }
        return;
    }

    // 几何必须用**目标自己的工厂**建：v1 的设备上下文是 D2D1CreateDevice 来的，
    // 用另一套工厂建几何再画上去就是 D2DERR_WRONG_FACTORY（探针里踩过）。
    ComPtr<ID2D1Factory> rtFactory;
    rt->GetFactory(rtFactory.GetAddressOf());

    // v1 的裁剪（§10）：载体是形状节点自己的轮廓，用几何蒙版的 layer 做，
    // 所以旋转过的圆角矩形也能裁准。轴对齐矩形裁剪做不到这一点。
    //
    // 压 layer 之前必须把变换归零：蒙版由 maskTransform 负责定位，而 PushLayer 是在
    // **当前变换**下处理 contentBounds / 蒙版的 —— 留着上一条指令的变换会把蒙版搬错地方。
    rt->SetTransform(D2D1::Matrix3x2F::Identity());
    LayerGuard layerGuard;
    layerGuard.rt = rt;
    for (const int id : cmd.clipIds) {
        if (clips == nullptr || id < 0 || id >= static_cast<int>(clips->size())) continue;
        ComPtr<ID2D1Geometry> clipGeo;
        if (!buildClipGeometry(rtFactory.Get(), (*clips)[static_cast<std::size_t>(id)], clipGeo,
                               error)) {
            return;
        }
        ComPtr<ID2D1Layer> layer;
        if (FAILED(rt->CreateLayer(layer.GetAddressOf())) || !layer) {
            error = "CreateLayer 失败";
            return;
        }
        const D2D1_LAYER_PARAMETERS params =
            D2D1::LayerParameters(D2D1::InfiniteRect(), clipGeo.Get(),
                                  D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                  toD2D((*clips)[static_cast<std::size_t>(id)].xform), 1.0f, nullptr,
                                  D2D1_LAYER_OPTIONS_NONE);
        rt->PushLayer(params, layer.Get());
        ++layerGuard.count;
    }

    rt->SetTransform(toD2D(cmd.xform));

    // v1 的填充笔（§A2）：纯色就用那支复用的实心笔，渐变就现建一支。
    // 4 种形状共用，所以"渐变只给主色"这条在这一层是结构性成立的 —— 描边那条路拿不到它。
    auto fillBrush = [&](ComPtr<ID2D1Brush>& out) -> bool {
        if (cmd.fillGradient == 0) {
            brush->SetColor(toD2D(cmd.fill));
            out = brush;
            return true;
        }
        return makeGradientBrush(rt, cmd, out, error);
    };

    switch (cmd.kind) {
        case CmdKind::Rect: {
            const D2D1_RECT_F box = toD2D(cmd.box);
            if (cmd.hasFill) {
                ComPtr<ID2D1Brush> fb;
                if (!fillBrush(fb)) return;
                rt->FillRectangle(box, fb.Get());
            }
            if (cmd.hasStroke) {
                brush->SetColor(toD2D(cmd.stroke));
                if (cmd.join != 0) {
                    // 非 miter 的 join 要经过几何 + stroke style（DrawRectangle 不接 style）。
                    // 90° 直角在 miterLimit=4 下不会被截，所以 join=miter 仍走 DrawRectangle。
                    ComPtr<ID2D1RectangleGeometry> geo;
                    const HRESULT hr =
                        rtFactory->CreateRectangleGeometry(toD2D(cmd.box), geo.GetAddressOf());
                    if (FAILED(hr) || !geo) {
                        error = hrText("CreateRectangleGeometry", hr);
                        return;
                    }
                    ID2D1StrokeStyle* style =
                        strokeStyleFor(rtFactory.Get(), cmd.cap, cmd.join, error);
                    if (style == nullptr) return;
                    rt->DrawGeometry(geo.Get(), brush, cmd.strokeWidth, style);
                } else {
                    rt->DrawRectangle(box, brush, cmd.strokeWidth);
                }
            }
            break;
        }
        case CmdKind::RoundRect: {
            ComPtr<ID2D1RoundedRectangleGeometry> geo;
            const HRESULT hr = rtFactory->CreateRoundedRectangleGeometry(
                D2D1::RoundedRect(toD2D(cmd.box), cmd.radius, cmd.radius), geo.GetAddressOf());
            if (FAILED(hr) || !geo) {
                error = hrText("CreateRoundedRectangleGeometry", hr);
                return;
            }
            if (cmd.hasFill) {
                ComPtr<ID2D1Brush> fb;
                if (!fillBrush(fb)) return;
                rt->FillGeometry(geo.Get(), fb.Get());
            }
            if (cmd.hasStroke) {
                brush->SetColor(toD2D(cmd.stroke));
                ID2D1StrokeStyle* style = strokeStyleFor(rtFactory.Get(), cmd.cap, cmd.join, error);
                if (style == nullptr) return;
                rt->DrawGeometry(geo.Get(), brush, cmd.strokeWidth, style);
            }
            break;
        }
        case CmdKind::Ellipse: {
            const D2D1_ELLIPSE e = D2D1::Ellipse(D2D1::Point2F(cmd.box.cx(), cmd.box.cy()),
                                                 cmd.box.w * 0.5f, cmd.box.h * 0.5f);
            if (cmd.hasFill) {
                ComPtr<ID2D1Brush> fb;
                if (!fillBrush(fb)) return;
                rt->FillEllipse(e, fb.Get());
            }
            if (cmd.hasStroke) {
                brush->SetColor(toD2D(cmd.stroke));
                ID2D1StrokeStyle* style = strokeStyleFor(rtFactory.Get(), cmd.cap, cmd.join, error);
                if (style == nullptr) return;
                rt->DrawEllipse(e, brush, cmd.strokeWidth, style);
            }
            break;
        }
        case CmdKind::Line: {
            if (!cmd.hasStroke) break;
            // §A5：箭头继承 paint.cap / paint.join（v1 的箭头就是两条 Line 指令）。
            ID2D1StrokeStyle* style = strokeStyleFor(rtFactory.Get(), cmd.cap, cmd.join, error);
            if (style == nullptr) return;
            brush->SetColor(toD2D(cmd.stroke));
            rt->DrawLine(D2D1::Point2F(cmd.p0.x, cmd.p0.y), D2D1::Point2F(cmd.p1.x, cmd.p1.y),
                         brush, cmd.strokeWidth, style);
            break;
        }
        case CmdKind::Radial: {
            const D2D1_GRADIENT_STOP stops[2] = {{0.0f, toD2D(cmd.fill)},
                                                 {1.0f, toD2D(cmd.color2)}};
            ComPtr<ID2D1GradientStopCollection> collection;
            HRESULT hr = rt->CreateGradientStopCollection(stops, 2, D2D1_GAMMA_2_2,
                                                          D2D1_EXTEND_MODE_CLAMP,
                                                          collection.GetAddressOf());
            if (FAILED(hr) || !collection) {
                error = hrText("CreateGradientStopCollection", hr);
                return;
            }
            ComPtr<ID2D1RadialGradientBrush> radial;
            const D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES props = D2D1::RadialGradientBrushProperties(
                D2D1::Point2F(cmd.p0.x, cmd.p0.y), D2D1::Point2F(0.0f, 0.0f), cmd.radius,
                cmd.radius);
            hr = rt->CreateRadialGradientBrush(props, collection.Get(), radial.GetAddressOf());
            if (FAILED(hr) || !radial) {
                error = hrText("CreateRadialGradientBrush", hr);
                return;
            }
            rt->FillRectangle(toD2D(cmd.box), radial.Get());
            break;
        }
        case CmdKind::Grain: {
            // 按主题给的两种斑色现烤一张 256x256 贴图。每帧重烤一次（256KB，代价可忽略），
            // 好处是斑色能跟着主题走 —— 固定黑白斑点会在浅底上把整幅压暗。
            static constexpr std::size_t kTexels = static_cast<std::size_t>(kNoiseSize) * kNoiseSize;
            std::vector<std::uint8_t> bits(kTexels * 4);
            std::uint32_t seed = 0x9E3779B9u;  // 固定种子 → 每次运行一致（确定性）
            for (std::size_t i = 0; i < bits.size(); i += 4) {
                seed = seed * 1664525u + 1013904223u;
                const std::uint32_t r = (seed >> 16) & 0xFFu;
                const float a = (static_cast<float>(r) / 255.0f) * cmd.fill.a;
                const Color& c = (r & 1u) ? cmd.fill : cmd.color2;
                const auto q = [&](float v) {
                    return static_cast<std::uint8_t>(v * a * 255.0f + 0.5f);
                };
                bits[i + 0] = q(c.b);
                bits[i + 1] = q(c.g);
                bits[i + 2] = q(c.r);
                bits[i + 3] = static_cast<std::uint8_t>(a * 255.0f + 0.5f);
            }

            ComPtr<ID2D1Bitmap> noise;
            const D2D1_BITMAP_PROPERTIES bitmapProps =
                D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                                                         D2D1_ALPHA_MODE_PREMULTIPLIED),
                                       kDpi, kDpi);
            HRESULT hr = rt->CreateBitmap(D2D1::SizeU(kNoiseSize, kNoiseSize), bits.data(),
                                          static_cast<UINT32>(kNoiseSize * 4), bitmapProps,
                                          noise.GetAddressOf());
            if (FAILED(hr) || !noise) {
                error = hrText("CreateBitmap(噪点)", hr);
                return;
            }
            ComPtr<ID2D1BitmapBrush> textureBrush;
            const D2D1_BITMAP_BRUSH_PROPERTIES brushProps = D2D1::BitmapBrushProperties(
                D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP,
                D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
            hr = rt->CreateBitmapBrush(noise.Get(), brushProps, D2D1::BrushProperties(1.0f),
                                       textureBrush.GetAddressOf());
            if (FAILED(hr) || !textureBrush) {
                error = hrText("CreateBitmapBrush", hr);
                return;
            }
            const float tileScale = cmd.radius / static_cast<float>(kNoiseSize);
            textureBrush->SetTransform(D2D1::Matrix3x2F::Scale(tileScale, tileScale));
            rt->FillRectangle(toD2D(cmd.box), textureBrush.Get());
            break;
        }
        case CmdKind::Path: {
            if (cmd.points.size() < 2) break;
            ComPtr<ID2D1PathGeometry> geo;
            HRESULT hr = rtFactory->CreatePathGeometry(&geo);
            if (FAILED(hr) || !geo) {
                error = hrText("CreatePathGeometry", hr);
                return;
            }
            ComPtr<ID2D1GeometrySink> sink;
            hr = geo->Open(&sink);
            if (FAILED(hr) || !sink) {
                error = hrText("PathGeometry::Open", hr);
                return;
            }
            // §9.4：闭合路径的填充用 **nonzero**（D2D 默认是 alternate）
            sink->SetFillMode(D2D1_FILL_MODE_WINDING);
            sink->BeginFigure(D2D1::Point2F(cmd.points[0].x, cmd.points[0].y),
                              D2D1_FIGURE_BEGIN_FILLED);
            for (std::size_t i = 1; i < cmd.points.size(); ++i) {
                sink->AddLine(D2D1::Point2F(cmd.points[i].x, cmd.points[i].y));
            }
            sink->EndFigure(cmd.closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
            hr = sink->Close();
            if (FAILED(hr)) {
                error = hrText("GeometrySink::Close", hr);
                return;
            }
            if (cmd.hasFill) {
                ComPtr<ID2D1Brush> fb;
                if (!fillBrush(fb)) return;
                rt->FillGeometry(geo.Get(), fb.Get());
            }
            if (cmd.hasStroke) {
                ID2D1StrokeStyle* style = strokeStyleFor(rtFactory.Get(), cmd.cap, cmd.join, error);
                if (style == nullptr) return;
                brush->SetColor(toD2D(cmd.stroke));
                rt->DrawGeometry(geo.Get(), brush, cmd.strokeWidth, style);
            }
            break;
        }
        case CmdKind::Text: {
            FormatKey key;
            key.family = cmd.family;
            key.size = static_cast<int>(cmd.fontSize + 0.5f);
            key.align = cmd.align;
            key.valign = cmd.valign;
            key.italic = cmd.italic ? 1 : 0;
            key.nowrap = cmd.noWrap ? 1 : 0;
            key.lineSpacing =
                cmd.lineHeight > 0.0f
                    ? static_cast<int>(cmd.fontSize * cmd.lineHeight + 0.5f)
                    : 0;
            IDWriteTextFormat* fmt = formatFor(key, error);
            if (fmt == nullptr) return;

            // §B2·8：`type.lines` 只画前 N 行，但排版位置仍按全文算。
            // 用一个局部坐标的矩形蒙版裁掉后面的行（v1 的裁剪机制同款），
            // 这样 valign=middle/bottom 时可见行不会重排。
            LayerGuard textClipGuard;
            textClipGuard.rt = rt;
            if (cmd.hasTextClip) {
                ClipShape shape;
                shape.kind = ClipShape::Kind::Rect;
                shape.box = cmd.textClip;
                shape.xform = cmd.xform;
                ComPtr<ID2D1Geometry> clipGeo;
                if (!buildClipGeometry(rtFactory.Get(), shape, clipGeo, error)) return;
                ComPtr<ID2D1Layer> layer;
                if (FAILED(rt->CreateLayer(layer.GetAddressOf())) || !layer) {
                    error = "CreateLayer 失败（文字 type.lines 裁剪）";
                    return;
                }
                rt->SetTransform(D2D1::Matrix3x2F::Identity());
                const D2D1_LAYER_PARAMETERS params = D2D1::LayerParameters(
                    D2D1::InfiniteRect(), clipGeo.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                    toD2D(cmd.xform), 1.0f, nullptr, D2D1_LAYER_OPTIONS_NONE);
                rt->PushLayer(params, layer.Get());
                ++textClipGuard.count;
                rt->SetTransform(toD2D(cmd.xform));
            }

            const std::wstring text = widen(cmd.text);
            brush->SetColor(toD2D(cmd.fill));

            if (!cmd.autoSize) {
                // 有明确盒子：按 anchor 平移整个盒子，再照常 DrawText（align/valign 生效）。
                D2D1_RECT_F box = toD2D(cmd.box);
                const float w = box.right - box.left;
                const float h = box.bottom - box.top;
                const float ax = 0.5f * static_cast<float>(cmd.anchorX);
                const float ay = 0.5f * static_cast<float>(cmd.anchorY);
                const float dx = -w * ax;
                const float dy = -h * ay;
                box.left += dx;
                box.right += dx;
                box.top += dy;
                box.bottom += dy;
                rt->DrawText(text.c_str(), static_cast<UINT32>(text.size()), fmt, box, brush,
                             D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
                break;
            }

            // 自动尺寸：先排版量一次，再把「文字矩形」按 anchor 摆到节点位置上。
            // 这是标签能贴着某个点放（而不用猜宽度）的基础。
            //
            // 注意：量宽要用**左对齐**的排版格式。要是沿用场景里的 `align right`，
            // 排版盒宽度是 1e6，文字会被推到 1e6 - 宽度 的位置，直接飞出画面
            // （第一次实现就踩了这个：A 的标签整块不见了）。
            FormatKey measureKey = key;
            measureKey.align = 0;
            measureKey.valign = 0;
            IDWriteTextFormat* measureFmt = formatFor(measureKey, error);
            if (measureFmt == nullptr) return;
            ComPtr<IDWriteTextLayout> layout;
            HRESULT hr = dwrite_->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()),
                                                   measureFmt, 1.0e6f, 1.0e6f,
                                                   layout.GetAddressOf());
            if (FAILED(hr) || !layout) {
                error = hrText("CreateTextLayout", hr);
                return;
            }
            DWRITE_TEXT_METRICS metrics = {};
            hr = layout->GetMetrics(&metrics);
            if (FAILED(hr)) {
                error = hrText("GetMetrics", hr);
                return;
            }
            const float ax = 0.5f * static_cast<float>(cmd.anchorX);
            const float ay = 0.5f * static_cast<float>(cmd.anchorY);
            const D2D1_POINT_2F origin = D2D1::Point2F(cmd.box.x - metrics.width * ax,
                                                       cmd.box.y - metrics.height * ay);
            rt->DrawTextLayout(origin, layout.Get(), brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            break;
        }
    }
}

}  // namespace mf
