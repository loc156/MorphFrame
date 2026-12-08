#pragma once

// ===========================================================================
// v1_dump.hpp —— 语法树的文本打印 + §11 的诊断格式
// ===========================================================================
//
// 两个用途：
//   1. `--ast`：把解析结果打成可读的树（验证"解析不依赖属性表"最直接的办法 ——
//      树里只有作者写的东西，没有任何默认值或类型推断结果）。
//   2. 诊断：§11 要求"保留行 + 列，并展示**以出错列为中心**的源窗口"，
//      取代旧的"整行截断"。这里连中文宽度也算了，不然中文行上的 ^ 会歪。
// ===========================================================================

#include <string>

#include "scene/v1/v1_ast.hpp"

namespace mf {
namespace v1 {

std::string dumpScene(const Scene& scene, const std::string& pathForHeader);

// 读场景文件（wide 路径 + 剥 BOM）。失败返回 false，error 里是中文原因。
bool loadSceneSource(const std::string& pathUtf8, std::string& source, std::string& error);

// 读文件 → 解析 → 出文本。
//   成功：outText 是树，返回 true。
//   失败：outText 是格式化好的诊断（含源窗口），返回 false。
bool dumpSceneFile(const std::string& pathUtf8, std::string& outText);

// §11 的诊断：`路径:行:列: 消息` + 源窗口 + 指向出错列的 ^
std::string formatDiagnostic(const std::string& path, const std::string& source, int line,
                             int col, const std::string& message);

}  // namespace v1
}  // namespace mf
