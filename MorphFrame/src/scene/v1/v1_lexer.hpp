#pragma once

// ===========================================================================
// v1_lexer.hpp —— `.mfscene` **v1** 词法（依据 design\mfscene-v1.md §8）
// ===========================================================================
//
// 这一层只认字符，不认类型、不认属性名 —— §3 那条「解析不依赖属性表」是从这里开始的。
// （类型名 / 属性名 / 颜色角色 / 枚举值 **都不是关键字**，一律是 Ident，靠位置与类型解析。）
//
// §8 的硬规则，逐条落在下面的实现里：
//   · 数字：digits ["." digits] ["E" ["+"]|"-" digits]
//       `.5` 禁；指数必须**大写 E**（小写 e 永远是欧拉常数）；`1E` / `1E-` 报错。
//   · 标识符：[A-Za-z_][A-Za-z0-9_]*，**禁 `-`**；m 也禁 `$`（x 前端用
//     allowDollar 打开 `$`，只为了 repeat 的 `$i` 名字模板）。
//   · 字符串："…"，转义只有 \" \\ \n，**不能跨行**。
//   · 注释：`#` 到行尾（`#` 只做注释）。
//   · 保留字只有 5 个：if and or not over。
//
// 与 §8 的一处**已知缺口**（本实现按正文办，注释留档）：
//   §8 的标点表里没有 `[` `]`，但 §9.3 的点表用 `[ (x,y), … ]`、
//   §13.10 的 `dash = [6,2,1,2]` 也用方括号。所以这里收 `[` `]` 两个 token，
//   解析层只允许它们出现在**属性值**里（§9.3「列表只出现在节点属性里」）。
// ===========================================================================

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace mf {
namespace v1 {

enum class Tok : unsigned char {
    End,
    Ident,
    Number,
    String,

    LBrace,    // {
    RBrace,    // }
    LParen,    // (
    RParen,    // )
    LBracket,  // [   （见文件头「已知缺口」）
    RBracket,  // ]
    Comma,     // ,
    Semi,      // ;
    At,        // @
    Dot,       // .
    Assign,    // =

    Plus,
    Minus,
    Star,
    Slash,
    Percent,
    Caret,

    Lt,
    Le,
    Gt,
    Ge,
    EqEq,
    NotEq,

    KwIf,
    KwAnd,
    KwOr,
    KwNot,
    KwOver
};

const char* tokName(Tok t);

struct Token {
    Tok kind = Tok::End;
    // Ident: 名字；String: **已解码**的值（\" \\ \n 都还原）；
    // Number: 原始字面量文本（不重新格式化，`1E-6` 打印出来还是 `1E-6`）。
    std::string text;
    double number = 0.0;  // 仅 Number
    int line = 1;         // 1 起
    int col = 1;          // 1 起，**按码点**计（中文算 1 列），诊断用
    // 这个 token 和上一个 token 之间**没有**空白/注释（紧挨着）。
    // 语法上换行与空格都是空白（§3），但"紧挨着"能换来一条值钱的诊断：
    // `1e-6` 在 v1 里是 `1` `e` `-` `6` 四个 token，紧邻信息让它报成
    // "指数要用大写 E"，而不是莫名其妙的"节点 e 后面要跟 {"。
    bool glued = false;
};

struct LexError {
    int line = 0;
    int col = 0;
    std::string message;
};

// 一次把整份源码切成 token，末尾永远补一个 Tok::End。
// 失败时返回 false，error 里是**第一个**词法错误（带行 + 列）。
// `allowDollar`：x 层的节点名模板 `$i` 需要 `$` 进标识符；m 侧保持默认 false，
// 所以 `.mfscene` 里的 `$` 仍然按「不认识的字符」报错。
bool tokenize(std::string_view source, std::vector<Token>& out, LexError& error,
              bool allowDollar = false);

}  // namespace v1
}  // namespace mf
