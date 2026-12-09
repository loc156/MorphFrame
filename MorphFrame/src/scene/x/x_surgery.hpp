#pragma once

// ===========================================================================
// x_surgery.hpp —— `.xmfscene` 的命令行文本手术（第一版）
// ===========================================================================
//
// 只支持**手写节点**上的属性：`x::desugar` 会给 repeat / template 展开出来的
// 节点和属性写 `origin`；带 origin 的目标直接拒绝（改哪一份、改模板还是改实例
// 还没定，别假装能改）。手写节点的属性仍然是 x 源码里的那一段，改完
// parseX → desugar → link 都通过才落盘。
// ===========================================================================

#include <string>

namespace mf {
namespace x {

bool setValueInFile(const std::string& path, const std::string& target, const std::string& newText,
                    std::string& error);

// 搬一个关键帧的时间：只支持手写节点（生成节点拒绝）。
bool moveKeyframeInFile(const std::string& path, const std::string& target, int keyIndex,
                        double newTime, std::string& error);

}  // namespace x
}  // namespace mf
