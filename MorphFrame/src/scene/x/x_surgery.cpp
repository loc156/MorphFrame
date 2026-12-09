#include "scene/x/x_surgery.hpp"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "scene/v1/v1_dump.hpp"
#include "scene/v1/v1_link.hpp"
#include "scene/v1/v1_surgery.hpp"
#include "scene/x/x_desugar.hpp"
#include "scene/x/x_parser.hpp"

namespace mf {
namespace x {
namespace {

bool splitTarget(const std::string& target, std::string& node, std::string& attr, int& keyIndex,
                 std::string& error) {
    std::string rest = target;
    keyIndex = -1;
    const std::size_t at = rest.find('@');
    if (at != std::string::npos) {
        keyIndex = std::atoi(rest.c_str() + at + 1);
        rest = rest.substr(0, at);
    }
    const std::size_t dot = rest.find('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 >= rest.size()) {
        error = "写法是 <节点名>.<属性路径>[@关键帧序号]，例如 `--set-value title.paint.color ink`";
        return false;
    }
    node = rest.substr(0, dot);
    attr = rest.substr(dot + 1);
    return true;
}

const v1::Attr* findAttr(const std::vector<v1::Attr>& attrs, const std::string& attrPath,
                         std::string& error) {
    for (const v1::Attr& a : attrs) {
        if (a.pathText() == attrPath) return &a;
    }
    std::vector<const v1::Attr*> candidates;
    for (const v1::Attr& a : attrs) {
        if (!a.path.empty() && a.path.back() == attrPath) candidates.push_back(&a);
    }
    if (candidates.size() == 1) return candidates.front();
    if (candidates.empty()) {
        error = "节点上没有属性 `" + attrPath + "`";
        return nullptr;
    }
    std::string list;
    for (const v1::Attr* a : candidates) {
        if (!list.empty()) list += " / ";
        list += a->pathText();
    }
    error = "`" + attrPath + "` 有多个候选，请写全：" + list;
    return nullptr;
}

// 只在**手写节点**里找：repeat / template / inherit 的 body 不递归。
const Stmt* findSourceNode(const std::vector<StmtPtr>& nodes, const std::string& name) {
    for (const StmtPtr& stmt : nodes) {
        if (!stmt || stmt->kind != Stmt::Kind::Node) continue;
        const std::string effective = stmt->type == "global" && stmt->name.empty()
                                          ? std::string("global")
                                          : stmt->name;
        if (effective == name) return stmt.get();
        if (const Stmt* hit = findSourceNode(stmt->children, name)) return hit;
    }
    return nullptr;
}

std::size_t nextCodepoint(const std::string& text, std::size_t i) {
    if (i >= text.size()) return text.size();
    const unsigned char c = static_cast<unsigned char>(text[i]);
    std::size_t n = 1;
    if ((c & 0xE0) == 0xC0) {
        n = 2;
    } else if ((c & 0xF0) == 0xE0) {
        n = 3;
    } else if ((c & 0xF8) == 0xF0) {
        n = 4;
    }
    return std::min(text.size(), i + n);
}

std::vector<std::size_t> lineStarts(const std::string& text) {
    std::vector<std::size_t> starts{0};
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\n') starts.push_back(i + 1);
    }
    return starts;
}

bool byteOf(const std::string& text, const std::vector<std::size_t>& starts, int line, int col,
            std::size_t& out) {
    if (line < 1 || static_cast<std::size_t>(line) > starts.size() || col < 1) return false;
    std::size_t i = starts[static_cast<std::size_t>(line - 1)];
    while (col > 1 && i < text.size() && text[i] != '\n') {
        i = nextCodepoint(text, i);
        --col;
    }
    if (col != 1) return false;
    out = i;
    return true;
}

bool replaceSpan(const std::string& source, const v1::SourceSpan& span, const std::string& newText,
                 std::string& updated, std::string& error) {
    const std::vector<std::size_t> starts = lineStarts(source);
    std::size_t begin = 0;
    std::size_t end = 0;
    if (!byteOf(source, starts, span.line, span.col, begin) ||
        !byteOf(source, starts, span.endLine, span.endCol, end)) {
        error = "值的源码位置找不到（内部错误）";
        return false;
    }
    if (end < begin || end > source.size()) {
        error = "值的源码区间为空（内部错误）";
        return false;
    }
    end = nextCodepoint(source, end);
    if (end <= begin) {
        error = "值的源码区间为空（内部错误）";
        return false;
    }
    updated = source.substr(0, begin) + newText + source.substr(end);
    return true;
}

bool hadBom(const std::string& path) {
    FILE* probe = nullptr;
    if (fopen_s(&probe, path.c_str(), "rb") != 0 || probe == nullptr) return false;
    unsigned char head[3] = {0, 0, 0};
    const std::size_t got = std::fread(head, 1, 3, probe);
    std::fclose(probe);
    return got == 3 && head[0] == 0xEF && head[1] == 0xBB && head[2] == 0xBF;
}

bool writeSource(const std::string& path, const std::string& source, bool bom, std::string& error) {
    FILE* file = nullptr;
    if (fopen_s(&file, path.c_str(), "wb") != 0 || file == nullptr) {
        error = "写文件失败：" + path;
        return false;
    }
    if (bom) std::fwrite("\xEF\xBB\xBF", 1, 3, file);
    std::fwrite(source.data(), 1, source.size(), file);
    std::fclose(file);
    return true;
}

}  // namespace

bool setValueInFile(const std::string& path, const std::string& target, const std::string& newText,
                    std::string& error) {
    std::string source;
    if (!v1::loadSceneSource(path, source, error)) return false;

    Scene parsed;
    v1::ParseError parseError;
    if (!parseX(source, parsed, parseError)) {
        error = v1::formatDiagnostic(path, source, parseError.line, parseError.col,
                                     parseError.message);
        return false;
    }
    Result desugared;
    if (!desugar(parsed, desugared)) {
        if (desugared.diags.empty()) {
            error = "x 脱糖失败";
        } else {
            const Diag& d = desugared.diags.front();
            error = v1::formatDiagnostic(path, source, d.line, d.col, d.message);
        }
        return false;
    }
    v1::LinkResult link;
    if (!v1::linkScene(desugared.scene, link)) {
        error = v1::formatLinkReport(link, path, &source);
        return false;
    }

    std::string nodeName;
    std::string attrPath;
    int keyIndex = -1;
    if (!splitTarget(target, nodeName, attrPath, keyIndex, error)) return false;

    const v1::Node* node = v1::findNodeByName(desugared.scene, nodeName);
    if (node == nullptr) {
        error = "场景里没有节点 `" + nodeName + "`";
        return false;
    }
    if (!node->origin.empty()) {
        error = "`" + nodeName + "` 是 repeat / template / inherit 生成的节点（" + node->origin +
                "）；第一版 --set-value 只改手写节点";
        return false;
    }
    const v1::Attr* liveAttr = findAttr(node->attrs, attrPath, error);
    if (liveAttr == nullptr) return false;
    (void)liveAttr;

    const Stmt* sourceNode = findSourceNode(parsed.stmts, nodeName);
    if (sourceNode == nullptr) {
        error = "在 x 源码里找不到手写节点 `" + nodeName + "`";
        return false;
    }
    const v1::Attr* sourceAttr = findAttr(sourceNode->attrs, attrPath, error);
    if (sourceAttr == nullptr) return false;

    v1::SourceSpan span;
    v1::SpanMode mode = v1::SpanMode::Value;
    if (keyIndex >= 0) {
        if (sourceAttr->value.kind != v1::ValueSource::Kind::Table) {
            error = "`" + target + "` 不是帧表，去掉 @序号 再改";
            return false;
        }
        if (keyIndex >= static_cast<int>(sourceAttr->value.keys.size())) {
            error = "`" + sourceAttr->pathText() + "` 只有 " +
                    std::to_string(sourceAttr->value.keys.size()) + " 个关键帧（序号从 0 起）";
            return false;
        }
        const v1::Key& key = sourceAttr->value.keys[static_cast<std::size_t>(keyIndex)];
        if (!key.value) {
            error = "这个关键帧没有值（内部错误）";
            return false;
        }
        mode = v1::SpanMode::KeyValue;
        if (!v1::valueSpanInSource(source, key.value->line, key.value->col, mode, span, error))
            return false;
    } else {
        if (sourceAttr->value.kind == v1::ValueSource::Kind::Table) {
            error = "`" + sourceAttr->pathText() + "` 是帧表，请写成 " + target + "@<序号>";
            return false;
        }
        if (!v1::valueSpanInSource(source, sourceAttr->value.line, sourceAttr->value.col, mode,
                                   span, error))
            return false;
    }

    std::string updated;
    if (!replaceSpan(source, span, newText, updated, error)) return false;

    Scene reparsed;
    if (!parseX(updated, reparsed, parseError)) {
        error = "改完 x 解析失败，已放弃（文件没动）：" + parseError.message;
        return false;
    }
    Result redo;
    if (!desugar(reparsed, redo)) {
        error = "改完 x 脱糖失败，已放弃（文件没动）：" +
                (redo.diags.empty() ? std::string("未知错误") : redo.diags.front().message);
        return false;
    }
    v1::LinkResult relink;
    if (!v1::linkScene(redo.scene, relink)) {
        error = "改完链接失败，已放弃（文件没动）：" + v1::formatLinkReport(relink, path, &updated);
        return false;
    }

    const bool bom = hadBom(path);
    if (!writeSource(path, updated, bom, error)) return false;
    std::printf("x 改值：`%s` → `%s`（%s）\n", target.c_str(), newText.c_str(), path.c_str());
    return true;
}

bool moveKeyframeInFile(const std::string& path, const std::string& target, int keyIndex,
                        double newTime, std::string& error) {
    std::string source;
    if (!v1::loadSceneSource(path, source, error)) return false;

    Scene parsed;
    v1::ParseError parseError;
    if (!parseX(source, parsed, parseError)) {
        error = v1::formatDiagnostic(path, source, parseError.line, parseError.col,
                                     parseError.message);
        return false;
    }
    Result desugared;
    if (!desugar(parsed, desugared)) {
        error = desugared.diags.empty()
                    ? "x 脱糖失败"
                    : v1::formatDiagnostic(path, source, desugared.diags.front().line,
                                           desugared.diags.front().col,
                                           desugared.diags.front().message);
        return false;
    }
    v1::LinkResult link;
    if (!v1::linkScene(desugared.scene, link)) {
        error = v1::formatLinkReport(link, path, &source);
        return false;
    }

    std::string nodeName;
    std::string attrPath;
    int ignored = -1;
    if (!splitTarget(target, nodeName, attrPath, ignored, error)) return false;

    const v1::Node* node = v1::findNodeByName(desugared.scene, nodeName);
    if (node == nullptr) {
        error = "场景里没有节点 `" + nodeName + "`";
        return false;
    }
    if (!node->origin.empty()) {
        error = "`" + nodeName + "` 是 repeat / template / inherit 生成的节点；"
                "第一版 --set-key 只改手写节点";
        return false;
    }
    const Stmt* sourceNode = findSourceNode(parsed.stmts, nodeName);
    if (sourceNode == nullptr) {
        error = "在 x 源码里找不到手写节点 `" + nodeName + "`";
        return false;
    }
    const v1::Attr* sourceAttr = findAttr(sourceNode->attrs, attrPath, error);
    if (sourceAttr == nullptr) return false;
    if (sourceAttr->value.kind != v1::ValueSource::Kind::Table) {
        error = "`" + sourceAttr->pathText() + "` 不是帧表，没有关键帧可挪";
        return false;
    }
    if (keyIndex < 0 || keyIndex >= static_cast<int>(sourceAttr->value.keys.size())) {
        error = "`" + sourceAttr->pathText() + "` 只有 " +
                std::to_string(sourceAttr->value.keys.size()) + " 个关键帧（序号从 0 起）";
        return false;
    }
    const v1::Key& key = sourceAttr->value.keys[static_cast<std::size_t>(keyIndex)];
    if (!key.time) {
        error = "这个关键帧没有时间（内部错误）";
        return false;
    }

    v1::SourceSpan span;
    if (!v1::valueSpanInSource(source, key.time->line, key.time->col, v1::SpanMode::Word, span,
                               error))
        return false;
    char buffer[64];
    std::snprintf(buffer, sizeof buffer, "%g", newTime);
    std::string updated;
    if (!replaceSpan(source, span, buffer, updated, error)) return false;

    Scene reparsed;
    if (!parseX(updated, reparsed, parseError)) {
        error = "改完 x 解析失败，已放弃（文件没动）：" + parseError.message;
        return false;
    }
    Result redo;
    if (!desugar(reparsed, redo)) {
        error = "改完 x 脱糖失败，已放弃（文件没动）：" +
                (redo.diags.empty() ? std::string("未知错误") : redo.diags.front().message);
        return false;
    }
    v1::LinkResult relink;
    if (!v1::linkScene(redo.scene, relink)) {
        error = "改完链接失败，已放弃（文件没动）：" + v1::formatLinkReport(relink, path, &updated);
        return false;
    }

    const bool bom = hadBom(path);
    if (!writeSource(path, updated, bom, error)) return false;
    std::printf("x 移关键帧：`%s`[%d] → %g（%s）\n", target.c_str(), keyIndex, newTime,
                path.c_str());
    return true;
}

}  // namespace x
}  // namespace mf
