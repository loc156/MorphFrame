#pragma once

// ===========================================================================
// dc_canvas.hpp —— v1 的 blur 账单：设备上下文出图（附录 D）
// ===========================================================================
//
// 老后端是 **RT 级**（`ID2D1HwndRenderTarget` / `ID2D1DCRenderTarget`），拿不到 effect，
// 所以 blur 只能 CPU 做（D1 实测满帧 141–181ms）。这一层把 v1 的出图换成
//
//   D3D11 设备 → DXGI 设备 → ID2D1Device → ID2D1DeviceContext → DXGI 位图目标
//
// 于是 `D2D1GaussianBlur` 可用，节点级模糊 1–2ms（D1 实测）。代价是回读：
// 每帧多一次 `CopyResource` + `Map`（D1 实测 2–8ms）。
//
// **只服务 v1 出图**：老路径（v0.2 出图 / 预览 / 播放器）完全不经过这里，
// 所以那几条路的输出与行为一个字节都不变。
// ===========================================================================

#include <string>

#include <d2d1_1.h>
#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>

#include "render/draw_list.hpp"
#include "render/image_io.hpp"  // PixelBuffer

namespace mf {

class Renderer;

class DcCanvas {
public:
    ~DcCanvas();

    // 把一帧画进离屏目标并回读成 BGRA（alpha 强制 255）。
    // `software = true` 用 WARP 软光栅（无 GPU / 远程桌面时兜底）。
    bool render(Renderer& renderer, const DrawList& dl, int widthPx, int heightPx, Color background,
                PixelBuffer& out, std::string& error, bool software = false);

    // 上一次 render 是不是走的"带 effect"的路径（诊断用）
    bool lastFrameUsedEffects() const { return true; }

private:
    bool ensureDevice(bool software, std::string& error);
    bool ensureTargets(int widthPx, int heightPx, std::string& error);

    Microsoft::WRL::ComPtr<ID3D11Device> d3d_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> d3dCtx_;
    Microsoft::WRL::ComPtr<ID2D1Factory1> factory_;
    Microsoft::WRL::ComPtr<ID2D1Device> d2dDevice_;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> dc_;

    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture_;   // 渲染目标
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging_;   // 回读
    Microsoft::WRL::ComPtr<IDXGISurface> surface_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> target_;

    int width_ = 0;
    int height_ = 0;
    bool software_ = false;
};

}  // namespace mf
