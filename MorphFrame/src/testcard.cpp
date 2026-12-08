// ===========================================================================
// testcard.cpp —— 测试卡场景的内容
// ===========================================================================
//
// 全部坐标都写在 1920x1080 的「设计空间」里，由一条变换映射到实际像素。
// 这就是相机的雏形：内容永远按理想尺寸摆，分辨率只是最后一层缩放。
//
// 主题只影响「背景 / 墨色 / 强调色 / 字体」，色条和灰阶是仪器值，永远不变。
// ===========================================================================

#include "testcard.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

namespace mf {
namespace {

constexpr float kDesignW = 1920.0f;
constexpr float kDesignH = 1080.0f;

}  // namespace

void buildTestCard(DrawList& dl, const TestCardParams& p) {
    dl.clear();

    const Theme& th = p.theme != nullptr ? *p.theme : defaultTheme();
    const Color ink = th.ink;
    const Color dim = th.inkDim;
    const Color accent = th.accent;
    const Color teal = th.accent2;
    const std::string& mono = th.fontMono;

    const double t = static_cast<double>(p.frame) / p.fps;

    // ---- 相机：设计空间 → 实际像素（等比缩放 + 居中） ----
    // 先缩放再平移，`Mat3x2` 的乘法是「先左后右」，所以是 scale * translate。
    const float sx = static_cast<float>(p.renderW) / kDesignW;
    const float sy = static_cast<float>(p.renderH) / kDesignH;
    const float s = std::min(sx, sy);
    const float ox = (static_cast<float>(p.renderW) - kDesignW * s) * 0.5f;
    const float oy = (static_cast<float>(p.renderH) - kDesignH * s) * 0.5f;
    dl.pushTransform(Mat3x2::scale(s, s) * Mat3x2::translate(Vec2{ox, oy}));

    // ---- 材质层：和 poster 同一套，保证两个场景的「纸」是同一种纸 ----
    drawBackdrop(dl, th);

    // ---- 1. 标题 ----
    dl.text({48, 26, 1100, 46}, "MorphFrame 测试卡", 34.0f, ink, 0, 0, th.fontBody);
    char info[256];
    std::snprintf(info, sizeof info,
                  "frame %lld   t = %.3fs   %.0f fps   %dx%d   ssaa %d   theme %s", p.frame, t,
                  p.fps, p.outputW, p.outputH, p.ssaa, th.name.c_str());
    dl.text({48, 76, 1400, 26}, info, 18.0f, dim, 0, 0, mono);

    // ---- 2. 色条：通道顺序一眼可判（仪器值，不跟主题变） ----
    const std::uint32_t bars[8] = {0xFFFFFF, 0xFFFF00, 0x00FFFF, 0x00FF00,
                                   0xFF00FF, 0xFF0000, 0x0000FF, 0x000000};
    for (int i = 0; i < 8; ++i) {
        dl.rect({48.0f + static_cast<float>(i) * 96.0f, 128.0f, 96.0f, 108.0f},
                Color::rgb(bars[i]));
    }
    dl.text({48, 242, 820, 24}, "色条：白 黄 青 绿 品 红 蓝 黑　红蓝互换 = 通道顺序反了", 15.0f,
            dim, 0, 0);

    // ---- 3. 灰阶 16 级（同样是仪器值） ----
    for (int i = 0; i < 16; ++i) {
        const float v = static_cast<float>(i) / 15.0f;
        dl.rect({880.0f + static_cast<float>(i) * 61.0f, 128.0f, 61.0f, 108.0f},
                Color::gray(v));
    }
    dl.text({880, 242, 860, 24}, "灰阶 0→100%：应均匀变亮，出现台阶 = 位深或伽马有问题", 15.0f,
            dim, 0, 0);

    // ---- 4. 变换测试：旋转方块 + 轨道点 ----
    const Vec2 center{960.0f, 600.0f};
    dl.ellipseOutline({center.x - 190.0f, center.y - 190.0f, 380.0f, 380.0f}, th.hair, teal);
    {
        dl.pushTransform(Mat3x2::rotate(static_cast<float>(t) * 0.9f, center));
        dl.rect({center.x - 90.0f, center.y - 90.0f, 180.0f, 180.0f}, th.surface);
        dl.rectOutline({center.x - 90.0f, center.y - 90.0f, 180.0f, 180.0f}, th.body, accent);
        dl.popTransform();
    }
    {
        const float a = static_cast<float>(t) * 0.9f;
        const float px = center.x + std::cos(a) * 190.0f;
        const float py = center.y + std::sin(a) * 190.0f;
        dl.ellipse({px - 9.0f, py - 9.0f, 18.0f, 18.0f}, accent);
    }
    dl.text({center.x - 300.0f, center.y + 206.0f, 600.0f, 24.0f},
            "旋转方块 + 轨道点：跟着 --frame 走", 15.0f, dim, 1, 0);

    // ---- 5. 线宽三档（仪器值：1 / 2 / 4 是刻意取的） ----
    const float lx = 1180.0f;
    const float widths[3] = {1.0f, 2.0f, 4.0f};
    for (int i = 0; i < 3; ++i) {
        const float y = 872.0f + static_cast<float>(i) * 26.0f;
        dl.line({lx, y}, {lx + 360.0f, y}, widths[i], ink);
        char label[16];
        std::snprintf(label, sizeof label, "%gpx", widths[i]);
        dl.text({lx + 376.0f, y - 11.0f, 90.0f, 22.0f}, label, 14.0f, dim, 0, 0, mono);
    }

    // ---- 6. 1px 网格：抗锯齿 / 摩尔纹 ----
    for (int i = 0; i <= 24; ++i) {
        const float x = 48.0f + static_cast<float>(i) * 10.0f;
        dl.line({x, 690.0f}, {x, 800.0f}, 1.0f, dim.fade(0.55f));
    }
    for (int j = 0; j <= 11; ++j) {
        const float y = 690.0f + static_cast<float>(j) * 10.0f;
        dl.line({48.0f, y}, {288.0f, y}, 1.0f, dim.fade(0.55f));
    }
    dl.text({48, 810, 420, 24}, "1px 网格：看抗锯齿是否均匀", 15.0f, dim, 0, 0);

    // ---- 7. alpha 渐变：混合 ----
    for (int i = 0; i < 10; ++i) {
        dl.rect({1180.0f + static_cast<float>(i) * 60.0f, 690.0f, 56.0f, 56.0f},
                accent.fade(0.1f + static_cast<float>(i) * 0.1f));
    }
    dl.text({1180, 754, 640, 24}, "alpha 0.1→1.0：叠在同一底色上", 15.0f, dim, 0, 0);

    // ---- 8. 文字：中文 + 拉丁 + 数字 ----
    dl.text({48, 918, 1000, 30}, "中文排版：位移、速度、加速度", 22.0f, ink, 0, 0);
    dl.text({48, 954, 1000, 30}, "Latin: The quick brown fox 0123456789", 22.0f, dim, 0, 0);

    // ---- 9. 四角定位标记 ----
    auto mark = [&dl, dim](float x, float y, float dx, float dy) {
        dl.line({x, y}, {x + 56.0f * dx, y}, 2.0f, dim);
        dl.line({x, y}, {x, y + 56.0f * dy}, 2.0f, dim);
    };
    mark(24, 24, 1.0f, 1.0f);
    mark(1896, 24, -1.0f, 1.0f);
    mark(24, 1056, 1.0f, -1.0f);
    mark(1896, 1056, -1.0f, -1.0f);

    // ---- 10. 帧号水印 + 时间码 ----
    char watermark[32];
    std::snprintf(watermark, sizeof watermark, "%05lld", p.frame);
    // 用主墨而不是纯白：浅色主题下纯白水印会直接消失。
    dl.text({1180, 830, 700, 210}, watermark, 168.0f, ink.fade(0.10f), 2, 1, mono);

    const long long totalMs = static_cast<long long>(t * 1000.0 + 0.5);
    char timecode[40];
    std::snprintf(timecode, sizeof timecode, "%02lld:%02lld:%02lld.%03lld", totalMs / 3600000,
                  (totalMs / 60000) % 60, (totalMs / 1000) % 60, totalMs % 1000);
    dl.text({48, 1004, 420, 26}, timecode, 18.0f, dim, 0, 0, mono);

    dl.popTransform();
}

}  // namespace mf
