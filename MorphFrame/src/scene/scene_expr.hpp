#pragma once

// ===========================================================================
// scene_expr.hpp —— 数值表达式（属性的第三种来源：函数 t -> 值）
// ===========================================================================
//
// scene-model.md §3.2 说属性有三种来源：常量、关键帧轨道、函数。前两种已经实现，
// 这个文件是第三种 —— 但它**不是**一门脚本语言，只是一棵纯表达式树：
//
//   · 没有语句、没有赋值、没有循环、没有 I/O、没有函数定义。
//   · 变量只有三个（t / frame / fps）加三个常量（pi / tau / e）。
//   · 结果只能是数字或向量。
//
// 所以它仍然是「帧号 → 值」的纯函数，仍然每帧 O(表达式长度)，§1 和 §9 两条约束
// 都没有被打破。真正越界的东西（条件、循环、自定义函数）需要另一套设计。
//
// 语法在 docs/language-syntax.md §4.3：`= 200 + 920 * frac(t / 6)`。
// ===========================================================================

#include <cstdint>
#include <string>
#include <vector>

namespace mf {
namespace scene {

enum class ExprType : std::uint8_t { Number, Vec2 };

// 比较运算符：**产出数字 0/1**（假 0 / 真 1）。
// 故意不引入 bool 类型：值域仍然只有数字和向量，所以函数表、类型检查、采样都不用动 ——
// `pick(a < b, x, y)` 就是「三个数字进、一个数字出」的普通函数（§4.3）。
enum class CmpOp : std::uint8_t { Lt, Le, Gt, Ge, Eq, Ne };

struct Expr {
    enum class Kind : std::uint8_t { Number, Var, Unary, Binary, Compare, Call, Vec2 };
    Kind kind = Kind::Number;

    double number = 0.0;  // Number
    std::string name;     // Var：变量名；Call：函数名
    char op = 0;          // Binary：+ - * / %；Unary：-
    CmpOp cmp = CmpOp::Lt;  // Compare：六个比较之一
    std::vector<Expr> args;
};

// 类型 + 名字检查（链接期做一次，把「不认识 sinr」「把向量塞进 sin」挡在渲染前）。
// `vars` 是「这个位置多允许哪些绑定变量」的位掩码：
//   kVarU   = 允许 `u`（曲线参数，只有 `curve` 的 x / y）
//   kVarIdx = 允许 `idx`（第几颗粒子，只有 `particles` 的 x / y / size / fade）
// 两者都不给，就只认 t / frame / fps / pi / tau / e。
enum VarFlag : unsigned { kVarU = 1u, kVarIdx = 2u };
bool checkExpr(const Expr& e, ExprType& type, std::string& error, unsigned vars = 0);

// 值的个数（表达式长度上限用）。
int exprNodeCount(const Expr& e);

// 找第一个「随时间变」的变量（t / frame / fps / u），找到返回 true 并写出名字。
// 给「这个位置在加载期就要定下来」的检查用（关键帧的 `@时间` / `over 时长`）。
// pi / tau / e 不算 —— 它们是常量。
bool exprHasTimeVar(const Expr& e, std::string& name);

// 变量的取值。frame 用 long long 是因为帧号是整数（§2）。
//
// `u` 是**曲线参数**（沿曲线 0..1），`idx` 是**第几颗粒子**：两者都不是全局变量，
// 只有对应节点里才有意义，链接期用 checkExpr(kVarU / kVarIdx) 卡住别处乱写。
struct ExprVars {
    double t = 0.0;
    long long frame = 0;
    double fps = 60.0;
    double u = 0.0;
    double idx = 0.0;
};

struct ExprValue {
    ExprType type = ExprType::Number;
    double x = 0.0;  // Number 的值 / Vec2 的 x
    double y = 0.0;  // Vec2 的 y
};

// 求值。定义域错误（除以 0、sqrt(-1)、log(0)）和 NaN/无穷都当硬错误报出去，
// 不做静默替换 —— 画面里出现一个不动的点，比报一行错误难查得多。
bool evalExpr(const Expr& e, const ExprVars& vars, ExprValue& out, std::string& error);

// 给报错用的清单。
std::string exprVarList();
std::string exprFunctionList();

// 只读词表（编辑器补全用）：函数名 / 内置变量名。同样只有这一份表。
void exprFunctionNames(std::vector<std::string>& out);
void exprVarNames(std::vector<std::string>& out);

}  // namespace scene
}  // namespace mf
