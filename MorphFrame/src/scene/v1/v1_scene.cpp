// ===========================================================================
// v1_scene.cpp —— §2 / §10 的求值实现（这一片只做 global / group / rect）
// ===========================================================================
//
// 变换的合成（§10 原句「scale → rotate → translate；pivot 相对节点自身坐标」）：
//
//   local = S(pivot) * R(pivot) * T(at − pivot)
//   world = local * parent        ← Mat3x2 是「先左后右」，所以 local 在左
//
// 先绕 pivot 缩放（局部轴），再绕 pivot 旋转，最后把 pivot 摆到 `at` 上。
// 顺序不能反：非均匀 scale 如果作用在旋转之后（R*S），矩形会被剪切成平行四边形。
// `rect` 的盒子是局部 (0,0)-(w,h)，`pivot` 默认取盒子中心（§10）；
// `group` 没有 size，`pivot` 默认 (0,0)，所以组的原点就落在 `at` 上。
//
// alpha 沿树逐元素相乘（§10），乘进颜色的 alpha 里 —— 不做组级离屏合成（D1）。
// z / layer 是**全局**排序：先全算出来，再按 (layer, z) 稳定排序后拼表（§10）。
// ===========================================================================

#include "scene/v1/v1_scene.hpp"

#include "scene/v1/v1_path.hpp"
#include "scene/v1/v1_math.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <utility>

namespace mf {
namespace v1 {
namespace {

using DVec2 = ::mf::Vec2;
using DColor = ::mf::Color;

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

bool finite2(const DVec2& v) { return std::isfinite(v.x) && std::isfinite(v.y); }

int layerIndex(const std::string& name) {
    if (name == "back") return 0;
    if (name == "front") return 2;
    return 1;  // main（默认）
}

// 这一片收到的属性；不在表里的一律报"未实现"，不静默忽略
bool isHandledAttr(const std::string& type, const std::string& path) {
    if (path == "place.at" || path == "place.pivot" || path == "place.rot" ||
        path == "place.scale" || path == "stack.alpha" || path == "stack.visible" ||
        path == "stack.layer" || path == "stack.z" || path == "stack.clip" ||
        path == "stack.blur") {
        return true;
    }
    if (type == "math") {
        return path == "formula" || path == "type.fontSize" || path == "type.anchor" ||
               path == "paint.color";
    }
    if (type == "rect") {
        return path == "place.size" || path == "radius" || path == "paint.color" ||
               path == "paint.stroke" || path == "paint.width" || path == "paint.color2" ||
               path == "paint.gradient" || path == "paint.gradientFrom" ||
               path == "paint.gradientTo" || path == "paint.gradientCenter" ||
               path == "paint.gradientRadius" || path == "paint.gradientUnits" ||
               path == "paint.cap" || path == "paint.join" || path == "paint.dash" ||
               path == "paint.dashOffset";
    }
    if (type == "ellipse") {
        return path == "place.size" || path == "paint.color" || path == "paint.stroke" ||
               path == "paint.width" || path == "paint.color2" || path == "paint.gradient" ||
               path == "paint.gradientFrom" || path == "paint.gradientTo" ||
               path == "paint.gradientCenter" || path == "paint.gradientRadius" ||
               path == "paint.gradientUnits" || path == "paint.cap" || path == "paint.join" ||
               path == "paint.dash" || path == "paint.dashOffset";
    }
    if (type == "line") {
        // line 没有 stroke（§A7），墨就是 paint.color；也没有 size（§9.2）
        return path == "place.from" || path == "place.to" || path == "paint.color" ||
               path == "paint.width" || path == "paint.progress" || path == "paint.cap" ||
               path == "paint.join" || path == "paint.dash" || path == "paint.dashOffset" ||
               path == "paint.arrow" || path == "paint.arrowSize";
    }
    if (type == "path") {
        // 点表 + 画法；渐变 / color2 还没实现（会走下面的"未实现"提示）
        return path == "points" || path == "point" || path == "count" || path == "closed" ||
               path == "smooth" ||
               path == "tension" || path == "paint.progress" || path == "paint.color" ||
               path == "paint.stroke" || path == "paint.width" || path == "paint.cap" ||
               path == "paint.join" || path == "paint.dash" || path == "paint.dashOffset" ||
               path == "paint.arrow" || path == "paint.arrowSize" || path == "paint.color2" ||
               path == "paint.gradient" || path == "paint.gradientFrom" ||
               path == "paint.gradientTo" || path == "paint.gradientCenter" ||
               path == "paint.gradientRadius" || path == "paint.gradientUnits";
    }
    if (type == "text") {
        // 文字只有墨（§B1）：没有 stroke / width / 渐变；clip 无意义
        return path == "place.size" || path == "type.font" || path == "type.fontSize" ||
               path == "type.lineHeight" || path == "type.align" || path == "type.valign" ||
               path == "type.anchor" || path == "type.lines" || path == "text" ||
               path == "format" || path == "paint.color" ||
               path == "value" || path.rfind("value.", 0) == 0;
    }
    return false;  // group / global 只有上面那批公共属性
}

class FrameEval {
public:
    FrameEval(const PreparedScene& prepared, const HostStyle& host, TextMetrics* metrics, double t,
              long long frame, double fps, EvalReport& report)
        : prepared_(prepared), host_(host), metrics_(metrics), rep_(report) {
        ctx_.t = t;
        ctx_.frame = frame;
        ctx_.fps = fps;

        // §13.13：角色名在表达式里就是真颜色（`.r/.g/.b/.a`、`==` 都要用）。
        // 注意必须存在**成员**里：放构造函数局部变量的话，指针一出构造函数就悬空，
        // 所有角色色会读到栈上的垃圾（表现是颜色变红、alpha 变 0 —— 这个坑踩过）。
        const auto toRgba = [](const Color& c) {
            return Rgba{static_cast<double>(c.r), static_cast<double>(c.g),
                        static_cast<double>(c.b), static_cast<double>(c.a)};
        };
        roles_ = RoleColorsRgba{toRgba(host_.roles.bg),     toRgba(host_.roles.bgAlt),
                                toRgba(host_.roles.fg),     toRgba(host_.roles.fgDim),
                                toRgba(host_.roles.accent), toRgba(host_.roles.accent2)};
        ctx_.roles = &roles_;
        t_ = t;
    }

    void run(DrawList& out) {
        const Mat3x2 parent = Mat3x2::identity();
        for (const NodePtr& n : prepared_.scene->nodes) evalNode(*n, parent, 1.0);

        // §10：`z` 只在同 layer 内比较；layer 三档全局；同 layer 同 z 按先序声明。
        // 指令的变换已经烘焙好了，所以排序在最后做不会破坏嵌套。
        std::stable_sort(items_.begin(), items_.end(), [](const Item& a, const Item& b) {
            if (a.layer != b.layer) return a.layer < b.layer;
            return a.z < b.z;
        });
        out.reserve(items_.size());
        for (ClipShape& cs : clips_) out.addClip(std::move(cs));
        for (Item& it : items_) out.push(std::move(it.cmd));
        stats_.commands = static_cast<int>(items_.size());
    }

    const EvalStats& stats() const { return stats_; }

private:
    // §13.11：把路径的几何量（len / head）挂进求值上下文，**只在这一次绘制期间**可见。
struct PathScope {
    EvalContext& ctx;
    bool prevScope;
    double prevLen;
    double prevProg;

    PathScope(EvalContext& c, double len)
        : ctx(c), prevScope(c.pathScope), prevLen(c.pathLen), prevProg(c.pathProg) {
        ctx.pathScope = true;
        ctx.pathLen = len;
        ctx.pathProg = 1.0;  // 还没读到 progress 之前，head 退回 len
    }
    ~PathScope() {
        ctx.pathScope = prevScope;
        ctx.pathLen = prevLen;
        ctx.pathProg = prevProg;
    }
};
struct Item {
        int layer = 1;
        double z = 0.0;
        Cmd cmd;
    };

    // ---- 取属性值（表用 prepare 折好的结果，逐帧只取样） ----
    Value attrValue(const Attr& a) {
        const auto it = prepared_.tables.find(&a);
        if (it != prepared_.tables.end()) return sampleTable(it->second, t_);
        Value v;
        if (a.value.kind == ValueSource::Kind::Expr && a.value.expr) {
            evalExpr(*a.value.expr, ctx_, v, rep_);
        }
        return v;
    }

    double number(const Node& n, const char* path, double def) {
        const Attr* a = n.findAttr(path);
        if (a == nullptr) return def;
        const Value v = attrValue(*a);
        if (v.isNumber()) return v.number;
        rep_.add(a->line, a->col, true,
                 std::string("属性 .") + path + " 要数字，算出来是" + valueKindName(v.kind));
        return def;
    }

    DVec2 vector(const Node& n, const char* path, DVec2 def) {
        const Attr* a = n.findAttr(path);
        if (a == nullptr) return def;
        const Value v = attrValue(*a);
        if (v.isVector()) return DVec2{static_cast<float>(v.vec.x), static_cast<float>(v.vec.y)};
        rep_.add(a->line, a->col, true,
                 std::string("属性 .") + path + " 要向量，算出来是" + valueKindName(v.kind));
        return def;
    }

    bool flag(const Node& n, const char* path, bool def) {
        const Attr* a = n.findAttr(path);
        if (a == nullptr) return def;
        const Value v = attrValue(*a);
        if (v.isEnum()) {
            if (v.text == "on") return true;
            if (v.text == "off") return false;
        }
        rep_.add(a->line, a->col, true,
                 std::string("属性 .") + path + " 要 on / off，算出来是" + valueKindName(v.kind));
        return def;
    }

    bool enumName(const Node& n, const char* path, std::string& out) {
        const Attr* a = n.findAttr(path);
        if (a == nullptr) return false;
        const Value v = attrValue(*a);
        if (v.isEnum()) {
            out = v.text;
            return true;
        }
        rep_.add(a->line, a->col, true,
                 std::string("属性 .") + path + " 要枚举，算出来是" + valueKindName(v.kind));
        return false;
    }

    // 颜色：真颜色，或六个颜色角色之一（宿主给的色值，§A1）
    bool resolveColor(const Value& v, DColor& out) {
        if (v.isColor()) {
            out = DColor{static_cast<float>(v.color.r), static_cast<float>(v.color.g),
                         static_cast<float>(v.color.b), static_cast<float>(v.color.a)};
            return true;
        }
        if (v.isEnum()) {
            const std::string& name = v.text;
            if (name == "bg") {
                out = host_.roles.bg;
                return true;
            }
            if (name == "bgAlt") {
                out = host_.roles.bgAlt;
                return true;
            }
            if (name == "fg") {
                out = host_.roles.fg;
                return true;
            }
            if (name == "fgDim") {
                out = host_.roles.fgDim;
                return true;
            }
            if (name == "accent") {
                out = host_.roles.accent;
                return true;
            }
            if (name == "accent2") {
                out = host_.roles.accent2;
                return true;
            }
        }
        return false;
    }

    bool color(const Node& n, const char* path, DColor& out) {
        const Attr* a = n.findAttr(path);
        if (a == nullptr) return false;
        const Value v = attrValue(*a);
        if (resolveColor(v, out)) return true;
        rep_.add(a->line, a->col, true,
                 std::string("属性 .") + path + " 要颜色或颜色角色（bg / bgAlt / fg / fgDim / "
                                                 "accent / accent2），算出来是" +
                     valueKindName(v.kind));
        return false;
    }

    // 填充：纯色 `paint.color`（渐变走 applyGradientFill，两者互斥）
    bool applyFill(const Node& n, double alpha, Cmd& c) {
        DColor fill;
        if (!color(n, "paint.color", fill)) return false;
        c.hasFill = true;
        c.fill = withAlpha(fill, alpha);
        return true;
    }

    // 描边（§A3）：`paint.stroke` + `paint.width`（默认 1）。描边**永远纯色**（A2）。
    bool applyStroke(const Node& n, double alpha, Cmd& c) {
        DColor stroke;
        if (!color(n, "paint.stroke", stroke)) return false;
        c.hasStroke = true;
        c.stroke = withAlpha(stroke, alpha);
        c.strokeWidth = static_cast<float>(number(n, "paint.width", 1.0));
        return true;
    }

    // §A2 的填充渐变：`gradient` = linear / radial，色标固定 2 个（color → color2）。
    // 返回 true 表示 c 的 fill 已经由渐变给出，调用方不要再塞纯色。
    // `bmin` / `bsize` 是局部坐标的包围盒，`gradientUnits = object` 靠它把单位空间映射到盒子里
    // （于是非方盒把圆拉成椭圆 —— A2 明确说这是期望行为）。包围盒**不含描边**。
    bool applyGradientFill(const Node& n, double alpha, DVec2 bmin, DVec2 bsize, Cmd& c) {
        const Attr* modeAttr = n.findAttr("paint.gradient");
        if (modeAttr == nullptr) return false;
        std::string mode = "none";
        enumName(n, "paint.gradient", mode);
        if (mode == "none") return false;
        if (mode == "conic") return false;  // 留词：链接期已经报过"未实现"

        DColor first;
        DColor second;
        if (!color(n, "paint.color", first)) {
            rep_.add(n.line, n.col, true, "渐变要有 paint.color 作为第一个色标（§A2）");
            return false;
        }
        if (!color(n, "paint.color2", second)) {
            rep_.add(n.line, n.col, true, "选了渐变却没给 paint.color2（§A2：色标固定 2 个）");
            return false;
        }

        std::string units = "object";
        enumName(n, "paint.gradientUnits", units);
        Mat3x2 brushXform = Mat3x2::identity();
        if (units != "user") {
            // object：单位空间 (0,0)-(1,1) → 盒子（y 向下，和 A2 一致）
            // Mat3x2 是"先左后右"：单位点先缩放、再平移到盒子位置
            brushXform = Mat3x2::scale(bsize.x, bsize.y) * Mat3x2::translate(bmin);
        }

        if (mode == "linear") {
            if (n.findAttr("paint.gradientFrom") == nullptr ||
                n.findAttr("paint.gradientTo") == nullptr) {
                rep_.add(n.line, n.col, true,
                         "linear 渐变要 paint.gradientFrom 和 paint.gradientTo 两个点（§A2）");
                return false;
            }
            const DVec2 from = vector(n, "paint.gradientFrom", DVec2{0.0f, 0.0f});
            const DVec2 to = vector(n, "paint.gradientTo", DVec2{1.0f, 0.0f});
            c.fillGradient = 1;
            c.p0 = from;
            c.p1 = to;
        } else {
            if (n.findAttr("paint.gradientCenter") == nullptr ||
                n.findAttr("paint.gradientRadius") == nullptr) {
                rep_.add(n.line, n.col, true,
                         "radial 渐变要 paint.gradientCenter 和 paint.gradientRadius（§A2）");
                return false;
            }
            c.fillGradient = 2;
            c.p0 = vector(n, "paint.gradientCenter", DVec2{0.5f, 0.5f});
            c.radius = static_cast<float>(number(n, "paint.gradientRadius", 0.5));
        }

        c.hasFill = true;
        c.fill = withAlpha(first, alpha);
        c.color2 = withAlpha(second, alpha);
        c.brushXform = brushXform;
        return true;
    }

    static void geomBounds(const PathGeom& g, DVec2& bmin, DVec2& bsize) {
        if (g.pts.empty()) {
            bmin = DVec2{0.0f, 0.0f};
            bsize = DVec2{0.0f, 0.0f};
            return;
        }
        double minX = g.pts[0].x;
        double maxX = g.pts[0].x;
        double minY = g.pts[0].y;
        double maxY = g.pts[0].y;
        for (const Vec2& p : g.pts) {
            minX = std::min(minX, p.x);
            maxX = std::max(maxX, p.x);
            minY = std::min(minY, p.y);
            maxY = std::max(maxY, p.y);
        }
        bmin = DVec2{static_cast<float>(minX), static_cast<float>(minY)};
        bsize = DVec2{static_cast<float>(maxX - minX), static_cast<float>(maxY - minY)};
    }

    // line：`paint.color` 是它**自己的墨**（§A7），后端按描画 —— 所以这里写的是 stroke。
    bool applyInk(const Node& n, double alpha, Cmd& c) {
        DColor ink;
        if (!color(n, "paint.color", ink)) return false;
        c.hasStroke = true;
        c.stroke = withAlpha(ink, alpha);
        c.strokeWidth = static_cast<float>(number(n, "paint.width", 1.0));
        return true;
    }

    static DColor withAlpha(const DColor& c, double alpha) {
        DColor out = c;
        float a = static_cast<float>(c.a * alpha);
        if (!(a >= 0.0f)) a = 0.0f;  // NaN 也走这条
        if (a > 1.0f) a = 1.0f;
        out.a = a;
        return out;
    }

    Mat3x2 localTransform(const Node& n, DVec2 pivot) {
        const DVec2 at = vector(n, "place.at", DVec2{0.0f, 0.0f});
        const double rot = number(n, "place.rot", 0.0);

        double sx = 1.0;
        double sy = 1.0;
        if (const Attr* s = n.findAttr("place.scale")) {
            const Value v = attrValue(*s);
            if (v.isNumber()) {
                sx = sy = v.number;
            } else if (v.isVector()) {
                sx = v.vec.x;
                sy = v.vec.y;
            } else {
                rep_.add(s->line, s->col, true, "属性 .place.scale 要数字或向量");
            }
        }

        // §10：scale → rotate → translate（pivot 相对节点自身坐标）。
        // 先局部缩放，再整体旋转；写成 R*S 的话非均匀 scale 会剪切旋转后的形状。
        Mat3x2 m = Mat3x2::scale(static_cast<float>(sx), static_cast<float>(sy), pivot);
        m = m * Mat3x2::rotate(static_cast<float>(rot), pivot);
        m = m * Mat3x2::translate(DVec2{at.x - pivot.x, at.y - pivot.y});
        return m;
    }

    void evalNode(const Node& n, const Mat3x2& parent, double alpha) {
        ++stats_.nodesVisited;

        const std::string savedOrigin = rep_.origin;
        rep_.origin = n.origin;
        struct RestoreOrigin {
            EvalReport& report;
            std::string saved;
            ~RestoreOrigin() { report.origin = std::move(saved); }
        } restoreOrigin{rep_, savedOrigin};

        if (n.type == "global") {
            // global 的属性在 prepare 里读过；它没有可画的东西
            return;
        }
        if (n.type != "group" && n.type != "rect" && n.type != "ellipse" && n.type != "line" &&
            n.type != "text" && n.type != "path" && n.type != "math") {
            rep_.add(n.line, n.col, false,
                     "节点类型 " + n.type + " 在求值层还没实现（支持表见 scenes\\v1\\README.md）");
            return;  // 整棵子树都不画：静默少画比报错更糟
        }

        for (const Attr& a : n.attrs) {
            if (!isHandledAttr(n.type, a.pathText())) {
                rep_.add(a.line, a.col, false,
                         "属性 ." + a.pathText() +
                             " 在求值层还没实现（支持表见 scenes\\v1\\README.md）");
            }
        }

        if (!flag(n, "stack.visible", true)) return;  // off = 整棵子树不画（§10）
        alpha *= number(n, "stack.alpha", 1.0);

        // 只有**有盒子**的类型默认 pivot 是盒心；其余（group / line）默认 (0,0)。
        const bool hasBox = (n.type == "rect" || n.type == "ellipse");
        DVec2 size{0.0f, 0.0f};
        DVec2 pivot{0.0f, 0.0f};
        if (hasBox) {
            if (n.findAttr("place.size") == nullptr) {
                rep_.add(n.line, n.col, true,
                         n.type + " 没有 place.size，画不出盒子（§9.2）");
            }
            size = vector(n, "place.size", DVec2{0.0f, 0.0f});
            pivot = vector(n, "place.pivot", DVec2{size.x * 0.5f, size.y * 0.5f});
        } else {
            pivot = vector(n, "place.pivot", DVec2{0.0f, 0.0f});
        }

        const Mat3x2 world = localTransform(n, pivot) * parent;

        if (hasBox) {
            if (!guardFinite(n, world.apply(DVec2{0.0f, 0.0f}),
                             world.apply(DVec2{size.x, size.y}), alpha)) {
                return;
            }
            double radius = 0.0;
            CmdKind kind = CmdKind::Ellipse;
            if (n.type == "rect") {
                radius = number(n, "radius", 0.0);
                const double maxR = std::min(size.x, size.y) * 0.5;
                if (!(radius > 0.0)) radius = 0.0;
                if (radius > maxR) radius = maxR;  // §9.1：夹到 min(w,h)/2
                kind = (radius > 0.0) ? CmdKind::RoundRect : CmdKind::Rect;
            }
            const Rect box{0.0f, 0.0f, size.x, size.y};

            // 填充：纯色或渐变（§A2）。渐变只作用于 fill，描边永远纯色。
            auto applyBoxFill = [&](Cmd& c) {
                if (applyGradientFill(n, alpha, DVec2{0.0f, 0.0f}, size, c)) return true;
                return applyFill(n, alpha, c);
            };
            auto makeBoxCmd = [&]() {
                Cmd c;
                c.kind = kind;
                c.xform = world;
                c.box = box;
                c.radius = static_cast<float>(radius);
                return c;
            };

            const Attr* strokeAttr = n.findAttr("paint.stroke");
            DColor strokeColor;
            bool hasStroke = false;
            double width = 1.0;
            int cap = 0;
            int join = 0;
            if (strokeAttr != nullptr) {
                hasStroke = color(n, "paint.stroke", strokeColor);
                width = number(n, "paint.width", 1.0);
                if (!(width >= 0.0)) {
                    rep_.add(n.line, n.col, true, "paint.width 不能是负数（附录 A·A3）");
                    width = 0.0;
                }
                std::string capName = "butt";
                std::string joinName = "miter";
                enumName(n, "paint.cap", capName);
                enumName(n, "paint.join", joinName);
                cap = (capName == "round") ? 1 : (capName == "square" ? 2 : 0);
                join = (joinName == "round") ? 1 : (joinName == "bevel" ? 2 : 0);
            }

            const Attr* dashAttr = n.findAttr("paint.dash");
            if (dashAttr != nullptr && hasStroke) {
                // §A4：虚线作用于所有描边。rect / ellipse 的实线仍走原生指令，
                // 只有虚线才需要把轮廓变成折线来沿弧长拆段（起点按 A4 的实现约定）。
                PathGeom outline =
                    (n.type == "rect")
                        ? rectOutline(Vec2{static_cast<double>(size.x),
                                           static_cast<double>(size.y)},
                                      radius)
                        : ellipseOutline(Vec2{static_cast<double>(size.x),
                                              static_cast<double>(size.y)});
                std::vector<PathGeom> dashes;
                if (outline.pts.size() < 2 || !collectDashSegments(n, outline, dashAttr, dashes)) {
                    return;
                }
                // 先填后描：填充不受虚线影响，画一整块。
                Cmd fill = makeBoxCmd();
                if (applyBoxFill(fill)) emitCmd(n, std::move(fill));
                for (const PathGeom& d : dashes) {
                    Cmd c;
                    c.kind = CmdKind::Path;
                    c.xform = world;
                    c.closed = d.closed;
                    c.points.reserve(d.pts.size());
                    for (const Vec2& p : d.pts) {
                        c.points.push_back(DVec2{static_cast<float>(p.x), static_cast<float>(p.y)});
                    }
                    c.hasStroke = true;
                    c.stroke = withAlpha(strokeColor, alpha);
                    c.strokeWidth = static_cast<float>(width);
                    c.cap = cap;
                    c.join = join;
                    emitCmd(n, std::move(c));
                }
                return;
            }

            Cmd c = makeBoxCmd();
            bool any = applyBoxFill(c);
            if (hasStroke) {
                c.hasStroke = true;
                c.stroke = withAlpha(strokeColor, alpha);
                c.strokeWidth = static_cast<float>(width);
                c.cap = cap;
                c.join = join;
                any = true;
            }
            if (any) emitCmd(n, std::move(c));
        } else if (n.type == "line") {
            // line 就是"两个点的开放 path"——走同一条管线，于是 progress / dash / arrow
            // 全都自动支持（§9.2 里 line 确实有这四个属性）。
            const DVec2 from = vector(n, "place.from", DVec2{0.0f, 0.0f});
            const DVec2 to = vector(n, "place.to", DVec2{0.0f, 0.0f});
            if (!guardFinite(n, world.apply(from), world.apply(to), alpha)) return;
            PathGeom geom;
            geom.pts.push_back(Vec2{from.x, from.y});
            geom.pts.push_back(Vec2{to.x, to.y});
            geom.closed = false;
            geom.length = std::hypot(static_cast<double>(to.x) - from.x,
                                     static_cast<double>(to.y) - from.y);
            PathScope pathScope(ctx_, geom.length);
            drawStroked(n, world, alpha, std::move(geom), true);
        } else if (n.type == "text") {
            evalText(n, world, alpha);
        } else if (n.type == "math") {
            evalMath(n, world, alpha);
        } else if (n.type == "path") {
            evalPath(n, world, alpha);
        }

        // §10：clip 只作用于**子节点**，载体是它自己的轮廓（不含描边，§A3）。
        // 放在这里（而不是节点开头）是为了让上面那些早退路径不会把栈压歪。
        const bool clipChildren = (n.type != "group") && flag(n, "stack.clip", false);
        if (clipChildren && pushClipFor(n, world, size)) {
            for (const NodePtr& child : n.children) evalNode(*child, world, alpha);
            clipStack_.pop_back();
        } else {
            for (const NodePtr& child : n.children) evalNode(*child, world, alpha);
        }
    }

    // 把「这个节点的轮廓」作为裁剪区域压栈。返回 false = 没压（形状不对 / 构不出来）。
    bool pushClipFor(const Node& n, const Mat3x2& world, DVec2 size) {
        ClipShape shape;
        shape.xform = world;
        if (n.type == "rect") {
            shape.kind = ClipShape::Kind::Rect;
            shape.box = Rect{0.0f, 0.0f, size.x, size.y};
            double radius = number(n, "radius", 0.0);
            const double maxR = std::min(size.x, size.y) * 0.5;
            if (!(radius > 0.0)) radius = 0.0;
            if (radius > maxR) radius = maxR;
            shape.radius = static_cast<float>(radius);
        } else if (n.type == "ellipse") {
            shape.kind = ClipShape::Kind::Ellipse;
            shape.box = Rect{0.0f, 0.0f, size.x, size.y};
        } else if (n.type == "path") {
            PathGeom geom;
            if (!pathGeomForClip(n, geom) || geom.pts.size() < 2) return false;
            shape.kind = ClipShape::Kind::Path;
            shape.closed = geom.closed;
            for (const Vec2& p : geom.pts) {
                shape.points.push_back(DVec2{static_cast<float>(p.x), static_cast<float>(p.y)});
            }
        } else {
            return false;  // group / line / text 没有可用的轮廓（§10）
        }
        clipStack_.push_back(static_cast<int>(clips_.size()));
        clips_.push_back(std::move(shape));
        return true;
    }

    // 两种点来源（§9.3）：点表 `.points`，或点函数 `.count` + `.point`。
    // 求值层和裁剪层必须用**同一份**规则，否则 `count + point` 的 path 当裁剪载体时
    // 会静默不裁（以前就是这样：裁剪那条路只认 `.points`）。
    bool collectPathPoints(const Node& n, std::vector<Vec2>& input) {
        const Attr* ptsAttr = n.findAttr("points");
        const Attr* pointAttr = n.findAttr("point");
        if (ptsAttr == nullptr && pointAttr == nullptr) {
            rep_.add(n.line, n.col, true, "path 既没有 .points 也没有 .count + .point（§9.3）");
            return false;
        }
        if (ptsAttr != nullptr && pointAttr != nullptr) {
            rep_.add(pointAttr->line, pointAttr->col, true,
                     "points 与 point 互斥：一个是「我知道这些点」，一个是一条规则（§9.3）");
            return false;
        }

        if (ptsAttr != nullptr) {
            if (ptsAttr->value.kind != ValueSource::Kind::List) {
                rep_.add(ptsAttr->line, ptsAttr->col, true, "points 要列表 [ (x,y), … ]（§9.3）");
                return false;
            }
            input.reserve(ptsAttr->value.items.size());
            for (const ExprPtr& item : ptsAttr->value.items) {
                Value v;
                evalExpr(*item, ctx_, v, rep_);
                if (v.isVector()) {
                    input.push_back(Vec2{v.vec.x, v.vec.y});
                } else {
                    rep_.add(item->line, item->col, true, "points 的每一项要是向量（§9.3）");
                }
            }
            return true;
        }

        // 点函数：count 个点，每个点把 i / u 绑进作用域求一次（§9.3）
        if (pointAttr->value.kind != ValueSource::Kind::Expr || !pointAttr->value.expr) {
            rep_.add(pointAttr->line, pointAttr->col, true,
                     ".point 要一条表达式（它按 i / u 逐点求值，不能是帧表或列表）");
            return false;
        }
        const double rawCount = number(n, "count", 0.0);
        const double rounded = std::floor(rawCount + 0.5);
        if (!(rawCount >= 2.0) || std::fabs(rawCount - rounded) > 1e-9) {
            rep_.add(n.line, n.col, true,
                     ".count 要 ≥2 的整数（§9.3：路径至少要两个点，u = i/(count-1) 才有定义）");
            return false;
        }
        const int count = static_cast<int>(rounded);
        input.reserve(static_cast<std::size_t>(count));
        for (int k = 0; k < count; ++k) {
            EvalContext scoped = ctx_;
            scoped.pointScope = true;
            scoped.pointI = k;
            scoped.pointU = static_cast<double>(k) / static_cast<double>(count - 1);
            Value v;
            evalExpr(*pointAttr->value.expr, scoped, v, rep_);
            if (v.isVector()) {
                input.push_back(Vec2{v.vec.x, v.vec.y});
            } else {
                rep_.add(pointAttr->line, pointAttr->col, true,
                         ".point 的值要是向量（§9.3：每个点是一个 (x, y)）");
            }
        }
        return true;
    }

    // 为裁剪重建 path 几何（不含 progress；出错不报，真正的错误由 evalPath 报）
    bool pathGeomForClip(const Node& n, PathGeom& out) {
        std::vector<Vec2> input;
        if (!collectPathPoints(n, input)) return false;
        if (input.size() < 2) return false;
        std::string err;
        return buildPath(std::move(input), flag(n, "closed", false), flag(n, "smooth", false),
                         number(n, "tension", 0.5), out, err);
    }

    // §7.4：定义域错误求值成 NaN、汇报但不中断。这里跳过这个节点，
    // 免得把 NaN 喂进渲染后端（症状会是整帧没了、还看不出为什么）。
    bool guardFinite(const Node& n, DVec2 a, DVec2 b, double alpha) {
        if (finite2(a) && finite2(b) && std::isfinite(alpha)) return true;
        rep_.add(n.line, n.col, false,
                 "这一帧算出了 NaN，节点没有画（§7.4：错误可见但不当场炸）");
        return false;
    }

    void emitCmd(const Node& n, Cmd c) {
        c.clipIds = clipStack_;  // §10：clip 只作用于子节点，所以子节点的指令都带着祖先的裁剪
        const double blur = number(n, "stack.blur", 0.0);  // 附录 D·D2：节点级，屏幕像素
        if (blur > 0.0) c.blur = static_cast<float>(blur);
        Item item;
        item.z = number(n, "stack.z", 0.0);
        std::string layer = "main";
        enumName(n, "stack.layer", layer);
        item.layer = layerIndex(layer);
        item.cmd = std::move(c);
        items_.push_back(std::move(item));
        ++stats_.drawables;
    }

    // ---------------------------------------------------------------------
    // text（附录 B 的九条规则）
    // ---------------------------------------------------------------------
    double numberAttr(const Attr& a, double def) {
        const Value v = attrValue(a);
        if (v.isNumber()) return v.number;
        rep_.add(a.line, a.col, true,
                 std::string("这里要数字，算出来是") + valueKindName(v.kind));
        return def;
    }

    std::string attrString(const Attr& a) {
        const Value v = attrValue(a);
        if (v.isString()) return v.text;
        rep_.add(a.line, a.col, true,
                 std::string("这里要字符串，算出来是") + valueKindName(v.kind));
        return std::string();
    }

    // §B3 模板：{v} / {名字} / {t} {frame} {fps} / {名字:格式} / {{ }} 转义
    std::string expandFormat(const Node& n, const std::string& fmt) {
        std::string out;
        for (std::size_t i = 0; i < fmt.size();) {
            const char ch = fmt[i];
            if (ch == '{') {
                if (i + 1 < fmt.size() && fmt[i + 1] == '{') {
                    out.push_back('{');
                    i += 2;
                    continue;
                }
                const std::size_t close = fmt.find('}', i + 1);
                if (close == std::string::npos) {
                    rep_.add(n.line, n.col, true, "模板里的 { 没有配对的 }（要写字面 { 就写 {{）");
                    return out;
                }
                std::string name = fmt.substr(i + 1, close - i - 1);
                std::string spec;
                const std::size_t colon = name.find(':');
                if (colon != std::string::npos) {
                    spec = name.substr(colon + 1);
                    name = name.substr(0, colon);
                }

                double value = 0.0;
                if (name == "t") {
                    value = t_;
                } else if (name == "frame") {
                    value = static_cast<double>(ctx_.frame);
                } else if (name == "fps") {
                    value = ctx_.fps;
                } else {
                    const std::string path = (name == "v") ? "value" : ("value." + name);
                    const Attr* a = n.findAttr(path);
                    if (a == nullptr) {
                        rep_.add(n.line, n.col, true,
                                 "模板槽 {" + name + "} 没有对应的 ." + path + "（附录 B·B3）");
                    } else {
                        value = numberAttr(*a, 0.0);
                    }
                }
                if (!spec.empty() && !validFormatSpec(spec)) {
                    rep_.add(n.line, n.col, true,
                             "模板槽 {" + name + "} 的格式「" + spec +
                                 "」不认识（§B3：printf 简化版，如 .2f / d / 05.1f）");
                }
                out += formatNumber(value, spec);
                i = close + 1;
                continue;
            }
            if (ch == '}') {
                if (i + 1 < fmt.size() && fmt[i + 1] == '}') {
                    out.push_back('}');
                    i += 2;
                    continue;
                }
                rep_.add(n.line, n.col, true, "模板里落单的 }（要写字面 } 就写 }}）");
                return out;
            }
            out.push_back(ch);
            ++i;
        }
        return out;
    }

    // printf 简化版：spec 就是转换体（`.2f` / `d` / `05.1f`）。整数转换符走 long long。
    // **必须先过这个白名单再拼 "%"+spec**：spec 来自场景文本，直接交给 snprintf
    // 会让 `{t:n}` / `{t:s}` 这种把 double 当指针读（实测 `{t:n}` 直接 fastfail）。
    static bool validFormatSpec(const std::string& spec) {
        const auto isDigit = [](char c) { return c >= '0' && c <= '9'; };
        std::size_t i = 0;
        while (i < spec.size() &&
               (spec[i] == '-' || spec[i] == '+' || spec[i] == ' ' || spec[i] == '0' ||
                spec[i] == '#')) {
            ++i;
        }
        while (i < spec.size() && isDigit(spec[i])) ++i;
        if (i < spec.size() && spec[i] == '.') {
            ++i;
            if (i >= spec.size() || !isDigit(spec[i])) return false;
            while (i < spec.size() && isDigit(spec[i])) ++i;
        }
        if (i + 1 != spec.size()) return false;  // 只允许一个转换符，长度修饰符 / * 一律不收
        return std::strchr("fFeEgGaAdiouxX", spec[i]) != nullptr;
    }

    static std::string formatNumber(double value, const std::string& spec) {
        char buf[96];
        if (spec.empty()) {
            std::snprintf(buf, sizeof buf, "%g", value);
            return std::string(buf);
        }
        if (!validFormatSpec(spec)) {
            // 动态格式（字符串帧表）可能绕过链接期的字面量检查；这里保命，
            // 绝不把场景文本当 printf 格式用。
            std::snprintf(buf, sizeof buf, "%g", value);
            return std::string(buf);
        }
        const char last = spec.back();
        if (last == 'd' || last == 'i' || last == 'x' || last == 'X' || last == 'o' ||
            last == 'u') {
            std::string body = spec.substr(0, spec.size() - 1);
            const std::string conv = "%" + body + "ll" + std::string(1, last);
            std::snprintf(buf, sizeof buf, conv.c_str(),
                          static_cast<long long>(std::llround(value)));
        } else {
            const std::string conv = "%" + spec;
            std::snprintf(buf, sizeof buf, conv.c_str(), value);
        }
        return std::string(buf);
    }

    static std::vector<std::string> splitLines(const std::string& s) {
        std::vector<std::string> lines;
        std::string cur;
        for (char ch : s) {
            if (ch == '\n') {
                lines.push_back(cur);
                cur.clear();
            } else {
                cur.push_back(ch);
            }
        }
        lines.push_back(cur);  // 末尾没有换行时也要收最后一行（§B2·1：只按 \n 分行）
        return lines;
    }

    void evalMath(const Node& n, const Mat3x2& world, double alpha) {
        const Attr* formulaAttr = n.findAttr("formula");
        if (formulaAttr == nullptr) {
            rep_.add(n.line, n.col, true, "math 没有 .formula（公式字符串是唯一内容）");
            return;
        }
        const std::string formula = attrString(*formulaAttr);
        const double sizePx = number(n, "type.fontSize", 32.0);
        if (!(sizePx > 0.0)) {
            rep_.add(n.line, n.col, true, "math 的 type.fontSize 要大于 0");
            return;
        }
        DColor ink;
        if (!color(n, "paint.color", ink)) {
            rep_.add(n.line, n.col, true, "math 没有 paint.color（文字无默认色）");
            return;
        }
        if (!std::isfinite(alpha)) {
            rep_.add(n.line, n.col, false, "这一帧算出了 NaN，节点没有画（§7.4）");
            return;
        }
        if (metrics_ == nullptr) {
            rep_.add(n.line, n.col, true, "math 需要文字度量（TextMetrics）");
            return;
        }

        math::Options opts;
        opts.fontSize = static_cast<float>(sizePx);
        opts.metrics = metrics_;
        opts.family = "Cambria Math";
        math::Layout layout;
        std::string error;
        if (!math::layoutFormula(formula, opts, layout, error)) {
            rep_.add(formulaAttr->line, formulaAttr->col, true, "math 公式排版失败：" + error);
            return;
        }

        const DVec2 anchor = vector(n, "type.anchor", DVec2{0.0f, 0.0f});
        const float left = -anchor.x * layout.width;
        const float top = -anchor.y * (layout.ascent + layout.descent);
        const float baseline = top + layout.ascent;
        const DColor inkAlpha = withAlpha(ink, alpha);

        for (const math::Segment& seg : layout.segments) {
            Cmd c;
            c.kind = CmdKind::Line;
            c.xform = world;
            c.p0 = DVec2{left + seg.x1, baseline + seg.y1};
            c.p1 = DVec2{left + seg.x2, baseline + seg.y2};
            c.hasStroke = true;
            c.stroke = inkAlpha;
            c.strokeWidth = std::max(1.0f, static_cast<float>(sizePx) * 0.045f);
            c.cap = 0;
            emitCmd(n, std::move(c));
        }
        for (const math::Rule& rule : layout.rules) {
            Cmd c;
            c.kind = CmdKind::Rect;
            c.xform = world;
            c.box = Rect{left + rule.x, baseline + rule.y, rule.w, rule.h};
            c.hasFill = true;
            c.fill = inkAlpha;
            emitCmd(n, std::move(c));
        }
        for (const math::Run& run : layout.runs) {
            if (run.text.empty()) continue;
            Cmd c;
            c.kind = CmdKind::Text;
            c.xform = world;
            c.box = Rect{left + run.x, baseline + run.baseline - run.size * 0.78f, 0.0f,
                         run.size * 1.2f};
            c.text = run.text;
            c.fontSize = run.size;
            c.family = "Cambria Math";
            c.align = 0;
            c.valign = 0;
            c.autoSize = true;
            c.italic = run.italic;
            c.noWrap = true;
            c.hasFill = true;
            c.fill = inkAlpha;
            emitCmd(n, std::move(c));
        }
    }

    void evalText(const Node& n, const Mat3x2& world, double alpha) {
        const Attr* textAttr = n.findAttr("text");
        const Attr* fmtAttr = n.findAttr("format");
        std::string body;
        if (textAttr != nullptr) {
            body = attrString(*textAttr);
        } else if (fmtAttr != nullptr) {
            body = expandFormat(n, attrString(*fmtAttr));
        } else {
            rep_.add(n.line, n.col, true, "text 既没有 .text 也没有 .format（附录 B·B1）");
            return;
        }

        const double sizePx = number(n, "type.fontSize", 32.0);
        const double lineHeight = number(n, "type.lineHeight", 1.4);  // §B2·3 默认 1.4
        if (!(sizePx > 0.0)) {
            rep_.add(n.line, n.col, true, "type.fontSize 要大于 0（否则后端建不出字体）");
            return;
        }
        if (!(lineHeight > 0.0)) {
            rep_.add(n.line, n.col, true, "type.lineHeight 要大于 0（§B2·3：行进距 = 字号 × 倍数）");
            return;
        }
        std::string fontRole = "body";
        enumName(n, "type.font", fontRole);
        const std::string& family =
            (fontRole == "mono") ? host_.fonts.mono : host_.fonts.body;

        std::string alignName = "left";
        std::string valignName = "top";
        enumName(n, "type.align", alignName);
        enumName(n, "type.valign", valignName);
        const int align = (alignName == "center") ? 1 : (alignName == "right" ? 2 : 0);
        const int valign = (valignName == "middle") ? 1 : (valignName == "bottom" ? 2 : 0);

        const std::vector<std::string> lines = splitLines(body);

        // §B2·8：lines = 画前 N 行（floor、越界夹取、默认全画；块高仍按全部行算）
        int drawLines = static_cast<int>(lines.size());
        if (n.findAttr("type.lines") != nullptr) {
            int k = static_cast<int>(std::floor(number(n, "type.lines", 0.0)));
            if (k < 0) k = 0;
            if (k > static_cast<int>(lines.size())) k = static_cast<int>(lines.size());
            drawLines = k;
        }

        const double pitch = sizePx * lineHeight;                 // §B2·3 行进距
        const double contentH = pitch * static_cast<double>(lines.size());

        double boxW = 0.0;
        double boxH = 0.0;
        bool hasBox = false;  // 给了 place.size：内容超出就是「溢出」，由 --check 报（§B2·9）
        if (const Attr* s = n.findAttr("place.size")) {
            const Value v = attrValue(*s);
            if (v.isVector()) {
                boxW = v.vec.x;
                boxH = v.vec.y;
                hasBox = true;
            } else {
                rep_.add(s->line, s->col, true, "place.size 要向量");
            }
        } else {
            // §B2·2：没给 size = 内容块（宽 = 最宽行；高 = Σ行进距）
            if (metrics_ == nullptr) {
                rep_.add(n.line, n.col, true,
                         "省略 place.size 的文字要量宽，但宿主没有提供文字度量（TextMetrics）");
                return;
            }
            double w = 0.0;
            for (const std::string& line : lines) {
                const float lw = metrics_->width(line, static_cast<float>(sizePx), family);
                if (lw > w) w = lw;
            }
            boxW = w;
            boxH = contentH;
        }
        if (!(boxW > 0.0)) boxW = 0.0;
        if (!(boxH > 0.0)) boxH = 0.0;

        // §B2·9：溢出按设计裁掉、渲染时不报；只有 --check 打开这个开关才给一条提示。
        // 宽度走宿主度量（和出图同一条 DWrite 路径），所以这是「第 0 帧实测」，不是估算。
        // `type.lines` 是**主动**只画前 N 行，纵向溢出是作者的选择，不再重复报。
        if (rep_.reportTextOverflow && hasBox && metrics_ != nullptr && drawLines > 0) {
            double widest = 0.0;
            for (const std::string& line : lines) {
                const double lw = metrics_->width(line, static_cast<float>(sizePx), family);
                if (lw > widest) widest = lw;
            }
            const bool heightOver = (n.findAttr("type.lines") == nullptr) && contentH > boxH + 0.5;
            if (widest > boxW + 0.5 || heightOver) {
                char buf[256];
                std::snprintf(buf, sizeof buf,
                              "文字盒溢出（第 0 帧实测）：内容 宽 %.1f / 高 %.1f，盒 %.1f x %.1f，"
                              "超出的部分按 §B2·9 裁掉",
                              widest, contentH, boxW, boxH);
                rep_.add(n.line, n.col, false, buf);
            }
        }

        // §B2·6/7：anchor 是归一化向量，(0,0)=盒左上、(1,1)=右下；它管**放置**，
        // 把盒摆到节点局部原点上，再由 place.pivot / place.at 决定支点与落点。
        const DVec2 anchor = vector(n, "type.anchor", DVec2{0.0f, 0.0f});
        const Rect box{-anchor.x * static_cast<float>(boxW),
                       -anchor.y * static_cast<float>(boxH), static_cast<float>(boxW),
                       static_cast<float>(boxH)};

        DColor ink;
        if (!color(n, "paint.color", ink)) {
            rep_.add(n.line, n.col, true,
                     "text 没有 paint.color（附录 A·A2：文字无默认色，不按类型给默认值）");
            return;
        }
        if (!std::isfinite(alpha)) {
            rep_.add(n.line, n.col, false,
                     "这一帧算出了 NaN，节点没有画（§7.4：错误可见但不当场炸）");
            return;
        }
        if (drawLines <= 0) return;  // `lines = 0` 一行都不画

        // §B2·8：lines 只影响**画几行**，不影响排版位置。所以文字串仍然是全文，
        // 由后端按 align/valign 排好；这里再给一个**局部坐标**的裁剪矩形，只留前 N 行。
        // （以前直接把文字串截断，valign=middle/bottom 时 DWrite 会把这截短的块
        //   重新居中/贴底 —— 只画 1 行时那一行会从块顶跳到盒底。）
        bool hasTextClip = false;
        Rect textClip{};
        if (drawLines < static_cast<int>(lines.size())) {
            // 后端把行距取整到像素（FormatKey::lineSpacing 是 int），裁剪边界要跟它对齐，
            // 否则会切掉第 N 行下沉的一两个像素、或者漏出第 N+1 行的顶。
            const double renderPitch = std::floor(pitch + 0.5);
            const double fy = (valign == 1) ? 0.5 : ((valign == 2) ? 1.0 : 0.0);
            const double layoutH = renderPitch * static_cast<double>(lines.size());
            double top = static_cast<double>(box.y) +
                         (static_cast<double>(box.h) - layoutH) * fy;
            double bottom = top + renderPitch * static_cast<double>(drawLines);
            const double boxTop = box.y;
            const double boxBottom = static_cast<double>(box.y) + box.h;
            top = std::max(top, boxTop);
            bottom = std::min(bottom, boxBottom);
            if (!(bottom > top)) return;  // 这几行整个在盒子外，裁没了
            hasTextClip = true;
            textClip = Rect{box.x, static_cast<float>(top), box.w,
                            static_cast<float>(bottom - top)};
        }

        Cmd c;
        c.kind = CmdKind::Text;
        c.xform = world;
        c.box = box;
        c.text = body;  // 全文；画哪几行由 textClip 决定
        if (hasTextClip) {
            c.hasTextClip = true;
            c.textClip = textClip;
        }
        c.fontSize = static_cast<float>(sizePx);
        c.family = family;
        c.align = align;
        c.valign = valign;
        c.hasFill = true;
        c.fill = withAlpha(ink, alpha);
        c.noWrap = true;               // §B2·1：盒不折行，换行只由 \n 决定
        c.lineHeight = static_cast<float>(lineHeight);  // §B2·3
        emitCmd(n, std::move(c));
    }

    // ---------------------------------------------------------------------
    // path（§9.3 / §9.4、附录 A·A3 / A4 / A5）
    // ---------------------------------------------------------------------
    void evalPath(const Node& n, const Mat3x2& world, double alpha) {
        // §9.3 的两种来源：点表（.points）或点函数（.count + .point），互斥。
        std::vector<Vec2> input;
        if (!collectPathPoints(n, input)) return;

        const bool closed = flag(n, "closed", false);
        const bool smooth = flag(n, "smooth", false);
        const double tension = number(n, "tension", 0.5);

        PathGeom geom;
        std::string geomError;
        if (!buildPath(std::move(input), closed, smooth, tension, geom, geomError)) {
            rep_.add(n.line, n.col, true, geomError);
            return;
        }
        PathScope pathScope(ctx_, geom.length);
        drawStroked(n, world, alpha, std::move(geom), false);
    }

    // §A4 / §13.10 的虚线图案解析：path / line / rect / ellipse 共用。
    // 列表是常量图案（不吃帧表），相位靠 dashOffset 动；虚线只作用于描边。
    bool collectDashSegments(const Node& n, const PathGeom& geom, const Attr* dashAttr,
                             std::vector<PathGeom>& dashes) {
        std::vector<double> pattern;
        if (dashAttr->value.kind == ValueSource::Kind::List) {
            for (const ExprPtr& item : dashAttr->value.items) {
                Value iv;
                evalExpr(*item, ctx_, iv, rep_);
                if (iv.isNumber()) {
                    pattern.push_back(iv.number);
                } else {
                    rep_.add(item->line, item->col, true, "dash 列表里每一项要是数字（§13.10）");
                }
            }
        } else {
            const Value dv = attrValue(*dashAttr);
            if (dv.isVector()) {
                pattern.push_back(dv.vec.x);
                pattern.push_back(dv.vec.y);
            } else {
                rep_.add(dashAttr->line, dashAttr->col, true,
                         "paint.dash 要 (段长, 间隔) 或长度列表 [6, 2, 1, 2]（§A4 / §13.10）");
            }
        }
        const double offset = number(n, "paint.dashOffset", 0.0);
        std::string dashError;
        dashes = splitDashes(geom, pattern, offset, 20000, dashError);
        if (!dashError.empty()) {
            rep_.add(dashAttr->line, dashAttr->col, true, dashError);
            return false;
        }
        return true;
    }

    // path 与 line 共用的一条绘制管线：§A3 描边 → §A4 虚线 → §A5 箭头。
    // lineMode = true：`paint.color` 就是墨（A7），没有填充；
    // lineMode = false：color 是填充、stroke 是描边。
    void drawStroked(const Node& n, const Mat3x2& world, double alpha, PathGeom geom,
                     bool lineMode) {
        const double progress = number(n, "paint.progress", 1.0);
        ctx_.pathProg = progress;  // 从这里开始 head = len × progress
        const PathGeom visible = trimByProgress(geom, progress);
        if (visible.pts.size() < 2) return;  // 还没长出来 / progress = 0

        if (!std::isfinite(alpha) || !std::isfinite(visible.pts.front().x) ||
            !std::isfinite(visible.pts.front().y)) {
            rep_.add(n.line, n.col, false,
                     "这一帧算出了 NaN，节点没有画（§7.4：错误可见但不当场炸）");
            return;
        }

        DColor colorValue;
        const bool hasColor = color(n, "paint.color", colorValue);
        DColor strokeValue;
        const bool strokeAttr = lineMode ? false : color(n, "paint.stroke", strokeValue);

        const bool hasStroke = lineMode ? hasColor : strokeAttr;
        const bool hasFill = lineMode ? false : hasColor;
        const DColor strokeColor = lineMode ? colorValue : strokeValue;

        if (lineMode && !hasColor) {
            rep_.add(n.line, n.col, true,
                     "line 没有 paint.color 就没有墨（附录 A·A7：line 的 color 就是它的墨）");
            return;
        }

        double width = number(n, "paint.width", 1.0);
        if (!(width >= 0.0)) {
            // §A3：width 负数报错（0 合法 = 不画）。以前负数直接被 D2D 当正数画出来。
            rep_.add(n.line, n.col, true, "paint.width 不能是负数（附录 A·A3）");
            width = 0.0;
        }
        std::string capName = "butt";
        std::string joinName = "miter";
        enumName(n, "paint.cap", capName);
        enumName(n, "paint.join", joinName);
        const int cap = (capName == "round") ? 1 : (capName == "square" ? 2 : 0);
        const int join = (joinName == "round") ? 1 : (joinName == "bevel" ? 2 : 0);

        auto emitGeom = [&](const PathGeom& g, bool allowFill, bool allowStroke) {
            Cmd c;
            c.kind = CmdKind::Path;
            c.xform = world;
            c.closed = g.closed;
            c.points.reserve(g.pts.size());
            for (const Vec2& p : g.pts) {
                c.points.push_back(DVec2{static_cast<float>(p.x), static_cast<float>(p.y)});
            }
            if (allowFill) {
                DVec2 bmin;
                DVec2 bsize;
                geomBounds(g, bmin, bsize);
                if (!applyGradientFill(n, alpha, bmin, bsize, c)) {
                    if (hasFill) {
                        c.hasFill = true;
                        c.fill = withAlpha(colorValue, alpha);
                    }
                }
            }
            if (allowStroke && hasStroke) {
                c.hasStroke = true;
                c.stroke = withAlpha(strokeColor, alpha);
                c.strokeWidth = static_cast<float>(width);
                c.cap = cap;
                c.join = join;
            }
            if (c.hasFill || c.hasStroke) emitCmd(n, std::move(c));
        };

        // ---- §A4 虚线：在**局部像素**里沿弧长拆段（后端只看到一串折线）----
        // 虚线只影响**描边**（§A4）；填充必须单独画一次，否则带 fill 的
        // `path` 一写 dash 就整块消失（以前就是这样）。
        const Attr* dashAttr = n.findAttr("paint.dash");
        if (dashAttr != nullptr && hasStroke) {
            std::vector<PathGeom> dashes;
            if (!collectDashSegments(n, visible, dashAttr, dashes)) return;
            // 先填后描（§A3）：填充不受虚线影响，画整块；描边再按虚线拆段。
            if (hasFill) emitGeom(visible, true, false);
            for (const PathGeom& d : dashes) emitGeom(d, false, true);
        } else {
            emitGeom(visible, true, true);
        }

        // ---- §A5 箭头：V 线，画在**当前可见末端**，颜色 / 粗细 / 端头继承 ----
        std::string arrowName = "none";
        enumName(n, "paint.arrow", arrowName);
        if (arrowName == "none") return;
        if (geom.closed) {
            rep_.add(n.line, n.col, true, "闭合 path 不能给 paint.arrow（附录 A·A5）");
            return;
        }
        if (!hasStroke && !hasFill) return;
        const double arrowSize = number(n, "paint.arrowSize", 4.0);  // 倍数（A5 默认 4）
        const double arrowLen = arrowSize * width;                  // = arrowSize × width
        const DColor ink = hasStroke ? strokeColor : colorValue;
        const double spread = 30.0 * 3.14159265358979323846 / 180.0;

        auto emitArrow = [&](bool atStart) {
            Vec2 pos;
            Vec2 dir;
            if (!pathEnd(visible, atStart, pos, dir)) return;
            const double base = std::atan2(dir.y, dir.x);
            for (int sgn = -1; sgn <= 1; sgn += 2) {
                const double a = base + static_cast<double>(sgn) * spread;
                Cmd c;
                c.kind = CmdKind::Line;
                c.xform = world;
                c.p0 = DVec2{static_cast<float>(pos.x), static_cast<float>(pos.y)};
                c.p1 = DVec2{static_cast<float>(pos.x - std::cos(a) * arrowLen),
                             static_cast<float>(pos.y - std::sin(a) * arrowLen)};
                c.hasStroke = true;
                c.stroke = withAlpha(ink, alpha);
                c.strokeWidth = static_cast<float>(width);
                c.cap = cap;    // §A5：端头继承 paint.cap（以前 V 线固定 butt）
                c.join = join;
                emitCmd(n, std::move(c));
            }
        };
        if (arrowName == "start" || arrowName == "both") emitArrow(true);
        if (arrowName == "end" || arrowName == "both") emitArrow(false);
    }
    RoleColorsRgba roles_;  // 角色色必须比 ctx_ 活得久（见构造函数里的注释）
    const PreparedScene& prepared_;
    const HostStyle& host_;
    TextMetrics* metrics_ = nullptr;
    EvalReport& rep_;
    EvalContext ctx_;
    double t_ = 0.0;
    std::vector<Item> items_;
    std::vector<ClipShape> clips_;
    std::vector<int> clipStack_;
    EvalStats stats_;
};

// ---------------------------------------------------------------------------
// 折表 + 读 global
// ---------------------------------------------------------------------------
// 场景里有没有 stack.blur（决定出图后端，见 PreparedScene::usesBlur）
void scanBlur(const Node& n, PreparedScene& out) {
    if (n.findAttr("stack.blur") != nullptr) out.usesBlur = true;
    for (const NodePtr& c : n.children) scanBlur(*c, out);
}

void collectTables(const Node& n, PreparedScene& out, EvalReport& report) {
    const std::string savedOrigin = report.origin;
    report.origin = n.origin;
    for (const Attr& a : n.attrs) {
        if (a.value.kind != ValueSource::Kind::Table) continue;
        FrameTable table;
        buildFrameTable(a.value, table, report);
        out.tables.emplace(&a, std::move(table));
    }
    for (const NodePtr& c : n.children) collectTables(*c, out, report);
    report.origin = std::move(savedOrigin);
}

double maxTableTime(const PreparedScene& prepared) {
    double maxT = 0.0;
    for (const auto& kv : prepared.tables) {
        for (const TableKey& k : kv.second.keys) {
            if (k.time > maxT) maxT = k.time;
        }
    }
    return maxT;
}

}  // namespace

bool prepareScene(const Scene& scene, PreparedScene& out, EvalReport& report) {
    out = PreparedScene{};
    out.scene = &scene;
    for (const NodePtr& n : scene.nodes) {
        collectTables(*n, out, report);
        scanBlur(*n, out);
    }

    const Node* global = nullptr;
    for (const NodePtr& n : scene.nodes) {
        if (n->type == "global") {
            global = n.get();
            break;
        }
    }
    out.hasGlobal = (global != nullptr);

    EvalContext cctx;
    cctx.constantOnly = true;  // §4 / §13.6：canvas / duration 必须是常量

    if (global != nullptr) {
        if (const Attr* canvas = global->findAttr("canvas")) {
            if (canvas->value.kind != ValueSource::Kind::Expr || !canvas->value.expr) {
                report.add(canvas->line, canvas->col, true,
                           "global.canvas 要是常量向量（§13.6：不接受 t）");
            } else {
                Value v;
                evalExpr(*canvas->value.expr, cctx, v, report);
                if (v.isVector()) {
                    out.canvasW = v.vec.x;
                    out.canvasH = v.vec.y;
                } else {
                    report.add(canvas->line, canvas->col, true, "global.canvas 要是向量");
                }
            }
        }
        if (const Attr* duration = global->findAttr("duration")) {
            if (duration->value.kind != ValueSource::Kind::Expr || !duration->value.expr) {
                report.add(duration->line, duration->col, true,
                           "global.duration 要是常量数字（§13.6：不接受 t）");
            } else {
                Value v;
                evalExpr(*duration->value.expr, cctx, v, report);
                if (v.isNumber()) {
                    out.duration = v.number;
                } else {
                    report.add(duration->line, duration->col, true, "global.duration 要是数字");
                }
            }
        }
    }

    // §4：不写 duration = 自动时长。这里用"最晚的键"近似（表达式不参与）。
    if (global == nullptr || global->findAttr("duration") == nullptr) {
        const double autoT = maxTableTime(out);
        if (autoT > 0.0) out.duration = autoT;
    }
    if (!(out.duration > 0.0)) out.duration = 2.0;
    return report.fatalCount() == 0;
}

bool evaluateFrame(const PreparedScene& prepared, const HostStyle& host, TextMetrics* metrics,
                   double t, long long frame, double fps, DrawList& out, EvalReport& report,
                   EvalStats* stats) {
    FrameEval eval(prepared, host, metrics, t, frame, fps, report);
    const int fatalBefore = report.fatalCount();
    eval.run(out);
    if (stats != nullptr) *stats = eval.stats();
    return report.fatalCount() == fatalBefore;
}

std::uint64_t hashDrawList(const DrawList& list) {
    // FNV-1a，逐字段混进去：只用来判"两次求值是不是一模一样"，不做密码学用途。
    std::uint64_t h = 1469598103934665603ull;
    auto mixByte = [&h](unsigned char b) {
        h ^= b;
        h *= 1099511628211ull;
    };
    auto mixU64 = [&mixByte](std::uint64_t v) {
        for (int i = 0; i < 8; ++i) mixByte(static_cast<unsigned char>((v >> (i * 8)) & 0xFFu));
    };
    auto mixF = [&mixU64](float f) {
        std::uint32_t bits = 0;
        std::memcpy(&bits, &f, sizeof(bits));
        mixU64(bits);
    };
    for (const Cmd& c : list.cmds()) {
        mixU64(static_cast<std::uint64_t>(c.kind));
        mixF(c.xform.m11);
        mixF(c.xform.m12);
        mixF(c.xform.m21);
        mixF(c.xform.m22);
        mixF(c.xform.dx);
        mixF(c.xform.dy);
        mixF(c.box.x);
        mixF(c.box.y);
        mixF(c.box.w);
        mixF(c.box.h);
        mixF(c.radius);
        mixF(c.p0.x);
        mixF(c.p0.y);
        mixF(c.p1.x);
        mixF(c.p1.y);
        // 路径几何 / 渐变 / 裁剪 / 描边样式也必须进哈希：`--scrub-check` 是
        // "同一帧两次求值是否一致"的守门人，漏掉 points 就等于对 progress / dash
        // 的差异完全失明。
        mixU64(static_cast<std::uint64_t>(c.points.size()));
        for (const ::mf::Vec2& p : c.points) {
            mixF(p.x);
            mixF(p.y);
        }
        mixByte(c.closed ? 1 : 0);
        mixU64(static_cast<std::uint64_t>(c.fillGradient));
        mixF(c.color2.r);
        mixF(c.color2.g);
        mixF(c.color2.b);
        mixF(c.color2.a);
        mixF(c.brushXform.m11);
        mixF(c.brushXform.m12);
        mixF(c.brushXform.m21);
        mixF(c.brushXform.m22);
        mixF(c.brushXform.dx);
        mixF(c.brushXform.dy);
        mixByte(c.hasFill ? 1 : 0);
        mixF(c.fill.r);
        mixF(c.fill.g);
        mixF(c.fill.b);
        mixF(c.fill.a);
        mixByte(c.hasStroke ? 1 : 0);
        mixF(c.stroke.r);
        mixF(c.stroke.g);
        mixF(c.stroke.b);
        mixF(c.stroke.a);
        mixF(c.strokeWidth);
        mixByte(static_cast<unsigned char>(c.cap));
        mixByte(static_cast<unsigned char>(c.join));
        mixU64(static_cast<std::uint64_t>(c.clipIds.size()));
        for (int id : c.clipIds) mixU64(static_cast<std::uint64_t>(id));
        mixF(c.fontSize);
        mixF(c.lineHeight);
        mixByte(static_cast<unsigned char>(c.align));
        mixByte(static_cast<unsigned char>(c.valign));
        mixByte(c.noWrap ? 1 : 0);
        mixByte(c.autoSize ? 1 : 0);
        mixF(c.blur);
        mixByte(c.hasTextClip ? 1 : 0);
        mixF(c.textClip.x);
        mixF(c.textClip.y);
        mixF(c.textClip.w);
        mixF(c.textClip.h);
        for (char ch : c.text) mixByte(static_cast<unsigned char>(ch));
    }
    return h;
}

}  // namespace v1
}  // namespace mf
