#pragma once

// ===========================================================================
// v1_parser.hpp —— `.mfscene` **v1** 语法分析（design\mfscene-v1.md §3 / §5 / §6 / §7）
// ===========================================================================
//
// 只做一件事：源文本 → 语法树。**不链接**（不查类型表 / 属性表 / 颜色角色 / 枚举）,
// **不求值**，也**不做任何渲染**。§3 那句"解析不依赖属性表"就靠这条边界成立。
//
// 解析期间唯一会报的语义类错误，都是"不需要任何表就能判定"的：
//   · 同一条属性在一个节点里定义了两次（§5）
//   · 空帧表、只有一个关键帧的表（§6）
//   · `global` 出现两次、`global` 里有子节点（§4）
// ===========================================================================

#include <string>
#include <string_view>

#include "scene/v1/v1_ast.hpp"

namespace mf {
namespace v1 {

struct ParseError {
    int line = 0;
    int col = 0;
    std::string message;
};

bool parseScene(std::string_view source, Scene& out, ParseError& error);

}  // namespace v1
}  // namespace mf
