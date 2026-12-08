// ===========================================================================
// dc_canvas.cpp —— D3D11 + D2D 设备上下文 + DXGI 位图目标 + staging 回读
// ===========================================================================

#include "render/dc_canvas.hpp"

#include <d2d1helper.h>

#include <cstring>

#include "render/renderer_d2d.hpp"

// 这个项目靠 #pragma 挂库（vcxproj 里没有 AdditionalDependencies）
#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

namespace mf {
namespace {

std::string hrText(const char* what, HRESULT hr) {
    char buf[256];
    std::snprintf(buf, sizeof buf, "%s 失败（HRESULT 0x%08lX）", what,
                  static_cast<unsigned long>(hr));
    return buf;
}

}  // namespace

DcCanvas::~DcCanvas() = default;

bool DcCanvas::ensureDevice(bool software, std::string& error) {
    if (dc_ && software_ == software) return true;
    // 换驱动类型（硬件 ↔ WARP）要全部重建
    target_.Reset();
    surface_.Reset();
    staging_.Reset();
    texture_.Reset();
    dc_.Reset();
    d2dDevice_.Reset();
    factory_.Reset();
    d3dCtx_.Reset();
    d3d_.Reset();

    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;  // D2D 要求 BGRA 支持
    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
                                  D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL got = D3D_FEATURE_LEVEL_10_0;
    HRESULT hr = ::D3D11CreateDevice(
        nullptr, software ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
        levels, static_cast<UINT>(sizeof levels / sizeof levels[0]), D3D11_SDK_VERSION,
        d3d_.GetAddressOf(), &got, d3dCtx_.GetAddressOf());
    if (FAILED(hr) || !d3d_) {
        error = hrText("D3D11CreateDevice", hr);
        return false;
    }

    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
    hr = d3d_.As(&dxgiDevice);
    if (FAILED(hr) || !dxgiDevice) {
        error = hrText("QueryInterface(IDXGIDevice)", hr);
        return false;
    }

    D2D1_FACTORY_OPTIONS options{};
    hr = ::D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &options,
                             reinterpret_cast<void**>(factory_.GetAddressOf()));
    if (FAILED(hr) || !factory_) {
        error = hrText("D2D1CreateFactory(ID2D1Factory1)", hr);
        return false;
    }

    hr = factory_->CreateDevice(dxgiDevice.Get(), d2dDevice_.GetAddressOf());
    if (FAILED(hr) || !d2dDevice_) {
        error = hrText("ID2D1Factory1::CreateDevice", hr);
        return false;
    }
    hr = d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,
                                         dc_.GetAddressOf());
    if (FAILED(hr) || !dc_) {
        error = hrText("CreateDeviceContext", hr);
        return false;
    }
    // 1 DIP = 1 像素（离屏目标不需要 DPI 缩放），否则 96/120 会让整幅图缩小
    dc_->SetDpi(96.0f, 96.0f);
    dc_->SetUnitMode(D2D1_UNIT_MODE_PIXELS);

    software_ = software;
    width_ = 0;
    height_ = 0;
    return true;
}

bool DcCanvas::ensureTargets(int widthPx, int heightPx, std::string& error) {
    if (target_ && width_ == widthPx && height_ == heightPx) return true;
    target_.Reset();
    surface_.Reset();
    staging_.Reset();
    texture_.Reset();
    width_ = 0;
    height_ = 0;

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(widthPx);
    desc.Height = static_cast<UINT>(heightPx);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

    HRESULT hr = d3d_->CreateTexture2D(&desc, nullptr, texture_.GetAddressOf());
    if (FAILED(hr) || !texture_) {
        error = hrText("CreateTexture2D（渲染目标）", hr);
        return false;
    }
    hr = texture_.As(&surface_);
    if (FAILED(hr) || !surface_) {
        error = hrText("QueryInterface(IDXGISurface)", hr);
        return false;
    }

    const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
    hr = dc_->CreateBitmapFromDxgiSurface(surface_.Get(), &props, target_.GetAddressOf());
    if (FAILED(hr) || !target_) {
        error = hrText("CreateBitmapFromDxgiSurface", hr);
        return false;
    }

    D3D11_TEXTURE2D_DESC stageDesc = desc;
    stageDesc.Usage = D3D11_USAGE_STAGING;
    stageDesc.BindFlags = 0;
    stageDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = d3d_->CreateTexture2D(&stageDesc, nullptr, staging_.GetAddressOf());
    if (FAILED(hr) || !staging_) {
        error = hrText("CreateTexture2D（回读）", hr);
        return false;
    }

    width_ = widthPx;
    height_ = heightPx;
    return true;
}

bool DcCanvas::render(Renderer& renderer, const DrawList& dl, int widthPx, int heightPx,
                      Color background, PixelBuffer& out, std::string& error, bool software) {
    if (widthPx <= 0 || heightPx <= 0) {
        error = "画布尺寸不合法";
        return false;
    }
    if (!ensureDevice(software, error)) return false;
    if (!ensureTargets(widthPx, heightPx, error)) return false;

    dc_->SetTarget(target_.Get());
    dc_->BeginDraw();
    dc_->Clear(D2D1::ColorF(background.r, background.g, background.b, background.a));
    const HRESULT clearHr = dc_->EndDraw();
    if (FAILED(clearHr) && clearHr != D2DERR_RECREATE_TARGET) {
        error = hrText("EndDraw（清屏）", clearHr);
        return false;
    }

    // 带 effect 的绘制自己管 BeginDraw/EndDraw（模糊要切目标到命令列表）
    if (!renderer.paintWithEffects(dc_.Get(), dl, error)) return false;

    d3dCtx_->CopyResource(staging_.Get(), texture_.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    const HRESULT mapHr = d3dCtx_->Map(staging_.Get(), 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(mapHr)) {
        error = hrText("Map（回读）", mapHr);
        return false;
    }

    out.width = widthPx;
    out.height = heightPx;
    out.stride = widthPx * 4;
    out.bgra.resize(static_cast<std::size_t>(out.stride) * static_cast<std::size_t>(heightPx));
    const auto* src = static_cast<const std::uint8_t*>(mapped.pData);
    for (int y = 0; y < heightPx; ++y) {
        std::memcpy(&out.bgra[static_cast<std::size_t>(y) * out.stride],
                    src + static_cast<std::size_t>(y) * mapped.RowPitch,
                    static_cast<std::size_t>(out.stride));
    }
    d3dCtx_->Unmap(staging_.Get(), 0);

    // 目标是不透明（清屏色 alpha = 1），这里再兜一层，保证 PNG 不会出现半透明黑边
    for (std::size_t i = 3; i < out.bgra.size(); i += 4) out.bgra[i] = 255;
    return true;
}

}  // namespace mf
