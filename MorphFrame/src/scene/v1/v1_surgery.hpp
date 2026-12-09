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

// ---------------------------------------------------------------------------
// 源码区间：编辑器要知道「这个值占源码里的哪一段」（双击改值 / 拖关键帧只替换这一段）
// ---------------------------------------------------------------------------
// 值结尾的扫描规则**只有一份**，就在本文件里（括号内可以跨行、字符串与注释跳过、
// 括号外遇到换行 / `}` / `;` 就结束）。编辑器视图模型的转换器通过下面这个函数拿 endCol，
// 不另写一个扫描器 —— 两套扫描器迟早对不上，改值就会吃掉相邻的字符。
struct SourceSpan {
    int line = 0;    // 1 起（值起点所在行）
    int col = 0;     // 1 起，按码点（闭区间起点）
    int endLine = 0; // 1 起（值结尾所在行；跨行表达式时和 line 不同）
    int endCol = 0;  // 1 起，按码点，**闭区间**
};

// 扫的是「什么」—— 三种东西的结尾规则不同，但实现只有一份（v1_surgery.cpp）。
enum class SpanMode {
    // 属性的整个值：`(960, 540)` / `2 * 3` / 列表。括号外撞到换行 / `}` / `;` 才停。
    Value,
    // 帧表里某个键的值：规则同 Value，**但尾巴上的缓动名不算值**。
    // `@2 1 easeInOut;` 里值是 `1`，`easeInOut` 是这个键的属性（§6）——
    // 曾经按 Value 扫，改值时把 `easeInOut` 一起换掉，曲线静默变了、还解析得过。
    KeyValue,
    // 单个词：关键帧的 `@0` 时间 / `over` 时长。括号外撞到空白就停
    // （`@0 5;` 里时间是 0、值是 5）；`@(1 + 0.5)` 这种括号内的空格不算。
    Word,
};

// 从 (line, col) 处往后扫出它的区间。
bool valueSpanInSource(const std::string& source, int line, int col, SpanMode mode, SourceSpan& out,
                       std::string& error);

// 拖关键帧：把 `<节点>.<属性路径>` 的第 keyIndex 个键的时间改成 newTime。
bool moveKeyframeInFile(const std::string& path, const std::string& nodeAndProp, int keyIndex,
                        double newTime, std::string& error);

}  // namespace v1
}  // namespace mf
