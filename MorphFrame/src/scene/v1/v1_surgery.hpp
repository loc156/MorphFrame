#pragma once

// ===========================================================================
// v1_surgery.hpp —— 命令行版文本手术（改一个值 / 挪一个关键帧）
// ===========================================================================
//
// 迁移前这两个操作绑在 v0.2 的场景模型上（`scene::SceneDecl`）。v1 成为唯一前端后，
// 它们必须认 v1 的语法：多级属性路径（`.paint.color`）、帧表（`@t v`）、列表值。
//
// 做法和编辑器窗口里一致：**只替换源码里的那一段**，改完再解析一遍，解析不过就不动文件。
// 这样"改文件"永远是可验证的：diff 只有一行，失败的改动一个字节都不落盘。
// ===========================================================================

#include <string>

namespace mf {
namespace v1 {

// 双击改值：`<节点>.<属性路径>[@<关键帧序号>] = <新文本>`。
// 属性路径可以写全（`paint.color`），也可以只写最后一段（`color`）—— 后者在
// 只有一个候选时才会被接受，多个候选会列出来让你写全。
bool setValueInFile(const std::string& path, const std::string& target, const std::string& newText,
                    std::string& error);

// 拖关键帧：把 `<节点>.<属性路径>` 的第 keyIndex 个键的时间改成 newTime。
bool moveKeyframeInFile(const std::string& path, const std::string& nodeAndProp, int keyIndex,
                        double newTime, std::string& error);

}  // namespace v1
}  // namespace mf
