#pragma once

// ===========================================================================
// image_io.hpp —— 像素出盘（PNG）与超采样降采样
// ===========================================================================
//
// WIC（Windows Imaging Component）是系统自带的图片编解码器：
//   CLSID_WICImagingFactory → CreateEncoder(GUID_ContainerFormatPng) → WritePixels
// 零第三方依赖就能出 PNG，也是以后读图片资源用的同一个组件。
// ===========================================================================

#include <string>

#include "renderer_d2d.hpp"

namespace mf {

// 盒式降采样。SSAA 的做法：整帧按 2x/3x 渲染，再平均缩回目标尺寸。
// 注意：这里是在 sRGB 空间直接平均（符合直觉、也是很多渲染器的做法），
// 严格来说应该先转线性再平均，边缘会更准一点；以后要做「更干净的抗锯齿」时
// 再换伽马正确版本。
PixelBuffer boxDownsample(const PixelBuffer& src, int factor);

// 把 BGRA 像素写成 PNG。img 必须是「非预乘、alpha=255」。
bool writePng(const std::wstring& path, const PixelBuffer& img, std::string& error);

}  // namespace mf
