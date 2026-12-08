// ===========================================================================
// v1_names.cpp —— 只读名字表（实现）
// ===========================================================================
//
// 四条表从这里来（见 v1_names.hpp 的「表不许另抄」）：
//   · 类型词 / 属性路径   → v1_link.cpp 的类型表 + 属性表
//   · 属性枚举词          → v1_types.cpp 的 §5.2 表（findAttrType）
//   · 颜色角色            → v1_types.cpp 的六角色表
//   · 函数名 / 内建值 / 保留字 → 本文件（唯一的一份手写表，selftest 对账）
// ===========================================================================

#include "scene/v1/v1_names.hpp"

#include "scene/v1/v1_link.hpp"
#include "scene/v1/v1_types.hpp"

namespace mf {
namespace v1 {
namespace {

// §7.3 的函数表 + if / rgba / mix / fade / hash。**顺序按用途分组**，补全里看着是人话。
// 参数个数不在这里（那是 v1_types.cpp 的账）：这张表只回答「这门语言有哪些函数名」。
const char* const kFunctions[] = {
    // 选择与颜色
    "if", "rgba", "mix", "fade",
    // 三角 / 指数
    "sin", "cos", "tan", "atan2", "exp", "log", "sqrt", "pow", "hypot",
    // 取整 / 符号
    "abs", "sign", "floor", "ceil", "round", "frac",
    // 极值 / 限制 / 插值
    "min", "max", "clamp", "lerp", "smoothstep",
    // §2 推论 3：随机要能由（帧号, 元素身份）重算，所以只给 hash
    "hash",
};

// 内建量（§7.1）+ 作用域内建值（§9.3 的 i/u、§13.11 的 len/head）
const char* const kBuiltinValues[] = {"t", "frame", "fps", "pi", "tau", "e",
                                      "i", "u", "len", "head"};

// §7.5：保留字只有五个
const char* const kKeywords[] = {"if", "and", "or", "not", "over"};

// §6：缓动是枚举值，写在值后面 —— 四个名字（和 v1_ast.cpp 的 easingFromName 同一份，
// selftest 会把这张表和那条映射对一遍）
const char* const kEasings[] = {"linear", "easeIn", "easeOut", "easeInOut"};

template <int N>
void copyAll(const char* const (&arr)[N], std::vector<std::string>& out) {
    out.assign(arr, arr + N);
}

}  // namespace

void typeNames(std::vector<std::string>& out) { implementedTypeWords(out); }

void reservedTypeNames(std::vector<std::string>& out) { reservedTypeWords(out); }

bool attrPathNames(std::string_view type, std::vector<std::string>& out) {
    return attrPathsOfType(type, out);
}

void allAttrPathNames(std::vector<std::string>& out) { attrPathsOfAllTypes(out); }

void attrEnumWords(std::string_view path, std::vector<std::string>& out) {
    out.clear();
    const AttrTypeInfo* info = findAttrType(path);
    if (info == nullptr || info->type != AttrType::Enum || info->words == nullptr) return;
    for (int i = 0; i < info->wordCount; ++i) out.emplace_back(info->words[i]);
}

void colorRoleNames(std::vector<std::string>& out) {
    out.clear();
    for (int i = 0; i < colorRoleCount(); ++i) out.emplace_back(colorRoleName(i));
}

void functionNames(std::vector<std::string>& out) { copyAll(kFunctions, out); }

void builtinValueNames(std::vector<std::string>& out) { copyAll(kBuiltinValues, out); }

void keywordNames(std::vector<std::string>& out) { copyAll(kKeywords, out); }

void easingNames(std::vector<std::string>& out) { copyAll(kEasings, out); }

}  // namespace v1
}  // namespace mf
