// ===========================================================================
// export_mf.cpp —— Media Foundation SinkWriter 写 MP4（H.264）
// ===========================================================================
//
// 流程（和 WIC 写 PNG 是同一种「先建容器再灌数据」的套路）：
//
//   MFStartup
//   MFCreateSinkWriterFromURL(路径)
//   AddStream(输出类型 = H.264)            ← 我出什么
//   SetInputMediaType(输入类型 = RGB32)    ← 你喂我什么
//   BeginWriting
//     每帧：MFCreateMemoryBuffer → 拷像素 → MFCreateSample → 设时间戳 → WriteSample
//   Finalize                               ← 不调用文件就是坏的
//
// 时间戳单位是 100 纳秒（1e7 分之一秒）。60fps 一帧 = 166667。
// 时间必须严格递增，否则 SinkWriter 会丢帧或报错。
// ===========================================================================

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <numeric>

#include "export_mf.hpp"
#include "text_util.hpp"

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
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

// MFStartup 是进程级的，重复调用会返回 S_FALSE，所以只做一次。
bool ensureMfStarted(std::string& error) {
    static bool started = false;
    if (started) return true;
    const HRESULT hr = ::MFStartup(MF_VERSION, MFSTARTUP_FULL);
    if (FAILED(hr)) {
        error = hrText("MFStartup", hr);
        return false;
    }
    started = true;
    return true;
}

// 60 → 60/1；29.97 → 2997/100。MF 要求用分子/分母表达帧率。
void pickRate(double fps, UINT32& num, UINT32& den) {
    UINT32 n = static_cast<UINT32>(std::llround(fps * 1000.0));
    UINT32 d = 1000;
    const UINT32 g = std::gcd(n, d);
    if (g > 1) {
        n /= g;
        d /= g;
    }
    num = n;
    den = d;
}

int autoBitrate(int w, int h, double fps) {
    // 经验值：像素量 × 帧率 × 0.08 bit。1080p60 ≈ 10 Mbps。
    return static_cast<int>(static_cast<double>(w) * h * fps * 0.08);
}

}  // namespace

struct Mp4Writer::Impl {
    ComPtr<IMFSinkWriter> writer;
    DWORD stream = 0;
    UINT32 width = 0;
    UINT32 height = 0;
    LONGLONG duration = 1;  // 100ns
};

Mp4Writer::Mp4Writer() : impl_(new Impl()) {}

Mp4Writer::~Mp4Writer() {
    delete impl_;
    impl_ = nullptr;
}

bool Mp4Writer::open(const std::string& pathUtf8, int width, int height, double fps, int bitrate,
                     std::string& error) {
    if (impl_ == nullptr) {
        error = "内部错误：Impl 为空";
        return false;
    }
    if (impl_->writer) {
        error = "这个写入器已经打开过文件了";
        return false;
    }
    if (width < 16 || height < 16) {
        error = "视频尺寸太小";
        return false;
    }
    if ((width % 2) != 0 || (height % 2) != 0) {
        // 4:2:0 色度抽样要求偶数。宁可报错，也不要偷偷裁掉一个像素 ——
        // 那样以后对不上画面尺寸，查起来更痛苦。
        error = "H.264 要求宽高都是偶数，请把 --size 改成偶数";
        return false;
    }
    if (!(fps > 0.0)) {
        error = "帧率必须大于 0";
        return false;
    }
    if (!ensureMfStarted(error)) return false;

    impl_->width = static_cast<UINT32>(width);
    impl_->height = static_cast<UINT32>(height);
    impl_->duration = static_cast<LONGLONG>(std::llround(10000000.0 / fps));

    UINT32 num = 0;
    UINT32 den = 1;
    pickRate(fps, num, den);

    const std::wstring path = toWide(pathUtf8);
    HRESULT hr = ::MFCreateSinkWriterFromURL(path.c_str(), nullptr, nullptr,
                                             impl_->writer.GetAddressOf());
    if (FAILED(hr)) {
        error = hrText("MFCreateSinkWriterFromURL（路径写不进去，或者扩展名不是视频）", hr);
        return false;
    }

    // ---- 输出类型：我要 H.264 ----
    ComPtr<IMFMediaType> outType;
    hr = ::MFCreateMediaType(outType.GetAddressOf());
    if (FAILED(hr)) {
        error = hrText("MFCreateMediaType(输出)", hr);
        return false;
    }
    const int br = bitrate > 0 ? bitrate : autoBitrate(width, height, fps);
    outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    outType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    outType->SetUINT32(MF_MT_AVG_BITRATE, static_cast<UINT32>(br));
    outType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    ::MFSetAttributeSize(outType.Get(), MF_MT_FRAME_SIZE, impl_->width, impl_->height);
    ::MFSetAttributeRatio(outType.Get(), MF_MT_FRAME_RATE, num, den);
    ::MFSetAttributeRatio(outType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

    hr = impl_->writer->AddStream(outType.Get(), &impl_->stream);
    if (FAILED(hr)) {
        error = hrText("AddStream(H.264)（这台机器可能缺 Media Feature Pack）", hr);
        return false;
    }

    // ---- 输入类型：我喂你 BGRA ----
    // MF 叫它 RGB32：DWORD 里是 0x00RRGGBB，落到内存字节就是 B,G,R,X，
    // 和我们的 PixelBuffer 布局一模一样，所以不需要转换。
    ComPtr<IMFMediaType> inType;
    hr = ::MFCreateMediaType(inType.GetAddressOf());
    if (FAILED(hr)) {
        error = hrText("MFCreateMediaType(输入)", hr);
        return false;
    }
    inType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    inType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    // 正的 stride 表示 top-down。不设的话 MF 默认 bottom-up，画面会上下颠倒。
    inType->SetUINT32(MF_MT_DEFAULT_STRIDE, impl_->width * 4u);
    inType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    ::MFSetAttributeSize(inType.Get(), MF_MT_FRAME_SIZE, impl_->width, impl_->height);
    ::MFSetAttributeRatio(inType.Get(), MF_MT_FRAME_RATE, num, den);
    ::MFSetAttributeRatio(inType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

    hr = impl_->writer->SetInputMediaType(impl_->stream, inType.Get(), nullptr);
    if (FAILED(hr)) {
        error = hrText("SetInputMediaType(RGB32)", hr);
        return false;
    }

    hr = impl_->writer->BeginWriting();
    if (FAILED(hr)) {
        error = hrText("BeginWriting", hr);
        return false;
    }
    return true;
}

bool Mp4Writer::writeFrame(const PixelBuffer& img, long long frameIndex, std::string& error) {
    if (impl_ == nullptr || !impl_->writer) {
        error = "写入器没打开";
        return false;
    }
    if (static_cast<UINT32>(img.width) != impl_->width ||
        static_cast<UINT32>(img.height) != impl_->height) {
        error = "帧尺寸和视频尺寸不一致";
        return false;
    }

    const DWORD bytes = static_cast<DWORD>(img.byteSize());

    ComPtr<IMFMediaBuffer> buffer;
    HRESULT hr = ::MFCreateMemoryBuffer(bytes, buffer.GetAddressOf());
    if (FAILED(hr)) {
        error = hrText("MFCreateMemoryBuffer", hr);
        return false;
    }
    BYTE* dst = nullptr;
    hr = buffer->Lock(&dst, nullptr, nullptr);
    if (FAILED(hr) || dst == nullptr) {
        error = hrText("IMFMediaBuffer::Lock", hr);
        return false;
    }
    std::memcpy(dst, img.bgra.data(), bytes);
    buffer->Unlock();
    buffer->SetCurrentLength(bytes);

    ComPtr<IMFSample> sample;
    hr = ::MFCreateSample(sample.GetAddressOf());
    if (FAILED(hr)) {
        error = hrText("MFCreateSample", hr);
        return false;
    }
    sample->AddBuffer(buffer.Get());
    sample->SetSampleTime(frameIndex * impl_->duration);
    sample->SetSampleDuration(impl_->duration);

    hr = impl_->writer->WriteSample(impl_->stream, sample.Get());
    if (FAILED(hr)) {
        error = hrText("WriteSample", hr);
        return false;
    }
    return true;
}

bool Mp4Writer::close(std::string& error) {
    if (impl_ == nullptr || !impl_->writer) return true;
    const HRESULT hr = impl_->writer->Finalize();
    impl_->writer.Reset();
    if (FAILED(hr)) {
        error = hrText("Finalize", hr);
        return false;
    }
    return true;
}

}  // namespace mf
