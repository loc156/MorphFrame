#pragma once

// ===========================================================================
// scene_lexer.hpp —— 词法：把场景文件切成 token
// ===========================================================================
// 词法规则（正式描述见 docs/language-syntax.md §2）：
//
//   · 空白只有空格和制表符；**换行是 token**，因为它分隔语句。
//   · `#` 到行尾是注释；但 `#` 后面紧跟十六进制数字时是颜色（`#C0392B`）。
//   · 标识符允许连字符（`ease-out`、`font-size`、`inkDim`）。
//   · 数字不能以点开头（`.5` 要写 `0.5`，否则 `.` 和属性前缀分不开）。
//   · `->` 是一个 token；`@`、`.`、`:` 各自一个。
// ===========================================================================

#include <cstdint>
#include <string>
#include <vector>

#include "scene_types.hpp"

namespace mf {
namespace scene {

enum class TokKind : std::uint8_t {
    End,
    Newline,
    Ident,
    Number,
    String,
    Color,
    LBrace,
    RBrace,
    LParen,
    RParen,
    LBracket,   // `[` `]`：目前只用在 repeat 的值列表里
    RBracket,
    Comma,
    Colon,
    Dot,
    At,
    Arrow,
    Equals,  // 表达式前缀 `=`
    EqEq,    // `==` 比较：产出数字 0/1（§4.3）
    Ne,      // `!=`
    Lt,      // `<`
    Le,      // `<=`
    Gt,      // `>`
    Ge,      // `>=`
    Plus,
    Minus,
    Star,
    Slash,
    Percent,
};

inline const char* tokenKindName(TokKind k) {
    switch (k) {
        case TokKind::End: return "文件结尾";
        case TokKind::Newline: return "换行";
        case TokKind::Ident: return "标识符";
        case TokKind::Number: return "数字";
        case TokKind::String: return "字符串";
        case TokKind::Color: return "颜色";
        case TokKind::LBrace: return "`{`";
        case TokKind::RBrace: return "`}`";
        case TokKind::LParen: return "`(`";
        case TokKind::RParen: return "`)`";
        case TokKind::LBracket: return "`[`";
        case TokKind::RBracket: return "`]`";
        case TokKind::Comma: return "`,`";
        case TokKind::Colon: return "`:`";
        case TokKind::Dot: return "`.`";
        case TokKind::At: return "`@`";
        case TokKind::Arrow: return "`->`";
        case TokKind::Equals: return "`=`";
        case TokKind::EqEq: return "`==`";
        case TokKind::Ne: return "`!=`";
        case TokKind::Lt: return "`<`";
        case TokKind::Le: return "`<=`";
        case TokKind::Gt: return "`>`";
        case TokKind::Ge: return "`>=`";
        case TokKind::Plus: return "`+`";
        case TokKind::Minus: return "`-`";
        case TokKind::Star: return "`*`";
        case TokKind::Slash: return "`/`";
        case TokKind::Percent: return "`%`";
        default: return "?";
    }
}

struct Token {
    TokKind kind = TokKind::End;
    std::string text;   // Ident / String 的内容
    double number = 0.0;
    Color color{};
    int line = 1;
    int col = 1;  // 按**码点**数，不是字节（报错的 ^ 要对齐）
};

// 失败时写 diag 并返回 false。line/col 都是 1 起。
bool tokenize(const std::string& src, std::vector<Token>& out, Diag& diag);

}  // namespace scene
}  // namespace mf
