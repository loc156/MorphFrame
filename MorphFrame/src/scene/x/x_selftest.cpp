// ===========================================================================
// x_selftest.cpp —— `--selftest-x`
// ===========================================================================
//
// 三步：
//   1. 一组内存里的小用例：let / fn / repeat / 列表 / 局部 let / template / 错误分层；
//   2. 验收样本：design\x-layer\fourier-square.xmfscene
//      parseX → desugar → link，节点 / 属性 / 帧表数要和 m 参考对得上；
//   3. 验收 drawlist：0 / 3.5 / 7.5 / 9.5 四帧，x 与 m 的指令表 hash / 条数必须一致。
//
// 不渲染（像素级比对仍可在 build 之外用 --still + 图片比对做；指令表一致就等价像素一致）。
// ===========================================================================

#include "scene/x/x_selftest.hpp"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

#include "scene/v1/v1_dump.hpp"
#include "scene/v1/v1_link.hpp"
#include "scene/v1/v1_parser.hpp"
#include "scene/v1/v1_scene.hpp"
#include "scene/x/x_desugar.hpp"
#include "scene/x/x_parser.hpp"
#include "scene/x/x_print.hpp"
#include "scene/x/x_surgery.hpp"
#include "scene/x/x_use.hpp"

namespace mf {
namespace {

int g_pass = 0;
int g_fail = 0;

std::string firstMessage(const x::Result& r) {
    if (r.diags.empty()) return "没有诊断";
    return r.diags.front().message;
}

bool parseAndDesugar(const std::string& src, v1::ParseError& perr, x::Result& out,
                     std::string& error) {
    x::Scene parsed;
    if (!x::parseX(src, parsed, perr)) {
        error = "解析：" + perr.message;
        return false;
    }
    if (!x::desugar(parsed, out)) {
        error = "脱糖：" + firstMessage(out);
        return false;
    }
    return true;
}

void pass(const char* name) {
    ++g_pass;
    std::printf("  PASS %-28s\n", name);
}

void fail(const char* name, const std::string& why) {
    ++g_fail;
    std::printf("  FAIL %-28s %s\n", name, why.c_str());
}

// 期望成功：解析 + 脱糖 + 链接；可选节点数。
void expectOk(const char* name, const std::string& src, int expectNodes = -1) {
    v1::ParseError perr;
    x::Result r;
    std::string error;
    if (!parseAndDesugar(src, perr, r, error)) {
        fail(name, error);
        return;
    }
    v1::LinkResult link;
    if (!v1::linkScene(r.scene, link)) {
        std::string msg = "链接：";
        for (const v1::Diagnostic& d : link.diags) {
            if (d.severity == v1::Severity::Error) {
                msg += d.message;
                break;
            }
        }
        fail(name, msg);
        return;
    }
    if (expectNodes >= 0 && r.scene.countNodes() != expectNodes) {
        fail(name, "节点数 " + std::to_string(r.scene.countNodes()) + "，期望 " +
                       std::to_string(expectNodes));
        return;
    }
    pass(name);
}

// 期望失败：解析或脱糖任一层报错，且文案包含 needle。
void expectError(const char* name, const std::string& src, const char* needle) {
    v1::ParseError perr;
    x::Result r;
    std::string error;
    if (parseAndDesugar(src, perr, r, error)) {
        fail(name, "本应报错，实际通过");
        return;
    }
    if (error.find(needle) == std::string::npos) {
        fail(name, "报错文案不含「" + std::string(needle) + "」：" + error);
        return;
    }
    pass(name);
}

// 期望链接失败，且第一条 Error 的文案包含 needle。
void expectLinkError(const char* name, const std::string& src, const char* needle) {
    v1::ParseError perr;
    x::Result r;
    std::string error;
    if (!parseAndDesugar(src, perr, r, error)) {
        fail(name, "解析/脱糖先失败：" + error);
        return;
    }
    v1::LinkResult link;
    if (v1::linkScene(r.scene, link)) {
        fail(name, "本应链接失败，实际通过");
        return;
    }
    for (const v1::Diagnostic& d : link.diags) {
        if (d.severity != v1::Severity::Error) continue;
        if (d.message.find(needle) != std::string::npos) {
            pass(name);
            return;
        }
        fail(name, "Error 文案不含「" + std::string(needle) + "」：" + d.message);
        return;
    }
    fail(name, "没有 Error 诊断");
}

void expectEvalOrigin() {
    const std::string src =
        "repeat 2 as i {\n"
        "  rect r$i { .place.at = (0, 0) .place.size = (1, 1) .paint.color = fg "
        ".place.rot = 1 / 0 }\n"
        "}\n";
    v1::ParseError perr;
    x::Result r;
    std::string error;
    if (!parseAndDesugar(src, perr, r, error)) {
        fail("repeat 求值注记", "解析/脱糖失败：" + error);
        return;
    }
    v1::PreparedScene prepared;
    v1::EvalReport prep;
    v1::prepareScene(r.scene, prepared, prep);
    v1::HostStyle host;
    mf::DrawList list;
    v1::EvalReport eval;
    v1::evaluateFrame(prepared, host, nullptr, 0.0, 0, 60.0, list, eval);
    for (const v1::EvalIssue& it : eval.issues) {
        if (it.message.find("repeat 第 1 轮，i=0") != std::string::npos) {
            pass("repeat 求值注记");
            return;
        }
    }
    fail("repeat 求值注记", "求值诊断里没有轮次注记");
}

void collectNodeNames(const v1::Node& n, std::set<std::string>& out) {
    if (!n.name.empty()) out.insert(n.name);
    for (const v1::NodePtr& c : n.children) {
        if (c) collectNodeNames(*c, out);
    }
}

const v1::Node* findNodeByName(const v1::Node& n, const std::string& name) {
    if (n.name == name) return &n;
    for (const v1::NodePtr& c : n.children) {
        if (!c) continue;
        if (const v1::Node* hit = findNodeByName(*c, name)) return hit;
    }
    return nullptr;
}

void expectChildText(const char* label, const std::string& src, const std::string& nodeName,
                     const std::string& text) {
    v1::ParseError perr;
    x::Result r;
    std::string error;
    if (!parseAndDesugar(src, perr, r, error)) {
        fail(label, "解析/脱糖失败：" + error);
        return;
    }
    v1::LinkResult link;
    if (!v1::linkScene(r.scene, link)) {
        fail(label, "链接失败");
        return;
    }
    const v1::Node* node = nullptr;
    for (const v1::NodePtr& n : r.scene.nodes) {
        if (n) node = findNodeByName(*n, nodeName);
        if (node != nullptr) break;
    }
    if (node == nullptr) {
        fail(label, "找不到节点 " + nodeName);
        return;
    }
    const v1::Attr* attr = node->findAttr("text");
    if (attr == nullptr || !attr->value.expr ||
        attr->value.expr->kind != v1::ExprKind::String) {
        fail(label, nodeName + " 没有字符串 .text");
        return;
    }
    if (attr->value.expr->text != text) {
        fail(label, nodeName + ".text = " + attr->value.expr->text + "，期望 " + text);
        return;
    }
    pass(label);
}

void expectStructural(const char* name, const std::string& src, int expectNodes,
                      const std::vector<std::string>& expectNames) {
    v1::ParseError perr;
    x::Result r;
    std::string error;
    if (!parseAndDesugar(src, perr, r, error)) {
        fail(name, "解析/脱糖失败：" + error);
        return;
    }
    v1::LinkResult link;
    if (!v1::linkScene(r.scene, link)) {
        fail(name, "链接失败");
        return;
    }
    std::set<std::string> names;
    for (const v1::NodePtr& n : r.scene.nodes) collectNodeNames(*n, names);
    if (static_cast<int>(r.scene.countNodes()) != expectNodes) {
        fail(name, "节点数 " + std::to_string(r.scene.countNodes()) + "，期望 " +
                       std::to_string(expectNodes));
        return;
    }
    std::set<std::string> want(expectNames.begin(), expectNames.end());
    if (names != want) {
        std::string got;
        for (const std::string& s : names) got += s + " ";
        fail(name, "名字集合不对：" + got);
        return;
    }
    pass(name);
}

void expectInheritOverride() {    const std::string src =
        "template panel rect (w = 100, h = 50, c = bgAlt) {\n"
        "  .place.size = (w, h)\n"
        "  .paint.color = c\n"
        "}\n"
        "inherit panel card (200, 100, accent) {\n"
        "  .place.at = (0, 0)\n"
        "  .paint.color = fg\n"
        "}\n";
    v1::ParseError perr;
    x::Result r;
    std::string error;
    if (!parseAndDesugar(src, perr, r, error)) {
        fail("inherit 覆盖", "解析/脱糖失败：" + error);
        return;
    }
    v1::LinkResult link;
    if (!v1::linkScene(r.scene, link)) {
        fail("inherit 覆盖", "链接失败");
        return;
    }
    if (r.scene.nodes.size() != 1) {
        fail("inherit 覆盖", "节点数不是 1");
        return;
    }
    const v1::Node& n = *r.scene.nodes[0];
    if (n.attrs.size() != 3) {
        fail("inherit 覆盖", "属性数 " + std::to_string(n.attrs.size()) + "，期望 3（覆盖不追加）");
        return;
    }
    const v1::Attr* color = n.findAttr("paint.color");
    if (color == nullptr || !color->value.expr || color->value.expr->kind != v1::ExprKind::Ident ||
        color->value.expr->text != "fg") {
        fail("inherit 覆盖", "paint.color 没有被 fg 覆盖");
        return;
    }
    pass("inherit 覆盖");
}

class SelftestMetrics final : public v1::TextMetrics {
public:
    float width(std::string_view utf8, float sizePx, std::string_view) override {
        // 只要求两条管线用同一把尺；不追求和 D2D 实测一致。
        return static_cast<float>(utf8.size()) * sizePx * 0.55f;
    }
};

void expectAcceptanceDrawList() {
    const std::string xpath = "design\\x-layer\\fourier-square.xmfscene";
    const std::string mpath = "design\\m-case\\fourier-square.mfscene";
    std::string xsrc;
    std::string msrc;
    std::string error;
    if (!v1::loadSceneSource(xpath, xsrc, error) ||
        !v1::loadSceneSource(mpath, msrc, error)) {
        fail("验收 drawlist", "读文件失败：" + error);
        return;
    }

    x::Scene parsed;
    v1::ParseError perr;
    if (!x::parseX(xsrc, parsed, perr)) {
        fail("验收 drawlist", "x 解析失败：" + perr.message);
        return;
    }
    x::Result desugared;
    if (!x::desugar(parsed, desugared)) {
        fail("验收 drawlist", "x 脱糖失败：" + firstMessage(desugared));
        return;
    }
    v1::Scene xscene = std::move(desugared.scene);
    v1::Scene mscene;
    if (!v1::parseScene(msrc, mscene, perr)) {
        fail("验收 drawlist", "m 解析失败：" + perr.message);
        return;
    }

    v1::LinkResult xlink;
    v1::LinkResult mlink;
    if (!v1::linkScene(xscene, xlink) || !v1::linkScene(mscene, mlink)) {
        fail("验收 drawlist", "链接失败");
        return;
    }

    v1::PreparedScene xprepared;
    v1::PreparedScene mprepared;
    v1::EvalReport xprep;
    v1::EvalReport mprep;
    v1::prepareScene(xscene, xprepared, xprep);
    v1::prepareScene(mscene, mprepared, mprep);
    if (!xprep.issues.empty() || !mprep.issues.empty()) {
        fail("验收 drawlist", "prepare 有诊断");
        return;
    }
    if (xprepared.canvasW != mprepared.canvasW || xprepared.canvasH != mprepared.canvasH ||
        xprepared.duration != mprepared.duration || xprepared.usesBlur != mprepared.usesBlur) {
        fail("验收 drawlist", "画布 / 时长 / blur 不一致");
        return;
    }

    v1::HostStyle host;
    host.fonts.body = "Segoe UI";
    host.fonts.mono = "Consolas";
    SelftestMetrics metrics;
    const double times[] = {0.0, 3.5, 7.5, 9.5};
    for (double t : times) {
        const long long frame = static_cast<long long>(t * 60.0 + 0.5);
        DrawList xlist;
        DrawList mlist;
        v1::EvalReport xe;
        v1::EvalReport me;
        const bool xok = v1::evaluateFrame(xprepared, host, &metrics, t, frame, 60.0, xlist, xe);
        const bool mok = v1::evaluateFrame(mprepared, host, &metrics, t, frame, 60.0, mlist, me);
        if (!xok || !mok || !xe.issues.empty() || !me.issues.empty()) {
            fail("验收 drawlist", "求值有诊断（t=" + std::to_string(t) + "）");
            return;
        }
        if (xlist.cmds().size() != mlist.cmds().size() ||
            v1::hashDrawList(xlist) != v1::hashDrawList(mlist)) {
            fail("验收 drawlist", "t=" + std::to_string(t) + " 的指令表不一致");
            return;
        }
    }
    pass("验收 drawlist（4 帧）");
}

// ---------------------------------------------------------------------------
// use "…mfdecl"：库文件加载 / 只许声明 / 诊断行号改写
// ---------------------------------------------------------------------------
// 库文件的读取要落盘（相对路径按入口文件解析），所以这里在 out\ 下写临时文件 ——
// 和 expectSetValueSurgery 一个套路，跑完删掉。
void checkUseLibrary() {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories("out", ec);
    const std::string lib = (fs::path("out") / "x-selftest-lib.mfdecl").string();
    const std::string badLib = (fs::path("out") / "x-selftest-bad.mfdecl").string();
    const std::string badNode =
        "rect a { .place.size = (10, 10) .paint.color = fg }\n";
    const std::string goodLib =
        "fn dbl(x) = x * 2\n"
        "template card rect (w = 10, h = 10) {\n"
        "  .place.size = (w, h)\n"
        "  .paint.color = fg\n"
        "}\n";

    const auto write = [](const std::string& path, const std::string& text) {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        return static_cast<bool>(out);
    };

    const std::string entryPath = (fs::path("out") / "x-selftest-entry.xmfscene").string();
    const std::string entry =
        "use \"x-selftest-lib.mfdecl\"\n"
        "global { .canvas = (100, 100) .duration = 1 }\n"
        "inherit card demo { .stack.alpha = dbl(0.25) }\n";

    if (!write(lib, goodLib) || !write(badLib, badNode)) {
        fail("use 库文件", "写临时文件失败");
        return;
    }

    // 1. 正常路径：库里的 template + fn 都能用，脱糖出实例。
    {
        x::Scene parsed;
        v1::ParseError perr;
        x::SourceBook book;
        std::vector<x::Diag> diags;
        bool ok = x::parseX(entry, parsed, perr) && x::loadUses(entryPath, parsed, book, diags);
        v1::Scene scene;
        if (ok) {
            x::Result desugared;
            ok = x::desugar(parsed, desugared);
            scene = std::move(desugared.scene);
        }
        book.rewriteAll(diags);
        if (!ok) {
            fail("use 库文件", diags.empty() ? "解析/脱糖失败" : diags.front().message);
        } else if (book.libs.size() != 1 || scene.countNodes() < 2) {
            fail("use 库文件", "库数或节点数不对");
        } else {
            pass("use 库文件（template + fn 都生效）");
        }
    }

    // 2. 行号改写：库区间的诊断要翻成「库文件 X 第 N 行」，坐标落到 use 行。
    {
        x::SourceBook book;
        book.entryPath = entryPath;
        x::LibFile info;
        info.path = "x-selftest-lib.mfdecl";
        info.lineBase = 1000000;
        info.useLine = 1;
        info.useCol = 1;
        book.libs.push_back(info);
        int line = 1000002;
        int col = 3;
        std::string message = "不认识的属性 .paint.colr";
        const bool changed = book.rewrite(line, col, message);
        const bool textOk = message.find("库文件「x-selftest-lib.mfdecl」第 2 行") !=
                            std::string::npos;
        if (!changed || line != 1 || col != 1 || !textOk) {
            fail("use 诊断改写", "行号或文案不对：" + message);
        } else {
            pass("use 诊断改写（库行号 → use 行）");
        }
    }

    // 3. 库文件里写节点：必须拒绝，并说清"只能写 let / fn / template"。
    {
        x::Scene parsed;
        v1::ParseError perr;
        x::SourceBook book;
        std::vector<x::Diag> diags;
        const std::string badEntry = "use \"x-selftest-bad.mfdecl\"\n";
        const bool ok =
            x::parseX(badEntry, parsed, perr) && x::loadUses(entryPath, parsed, book, diags);
        if (ok || diags.empty() ||
            diags.front().message.find("只能写 let / fn / template") == std::string::npos) {
            fail("use 只许声明", diags.empty() ? "没报错" : diags.front().message);
        } else if (diags.front().line != 1) {
            fail("use 只许声明", "诊断没落在 use 行：" + std::to_string(diags.front().line));
        } else {
            pass("use 只许声明（节点被拒、报在 use 行）");
        }
    }

    // 4. 找不到库文件 / 后缀不对，都要有明确提示。
    {
        x::Scene parsed;
        v1::ParseError perr;
        x::SourceBook book;
        std::vector<x::Diag> diags;
        const std::string missing = "use \"x-selftest-missing.mfdecl\"\n";
        bool ok = x::parseX(missing, parsed, perr) && x::loadUses(entryPath, parsed, book, diags);
        if (ok || diags.empty() || diags.front().message.find("读不了库文件") == std::string::npos) {
            fail("use 找不到库文件", diags.empty() ? "没报错" : diags.front().message);
        } else {
            pass("use 找不到库文件");
        }
    }
    {
        x::Scene parsed;
        v1::ParseError perr;
        x::SourceBook book;
        std::vector<x::Diag> diags;
        const std::string wrongExt = "use \"x-selftest-lib.txt\"\n";
        bool ok = x::parseX(wrongExt, parsed, perr) && x::loadUses(entryPath, parsed, book, diags);
        if (ok || diags.empty() || diags.front().message.find(".mfdecl") == std::string::npos) {
            fail("use 后缀校验", diags.empty() ? "没报错" : diags.front().message);
        } else {
            pass("use 后缀校验（只收 .mfdecl）");
        }
    }

    fs::remove(lib, ec);
    fs::remove(badLib, ec);
}

void expectSetValueSurgery() {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories("out", ec);
    const std::string file = (fs::path("out") / "x-selftest-surgery.xmfscene").string();

    const auto write = [&](const std::string& text) {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        return static_cast<bool>(out);
    };
    const auto read = [&]() {
        std::ifstream in(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    };

    const std::string staticSource =
        "global { .canvas = (100, 100) .duration = 1 }\n"
        "rect card {\n"
        "  .place.at = (0, 0)\n"
        "  .place.size = (10, 10)\n"
        "  .paint.color = fg\n"
        "}\n";
    if (!write(staticSource)) {
        fail("x set-value 手写节点", "写临时文件失败");
        return;
    }
    std::string error;
    if (!x::setValueInFile(file, "global.duration", "3", error)) {
        fail("x set-value 手写节点", "改值失败：" + error);
        fs::remove(file, ec);
        return;
    }
    const std::string after = read();
    if (after.find(".duration = 3") == std::string::npos) {
        fail("x set-value 手写节点", "文件里没看到新值");
    } else {
        pass("x set-value 手写节点");
    }

    const std::string repeatSource =
        "repeat 2 as i {\n"
        "  rect r$i {\n"
        "    .place.at = (i * 10, 0)\n"
        "    .place.size = (10, 10)\n"
        "    .paint.color = fg\n"
        "  }\n"
        "}\n";
    if (!write(repeatSource)) {
        fail("x set-value 生成节点拒绝", "写临时文件失败");
        fs::remove(file, ec);
        return;
    }
    error.clear();
    if (!x::setValueInFile(file, "r0.paint.color", "accent", error)) {
        fail("x set-value 生成节点改源", "改值失败：" + error);
        fs::remove(file, ec);
        return;
    }
    const std::string changedRepeat = read();
    if (changedRepeat.find(".paint.color = accent") == std::string::npos) {
        fail("x set-value 生成节点改源", "repeat 源里的 color 没改");
    } else {
        pass("x set-value 生成节点改源");
    }

    const std::string keySource =
        "global { .canvas = (100, 100) .duration = 2 }\n"
        "rect card {\n"
        "  .place.at = (0, 0)\n"
        "  .place.size = (10, 10)\n"
        "  .paint.color = fg\n"
        "  .stack.alpha = { @0 0; @2 1; }\n"
        "}\n";
    if (!write(keySource)) {
        fail("x set-key 手写节点", "写临时文件失败");
        fs::remove(file, ec);
        return;
    }
    error.clear();
    if (!x::moveKeyframeInFile(file, "card.stack.alpha", 1, 1.5, error)) {
        fail("x set-key 手写节点", "移关键帧失败：" + error);
        fs::remove(file, ec);
        return;
    }
    const std::string keyAfter = read();
    if (keyAfter.find("@1.5 1") == std::string::npos) {
        fail("x set-key 手写节点", "文件里没看到 @1.5 1");
    } else {
        pass("x set-key 手写节点");
    }

    const std::string keyRepeat =
        "repeat 2 as i {\n"
        "  rect r$i {\n"
        "    .place.at = (i * 10, 0)\n"
        "    .place.size = (10, 10)\n"
        "    .paint.color = fg\n"
        "    .stack.alpha = { @0 0; @2 1; }\n"
        "  }\n"
        "}\n";
    if (!write(keyRepeat)) {
        fail("x set-key 生成节点拒绝", "写临时文件失败");
        fs::remove(file, ec);
        return;
    }
    error.clear();
    if (!x::moveKeyframeInFile(file, "r0.stack.alpha", 1, 1.5, error)) {
        fail("x set-key 生成节点改源", "移关键帧失败：" + error);
        fs::remove(file, ec);
        return;
    }
    const std::string keyRepeatAfter = read();
    if (keyRepeatAfter.find("@1.5 1") == std::string::npos) {
        fail("x set-key 生成节点改源", "repeat 源里没看到 @1.5 1");
    } else {
        pass("x set-key 生成节点改源");
    }
    fs::remove(file, ec);
}

void expectFmtIdempotent() {    std::string source;
    std::string error;
    if (!v1::loadSceneSource("design\\m-case\\fourier-square.mfscene", source, error)) {
        fail("--fmt 幂等", "读不出 m 参考：" + error);
        return;
    }
    v1::Scene a;
    v1::ParseError perr;
    if (!v1::parseScene(source, a, perr)) {
        fail("--fmt 幂等", "m 解析失败：" + perr.message);
        return;
    }
    const std::string once = x::printScene(a);
    v1::Scene b;
    if (!v1::parseScene(once, b, perr)) {
        fail("--fmt 幂等", "打印结果解析失败：" + perr.message);
        return;
    }
    const std::string twice = x::printScene(b);
    if (once != twice) {
        fail("--fmt 幂等", "第二次打印和第一次不同");
        return;
    }
    pass("--fmt 幂等");
}

bool loadAcceptance(std::string& source, std::string& error) {
    return v1::loadSceneSource("design\\x-layer\\fourier-square.xmfscene", source, error);
}

void expectMRejectsDollar() {
    v1::Scene scene;
    v1::ParseError perr;
    if (!v1::parseScene("rect r$i { .place.at = (0, 0) .place.size = (1, 1) "
                        ".paint.color = fg }\n",
                        scene, perr)) {
        if (perr.message.find("不认识的字符 '$'") != std::string::npos) {
            pass("m 仍然拒绝 $");
            return;
        }
        fail("m 仍然拒绝 $", "报错不是 $：" + perr.message);
        return;
    }
    fail("m 仍然拒绝 $", "m 竟然接受了 $");
}

void runAcceptance() {
    std::string source;
    std::string error;
    if (!loadAcceptance(source, error)) {
        fail("验收样本", "读不出：" + error);
        return;
    }
    v1::ParseError perr;
    x::Scene parsed;
    if (!x::parseX(source, parsed, perr)) {
        fail("验收样本", "解析：" + perr.message);
        return;
    }
    x::Result desugared;
    if (!x::desugar(parsed, desugared)) {
        fail("验收样本", "脱糖：" + firstMessage(desugared));
        return;
    }
    v1::LinkResult link;
    if (!v1::linkScene(desugared.scene, link)) {
        fail("验收样本", "链接失败");
        return;
    }
    const int nodes = desugared.scene.countNodes();
    const int attrs = desugared.scene.countAttrs();
    const int tables = desugared.scene.countTables();
    if (nodes != 56 || attrs != 315 || tables != 30) {
        fail("验收样本", "计数 " + std::to_string(nodes) + "/" + std::to_string(attrs) + "/" +
                             std::to_string(tables) + "，期望 56/315/30");
        return;
    }
    pass("验收样本 56/315/30");
}

}  // namespace

int runSelfTestX() {
    std::printf("== x 自检 ==\n");

    // ---- let ----
    expectOk("let 常量",
             "let a = 10\n"
             "rect r { .place.at = (0, 0) .place.size = (a, a) .paint.color = fg }\n");
    expectError("let 前向引用",
                "rect r { .place.at = (0, 0) .place.size = (a, a) .paint.color = fg }\n"
                "let a = 10\n",
                "定义之前");
    expectError("let 重名", "let a = 1\nlet a = 2\n", "重复");
    expectError("let 遮蔽内置", "let t = 1\n", "内置");
    expectOk("let 帧表（两份副本）",
             "let a = { @0 0; @1 1; }\n"
             "text x { .place.at = (0, 0) .format = \"{v}\" .value = 0 .paint.color = fg "
             ".stack.alpha = a }\n"
             "text y { .place.at = (0, 0) .format = \"{v}\" .value = 0 .paint.color = fg "
             ".stack.alpha = a }\n",
             2);
    expectError("列表 let 不能当值",
                "let a = [1, 2]\n"
                "text x { .place.at = (0, 0) .format = \"{v}\" .value = a .paint.color = fg }\n",
                "列表");
    expectOk("let 颜色 + 向量",
             "let c = rgba(255, 0, 0, 1)\n"
             "let vec = (10, 20)\n"
             "rect r { .place.at = (0, 0) .place.size = vec .paint.color = c }\n");

    // ---- fn ----
    expectOk("fn 基本",
             "fn f(x) = x + 1\n"
             "rect r { .place.at = (0, 0) .place.size = (f(1), f(2)) .paint.color = fg }\n");
    expectError("fn 参数个数",
                "fn f(x) = x + 1\n"
                "rect r { .place.at = (0, 0) .place.size = (f(1, 2), f(2)) .paint.color = fg }\n",
                "参数");
    expectError("fn 进 @ 但含 t",
                "fn f(x) = x + t\n"
                "text x { .place.at = (0, 0) .format = \"{v}\" .value = { @0 0; @(f(1)) 1; } "
                ".paint.color = fg }\n",
                "常量");
    expectError("fn 遮蔽内置",
                "fn f(t) = t + 1\n", "内置");
    expectOk("fn 返回向量",
             "fn pair(x) = (x, x + 1)\n"
             "path p { .count = 2 .point = pair(u) .paint.stroke = fg .paint.width = 1 }\n");

    // ---- repeat ----
    expectOk("repeat 计数",
             "repeat 3 as i {\n"
             "  line l$i { .place.from = (0, i) .place.to = (10, i) .paint.color = fg "
             ".paint.width = 1 }\n"
             "}\n",
             3);
    expectError("repeat 名字缺 $",
                "repeat 3 as i {\n"
                "  line l { .place.from = (0, 0) .place.to = (10, 0) .paint.color = fg "
                ".paint.width = 1 }\n"
                "}\n",
                "必须含 $i");
    expectError("repeat 嵌套",
                "repeat 2 as i {\n"
                "  repeat 2 as j { line l$i$j { .place.from = (0, 0) .place.to = (1, 1) "
                ".paint.color = fg .paint.width = 1 } }\n"
                "}\n",
                "不能嵌套");
    expectOk("repeat 值列表",
             "repeat [1, 3] as n, i {\n"
             "  line l$i { .place.from = (n, 0) .place.to = (n, 10) .paint.color = fg "
             ".paint.width = 1 }\n"
             "}\n",
             2);
    expectOk("repeat 局部 let",
             "repeat 2 as i {\n"
             "  let h = 10 + i\n"
             "  rect r$i { .place.at = (0, 0) .place.size = (h, h) .paint.color = fg }\n"
             "}\n",
             2);
    expectError("局部 let 不能在节点后",
                "repeat 2 as i {\n"
                "  rect r$i { .place.at = (0, 0) .place.size = (1, 1) .paint.color = fg }\n"
                "  let h = 1\n"
                "}\n",
                "所有节点前面");
    expectOk("局部 let 进 @ 键",
             "repeat 2 as i {\n"
             "  let ts = 1 + i\n"
             "  line l$i { .place.from = (0, i) .place.to = (10, i) .paint.color = fg "
             ".paint.width = 1 .stack.alpha = { @(ts) 0; @(ts + 1) 1; } }\n"
             "}\n",
             2);
    expectOk("fn 进 repeat 计数",
             "fn n() = 2\n"
             "repeat n() as i {\n"
             "  line l$i { .place.from = (0, i) .place.to = (10, i) .paint.color = fg "
             ".paint.width = 1 }\n"
             "}\n",
             2);
    expectOk("fn 进列表项",
             "fn n(x) = x\n"
             "repeat [n(1), n(2)] as v, i {\n"
             "  line l$i { .place.from = (v, 0) .place.to = (v, 10) .paint.color = fg "
             ".paint.width = 1 }\n"
             "}\n",
             2);
    expectError("let 不能跨行", "let a = (1 +\n2)\n", "一行");
    expectError("repeat 值/下标同名",
                "repeat [1, 2] as i, i {\n"
                "  line l$i { .place.from = (0, 0) .place.to = (1, 1) .paint.color = fg "
                ".paint.width = 1 }\n"
                "}\n",
                "不能同名");
    expectLinkError("repeat 轮次注记",
                    "repeat 2 as i {\n"
                    "  rect r$i { .place.at = (0, 0) .place.size = (1, 1) .paint.color = fg "
                    ".paint.nope = 1 }\n"
                    "}\n",
                    "repeat 第 1 轮，i=0");
    expectEvalOrigin();

    // ---- template / inherit ----
    expectOk("template 默认值",
             "template panel rect (w = 100, h = 50, c = bgAlt) {\n"
             "  .place.size = (w, h)\n"
             "  .paint.color = c\n"
             "}\n"
             "inherit panel card { .place.at = (0, 0) }\n",
             1);
    expectOk("template 传参",
             "template panel rect (w = 100, h = 50, c = bgAlt) {\n"
             "  .place.size = (w, h)\n"
             "  .paint.color = c\n"
             "}\n"
             "inherit panel card (200, 120, accent) { .place.at = (0, 0) }\n",
             1);
    expectOk("template 默认引用前参",
             "template panel rect (w = 200, h = w / 2) {\n"
             "  .place.size = (w, h)\n"
             "  .paint.color = fg\n"
             "}\n"
             "inherit panel card { .place.at = (0, 0) }\n",
             1);
    expectError("template 缺参数",
                "template panel rect (w) {\n"
                "  .place.size = (w, 10)\n"
                "  .paint.color = fg\n"
                "}\n"
                "inherit panel card { .place.at = (0, 0) }\n",
                "缺参数");
    expectError("template 多参数",
                "template panel rect (w = 1) {\n"
                "  .place.size = (w, 10)\n"
                "  .paint.color = fg\n"
                "}\n"
                "inherit panel card (1, 2) { .place.at = (0, 0) }\n",
                "最多");
    expectError("template 前向",
                "inherit panel card { .place.at = (0, 0) }\n"
                "template panel rect (w = 1) {\n"
                "  .place.size = (w, 10)\n"
                "  .paint.color = fg\n"
                "}\n",
                "定义之前");
    expectError("template 重名",
                "template panel rect (w = 1) { .place.size = (w, 10) .paint.color = fg }\n"
                "template panel rect (w = 1) { .place.size = (w, 10) .paint.color = fg }\n",
                "重复");
    expectError("template 参数遮蔽",
                "template panel rect (t = 1) { .place.size = (t, 10) .paint.color = fg }\n",
                "内置");
    expectError("inherit 缺名字",
                "template panel rect (w = 1) { .place.size = (w, 10) .paint.color = fg }\n"
                "inherit panel { }\n",
                "实例节点名");
    expectOk("inherit 在 repeat",
             "template panel rect (w = 10, h = 10) {\n"
             "  .place.size = (w, h)\n"
             "  .paint.color = fg\n"
             "}\n"
             "repeat 2 as i {\n"
             "  inherit panel card$i (10 + i, 10) { .place.at = (i * 20, 0) }\n"
             "}\n",
             2);
    expectOk("inherit 子节点",
             "template panel group (a = 1) {\n"
             "  .place.at = (0, 0)\n"
             "  .stack.alpha = a\n"
             "}\n"
             "inherit panel root {\n"
             "  text t { .place.at = (0, 0) .format = \"{v}\" .value = 0 "
             ".paint.color = fg }\n"
             "}\n",
             2);
    expectOk("inherit 嵌套",
             "template outer group (a = 1) {\n"
             "  .place.at = (0, 0)\n"
             "  .stack.alpha = a\n"
             "}\n"
             "template inner rect (w = 10) {\n"
             "  .place.size = (w, w)\n"
             "  .paint.color = fg\n"
             "}\n"
             "inherit outer root {\n"
             "  inherit inner child (20) { .place.at = (10, 10) }\n"
             "}\n",
             2);
    expectStructural("template 结构",
                     "template card rect (w = 100, h = 60) {\n"
                     "  .place.size = (w, h)\n"
                     "  .paint.color = fg\n"
                     "  text title { .place.at = (w / 2, 10) .type.fontSize = 12 "
                     ".text = \"x\" .paint.color = fg }\n"
                     "}\n"
                     "inherit card back { .place.at = (0, 0) }\n",
                     2, {"back", "back_title"});
    expectStructural("template 结构 repeat",
                     "template card rect (w = 100, h = 60) {\n"
                     "  .place.size = (w, h)\n"
                     "  .paint.color = fg\n"
                     "  text title { .place.at = (w / 2, 10) .type.fontSize = 12 "
                     ".text = \"x\" .paint.color = fg }\n"
                     "}\n"
                     "repeat 2 as i {\n"
                     "  inherit card card$i { .place.at = (i * 10, 0) }\n"
                     "}\n",
                     4, {"card0", "card0_title", "card1", "card1_title"});
    expectStructural("template 结构 nested",
                     "template outer group {\n"
                     "  .place.at = (0, 0)\n"
                     "  group badge {\n"
                     "    .place.at = (0, 0)\n"
                     "    ellipse dot { .place.at = (0, 0) .place.size = (10, 10) "
                     ".paint.color = fg }\n"
                     "  }\n"
                     "}\n"
                     "inherit outer root { }\n",
                     3, {"root", "root_badge", "root_badge_dot"});
    expectError("template 结构缺名",
                "template card rect {\n"
                "  .place.size = (10, 10)\n"
                "  .paint.color = fg\n"
                "  text { .place.at = (0, 0) .text = \"x\" .paint.color = fg }\n"
                "}\n"
                "inherit card back { .place.at = (0, 0) }\n",
                "必须有名字");
    expectError("template 体 x 语句",
                "template card rect {\n"
                "  .place.size = (10, 10)\n"
                "  .paint.color = fg\n"
                "  repeat 2 as i { rect r$i { .place.size = (1, 1) .paint.color = fg } }\n"
                "}\n",
                "x 语句");
    expectError("template 体 global",
                "template card rect {\n"
                "  .place.size = (10, 10)\n"
                "  .paint.color = fg\n"
                "  global { .canvas = (100, 100) }\n"
                "}\n"
                "inherit card back { .place.at = (0, 0) }\n",
                "不能有 global");
    expectError("template 结构撞名",
                "template card rect {\n"
                "  .place.size = (10, 10)\n"
                "  .paint.color = fg\n"
                "  text title { .place.at = (0, 0) .text = \"x\" .paint.color = fg }\n"
                "}\n"
                "inherit card back {\n"
                "  .place.at = (0, 0)\n"
                "  text back_title { .place.at = (0, 0) .text = \"y\" .paint.color = fg }\n"
                "}\n",
                "重复");
    expectChildText("模板子节点覆盖",
                    "template card rect (w = 100, h = 60) {\n"
                    "  .place.size = (w, h)\n"
                    "  .paint.color = fg\n"
                    "  text title { .place.at = (0, 0) .type.fontSize = 12 "
                    ".text = \"old\" .paint.color = fg }\n"
                    "}\n"
                    "inherit card back {\n"
                    "  .place.at = (0, 0)\n"
                    "  text title { .text = \"new\" }\n"
                    "}\n",
                    "back_title", "new");
    expectChildText("模板子节点嵌套覆盖",
                    "template card rect (w = 100, h = 60) {\n"
                    "  .place.size = (w, h)\n"
                    "  .paint.color = fg\n"
                    "  group box {\n"
                    "    .place.at = (0, 0)\n"
                    "    text label { .place.at = (0, 0) .text = \"old\" "
                    ".paint.color = fg }\n"
                    "  }\n"
                    "}\n"
                    "inherit card back {\n"
                    "  .place.at = (0, 0)\n"
                    "  group box { text label { .text = \"new\" } }\n"
                    "}\n",
                    "back_box_label", "new");
    expectStructural("模板子节点新增",
                     "template card rect (w = 100, h = 60) {\n"
                     "  .place.size = (w, h)\n"
                     "  .paint.color = fg\n"
                     "  text title { .place.at = (0, 0) .text = \"old\" .paint.color = fg }\n"
                     "}\n"
                     "inherit card back {\n"
                     "  .place.at = (0, 0)\n"
                     "  text extra { .place.at = (0, 20) .text = \"x\" .paint.color = fg }\n"
                     "}\n",
                     3, {"back", "back_title", "extra"});
    expectStructural("模板子节点覆盖 repeat",
                     "template card rect (w = 100, h = 60) {\n"
                     "  .place.size = (w, h)\n"
                     "  .paint.color = fg\n"
                     "  text title { .place.at = (0, 0) .text = \"old\" .paint.color = fg }\n"
                     "}\n"
                     "repeat 2 as i {\n"
                     "  inherit card card$i {\n"
                     "    .place.at = (i * 10, 0)\n"
                     "    text title { .text = \"new\" }\n"
                     "  }\n"
                     "}\n",
                     4, {"card0", "card0_title", "card1", "card1_title"});
    expectError("模板子节点覆盖类型",
                "template card rect (w = 100, h = 60) {\n"
                "  .place.size = (w, h)\n"
                "  .paint.color = fg\n"
                "  text title { .place.at = (0, 0) .text = \"old\" .paint.color = fg }\n"
                "}\n"
                "inherit card back {\n"
                "  .place.at = (0, 0)\n"
                "  rect title { .place.at = (0, 0) .place.size = (1, 1) .paint.color = fg }\n"
                "}\n",
                "类型");
    expectError("模板子节点覆盖新增",
                "template card rect (w = 100, h = 60) {\n"
                "  .place.size = (w, h)\n"
                "  .paint.color = fg\n"
                "  text title { .place.at = (0, 0) .text = \"old\" .paint.color = fg }\n"
                "}\n"
                "inherit card back {\n"
                "  .place.at = (0, 0)\n"
                "  text title {\n"
                "    .text = \"new\"\n"
                "    text extra { .place.at = (0, 0) .text = \"x\" .paint.color = fg }\n"
                "  }\n"
                "}\n",
                "不能新增子节点");
    expectInheritOverride();
    expectSetValueSurgery();
    checkUseLibrary();

    expectFmtIdempotent();
    expectMRejectsDollar();
    runAcceptance();
    expectAcceptanceDrawList();

    std::printf("%s：%d 个检查，%d 个失败\n", g_fail == 0 ? "PASS" : "FAIL", g_pass + g_fail,
                g_fail);
    return g_fail == 0 ? 0 : 1;
}

}  // namespace mf
