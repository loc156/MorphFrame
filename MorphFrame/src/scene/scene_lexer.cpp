// ===========================================================================
// scene_lexer.cpp —— 词法分析
// ===========================================================================

#include "scene_lexer.hpp"

#include <cstdlib>
#include <cstring>
#include <utility>

namespace mf {
namespace scene {
namespace {

bool isIdentStart(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}
bool isIdentPart(unsigned char c) {
    // `-` 让 `ease-out` / `font-size` 成为一个 token；`$` 给 repeat 的节点名模板用
    // （`text n$i` 展开成 n0 / n1 …，见 docs/language-syntax.md §12.3）。
    return isIdentStart(c) || (c >= '0' && c <= '9') || c == '-' || c == '$';
}
bool isDigit(unsigned char c) { return c >= '0' && c <= '9'; }
bool isHex(unsigned char c) {
    return isDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
int hexValue(unsigned char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return c - 'A' + 10;
}

// 解一个 UTF-8 码点（只用来认全角标点，非法序列返回 0）。
std::uint32_t decodeUtf8(const std::string& s, std::size_t i, std::size_t& len) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) {
        len = 1;
        return c;
    }
    std::size_t n = 0;
    std::uint32_t cp = 0;
    if ((c & 0xE0) == 0xC0) {
        n = 2;
        cp = c & 0x1Fu;
    } else if ((c & 0xF0) == 0xE0) {
        n = 3;
        cp = c & 0x0Fu;
    } else if ((c & 0xF8) == 0xF0) {
        n = 4;
        cp = c & 0x07u;
    } else {
        len = 1;
        return 0;
    }
    if (i + n > s.size()) {
        len = 1;
        return 0;
    }
    for (std::size_t k = 1; k < n; ++k) {
        cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3Fu);
    }
    len = n;
    return cp;
}

class Scanner {
public:
    Scanner(const std::string& src, std::vector<Token>& out, Diag& diag)
        : src_(src), out_(out), diag_(diag) {}

    bool run() {
        while (!eof()) {
            const unsigned char c = static_cast<unsigned char>(src_[i_]);

            if (c == ' ' || c == '\t' || c == '\r') {
                bump();
                continue;
            }
            if (c == '\n') {
                push(TokKind::Newline);
                bump();
                continue;
            }
            if (c == '#') {
                if (isHex(peek(1))) {
                    if (!lexColor()) return false;
                } else {
                    // 注释：吃到行尾（换行留给外层生成 Newline）
                    while (!eof() && src_[i_] != '\n') bump();
                }
                continue;
            }
            if (c == '"') {
                if (!lexString()) return false;
                continue;
            }
            if (c == '-' && peek(1) == '>') {
                Token t;
                startToken(t);
                t.kind = TokKind::Arrow;
                bump();
                bump();
                out_.push_back(std::move(t));
                continue;
            }
            // 比较运算符（两字符的先判）：`<=` `>=` `==` `!=`
            if ((c == '<' || c == '>' || c == '=' || c == '!') && peek(1) == '=') {
                Token t;
                startToken(t);
                t.kind = c == '<' ? TokKind::Le
                         : c == '>' ? TokKind::Ge
                         : c == '=' ? TokKind::EqEq
                                    : TokKind::Ne;
                bump();
                bump();
                out_.push_back(std::move(t));
                continue;
            }
            if (c == '<' || c == '>') {
                Token t;
                startToken(t);
                t.kind = c == '<' ? TokKind::Lt : TokKind::Gt;
                bump();
                out_.push_back(std::move(t));
                continue;
            }
            if (c == '!') {
                return fail("`!` 只有 `!=`（不等于）这一种用法", "要写「不等于」请用 `a != b`");
            }
            if (c == '-') {
                // 负号和减法都用这一个 token：值的位置由**语法**决定它是哪一种
                // （`amp -130` 是一元负号，`t - 1` 是减法）。
                Token t;
                startToken(t);
                t.kind = TokKind::Minus;
                bump();
                out_.push_back(std::move(t));
                continue;
            }
            if (isDigit(c)) {
                if (!lexNumber()) return false;
                continue;
            }
            if (isIdentStart(c)) {
                if (!lexIdent()) return false;
                continue;
            }
            if (c == '.') {
                if (isDigit(peek(1))) {
                    return fail("数字要写成 0.5，不能写 .5",
                                "`.` 是属性行的前缀（`.r: ...`），跟数字开头的点分不开");
                }
                Token t;
                startToken(t);
                t.kind = TokKind::Dot;
                bump();
                out_.push_back(std::move(t));
                continue;
            }

            Token t;
            startToken(t);
            switch (c) {
                case '{': t.kind = TokKind::LBrace; break;
                case '}': t.kind = TokKind::RBrace; break;
                case '(': t.kind = TokKind::LParen; break;
                case ')': t.kind = TokKind::RParen; break;
                case '[': t.kind = TokKind::LBracket; break;
                case ']': t.kind = TokKind::RBracket; break;
                case ',': t.kind = TokKind::Comma; break;
                case ':': t.kind = TokKind::Colon; break;
                case '@': t.kind = TokKind::At; break;
                case '=': t.kind = TokKind::Equals; break;
                case '+': t.kind = TokKind::Plus; break;
                case '*': t.kind = TokKind::Star; break;
                case '/': t.kind = TokKind::Slash; break;
                case '%': t.kind = TokKind::Percent; break;
                default: {
                    std::size_t len = 1;
                    const std::uint32_t cp = decodeUtf8(src_, i_, len);
                    const std::string what = src_.substr(i_, len);
                    if (cp >= 0xFF01 && cp <= 0xFF5E) {
                        const char half = static_cast<char>(cp - 0xFEE0);
                        return fail(std::string("全角符号不能当语法用，请换成半角 `") + half + "`",
                                    "这里是全角的 `" + what + "`（中文输入法打出来的）");
                    }
                    return fail("不认识的字符 `" + (cp == 0x3000 ? std::string("全角空格") : what) +
                                    "`",
                                "");
                }
            }
            bump();
            out_.push_back(std::move(t));
        }

        Token end;
        end.kind = TokKind::End;
        end.line = line_;
        end.col = col_;
        out_.push_back(end);
        return true;
    }

private:
    bool eof() const { return i_ >= src_.size(); }
    char peek(std::size_t k) const { return i_ + k < src_.size() ? src_[i_ + k] : '\0'; }

    void bump() {
        if (i_ >= src_.size()) return;
        const unsigned char c = static_cast<unsigned char>(src_[i_]);
        if (c == '\n') {
            ++line_;
            col_ = 1;
        } else if ((c & 0xC0) != 0x80) {
            ++col_;  // 只在码点首字节上记列，报错的 ^ 才能对齐
        }
        ++i_;
    }

    void startToken(Token& t) const {
        t.line = line_;
        t.col = col_;
    }

    void push(TokKind kind) {
        Token t;
        startToken(t);
        t.kind = kind;
        out_.push_back(std::move(t));
    }

    bool fail(const std::string& msg, const std::string& hint) {
        diag_.line = line_;
        diag_.col = col_;
        diag_.message = msg;
        diag_.hint = hint;
        return false;
    }

    bool lexIdent() {
        Token t;
        startToken(t);
        t.kind = TokKind::Ident;
        const std::size_t begin = i_;
        while (!eof()) {
            const unsigned char c = static_cast<unsigned char>(src_[i_]);
            if (isIdentPart(c)) {
                // 连字符只在后面还跟着标识符字符时算标识符的一部分，
                // 这样 `->` 不会被吞进左边的名字里。
                if (c == '-') {
                    const char next = peek(1);
                    if (!isIdentPart(static_cast<unsigned char>(next)) || next == '-') break;
                }
                bump();
                continue;
            }
            break;
        }
        t.text = src_.substr(begin, i_ - begin);
        out_.push_back(std::move(t));
        return true;
    }

    bool lexNumber() {
        Token t;
        startToken(t);
        t.kind = TokKind::Number;
        const std::size_t begin = i_;
        while (isDigit(static_cast<unsigned char>(peek(0)))) bump();
        if (peek(0) == '.' && isDigit(static_cast<unsigned char>(peek(1)))) {
            bump();
            while (isDigit(static_cast<unsigned char>(peek(0)))) bump();
        }
        const std::string text = src_.substr(begin, i_ - begin);
        t.text = text;
        t.number = std::strtod(text.c_str(), nullptr);

        const char next = peek(0);
        if (next == 'e' || next == 'E') {
            return fail("不支持科学计数法，请写 1000 而不是 1e3", "");
        }
        if (isIdentStart(static_cast<unsigned char>(next))) {
            return fail(std::string("数字 ") + text + " 后面直接跟了字母 `" + next + "`",
                        "数字和名字之间要有空格");
        }
        out_.push_back(std::move(t));
        return true;
    }

    bool lexString() {
        Token t;
        startToken(t);
        t.kind = TokKind::String;
        bump();  // 开头的引号
        std::string s;
        for (;;) {
            if (eof() || src_[i_] == '\n') {
                return fail("字符串没闭合（这一行少了结尾的 `\"`）", "字符串不能跨行");
            }
            const char c = src_[i_];
            if (c == '"') {
                bump();
                break;
            }
            if (c == '\\') {
                const char e = peek(1);
                if (e == '"' || e == '\\') {
                    s.push_back(e);
                    bump();
                    bump();
                    continue;
                }
                if (e == 'n') {
                    s.push_back('\n');
                    bump();
                    bump();
                    continue;
                }
                return fail(std::string("字符串里的转义 `\\") + e + "` 不认识",
                            "支持的是 \\\" / \\\\ / \\n");
            }
            s.push_back(c);
            bump();
        }
        t.text = std::move(s);
        out_.push_back(std::move(t));
        return true;
    }

    bool lexColor() {
        Token t;
        startToken(t);
        t.kind = TokKind::Color;
        const std::size_t begin = i_;
        bump();  // '#'
        std::string hex;
        while (isHex(static_cast<unsigned char>(peek(0))) && hex.size() < 9) {
            hex.push_back(peek(0));
            bump();
        }
        if (hex.size() != 6 && hex.size() != 8) {
            return fail("颜色要写成 `#RRGGBB`（或带透明度 `#RRGGBBAA`），这里是 `" +
                            src_.substr(begin, i_ - begin) + "`",
                        "");
        }
        std::uint32_t v = 0;
        for (const char ch : hex) v = (v << 4) | static_cast<std::uint32_t>(hexValue(
                                                             static_cast<unsigned char>(ch)));
        if (hex.size() == 6) {
            t.color = Color::rgb(v);
        } else {
            t.color = Color::rgb(v >> 8, static_cast<float>(v & 0xFFu) / 255.0f);
        }
        t.text = "#" + hex;
        out_.push_back(std::move(t));
        return true;
    }

    const std::string& src_;
    std::vector<Token>& out_;
    Diag& diag_;
    std::size_t i_ = 0;
    int line_ = 1;
    int col_ = 1;
};

}  // namespace

bool tokenize(const std::string& src, std::vector<Token>& out, Diag& diag) {
    out.clear();
    Scanner scanner(src, out, diag);
    return scanner.run();
}

}  // namespace scene
}  // namespace mf
