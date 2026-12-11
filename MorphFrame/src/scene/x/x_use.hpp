#pragma once

// ===========================================================================
// x_use.hpp —— `use "…mfdecl"`：把库文件里的声明并到入口场景里
// ===========================================================================
//
// 库文件（`.mfdecl`）是"标准库"的载体：只能写 `let` / `fn` / `template`——
// 不能有节点、不能有 `global`，也不能有 `repeat` / `inherit`（它们都会生成节点）。
// 这一条在加载期检查，所以库文件不会被误当成一个 0 节点的场景。
//
// **行号**：库文件的语句在合并时整体加 `lineBase`，避免和入口文件的行号撞车。
// 打印诊断时用 `SourceBook::rewrite` 翻回「库文件 X 第 N 行」，并把坐标落到 `use`
// 那一行 —— v1 的 caret 只能画入口文件的源，所以库内错误指着 `use`、消息里写清真实位置。
// 这是第一版的取舍：等要做跨文件 caret 时再换成真正的 source map。
// ===========================================================================

#include <string>
#include <vector>

#include "scene/x/x_ast.hpp"
#include "scene/x/x_desugar.hpp"

namespace mf {
namespace x {

// 一个被 use 进来的库文件。
struct LibFile {
    std::string path;    // 作者写的路径（显示用）
    std::string source;  // 全文（留给以后做跨文件 caret）
    int lineBase = 0;    // 合成行号的原点
    int useLine = 0;     // 它的 use 语句在**父文件**里的行号（已是父文件的合成行号）
    int useCol = 0;
    int parent = -1;     // 父库下标；-1 = 直接写在入口文件里
};

struct SourceBook {
    std::string entryPath;
    std::vector<LibFile> libs;

    // 把一条诊断从合成行号翻回入口文件坐标；返回 true = 确实改写过。
    // 嵌套 use 会一层层跳：库里的 use 又落在父库的区间里，直到回到入口文件。
    bool rewrite(int& line, int& col, std::string& message) const;

    // 给一组诊断逐条改写。x::Diag / v1::EvalIssue / v1::Diagnostic 都有 line/col/message
    // 这三个成员，所以这里用模板就够，不用为每种类型写一遍。
    template <typename DiagT>
    void rewriteAll(std::vector<DiagT>& diags) const {
        for (DiagT& d : diags) rewrite(d.line, d.col, d.message);
    }
};

// 解析入口场景里的 use 链，把库里的声明插回 use 所在的位置（依赖在前），并删掉 use 语句。
// 返回 false 表示有错；diags 的行列已经是**入口文件**坐标。
bool loadUses(const std::string& entryPath, Scene& scene, SourceBook& book,
              std::vector<Diag>& diags);

// `.mfdecl` 判据（大小写不敏感）。
bool isDeclFile(const std::string& path);

}  // namespace x
}  // namespace mf
