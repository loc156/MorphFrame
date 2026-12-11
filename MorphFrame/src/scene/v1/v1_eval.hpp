#pragma once

// ===========================================================================
// v1_eval.hpp —— v1 表达式求值（design\mfscene-v1.md §7）
// ===========================================================================
//
// 规则（全部出自 §7，别在这里临时加）：
//   · 表达式是 **T → V 的闭函数**：只有 t / frame / fps / pi / tau / e 这几个内置量，
//     没有绑定、没有语句、没有循环、没有递归（那些是 x 层的事）。
//   · **定义域错误**（除零 / sqrt 负数 / 结果不是有限数）→ 求值成 **NaN 并汇报**，
//     **不中断**（"错误可见" ≠ "当场炸"，§7.4）。
//   · **类型不对**是另一回事：颜色 + 颜色、拿 .x 取颜色的分量…… 那是场景写错了，
//     记为 fatal，但照样继续求值（用 NaN 占位），好让一次报出所有问题。
//   · `if(c, a, b)` **惰性**：只算被选中的分支（§7.3 明文要求守卫写法能写出来）。
//   · `and` / `or` 也短路：左边的结果就决定了右边算不算 —— 这不是新增语义，
//     而是"守卫"这件事在逻辑运算上的同一诉求。
// ===========================================================================

#include <string>
#include <vector>

#include "scene/v1/v1_ast.hpp"
#include "scene/v1/v1_value.hpp"

namespace mf {
namespace v1 {

struct EvalIssue {
    int line = 0;
    int col = 0;
    bool fatal = false;  // true = 类型错误（场景写错了）；false = 定义域错误（NaN，不中断）
    std::string message;
};

// 六个颜色角色的**真颜色**（§A1）。角色名在表达式里就是颜色值本身，
// 于是 `.r/.g/.b/.a` 与 `==` 都能直接用（§13.13）。
struct RoleColorsRgba {
    Rgba bg;
    Rgba bgAlt;
    Rgba fg;
    Rgba fgDim;
    Rgba accent;
    Rgba accent2;
};
struct EvalContext {
    double t = 0.0;
    long long frame = 0;
    double fps = 60.0;
    // §6：帧表的**键**与**键值**都是常量表达式，不许出现 t / frame / fps。
    // 开了这个开关，出现它们就是 fatal。
    bool constantOnly = false;

    // 宿主给的颜色角色（§A1）。给了，角色名在表达式里就是颜色值；不给（比如折帧表时的
    // 常量上下文）角色名退回枚举，类型检查会照常拦。
    const RoleColorsRgba* roles = nullptr;

    // §9.3 的点函数：`i`（0..count-1 的整数）与 `u`（= i/(count-1)）**只在这一处可见**。
    // 出了 `.point` 的值，它们就是普通标识符（会被当成枚举词，再由类型检查抓住）。
    bool pointScope = false;
    double pointI = 0.0;
    double pointU = 0.0;

    // §13.11 的弧长联动：路径自己的几何量，**只在这个 path / line 的属性值里可见**。
    //   `len`  = 裁剪前（progress = 1）的总弧长，像素
    //   `head` = len × progress，即当前已经画出来的那段弧长
    // 于是「虚线图案跟着生长前端走」写成 `.paint.dashOffset = head` 就够了。
    bool pathScope = false;
    double pathLen = 0.0;
    double pathProg = 1.0;
};

struct EvalReport {
    std::vector<EvalIssue> issues;
    // 输入开关（不是输出）：为真时求值顺便报「文字盒溢出」提示（§B2·9）。
    // 只有 --check 打开 —— 渲染时溢出按设计裁掉、不报；而且量宽要 TextMetrics，
    // 渲染路径本来就不该多花这笔钱。
    bool reportTextOverflow = false;
    // 当前节点/属性的来源注记（x 的 repeat / 模板展开）；m 里为空。
    // add() 会把它拼进 message，只影响诊断，不影响求值。
    std::string origin;

    // 同一处（行列 + 文案）只记一次：一条表达式可能被反复求值，刷屏没用。
    void add(int line, int col, bool fatal, std::string message);
    int fatalCount() const;
    int domainCount() const;
    bool empty() const { return issues.empty(); }
};

// 求值。返回 false 表示出过**类型错误**（fatal）；out 总是被写成一个值
// （类型错误时是 NaN 占位），所以调用方可以继续收集其它问题。
bool evalExpr(const Expr& e, const EvalContext& ctx, Value& out, EvalReport& report);

// §6 的四个缓动。曲线本身文档没写死，这里用最常用的二次曲线（见 v1_eval.cpp 的说明）。
double applyEasing(Easing e, double u);

// §7.3 的两个颜色函数要用同一条插值规则（sRGB 逐分量直插、直通 alpha，见附录 A·A1）。
Rgba lerpColor(const Rgba& a, const Rgba& b, double u);
Rgba clampColor(const Rgba& c);

}  // namespace v1
}  // namespace mf
