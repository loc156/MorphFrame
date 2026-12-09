#pragma once

// ===========================================================================
// v1_path.hpp —— `path` 的几何（design\mfscene-v1.md §9.3 / §9.4、附录 A·A4 / A5）
// ===========================================================================
//
// 分工是这样切的：
//   求值层（这里）负责**几何**：点表 → 平滑 → 按 progress 裁剪 → 按虚线拆段 → 箭头端点。
//   渲染层只负责"把这些点连起来"（CmdKind::Path）。
//
// 好处是 §9.4 / A4 那些"跟着输出分辨率走""沿弧长铺""与 width 同单位"的量全部在
// 局部像素空间里算，后端不需要知道虚线是什么。
// ===========================================================================

#include <string>
#include <vector>

#include "scene/v1/v1_value.hpp"

namespace mf {
namespace v1 {

struct PathGeom {
    std::vector<Vec2> pts;
    bool closed = false;
    double length = 0.0;  // 总弧长（闭合时含最后一段回到起点）
};

// 点表 → 折线。`smooth = off` 时原样保留；`on` 时按 Catmull-Rom 过所有点（§9.4 ◐）。
// 细分密度按"每段等分、段越长短越多"来定（§9.4 说由弦高误差决定，这里用长度近似）。
bool buildPath(std::vector<Vec2> points, bool closed, bool smooth, double tension, PathGeom& out,
               std::string& error);

// 按弧长裁剪：保留前 progress 比例（§9.2 的 paint.progress）。progress <= 0 → 空。
PathGeom trimByProgress(const PathGeom& g, double progress);

// `rect` / `ellipse` 的**描边**轮廓（只给虚线拆段用；实线仍走后端的原生形状）。
// 起点按 A4 的实现约定：rect 左上角（圆角时是上边起点）顺时针，ellipse 最右点顺时针。
PathGeom rectOutline(Vec2 size, double radius);
PathGeom ellipseOutline(Vec2 size);

// 按虚线切成若干段折线（§A4：沿**弧长**铺，段长/间隔/偏移都是局部像素）。
// `pattern` 是交替的「画 / 空」长度表（§13.10）：长度 2 就是普通的 (段, 间隔)，
// 更长就是点划线。`offset` 是相位（沿图案往前走了多少）。
// 超过 maxSegments 时返回空并报错（§A4：拆段上限是诊断，不是崩溃）。
std::vector<PathGeom> splitDashes(const PathGeom& g, const std::vector<double>& pattern,
                                  double offset, int maxSegments, std::string& error);

// 当前可见末端的位置与切线方向（§A5：箭头画在 progress 走到的地方）。
bool pathEnd(const PathGeom& g, bool atStart, Vec2& pos, Vec2& dir);

}  // namespace v1
}  // namespace mf
