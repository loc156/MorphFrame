#pragma once

// ===========================================================================
// v1_types.hpp —— 属性值的类型（design\mfscene-v1.md §5.2）
// ===========================================================================
//
// 这一层回答两个问题：
//   1. **这个属性收什么类型**（表在 v1_types.cpp，逐条抄 §5.2）；
//   2. **这个表达式算出来是什么类型**（静态推断，不求值 —— 因为表达式里可能有 t）。
//
// 为什么必须静态：`paint.color = on` 这种错误如果不静态查，就要等到某一帧渲染时才炸；
// 而场景是"任意帧直接求值"的（§2），等渲染才炸等于没有守门人。
//
// 推断是**保守**的：判不出来就返回 Unknown，不硬报错。判得出来的（字面量、函数调用、
// 已知名字、if 的两支一致）都判。判不了的地方（比如 if 两支都是枚举但名字不同）
// 留给求值期。
// ===========================================================================

#include <string>
#include <string_view>
#include <vector>

#include "scene/v1/v1_ast.hpp"
#include "scene/v1/v1_eval.hpp"
#include "scene/v1/v1_value.hpp"

namespace mf { namespace v1 {

// 属性能收的类型（§5.2）。注意 bool **不在**这里：它不是属性类型。
enum class AttrType : unsigned char {
    Number,
    Vector,
    Color,
    String,
    Enum,
    ListOfVector,
    NumberOrVector, // 只有 place.scale：数字 = 等比，向量 = 非均匀
    ListOrVector    // 只有 paint.dash：向量 = (段, 间隔)，列表 = 多段图案（§13.10）
};

const char* attrTypeName(AttrType t);

struct AttrTypeInfo {
    AttrType type = AttrType::Number;
    const char* const* words = nullptr;  // Enum 时的词表
    int wordCount = 0;
};

// 按**属性路径**查值类型（和节点类型无关：place.at 在 rect 和 text 上都是向量）。
// 找不到 = 这个属性本身不合法（别处已经报过"不认识的属性"），返回 nullptr。
const AttrTypeInfo* findAttrType(std::string_view path);

// 六个颜色角色（§A1）。它们不是关键字，靠位置解析；词表属于语言。
int colorRoleCount();
const char* colorRoleName(int index);
bool isColorRole(std::string_view name);

// 表达式层面的静态类型
enum class StaticType : unsigned char { Number, Bool, Vector, Color, String, Enum, Unknown };
const char* staticTypeName(StaticType t);

// 推断。（枚举名字能唯一确定时，写进 *enumName。）
StaticType inferExprType(const Expr& e, std::string* enumName, EvalReport& report);

// 折叠出来的运行时值 → 静态类型（帧表用：键值已经是常量，比推断更准）
StaticType staticTypeOfValue(const Value& v);

}  // namespace v1
}  // namespace mf
