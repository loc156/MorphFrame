#pragma once

// ===========================================================================
// x_parser.hpp —— `.xmfscene` 语法分析（design\x-layer-v1.md §2–§6）
// ===========================================================================
//
// 只做源文本 → x::Scene。**不脱糖、不查属性表、不求值**。
// 复用 v1 lexer（allowDollar=true）和 v1 的表达式 AST；m 部分（节点 / 属性 /
// 值源 / 帧表）的语法与 v1 一致，差别只在顶层和 repeat 体里多出
// let / fn / repeat / template / inherit。
// ===========================================================================

#include <string>
#include <string_view>

#include "scene/v1/v1_parser.hpp"  // v1::ParseError
#include "scene/x/x_ast.hpp"

namespace mf {
namespace x {

bool parseX(std::string_view source, Scene& out, v1::ParseError& error);

}  // namespace x
}  // namespace mf
