#pragma once

// ===========================================================================
// v1_names.hpp —— 只读名字表（编辑器补全 / 着色用，**语言知识的唯一来源**）
// ===========================================================================
//
// 编辑器原来从 v0.2 的 scene 层借词表（sceneTypeNames / scenePropertyKeyNames /
// sceneKeywordNames / exprFunctionNames / exprVarNames / scenePropertyWords）。v1 成为唯一
// 前端之后，那几个表说的就不是这门语言了。这里把编辑器要的六张表一次给全：
//
//   类型词 / 某类型的属性路径 / 属性枚举词 / 颜色角色 / 函数名 / 内建值名（外加保留字）
//
// **表不许另抄**：
//   · 类型词与属性路径来自 v1 链接层的两张表（v1_link.cpp），所以 `--link` 认什么，
//     补全就给什么；
//   · 属性枚举词来自 v1_types.cpp 的 §5.2 类型表；
//   · 颜色角色来自 v1_types.cpp 的六角色表（§A1）；
//   · 函数名 / 内建值名 / 保留字是这一层自己列的 —— 唯一的一份手写表，
//     `--selftest-v1` 的「名字表」那两项会逐个和类型推断对一遍，防止它悄悄和求值层走散。
//
// 这一层只读：不改变解析 / 链接 / 求值的任何行为。
// ===========================================================================

#include <string>
#include <string_view>
#include <vector>

namespace mf {
namespace v1 {

// 类型词：已实现（global / group / rect / ellipse / line / path / text），按字母序
void typeNames(std::vector<std::string>& out);
// 留词（认识但未实现：math / particles）+ 死词（v1 删掉的：roundrect / curve / …）。
// 补全里要能看见 —— 写下去会得到 §11 的「认识但未实现 / 这是 v1 删掉的词」提示。
void reservedTypeNames(std::vector<std::string>& out);

// 某个类型允许的属性**路径**（完整写法：`place.at` / `paint.color`；`value.*` 通配不列）。
// 返回 false = 这个类型词不认识（out 不动）。
bool attrPathNames(std::string_view type, std::vector<std::string>& out);
// 所有属性路径的并集（补全的全局词表用）
void allAttrPathNames(std::vector<std::string>& out);

// 某条属性路径的枚举词（§5.2 的表格）。空 = 这条属性不是枚举。
void attrEnumWords(std::string_view path, std::vector<std::string>& out);

// 六个颜色角色（§A1）：bg / bgAlt / fg / fgDim / accent / accent2
void colorRoleNames(std::vector<std::string>& out);

// §7.3 的函数名（外加 if / rgba / mix / fade / hash）
void functionNames(std::vector<std::string>& out);

// 内建值：t / frame / fps / pi / tau / e，和作用域内建值 i / u（§9.3）、len / head（§13.11）
void builtinValueNames(std::vector<std::string>& out);

// §7.5 的五个保留字：if / and / or / not / over
void keywordNames(std::vector<std::string>& out);

// §6 的四个缓动名（linear / easeIn / easeOut / easeInOut）。它们是写在帧表里的语言词，
// 不是关键字也不是枚举属性 —— 单独一张表，补全和着色都要认。
void easingNames(std::vector<std::string>& out);

}  // namespace v1
}  // namespace mf
