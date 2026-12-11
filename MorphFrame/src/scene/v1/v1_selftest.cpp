// ===========================================================================
// v1_selftest.cpp —— v1 前端的自检
// ===========================================================================
//
// 覆盖三件事：
//   1. 语法：一堆必须过 / 必须不过的小片段。
//   2. 链接：每条"名字认不认识""组合对不对"的规则各一个 case。
//   3. §5.1 的分组规则审计 —— 要求偏差集合**恰好**是已知的那几个（表改了会立刻显形）。
//
// 为什么要写死在源码里而不是读 fixtures：这些都是"规则"而不是"内容"，
// 跟 fixtures 放一起会让人分不清哪个是样例、哪个是断言。
// ===========================================================================

#include "scene/v1/v1_selftest.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "scene/v1/v1_dump.hpp"
#include "scene/v1/v1_link.hpp"
#include "scene/v1/v1_names.hpp"
#include "scene/v1/v1_parser.hpp"
#include "scene/v1/v1_scene.hpp"
#include "scene/v1/v1_surgery.hpp"
#include "scene/v1/v1_table.hpp"
#include "scene/v1/v1_types.hpp"

namespace mf {
namespace v1 {
namespace {

struct Expect {
    Severity severity;
    const char* contains;
};

struct Case {
    const char* name;
    const char* source;
    std::vector<Expect> expect;
};

int gFailures = 0;
int gCases = 0;

void reportFail(const Case& c, const std::string& why) {
    ++gFailures;
    std::printf("  FAIL %-22s %s\n", c.name, why.c_str());
}

void reportMismatch(const Case& c, const LinkResult& r) {
    ++gFailures;
    std::printf("  FAIL %-22s 期望 %d 条诊断，实际 %d 条：\n", c.name,
                static_cast<int>(c.expect.size()), static_cast<int>(r.diags.size()));
    for (const Diagnostic& d : r.diags) {
        std::printf("        [%s] %d:%d %s\n", severityName(d.severity), d.line, d.col,
                    d.message.c_str());
    }
}

void runCase(const Case& c) {
    ++gCases;
    Scene scene;
    ParseError perr;
    if (!parseScene(c.source, scene, perr)) {
        ++gFailures;
        std::printf("  FAIL %-22s 解析就失败了：%d:%d %s\n", c.name, perr.line, perr.col,
                    perr.message.c_str());
        return;
    }

    LinkResult result;
    linkScene(scene, result);

    if (result.diags.size() != c.expect.size()) {
        reportMismatch(c, result);
        return;
    }
    // 逐条期望都必须在实际诊断里找到（同一个 severity + 消息包含）
    std::vector<bool> used(result.diags.size(), false);
    for (const Expect& e : c.expect) {
        bool found = false;
        for (std::size_t i = 0; i < result.diags.size(); ++i) {
            if (used[i]) continue;
            if (result.diags[i].severity != e.severity) continue;
            if (result.diags[i].message.find(e.contains) == std::string::npos) continue;
            used[i] = true;
            found = true;
            break;
        }
        if (!found) {
            reportMismatch(c, result);
            return;
        }
    }
    std::string what = "无诊断";
    if (!result.diags.empty()) {
        what = std::string(severityName(result.diags[0].severity)) + "：" +
               result.diags[0].message;
    }
    std::printf("  PASS %-22s %s\n", c.name, what.c_str());
}

void checkGroupingAudit() {
    // §5.1 说"两个类型以上进组、一个类型平铺"。表是从 §9.2 / §B1 逐条抄的，
    // 这两者目前**不完全一致**。这里把已知的偏差钉死：改表就得改这一行，
    // 于是"我顺手调整了分组"这件事不可能悄悄发生。
    const std::vector<std::string> known = {
        "from", "to",                                 // place.* 但只有 line 有
        "font", "lineHeight", "align",                // type.* 但只有 text 有
        "valign", "lines"                             //   （§5.1 自己说明了 type.* 是例外）
    };

    const std::vector<std::string> got = auditGroupingRule();
    std::vector<std::string> names;
    for (const std::string& line : got) {
        const std::size_t cut = line.find("：");
        names.push_back(cut == std::string::npos ? line : line.substr(0, cut));
    }
    std::sort(names.begin(), names.end());
    std::vector<std::string> want = known;
    std::sort(want.begin(), want.end());

    ++gCases;
    if (names == want) {
        std::printf("  PASS %-22s %d 处已知偏差（与预期一致）\n", "§5.1 分组审计",
                    static_cast<int>(names.size()));
        return;
    }
    ++gFailures;
    std::printf("  FAIL %-22s 偏差集合变了：期望 %d 个，实际 %d 个\n", "§5.1 分组审计",
                static_cast<int>(want.size()), static_cast<int>(names.size()));
    for (const std::string& line : got) std::printf("        %s\n", line.c_str());
}

void checkRealScene() {
    // 真实样例场景：能解析、能链接、0 错误 0 未实现。
    // 跑自检时的工作目录不一定是项目根，找不到就跳过（不当作失败）。
    // 路径必须跟着场景目录走：场景搬到 scenes\ 之后这里还留着 scenes\v1\，结果这条
    // 一直在 SKIP —— 自检数字少一个却没人发现。改名/搬目录时要连这里一起改。
    const std::string path = "scenes\\hello.mfscene";
    std::string source;
    std::string err;
    if (!loadSceneSource(path, source, err)) {
        std::printf("  SKIP %-22s 找不到 %s\n", "hello.mfscene", path.c_str());
        return;
    }
    ++gCases;
    Scene scene;
    ParseError perr;
    if (!parseScene(source, scene, perr)) {
        ++gFailures;
        std::printf("  FAIL %-22s 解析失败：%d:%d %s\n", "hello.mfscene", perr.line, perr.col,
                    perr.message.c_str());
        return;
    }
    LinkResult result;
    const bool ok = linkScene(scene, result);
    if (!ok || result.stats.notes != 0) {
        ++gFailures;
        std::printf("  FAIL %-22s 错误 %d、未实现 %d（都应该是 0）\n", "hello.mfscene",
                    result.stats.errors, result.stats.notes);
        for (const Diagnostic& d : result.diags) {
            std::printf("        [%s] %d:%d %s\n", severityName(d.severity), d.line, d.col,
                        d.message.c_str());
        }
        return;
    }
    std::printf("  PASS %-22s %d 节点 / %d 属性，0 错误\n", "hello.mfscene", result.stats.nodes,
                result.stats.attrs);
}

void checkParseRejects() {
    struct Bad {
        const char* name;
        const char* source;
        const char* contains;
    };
    const Bad bad[] = {
        {"语法: 缺 {}", "rect a\n", "后面要跟 {"},
        {"语法: .5", "rect a { .paint.width = .5 }\n", "小数点开头"},
        {"语法: 小写 e", "rect a { .paint.width = 1e-6 }\n", "大写 E"},
        {"语法: 单键表", "rect a { .stack.alpha = { @0 1; } }\n", "只有一个关键帧"},
        {"语法: 空表", "rect a { .stack.alpha = { } }\n", "空帧表"},
        {"语法: 重复属性", "rect a { .stack.z = 0 .stack.z = 1 }\n", "定义了两次"},
        {"语法: global 俩", "global { } global { }\n", "只能有一个"},
        {"语法: 比较连写", "rect a { .stack.alpha = 1 < 2 < 3 }\n", "比较不能连写"},
        {"语法: 向量三参", "rect a { .place.at = (1, 2, 3) }\n", "只有两个分量"},
    };
    for (const Bad& b : bad) {
        ++gCases;
        Scene scene;
        ParseError perr;
        if (parseScene(b.source, scene, perr)) {
            ++gFailures;
            std::printf("  FAIL %-22s 本该报错却通过了\n", b.name);
            continue;
        }
        if (perr.message.find(b.contains) == std::string::npos) {
            ++gFailures;
            std::printf("  FAIL %-22s 报错了但文案不对：%s\n", b.name, perr.message.c_str());
            continue;
        }
        std::printf("  PASS %-22s %d:%d\n", b.name, perr.line, perr.col);
    }
}

// ---------------------------------------------------------------------------
// 求值 / 帧表：测试也走**真解析器**（把表达式塞进一个最小场景的属性里），
// 不手搭 AST —— 手搭的 AST 测不到"解析出来的树长什么样"这一层。
// ---------------------------------------------------------------------------
bool prepareEval(const char* expr, Scene& holder, const Expr*& out, std::string& error) {
    const std::string src = std::string("rect __probe { .attr = ") + expr + " }\n";
    ParseError perr;
    if (!parseScene(src, holder, perr)) {
        error = std::to_string(perr.line) + ":" + std::to_string(perr.col) + " " + perr.message;
        return false;
    }
    if (holder.nodes.empty() || holder.nodes[0]->attrs.empty()) {
        error = "没解析出属性";
        return false;
    }
    const ValueSource& v = holder.nodes[0]->attrs[0].value;
    if (v.kind != ValueSource::Kind::Expr) {
        error = "不是一个表达式";
        return false;
    }
    out = v.expr.get();
    return true;
}

// 返回 true = **解析成功**；求值有没有问题看 rep —— 类型错误也是一种合法结果，
// 测试要看的正是它（把"求值返回 false"当成"解析失败"会让一半错误用例永远测不到）。
bool evalSource(const char* expr, double t, Value& out, EvalReport& rep, std::string& parseError) {
    Scene holder;
    const Expr* e = nullptr;
    if (!prepareEval(expr, holder, e, parseError)) return false;
    EvalContext ctx;
    ctx.t = t;
    ctx.frame = 10;  // 固定下来，`frame + fps` 这类才有确定答案
    ctx.fps = 30.0;
    evalExpr(*e, ctx, out, rep);
    return true;
}

void checkEvalNumber(const char* name, const char* expr, double t, double want, double tol) {
    ++gCases;
    EvalReport rep;
    Value v;
    std::string error;
    if (!evalSource(expr, t, v, rep, error)) {
        ++gFailures;
        std::printf("  FAIL %-24s %s（解析或求值失败）\n", name, error.c_str());
        return;
    }
    if (!v.isNumber() || !rep.empty()) {
        ++gFailures;
        std::printf("  FAIL %-24s 得到 %s，%d 条问题\n", name, valueKindName(v.kind),
                    static_cast<int>(rep.issues.size()));
        for (const EvalIssue& it : rep.issues) std::printf("        %s\n", it.message.c_str());
        return;
    }
    if (std::fabs(v.number - want) > tol) {
        ++gFailures;
        std::printf("  FAIL %-24s 期望 %.12g，得到 %.17g\n", name, want, v.number);
        return;
    }
    std::printf("  PASS %-24s %-28s = %.6g\n", name, expr, v.number);
}

void checkEvalIssues(const char* name, const char* expr, double t, int wantFatal, int wantDomain,
                     const char* contains) {
    ++gCases;
    EvalReport rep;
    Value v;
    std::string error;
    if (!evalSource(expr, t, v, rep, error)) {
        ++gFailures;
        std::printf("  FAIL %-24s 解析失败：%s\n", name, error.c_str());
        return;
    }
    bool hit = false;
    for (const EvalIssue& it : rep.issues) {
        if (it.message.find(contains) != std::string::npos) hit = true;
    }
    if (rep.fatalCount() != wantFatal || rep.domainCount() != wantDomain || !hit) {
        ++gFailures;
        std::printf("  FAIL %-24s 期望 fatal=%d/domain=%d/含「%s」，实际 fatal=%d/domain=%d\n", name,
                    wantFatal, wantDomain, contains, rep.fatalCount(), rep.domainCount());
        for (const EvalIssue& it : rep.issues) std::printf("        %s\n", it.message.c_str());
        return;
    }
    std::printf("  PASS %-24s %-28s → %s\n", name, expr,
                rep.issues.empty() ? "无问题" : rep.issues[0].message.c_str());
}

void checkEvalBool(const char* name, const char* expr, double t, bool want) {
    ++gCases;
    EvalReport rep;
    Value v;
    std::string error;
    if (!evalSource(expr, t, v, rep, error) || !v.isBool() || !rep.empty()) {
        ++gFailures;
        std::printf("  FAIL %-24s 没得到布尔\n", name);
        return;
    }
    if (v.boolean != want) {
        ++gFailures;
        std::printf("  FAIL %-24s 期望 %s\n", name, want ? "true" : "false");
        return;
    }
    std::printf("  PASS %-24s %-28s = %s\n", name, expr, v.boolean ? "true" : "false");
}

void checkEvalVector(const char* name, const char* expr, double t, double x, double y) {
    ++gCases;
    EvalReport rep;
    Value v;
    std::string error;
    if (!evalSource(expr, t, v, rep, error) || !v.isVector() || !rep.empty()) {
        ++gFailures;
        std::printf("  FAIL %-24s 没得到向量\n", name);
        return;
    }
    if (std::fabs(v.vec.x - x) > 1e-12 || std::fabs(v.vec.y - y) > 1e-12) {
        ++gFailures;
        std::printf("  FAIL %-24s 期望 (%g, %g)，得到 (%g, %g)\n", name, x, y, v.vec.x, v.vec.y);
        return;
    }
    std::printf("  PASS %-24s %-28s = (%g, %g)\n", name, expr, v.vec.x, v.vec.y);
}

void checkEvalColor(const char* name, const char* expr, double t, double r, double g, double b,
                    double a) {
    ++gCases;
    EvalReport rep;
    Value v;
    std::string error;
    if (!evalSource(expr, t, v, rep, error) || !v.isColor() || !rep.empty()) {
        ++gFailures;
        std::printf("  FAIL %-24s 没得到颜色\n", name);
        return;
    }
    const double tol = 1e-9;
    if (std::fabs(v.color.r - r) > tol || std::fabs(v.color.g - g) > tol ||
        std::fabs(v.color.b - b) > tol || std::fabs(v.color.a - a) > tol) {
        ++gFailures;
        std::printf("  FAIL %-24s 期望 (%.4f %.4f %.4f %.4f)，得到 (%.4f %.4f %.4f %.4f)\n", name, r,
                    g, b, a, v.color.r, v.color.g, v.color.b, v.color.a);
        return;
    }
    std::printf("  PASS %-24s %-28s = (%.4f %.4f %.4f %.4f)\n", name, expr, v.color.r, v.color.g,
                v.color.b, v.color.a);
}

bool buildTableFromSource(const std::string& tableSource, FrameTable& out, EvalReport& rep,
                          std::string& error) {
    Scene holder;
    ParseError perr;
    const std::string src = "rect __probe { .attr = " + tableSource + " }\n";
    if (!parseScene(src, holder, perr)) {
        error = perr.message;
        return false;
    }
    if (holder.nodes.empty() || holder.nodes[0]->attrs.empty()) {
        error = "空";
        return false;
    }
    const ValueSource& v = holder.nodes[0]->attrs[0].value;
    if (v.kind != ValueSource::Kind::Table) {
        error = "不是帧表";
        return false;
    }
    return buildFrameTable(v, out, rep);
}

void checkSample(const char* name, const char* tableSrc, double t, double want) {
    ++gCases;
    FrameTable table;
    EvalReport rep;
    std::string error;
    if (!buildTableFromSource(tableSrc, table, rep, error) || !rep.empty()) {
        ++gFailures;
        std::printf("  FAIL %-24s 折叠失败：%s\n", name,
                    rep.issues.empty() ? error.c_str() : rep.issues[0].message.c_str());
        return;
    }
    const Value v = sampleTable(table, t);
    if (!v.isNumber() || std::fabs(v.number - want) > 1e-12) {
        ++gFailures;
        std::printf("  FAIL %-24s t=%g 期望 %g，得到 %s %.6g\n", name, t, want,
                    valueKindName(v.kind), v.number);
        return;
    }
    std::printf("  PASS %-24s %-26s t=%-5g = %.6g\n", name, tableSrc, t, v.number);
}

void checkSampleEnum(const char* name, const char* tableSrc, double t, const char* want) {
    ++gCases;
    FrameTable table;
    EvalReport rep;
    std::string error;
    if (!buildTableFromSource(tableSrc, table, rep, error) || !rep.empty()) {
        ++gFailures;
        std::printf("  FAIL %-24s 折叠失败\n", name);
        return;
    }
    const Value v = sampleTable(table, t);
    if (!v.isEnum() || v.text != want) {
        ++gFailures;
        std::printf("  FAIL %-24s t=%g 期望枚举 %s，得到 %s「%s」\n", name, t, want,
                    valueKindName(v.kind), v.text.c_str());
        return;
    }
    std::printf("  PASS %-24s %-26s t=%-5g = %s\n", name, tableSrc, t, v.text.c_str());
}

void checkTableRejects(const char* name, const char* tableSrc, const char* contains) {    ++gCases;
    FrameTable table;
    EvalReport rep;
    std::string error;
    buildTableFromSource(tableSrc, table, rep, error);
    for (const EvalIssue& it : rep.issues) {
        if (it.message.find(contains) != std::string::npos) {
            std::printf("  PASS %-24s %-26s → %s\n", name, tableSrc, it.message.c_str());
            return;
        }
    }
    ++gFailures;
    std::printf("  FAIL %-24s 期望报「%s」，实际 %d 条问题\n", name, contains,
                static_cast<int>(rep.issues.size()));
    for (const EvalIssue& it : rep.issues) std::printf("        %s\n", it.message.c_str());
}

// ---------------------------------------------------------------------------
// 求值层（§2 / §10）：场景 + 时间 → 指令表
// ---------------------------------------------------------------------------
HostStyle testHost() {
    HostStyle host;
    host.roles.bg = Color::rgb(0x000000);
    host.roles.bgAlt = Color::rgb(0x111111);
    host.roles.fg = Color::rgb(0xFFFFFF);
    host.roles.fgDim = Color::rgb(0x888888);
    host.roles.accent = Color::rgb(0xFF0000);
    host.roles.accent2 = Color::rgb(0x00FF00);
    host.fonts.body = "Segoe UI";
    host.fonts.mono = "Consolas";
    return host;
}

// 假度量：每个**字节** 0.6em。测试只用 ASCII，所以字节数 = 字数，够确定性。
// 真出图时宿主给的是 DWrite 实测宽度。
struct FakeMetrics final : TextMetrics {
    float width(std::string_view utf8, float sizePx, std::string_view) override {
        return static_cast<float>(utf8.size()) * sizePx * 0.6f;
    }
};

bool evalSceneSource(const char* src, double t, std::vector<Cmd>& cmds, std::string& error) {
    Scene scene;
    ParseError perr;
    if (!parseScene(src, scene, perr)) {
        error = std::to_string(perr.line) + ":" + std::to_string(perr.col) + " " + perr.message;
        return false;
    }
    LinkResult link;
    if (!linkScene(scene, link)) {
        error = "链接失败";
        return false;
    }
    PreparedScene prepared;
    EvalReport prepRep;
    prepareScene(scene, prepared, prepRep);
    DrawList list;
    EvalReport rep;
    const long long frame = static_cast<long long>(std::llround(t * 60.0));
    FakeMetrics metrics;
    evaluateFrame(prepared, testHost(), &metrics, t, frame, 60.0, list, rep);
    cmds.assign(list.cmds().begin(), list.cmds().end());
    for (const EvalIssue& it : rep.issues) {
        if (it.fatal) {
            error = it.message;
            return false;
        }
    }
    return true;
}

bool near(double a, double b, double tol = 1e-4) { return std::fabs(a - b) <= tol; }

void checkPoint(const char* name, const Cmd& c, float lx, float ly, double wx, double wy) {
    ++gCases;
    const ::mf::Vec2 p = c.xform.apply(::mf::Vec2{lx, ly});
    if (!near(p.x, wx) || !near(p.y, wy)) {
        ++gFailures;
        std::printf("  FAIL %-24s 局部(%g,%g) 期望 (%.3f, %.3f)，得到 (%.3f, %.3f)\n", name, lx, ly,
                    wx, wy, p.x, p.y);
        return;
    }
    std::printf("  PASS %-24s 局部(%g,%g) → (%.1f, %.1f)\n", name, lx, ly, p.x, p.y);
}

void checkSceneEvalSection() {
    std::printf("\n== v1 求值层（global / group / rect）==\n");

    // 1) 单个 rect：盒子画在局部 (0,0)-(w,h)，默认 pivot = 盒子中心
    {
        const char* src =
            "rect a {\n .place.at = (100, 50)\n .place.size = (20, 10)\n .paint.color = accent\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.0, cmds, err) || cmds.size() != 1) {
            ++gFailures;
            std::printf("  FAIL %-24s 期望 1 条指令，得到 %d（%s）\n", "单 rect",
                        static_cast<int>(cmds.size()), err.c_str());
        } else {
            checkPoint("单 rect 左上", cmds[0], 0, 0, 90, 45);
            checkPoint("单 rect 右下", cmds[0], 20, 10, 110, 55);
        }
    }

    // 2) group 的平移叠加（local * parent；组的 pivot 默认 (0,0)）
    {
        const char* src =
            "group g {\n .place.at = (10, 20)\n rect a {\n  .place.at = (5, 5)\n"
            "  .place.size = (2, 2)\n  .paint.color = accent\n }\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.0, cmds, err) || cmds.size() != 1) {
            ++gFailures;
            std::printf("  FAIL %-24s 期望 1 条指令（%s）\n", "组内矩形", err.c_str());
        } else {
            checkPoint("组内矩形原点", cmds[0], 0, 0, 14, 24);  // 子 rect 的 pivot 默认盒心 (1,1) → at-(1,1)=(4,4)，组再加 (10,20)
        }
    }

    // 2b) 非均匀 scale 必须先缩放、再旋转（§10）。R*S 会把 100x100 的矩形
    //     剪切成菱形：x 轴 (1.414,0.707)、y 轴 (-1.414,0.707)；S*R 才是
    //     x 轴 (1.414,1.414)、y 轴 (-0.707,0.707)。
    {
        const char* src =
            "rect a {\n .place.at = (150, 150)\n .place.size = (100, 100)\n"
            " .place.pivot = (50, 50)\n .place.rot = 0.7853981634\n"
            " .place.scale = (2, 1)\n .paint.color = accent\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.0, cmds, err) || cmds.size() != 1) {
            ++gFailures;
            std::printf("  FAIL %-24s（%s）\n", "scale→rotate", err.c_str());
        } else {
            const Mat3x2& m = cmds[0].xform;
            const ::mf::Vec2 pivot = m.apply(::mf::Vec2{50, 50});
            if (!near(m.m11, 1.41421356, 1e-3) || !near(m.m12, 1.41421356, 1e-3) ||
                !near(m.m21, -0.70710678, 1e-3) || !near(m.m22, 0.70710678, 1e-3) ||
                !near(pivot.x, 150, 1e-3) || !near(pivot.y, 150, 1e-3)) {
                ++gFailures;
                std::printf("  FAIL %-24s 矩阵 (%.3f,%.3f; %.3f,%.3f)，pivot→(%.1f,%.1f)\n",
                            "scale→rotate", m.m11, m.m12, m.m21, m.m22, pivot.x, pivot.y);
            } else {
                std::printf("  PASS %-24s 先缩放再旋转，pivot 仍落在 at\n", "scale→rotate");
            }
        }
    }

    // 3) alpha 表插值 + 沿树相乘
    {
        const char* src =
            "group g {\n .stack.alpha = 0.5\n"
            " rect a {\n  .place.size = (10, 10)\n  .paint.color = accent\n"
            "  .stack.alpha = { @0 0; @1 1; }\n }\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.5, cmds, err) || cmds.size() != 1) {
            ++gFailures;
            std::printf("  FAIL %-24s（%s）\n", "alpha 相乘", err.c_str());
        } else if (!near(cmds[0].fill.a, 0.25, 1e-3)) {
            ++gFailures;
            std::printf("  FAIL %-24s 期望 0.5*0.5=0.25，得到 %.4f\n", "alpha 相乘", cmds[0].fill.a);
        } else {
            std::printf("  PASS %-24s 组 0.5 × 节点 0.5（t=0.5）= %.3f\n", "alpha 相乘",
                        cmds[0].fill.a);
        }
    }

    // 4) visible = off 连子树一起不画
    {
        const char* src =
            "group g {\n .stack.visible = off\n rect a {\n  .place.size = (10, 10)\n"
            "  .paint.color = accent\n }\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        const bool ok = evalSceneSource(src, 0.0, cmds, err);
        if (!ok || !cmds.empty()) {
            ++gFailures;
            std::printf("  FAIL %-24s 期望 0 条指令，得到 %d\n", "visible off",
                        static_cast<int>(cmds.size()));
        } else {
            std::printf("  PASS %-24s 子树整棵跳过\n", "visible off");
        }
    }

    // 5) z 排序：先声明 z=5 的，再声明 z=1 的 —— 画出来 z=1 在前
    {
        const char* src =
            "rect high {\n .place.size = (10, 10)\n .paint.color = accent\n .stack.z = 5\n}\n"
            "rect low {\n .place.size = (10, 10)\n .paint.color = accent2\n .stack.z = 1\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.0, cmds, err) || cmds.size() != 2) {
            ++gFailures;
            std::printf("  FAIL %-24s（%s）\n", "z 排序", err.c_str());
        } else if (!(cmds[0].fill.g > cmds[0].fill.r)) {  // accent2 是绿，accent 是红
            ++gFailures;
            std::printf("  FAIL %-24s 第一条应该是 z=1（绿），实际 r=%.2f g=%.2f\n", "z 排序",
                        cmds[0].fill.r, cmds[0].fill.g);
        } else {
            std::printf("  PASS %-24s z=1 的绿先画、z=5 的红后画\n", "z 排序");
        }
    }

    // 6) layer 排序：front 先声明，也要压在 back 上面
    {
        const char* src =
            "rect f {\n .place.size = (10, 10)\n .paint.color = accent\n .stack.layer = front\n}\n"
            "rect b {\n .place.size = (10, 10)\n .paint.color = accent2\n .stack.layer = back\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.0, cmds, err) || cmds.size() != 2) {
            ++gFailures;
            std::printf("  FAIL %-24s（%s）\n", "layer 排序", err.c_str());
        } else if (!(cmds[0].fill.g > cmds[0].fill.r)) {
            ++gFailures;
            std::printf("  FAIL %-24s 第一条应该是 back（绿）\n", "layer 排序");
        } else {
            std::printf("  PASS %-24s back 先画、front 后画\n", "layer 排序");
        }
    }

    // 7) 同 layer 同 z：按先序声明
    {
        const char* src =
            "rect one {\n .place.size = (10, 10)\n .paint.color = accent\n}\n"
            "rect two {\n .place.size = (10, 10)\n .paint.color = accent2\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.0, cmds, err) || cmds.size() != 2) {
            ++gFailures;
            std::printf("  FAIL %-24s（%s）\n", "同 z 先序", err.c_str());
        } else if (!(cmds[0].fill.r > cmds[0].fill.g)) {
            ++gFailures;
            std::printf("  FAIL %-24s 第一条应该是先声明的红\n", "同 z 先序");
        } else {
            std::printf("  PASS %-24s 按先序声明\n", "同 z 先序");
        }
    }

    // 8) ellipse：盒心 pivot，box 就是 size；fill + stroke 一条指令
    {
        const char* src =
            "ellipse e {\n .place.at = (100, 100)\n .place.size = (40, 20)\n"
            " .paint.color = accent\n .paint.stroke = fg\n .paint.width = 3\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.0, cmds, err) || cmds.size() != 1) {
            ++gFailures;
            std::printf("  FAIL %-24s（%s）\n", "ellipse 指令", err.c_str());
        } else if (cmds[0].kind != CmdKind::Ellipse || !cmds[0].hasFill || !cmds[0].hasStroke ||
                   !near(cmds[0].box.w, 40) || !near(cmds[0].box.h, 20) ||
                   !near(cmds[0].strokeWidth, 3)) {
            ++gFailures;
            std::printf("  FAIL %-24s kind/fill/stroke/box 不对\n", "ellipse 指令");
        } else {
            std::printf("  PASS %-24s Ellipse 40x20，fill+stroke 宽 3\n", "ellipse 指令");
        }
        if (!cmds.empty()) checkPoint("ellipse 盒心", cmds[0], 20, 10, 100, 100);
    }

    // 9) line：墨是 paint.color（§A7），from/to 是局部坐标
    {
        const char* src =
            "line l {\n .place.at = (10, 10)\n .place.from = (0, 0)\n .place.to = (50, 0)\n"
            " .paint.color = accent\n .paint.width = 2\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.0, cmds, err) || cmds.size() != 1) {
            ++gFailures;
            std::printf("  FAIL %-24s（%s）\n", "line 指令", err.c_str());
        } else if (cmds[0].kind != CmdKind::Path || cmds[0].hasFill || !cmds[0].hasStroke ||
                   cmds[0].points.size() != 2 || !near(cmds[0].points[1].x, 50) ||
                   !near(cmds[0].strokeWidth, 2)) {
            ++gFailures;
            std::printf("  FAIL %-24s kind/端点/width 不对\n", "line 指令");
        } else {
            // line 走的是和 path 同一条管线（于是 progress / dash / arrow 免费）
            std::printf("  PASS %-24s 两点 Path (0,0)→(50,0)，宽 2，没有 fill\n", "line 指令");
        }
        if (!cmds.empty()) checkPoint("line 起点", cmds[0], 0, 0, 10, 10);
    }

    // 10) line 没有 paint.color = 没有墨（§A7），是硬错误
    {
        const char* src = "line l {\n .place.from = (0, 0)\n .place.to = (10, 0)\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (evalSceneSource(src, 0.0, cmds, err)) {
            ++gFailures;
            std::printf("  FAIL %-24s 本该报错却通过了\n", "line 无墨");
        } else {
            std::printf("  PASS %-24s %s\n", "line 无墨", err.c_str());
        }
    }

    // 11) text：给了盒子就只做对齐与裁切；行距 = 字号 × lineHeight（§B2·3）
    {
        const char* src =
            "text t {\n .place.at = (100, 50)\n .place.size = (200, 60)\n"
            " .type.fontSize = 20\n .type.lineHeight = 1.5\n .type.align = center\n"
            " .type.valign = middle\n .text = \"hi\"\n .paint.color = fg\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.0, cmds, err) || cmds.size() != 1) {
            ++gFailures;
            std::printf("  FAIL %-24s（%s）\n", "text 有盒子", err.c_str());
        } else if (cmds[0].kind != CmdKind::Text || !cmds[0].noWrap ||
                   !near(cmds[0].lineHeight, 1.5) || cmds[0].align != 1 || cmds[0].valign != 1 ||
                   !near(cmds[0].box.w, 200) || !near(cmds[0].box.h, 60)) {
            ++gFailures;
            std::printf("  FAIL %-24s kind/noWrap/lineHeight/align/box 不对\n", "text 有盒子");
        } else {
            std::printf("  PASS %-24s Text 200x60，居中对齐，行距 1.5em，不折行\n", "text 有盒子");
        }
    }

    // 12) text：省略 size = 内容块（宽 = 最宽行；高 = 行数 × 行距）
    {
        const char* src =
            "text t {\n .type.fontSize = 10\n .type.lineHeight = 2\n"
            " .text = \"ab\\nwxyz\"\n .paint.color = fg\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.0, cmds, err) || cmds.size() != 1) {
            ++gFailures;
            std::printf("  FAIL %-24s（%s）\n", "text 自动尺寸", err.c_str());
        } else if (!near(cmds[0].box.w, 4 * 10 * 0.6, 1e-2) || !near(cmds[0].box.h, 40, 1e-2)) {
            ++gFailures;
            std::printf("  FAIL %-24s 期望宽 24、高 40，得到 %.2fx%.2f\n", "text 自动尺寸",
                        cmds[0].box.w, cmds[0].box.h);
        } else {
            std::printf("  PASS %-24s 宽=最宽行 24、高=2×20=40\n", "text 自动尺寸");
        }
    }

    // 13) text：type.lines 只画前 N 行，但块高仍按全部行算（§B2·8）。
    //     实现上文字串仍是全文 + 一个"只留前 N 行"的局部裁剪矩形；
    //     不能把串截短，否则 valign=middle/bottom 会把剩下的行重新居中/贴底。
    {
        const char* src =
            "text t {\n .type.fontSize = 10\n .type.lines = 1\n"
            " .text = \"a\\nb\\nc\"\n .paint.color = fg\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.0, cmds, err) || cmds.size() != 1) {
            ++gFailures;
            std::printf("  FAIL %-24s（%s）\n", "text lines", err.c_str());
        } else if (cmds[0].text != "a\nb\nc" || !near(cmds[0].box.h, 3 * 10 * 1.4, 1e-2) ||
                   !cmds[0].hasTextClip || !near(cmds[0].textClip.y, 0, 1e-3) ||
                   !near(cmds[0].textClip.h, 14, 1e-3)) {
            ++gFailures;
            std::printf("  FAIL %-24s 文本「%s」高 %.2f clip=(%.1f,%.1f) %d\n", "text lines",
                        cmds[0].text.c_str(), cmds[0].box.h, cmds[0].textClip.y,
                        cmds[0].textClip.h, cmds[0].hasTextClip ? 1 : 0);
        } else {
            std::printf("  PASS %-24s 全文 + 只留前 1 行，块高按 3 行算\n", "text lines");
        }
    }

    // 13b) §B2·8 的关键推论：valign=bottom 时 `lines` 不能让可见行往下跳。
    //     块高 100、全文 3×14=42，块顶 = 100-42=58；只画 1 行时裁剪区仍是 58..72。
    {
        const char* src =
            "text t {\n .place.size = (100, 100)\n .type.fontSize = 10\n .type.lines = 1\n"
            " .type.valign = bottom\n .text = \"a\\nb\\nc\"\n .paint.color = fg\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.0, cmds, err) || cmds.size() != 1) {
            ++gFailures;
            std::printf("  FAIL %-24s（%s）\n", "text lines + valign", err.c_str());
        } else if (!cmds[0].hasTextClip || !near(cmds[0].textClip.y, 58, 1e-2) ||
                   !near(cmds[0].textClip.h, 14, 1e-2) || cmds[0].valign != 2) {
            ++gFailures;
            std::printf("  FAIL %-24s clip=(%.2f, %.2f) valign=%d\n", "text lines + valign",
                        cmds[0].textClip.y, cmds[0].textClip.h, cmds[0].valign);
        } else {
            std::printf("  PASS %-24s 可见行留在块顶（58..72），没有贴到盒底\n",
                        "text lines + valign");
        }
    }

    // 13c) 闭合 path 的 progress 必须走"最后一圈回来"那一段（pathLength 算的就是它）。
    //      正方形周长 400，progress=0.9 → 走完 3 条边（300）再沿左边向上 60，末端 y=40；
    //      以前只走到 300（75%），progress 在 (0.75,1) 区间里都停在左下角。
    {
        const char* src =
            "path p {\n .closed = on\n"
            " .points = [ (0, 0), (100, 0), (100, 100), (0, 100) ]\n"
            " .paint.progress = 0.9\n .paint.stroke = fg\n .paint.width = 2\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.0, cmds, err) || cmds.size() != 1 ||
            cmds[0].points.size() < 2) {
            ++gFailures;
            std::printf("  FAIL %-24s（%s）\n", "闭合 path progress", err.c_str());
        } else {
            const ::mf::Vec2 end = cmds[0].points.back();
            if (!near(end.x, 0, 1e-3) || !near(end.y, 40, 1e-3) || cmds[0].closed) {
                ++gFailures;
                std::printf("  FAIL %-24s 末端期望 (0,40)，得到 (%.3f,%.3f)，closed=%d\n",
                            "闭合 path progress", end.x, end.y, cmds[0].closed ? 1 : 0);
            } else {
                std::printf("  PASS %-24s 周长 400 走 90%% 沿左边走到 y=40\n", "闭合 path progress");
            }
        }
    }

    // 13d) 带 fill 的 path 写 dash：填充不受虚线影响，必须单独画整块（§A4）。
    //      以前虚线分支把 fill 一起丢掉，整块 path 直接消失。
    {
        const char* src =
            "path p {\n .closed = on\n .points = [ (0, 0), (100, 0), (100, 100), (0, 100) ]\n"
            " .paint.color = accent\n .paint.stroke = fg\n .paint.width = 2\n"
            " .paint.dash = (10, 5)\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.0, cmds, err) || cmds.empty()) {
            ++gFailures;
            std::printf("  FAIL %-24s（%s）\n", "dash 不吞 fill", err.c_str());
        } else if (!cmds[0].hasFill || cmds[0].hasStroke ||
                   !near(cmds[0].fill.r, 1.0f, 1e-3)) {
            ++gFailures;
            std::printf("  FAIL %-24s 第一条应该是纯填充（fill=%d stroke=%d）\n", "dash 不吞 fill",
                        cmds[0].hasFill ? 1 : 0, cmds[0].hasStroke ? 1 : 0);
        } else {
            std::printf("  PASS %-24s 先画整块填充，再画 %d 段虚线描边\n", "dash 不吞 fill",
                        static_cast<int>(cmds.size()) - 1);
        }
    }

    // 13e) path 的裁剪载体：`.count + .point` 与 `.points` 必须走同一条建点规则。
    //      以前裁剪那条路只认 `.points`，count+point 的 path 静默不裁子节点。
    {
        const char* src =
            "path mask {\n .count = 4\n .point = (50 + 30*cos(u*tau), 50 + 30*sin(u*tau))\n"
            " .closed = on\n .paint.color = rgba(0, 0, 0, 0)\n .stack.clip = on\n"
            " rect child { .place.pivot = (0, 0) .place.size = (10, 10) .paint.color = accent }\n"
            "}\n";
        Scene scene;
        ParseError perr;
        LinkResult link;
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!parseScene(src, scene, perr) || !linkScene(scene, link)) {
            ++gFailures;
            std::printf("  FAIL %-24s 解析 / 链接失败\n", "clip 认 count+point");
        } else {
            PreparedScene prepared;
            EvalReport prepRep;
            prepareScene(scene, prepared, prepRep);
            DrawList list;
            EvalReport rep;
            FakeMetrics metrics;
            evaluateFrame(prepared, testHost(), &metrics, 0.0, 0, 60.0, list, rep);
            cmds.assign(list.cmds().begin(), list.cmds().end());
            bool childClipped = false;
            for (const Cmd& c : cmds) {
                if (c.kind == CmdKind::Rect && c.hasFill && c.fill.r > 0.9f) {
                    childClipped = !c.clipIds.empty();
                }
            }
            if (!childClipped) {
                ++gFailures;
                std::printf("  FAIL %-24s 子节点没有带裁剪 id\n", "clip 认 count+point");
            } else {
                std::printf("  PASS %-24s count+point 的 path 也建出了裁剪形状\n",
                            "clip 认 count+point");
            }
        }
    }

    // 14) format 模板（§B3）与 value 槽
    {
        const char* src =
            "text t {\n .type.fontSize = 10\n .format = \"{v:.1f}|{t:.2f}|{{x}}|{frame}\"\n"
            " .value = 2.5\n .paint.color = fg\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.5, cmds, err) || cmds.size() != 1) {
            ++gFailures;
            std::printf("  FAIL %-24s（%s）\n", "format 模板", err.c_str());
        } else if (cmds[0].text != "2.5|0.50|{x}|30") {
            ++gFailures;
            std::printf("  FAIL %-24s 得到「%s」\n", "format 模板", cmds[0].text.c_str());
        } else {
            std::printf("  PASS %-24s 「%s」\n", "format 模板", cmds[0].text.c_str());
        }
    }

    // 14b) 模板格式串只收 printf 简化版：`{t:n}` 这种以前会把 double 当指针
    //      交给 snprintf（实测直接 fastfail）。现在必须是可解释的错误，不是崩溃。
    {
        const char* bad =
            "text t {\n .place.size = (100, 20)\n .format = \"{t:n}\"\n .paint.color = fg\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (evalSceneSource(bad, 0.0, cmds, err)) {
            ++gFailures;
            std::printf("  FAIL %-24s 非法格式串本该报错\n", "模板格式白名单");
        } else if (err.find("格式") == std::string::npos) {
            ++gFailures;
            std::printf("  FAIL %-24s 报错文案没有提格式：%s\n", "模板格式白名单", err.c_str());
        } else {
            std::printf("  PASS %-24s %s\n", "模板格式白名单", err.c_str());
        }

        const char* good =
            "text t {\n .place.size = (100, 20)\n .format = \"{v:d}|{v:.1f}\"\n .value = 2.6\n"
            " .paint.color = fg\n}\n";
        ++gCases;
        if (!evalSceneSource(good, 0.0, cmds, err) || cmds.size() != 1 ||
            cmds[0].text != "3|2.6") {
            ++gFailures;
            std::printf("  FAIL %-24s 合法格式算错了（%s）\n", "模板格式白名单（合法）",
                        err.c_str());
        } else {
            std::printf("  PASS %-24s 「%s」\n", "模板格式白名单（合法）", cmds[0].text.c_str());
        }
    }

    // 14c) A3：width 负数报错；负数字号 / 零行距也不能把渲染后端拖垮。
    {
        const char* negWidth =
            "line l {\n .place.from = (0, 0)\n .place.to = (10, 0)\n .paint.color = fg\n"
            " .paint.width = -2\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (evalSceneSource(negWidth, 0.0, cmds, err)) {
            ++gFailures;
            std::printf("  FAIL %-24s 负线宽本该报错\n", "负线宽");
        } else if (err.find("负数") == std::string::npos) {
            ++gFailures;
            std::printf("  FAIL %-24s 报错文案不对：%s\n", "负线宽", err.c_str());
        } else {
            std::printf("  PASS %-24s %s\n", "负线宽", err.c_str());
        }

        const char* zeroFont =
            "text t {\n .place.size = (100, 20)\n .type.fontSize = 0\n .text = \"x\"\n"
            " .paint.color = fg\n}\n";
        ++gCases;
        if (evalSceneSource(zeroFont, 0.0, cmds, err)) {
            ++gFailures;
            std::printf("  FAIL %-24s 字号 0 本该报错\n", "字号 0");
        } else {
            std::printf("  PASS %-24s %s\n", "字号 0", err.c_str());
        }
    }

    // 15) path：折线 / 填充 / 平滑（§9.3 / §9.4）
    {
        const char* src =
            "path p {\n .points = [ (0, 0), (50, 20), (100, 0) ]\n"
            " .paint.stroke = accent\n .paint.width = 2\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.0, cmds, err) || cmds.size() != 1) {
            ++gFailures;
            std::printf("  FAIL %-24s（%s）\n", "path 折线", err.c_str());
        } else if (cmds[0].kind != CmdKind::Path || cmds[0].points.size() != 3 ||
                   cmds[0].closed || !cmds[0].hasStroke || cmds[0].hasFill) {
            ++gFailures;
            std::printf("  FAIL %-24s 点数 %d、closed %d\n", "path 折线",
                        static_cast<int>(cmds[0].points.size()), cmds[0].closed ? 1 : 0);
        } else {
            std::printf("  PASS %-24s Path 3 点、开放、只有描边\n", "path 折线");
        }
    }

    // 16) path：平滑会加密折线；闭合 + 填充
    {
        const char* src =
            "path p {\n .points = [ (0, 0), (80, 60), (160, 0) ]\n .closed = on\n .smooth = on\n"
            " .paint.color = accent\n .paint.stroke = fg\n .paint.width = 2\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.0, cmds, err) || cmds.size() != 1) {
            ++gFailures;
            std::printf("  FAIL %-24s（%s）\n", "path 平滑闭合", err.c_str());
        } else if (!cmds[0].closed || !cmds[0].hasFill || cmds[0].points.size() <= 3) {
            ++gFailures;
            std::printf("  FAIL %-24s 点数 %d（平滑后应该加密）\n", "path 平滑闭合",
                        static_cast<int>(cmds[0].points.size()));
        } else {
            std::printf("  PASS %-24s 平滑加密到 %d 点、闭合并填充\n", "path 平滑闭合",
                        static_cast<int>(cmds[0].points.size()));
        }
    }

    // 17) path：progress 按弧长裁剪（50% 就停在半路）
    {
        const char* src =
            "path p {\n .points = [ (0, 0), (100, 0) ]\n .paint.progress = 0.5\n"
            " .paint.stroke = accent\n .paint.width = 2\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.0, cmds, err) || cmds.size() != 1 ||
            cmds[0].points.size() != 2) {
            ++gFailures;
            std::printf("  FAIL %-24s（%s）\n", "path progress", err.c_str());
        } else if (!near(cmds[0].points[1].x, 50, 1e-3)) {
            ++gFailures;
            std::printf("  FAIL %-24s 末端期望 50，得到 %.3f\n", "path progress",
                        cmds[0].points[1].x);
        } else {
            std::printf("  PASS %-24s 100 长的线走一半停在 50\n", "path progress");
        }
    }

    // 18) path：虚线沿弧长拆段（10 段长 + 10 间隔，100 长 → 5 段）
    {
        const char* src =
            "path p {\n .points = [ (0, 0), (100, 0) ]\n .paint.dash = (10, 10)\n"
            " .paint.stroke = accent\n .paint.width = 2\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.0, cmds, err)) {
            ++gFailures;
            std::printf("  FAIL %-24s（%s）\n", "path 虚线", err.c_str());
        } else if (cmds.size() != 5) {
            ++gFailures;
            std::printf("  FAIL %-24s 期望 5 段，得到 %d\n", "path 虚线",
                        static_cast<int>(cmds.size()));
        } else {
            std::printf("  PASS %-24s 100 长拆成 5 段 10+10\n", "path 虚线");
        }
    }

    // 18b) rect / ellipse 的虚线（§9.2 / A4）：实线仍走原生形状，虚线把轮廓
    //      变成折线沿弧长拆段。填充必须先单独画一整块，不能被虚线吞掉。
    {
        const char* src =
            "rect a {\n .place.size = (100, 100)\n .paint.color = accent\n"
            " .paint.stroke = fg\n .paint.width = 2\n .paint.dash = (10, 10)\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.0, cmds, err) || cmds.size() != 21) {
            ++gFailures;
            std::printf("  FAIL %-24s 期望 1 填充 + 20 段，得到 %d（%s）\n", "rect 虚线",
                        static_cast<int>(cmds.size()), err.c_str());
        } else if (cmds[0].kind != CmdKind::Rect || !cmds[0].hasFill || cmds[0].hasStroke ||
                   cmds[1].kind != CmdKind::Path || cmds[1].hasFill || !cmds[1].hasStroke ||
                   !near(cmds[1].points.front().x, 0, 1e-3) ||
                   !near(cmds[1].points.front().y, 0, 1e-3)) {
            ++gFailures;
            std::printf("  FAIL %-24s 第一条该是整块填充，第二条从左上角起\n", "rect 虚线");
        } else {
            std::printf("  PASS %-24s 1 条填充 + 20 段虚线，起点左上角\n", "rect 虚线");
        }

        const char* ell =
            "ellipse e {\n .place.size = (100, 50)\n .paint.stroke = fg\n"
            " .paint.width = 2\n .paint.dash = (10, 10)\n}\n";
        ++gCases;
        if (!evalSceneSource(ell, 0.0, cmds, err) || cmds.empty() ||
            cmds[0].kind != CmdKind::Path || !cmds[0].hasStroke || cmds[0].hasFill) {
            ++gFailures;
            std::printf("  FAIL %-24s（%s）\n", "ellipse 虚线", err.c_str());
        } else if (!near(cmds[0].points.front().x, 100, 1e-2) ||
                   !near(cmds[0].points.front().y, 25, 1e-2)) {
            ++gFailures;
            std::printf("  FAIL %-24s 起点期望最右点 (100,25)，得到 (%.2f,%.2f)\n",
                        "ellipse 虚线", cmds[0].points.front().x, cmds[0].points.front().y);
        } else {
            std::printf("  PASS %-24s 起点最右点，按顺时针拆段\n", "ellipse 虚线");
        }

        const char* join =
            "rect r {\n .place.size = (50, 50)\n .paint.stroke = fg\n .paint.width = 4\n"
            " .paint.join = round\n}\n";
        ++gCases;
        if (!evalSceneSource(join, 0.0, cmds, err) || cmds.size() != 1 ||
            cmds[0].kind != CmdKind::Rect || cmds[0].join != 1 || !cmds[0].hasStroke) {
            ++gFailures;
            std::printf("  FAIL %-24s（%s）\n", "rect join", err.c_str());
        } else {
            std::printf("  PASS %-24s 实线 join=round 传到指令里\n", "rect join");
        }
    }

    // 19) path：箭头是两条 V 线（§A5），闭合路径给箭头是错误
    {
        const char* src =
            "path p {\n .points = [ (0, 0), (100, 0) ]\n .paint.arrow = end\n"
            " .paint.stroke = accent\n .paint.width = 2\n .paint.arrowSize = 5\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.0, cmds, err)) {
            ++gFailures;
            std::printf("  FAIL %-24s（%s）\n", "path 箭头", err.c_str());
        } else if (cmds.size() != 3) {
            ++gFailures;
            std::printf("  FAIL %-24s 期望 1 条 path + 2 条 V 线，得到 %d 条\n", "path 箭头",
                        static_cast<int>(cmds.size()));
        } else {
            std::printf("  PASS %-24s 1 条 path + 2 条 V 线\n", "path 箭头");
        }

        const char* bad =
            "path p {\n .points = [ (0, 0), (100, 0), (50, 50) ]\n .closed = on\n"
            " .paint.arrow = end\n .paint.stroke = accent\n}\n";
        std::vector<Cmd> cmds2;
        std::string err2;
        ++gCases;
        if (evalSceneSource(bad, 0.0, cmds2, err2)) {
            ++gFailures;
            std::printf("  FAIL %-24s 闭合 path 给箭头本该报错\n", "闭合不给箭头");
        } else {
            std::printf("  PASS %-24s %s\n", "闭合不给箭头", err2.c_str());
        }
    }

    // 21) 渐变填充（§A2）：linear / radial / object 单位的笔映射
    {
        const char* src =
            "rect a {\n .place.size = (100, 50)\n .paint.color = accent\n .paint.color2 = bg\n"
            " .paint.gradient = linear\n .paint.gradientFrom = (0, 0)\n"
            " .paint.gradientTo = (1, 0)\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.0, cmds, err) || cmds.size() != 1 ||
            cmds[0].fillGradient != 1) {
            ++gFailures;
            std::printf("  FAIL %-24s fillGradient 不是 1（%s）\n", "linear 渐变", err.c_str());
        } else if (!near(cmds[0].p1.x, 1, 1e-6)) {
            ++gFailures;
            std::printf("  FAIL %-24s 终点不是 (1,0)\n", "linear 渐变");
        } else {
            std::printf("  PASS %-24s fillGradient=1，笔映射到盒子里\n", "linear 渐变");
        }
        if (!cmds.empty()) {
            const ::mf::Vec2 origin = cmds[0].brushXform.apply(::mf::Vec2{0, 0});
            const ::mf::Vec2 corner = cmds[0].brushXform.apply(::mf::Vec2{1, 1});
            ++gCases;
            if (!near(origin.x, 0) || !near(origin.y, 0) || !near(corner.x, 100) ||
                !near(corner.y, 50)) {
                ++gFailures;
                std::printf("  FAIL %-24s (0,0)→(%.1f,%.1f)、(1,1)→(%.1f,%.1f)\n", "渐变笔映射",
                            origin.x, origin.y, corner.x, corner.y);
            } else {
                std::printf("  PASS %-24s 单位空间 (0,0)-(1,1) → 盒子 100x50\n", "渐变笔映射");
            }
        }
    }

    // 22) radial + user 单位：笔映射是单位矩阵，几何直接用局部像素
    {
        const char* src =
            "ellipse e {\n .place.size = (80, 40)\n .paint.color = accent\n .paint.color2 = bg\n"
            " .paint.gradient = radial\n .paint.gradientCenter = (0.5, 0.5)\n"
            " .paint.gradientRadius = 0.5\n .paint.gradientUnits = user\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.0, cmds, err) || cmds.size() != 1 ||
            cmds[0].fillGradient != 2) {
            ++gFailures;
            std::printf("  FAIL %-24s fillGradient 不是 2（%s）\n", "radial + user", err.c_str());
        } else {
            const ::mf::Vec2 p = cmds[0].brushXform.apply(::mf::Vec2{1, 1});
            if (!near(p.x, 1) || !near(p.y, 1)) {
                ++gFailures;
                std::printf("  FAIL %-24s user 单位的笔映射应该是单位矩阵\n", "radial + user");
            } else {
                std::printf("  PASS %-24s fillGradient=2，user 单位不套盒子映射\n", "radial + user");
            }
        }
    }

    // 23) 描边永远是纯色：渐变只作用在 fill 上（§A2）
    {
        const char* src =
            "rect a {\n .place.size = (10, 10)\n .paint.color = accent\n .paint.color2 = bg\n"
            " .paint.gradient = linear\n .paint.gradientFrom = (0, 0)\n .paint.gradientTo = (1, 0)\n"
            " .paint.stroke = fg\n .paint.width = 2\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.0, cmds, err) || cmds.size() != 1) {
            ++gFailures;
            std::printf("  FAIL %-24s（%s）\n", "描边纯色", err.c_str());
        } else if (!cmds[0].hasStroke || cmds[0].stroke.a <= 0.0f) {
            ++gFailures;
            std::printf("  FAIL %-24s 描边丢了\n", "描边纯色");
        } else {
            std::printf("  PASS %-24s fill 走渐变、stroke 仍是纯色\n", "描边纯色");
        }
    }
    // 24) clip（§10）：只作用于子节点，形状与半径都带过去
    {
        const char* src =
            "rect win {\n .place.at = (100, 100)\n .place.size = (200, 100)\n .radius = 16\n"
            " .paint.stroke = fg\n .stack.clip = on\n"
            " rect kid {\n  .place.at = (0, 0)\n  .place.pivot = (0, 0)\n  .place.size = (400, 300)\n"
            "  .paint.color = accent\n }\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.0, cmds, err) || cmds.size() != 2) {
            ++gFailures;
            std::printf("  FAIL %-24s 期望 2 条指令（窗口自己 + 子节点），得到 %d（%s）\n", "clip 作用面",
                        static_cast<int>(cmds.size()), err.c_str());
        } else if (!cmds[0].clipIds.empty() || cmds[1].clipIds.size() != 1) {
            ++gFailures;
            std::printf("  FAIL %-24s 窗口自己不该被裁（%d），子节点该被裁（%d）\n", "clip 作用面",
                        static_cast<int>(cmds[0].clipIds.size()),
                        static_cast<int>(cmds[1].clipIds.size()));
        } else {
            std::printf("  PASS %-24s 载体自己不裁、子节点被裁\n", "clip 作用面");
        }
    }

    // 25) clip 的形状：圆角保住，区域进 DrawList::clips()
    {
        const char* src =
            "rect win {\n .place.at = (100, 100)\n .place.size = (200, 100)\n .radius = 16\n"
            " .place.pivot = (0, 0)\n .paint.stroke = fg\n .stack.clip = on\n"
            " rect kid {\n  .place.size = (10, 10)\n  .place.pivot = (0, 0)\n  .paint.color = accent\n }\n}\n";
        Scene scene;
        ParseError perr;
        ++gCases;
        if (!parseScene(src, scene, perr)) {
            ++gFailures;
            std::printf("  FAIL %-24s 解析失败\n", "clip 形状");
        } else {
            LinkResult link;
            linkScene(scene, link);
            PreparedScene prepared;
            EvalReport prepRep;
            prepareScene(scene, prepared, prepRep);
            DrawList list;
            EvalReport rep;
            FakeMetrics metrics;
            evaluateFrame(prepared, testHost(), &metrics, 0.0, 0, 60.0, list, rep);
            if (list.clips().size() != 1) {
                ++gFailures;
                std::printf("  FAIL %-24s clips() 有 %d 个\n", "clip 形状",
                            static_cast<int>(list.clips().size()));
            } else if (list.clips()[0].kind != ClipShape::Kind::Rect ||
                       !near(list.clips()[0].radius, 16, 1e-3) ||
                       !near(list.clips()[0].box.w, 200, 1e-3)) {
                ++gFailures;
                std::printf("  FAIL %-24s 形状不对（radius %.1f）\n", "clip 形状",
                            list.clips()[0].radius);
            } else {
                std::printf("  PASS %-24s Rect 200x100，圆角 16 保住了\n", "clip 形状");
            }
        }
    }
    // 26) stack.blur（附录 D·D2）：落在指令上，并让 PreparedScene 标出"要设备上下文后端"
    {
        const char* src =
            "rect a {\n .place.size = (40, 40)\n .paint.color = accent\n .stack.blur = 12\n}\n"
            "rect b {\n .place.size = (10, 10)\n .paint.color = fg\n}\n";
        Scene scene;
        ParseError perr;
        ++gCases;
        if (!parseScene(src, scene, perr)) {
            ++gFailures;
            std::printf("  FAIL %-24s 解析失败\n", "blur 落点");
        } else {
            LinkResult link;
            linkScene(scene, link);
            PreparedScene prepared;
            EvalReport prepRep;
            prepareScene(scene, prepared, prepRep);
            DrawList list;
            EvalReport rep;
            FakeMetrics metrics;
            evaluateFrame(prepared, testHost(), &metrics, 0.0, 0, 60.0, list, rep);
            if (!prepared.usesBlur) {
                ++gFailures;
                std::printf("  FAIL %-24s usesBlur 还是 false\n", "blur 落点");
            } else if (list.cmds().size() != 2 || !near(list.cmds()[0].blur, 12, 1e-4) ||
                       list.cmds()[1].blur != 0.0f) {
                ++gFailures;
                std::printf("  FAIL %-24s 第一条 blur=%.1f、第二条 blur=%.1f\n", "blur 落点",
                            list.cmds().empty() ? -1.0f : list.cmds()[0].blur,
                            list.cmds().size() < 2 ? -1.0f : list.cmds()[1].blur);
            } else {
                std::printf("  PASS %-24s 只有带属性的那条指令 blur=12，usesBlur=true\n", "blur 落点");
            }
        }
    }

    // 27) 没用 blur 的场景不该被推到设备上下文后端
    {
        const char* src = "rect a {\n .place.size = (10, 10)\n .paint.color = fg\n}\n";
        Scene scene;
        ParseError perr;
        ++gCases;
        if (!parseScene(src, scene, perr)) {
            ++gFailures;
            std::printf("  FAIL %-24s 解析失败\n", "blur 不误判");
        } else {
            PreparedScene prepared;
            EvalReport prepRep;
            prepareScene(scene, prepared, prepRep);
            ++gCases;
            if (prepared.usesBlur) {
                ++gFailures;
                std::printf("  FAIL %-24s 没用 blur 却标成 true\n", "blur 不误判");
            } else {
                std::printf("  PASS %-24s 没用 blur 就留在老后端\n", "blur 不误判");
            }
        }
    }
    // 28) 点函数（§9.3）：i 是序号、u = i/(count-1)，两者都只在 .point 的值里可见
    {
        const char* src =
            "path p {\n .count = 3\n .point = (i * 10, u * 100)\n .paint.stroke = fg\n"
            " .paint.width = 1\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.0, cmds, err) || cmds.size() != 1 ||
            cmds[0].points.size() != 3) {
            ++gFailures;
            std::printf("  FAIL %-24s 期望 3 个点（%s）\n", "点函数 i/u", err.c_str());
        } else {
            const ::mf::Vec2& p0 = cmds[0].points[0];
            const ::mf::Vec2& p1 = cmds[0].points[1];
            const ::mf::Vec2& p2 = cmds[0].points[2];
            if (!near(p0.x, 0) || !near(p0.y, 0) || !near(p1.x, 10) || !near(p1.y, 50) ||
                !near(p2.x, 20) || !near(p2.y, 100)) {
                ++gFailures;
                std::printf("  FAIL %-24s 得到 (%.0f,%.0f) (%.0f,%.0f) (%.0f,%.0f)\n", "点函数 i/u",
                            p0.x, p0.y, p1.x, p1.y, p2.x, p2.y);
            } else {
                std::printf("  PASS %-24s count=3 → (0,0) (10,50) (20,100)\n", "点函数 i/u");
            }
        }
    }

    // 29) count < 2 是错的（i/u 的作用域由链接层的"不认识的名字"兜住，见规则用例）
    {
        const char* badCount =
            "path p {\n .count = 1\n .point = (0, 0)\n .paint.stroke = fg\n}\n";
        std::vector<Cmd> cmds2;
        std::string err2;
        ++gCases;
        if (evalSceneSource(badCount, 0.0, cmds2, err2)) {
            ++gFailures;
            std::printf("  FAIL %-24s count=1 本该报错\n", "count 下限");
        } else {
            std::printf("  PASS %-24s %s\n", "count 下限", err2.c_str());
        }
    }
    // 30) 多段虚线（§13.10）：[10,6,2,6] 在 100 长的线上应该切出 8 段，第二段长 2
    {
        const char* src =
            "line l {\n .place.from = (0, 0)\n .place.to = (100, 0)\n .paint.color = fg\n"
            " .paint.width = 1\n .paint.dash = [ 10, 6, 2, 6 ]\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.0, cmds, err) || cmds.size() != 9) {
            ++gFailures;
            std::printf("  FAIL %-24s 期望 9 段，得到 %d（%s）\n", "多段虚线",
                        static_cast<int>(cmds.size()), err.c_str());
        } else if (!near(cmds[1].points[0].x, 16) || !near(cmds[1].points[1].x, 18)) {
            ++gFailures;
            std::printf("  FAIL %-24s 第二段期望 16→18，得到 %.0f→%.0f\n", "多段虚线",
                        cmds[1].points[0].x, cmds[1].points[1].x);
        } else {
            std::printf("  PASS %-24s [10,6,2,6] → 9 段，第二段 16→18\n", "多段虚线");
        }
    }
    // 20) §2：同一帧求两次，指令表哈希必须一致；换顺序求也不变
    {
        const char* src =
            "group g {\n .place.at = (100, 100)\n .stack.alpha = { @0 0; @1 1 easeOut; }\n"
            " rect a {\n  .place.size = (20, 10)\n  .place.rot = { @0 -0.2; @1 0; }\n"
            "  .paint.color = accent\n }\n}\n";
        ++gCases;
        Scene scene;
        ParseError perr;
        if (!parseScene(src, scene, perr)) {
            ++gFailures;
            std::printf("  FAIL %-24s 解析失败\n", "同帧稳定");
        } else {
            LinkResult link;
            linkScene(scene, link);
            PreparedScene prepared;
            EvalReport rep;
            prepareScene(scene, prepared, rep);
            auto hashAt = [&](double t) {
                DrawList l;
                EvalReport r;
                evaluateFrame(prepared, testHost(), nullptr, t, static_cast<long long>(t * 60),
                              60.0, l, r);
                return hashDrawList(l);
            };
            const std::uint64_t h1 = hashAt(0.37);
            const std::uint64_t h2 = hashAt(0.37);
            const std::uint64_t h2b = hashAt(0.9);  // 中间插一帧别的
            const std::uint64_t h3 = hashAt(0.37);
            (void)h2b;
            if (h1 != h2 || h1 != h3) {
                ++gFailures;
                std::printf("  FAIL %-24s 同一帧两次求值哈希不同（有跨帧状态）\n", "同帧稳定");
            } else {
                std::printf("  PASS %-24s 同一帧 3 次求值哈希一致\n", "同帧稳定");
            }
        }
    }

    // 29b) math：公式排版至少产出文本 run 和一条分数规则线
    {
        const char* src =
            "math m {\n .place.at = (10, 10)\n .type.fontSize = 32\n"
            " .formula = \"frac(1, 2) + sqrt(x) + x^2\"\n .paint.color = fg\n}\n";
        std::vector<Cmd> cmds;
        std::string err;
        ++gCases;
        if (!evalSceneSource(src, 0.0, cmds, err)) {
            ++gFailures;
            std::printf("  FAIL %-24s（%s）\n", "math 排版", err.c_str());
        } else {
            bool hasText = false;
            bool hasRule = false;
            bool hasSegment = false;
            for (const Cmd& c : cmds) {
                if (c.kind == CmdKind::Text) hasText = true;
                if (c.kind == CmdKind::Rect) hasRule = true;
                if (c.kind == CmdKind::Line) hasSegment = true;
            }
            if (!hasText || !hasRule || !hasSegment) {
                ++gFailures;
                std::printf("  FAIL %-24s 期望文本 + 分数线 + 根号笔画，得到 %d 条指令\n",
                            "math 排版", static_cast<int>(cmds.size()));
            } else {
                std::printf("  PASS %-24s %d 条指令（文本 + 分数线 + 根号笔画）\n", "math 排版",
                            static_cast<int>(cmds.size()));
            }
        }
    }
}

void checkEvalSection() {
    std::printf("\n== v1 求值：数字与内置量 ==\n");
    checkEvalNumber("优先级", "1 + 2 * 3", 0, 7, 1e-12);
    checkEvalNumber("幂右结合", "2 ^ 3 ^ 2", 0, 512, 1e-12);
    checkEvalNumber("负号先于幂", "-2 ^ 2", 0, 4, 1e-12);  // (-2)^2，按 §7.2 的文法
    checkEvalNumber("三角函数", "sin(pi / 2)", 0, 1, 1e-12);
    checkEvalNumber("取整", "floor(-1.5) + ceil(-1.5)", 0, -3, 1e-12);
    checkEvalNumber("frac 负数", "frac(-0.25)", 0, 0.75, 1e-12);
    checkEvalNumber("round", "round(2.5)", 0, 3, 1e-12);
    checkEvalNumber("sign", "sign(-3) + sign(0) + sign(2)", 0, 0, 1e-12);
    checkEvalNumber("clamp", "clamp(5, 0, 1)", 0, 1, 1e-12);
    checkEvalNumber("lerp", "lerp(0, 10, 0.25)", 0, 2.5, 1e-12);
    checkEvalNumber("smoothstep", "smoothstep(0, 1, 0.5)", 0, 0.5, 1e-12);
    checkEvalNumber("hypot", "hypot(3, 4)", 0, 5, 1e-12);
    checkEvalNumber("atan2", "atan2(1, 1)", 0, 0.7853981633974483, 1e-12);
    checkEvalNumber("t", "t * 2", 2.5, 5, 1e-12);
    checkEvalNumber("frame+fps", "frame + fps", 0, 40, 1e-12);
    checkEvalNumber("if 惰性", "if(t == 0, 10, 1 / t)", 0, 10, 1e-12);

    std::printf("\n== v1 求值：布尔 / 向量 / 颜色 ==\n");
    checkEvalBool("not", "not (1 < 2)", 0, false);
    checkEvalBool("and 短路", "1 > 2 and (1 / 0 > 1)", 0, false);  // 右边不该算：没有除零问题
    checkEvalNumber("if 选值", "if(1 < 2, 5, 6)", 0, 5, 1e-12);
    checkEvalNumber("取分量 .y", "(1200, 200).y", 0, 200, 1e-12);
    checkEvalVector("数乘向量", "2 * (1, 2)", 0, 2, 4);
    checkEvalVector("向量相减", "(5, 7) - (1, 2)", 0, 4, 5);
    checkEvalColor("rgba 刻度", "rgba(127.5, 0, 255, 1)", 0, 0.5, 0, 1, 1);
    checkEvalColor("rgba 越界夹取", "rgba(300, -10, 0, 2)", 0, 1, 0, 0, 1);
    checkEvalColor("mix 中点", "mix(rgba(0,0,0,1), rgba(255,255,255,1), 0.5)", 0, 0.5, 0.5, 0.5, 1);
    checkEvalColor("fade 叠乘", "fade(rgba(0,0,255,1), 0.5)", 0, 0, 0, 1, 0.5);

    std::printf("\n== v1 求值：错误 ==\n");
    checkEvalIssues("除零", "1 / 0", 0, 0, 1, "除零");
    checkEvalIssues("sqrt 负数", "sqrt(-1)", 0, 0, 1, "负数");
    checkEvalIssues("颜色加减", "rgba(0,0,0,1) + rgba(255,255,255,1)", 0, 1, 0, "颜色不能加减");
    // §13.13：颜色只认 == / !=；取分量只认 .r/.g/.b/.a
    checkEvalIssues("颜色比大小", "rgba(0,0,0,1) < rgba(1,1,1,1)", 0, 1, 0, "颜色只能比 == / !=");
    checkEvalIssues("颜色取 .x", "(rgba(0,0,0,1)).x", 0, 1, 0, "颜色没有 .x / .y");
    checkEvalIssues("颜色比数字", "rgba(0,0,0,1) == 1", 0, 1, 0, "颜色只能和颜色比");
    checkEvalIssues("字符串运算", "\"a\" + 1", 0, 1, 0, "不能对");
    checkEvalIssues("不认识的函数", "sincc(1)", 0, 1, 0, "不认识的函数");

    std::printf("\n== v1 求值：hash 确定性（§2 推论 3）==\n");
    {
        ++gCases;
        EvalReport rep1;
        EvalReport rep2;
        Value v1;
        Value v2;
        std::string error;
        const bool ok1 = evalSource("hash(t * 13 + 7)", 1.5, v1, rep1, error);
        const bool ok2 = evalSource("hash(t * 13 + 7)", 1.5, v2, rep2, error);
        if (!ok1 || !ok2 || !v1.isNumber() || v1.number != v2.number || v1.number < 0.0 ||
            v1.number >= 1.0) {
            ++gFailures;
            std::printf("  FAIL %-24s 两次求值不一致或超出 [0,1)\n", "hash 确定性");
        } else {
            std::printf("  PASS %-24s 两次都是 %.12f\n", "hash 确定性", v1.number);
        }
    }

    std::printf("\n== v1 帧表（§6）==\n");
    checkSample("默认线性", "{ @0 0; @2 1; }", 1, 0.5);
    checkSample("首键之前保持", "{ @0 5; @2 1; }", -1, 5);
    checkSample("末键之后保持", "{ @0 5; @2 1; }", 99, 1);
    checkSample("键时刻取本值", "{ @0 0; @2 1; }", 0, 0);
    checkSample("over 提前到头", "{ @0 0 over 0.5; @2 1; }", 1, 1);
    checkSample("over 中途", "{ @0 0 over 0.5; @2 1; }", 0.25, 0.5);
    checkSample("easeIn 中点", "{ @0 0 easeIn; @2 1; }", 1, 0.25);
    checkSample("easeOut 中点", "{ @0 0 easeOut; @2 1; }", 1, 0.75);
    checkSample("同刻多键后写者生效", "{ @1 3; @1 9; @2 20; }", 1, 9);
    checkSampleEnum("枚举阶跃", "{ @0 off; @1 on; }", 0.5, "off");
    checkSampleEnum("枚举阶跃后", "{ @0 off; @1 on; }", 1, "on");
    checkSampleEnum("枚举前保持", "{ @1 off; @2 on; }", 0, "off");
    checkTableRejects("键不递增", "{ @2 1; @1 2; }", "必须递增");
    checkTableRejects("值类型不一致", "{ @0 1; @1 (2, 3); }", "类型要一致");
    checkTableRejects("枚举写缓动", "{ @0 off easeIn; @1 on; }", "不能插值");
    checkTableRejects("键值里写 t", "{ @0 t; @1 2; }", "常量");
    checkTableRejects("over 写 t", "{ @0 1 over (t); @2 2; }", "常量");
}

// ---------------------------------------------------------------------------
// §B2·9：文字盒溢出（--check 的提示，渲染路径不报）
// ---------------------------------------------------------------------------
// 开关在 EvalReport::reportTextOverflow 上。这里用 FakeMetrics（每字节 0.6em），
// 数字是确定的：10 个 ASCII 字 @10px = 宽 60，盒宽 40 就是溢出。
void checkTextOverflow() {
    const auto hasOverflowNote = [](const char* src, bool report) {
        Scene scene;
        ParseError perr;
        if (!parseScene(src, scene, perr)) return false;
        LinkResult link;
        if (!linkScene(scene, link)) return false;
        PreparedScene prepared;
        EvalReport prepRep;
        prepareScene(scene, prepared, prepRep);
        DrawList list;
        EvalReport rep;
        rep.reportTextOverflow = report;
        FakeMetrics metrics;
        evaluateFrame(prepared, testHost(), &metrics, 0.0, 0, 60.0, list, rep);
        for (const EvalIssue& issue : rep.issues) {
            if (issue.message.find("文字盒溢出") != std::string::npos) return true;
        }
        return false;
    };

    std::printf("\n== 文字盒溢出（§B2·9：--check 报、渲染不报）==\n");
    const char* narrow =
        "text t {\n"
        "  .text = \"ABCDEFGHIJ\"\n"
        "  .type.fontSize = 10\n"
        "  .place.size = (40, 20)\n"
        "  .paint.color = fg\n"
        "}\n";
    ++gCases;
    if (!hasOverflowNote(narrow, true)) {
        ++gFailures;
        std::printf("  FAIL %-22s 盒宽 40 < 文字宽 60，却没报\n", "窄盒要报");
    } else {
        std::printf("  PASS %-22s 盒宽 40 < 文字宽 60 → 提示\n", "窄盒要报");
    }
    ++gCases;
    if (hasOverflowNote(narrow, false)) {
        ++gFailures;
        std::printf("  FAIL %-22s 渲染路径（开关关着）不该报\n", "渲染不报");
    } else {
        std::printf("  PASS %-22s 开关关着时一条都不报\n", "渲染不报");
    }
    const char* wide =
        "text t {\n"
        "  .text = \"AB\"\n"
        "  .type.fontSize = 10\n"
        "  .place.size = (60, 20)\n"
        "  .paint.color = fg\n"
        "}\n";
    ++gCases;
    if (hasOverflowNote(wide, true)) {
        ++gFailures;
        std::printf("  FAIL %-22s 文字宽 12 < 盒宽 60，不该报\n", "放得下不报");
    } else {
        std::printf("  PASS %-22s 文字宽 12 < 盒宽 60 → 不报\n", "放得下不报");
    }
}

// ---------------------------------------------------------------------------
// 名字表（编辑器补全用）和语义层对账
// ---------------------------------------------------------------------------
// 补全**不能给出写下去会被拒的词**。类型词 / 属性路径 / 枚举词 / 颜色角色都是从语义层的
// 表里读的（所以天然一致），只有函数名 / 内建值名 / 保留字是 v1_names.cpp 里手写的一张表 ——
// 这一节逐个把它们送进类型推断，走散了立刻显形。
void checkNameTables() {
    // ---- 1. 函数名 / 内建值名：类型推断都认识 ----
    {
        ++gCases;
        std::vector<std::string> funcs;
        std::vector<std::string> values;
        functionNames(funcs);
        builtinValueNames(values);

        std::string bad;
        for (const std::string& name : funcs) {
            Expr e;
            e.kind = ExprKind::Call;
            e.text = name;
            // 3 个数字实参：1 / 2 / 3 元的函数都覆盖到（参数个数报错不算，这里只查名字）
            for (int i = 0; i < 3; ++i) {
                ExprPtr arg(new Expr());
                arg->kind = ExprKind::Number;
                arg->text = "1";
                arg->number = 1.0;
                e.args.push_back(std::move(arg));
            }
            EvalReport report;
            inferExprType(e, nullptr, report);
            for (const EvalIssue& issue : report.issues) {
                if (issue.message.find("不认识的函数") != std::string::npos) {
                    bad += name + " ";
                    break;
                }
            }
        }
        for (const std::string& name : values) {
            Expr e;
            e.kind = ExprKind::Ident;
            e.text = name;
            EvalReport report;
            inferExprType(e, nullptr, report);
            for (const EvalIssue& issue : report.issues) {
                if (issue.message.find("不认识的名字") != std::string::npos) {
                    bad += name + " ";
                    break;
                }
            }
        }
        if (!bad.empty()) {
            ++gFailures;
            std::printf("  FAIL %-24s 类型推断不认识这些名字：%s\n", "函数 / 内建值", bad.c_str());
        } else {
            std::printf("  PASS %-24s %d 个函数 + %d 个内建值都认识\n", "函数 / 内建值",
                        static_cast<int>(funcs.size()), static_cast<int>(values.size()));
        }
    }

    // ---- 2. 类型词 / 属性路径 / 枚举词 / 颜色角色 ----
    {
        ++gCases;
        std::vector<std::string> types;
        std::vector<std::string> reserved;
        std::vector<std::string> paths;
        typeNames(types);
        reservedTypeNames(reserved);
        allAttrPathNames(paths);

        std::string bad;
        if (types.empty()) bad += "类型表是空的 ";
        for (const std::string& type : types) {
            std::vector<std::string> own;
            if (!attrPathNames(type, own) || own.empty()) bad += type + " 没有属性路径 ";
        }
        for (const std::string& name : reserved) {
            std::vector<std::string> own;
            if (attrPathNames(name, own)) bad += name + " 同时是已实现类型 ";
        }

        std::size_t enumWords = 0;
        for (const std::string& path : paths) {
            std::vector<std::string> words;
            attrEnumWords(path, words);
            for (const std::string& word : words) {
                ++enumWords;
                Expr e;
                e.kind = ExprKind::Ident;
                e.text = word;
                EvalReport report;
                inferExprType(e, nullptr, report);
                for (const EvalIssue& issue : report.issues) {
                    if (issue.message.find("不认识的名字") != std::string::npos) {
                        bad += path + " 的 " + word + " ";
                        break;
                    }
                }
            }
        }

        std::vector<std::string> roles;
        colorRoleNames(roles);
        if (roles.size() != 6) bad += "颜色角色不是 6 个 ";
        for (const std::string& role : roles) {
            Expr e;
            e.kind = ExprKind::Ident;
            e.text = role;
            EvalReport report;
            inferExprType(e, nullptr, report);
            for (const EvalIssue& issue : report.issues) {
                if (issue.message.find("不认识的名字") != std::string::npos) {
                    bad += role + " ";
                    break;
                }
            }
        }

        if (!bad.empty()) {
            ++gFailures;
            std::printf("  FAIL %-24s %s\n", "类型 / 属性 / 枚举", bad.c_str());
        } else {
            std::printf("  PASS %-24s %d 类型（+%d 留词）· %d 属性路径 · %d 枚举词 · %d 角色\n",
                        "类型 / 属性 / 枚举", static_cast<int>(types.size()),
                        static_cast<int>(reserved.size()), static_cast<int>(paths.size()),
                        static_cast<int>(enumWords), static_cast<int>(roles.size()));
        }
    }

    // ---- 3. §4 的默认名：匿名 global 就是 `global` ----
    // 这条规则只有 v1::nodeRefName() 一份，`--set-value global.canvas` / 节点树都靠它。
    // 以前解析器不给匿名 global 名字，于是 `--set-value global.canvas` 报「场景里没有节点」。
    {
        ++gCases;
        Scene scene;
        ParseError error;
        std::string why;
        if (!parseScene("global { .canvas = (800, 600) }\n", scene, error)) {
            why = "解析失败：" + error.message;
        } else {
            const Node* g = findNodeByName(scene, "global");
            if (g == nullptr || g->type != "global") {
                why = "匿名的 global 按名 `global` 找不到";
            } else if (nodeRefName(*g) != "global") {
                why = "nodeRefName() 没给出默认名";
            } else if (g->findAttr("canvas") == nullptr) {
                why = "找到了节点但没有 .canvas";
            }
        }
        // 反例一：显式命名的 global 用自己那个名字，不再叫 global
        Scene named;
        if (why.empty() && parseScene("global scene { .canvas = (800, 600) }\n", named, error)) {
            if (findNodeByName(named, "global") != nullptr) why = "有名字的 global 仍然被当成 global";
            if (findNodeByName(named, "scene") == nullptr) why = "有名字的 global 按自己的名字找不到";
        }
        // 反例二：别的类型没有默认名 —— 匿名的 rect 不是 `global`
        Scene anon;
        if (why.empty() && parseScene("rect { .paint.color = fg }\n", anon, error)) {
            if (findNodeByName(anon, "global") != nullptr) why = "匿名的 rect 被当成了 global";
        }
        if (!why.empty()) {
            ++gFailures;
            std::printf("  FAIL %-24s %s\n", "§4 匿名 global", why.c_str());
        } else {
            std::printf("  PASS %-24s 匿名的 global 按 `global` 找得到；有名字 / 别的类型不沾\n",
                        "§4 匿名 global");
        }
    }

    // ---- 4. 缓动名：和 easingFromName() 那张映射对得上 ----
    {
        ++gCases;
        std::vector<std::string> easings;
        easingNames(easings);
        std::vector<std::string> bad;
        for (const std::string& name : easings) {
            Easing e = Easing::None;
            if (!easingFromName(name, e)) bad.push_back(name);
        }
        // 反过来：easingName() 给出的四个词都得在这张表里
        for (Easing e : {Easing::Linear, Easing::EaseIn, Easing::EaseOut, Easing::EaseInOut}) {
            const std::string name = easingName(e);
            if (std::find(easings.begin(), easings.end(), name) == easings.end())
                bad.push_back(name);
        }
        if (!bad.empty()) {
            ++gFailures;
            std::string list;
            for (const std::string& s : bad) list += s + " ";
            std::printf("  FAIL %-24s 表里对不上：%s\n", "缓动名", list.c_str());
        } else {
            std::printf("  PASS %-24s %d 个：和 easingFromName() 一致\n", "缓动名",
                        static_cast<int>(easings.size()));
        }
    }
}

// ---------------------------------------------------------------------------
// 源码值区间（双击改值 / --set-value 只替换这一段）
// ---------------------------------------------------------------------------
// 三件事钉在这里：
//   ① 常量值扫到 `;` / `}` / 换行 —— `(960, 540)` 括号里的空格不许把值切开；
//   ② 帧表键的值**不吃尾巴上的缓动名**：`@2 1 easeInOut;` 的值只是 `1`。
//      这是真踩过的：扫描器按"常量"规则一直扫到分号，改值时把 `easeInOut` 一起换掉，
//      曲线静默变了，而且 `@2 0.8;` 完全合法 —— 解析 / 链接 / 落盘三道闸门全放行；
//   ③ 值本身就叫缓动名时（`{ @0 linear; }`，枚举键值恰好是 linear）不许当缓动摘掉。
void checkValueSpans() {
    struct SpanCase {
        const char* name;
        const char* line;   // 单行片段（纯 ASCII：列 == 字节，切片好写）
        const char* start;  // 值的起点文本（在这行里唯一即可）
        SpanMode mode;
        const char* want;  // 期望扫出来的那一段
    };
    const SpanCase cases[] = {
        {"常量（向量）", "  .place.at = (960, 540)", "(960, 540)", SpanMode::Value, "(960, 540)"},
        {"常量（后面是块尾）", "  .stack.alpha = 0.5 }", "0.5 }", SpanMode::Value, "0.5"},
        {"键值 + 缓动", "  .alpha = { @0 0; @2 1 easeInOut; }", "1 easeInOut;", SpanMode::KeyValue,
         "1"},
        {"键值 + 表达式的值", "  .alpha = { @0 2 * 3 easeOut; }", "2 * 3 easeOut;",
         SpanMode::KeyValue, "2 * 3"},
        {"键值就是缓动名", "  .paint.gradient = { @0 linear; }", "linear;", SpanMode::KeyValue,
         "linear"},
        {"键值就是缓动名 + 缓动", "  .paint.gradient = { @0 linear easeIn; }", "linear easeIn;",
         SpanMode::KeyValue, "linear"},
        {"时间词", "  .alpha = { @0 5; }", "0 5;", SpanMode::Word, "0"},
        {"时间词（括号里有空格）", "  .alpha = { @(1 + 0.5) 0; }", "(1 + 0.5) 0;", SpanMode::Word,
         "(1 + 0.5)"},
    };
    ++gCases;
    std::string bad;
    for (const SpanCase& c : cases) {
        const std::string src = c.line;
        const std::size_t pos = src.find(c.start);
        if (pos == std::string::npos) {
            bad += std::string(c.name) + "（自检片段写错） ";
            continue;
        }
        SourceSpan span;
        std::string error;
        if (!valueSpanInSource(src, 1, static_cast<int>(pos) + 1, c.mode, span, error)) {
            bad += std::string(c.name) + "（扫不出来：" + error + "） ";
            continue;
        }
        if (span.endLine != 1 || span.endCol < span.col) {
            bad += std::string(c.name) + "（区间不在同一行） ";
            continue;
        }
        const std::string got =
            src.substr(static_cast<std::size_t>(span.col - 1),
                       static_cast<std::size_t>(span.endCol - span.col + 1));
        if (got != c.want) bad += std::string(c.name) + "：扫成 `" + got + "`，应为 `" + c.want + "` ";
    }
    if (!bad.empty()) {
        ++gFailures;
        std::printf("  FAIL %-24s %s\n", "源码值区间", bad.c_str());
    } else {
        std::printf("  PASS %-24s %d 个片段：常量 / 键值（不含缓动）/ 时间词\n", "源码值区间",
                    static_cast<int>(sizeof(cases) / sizeof(cases[0])));
    }
}

}  // namespace

int runSelfTest() {
    gFailures = 0;
    gCases = 0;

    std::printf("== v1 语法 ==\n");
    checkParseRejects();

    std::printf("\n== v1 链接：类型词 ==\n");
    const Case typeCases[] = {
        {"rect 正常", "rect a { .place.size = (10, 10) .paint.color = fg }\n", {}},
        {"line 正常（无 stroke）", "line l { .paint.color = fg .paint.width = 2 }\n", {}},
        {"不认识的类型", "foo a { }\n", {{Severity::Error, "不认识的节点类型 foo"}}},
        {"死词 roundrect", "roundrect a { }\n", {{Severity::Error, "roundrect"}}},
        {"死词 glow", "glow a { }\n", {{Severity::Error, "不认识的节点类型 glow"}}},
        {"math 正常",
         "math m { .place.at = (0, 0) .formula = \"frac(1, 2)\" .paint.color = fg }\n", {}},
        {"math 缺 formula", "math m { .place.at = (0, 0) .paint.color = fg }\n",
         {{Severity::Error, "没有 .formula"}}},
        {"math 缺 color", "math m { .place.at = (0, 0) .formula = \"x\" }\n",
         {{Severity::Error, "没有 paint.color"}}},
        {"math 无 size",
         "math m { .place.at = (0, 0) .place.size = (1, 1) .formula = \"x\" .paint.color = fg }\n",
         {{Severity::Error, "不认识的属性 .place.size"}}},
        {"留词 particles", "particles a { }\n", {{Severity::Note, "认识但未实现"}}},
    };
    for (const Case& c : typeCases) runCase(c);

    std::printf("\n== v1 链接：属性表 ==\n");
    const Case attrCases[] = {
        {"不认识的属性", "rect a { .place.size = (10, 10) .paint.color = fg .place.zzz = 1 }\n",
         {{Severity::Error, "不认识的属性 .place.zzz"}}},
        {"ellipse 无 radius", "ellipse a { .place.size = (10, 10) .paint.color = fg .radius = 2 }\n",
         {{Severity::Error, "ellipse 没有 radius"}}},
        {"group 无 size", "group g { .place.size = (1, 1) }\n",
         {{Severity::Error, "group 没有 size"}}},
        {"group 不能 clip", "group g { .stack.clip = on }\n",
         {{Severity::Error, "当不了裁剪载体"}}},
        {"group 不能 blur", "group g { .stack.blur = 4 }\n",
         {{Severity::Error, "模糊只做节点级"}}},
        {"path 无 size", "path p { .paint.color = fg .points = [(0, 0)] .place.size = (1, 1) }\n",
         {{Severity::Error, "path 没有 size"}}},
        {"text 无 stroke", "text t { .paint.color = fg .text = \"x\" .paint.stroke = fg }\n",
         {{Severity::Error, "文字只有墨"}}},
        {"text 无 clip", "text t { .paint.color = fg .text = \"x\" .stack.clip = on }\n",
         {{Severity::Error, "clip 没有意义"}}},
        {"value 通配（text）", "text t { .paint.color = fg .format = \"{v}\" .value.duration = 6 }\n", {}},
        {"value 不给 rect", "rect a { .place.size = (10, 10) .paint.color = fg .value.x = 1 }\n",
         {{Severity::Error, "不认识的属性 .value.x"}}},
    };
    for (const Case& c : attrCases) runCase(c);

    std::printf("\n== v1 链接：结构规则 ==\n");
    const Case ruleCases[] = {
        {"面形无油墨", "rect a { .place.size = (10, 10) }\n", {{Severity::Error, "既没有 paint.color"}}},
        {"有 width 无 stroke", "rect a { .place.size = (10, 10) .paint.color = fg .paint.width = 2 }\n",
         {{Severity::Error, "有 paint.width 却没有 paint.stroke"}}},
        {"line 有 width 可用", "line l { .paint.color = fg .paint.width = 2 }\n", {}},
        {"dash 无油墨", "line l { .paint.dash = (2, 2) }\n",
         {{Severity::Error, "有 paint.dash 却既没有"}, {Severity::Error, "line 没有 paint.color"}}},
        {"text 与 format 二选一", "text t { .paint.color = fg .text = \"x\" .format = \"y\" }\n",
         {{Severity::Error, "二选一"}}},
        {"valign 要 size", "text t { .paint.color = fg .text = \"x\" .type.valign = middle }\n",
         {{Severity::Error, "没有 place.size"}}},
        {"points 与 count 互斥", "path p { .paint.color = fg .points = [(0, 0)] .count = 3 }\n",
         {{Severity::Error, "互斥"}}},
        {"arrow = triangle", "line l { .paint.color = fg .paint.arrow = triangle }\n",
         {{Severity::Note, "triangle"}}},
        {"gradient = conic", "rect a { .place.size = (10, 10) .paint.color = fg .paint.gradient = conic }\n",
         {{Severity::Note, "conic"}}},
        // 静态可判的「缺必需属性」：以前要等求值期才报（O8）。
        {"text 无 color", "text t { .text = \"x\" }\n",
         {{Severity::Error, "text 没有 paint.color"}}},
        {"text 无 text/format", "text t { .paint.color = fg }\n",
         {{Severity::Error, "既没有 .text 也没有 .format"}}},
        {"line 无 color", "line l { .place.from = (0, 0) .place.to = (1, 1) }\n",
         {{Severity::Error, "line 没有 paint.color"}}},
        {"rect 无 size", "rect a { .paint.color = fg }\n",
         {{Severity::Error, "rect 没有 place.size"}}},
        {"ellipse 无 size", "ellipse a { .paint.color = fg }\n",
         {{Severity::Error, "ellipse 没有 place.size"}}},
        {"path 无点", "path p { .paint.stroke = fg }\n",
         {{Severity::Error, "既没有 .points 也没有 .count + .point"}}},
        // §13.11：len/head 只在 paint.* 里可见，几何属性里写会循环。
        {"len 写几何属性", "path p { .place.at = (len, 0) .points = [(0, 0), (1, 1)] .paint.stroke = fg }\n",
         {{Severity::Error, "只能在 path / line 的 paint.*"}}},
        {"head 写 paint", "path p { .points = [(0, 0), (1, 1)] .paint.stroke = fg .paint.dashOffset = head }\n", {}},
    };
    for (const Case& c : ruleCases) runCase(c);

    std::printf("\n== 真实场景 ==\n");
    checkRealScene();

    std::printf("\n== v1 类型（§5.2）==\n");
    const Case valueTypeCases[] = {
        {"颜色收角色", "rect a { .place.size = (10, 10) .paint.color = accent }\n", {}},
        {"颜色收第二个角色", "rect a { .place.size = (10, 10) .paint.color = accent2 .paint.stroke = bgAlt }\n", {}},
        {"颜色不收枚举", "rect a { .place.size = (10, 10) .paint.color = on }\n", {{Severity::Error, "要颜色"}}},
        {"颜色收 if", "rect a { .place.size = (10, 10) .paint.color = if(t < 1, accent, fg) }\n", {}},
        {"颜色收 mix", "rect a { .place.size = (10, 10) .paint.color = mix(accent, fg, 0.5) }\n", {}},
        {"不认识的名字", "rect a { .place.size = (10, 10) .paint.color = bluish }\n",
         {{Severity::Error, "不认识的名字 bluish"}}},
        {"向量属性收数字", "rect a { .place.size = (10, 10) .paint.color = fg .place.at = 5 }\n",
         {{Severity::Error, "要向量"}}},
        {"数字属性收向量", "rect a { .place.size = (10, 10) .paint.color = fg .stack.alpha = (1, 2) }\n",
         {{Severity::Error, "要数字"}}},
        {"scale 收数字", "rect a { .place.size = (10, 10) .paint.color = fg .place.scale = 2 }\n", {}},
        {"scale 收向量", "rect a { .place.size = (10, 10) .paint.color = fg .place.scale = (2, 1) }\n", {}},
        {"枚举收对词", "rect a { .place.size = (10, 10) .paint.color = fg .stack.visible = on }\n", {}},
        {"枚举收错词", "rect a { .place.size = (10, 10) .paint.color = fg .stack.visible = left }\n",
         {{Severity::Error, "不认识的值 left"}}},
        {"cap 收 round", "line l { .paint.color = fg .paint.cap = round }\n", {}},
        {"line 不给渐变", "line l { .paint.color = fg .paint.color2 = bg .paint.gradient = linear }\n",
         {{Severity::Error, "不认识的属性 .paint.color2"}, {Severity::Error, "不认识的属性 .paint.gradient"}}},
        {"points 与 point 互斥",
         "path p { .points = [ (0, 0), (1, 1) ] .count = 3 .point = (0, 0) .paint.stroke = fg }\n",
         {{Severity::Error, "互斥"}}},
        {"point 缺 count", "path p { .point = (0, 0) .paint.stroke = fg }\n",
         {{Severity::Error, "要配 .count"}}},
        {"count 缺 point", "path p { .count = 3 .paint.stroke = fg }\n",
         {{Severity::Error, "要配 .point"}}},
        {"i 只在 point 里", "rect a { .place.size = (i, 10) .paint.color = fg }\n",
         {{Severity::Error, "只在 .point 的值里有意义"}}},
        {"字符串属性收数字", "text t { .paint.color = fg .text = 5 }\n", {{Severity::Error, "要字符串"}}},
        {"align 收 left", "text t { .paint.color = fg .text = \"x\" .type.align = left }\n", {}},
        {"align 收错词", "text t { .paint.color = fg .text = \"x\" .type.align = middle }\n",
         {{Severity::Error, "不认识的值 middle"}}},
        {"points 收列表", "path p { .paint.color = fg .points = [(0, 0), (1, 1)] }\n", {}},
        {"points 收单个向量", "path p { .paint.color = fg .points = (0, 0) }\n",
         {{Severity::Error, "要向量列表"}}},
        {"points 列表里混数字", "path p { .paint.color = fg .points = [(0, 0), 1] }\n",
         {{Severity::Error, "每一项要是向量"}}},
        {"布尔不是属性类型", "rect a { .place.size = (10, 10) .paint.color = fg .stack.visible = 1 < 2 }\n",
         {{Severity::Error, "布尔不是属性类型"}}},
        {"枚举表里混错词", "rect a { .place.size = (10, 10) .paint.color = fg .stack.visible = { @0 off; @1 yes; } }\n",
         {{Severity::Error, "不认识的值 yes"}}},
        {"颜色表用角色", "rect a { .place.size = (10, 10) .paint.color = { @0 bg; @1 fg; } }\n", {}},
        {"数字表正常", "rect a { .place.size = (10, 10) .paint.color = fg .stack.alpha = { @0 0; @1 1; } }\n", {}},
        {"渐变收枚举", "rect a { .place.size = (10, 10) .paint.color = fg .paint.color2 = bg .paint.gradient = radial .paint.gradientCenter = (0.5, 0.5) .paint.gradientRadius = 0.5 }\n", {}},
        {"color2 没有模式", "rect a { .place.size = (10, 10) .paint.color = fg .paint.color2 = bg }\n",
         {{Severity::Error, "给了 paint.color2 却没有渐变"}}},
        {"线性没几何", "rect a { .place.size = (10, 10) .paint.color = fg .paint.color2 = bg .paint.gradient = linear }\n",
         {{Severity::Error, "要 paint.gradientFrom"}}},
        {"径向没几何", "rect a { .place.size = (10, 10) .paint.color = fg .paint.color2 = bg .paint.gradient = radial }\n",
         {{Severity::Error, "要 paint.gradientCenter"}}},
        {"纯色给渐变几何", "rect a { .place.size = (10, 10) .paint.color = fg .paint.gradientFrom = (0, 0) }\n",
         {{Severity::Error, "没有渐变却给了渐变几何属性"}}},
        {"渐变收数字", "rect a { .place.size = (10, 10) .paint.color = fg .paint.gradient = 3 }\n",
         {{Severity::Error, "要枚举"}}},
    };
    for (const Case& c : valueTypeCases) runCase(c);

    checkEvalSection();
    checkSceneEvalSection();
    checkTextOverflow();

    std::printf("\n== §5.1 分组规则审计 ==\n");
    checkGroupingAudit();

    std::printf("\n== v1 名字表（编辑器补全用）==\n");
    checkNameTables();

    std::printf("\n== 源码值区间（双击改值只动这一段）==\n");
    checkValueSpans();

    std::printf("\n%s：%d 个检查，%d 个失败\n", gFailures == 0 ? "PASS" : "FAIL", gCases,
                gFailures);
    return gFailures == 0 ? 0 : 1;
}

}  // namespace v1
}  // namespace mf
