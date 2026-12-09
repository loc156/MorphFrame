// ===========================================================================
// v1_lexer.cpp —— §8 词法实现
// ===========================================================================

#include "scene/v1/v1_lexer.hpp"

#include <cstdlib>

namespace mf {
namespace v1 {
namespace {

bool isDigit(unsigned char c) { return c >= '0' && c <= '9'; }

bool isIdentStart(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

bool isIdentCont(unsigned char c) { return isIdentStart(c) || isDigit(c); }

// 行 / 列（列按码点：UTF-8 的续字节不动列号，所以中文算 1 列）
struct Reader {
    std::string_view s;
    std::size_t i = 0;
    int line = 1;
    int col = 1;

    bool eof() const { return i >= s.size(); }

    unsigned char peek(std::size_t k = 0) const {
        return (i + k < s.size()) ? static_cast<unsigned char>(s[i + k]) : 0;
    }

    void advance() {
        if (i >= s.size()) return;
        const unsigned char c = static_cast<unsigned char>(s[i]);
        ++i;
        if (c == '\n') {
            ++line;
            col = 1;
        } else if ((c & 0xC0u) != 0x80u) {
            ++col;  // 续字节（10xxxxxx）不算一列
        }
    }

    std::string slice(std::size_t from) const {
        return std::string(s.substr(from, i - from));
    }
};

Tok keywordOf(const std::string& name) {
    // §7.5：保留字只有 5 个。global / 类型名 / 颜色角色 / 枚举值 / 缓动名都不是关键字。
    if (name == "if") return Tok::KwIf;
    if (name == "and") return Tok::KwAnd;
    if (name == "or") return Tok::KwOr;
    if (name == "not") return Tok::KwNot;
    if (name == "over") return Tok::KwOver;
    return Tok::Ident;
}

}  // namespace

const char* tokName(Tok t) {
    switch (t) {
        case Tok::End: return "文件结尾";
        case Tok::Ident: return "名字";
        case Tok::Number: return "数字";
        case Tok::String: return "字符串";
        case Tok::LBrace: return "{";
        case Tok::RBrace: return "}";
        case Tok::LParen: return "(";
        case Tok::RParen: return ")";
        case Tok::LBracket: return "[";
        case Tok::RBracket: return "]";
        case Tok::Comma: return ",";
        case Tok::Semi: return ";";
        case Tok::At: return "@";
        case Tok::Dot: return ".";
        case Tok::Assign: return "=";
        case Tok::Plus: return "+";
        case Tok::Minus: return "-";
        case Tok::Star: return "*";
        case Tok::Slash: return "/";
        case Tok::Percent: return "%";
        case Tok::Caret: return "^";
        case Tok::Lt: return "<";
        case Tok::Le: return "<=";
        case Tok::Gt: return ">";
        case Tok::Ge: return ">=";
        case Tok::EqEq: return "==";
        case Tok::NotEq: return "!=";
        case Tok::KwIf: return "if";
        case Tok::KwAnd: return "and";
        case Tok::KwOr: return "or";
        case Tok::KwNot: return "not";
        case Tok::KwOver: return "over";
    }
    return "?";
}

bool tokenize(std::string_view source, std::vector<Token>& out, LexError& error,
              bool allowDollar) {
    Reader r{source};
    out.clear();

    auto fail = [&](int line, int col, std::string msg) {
        error.line = line;
        error.col = col;
        error.message = std::move(msg);
        return false;
    };

    for (;;) {
        // ---- 空白与注释 ----
        bool sawGap = false;
        for (;;) {
            if (r.eof()) break;
            const unsigned char c = r.peek();
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                sawGap = true;
                r.advance();
                continue;
            }
            if (c == '#') {  // §8：`#` 只做注释，到行尾
                sawGap = true;
                while (!r.eof() && r.peek() != '\n') r.advance();
                continue;
            }
            break;
        }
        if (r.eof()) {
            Token t;
            t.kind = Tok::End;
            t.line = r.line;
            t.col = r.col;
            t.glued = !sawGap;
            out.push_back(std::move(t));
            return true;
        }

        const int line = r.line;
        const int col = r.col;
        const unsigned char c = r.peek();
        Token tok;
        tok.line = line;
        tok.col = col;
        tok.glued = !sawGap;

        // ---- 数字：digits ["." digits] ["E" ["+"]|"-" digits] ----
        if (isDigit(c)) {
            const std::size_t start = r.i;
            while (isDigit(r.peek())) r.advance();
            // 小数点只有在后面真的还有数字时才属于这个数：`1.` 的 `.` 留给 Dot
            if (r.peek() == '.' && isDigit(r.peek(1))) {
                r.advance();
                while (isDigit(r.peek())) r.advance();
            }
            if (r.peek() == 'E') {
                const int eLine = r.line;
                const int eCol = r.col;
                r.advance();
                if (r.peek() == '+' || r.peek() == '-') r.advance();
                if (!isDigit(r.peek())) {
                    return fail(eLine, eCol, "指数部分要有数字（写 1E-6）");
                }
                while (isDigit(r.peek())) r.advance();
            } else if (r.peek() == 'e') {
                // §8：小写 e 永远是欧拉常数，所以 `1e-6` 在 v1 里根本不是一个数
                // （它是 `1` `e` `-` `6`）。在这里拦一句，比让它走到语法层报
                // "这里要一个 )" 有用得多。
                return fail(r.line, r.col,
                            "指数要用大写 E（写 1E-6）；小写 e 是欧拉常数，"
                            "要乘它就写 1 * e");
            }
            tok.kind = Tok::Number;
            tok.text = r.slice(start);
            tok.number = std::strtod(tok.text.c_str(), nullptr);
            out.push_back(std::move(tok));
            continue;
        }

        // ---- 标识符 / 保留字 ----
        // x 层要认 `$i` 名字模板：allowDollar 只在 x 前端打开，m 仍然禁 `$`。
        if (isIdentStart(c) || (allowDollar && c == '$')) {
            const std::size_t start = r.i;
            r.advance();
            while (isIdentCont(r.peek()) || (allowDollar && r.peek() == '$')) r.advance();
            tok.text = r.slice(start);
            tok.kind = keywordOf(tok.text);
            out.push_back(std::move(tok));
            continue;
        }

        // ---- 字符串："…"，转义只有 \" \\ \n，不跨行 ----
        if (c == '"') {
            r.advance();
            std::string value;
            for (;;) {
                if (r.eof()) return fail(line, col, "字符串没有闭合（缺结尾的双引号）");
                const unsigned char ch = r.peek();
                if (ch == '"') {
                    r.advance();
                    break;
                }
                if (ch == '\n') return fail(r.line, r.col, "字符串不能跨行（要换行就写 \\n）");
                if (ch == '\\') {
                    r.advance();
                    if (r.eof()) return fail(line, col, "字符串没有闭合（缺结尾的双引号）");
                    const unsigned char e = r.peek();
                    if (e == '"') {
                        value.push_back('"');
                    } else if (e == '\\') {
                        value.push_back('\\');
                    } else if (e == 'n') {
                        value.push_back('\n');
                    } else {
                        return fail(r.line, r.col,
                                    "字符串里的转义只认 \\\" \\\\ 和 \\n");
                    }
                    r.advance();
                    continue;
                }
                value.push_back(static_cast<char>(ch));  // UTF-8 多字节原样收
                r.advance();
            }
            tok.kind = Tok::String;
            tok.text = std::move(value);
            out.push_back(std::move(tok));
            continue;
        }

        // ---- 标点 ----
        switch (c) {
            case '{': r.advance(); tok.kind = Tok::LBrace; break;
            case '}': r.advance(); tok.kind = Tok::RBrace; break;
            case '(': r.advance(); tok.kind = Tok::LParen; break;
            case ')': r.advance(); tok.kind = Tok::RParen; break;
            case '[': r.advance(); tok.kind = Tok::LBracket; break;
            case ']': r.advance(); tok.kind = Tok::RBracket; break;
            case ',': r.advance(); tok.kind = Tok::Comma; break;
            case ';': r.advance(); tok.kind = Tok::Semi; break;
            case '@': r.advance(); tok.kind = Tok::At; break;
            case '+': r.advance(); tok.kind = Tok::Plus; break;
            case '-': r.advance(); tok.kind = Tok::Minus; break;
            case '*': r.advance(); tok.kind = Tok::Star; break;
            case '/': r.advance(); tok.kind = Tok::Slash; break;
            case '%': r.advance(); tok.kind = Tok::Percent; break;
            case '^': r.advance(); tok.kind = Tok::Caret; break;
            case '.':
                // §8：`.5` 禁止 —— 这里是最早能拦下来的地方
                if (isDigit(r.peek(1))) {
                    return fail(r.line, r.col, "数字不能以小数点开头（写 0.5，不写 .5）");
                }
                r.advance();
                tok.kind = Tok::Dot;
                break;
            case '=':
                r.advance();
                if (r.peek() == '=') {
                    r.advance();
                    tok.kind = Tok::EqEq;
                } else {
                    tok.kind = Tok::Assign;
                }
                break;
            case '<':
                r.advance();
                if (r.peek() == '=') {
                    r.advance();
                    tok.kind = Tok::Le;
                } else {
                    tok.kind = Tok::Lt;
                }
                break;
            case '>':
                r.advance();
                if (r.peek() == '=') {
                    r.advance();
                    tok.kind = Tok::Ge;
                } else {
                    tok.kind = Tok::Gt;
                }
                break;
            case '!':
                if (r.peek(1) == '=') {
                    r.advance();
                    r.advance();
                    tok.kind = Tok::NotEq;
                    break;
                }
                return fail(r.line, r.col, "不认识的字符 '!'（它只出现在 != 里）");
            default:
                return fail(r.line, r.col, std::string("不认识的字符 '") +
                                               static_cast<char>(c) + "'");
        }
        out.push_back(std::move(tok));
    }
}

}  // namespace v1
}  // namespace mf
