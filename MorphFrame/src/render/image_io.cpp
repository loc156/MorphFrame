// ===========================================================================
// image_io.cpp —— WIC 写 PNG + 盒式降采样
// ===========================================================================

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <wincodec.h>
#include <wrl/client.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "image_io.hpp"

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

using Microsoft::WRL::ComPtr;

namespace mf {
namespace {

std::string hrText(const char* what, HRESULT hr) {
    char buf[192];
    std::snprintf(buf, sizeof buf, "%s 失败（HRESULT 0x%08lX）", what,
                  static_cast<unsigned long>(hr));
    return buf;
}

}  // namespace

PixelBuffer boxDownsample(const PixelBuffer& src, int factor) {
    if (factor <= 1 || src.width <= 0 || src.height <= 0) return src;

    PixelBuffer out;
    out.width = src.width / factor;
    out.height = src.height / factor;
    out.stride = out.width * 4;
    out.bgra.assign(static_cast<std::size_t>(out.stride) * out.height, 0u);

    const int n = factor * factor;
    for (int y = 0; y < out.height; ++y) {
        for (int x = 0; x < out.width; ++x) {
            int acc[4] = {0, 0, 0, 0};
            for (int dy = 0; dy < factor; ++dy) {
                const std::uint8_t* row =
                    src.bgra.data() +
                    static_cast<std::size_t>(y * factor + dy) * src.stride +
                    static_cast<std::size_t>(x * factor) * 4;
                for (int dx = 0; dx < factor; ++dx, row += 4) {
                    acc[0] += row[0];
                    acc[1] += row[1];
                    acc[2] += row[2];
                    acc[3] += row[3];
                }
            }
            std::uint8_t* dst = out.bgra.data() +
                                static_cast<std::size_t>(y) * out.stride +
                                static_cast<std::size_t>(x) * 4;
            dst[0] = static_cast<std::uint8_t>(acc[0] / n);
            dst[1] = static_cast<std::uint8_t>(acc[1] / n);
            dst[2] = static_cast<std::uint8_t>(acc[2] / n);
            dst[3] = static_cast<std::uint8_t>(acc[3] / n);
        }
    }
    return out;
}

bool writePng(const std::wstring& path, const PixelBuffer& img, std::string& error) {
    if (img.width <= 0 || img.height <= 0 || img.bgra.empty()) {
        error = "空图像，没东西可写";
        return false;
    }

    HRESULT hr = S_OK;

    ComPtr<IWICImagingFactory> wic;
    hr = ::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                            IID_PPV_ARGS(wic.GetAddressOf()));
    if (FAILED(hr) || !wic) {
        error = hrText("CoCreateInstance(CLSID_WICImagingFactory)", hr);
        return false;
    }

    ComPtr<IWICStream> stream;
    hr = wic->CreateStream(stream.GetAddressOf());
    if (FAILED(hr) || !stream) {
        error = hrText("IWICImagingFactory::CreateStream", hr);
        return false;
    }
    hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
    if (FAILED(hr)) {
        error = hrText("IWICStream::InitializeFromFilename（路径写不进去？）", hr);
        return false;
    }

    ComPtr<IWICBitmapEncoder> encoder;
    hr = wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.GetAddressOf());
    if (FAILED(hr) || !encoder) {
        error = hrText("CreateEncoder(PNG)", hr);
        return false;
    }
    hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
    if (FAILED(hr)) {
        error = hrText("IWICBitmapEncoder::Initialize", hr);
        return false;
    }

    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> props;
    hr = encoder->CreateNewFrame(frame.GetAddressOf(), props.GetAddressOf());
    if (FAILED(hr) || !frame) {
        error = hrText("CreateNewFrame", hr);
        return false;
    }
    hr = frame->Initialize(props.Get());
    if (FAILED(hr)) {
        error = hrText("IWICBitmapFrameEncode::Initialize", hr);
        return false;
    }
    hr = frame->SetSize(static_cast<UINT>(img.width), static_cast<UINT>(img.height));
    if (FAILED(hr)) {
        error = hrText("SetSize", hr);
        return false;
    }

    // 编码器可能改掉你请求的格式，所以必须检查回填值。
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    hr = frame->SetPixelFormat(&format);
    if (FAILED(hr) || !::IsEqualGUID(format, GUID_WICPixelFormat32bppBGRA)) {
        error = "PNG 编码器不接受 32bppBGRA（这不该发生）";
        return false;
    }

    hr = frame->WritePixels(static_cast<UINT>(img.height), static_cast<UINT>(img.stride),
                            static_cast<UINT>(img.stride * img.height),
                            const_cast<BYTE*>(img.bgra.data()));
    if (FAILED(hr)) {
        error = hrText("WritePixels", hr);
        return false;
    }

    hr = frame->Commit();
    if (FAILED(hr)) {
        error = hrText("frame->Commit", hr);
        return false;
    }
    hr = encoder->Commit();
    if (FAILED(hr)) {
        error = hrText("encoder->Commit", hr);
        return false;
    }
    return true;
}

}  // namespace mf
