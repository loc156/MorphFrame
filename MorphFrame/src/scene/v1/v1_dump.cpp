// ===========================================================================
// v1_dump.cpp —— 树的文本化 + 诊断
// ===========================================================================

#include "scene/v1/v1_dump.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "scene/v1/v1_parser.hpp"
#include "text_util.hpp"

namespace mf {
namespace v1 {
namespace {

// ---------------------------------------------------------------------------
// 表达式 → 全括号前缀/中缀混合的文本
// ---------------------------------------------------------------------------
// 故意把每一层都括起来：`(+ 1 (* 2 t))`。好处是"优先级对不对"在 --ast 的输出里
// 一眼就能核 —— 括号位置就是语法树的形状，不用心算。
std::string exprText(const Expr& e);

std::string quote(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            default: out.push_back(c); break;
        }
    }
    out.push_back('"');
    return out;
}

std::string exprText(const Expr& e) {
    switch (e.kind) {
        case ExprKind::Number:
            return e.text;  // 原样：`1E-6` 不重新格式化（§11 的"保精度"精神）
        case ExprKind::String:
            return quote(e.text);
        case ExprKind::Ident:
            return e.text;
        case ExprKind::Call: {
            std::string s = e.text + "(";
            for (std::size_t i = 0; i < e.args.size(); ++i) {
                if (i > 0) s += ", ";
                s += exprText(*e.args[i]);
            }
            s.push_back(')');
            return s;
        }
        case ExprKind::Vector:
            if (e.args.size() == 2) return "(" + exprText(*e.args[0]) + ", " + exprText(*e.args[1]) + ")";
            return "(?)";
        case ExprKind::Field:
            return "(" + (e.a ? exprText(*e.a) : std::string("?")) + ")." +
                   (e.axis == FieldAxis::X ? "x" : "y");
        case ExprKind::Unary:
            return std::string("(") + unOpName(e.unOp) + " " +
                   (e.a ? exprText(*e.a) : std::string("?")) + ")";
        case ExprKind::Binary:
            return "(" + (e.a ? exprText(*e.a) : std::string("?")) + " " + binOpSymbol(e.binOp) +
                   " " + (e.b ? exprText(*e.b) : std::string("?")) + ")";
    }
    return "?";
}

std::string indentOf(int n) { return std::string(static_cast<std::size_t>(n), ' '); }

void dumpValue(const ValueSource& v, int indent, const std::string& pos, std::string& out) {
    const std::string pad = indentOf(indent);
    switch (v.kind) {
        case ValueSource::Kind::Expr:
            out += (v.expr ? exprText(*v.expr) : std::string("?")) + " " + pos + "\n";
            break;
        case ValueSource::Kind::List:
            out += "[" + std::to_string(v.items.size()) + " 项] " + pos + "\n";
            for (const ExprPtr& item : v.items) {
                out += pad + "  " + (item ? exprText(*item) : std::string("?")) + "\n";
            }
            break;
        case ValueSource::Kind::Table:
            out += "表[" + std::to_string(v.keys.size()) + "] " + pos + "\n";
            for (const Key& k : v.keys) {
                out += pad + "  @" + (k.time ? exprText(*k.time) : std::string("?"));
                out += " " + (k.value ? exprText(*k.value) : std::string("?"));
                if (k.over) out += " over " + exprText(*k.over);
                if (k.easing != Easing::None) out += std::string(" ") + easingName(k.easing);
                out += "\n";
            }
            break;
    }
}

void dumpNode(const Node& n, int depth, std::string& out) {
    const std::string pad = indentOf(depth * 2);
    out += pad + "node " + n.type;
    if (!n.name.empty()) out += " " + n.name;
    out += " @" + std::to_string(n.line) + ":" + std::to_string(n.col);
    if (!n.attrs.empty() || !n.children.empty()) {
        out += "  (" + std::to_string(n.attrs.size()) + " 条属性";
        if (!n.children.empty()) out += "、" + std::to_string(n.children.size()) + " 个子节点";
        out += ")";
    }
    out += "\n";

    for (const Attr& a : n.attrs) {
        out += pad + "  ." + a.pathText() + " = ";
        dumpValue(a.value, depth * 2 + 2,
                  "@" + std::to_string(a.line) + ":" + std::to_string(a.col), out);
    }
    for (const NodePtr& c : n.children) dumpNode(*c, depth + 1, out);
}

// ---------------------------------------------------------------------------
// 诊断：按**显示宽度**算列（中文占 2 列），窗口以出错列为中心
// ---------------------------------------------------------------------------
struct Glyph {
    std::string bytes;
    int width = 1;
};

// 粗略的东亚宽字符判定。够用了：诊断只要 ^ 别歪，不需要完整的 EastAsianWidth 表。
bool isWideCodePoint(unsigned int cp) {
    return (cp >= 0x1100 && cp <= 0x115F) || (cp >= 0x2E80 && cp <= 0x303E) ||
           (cp >= 0x3041 && cp <= 0x33FF) || (cp >= 0x3400 && cp <= 0x4DBF) ||
           (cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0xA000 && cp <= 0xA4CF) ||
           (cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0xF900 && cp <= 0xFAFF) ||
           (cp >= 0xFE30 && cp <= 0xFE6F) || (cp >= 0xFF00 && cp <= 0xFF60) ||
           (cp >= 0xFFE0 && cp <= 0xFFE6) || (cp >= 0x20000 && cp <= 0x3FFFD);
}

std::vector<Glyph> decodeLine(const std::string& line) {
    std::vector<Glyph> out;
    std::size_t i = 0;
    while (i < line.size()) {
        const unsigned char c = static_cast<unsigned char>(line[i]);
        int len = 1;
        if ((c & 0x80u) == 0) {
            len = 1;
        } else if ((c & 0xE0u) == 0xC0u) {
            len = 2;
        } else if ((c & 0xF0u) == 0xE0u) {
            len = 3;
        } else if ((c & 0xF8u) == 0xF0u) {
            len = 4;
        }
        if (i + static_cast<std::size_t>(len) > line.size()) len = 1;
        const std::string bytes = line.substr(i, static_cast<std::size_t>(len));

        if (c == '\t') {
            for (int k = 0; k < 4; ++k) out.push_back(Glyph{" ", 1});  // 制表符摊成 4 空格
        } else if (c == '\r') {
            // 丢掉
        } else {
            unsigned int cp = c;
            if (len == 2) {
                cp = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(bytes[1]) & 0x3Fu);
            } else if (len == 3) {
                cp = ((c & 0x0Fu) << 12) | ((static_cast<unsigned char>(bytes[1]) & 0x3Fu) << 6) |
                     (static_cast<unsigned char>(bytes[2]) & 0x3Fu);
            } else if (len == 4) {
                cp = ((c & 0x07u) << 18) | ((static_cast<unsigned char>(bytes[1]) & 0x3Fu) << 12) |
                     ((static_cast<unsigned char>(bytes[2]) & 0x3Fu) << 6) |
                     (static_cast<unsigned char>(bytes[3]) & 0x3Fu);
            }
            out.push_back(Glyph{bytes, isWideCodePoint(cp) ? 2 : 1});
        }
        i += static_cast<std::size_t>(len);
    }
    return out;
}

std::vector<std::string> splitLines(const std::string& source) {
    std::vector<std::string> lines;
    std::string cur;
    for (char c : source) {
        if (c == '\n') {
            lines.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    lines.push_back(cur);
    return lines;
}

}  // namespace

std::string dumpScene(const Scene& scene, const std::string& pathForHeader) {
    std::string out;
    out += "# " + pathForHeader + "：" + std::to_string(scene.countNodes()) + " 个节点、" +
           std::to_string(scene.countAttrs()) + " 条属性、";
    out += std::to_string(scene.countTables()) + " 张帧表\n";
    if (scene.nodes.empty()) out += "（空场景：一个节点都没有）\n";
    for (const NodePtr& n : scene.nodes) dumpNode(*n, 0, out);
    return out;
}

std::string formatDiagnostic(const std::string& path, const std::string& source, int line, int col,
                             const std::string& message) {
    std::string out = path + ":" + std::to_string(line) + ":" + std::to_string(col) + "：" +
                      message + "\n";

    const std::vector<std::string> lines = splitLines(source);
    const int idx = line - 1;
    if (idx < 0 || idx >= static_cast<int>(lines.size())) return out;

    const std::vector<Glyph> glyphs = decodeLine(lines[static_cast<std::size_t>(idx)]);
    const int n = static_cast<int>(glyphs.size());
    if (n == 0) return out;
    const int caretCol = std::max(0, std::min(n - 1, col - 1));

    // 出错列之前一共占多少显示列（中文算 2 列，制表符已摊成 4 空格）
    int caretWidth = 0;
    for (int i = 0; i < caretCol; ++i) caretWidth += glyphs[static_cast<std::size_t>(i)].width;

    constexpr int kWindow = 78;  // 窗口宽度（显示列）
    int start = 0;
    int totalWidth = 0;
    for (const Glyph& g : glyphs) totalWidth += g.width;

    bool cutPrefix = false;
    if (totalWidth > kWindow) {
        // 让 ^ 落在窗口中间：从这一行的开头往右走到「出错列前约一半窗口」
        int budget = kWindow / 2;
        int width = 0;
        while (start < caretCol &&
               width + glyphs[static_cast<std::size_t>(start)].width <= budget) {
            width += glyphs[static_cast<std::size_t>(start)].width;
            ++start;
        }
        cutPrefix = start > 0;
        if (cutPrefix) caretWidth -= width;
    }

    std::string rendered;
    std::string caretLine;
    int used = 0;
    if (cutPrefix) {
        rendered += "...";
        caretLine += "   ";
        used += 3;
    }
    bool cutSuffix = false;
    for (int i = start; i < n; ++i) {
        const Glyph& g = glyphs[static_cast<std::size_t>(i)];
        if (used + g.width > kWindow + (cutPrefix ? 3 : 0)) {
            cutSuffix = true;
            break;
        }
        rendered += g.bytes;
        used += g.width;
    }
    if (cutSuffix) rendered += "...";
    caretLine += std::string(static_cast<std::size_t>(std::max(0, caretWidth)), ' ');
    caretLine += "^";

    out += "    " + rendered + "\n";
    out += "    " + caretLine + "\n";
    return out;
}

bool loadSceneSource(const std::string& pathUtf8, std::string& source, std::string& error) {
    const std::wstring wpath = toWide(pathUtf8);
    std::ifstream in{std::filesystem::path(wpath), std::ios::binary};
    if (!in) {
        error = "场景文件打不开：" + pathUtf8;
        return false;
    }
    source.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    stripUtf8Bom(source);
    return true;
}

bool dumpSceneFile(const std::string& pathUtf8, std::string& outText) {
    std::string source;
    std::string readError;
    if (!loadSceneSource(pathUtf8, source, readError)) {
        outText = readError + "\n";
        return false;
    }

    Scene scene;
    ParseError err;
    if (!parseScene(source, scene, err)) {
        outText = formatDiagnostic(pathUtf8, source, err.line, err.col, err.message);
        return false;
    }
    outText = dumpScene(scene, pathUtf8);
    return true;
}

}  // namespace v1
}  // namespace mf
