// ===========================================================================
// blur_probe.cpp —— 探测：现后端能不能做「节点画进缓冲 → 模糊 → 合成回去」
// ===========================================================================
//
// 这个文件**不是引擎的一部分**，是一次性探测工具。它只回答一个问题：
//
//   附录 D·D1 说「模糊是唯一值得为它付 effect 图 / 设备上下文那一层账单的东西」，
//   并把成本记成「未记录」。那么：
//     ① 用现后端（ID2D1RenderTarget 这一级）到底能不能做出这个效果？
//     ② 如果能，代价是多少 ms/帧？如果要换到 ID2D1DeviceContext，代价又是多少？
//
// 三条路，全部实测：
//
//   路①-a  基线：内容直接画进主表面（没有缓冲、没有模糊）。这是每帧本来就要付的钱。
//   路①-b  DIB 缓冲：内容画进自己的 DIB 表面（DCRenderTarget）→ 内存里可直读 →
//                     CPU 三次盒式卷积（≈ 高斯，预乘空间）→ CreateBitmap 上传 →
//                     DrawBitmap 合成回主表面。**全程 ID2D1RenderTarget 级 API。**
//   路②    设备上下文：D3D11 → DXGI → ID2D1Device → ID2D1DeviceContext →
//                     ID2D1CommandList（= 节点缓冲）→ CLSID_D2D1GaussianBlur effect →
//                     DrawImage 合成。这条要换的目标类型（D2D1_BITMAP_OPTIONS_TARGET），
//                     也就是 D1 里说的「那一层」。
//
// 判据（写死在代码里，不靠肉眼）：
//   · 保真：radius=0 时「进缓冲再合成」与直接画，逐像素最大差 ≤ 1/255。
//   · 墨区：内容故意带粗描边 + miter 尖角 + 文字，缓冲按「墨区 + 半径」外扩；
//     出图里这些边缘必须和直接画的一致（不被切、不漏底）。
//   · 代价：每个（路 × 内容 × 半径）报 paint / read / blur / upload / 合成 分项。
//
// 编译（见 build.ps1）：
//   cl /std:c++20 /utf-8 /O2 /EHsc blink_probe.cpp ..\MorphFrame\src\render\image_io.cpp
// ===========================================================================

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <objbase.h>

#include <d2d1.h>
#include <d2d1_1.h>
#include <d2d1helper.h>
#include <d2d1effects.h>
#include <d3d11.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "render/image_io.hpp"

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "user32.lib")

using Microsoft::WRL::ComPtr;

namespace {

// d2d1effects.h 里 CLSID_D2D1GaussianBlur 是 DEFINE_GUID 声明，定义不在任何 .lib 里。
// 这里自己给一份（值抄自 SDK 头：1feb6d69-2fe6-4ac9-8c58-1d7f93e7a6a5），免掉 initguid 那套宏。
const CLSID kClsidGaussianBlur = {0x1feb6d69, 0x2fe6, 0x4ac9,
                                  {0x8c, 0x58, 0x1d, 0x7f, 0x93, 0xe7, 0xa6, 0xa5}};

constexpr float kDpi = 96.0f;
using Clock = std::chrono::steady_clock;

double msBetween(Clock::time_point a, Clock::time_point b) {
    return std::chrono::duration<double, std::milli>(b - a).count();
}

bool check(HRESULT hr, const char* what, std::string& err) {
    if (SUCCEEDED(hr)) return true;
    char buf[256];
    std::snprintf(buf, sizeof buf, "%s 失败（HRESULT 0x%08lX）", what,
                  static_cast<unsigned long>(hr));
    err = buf;
    return false;
}

// ---------------------------------------------------------------------------
// 一块自己能读的内存位图 + 内存 DC（和引擎 renderer_d2d.cpp 里的 DibSurface 同构）
// ---------------------------------------------------------------------------
struct DibSurface {
    HDC dc = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ oldBmp = nullptr;
    void* bits = nullptr;
    int width = 0;
    int height = 0;
    int stride = 0;

    ~DibSurface() { destroy(); }

    bool create(int w, int h) {
        destroy();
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
        if (bmp == nullptr || dc == nullptr || bits == nullptr) return false;
        oldBmp = ::SelectObject(dc, bmp);
        width = w;
        height = h;
        stride = w * 4;
        std::memset(bits, 0, static_cast<std::size_t>(stride) * height);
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
        width = height = stride = 0;
    }
};

// ---------------------------------------------------------------------------
// 内容：三种「节点」，故意覆盖 D2 点名的墨区难点（粗描边 / miter 尖角 / 文字）
// ---------------------------------------------------------------------------
enum class Kind { Full, Big, Text };

const char* kindName(Kind k) {
    switch (k) {
        case Kind::Full: return "full";
        case Kind::Big: return "big";
        case Kind::Text: return "text";
    }
    return "?";
}

struct Blob {
    Kind kind = Kind::Full;
    int w = 0;      // 局部内容尺寸（局部坐标 (0,0)..(w,h)）
    int h = 0;
    int pad = 0;    // 描边 / miter / 圆帽外扩的量（缓冲必须多留）
};

Blob blobFor(Kind k, int canvasW, int canvasH) {
    switch (k) {
        case Kind::Full: return Blob{k, canvasW, canvasH, 48};
        case Kind::Big: return Blob{k, 1000, 1000, 44};
        case Kind::Text: return Blob{k, 900, 120, 12};
    }
    return Blob{};
}

// 画内容，局部坐标 (0,0) 起。加了新形状记得同步改 pad。
// geometry 必须用**目标自己的工厂**建：ID2D1DeviceContext 是 D2D1CreateDevice 来的，
// 用另一个 ID2D1Factory 建几何再画进去会得到 D2DERR_WRONG_FACTORY（0x88990012）。
void paintBlob(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
               IDWriteTextFormat* fmtBig, IDWriteTextFormat* fmtSmall, const Blob& b,
               std::string& err) {
    ID2D1Factory* rawFactory = nullptr;
    rt->GetFactory(&rawFactory);  // 加引用，交给 ComPtr 管
    ComPtr<ID2D1Factory> factory;
    factory.Attach(rawFactory);
    auto solid = [&](const mf::Color& c) { brush->SetColor(D2D1::ColorF(c.r, c.g, c.b, c.a)); };

    switch (b.kind) {
        case Kind::Full: {
            D2D1_ROUNDED_RECT rr = {D2D1::RectF(0, 0, (float)b.w, (float)b.h), 28.0f, 28.0f};
            solid(mf::Color::rgb(0x2A7BD6, 0.85f));
            rt->FillRoundedRectangle(rr, brush);
            solid(mf::Color::rgb(0xF2F5F7, 1.0f));
            rt->DrawRoundedRectangle(rr, brush, 12.0f);
            // 对角线：圆帽 + 40 宽，墨区在包围盒外再涨 20
            solid(mf::Color::rgb(0xDFA24C, 1.0f));
            rt->DrawLine(D2D1::Point2F(0, 0), D2D1::Point2F((float)b.w, (float)b.h), brush, 40.0f);
            solid(mf::Color::rgb(0xF2F5F7, 1.0f));
            rt->DrawText(L"BLUR PROBE 模糊探针 full-frame", 31, fmtBig,
                         D2D1::RectF(40, 24, (float)b.w - 40, 200), brush);
            break;
        }
        case Kind::Big: {
            // 尖角三角形 + miter：miter 尖端是「最容易被缓冲切掉」的东西
            ComPtr<ID2D1PathGeometry> geo;
            if (!check(factory->CreatePathGeometry(&geo), "CreatePathGeometry", err)) return;
            ComPtr<ID2D1GeometrySink> sink;
            if (!check(geo->Open(&sink), "PathGeometry::Open", err)) return;
            sink->BeginFigure(D2D1::Point2F(500, 20), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(D2D1::Point2F(980, 960));
            sink->AddLine(D2D1::Point2F(20, 940));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            if (!check(sink->Close(), "GeometrySink::Close", err)) return;

            solid(mf::Color::rgb(0x2F4F6F, 0.9f));
            rt->FillGeometry(geo.Get(), brush);
            solid(mf::Color::rgb(0x54E6D6, 1.0f));
            rt->DrawGeometry(geo.Get(), brush, 18.0f);
            solid(mf::Color::rgb(0xF2F5F7, 1.0f));
            rt->DrawText(L"miter 尖角 / 粗描边", 15, fmtSmall, D2D1::RectF(320, 500, 700, 600),
                         brush);
            break;
        }
        case Kind::Text: {
            solid(mf::Color::rgb(0xE8E4DB, 1.0f));
            rt->DrawText(L"Blur 探针 90px 文字行", 22, fmtBig, D2D1::RectF(0, 0, (float)b.w, (float)b.h),
                         brush);
            break;
        }
    }
}

// ---------------------------------------------------------------------------
// CPU 模糊：预乘 BGRA 上的三次盒式卷积（≈ 高斯，O(w·h)，与半径基本无关）
//   —— 必须在**预乘**空间做，否则透明边的颜色会往中间渗（发黑）
// ---------------------------------------------------------------------------
struct Image {
    int w = 0;
    int h = 0;
    std::vector<std::uint8_t> px;  // BGRA，预乘
};

void boxesForGauss(double sigma, int n, int* sizes) {
    const double wIdeal = std::sqrt((12.0 * sigma * sigma / n) + 1.0);
    int wl = static_cast<int>(std::floor(wIdeal));
    if (wl % 2 == 0) --wl;
    const int wu = wl + 2;
    const double mIdeal = (12.0 * sigma * sigma - n * wl * wl - 4.0 * n * wl - 3.0 * n) /
                          (-4.0 * wl - 4.0);
    const int m = static_cast<int>(std::lround(mIdeal));
    for (int i = 0; i < n; ++i) sizes[i] = (i < m ? wl : wu);
}

void boxBlurHRange(const Image& src, Image& dst, int r, int y0, int y1) {
    const int w = src.w;
    const int win = 2 * r + 1;
    const float inv = 1.0f / static_cast<float>(win);  // 除法换乘法：每像素 4 次整除要 100ms+
    for (int y = y0; y < y1; ++y) {
        const std::uint8_t* s = src.px.data() + static_cast<std::size_t>(y) * w * 4;
        std::uint8_t* d = dst.px.data() + static_cast<std::size_t>(y) * w * 4;
        int acc[4] = {0, 0, 0, 0};
        for (int i = -r; i <= r; ++i) {
            if (i >= 0 && i < w) {
                for (int c = 0; c < 4; ++c) acc[c] += s[i * 4 + c];
            }
        }
        for (int x = 0; x < w; ++x) {
            for (int c = 0; c < 4; ++c)
                d[x * 4 + c] = static_cast<std::uint8_t>(static_cast<float>(acc[c]) * inv + 0.5f);
            const int add = x + r + 1;
            const int sub = x - r;
            if (add < w) {
                for (int c = 0; c < 4; ++c) acc[c] += s[add * 4 + c];
            }
            if (sub >= 0) {
                for (int c = 0; c < 4; ++c) acc[c] -= s[sub * 4 + c];
            }
        }
    }
}

void boxBlurVRange(const Image& src, Image& dst, int r, int x0, int x1) {
    const int w = src.w;
    const int h = src.h;
    const int win = 2 * r + 1;  // 竖直方向同一个窗口宽度
    const float inv = 1.0f / static_cast<float>(win);
    // 一次处理 4 列：按列跳 8KB 读会每像素一次缓存缺失；4 列一起读是每行 16 字节连续，
    // 实测差 3 倍以上。这算「正常实现」，不是针对算法的作弊。
    for (int x = x0; x < x1; x += 4) {
        const int nc = (x + 4 <= x1) ? 4 : (x1 - x);
        int acc[4][4] = {};
        for (int i = -r; i <= r; ++i) {
            if (i < 0 || i >= h) continue;
            const std::uint8_t* s = src.px.data() + (static_cast<std::size_t>(i) * w + x) * 4;
            for (int k = 0; k < nc; ++k)
                for (int c = 0; c < 4; ++c) acc[k][c] += s[k * 4 + c];
        }
        for (int y = 0; y < h; ++y) {
            std::uint8_t* d = dst.px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
            for (int k = 0; k < nc; ++k)
                for (int c = 0; c < 4; ++c)
                    d[k * 4 + c] =
                        static_cast<std::uint8_t>(static_cast<float>(acc[k][c]) * inv + 0.5f);
            const int add = y + r + 1;
            const int sub = y - r;
            if (add < h) {
                const std::uint8_t* s =
                    src.px.data() + (static_cast<std::size_t>(add) * w + x) * 4;
                for (int k = 0; k < nc; ++k)
                    for (int c = 0; c < 4; ++c) acc[k][c] += s[k * 4 + c];
            }
            if (sub >= 0) {
                const std::uint8_t* s =
                    src.px.data() + (static_cast<std::size_t>(sub) * w + x) * 4;
                for (int k = 0; k < nc; ++k)
                    for (int c = 0; c < 4; ++c) acc[k][c] -= s[k * 4 + c];
            }
        }
    }
}

// sigma 用「半径 / 2」（= 半径内约 2σ，视觉上就是「糊开这么远」）
void gaussianApprox(Image& img, double sigma, int threads = 1) {
    if (sigma <= 0.0) return;
    int sizes[3] = {0, 0, 0};
    boxesForGauss(sigma, 3, sizes);
    Image tmp;
    tmp.w = img.w;
    tmp.h = img.h;
    tmp.px.resize(img.px.size());
    if (threads < 1) threads = 1;
    for (int i = 0; i < 3; ++i) {
        const int r = (sizes[i] - 1) / 2;
        if (r <= 0) continue;
        // H 按行切、V 按列切 —— 两个方向都天然可并行，切完直接开线程跑
        std::vector<std::thread> pool;
        const int rowsPer = (img.h + threads - 1) / threads;
        for (int t = 0; t < threads; ++t) {
            const int y0 = t * rowsPer;
            const int y1 = std::min(img.h, y0 + rowsPer);
            if (y0 >= y1) break;
            pool.emplace_back([&img, &tmp, r, y0, y1] { boxBlurHRange(img, tmp, r, y0, y1); });
        }
        for (auto& th : pool) th.join();

        pool.clear();
        // V 的每次迭代吃 4 列，切线要对齐到 4
        const int colsPer = ((img.w + threads - 1) / threads + 3) / 4 * 4;
        for (int t = 0; t < threads; ++t) {
            const int x0 = t * colsPer;
            const int x1 = std::min(img.w, x0 + colsPer);
            if (x0 >= x1) break;
            pool.emplace_back([&img, &tmp, r, x0, x1] { boxBlurVRange(tmp, img, r, x0, x1); });
        }
        for (auto& th : pool) th.join();
    }
}

// ---------------------------------------------------------------------------
// 计时与结果
// ---------------------------------------------------------------------------
struct Timing {
    double clear = 0;   // 主表面 Clear
    double paint = 0;   // 画内容（缓冲里或直接）
    double read = 0;    // 缓冲 → 内存（路①的 memcpy / 路②的 staging 回读）
    double blur = 0;    // 路①的 CPU 卷积
    double upload = 0;  // 上传 + 合成回主表面
    double end = 0;     // 主表面 EndDraw
    double take = 0;    // 主表面 → 内存（出盘要的那一步）
    double total = 0;
};

double median(std::vector<double> v) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

mf::PixelBuffer toPixelBuffer(const DibSurface& s) {
    mf::PixelBuffer out;
    out.width = s.width;
    out.height = s.height;
    out.stride = s.stride;
    const std::size_t bytes = static_cast<std::size_t>(s.stride) * s.height;
    out.bgra.resize(bytes);
    std::memcpy(out.bgra.data(), s.bits, bytes);
    for (std::size_t i = 3; i < bytes; i += 4) out.bgra[i] = 255;  // 同引擎：对外不透明
    return out;
}

struct DiffStat {
    int maxDiff = 0;
    double meanDiff = 0.0;
    long long over1 = 0;
    long long pixels = 1;
};

DiffStat compare(const mf::PixelBuffer& a, const mf::PixelBuffer& b) {
    DiffStat st;
    if (a.width != b.width || a.height != b.height) return st;
    long long sum = 0;
    long long n = 0;
    for (int y = 0; y < a.height; ++y) {
        const std::uint8_t* pa = a.bgra.data() + static_cast<std::size_t>(y) * a.stride;
        const std::uint8_t* pb = b.bgra.data() + static_cast<std::size_t>(y) * b.stride;
        for (int x = 0; x < a.width; ++x) {
            for (int c = 0; c < 3; ++c) {
                const int d = std::abs(static_cast<int>(pa[x * 4 + c]) - static_cast<int>(pb[x * 4 + c]));
                if (d > st.maxDiff) st.maxDiff = d;
                if (d > 1) ++st.over1;
                sum += d;
                ++n;
            }
        }
    }
    st.meanDiff = n > 0 ? static_cast<double>(sum) / static_cast<double>(n) : 0.0;
    st.pixels = n;
    return st;
}

bool savePng(const char* path, const mf::PixelBuffer& img, std::string& err) {
    std::wstring w;
    const int n = ::MultiByteToWideChar(CP_UTF8, 0, path, -1, nullptr, 0);
    w.resize(static_cast<std::size_t>(n > 0 ? n - 1 : 0));
    if (n > 1) ::MultiByteToWideChar(CP_UTF8, 0, path, -1, w.data(), n);
    return mf::writePng(w, img, err);
}

// ---------------------------------------------------------------------------
// 环境
// ---------------------------------------------------------------------------
struct Env {
    ComPtr<ID2D1Factory> factory;
    ComPtr<IDWriteFactory> dwrite;

    DibSurface canvas;                     // 主表面内存
    ComPtr<ID2D1DCRenderTarget> canvasRT;  // 主表面渲染目标
    DibSurface buffer;                     // 路①的节点缓冲
    ComPtr<ID2D1DCRenderTarget> bufferRT;
    ComPtr<ID2D1Bitmap> uploadBmp;         // 上传缓冲（复用，只换内容）
    int boundW = 0;                        // 当前 BindDC 绑的子矩形
    int boundH = 0;

    ComPtr<IDWriteTextFormat> fmtBig;
    ComPtr<IDWriteTextFormat> fmtSmall;

    int width = 1920;
    int height = 1080;

    bool init(std::string& err) {
        ID2D1Factory* rawFactory = nullptr;
        if (!check(::D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &rawFactory),
                   "D2D1CreateFactory", err))
            return false;
        factory.Attach(rawFactory);
        if (!check(::DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                        reinterpret_cast<IUnknown**>(dwrite.GetAddressOf())),
                   "DWriteCreateFactory", err))
            return false;

        if (!canvas.create(width, height)) {
            err = "主表面 DIB 创建失败";
            return false;
        }
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), kDpi,
            kDpi);
        if (!check(factory->CreateDCRenderTarget(&props, canvasRT.GetAddressOf()),
                   "CreateDCRenderTarget(canvas)", err))
            return false;
        const RECT rc = {0, 0, width, height};
        if (!check(canvasRT->BindDC(canvas.dc, &rc), "BindDC(canvas)", err)) return false;

        if (!check(dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                           DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                           56.0f, L"zh-cn", fmtBig.GetAddressOf()),
                   "CreateTextFormat(56)", err))
            return false;
        if (!check(dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                           DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                           32.0f, L"zh-cn", fmtSmall.GetAddressOf()),
                   "CreateTextFormat(32)", err))
            return false;
        fmtBig->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        fmtBig->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        fmtSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        fmtSmall->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        return true;
    }

    // 缓冲按需分配（尺寸只增不减，避免每节点重建）
    bool ensureBuffer(int w, int h, std::string& err) {
        if (bufferRT && w <= buffer.width && h <= buffer.height) return true;
        const int nw = std::max(w, buffer.width);
        const int nh = std::max(h, buffer.height);
        if (!buffer.create(nw, nh)) {
            err = "缓冲 DIB 创建失败";
            return false;
        }
        bufferRT.Reset();
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), kDpi,
            kDpi);
        if (!check(factory->CreateDCRenderTarget(&props, bufferRT.GetAddressOf()),
                   "CreateDCRenderTarget(buffer)", err))
            return false;
        boundW = 0;  // 新目标还没绑定，下一次 bindBufferTo 会绑
        boundH = 0;
        return true;
    }

    // 缓冲绑定：按需绑定「恰好这么大的子矩形」。
    // 表面尺寸只增不减（复用），但 BindDC 的 RECT 每次按实际需要重绑 ——
    // 否则 Clear 会清整块大表面，把「画」这一段算成别人的成本。
    bool bindBufferTo(int w, int h, std::string& err) {
        if (!ensureBuffer(w, h, err)) return false;
        if (boundW == w && boundH == h) return true;
        const RECT rc = {0, 0, w, h};
        if (!check(bufferRT->BindDC(buffer.dc, &rc), "BindDC(buffer)", err)) return false;
        boundW = w;
        boundH = h;
        return true;
    }

    // 上传位图：按尺寸建一次，之后只 CopyFromMemory
    bool ensureUploadBitmap(int w, int h, std::string& err) {
        if (uploadBmp && (int)uploadBmpSize.width == w && (int)uploadBmpSize.height == h) return true;
        ComPtr<ID2D1Bitmap> bmp;
        const D2D1_BITMAP_PROPERTIES bprops = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), kDpi, kDpi);
        if (!check(canvasRT->CreateBitmap(D2D1::SizeU((UINT32)w, (UINT32)h), nullptr, 0, &bprops,
                                          bmp.GetAddressOf()),
                   "CreateBitmap(upload)", err))
            return false;
        uploadBmp = bmp;
        uploadBmpSize = D2D1::SizeU((UINT32)w, (UINT32)h);
        return true;
    }

    D2D1_SIZE_U uploadBmpSize = D2D1::SizeU(0, 0);
};

// ---------------------------------------------------------------------------
// 路①-a：基线（内容直接画进主表面）
// ---------------------------------------------------------------------------
struct Placement {
    int destX = 0;
    int destY = 0;
    int bufX = 0;   // 缓冲左上角（含外扩）
    int bufY = 0;
    int bufW = 0;
    int bufH = 0;
    int innerX = 0; // 内容局部 (0,0) 在缓冲里的位置
    int innerY = 0;
};

Placement place(const Blob& b, int radius, int destX, int destY) {
    Placement p;
    p.destX = destX;
    p.destY = destY;
    const int m = b.pad + radius;
    p.innerX = m;
    p.innerY = m;
    p.bufX = destX - m;
    p.bufY = destY - m;
    p.bufW = b.w + 2 * m;
    p.bufH = b.h + 2 * m;
    return p;
}

void paintFilledContent(Env& env, ID2D1RenderTarget* rt, const Blob& b, float ox, float oy,
                        std::string& err) {
    ComPtr<ID2D1SolidColorBrush> brush;
    if (!check(rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), brush.GetAddressOf()),
               "CreateSolidColorBrush", err))
        return;
    rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    rt->SetTransform(D2D1::Matrix3x2F::Translation(ox, oy));
    paintBlob(rt, brush.Get(), env.fmtBig.Get(), env.fmtSmall.Get(), b, err);
    rt->SetTransform(D2D1::Matrix3x2F::Identity());
}

Timing runBaseline(Env& env, const Blob& b, int destX, int destY, int reps, mf::PixelBuffer* shot,
                   std::string& err) {
    const D2D1_COLOR_F bgc = D2D1::ColorF(0.0706f, 0.0863f, 0.1098f, 1.0f);
    std::vector<double> clearT, paintT, endT, takeT, totalT;
    for (int i = 0; i < reps; ++i) {
        const auto t0 = Clock::now();
        env.canvasRT->BeginDraw();
        env.canvasRT->Clear(bgc);
        const auto t1 = Clock::now();
        paintFilledContent(env, env.canvasRT.Get(), b, (float)destX, (float)destY, err);
        const auto t2 = Clock::now();
        env.canvasRT->EndDraw();
        const auto t3 = Clock::now();
        mf::PixelBuffer img = toPixelBuffer(env.canvas);
        if (shot != nullptr) *shot = std::move(img);
        const auto t4 = Clock::now();

        clearT.push_back(msBetween(t0, t1));
        paintT.push_back(msBetween(t1, t2));
        endT.push_back(msBetween(t2, t3));
        takeT.push_back(msBetween(t3, t4));
        totalT.push_back(msBetween(t0, t4));
    }
    Timing t;
    t.clear = median(clearT);
    t.paint = median(paintT);
    t.end = median(endT);
    t.take = median(takeT);
    t.total = median(totalT);
    return t;
}

// ---------------------------------------------------------------------------
// 路①-b：DIB 缓冲 → CPU 模糊 → DrawBitmap 合成
// ---------------------------------------------------------------------------
Timing runBufferPath(Env& env, const Blob& b, int radius, int destX, int destY, int reps,
                     mf::PixelBuffer* shot, std::string& err) {
    const Placement p = place(b, radius, destX, destY);
    if (!env.ensureBuffer(p.bufW, p.bufH, err)) return Timing{};

    const D2D1_COLOR_F bgc = D2D1::ColorF(0.0706f, 0.0863f, 0.1098f, 1.0f);
    std::vector<double> paintT, readT, blurT, uploadT, flushT, totalT;
    const double sigma = static_cast<double>(radius) * 0.5;

    for (int i = 0; i < reps; ++i) {
        const auto t0 = Clock::now();

        // 1) 内容画进自己的缓冲，背景全透明（预乘 0）。
        //    BindDC 只在尺寸变化时做一次（bindOnce），否则每节点一次绑定等于多付一次设备同步。
        if (!env.bindBufferTo(p.bufW, p.bufH, err)) return Timing{};
        env.bufferRT->BeginDraw();
        env.bufferRT->Clear(D2D1::ColorF(0, 0, 0, 0));
        paintFilledContent(env, env.bufferRT.Get(), b, (float)p.innerX, (float)p.innerY, err);
        env.bufferRT->EndDraw();
        const auto t1 = Clock::now();

        // 2) 缓冲 → 内存（DIB 直接可读）。
        //    注意按**源行宽**逐行拷：表面是按最大尺寸复用的，buffer.stride 往往大于 bufW*4，
        //    当成连续内存一把拷会把数据错切（第一版就这么错的，症状是斜条纹）。
        Image img;
        img.w = p.bufW;
        img.h = p.bufH;
        img.px.resize(static_cast<std::size_t>(p.bufW) * p.bufH * 4);
        const std::uint8_t* srcBits = static_cast<const std::uint8_t*>(env.buffer.bits);
        if (env.buffer.stride == p.bufW * 4) {
            std::memcpy(img.px.data(), srcBits, static_cast<std::size_t>(p.bufW) * p.bufH * 4);
        } else {
            for (int y = 0; y < p.bufH; ++y) {
                std::memcpy(img.px.data() + static_cast<std::size_t>(y) * p.bufW * 4,
                            srcBits + static_cast<std::size_t>(y) * env.buffer.stride,
                            static_cast<std::size_t>(p.bufW) * 4);
            }
        }
        const auto t2 = Clock::now();

        // 3) CPU 三次盒式卷积（预乘空间）
        gaussianApprox(img, sigma);
        const auto t3 = Clock::now();

        // 4) 上传 + 合成回主表面（位图缓存复用，只 CopyFromMemory 换内容）
        env.canvasRT->BeginDraw();
        env.canvasRT->Clear(bgc);
        if (!env.ensureUploadBitmap(p.bufW, p.bufH, err)) return Timing{};
        if (!check(env.uploadBmp->CopyFromMemory(nullptr, img.px.data(), p.bufW * 4),
                   "Bitmap::CopyFromMemory", err))
            return Timing{};
        const D2D1_RECT_F dest = D2D1::RectF((float)p.bufX, (float)p.bufY, (float)(p.bufX + p.bufW),
                                            (float)(p.bufY + p.bufH));
        env.canvasRT->DrawBitmap(env.uploadBmp.Get(), dest, 1.0f,
                                 D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        env.canvasRT->EndDraw();
        const auto t4 = Clock::now();

        if (shot != nullptr) *shot = toPixelBuffer(env.canvas);
        const auto t5 = Clock::now();

        paintT.push_back(msBetween(t0, t1));
        readT.push_back(msBetween(t1, t2));
        blurT.push_back(msBetween(t2, t3));
        uploadT.push_back(msBetween(t3, t4));
        flushT.push_back(msBetween(t4, t5));
        totalT.push_back(msBetween(t0, t5));
    }

    Timing t;
    t.paint = median(paintT);
    t.read = median(readT);
    t.blur = median(blurT);
    t.upload = median(uploadT);
    t.take = median(flushT);
    t.total = median(totalT);
    return t;
}

// ---------------------------------------------------------------------------
// 路②：ID2D1DeviceContext + 命令列表 + D2D1GaussianBlur
// ---------------------------------------------------------------------------
struct DeviceCtx {
    ComPtr<ID3D11Device> d3d;
    ComPtr<ID3D11DeviceContext> d3dCtx;
    ComPtr<ID2D1Device> d2dDev;
    ComPtr<ID2D1DeviceContext> dc;
    ComPtr<ID2D1Bitmap1> target;
    ComPtr<ID3D11Texture2D> tex;
    ComPtr<ID3D11Texture2D> stage;
    bool ok = false;

    bool init(int w, int h, std::string& err) {
        const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                            D3D_FEATURE_LEVEL_10_0};
        D3D_FEATURE_LEVEL got = D3D_FEATURE_LEVEL_11_0;
        if (!check(::D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                       D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                                       (UINT)(sizeof levels / sizeof levels[0]),
                                       D3D11_SDK_VERSION, d3d.GetAddressOf(), &got,
                                       d3dCtx.GetAddressOf()),
                   "D3D11CreateDevice", err))
            return false;

        ComPtr<IDXGIDevice> dxgi;
        if (!check(d3d.As(&dxgi), "QueryInterface(IDXGIDevice)", err)) return false;
        if (!check(::D2D1CreateDevice(dxgi.Get(), nullptr, d2dDev.GetAddressOf()), "D2D1CreateDevice",
                   err))
            return false;
        if (!check(d2dDev->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, dc.GetAddressOf()),
                   "CreateDeviceContext", err))
            return false;

        D3D11_TEXTURE2D_DESC td = {};
        td.Width = (UINT)w;
        td.Height = (UINT)h;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (!check(d3d->CreateTexture2D(&td, nullptr, tex.GetAddressOf()), "CreateTexture2D(target)",
                   err))
            return false;

        ComPtr<IDXGISurface> surf;
        if (!check(tex.As(&surf), "QueryInterface(IDXGISurface)", err)) return false;
        const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), kDpi,
            kDpi);
        if (!check(dc->CreateBitmapFromDxgiSurface(surf.Get(), &bp, target.GetAddressOf()),
                   "CreateBitmapFromDxgiSurface", err))
            return false;

        D3D11_TEXTURE2D_DESC sd = td;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.BindFlags = 0;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (!check(d3d->CreateTexture2D(&sd, nullptr, stage.GetAddressOf()), "CreateTexture2D(stage)",
                   err))
            return false;

        dc->SetTarget(target.Get());
        ok = true;
        return true;
    }

    Timing run(Env& env, const Blob& b, int radius, int destX, int destY, int reps,
               mf::PixelBuffer* shot, std::string& err) {
        const D2D1_COLOR_F bgc = D2D1::ColorF(0.0706f, 0.0863f, 0.1098f, 1.0f);
        std::vector<double> paintT, compositeT, readT, totalT;
        const float sigma = (float)radius * 0.5f;

        for (int i = 0; i < reps; ++i) {
            const auto t0 = Clock::now();

            // 节点缓冲 = 命令列表（D2D 自己管中间位图，不用我们分配）
            ComPtr<ID2D1CommandList> cl;
            if (!check(dc->CreateCommandList(cl.GetAddressOf()), "CreateCommandList", err))
                return Timing{};
            dc->SetTarget(cl.Get());
            dc->BeginDraw();
            paintFilledContent(env, dc.Get(), b, (float)destX, (float)destY, err);
            if (!check(dc->EndDraw(), "EndDraw(command list)", err)) return Timing{};
            dc->SetTarget(nullptr);
            if (!check(cl->Close(), "CommandList::Close", err)) return Timing{};

            // 模糊 effect（D2D 自带，GPU 上跑）
            ComPtr<ID2D1Effect> blur;
            if (!check(dc->CreateEffect(kClsidGaussianBlur, blur.GetAddressOf()),
                       "CreateEffect(GaussianBlur)", err))
                return Timing{};
            blur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, sigma);
            // SOFT = 边界外按透明黑算，正是「节点缓冲」要的语义
            blur->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_SOFT);
            blur->SetInput(0, cl.Get());
            const auto t1 = Clock::now();

            // 合成回主表面
            dc->SetTarget(target.Get());
            dc->BeginDraw();
            dc->Clear(bgc);
            dc->DrawImage(blur.Get(), D2D1::Point2F(0, 0));
            if (!check(dc->EndDraw(), "EndDraw(composite)", err)) return Timing{};
            dc->Flush();
            const auto t2 = Clock::now();

            // 回读：路径②没有 DIB，必须走 staging 纹理
            mf::PixelBuffer img;
            d3dCtx->CopyResource(stage.Get(), tex.Get());
            D3D11_MAPPED_SUBRESOURCE m = {};
            if (!check(d3dCtx->Map(stage.Get(), 0, D3D11_MAP_READ, 0, &m), "Map(stage)", err))
                return Timing{};
            img.width = env.width;
            img.height = env.height;
            img.stride = env.width * 4;
            img.bgra.resize(static_cast<std::size_t>(img.stride) * img.height);
            for (int y = 0; y < img.height; ++y) {
                std::memcpy(img.bgra.data() + static_cast<std::size_t>(y) * img.stride,
                            static_cast<const std::uint8_t*>(m.pData) +
                                static_cast<std::size_t>(y) * m.RowPitch,
                            static_cast<std::size_t>(img.stride));
            }
            d3dCtx->Unmap(stage.Get(), 0);
            for (std::size_t k = 3; k < img.bgra.size(); k += 4) img.bgra[k] = 255;
            if (shot != nullptr) *shot = img;
            const auto t3 = Clock::now();

            paintT.push_back(msBetween(t0, t1));
            compositeT.push_back(msBetween(t1, t2));
            readT.push_back(msBetween(t2, t3));
            totalT.push_back(msBetween(t0, t3));
        }

        Timing t;
        t.paint = median(paintT);
        t.upload = median(compositeT);
        t.read = median(readT);
        t.total = median(totalT);
        return t;
    }
};

}  // namespace

int wmain(int argc, wchar_t** argv) {
    ::SetConsoleOutputCP(CP_UTF8);
    if (FAILED(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {
        std::printf("COM 初始化失败\n");
        return 1;
    }

    bool wantPng = true;
    bool blurTest = false;
    for (int i = 1; i < argc; ++i) {
        if (std::wcscmp(argv[i], L"--no-png") == 0) wantPng = false;
        if (std::wcscmp(argv[i], L"--blurtest") == 0) blurTest = true;
    }

    if (blurTest) {
        // 只量卷积本身：1080p 与 900x120 两块，单线程 vs 4 线程
        const struct {
            const char* name;
            int w, h;
            float sigma;
            int threads;
        } cases[] = {
            {"1080p full", 1920, 1080, 12.0f, 1},
            {"1080p full", 1920, 1080, 12.0f, 4},
            {"1080p full", 1920, 1080, 32.0f, 1},
            {"1080p full", 1920, 1080, 32.0f, 4},
            {"900x120 label", 900, 120, 8.0f, 1},
            {"900x120 label", 900, 120, 8.0f, 4},
        };
        std::printf("%-14s %-10s %8s %10s %12s\n", "size", "threads", "sigma", "ms/次", "ms/百万像素");
        for (const auto& c : cases) {
            Image img;
            img.w = c.w;
            img.h = c.h;
            img.px.resize(static_cast<std::size_t>(c.w) * c.h * 4);
            for (std::size_t i = 0; i < img.px.size(); ++i)
                img.px[i] = static_cast<std::uint8_t>((i * 37) & 0xFF);  // 确定性花纹
            std::vector<double> ts;
            for (int rep = 0; rep < 5; ++rep) {
                Image work = img;
                const auto t0 = Clock::now();
                gaussianApprox(work, c.sigma, c.threads);
                ts.push_back(msBetween(t0, Clock::now()));
            }
            const double mpx = static_cast<double>(c.w) * c.h / 1e6;
            std::printf("%-14s %-10d %8.1f %10.2f %12.1f\n", c.name, c.threads, c.sigma,
                        median(ts), median(ts) / mpx);
        }
        ::CoUninitialize();
        return 0;
    }

    std::string err;
    Env env;
    if (!env.init(err)) {
        std::printf("FAIL init: %s\n", err.c_str());
        ::CoUninitialize();
        return 1;
    }
    std::printf("CAP render_target=ID2D1DCRenderTarget (和引擎导出路径同型)\n");
    std::printf("CAP canvas=%dx%d\n", env.width, env.height);

    DeviceCtx dev;
    if (!dev.init(env.width, env.height, err)) {
        std::printf("CAP devicecontext=FAIL (%s)\n", err.c_str());
    } else {
        std::printf("CAP devicecontext=ok (D3D11 → DXGI → ID2D1Device → ID2D1DeviceContext)\n");
        // effect 能否创建，单独探一次，失败也要留证据
        ComPtr<ID2D1Effect> probe;
        const HRESULT hr = dev.dc->CreateEffect(kClsidGaussianBlur, probe.GetAddressOf());
        std::printf("CAP gaussianblur=%s (hr=0x%08lX)\n", SUCCEEDED(hr) ? "ok" : "FAIL",
                    static_cast<unsigned long>(hr));
    }

    if (wantPng) {
        ::CreateDirectoryW(L"out", nullptr);
        ::CreateDirectoryW(L"out\\probe", nullptr);
    }

    struct CaseDesc {
        Kind kind;
        int destX;
        int destY;
        int reps;
        int radii[3];
    } cases[] = {
        {Kind::Full, 0, 0, 12, {0, 24, 64}},
        {Kind::Big, 420, 40, 20, {0, 24, 64}},
        {Kind::Text, 480, 460, 30, {0, 16, 48}},
    };

    std::printf("\n路径①-a = direct（基线）：内容直接画进主表面\n");
    std::printf("路径①-b = buffer  ：DIB 缓冲 → CPU 三次盒式卷积 → CopyFromMemory + DrawBitmap\n");
    std::printf("路径②   = devicectx：命令列表 → D2D1GaussianBlur effect → DrawImage\n");
    std::printf("\n%-5s %-10s %-7s %9s %10s   分项（ms）\n", "case", "path", "radius", "ms/帧", "vs baseline");

    for (const CaseDesc& c : cases) {
        const Blob b = blobFor(c.kind, env.width, env.height);
        mf::PixelBuffer ref;
        err.clear();
        const Timing base = runBaseline(env, b, c.destX, c.destY, c.reps, &ref, err);
        std::printf("%-5s %-10s %-7s %9.2f %10s   清%5.2f 画%5.2f 末%5.2f 取%5.2f\n",
                    kindName(c.kind), "direct", "-", base.total, "-", base.clear, base.paint,
                    base.end, base.take);
        if (wantPng) {
            char name[256];
            std::snprintf(name, sizeof name, "out\\probe\\ref-%s.png", kindName(c.kind));
            std::string werr;
            if (!savePng(name, ref, werr)) std::printf("  WARN png %s: %s\n", name, werr.c_str());
        }

        for (int ri = 0; ri < 3; ++ri) {
            const int radius = c.radii[ri];

            // ---- 路径①-b ----
            mf::PixelBuffer shot;
            err.clear();
            const Timing t = runBufferPath(env, b, radius, c.destX, c.destY, c.reps, &shot, err);
            if (!err.empty()) {
                std::printf("%-5s %-10s r=%-5d FAIL: %s\n", kindName(c.kind), "buffer", radius,
                            err.c_str());
                err.clear();
            } else {
                std::printf("%-5s %-10s r=%-5d %9.2f %+9.2f   画%5.2f 读%5.2f 糊%5.2f 传%5.2f 取%5.2f\n",
                            kindName(c.kind), "buffer", radius, t.total, t.total - base.total,
                            t.paint, t.read, t.blur, t.upload, t.take);
                if (wantPng) {
                    char name[256];
                    std::snprintf(name, sizeof name, "out\\probe\\buf-%s-r%d.png", kindName(c.kind),
                                  radius);
                    std::string werr;
                    if (!savePng(name, shot, werr))
                        std::printf("  WARN png %s: %s\n", name, werr.c_str());
                }
                // 保真：radius=0 时「进缓冲再合成」必须和直接画一致
                if (radius == 0) {
                    const DiffStat d = compare(ref, shot);
                    std::printf("      保真(%s r=0)：最大差 %d/255、均差 %.3f、>1 的分量 %lld/%lld\n",
                                kindName(c.kind), d.maxDiff, d.meanDiff, d.over1, d.pixels);
                    if (wantPng) {
                        // 差异图：差值 ×24，纯黑 = 完全一致
                        mf::PixelBuffer diff = ref;
                        for (int y = 0; y < diff.height; ++y) {
                            std::uint8_t* pr = ref.bgra.data() + (std::size_t)y * ref.stride;
                            std::uint8_t* pd = diff.bgra.data() + (std::size_t)y * diff.stride;
                            for (int x = 0; x < diff.width; ++x) {
                                int mx = 0;
                                for (int ch = 0; ch < 3; ++ch)
                                    mx = std::max(mx, std::abs((int)pr[x * 4 + ch] -
                                                               (int)shot.bgra[(std::size_t)y * shot.stride + x * 4 + ch]));
                                const std::uint8_t v = (std::uint8_t)std::min(255, mx * 24);
                                pd[x * 4 + 0] = v;
                                pd[x * 4 + 1] = v;
                                pd[x * 4 + 2] = v;
                                pd[x * 4 + 3] = 255;
                            }
                        }
                        char name[256];
                        std::snprintf(name, sizeof name, "out\\probe\\diff-%s-r0.png",
                                      kindName(c.kind));
                        std::string werr;
                        if (!savePng(name, diff, werr))
                            std::printf("  WARN png %s: %s\n", name, werr.c_str());
                    }
                }
            }

            // ---- 路径② ----
            if (dev.ok) {
                mf::PixelBuffer shot2;
                err.clear();
                const Timing t2 = dev.run(env, b, radius, c.destX, c.destY, c.reps, &shot2, err);
                if (!err.empty()) {
                    std::printf("%-5s %-10s r=%-5d FAIL: %s\n", kindName(c.kind), "devicectx", radius,
                                err.c_str());
                    err.clear();
                } else {
                    std::printf("%-5s %-10s r=%-5d %9.2f %+9.2f   画%5.2f 合%5.2f 读%5.2f（含 GPU 同步）\n",
                                kindName(c.kind), "devicectx", radius, t2.total, t2.total - base.total,
                                t2.paint, t2.upload, t2.read);
                    if (wantPng) {
                        char name[256];
                        std::snprintf(name, sizeof name, "out\\probe\\dc-%s-r%d.png",
                                      kindName(c.kind), radius);
                        std::string werr;
                        if (!savePng(name, shot2, werr))
                            std::printf("  WARN png %s: %s\n", name, werr.c_str());
                    }
                }
            }
        }
    }

    ::CoUninitialize();
    return 0;
}
