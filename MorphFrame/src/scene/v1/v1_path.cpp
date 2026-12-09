// ===========================================================================
// v1_path.cpp —— 点表 / 平滑 / 进度 / 虚线 / 端点
// ===========================================================================

#include "scene/v1/v1_path.hpp"

#include <algorithm>
#include <cmath>

namespace mf {
namespace v1 {
namespace {

constexpr double kPi = 3.14159265358979323846;

Vec2 sub(const Vec2& a, const Vec2& b) { return Vec2{a.x - b.x, a.y - b.y}; }
Vec2 add(const Vec2& a, const Vec2& b) { return Vec2{a.x + b.x, a.y + b.y}; }
Vec2 mul(const Vec2& a, double s) { return Vec2{a.x * s, a.y * s}; }
double dot(const Vec2& a, const Vec2& b) { return a.x * b.x + a.y * b.y; }
double len(const Vec2& a) { return std::sqrt(dot(a, a)); }

Vec2 lerp2(const Vec2& a, const Vec2& b, double t) {
    return Vec2{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t};
}

double pathLength(const std::vector<Vec2>& pts, bool closed) {
    double total = 0.0;
    for (std::size_t i = 1; i < pts.size(); ++i) total += len(sub(pts[i], pts[i - 1]));
    if (closed && pts.size() > 1) total += len(sub(pts.front(), pts.back()));
    return total;
}

// Catmull-Rom（Hermite 形式）。tension = 0.5 就是经典 CR，§9.4 的默认值。
// 闭合曲线按环取邻居；开放曲线把首尾各复制一份当虚拟点。
std::vector<Vec2> smoothPoints(const std::vector<Vec2>& in, bool closed, double tension) {
    const std::size_t n = in.size();
    if (n < 3) return in;

    auto at = [&](long long i) -> Vec2 {
        const long long m = static_cast<long long>(n);
        if (closed) {
            const long long k = ((i % m) + m) % m;
            return in[static_cast<std::size_t>(k)];
        }
        if (i < 0) return in.front();
        if (i >= m) return in.back();
        return in[static_cast<std::size_t>(i)];
    };

    const std::size_t segs = closed ? n : n - 1;
    std::vector<Vec2> out;
    out.reserve(segs * 16);
    for (std::size_t s = 0; s < segs; ++s) {
        const Vec2 p0 = at(static_cast<long long>(s) - 1);
        const Vec2 p1 = at(static_cast<long long>(s));
        const Vec2 p2 = at(static_cast<long long>(s) + 1);
        const Vec2 p3 = at(static_cast<long long>(s) + 2);

        // 每段切几刀：段越长切越多，夹在 [4, 32]（§9.4 ◐：按弦高误差，这里用长度近似）
        const double d = len(sub(p2, p1));
        int steps = static_cast<int>(std::ceil(d / 3.0));
        steps = std::max(4, std::min(32, steps));

        const Vec2 m1 = mul(sub(p2, p0), tension);
        const Vec2 m2 = mul(sub(p3, p1), tension);
        for (int k = 0; k < steps; ++k) {
            const double t = static_cast<double>(k) / static_cast<double>(steps);
            const double t2 = t * t;
            const double t3 = t2 * t;
            const double h00 = 2 * t3 - 3 * t2 + 1;
            const double h10 = t3 - 2 * t2 + t;
            const double h01 = -2 * t3 + 3 * t2;
            const double h11 = t3 - t2;
            const Vec2 p = add(add(mul(p1, h00), mul(m1, h10)), add(mul(p2, h01), mul(m2, h11)));
            out.push_back(p);
        }
    }
    if (!closed) out.push_back(in.back());  // 开放曲线补上终点
    return out;
}

}  // namespace

bool buildPath(std::vector<Vec2> points, bool closed, bool smooth, double tension, PathGeom& out,
               std::string& error) {
    out = PathGeom{};
    if (points.size() < 2) {
        error = "path 至少要两个点（§9.3）";
        return false;
    }
    if (smooth) out.pts = smoothPoints(points, closed, tension);
    else out.pts = std::move(points);

    if (out.pts.size() < 2) {
        error = "path 平滑之后点数不够";
        return false;
    }
    out.closed = closed;
    out.length = pathLength(out.pts, closed);
    return true;
}

PathGeom rectOutline(Vec2 size, double radius) {
    PathGeom g;
    g.closed = true;
    const double w = size.x;
    const double h = size.y;
    if (!(w > 0.0) || !(h > 0.0)) return g;

    const double r = std::clamp(radius, 0.0, std::min(w, h) * 0.5);
    if (r <= 0.0) {
        // 圆角为 0 时就是最朴素的四个角；起点在左上角，顺时针。
        g.pts = {Vec2{0.0, 0.0}, Vec2{w, 0.0}, Vec2{w, h}, Vec2{0.0, h}};
        g.length = pathLength(g.pts, true);
        return g;
    }

    // 每段圆角切几刀；圆角计入弧长（A4），所以细分太粗会让 dash 长度算歪。
    const int steps = std::max(4, std::min(16, static_cast<int>(std::ceil(r * 0.5))));
    auto arc = [&](Vec2 center, double a0, double a1) {
        for (int k = 1; k <= steps; ++k) {
            const double a = a0 + (a1 - a0) * static_cast<double>(k) / steps;
            g.pts.push_back(Vec2{center.x + r * std::cos(a), center.y + r * std::sin(a)});
        }
    };

    // 起点：上边的左端（圆角时是 (r,0)；A4 的「左上角起」在圆角下的推广）。
    g.pts.push_back(Vec2{r, 0.0});
    g.pts.push_back(Vec2{w - r, 0.0});
    arc(Vec2{w - r, r}, -kPi * 0.5, 0.0);          // 右上角 → (w,r)
    g.pts.push_back(Vec2{w, h - r});
    arc(Vec2{w - r, h - r}, 0.0, kPi * 0.5);       // 右下角 → (w-r,h)
    g.pts.push_back(Vec2{r, h});
    arc(Vec2{r, h - r}, kPi * 0.5, kPi);           // 左下角 → (0,h-r)
    g.pts.push_back(Vec2{0.0, r});
    arc(Vec2{r, r}, kPi, kPi * 1.5);               // 左上角 → (r,0)，闭合回起点
    g.length = pathLength(g.pts, true);
    return g;
}

PathGeom ellipseOutline(Vec2 size) {
    PathGeom g;
    g.closed = true;
    const double rx = size.x * 0.5;
    const double ry = size.y * 0.5;
    if (!(rx > 0.0) || !(ry > 0.0)) return g;

    // A4：ellipse 从最右点起**顺时针**。参数角增大在 y 向下时就是顺时针。
    const int steps =
        std::clamp(static_cast<int>(std::ceil((rx + ry) * 0.25)), 48, 256);
    g.pts.reserve(static_cast<std::size_t>(steps));
    for (int k = 0; k < steps; ++k) {
        const double a = 2.0 * kPi * static_cast<double>(k) / steps;
        g.pts.push_back(Vec2{rx + rx * std::cos(a), ry + ry * std::sin(a)});
    }
    g.length = pathLength(g.pts, true);
    return g;
}

PathGeom trimByProgress(const PathGeom& g, double progress) {    if (!(progress > 0.0)) return PathGeom{};  // <= 0（含 NaN）→ 什么都不画
    if (progress >= 1.0) return g;

    const double target = g.length * progress;
    PathGeom out;
    out.closed = false;  // 裁剪过的路径一定是开放的
    if (g.pts.empty()) return out;

    // 闭合路径的弧长**包含最后一圈回来那一段**（pathLength 就是这么算的），
    // 所以这里也必须走 `pts[n-1] → pts[0]`；以前只走开放段，progress 在
    // (最后顶点占比, 1) 区间里会停在最后一个顶点上。正方形 progress=0.9
    // 只画出三条边（75%）就是这个 bug。
    const std::size_t n = g.pts.size();
    const std::size_t segs = g.closed ? n : n - 1;

    out.pts.push_back(g.pts.front());
    double acc = 0.0;
    for (std::size_t s = 0; s < segs; ++s) {
        const Vec2& a = g.pts[s];
        const Vec2& b = g.pts[(s + 1) % n];
        const double segLen = len(sub(b, a));
        if (acc + segLen >= target) {
            const double t = (target - acc) / (segLen > 0.0 ? segLen : 1.0);
            out.pts.push_back(lerp2(a, b, t));
            break;
        }
        acc += segLen;
        // 闭合段的终点就是 pts[0]，已经在 out.pts 里，不要再追加一份。
        if (s + 1 < n) out.pts.push_back(g.pts[s + 1]);
    }
    out.length = pathLength(out.pts, false);
    return out;
}

std::vector<PathGeom> splitDashes(const PathGeom& g, const std::vector<double>& pattern,
                                  double offset, int maxSegments, std::string& error) {
    std::vector<PathGeom> out;
    if (pattern.size() < 2 || (pattern.size() % 2) != 0) {
        error = "dash 的图案要是偶数个正数（画/空交替，§13.10）";
        return out;
    }
    double period = 0.0;
    for (std::size_t k = 0; k < pattern.size(); ++k) {
        if (pattern[k] < 0.0 || (!(pattern[k] > 0.0) && k % 2 == 0)) {
            error = "dash 图案里的长度不能是负数，画的那几段还要大于 0（§13.10）";
            return out;
        }
        period += pattern[k];
    }
    if (period <= 0.0) return out;
    // 图案游标：从哪一段、段内多少开始
    std::size_t cursor = 0;
    double remain = pattern[0];
    {
        double phase = std::fmod(offset, period);
        if (phase < 0.0) phase += period;
        double acc = 0.0;
        for (std::size_t k = 0; k < pattern.size(); ++k) {
            if (phase < acc + pattern[k] || k + 1 == pattern.size()) {
                cursor = k;
                remain = acc + pattern[k] - phase;
                break;
            }
            acc += pattern[k];
        }
    }
    bool on = (cursor % 2) == 0;

    // 起点的相位：dashOffset 是"已经走过多少"，负数也允许（取模）
    double phase = std::fmod(offset, period);
    if (phase < 0.0) phase += period;
    (void)phase;

    PathGeom cur;
    double walked = 0.0;
    const std::size_t count = g.pts.size();
    const std::size_t segs = g.closed ? count : (count > 0 ? count - 1 : 0);

    for (std::size_t s = 0; s < segs; ++s) {
        const Vec2 a = g.pts[s];
        const Vec2 b = g.pts[(s + 1) % count];
        const Vec2 d = sub(b, a);
        const double segLen = len(d);
        if (segLen <= 0.0) continue;
        double pos = 0.0;
        while (pos < segLen) {
            const double step = std::min(remain, segLen - pos);
            const double t0 = pos / segLen;
            const double t1 = (pos + step) / segLen;
            if (on) {
                if (cur.pts.empty()) cur.pts.push_back(lerp2(a, b, t0));
                cur.pts.push_back(lerp2(a, b, t1));
            }
            pos += step;
            remain -= step;
            walked += step;
            if (remain <= 1e-9) {
                if (on && cur.pts.size() >= 2) {
                    cur.length = pathLength(cur.pts, false);
                    out.push_back(std::move(cur));
                    if (static_cast<int>(out.size()) > maxSegments) {
                        error = "虚线拆出超过 " + std::to_string(maxSegments) +
                                " 段（附录 A·A4：这是诊断，不是崩溃）";
                        return {};
                    }
                }
                cur = PathGeom{};
                // 沿图案走一格（画/空交替，走完一圈回到第一段）
                cursor = (cursor + 1) % pattern.size();
                on = (cursor % 2) == 0;
                remain = pattern[cursor];
                if (remain <= 0.0) remain = 1e-9;
            }
        }
    }
    if (on && cur.pts.size() >= 2) {
        cur.length = pathLength(cur.pts, false);
        out.push_back(std::move(cur));
    }
    (void)walked;
    return out;
}

bool pathEnd(const PathGeom& g, bool atStart, Vec2& pos, Vec2& dir) {
    const std::size_t n = g.pts.size();
    if (n < 2) return false;
    if (atStart) {
        pos = g.pts.front();
        const Vec2 d = sub(g.pts[0], g.pts[1]);
        const double l = len(d);
        if (l <= 0.0) return false;
        dir = mul(d, 1.0 / l);
        return true;
    }
    pos = g.pts.back();
    std::size_t i = n - 1;
    while (i > 0 && len(sub(g.pts[i], g.pts[i - 1])) <= 0.0) --i;
    if (i == 0) return false;
    const Vec2 d = sub(g.pts[i], g.pts[i - 1]);
    const double l = len(d);
    if (l <= 0.0) return false;
    dir = mul(d, 1.0 / l);
    return true;
}

}  // namespace v1
}  // namespace mf
