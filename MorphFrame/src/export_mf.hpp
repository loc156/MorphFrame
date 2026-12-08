#pragma once

// ===========================================================================
// export_mf.hpp —— 用系统自带的 Media Foundation 直接写 MP4（H.264）
// ===========================================================================
//
// 为什么不用 ffmpeg：把 ffmpeg 做默认路径意味着用户得先装它。MF 是系统组件，
// 装了 Windows 就有（N 版需要 Media Feature Pack），零第三方依赖、零分发成本。
// ffmpeg 留作可选后端（画质/编码参数控制更好），以后再加。
//
// 用 pimpl 挡住 MF 头：这个 .hpp 不含 <mfreadwrite.h>，别的地方引它不会把
// Media Foundation 拖进编译单元。
//
// 三个必须知道的限制：
//   · H.264 是 4:2:0，**宽高都必须是偶数**（奇数直接报错，不要静默裁掉）。
//   · 帧时间戳单位是 100ns，必须严格递增，否则写入端会丢帧。
//   · 每帧要拷进一个 IMFMediaBuffer，拷贝避免不了（这是 MF 的模型）。
// ===========================================================================

#include <string>

#include "render/renderer_d2d.hpp"

namespace mf {

class Mp4Writer {
public:
    Mp4Writer();
    ~Mp4Writer();
    Mp4Writer(const Mp4Writer&) = delete;
    Mp4Writer& operator=(const Mp4Writer&) = delete;

    // bitrate 传 0 = 按分辨率和帧率自动估。
    bool open(const std::string& pathUtf8, int width, int height, double fps, int bitrate,
              std::string& error);

    bool writeFrame(const PixelBuffer& img, long long frameIndex, std::string& error);

    // 必须调用，否则文件尾部（mp4 的 moov）不会写出来，文件打不开。
    bool close(std::string& error);

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

}  // namespace mf
