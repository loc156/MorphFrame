#pragma once

// ===========================================================================
// v1_table.hpp —— 帧表（design\mfscene-v1.md §6）
// ===========================================================================
//
// 关键前提（§6 明文）：**键位置与键值都是常量表达式，不含 t / frame / fps**。
// 所以一张表在链接期就能折成常量（`buildFrameTable`），运行时只剩"按 t 取样"（`sampleTable`）。
// 这也是"表 ≡ 表达式"成立的前提 —— 键要是能写 t，排序 / 区间 / 时间轴 / 拖动全部失效。
//
// 取样语义（§6，逐条）：
//   · 区间 [tᵢ, tᵢ₊₁)；同刻多键 = 瞬间切换，**后写者在该时刻起生效**；
//   · 首键之前、末键之后**保持端点值**（痛点 A11"轨道不会回弹"靠它）；
//   · 可插值（数字 / 向量 / 颜色）：`over` ≡ clamp((t−tᵢ)/d, 0, 1)，不写 `over` 时 d = 区间长度；
//   · 不可插值（枚举 / 字符串）：键处阶跃，区间内保持本键值 —— 对它们写缓动是**报错**。
// ===========================================================================

#include <string>
#include <vector>

#include "scene/v1/v1_ast.hpp"
#include "scene/v1/v1_eval.hpp"
#include "scene/v1/v1_value.hpp"

namespace mf {
namespace v1 {

struct TableKey {
    double time = 0.0;    // 已折叠的常量（秒）
    Value value;          // 已折叠的常量
    double over = -1.0;   // < 0 = 没写 over（插值时长 = 到下一个键的区间长度）
    Easing easing = Easing::None;
    int line = 0;
    int col = 0;
};

struct FrameTable {
    std::vector<TableKey> keys;  // time 非递减
    bool interpolable = false;   // 由键值类型决定：数字 / 向量 / 颜色 = true
    int line = 0;
    int col = 0;
};

// 把 AST 里的帧表（**值源**，不是求值后的值）折成常量表。返回 false 表示有问题。
bool buildFrameTable(const ValueSource& tableAst, FrameTable& out, EvalReport& report);

// 按时间取样（秒）。空表返回 NaN —— 但空表在解析期就被拦了，正常走不到这里。
Value sampleTable(const FrameTable& table, double t);

// 两个可插值值之间的线性插值（颜色走 §A1 那一条规则）。
Value lerpValue(const Value& a, const Value& b, double u);

}  // namespace v1
}  // namespace mf
