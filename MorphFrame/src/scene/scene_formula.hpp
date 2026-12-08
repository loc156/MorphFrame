#pragma once

// ===========================================================================
// scene_formula.hpp —— 公式：解析成小语法树（排版在 renderer 里做）
// ===========================================================================
//
// 语法是**函数调用式**，和表达式层的 `pow(x, 2)` / `clamp(v, a, b)` 同构：
//
//   f(x) = frac(x^2, 4)         分数（上下叠，中间一条横线）
//   sqrt(3)                      根号（左边 √，上面一条横线）
//   lim(h -> 0, frac(f(2+h) - f(2), h))
//   a_0 + a_1 x + a_2 x^2        上标 ^、下标 _
//
// 规则：
//   · `{...}` 只是分组，本身不显示（用来把多个字符塞进一个上标：`x^{n+1}`）
//   · `^` / `_` 的作用对象是**一个分组**、**一串数字**、或**一个字符**
//   · 小写字母后面紧跟 `(` 就是函数调用；目前只有 `frac`（两个参数）和 `sqrt`（一个）
//   · 空格在源码里只用来分隔，不显示（间距由排版规则给：运算符两侧、逗号后面）
//   · 单个字母按数学惯例排成斜体，函数名和数字排正体
//
// 为什么不用反斜杠命令：那是另一套生态的写法（`\frac`、`\begin`、宏包……）。
// 这里只要四个构造，函数调用已经够表达，而且和我们自己的表达式语言长得一样。
// ===========================================================================

#include <memory>
#include <string>
#include <vector>

namespace mf {
namespace scene {

enum class FKind {
    Row,     // 横向排列
    Text,    // 一段文字（字母串 / 数字 / 括号 / 运算符）
    Script,  // 只有上标**或**只有下标：kids = {底, 脚本}
    Limits,  // 上下**都**有：kids = {底, 下标, 上标} —— 竖着叠在底右边（∫ / ∑ 的上下限）
    Frac,    // 分数：kids = {分子, 分母}
    Sqrt,    // 根号：kids = {被开方}
    Lines,   // **一列**公式（源码里的换行）：kids = 每一行，行高各自算，永远不会互相压
};

struct FormulaNode {
    FKind kind = FKind::Row;
    std::string text;
    std::vector<std::shared_ptr<const FormulaNode>> kids;
    bool sup = true;  // Script：true = 上标
    // Lines：每一行的左缩进（em）。源码里行首的空格 = 缩进 ——
    // 公式列里「续行 / 说明」要靠它对齐，而空格在公式里本来是不显示的。
    std::vector<float> indents;
    // 源码里这个节点**后面跟了空格**（解析期填的排版信息）。
    // 间距规则是「自动间距优先，空格只补自动间距为 0 的地方」—— 见 scene_eval 的 gapBetween。
    // 用 mutable 是因为解析器建好节点后类型已经是 shared_ptr<const>，而这条信息就是解析期填的。
    mutable bool spaceAfter = false;
};

using FormulaPtr = std::shared_ptr<const FormulaNode>;

// 解析公式源码。失败时 error 是「公式第 N 个字符：……」这种人话，能直接贴给用户。
bool parseFormula(const std::string& src, FormulaPtr& out, std::string& error);

}  // namespace scene
}  // namespace mf
