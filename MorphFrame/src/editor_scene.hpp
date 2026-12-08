#pragma once

// ===========================================================================
// editor_scene.hpp —— 编辑器的 v1 适配层：v1 语法树 → 编辑器视图模型
// ===========================================================================
//
// 编辑器的五个视图（轨道 / 节点表 / 体检 / 节点树 / 预览）是在 `scene::SceneDecl`
// 这套视图模型上写的。`.mfscene` 只剩 v1 前端之后，视图不该跟着重写一遍 ——
// 所以中间加这一层：**v1 的语法树翻成视图模型**，视图代码基本不动。
//
// 三条约定（改这里之前先读）：
//
//   1. **属性 key 是 v1 的完整路径**（`paint.color` / `stack.alpha`），和
//      `--set-value <节点>.paint.color` 的写法一致。视图里按最后一段比对的旧代码
//      已经跟着改过（体检里那两条），别在这里把路径拆短。
//   2. **值源三种形态各有落点**（§5）：
//        · 纯字面量（数字 / 字符串 / 向量 / 颜色角色 / 枚举词，含 `-2` 这种带符号的）
//          → `isConstant` + `Value{kind, …, line, col, endCol}`；
//        · 表达式          → `isExpr = true`（**expr 留空**：视图只把它当布尔用，
//                            全项目没有任何地方把表达式格式化成文本，见 design 的 M1 实测）；
//        · 帧表            → `Keyframe{time, over, ease, value}`（键在链接期已折叠成常量）；
//        · 列表（点表 / dash）→ `isExpr = true`（视图模型没有列表这一格）。
//   3. **每个值都带源码区间**（行 + 起始列 + 结尾列，按码点、闭区间）：双击改值、
//      拖关键帧只替换这一段。endCol 复用 `v1_surgery.cpp` 里那个值结尾扫描器
//      （`valueSpanInSource`），不另写一套。
//
// 这一层只做搬运，不做检查：解析 / 链接的报错都在 v1 那边（文案与行列也是 v1 的）。
// ===========================================================================

#include <string>
#include <vector>

#include "scene/scene_lexer.hpp"  // scene::Token / scene::TokKind（编辑器那套 token 形状）
#include "scene/scene_types.hpp"
#include "scene/v1/v1_ast.hpp"

namespace mf {
namespace ed {

// 把 v1 语法树翻成编辑器视图模型。source 是源码全文（算 endCol 用）。
// source 传空串时值仍然带行列，只是 endCol 退回值的起点（无头自检那种没源码的场合）。
void toViewModel(const v1::Scene& src, const std::string& path, const std::string& source,
                 scene::SceneDecl& out);

// 编辑器**唯一**的解析入口：v1 解析 → 链接 → 视图模型。
//   · 失败时 error 是 v1 的诊断文本（带源窗口），line / col 是那条诊断的行列
//     （UI 的「点横幅跳到第 N 行」用它；0 = 没有位置）；
//   · 成功时 outScene 是 v1 语法树（预览求值要它），outDecl 是视图模型。
// `.xmfscene` 的 x 层（let / repeat / fn）**不在 v1 里**，所以编辑器现在只认 `.mfscene`。
bool parseForEditor(const std::string& text, const std::string& path, v1::Scene& outScene,
                    scene::SceneDecl& outDecl, std::string& error, int& line, int& col);

// 词法（语法着色 + 补全词表用）：v1 lexer 的 token 换成编辑器认的那套 `scene::TokKind`
// （映射表见 .cpp）。编辑器**没有第二套词法**：着色 / 「文件里出现过的标识符」都走这里。
// 失败时 diag 里是第一个词法错误，但已经切出来的 token 仍然留下 ——
// 敲到一半的引号不该让整篇代码当场掉色。
bool tokenizeForEditor(const std::string& text, std::vector<scene::Token>& out, scene::Diag& diag);

}  // namespace ed
}  // namespace mf
