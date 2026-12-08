#pragma once

// ===========================================================================
// theme.hpp —— 视觉主题（调色板 + 字体 + 线宽梯度）
// ===========================================================================
//
// 设计约束（判断一个主题「成立」的标准，改预设时对着看）：
//
//   1. **颜色只编码「焦点」，不编码「类别」**。
//      任何一帧里最多一个元素用 accent。不是「蓝的是 A、红的是 B」那种按类别
//      分色 —— 那是 Manim 的做法，画面会花。
//   2. **三个层级**：ink（在讲的东西）/ inkDim（辅助、注释、参考线）/ accent（此刻的焦点）。
//   3. **线宽三档**：hair（参考线、网格）/ body（主体）/ heavy（强调）。
//   4. 背景不要纯黑也不要纯白 —— 纯色底上任何一点材质都会显得脏。
//
// 想加新主题：在 theme.cpp 的 allThemes() 里加一条，改 --theme 就能看到。
// ===========================================================================

#include <string>
#include <vector>

#include "render/draw_list.hpp"

namespace mf {

struct Theme {
    std::string name;   // 命令行用：paper / deep / misreg / void
    std::string label;  // 打在画面上的中文名

    Color bg;       // 背景
    Color ink;      // 主墨：标题、正文、主要线条
    Color inkDim;   // 辅助墨：注释、参考线、非重点
    Color accent;   // 强调：整幅画面只允许一个元素用它
    Color accent2;  // 次强调：对照物 / 参考点
    Color surface;  // 面板、填充块（比背景略亮/略暗）

    std::string fontBody;
    std::string fontMono;

    float hair = 1.0f;   // 细线
    float body = 1.6f;   // 主线
    float heavy = 2.4f;  // 强调线

    // 套印主题专用：文字用 accent2 偏移复写一遍，模拟双色印刷对不齐。
    bool misregistration = false;
    float misregOffset = 1.6f;
    // 只有这么大的字才加错位。小字号上偏移量占笔画比例太大，看着就是「糊」不是「印」。
    float misregMinSize = 34.0f;

    // ---- 材质层（0 = 关）----
    // glow 把画面中心提亮一点（暗色主题专用，纯黑底是最不讨好的状态）；
    // vignette 把四角压暗，给画面一点「空间」；
    // grain 是平铺噪点，纸纹/胶片颗粒。这三个都很淡，盯着才看得见 —— 这是对的。
    float glow = 0.0f;
    float vignette = 0.0f;
    float grain = 0.0f;
};

// 找不到返回 nullptr（调用方负责报错，不要静默套默认值）。
const Theme* findTheme(const std::string& name);

// 默认主题（找不到时兜底用）。
const Theme& defaultTheme();

const std::vector<Theme>& allThemes();

// "paper|deep|misreg"，给 --help 用。
std::string themeNameList();

// 画材质层：中心提亮 + 噪点 + 暗角。必须在场景内容之前、且在相机变换压好之后调用，
// 这样它和内容处在同一个设计空间里（换分辨率时质感跟着一起缩放）。
void drawBackdrop(DrawList& dl, const Theme& theme);

}  // namespace mf
