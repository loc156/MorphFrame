#pragma once

// ===========================================================================
// scene_parser.hpp —— 语法 + 链接：文本 → SceneDecl
// ===========================================================================
// 两步合一：
//   1. 语法：一行一条语句，节点可以带 `{ }` 体（里面同时装子节点和自身轨道）。
//   2. 链接：查类型 / 查属性名 / 查值类型 / 查必需属性 / 查轨道时间。
//
// 链接期报错是刻意做的重活（scene-model §10）：写场景基本是试错，报错质量决定
// 体验，所以「未知属性名」「值类型不符」都在**开始渲染之前**报掉，并且列出可用项。
// 错误是硬停，不做恢复（§8：没有异常，错误是硬停）。
// ===========================================================================

#include <string>
#include <vector>

#include "scene_types.hpp"

namespace mf {
namespace scene {

// 已实现的节点类型清单：「group / rect / ...」（报错和 --help 用）。
std::string sceneTypeList();

// 某个节点属性允许的「名字」清单（编辑器做候选下拉用）。没有候选返回 false。
// 候选表就是属性表本身，不另抄一份。
bool scenePropertyWords(const std::string& nodeType, const std::string& prop,
                        std::vector<std::string>& out);

// ---- 只读词表（编辑器的补全用）----
// 和上面两条一样，词表只有**一份**（属性表 / 类型表本身）—— 编辑器不另抄语言知识。
// 这三个函数只读，不改变解析行为。
void sceneTypeNames(std::vector<std::string>& out);         // 15 个已实现类型 + 保留的 field
void scenePropertyKeyNames(std::vector<std::string>& out);  // 所有属性名的并集（含 canvas / duration）
void sceneKeywordNames(std::vector<std::string>& out);      // let / repeat / over / 缓动名 / 枚举词

// 从文本解析（path 只用于报错）。
// extended = 允许 .xmfscene 的扩展语法（`let` 等，全部在加载期展开）。
// outDiag（可选）用来拿回**结构化**的位置：报错文案里已经贴了行列，但 UI 需要
// 「点一下横幅跳到那一行」，从字符串里再抠行号太脆。
bool parseSceneText(const std::string& source, const std::string& path, SceneDecl& out,
                    std::string& error, bool extended = false, Diag* outDiag = nullptr);

// 从文件读（UTF-8，剥 BOM）再解析。扩展名决定方言：`.xmfscene` → extended。
bool loadSceneFile(const std::string& path, SceneDecl& out, std::string& error);

}  // namespace scene
}  // namespace mf
