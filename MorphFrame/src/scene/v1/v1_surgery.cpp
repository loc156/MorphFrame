// ===========================================================================
// v1_surgery.cpp —— 改一个值 / 挪一个关键帧（只动源码里那一段）
// ===========================================================================

#include "scene/v1/v1_surgery.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "scene/v1/v1_ast.hpp"
#include "scene/v1/v1_dump.hpp"
#include "scene/v1/v1_link.hpp"
#include "scene/v1/v1_parser.hpp"

namespace mf {
namespace v1 {
namespace {

// ---------------------------------------------------------------------------
// 源码位置：v1 的词法按**码点**数列（中文算 1 列），这里要把 (行, 列) 换成字节偏移。
// ---------------------------------------------------------------------------
std::vector<std::size_t> lineStarts(const std::string& text) {
    std::vector<std::size_t> starts{0};
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\n') starts.push_back(i + 1);
    }
    return starts;
}

// 从 line 的行首走到第 col 个码点（1 起）。返回字节偏移；越界返回 npos。
std::size_t offsetOf(const std::string& text, const std::vector<std::size_t>& starts, int line,
                     int col) {
    if (line < 1 || static_cast<std::size_t>(line) > starts.size()) return std::string::npos;
    std::size_t i = starts[static_cast<std::size_t>(line - 1)];
    int codepoints = 1;
    while (i < text.size() && codepoints < col) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (c == '\n') return std::string::npos;  // 列超出了这一行
        // UTF-8：跳过整个码点
        std::size_t width = 1;
        if ((c & 0xE0) == 0xC0) width = 2;
        else if ((c & 0xF0) == 0xE0) width = 3;
        else if ((c & 0xF8) == 0xF0) width = 4;
        i += width;
        ++codepoints;
    }
    if (codepoints != col) return std::string::npos;
    return i;
}

// 一个值在源码里的字节区间 [begin, end)。
struct Range {
    std::size_t begin = 0;
    std::size_t end = 0;
    int line = 0;
};

// 帧表里一个键写成 `@2 1 easeInOut;` —— 缓动名是**这个键的**属性（§6），不是值的一部分。
// 扫描器只能按标点收尾（值本身可能是整个表达式 `2 * 3`），所以这儿把尾巴上的缓动词摘掉：
// 只有「最后一段是四个缓动名之一」时才摘，而且**值本身不能就是它** ——
// `{ @0 linear; }` 这种（枚举键值恰好叫 linear）要原样留着。
std::size_t dropTrailingEasing(const std::string& text, std::size_t begin, std::size_t end) {
    std::size_t wordBegin = end;
    while (wordBegin > begin) {
        const char c = text[wordBegin - 1];
        const bool ident = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        if (!ident) break;
        --wordBegin;
    }
    if (wordBegin == end || wordBegin == begin) return end;  // 没有词 / 整个值就是这个词
    const char sep = text[wordBegin - 1];
    if (sep != ' ' && sep != '\t') return end;  // 和值粘在一起（`x1`），不是独立的一个词
    Easing easing = Easing::None;
    if (!easingFromName(std::string_view(text).substr(wordBegin, end - wordBegin), easing)) return end;
    std::size_t cut = wordBegin - 1;
    while (cut > begin && (text[cut - 1] == ' ' || text[cut - 1] == '\t')) --cut;
    return cut;
}

// 从值的起点往后扫，找到它的结尾。规则就是解析器的那一套：
// 括号外遇到换行或 `}` 就结束；括号内可以跨行。字符串与 `#` 注释要跳过。
//
// Word 模式（关键帧的时间 / over 时长）额外要求「括号外遇到空白就停」——
// `@0 5;` 里时间和值是两个词。
bool findSpanFrom(const std::string& text, std::size_t begin, SpanMode mode, Range& out,
                  std::string& error) {
    const bool stopAtSpace = (mode == SpanMode::Word);
    std::size_t i = begin;
    int depth = 0;
    while (i < text.size()) {
        const char c = text[i];
        if (c == '"') {  // 字符串：v1 里不能跨行，跳到配对的引号
            ++i;
            while (i < text.size() && text[i] != '"' && text[i] != '\n') {
                if (text[i] == '\\' && i + 1 < text.size()) ++i;
                ++i;
            }
            if (i < text.size() && text[i] == '"') ++i;
            continue;
        }
        if (c == '#') {  // 行注释：跳到行尾（值一般不会带注释，稳妥起见还是跳过）
            while (i < text.size() && text[i] != '\n') ++i;
            continue;
        }
        // 括号外：换行 / 块尾 / 帧表里的分号都标志这个值到头了；
        // 关键帧的**时间**是个单独的词，遇到空白就结束（`@0 5;` 里时间是 0、值是 5）。
        if (depth == 0 && (c == '\n' || c == '}' || c == ';')) break;
        if (depth == 0 && stopAtSpace && (c == ' ' || c == '\t')) break;
        if (c == '(' || c == '[' || c == '{') ++depth;
        else if (c == ')' || c == ']' || c == '}') {
            if (depth > 0) --depth;
        }
        ++i;
    }
    while (i > begin && (text[i - 1] == ' ' || text[i - 1] == '\t' || text[i - 1] == '\r')) --i;
    if (mode == SpanMode::KeyValue) i = dropTrailingEasing(text, begin, i);
    if (i == begin) {
        error = "这个值是空的（内部错误）";
        return false;
    }
    out.begin = begin;
    out.end = i;
    return true;
}

// 从 (行, 列) 开始找一个值。列按码点算，所以先换成字节偏移。
bool findValueRange(const std::string& text, const std::vector<std::size_t>& starts, int line,
                    int col, SpanMode mode, Range& out, std::string& error) {
    const std::size_t begin = offsetOf(text, starts, line, col);
    if (begin == std::string::npos) {
        error = "值的源码位置找不到（内部错误）";
        return false;
    }
    if (!findSpanFrom(text, begin, mode, out, error)) return false;
    out.line = line;
    return true;
}

std::string slice(const std::string& text, const Range& range) {
    return text.substr(range.begin, range.end - range.begin);
}

// ---------------------------------------------------------------------------
// 在场景里找节点与属性
// ---------------------------------------------------------------------------
// 节点查找走 v1_ast 的 findNodeByName()：§4 的「匿名 global 默认名 global」那一条在里面，
// 所以 `--set-value global.canvas` 对 `global { … }`（没写名字）也成立。
// 默认名规则只有那一份，这里不再自己比名字。

// `attrPath` 可以写全（paint.color），也可以只写最后一段（color）。
const Attr* findAttr(const Node& node, const std::string& attrPath, std::string& error) {
    // pathText() 返回的是不带前导点的写法（`paint.color`）
    for (const Attr& a : node.attrs) {
        if (a.pathText() == attrPath) return &a;
    }
    // 只写最后一段时给一次机会：唯一候选就用它，多个候选列出来让人写全。
    std::vector<const Attr*> candidates;
    for (const Attr& a : node.attrs) {
        if (!a.path.empty() && a.path.back() == attrPath) candidates.push_back(&a);
    }
    if (candidates.size() == 1) return candidates.front();
    if (candidates.empty()) {
        error = "节点 `" + std::string(nodeRefName(node)) + "` 没有属性 `" + attrPath + "`";
        return nullptr;
    }
    std::string list;
    for (const Attr* a : candidates) {
        if (!list.empty()) list += " / ";
        list += "." + a->pathText();
    }
    error = "`" + attrPath + "` 有多个候选，请写全：" + list;
    return nullptr;
}

// 把 `<节点>.<属性>` 拆开：节点名里不会有 `.`，所以**第一个点**就是分界
// （属性路径本身可以有多个点，比如 paint.color）。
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

// ---------------------------------------------------------------------------
// 落盘：先解析一遍改后的文本，过了才写文件
// ---------------------------------------------------------------------------
bool commit(const std::string& path, const std::string& original, const std::string& updated,
            const std::string& before, const std::string& after, const std::string& what,
            std::string& error) {
    Scene scene;
    ParseError parseError;
    if (!parseScene(updated, scene, parseError)) {
        error = "改完解析失败，已放弃（文件没动）：第 " + std::to_string(parseError.line) + " 行 " +
                parseError.message;
        return false;
    }
    LinkResult link;
    if (!linkScene(scene, link)) {
        std::string first;
        for (const Diagnostic& d : link.diags) {
            if (d.severity == Severity::Error) {
                first = "第 " + std::to_string(d.line) + " 行 " + d.message;
                break;
            }
        }
        error = "改完链接不过，已放弃（文件没动）：" + first;
        return false;
    }
    if (updated == original) {
        std::printf("没变化：%s 已经是 `%s`\n", what.c_str(), before.c_str());
        return true;
    }

    // 原文件带 BOM 就照着写回去：读的时候 loadSceneSource 把 BOM 剥了（不然第一行认不出
    // 注释），写回去不补就等于「改一个值顺手删了 BOM」—— 「改完再改回去逐字节相同」
    // 这条验收在带 BOM 的场景上会静默失效。
    bool hadBom = false;
    {
        FILE* probe = nullptr;
        if (fopen_s(&probe, path.c_str(), "rb") == 0 && probe != nullptr) {
            unsigned char head[3] = {0, 0, 0};
            const std::size_t got = std::fread(head, 1, 3, probe);
            std::fclose(probe);
            hadBom = got == 3 && head[0] == 0xEF && head[1] == 0xBB && head[2] == 0xBF;
        }
    }

    FILE* file = nullptr;
    if (fopen_s(&file, path.c_str(), "wb") != 0 || file == nullptr) {
        error = "写不进去：" + path;
        return false;
    }
    if (hadBom) std::fwrite("\xEF\xBB\xBF", 1, 3, file);
    std::fwrite(updated.data(), 1, updated.size(), file);
    std::fclose(file);
    std::printf("`%s` → `%s`（%s）\n", before.c_str(), after.c_str(), what.c_str());
    return true;
}

}  // namespace

bool valueSpanInSource(const std::string& source, int line, int col, SpanMode mode, SourceSpan& out,
                       std::string& error) {
    const std::vector<std::size_t> starts = lineStarts(source);
    Range range;
    if (!findValueRange(source, starts, line, col, mode, range, error)) return false;

    out = SourceSpan{};
    out.line = line;
    out.col = col;
    // range.end 是开区间，而且一定落在码点边界上（扫描器只会停在 ASCII 的分隔符上）。
    const std::size_t lastByte = range.end - 1;
    std::size_t li = 0;
    while (li + 1 < starts.size() && starts[li + 1] <= lastByte) ++li;
    out.endLine = static_cast<int>(li) + 1;
    // endCol 是**闭区间**（= 最后一个码点所在的列），和编辑器那套 `applySpanText` /
    // 命中测试一致（它们都按 `byteInLine(endCol + 1)` 取右边界）。数的时候从 0 起：
    // 这里多算一格，双击改值就会连值后面那个字符一起框进去（曾经是 `1 easeInOut `）。
    int cp = 0;
    for (std::size_t i = starts[li]; i <= lastByte; ++i) {
        if ((static_cast<unsigned char>(source[i]) & 0xC0) != 0x80) ++cp;
    }
    out.endCol = cp;
    return true;
}

bool setValueInFile(const std::string& path, const std::string& target, const std::string& newText,
                    std::string& error) {
    std::string source;
    if (!loadSceneSource(path, source, error)) return false;

    Scene scene;
    ParseError parseError;
    if (!parseScene(source, scene, parseError)) {
        std::printf("%s", formatDiagnostic(path, source, parseError.line, parseError.col,
                                           "错误：" + parseError.message)
                              .c_str());
        return false;
    }

    std::string nodeName;
    std::string attrPath;
    int keyIndex = -1;
    if (!splitTarget(target, nodeName, attrPath, keyIndex, error)) return false;

    const Node* node = findNodeByName(scene, nodeName);
    if (node == nullptr) {
        error = "场景里没有节点 `" + nodeName + "`";
        return false;
    }
    const Attr* attr = findAttr(*node, attrPath, error);
    if (attr == nullptr) return false;

    int line = 0;
    int col = 0;
    if (keyIndex >= 0) {
        if (attr->value.kind != ValueSource::Kind::Table) {
            error = "`" + target + "` 不是帧表，去掉 @序号 再改";
            return false;
        }
        if (keyIndex >= static_cast<int>(attr->value.keys.size())) {
            error = "`" + attr->pathText() + "` 只有 " +
                    std::to_string(attr->value.keys.size()) + " 个关键帧（序号从 0 起）";
            return false;
        }
        const Key& key = attr->value.keys[static_cast<std::size_t>(keyIndex)];
        if (!key.value) {
            error = "这个关键帧没有值（内部错误）";
            return false;
        }
        line = key.value->line;
        col = key.value->col;
    } else {
        if (attr->value.kind == ValueSource::Kind::Table) {
            error = "`" + attr->pathText() + "` 是帧表，请写成 " + target + "@<序号>";
            return false;
        }
        line = attr->value.line;
        col = attr->value.col;
    }

    const std::vector<std::size_t> starts = lineStarts(source);
    Range range;
    // 键值按 KeyValue 扫：尾巴上的缓动名不算这个值（`@2 1 easeInOut;` 改的是 `1`）。
    const SpanMode mode = (keyIndex >= 0) ? SpanMode::KeyValue : SpanMode::Value;
    if (!findValueRange(source, starts, line, col, mode, range, error)) return false;

    const std::string before = slice(source, range);
    std::string updated = source;
    updated.replace(range.begin, range.end - range.begin, newText);
    return commit(path, source, updated, before, newText, target, error);
}

bool moveKeyframeInFile(const std::string& path, const std::string& nodeAndProp, int keyIndex,
                        double newTime, std::string& error) {
    std::string source;
    if (!loadSceneSource(path, source, error)) return false;

    Scene scene;
    ParseError parseError;
    if (!parseScene(source, scene, parseError)) {
        std::printf("%s", formatDiagnostic(path, source, parseError.line, parseError.col,
                                           "错误：" + parseError.message)
                              .c_str());
        return false;
    }

    std::string nodeName;
    std::string attrPath;
    int ignored = -1;
    if (!splitTarget(nodeAndProp, nodeName, attrPath, ignored, error)) return false;

    const Node* node = findNodeByName(scene, nodeName);
    if (node == nullptr) {
        error = "场景里没有节点 `" + nodeName + "`";
        return false;
    }
    const Attr* attr = findAttr(*node, attrPath, error);
    if (attr == nullptr) return false;
    if (attr->value.kind != ValueSource::Kind::Table) {
        error = "`" + attr->pathText() + "` 不是帧表，没有关键帧可挪";
        return false;
    }
    if (keyIndex < 0 || keyIndex >= static_cast<int>(attr->value.keys.size())) {
        error = "`" + attr->pathText() + "` 只有 " + std::to_string(attr->value.keys.size()) +
                " 个关键帧（序号从 0 起）";
        return false;
    }
    const Key& key = attr->value.keys[static_cast<std::size_t>(keyIndex)];
    if (!key.time) {
        error = "这个关键帧没有时间（内部错误）";
        return false;
    }

    const std::vector<std::size_t> starts = lineStarts(source);
    Range range;
    // 时间的起点用 `@` 的位置，然后**跳过 @**：这样 `@0` 和 `@(1 + 0.5)` 都成立。
    // （直接按表达式的位置扫，括号那种会从括号里面开始，替换出来就是半个表达式。）
    const std::size_t atOffset = offsetOf(source, starts, key.line, key.col);
    if (atOffset == std::string::npos) {
        error = "关键帧的源码位置找不到（内部错误）";
        return false;
    }
    const std::size_t timeBegin = atOffset + 1;
    if (!findSpanFrom(source, timeBegin, SpanMode::Word, range, error)) return false;
    range.line = key.line;

    char buffer[64];
    std::snprintf(buffer, sizeof buffer, "%g", newTime);
    const std::string before = slice(source, range);
    std::string updated = source;
    updated.replace(range.begin, range.end - range.begin, buffer);
    return commit(path, source, updated, before, buffer, nodeAndProp + "@" + std::to_string(keyIndex),
                  error);
}

}  // namespace v1
}  // namespace mf
