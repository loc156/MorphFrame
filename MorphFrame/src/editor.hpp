#pragma once

// ===========================================================================
// editor.hpp —— 第 3 步：编辑器（文本编辑器 + 可开关的数据视图 + 控制台）
// ===========================================================================
//
// 定位（README「开编辑器」一节）：**文本即真理，其它视图都是同一份文本的另一种看法。**
//
//   · 打开是**一个文本编辑器**（词法着色 + 补全），别的视图（画面 / 节点树 /
//     数据面板 / 控制台）按需打开 —— 默认只开文本，别一上来铺满五个窗格。
//   · 它只读场景文本、改场景文本；没有时序状态（scene-model §12）：
//     窗口里的一切都能由「文件 + 帧号 + 光标」重建，播放头是帧号派生出来的。
//   · 界面全部是 DrawList（和播放器的 HUD 同一条路），不引 UI 框架、不用 GDI 控件。
//   · 预览 = 现成的 evaluateScene + Renderer::drawWindow，不写第二个渲染器。
//
// 「文件永远可解析」这条不变：文本改动只要**能解析**就立刻写盘；
// 解析不过就只留在内存里（状态条标 `*`），磁盘上的文件还是上一版能跑的。
// ===========================================================================

#include <string>

namespace mf {

struct EditorOptions {
    std::string sceneFile;
    std::string theme = "paper";   // 编辑器默认纸面（项目自己的设计语言）
    double fps = 60.0;
    int width = 1600;
    int height = 900;
    int tab = 0;                   // 右栏：0 轨道 / 1 节点表 / 2 体检（--editor-shot 用）
    std::string openValue;         // --editor-open <节点>.<属性>：直接把改值框摆出来（调试/截图）

    // ---- 界面缩放 ----
    // 0 = 不指定：开窗口时按 DPI / 上次保存的值；截图时按 1.0（可复现）。
    // >0 = 直接用这个值（`--editor-zoom 1.5`）。所有字号和行高一起乘它。
    float zoom = 0.0f;

    // ---- 无头截图用的「摆姿势」入口 ----
    // 视图列表，逗号分隔：text,preview,tree,inspector,console。空 = 默认（text + console）。
    std::string views;
    std::string caret;      // "<行>:<列>"：把文本光标摆到这儿
    std::string selection;  // "<行>:<列>-<行>:<列>"：把选区摆出来（验证选区绘制）
    std::string complete;   // 打开补全并把前缀填成这个（验证补全排版）
    std::string ime;        // 摆一个输入法组合串（验证自绘的组合串，无头也能看）
    std::string command;    // 先跑一条 `:` 命令再截屏（验证控制台）
};

// 开窗口跑编辑器。场景读失败也开窗（画面里显示错误，改好按 Ctrl+R / :reload 重读）。
int runEditor(const EditorOptions& opt);

// 离屏渲染一张编辑器界面（不开窗口）。没有 GUI 也能验证排版 ——
// `MorphFrame.exe scenes\x.xmfscene --editor-shot out\ui.png`。
bool renderEditorShot(const EditorOptions& opt, long long frame, const std::wstring& outPath,
                      std::string& error);

// 自检（不开窗、不用渲染器）：拿真实的文本手术跑一遍打字 / 撤销 / 补全 / 未闭合错误，
// 每一步都和磁盘上的文件对一遍，结束把文件恢复原样。
// 用途和 `--scrub-check` 一样：**改编辑器之后跑一遍**，别靠手点。
//   MorphFrame.exe scenes\tangent.xmfscene --editor-selftest
bool runEditorSelfTest(const EditorOptions& opt, std::string& error);

// 命令行版的关键帧搬移：把 `<节点名>.<属性>` 的第 keyIndex 个关键帧时间改成 newTime。
// 和编辑器里拖动走**同一条**文本手术（只替换源码那一段数字），改完必须还能解析，否则不动文件。
bool moveKeyframeInFile(const std::string& path, const std::string& nodeAndProp, int keyIndex,
                        double newTime, std::string& error);

// 命令行版的「双击改值」：target 是 `<节点>.<属性>` 或 `<节点>.<属性>@<关键帧序号>`。
bool setValueInFile(const std::string& path, const std::string& target, const std::string& text,
                    std::string& error);

}  // namespace mf
