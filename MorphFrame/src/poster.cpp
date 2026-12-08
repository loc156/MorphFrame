// ===========================================================================
// poster.cpp —— 版式：章节 / 标题 / 公式 / 图表 / 读数 / 页脚
// ===========================================================================
//
// 版式上的几条规则（换主题也不变，这是「设计语言」而不是「配色」）：
//
//   · 标题 54px / 公式 32px / 正文 18px / 脚注 16px —— 四个层级，不是两种。
//   · 强调色**只给曲线**。读数面板全是主墨 —— 颜色编码焦点，不编码类别。
//   · 网格是材质，不是内容：全局 0.035、图表区 0.09，都淡到「不盯就看不见」。
//   · 留白不均匀：标题和图表之间密，图表和页脚之间松。
// ===========================================================================

#include "poster.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace mf {
namespace {

constexpr float kDesignW = 1920.0f;
constexpr float kDesignH = 1080.0f;

// 图表区
constexpr float kPlotX0 = 200.0f;
constexpr float kPlotX1 = 1120.0f;
constexpr float kPlotY0 = 380.0f;
constexpr float kPlotY1 = 760.0f;  // x 轴
constexpr float kMidY = 600.0f;
constexpr float kAmp = 130.0f;

float curveY(float x) {
    const float u = (x - kPlotX0) / (kPlotX1 - kPlotX0);
    return kMidY - kAmp * std::sin(u * 6.2831853f * 0.75f + 0.35f);
}

}  // namespace

void buildPoster(DrawList& dl, const PosterParams& p) {
    dl.clear();
    const Theme& th = p.theme != nullptr ? *p.theme : defaultTheme();
    const double t = static_cast<double>(p.frame) / p.fps;

    // ---- 相机：设计空间 1920x1080 → 实际像素 ----
    // 先缩放再平移（偏移量是像素，不能跟着缩放）。Mat3x2 的乘法是「先左后右」，
    // 所以写成 scale * translate；反过来会在方图/竖版输出上把内容推到一边。
    const float sx = static_cast<float>(p.renderW) / kDesignW;
    const float sy = static_cast<float>(p.renderH) / kDesignH;
    const float scale = std::min(sx, sy);
    const float ox = (static_cast<float>(p.renderW) - kDesignW * scale) * 0.5f;
    const float oy = (static_cast<float>(p.renderH) - kDesignH * scale) * 0.5f;
    dl.pushTransform(Mat3x2::scale(scale, scale) * Mat3x2::translate(Vec2{ox, oy}));

    // ---- 材质层：中心提亮 + 纸纹 + 暗角（必须最先画，且在相机变换之后） ----
    drawBackdrop(dl, th);

    // ---- 文字助手：套印主题会自动多画一遍偏移的 accent2 ----
    const float mis = th.misregistration ? th.misregOffset : 0.0f;
    auto text = [&](Rect box, const std::string& str, float size, Color color, int align = 0,
                    int valign = 0, const std::string& family = std::string()) {
        const std::string& familyName = family.empty() ? th.fontBody : family;
        // 错位只加在大字上。小字号里 1px 的偏移已经占笔画很大比例，加了就只是「糊」。
        if (th.misregistration && size >= th.misregMinSize) {
            dl.text({box.x - mis, box.y - mis, box.w, box.h}, str, size, th.accent2.fade(0.45f),
                    align, valign, familyName);
        }
        dl.text(box, str, size, color, align, valign, familyName);
    };

    auto grid = [&](float x0, float y0, float x1, float y1, float step, float alpha) {
        for (float x = x0; x <= x1 + 0.5f; x += step) {
            dl.line({x, y0}, {x, y1}, th.hair, th.inkDim.fade(alpha));
        }
        for (float y = y0; y <= y1 + 0.5f; y += step) {
            dl.line({x0, y}, {x1, y}, th.hair, th.inkDim.fade(alpha));
        }
    };

    // ---- 材质：全局极淡的方格纸 ----
    grid(120.0f, 60.0f, 1800.0f, 950.0f, 48.0f, 0.035f);

    // ---- 页眉 ----
    text({120, 82, 900, 26}, "第 2 章 · 运动学", 18.0f, th.inkDim);
    // 标题下的一道细线。用 inkDim 而不是 accent —— 强调色只留给曲线，
    // 否则「整幅只有一个强调元素」这条就破了。
    dl.line({120, 118}, {300, 118}, th.hair, th.inkDim);

    text({120, 132, 1300, 78}, "位移随时间的变化", 54.0f, th.ink);
    text({120, 224, 1000, 50}, "s(t) = s₀ + v₀t + ½at²", 32.0f, th.ink, 0, 0, th.fontMono);

    // ---- 图表区网格 ----
    grid(kPlotX0, kPlotY0, kPlotX1, kPlotY1, 40.0f, 0.09f);

    // 坐标轴
    dl.line({kPlotX0, kPlotY1}, {kPlotX1 + 24.0f, kPlotY1}, th.hair, th.inkDim);
    dl.line({kPlotX0, kPlotY1}, {kPlotX0, kPlotY0 - 10.0f}, th.hair, th.inkDim);
    for (float x = kPlotX0; x <= kPlotX1 + 0.5f; x += 40.0f) {
        dl.line({x, kPlotY1}, {x, kPlotY1 + 7.0f}, th.hair, th.inkDim.fade(0.7f));
    }
    text({kPlotX1 + 30.0f, kPlotY1 - 16.0f, 40, 30}, "t", 22.0f, th.inkDim);
    text({kPlotX0 - 34.0f, kPlotY0 - 34.0f, 40, 30}, "s", 22.0f, th.inkDim);

    // ---- 曲线（整幅画面唯一的强调色） ----
    auto strokeCurve = [&](float dx, float dy, Color color, float width) {
        const int segments = 120;
        float px = kPlotX0;
        float py = curveY(px);
        for (int i = 1; i <= segments; ++i) {
            const float x = kPlotX0 + (kPlotX1 - kPlotX0) * (static_cast<float>(i) / segments);
            const float y = curveY(x);
            dl.line({px + dx, py + dy}, {x + dx, y + dy}, width, color);
            px = x;
            py = y;
        }
    };

    // 套印主题：先垫一层错位的 accent2，线上就会浮出第二块版的边缘。
    // 方向和文字那一遍保持一致（都是左上），否则看起来像两处独立的 bug。
    if (th.misregistration) strokeCurve(-mis, -mis, th.accent2.fade(0.45f), th.body);
    strokeCurve(0.0f, 0.0f, th.accent, th.body);

    // ---- 当前点 + 竖虚线 + 尺寸标注 ----
    const double u = std::fmod(t / 6.0, 1.0);
    const float mx = kPlotX0 + (kPlotX1 - kPlotX0) * static_cast<float>(u);
    const float my = curveY(mx);

    for (float y = my + 12.0f; y < kPlotY1; y += 18.0f) {
        dl.line({mx, y}, {mx, std::min(y + 9.0f, kPlotY1)}, th.hair, th.inkDim.fade(0.65f));
    }
    dl.ellipse({mx - 9.0f, my - 9.0f, 18.0f, 18.0f}, th.accent2);
    dl.ellipse({mx - 4.0f, my - 4.0f, 8.0f, 8.0f}, th.bg);

    const float dimY = kPlotY1 + 52.0f;
    dl.line({kPlotX0, dimY}, {mx, dimY}, th.hair, th.inkDim);
    dl.line({kPlotX0, dimY - 8.0f}, {kPlotX0, dimY + 8.0f}, th.hair, th.inkDim);
    dl.line({mx, dimY - 8.0f}, {mx, dimY + 8.0f}, th.hair, th.inkDim);
    text({kPlotX0, dimY - 34.0f, mx - kPlotX0, 26.0f}, "Δs", 20.0f, th.inkDim, 1, 0);

    // ---- 读数面板 ----
    dl.roundRect({1240, 380, 560, 372}, 14.0f, th.surface);

    const double sValue = 6.4 * u;
    const double vValue = 6.4 / 6.0;
    char rows[3][64] = {};
    std::snprintf(rows[0], sizeof rows[0], "%.2f s", t);
    std::snprintf(rows[1], sizeof rows[1], "%.2f m", sValue);
    std::snprintf(rows[2], sizeof rows[2], "%.2f m/s", vValue);
    const char* labels[3] = {"时间 t", "位移 s", "速度 v"};

    for (int i = 0; i < 3; ++i) {
        const float y = 412.0f + static_cast<float>(i) * 112.0f;
        text({1268.0f, y, 300.0f, 24.0f}, labels[i], 17.0f, th.inkDim);
        text({1268.0f, y + 24.0f, 500.0f, 56.0f}, rows[i], 40.0f, th.ink, 0, 0, th.fontMono);
        if (i < 2) {
            dl.line({1268.0f, y + 96.0f}, {1772.0f, y + 96.0f}, th.hair, th.inkDim.fade(0.3f));
        }
    }

    // ---- 页脚 ----
    dl.line({120, 946}, {1800, 946}, th.hair, th.inkDim.fade(0.28f));
    text({120, 964, 1200, 26}, "MorphFrame · 示例帧：占位内容，只用来判断视觉风格", 16.0f,
         th.inkDim);
    char meta[64] = {};
    std::snprintf(meta, sizeof meta, "frame %04lld   t %.3fs", p.frame, t);
    text({1560, 964, 240, 26}, meta, 16.0f, th.inkDim, 2, 0, th.fontMono);

    dl.popTransform();
}

}  // namespace mf
