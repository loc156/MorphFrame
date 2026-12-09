#pragma once

// ===========================================================================
// x_print.hpp —— v1::Scene → 规范 `.mfscene` 文本（`--desugar` 用）
// ===========================================================================
//
// 规范格式：无注释、2 空格缩进、一条属性一行、帧表一项一行。
// 数字优先用源码里的字面量文本（`1E-6` 不被改写）；生成的数用最短往返的十进制。
// 同一个打印器将来做 `--fmt`（design\mfscene-v1.md §11）。
// ===========================================================================

#include <string>

#include "scene/v1/v1_ast.hpp"

namespace mf {
namespace x {

std::string printScene(const v1::Scene& scene);

}  // namespace x
}  // namespace mf
