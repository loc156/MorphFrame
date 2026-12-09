#pragma once

// ===========================================================================
// v1_math.hpp —— v1 的 `math` 公式排版（窄范围，见 design\math-v1.md）
// ===========================================================================
//
// 只做**一行公式**：分数、上下标、根号、积分/求和/连乘巨算符、文本与运算符。
// 不做完整 LaTeX、不做多行、不做伸缩括号；语法是老内容那套：
//   frac(a, b)  sqrt(x)  x^2  x_1  ∫_0^1  ∑_{i=1}^{n}
// 也接受 Unicode 符号和少量反斜杠别名（\frac / \sqrt / \pi …）。
//
// 排版结果是与求值层无关的文本 run + 规则线；由 v1_scene 转成 DrawList。
// 坐标约定：y 向下，公式基线为 0；ascent 在基线上方（正数），descent 在下方。
// ===========================================================================

#include <string>
#include <string_view>
#include <vector>

namespace mf {
namespace v1 {

struct TextMetrics;

namespace math {

struct Run {
    std::string text;
    float x = 0.0f;
    float baseline = 0.0f;
    float size = 0.0f;
    bool italic = false;
};

struct Rule {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
};

// 根号的斜笔 / 上划线：比“√ 字形 + 横线”可靠，不依赖字体的 advance width。
struct Segment {
    float x1 = 0.0f;
    float y1 = 0.0f;
    float x2 = 0.0f;
    float y2 = 0.0f;
};

struct Layout {
    float width = 0.0f;
    float ascent = 0.0f;
    float descent = 0.0f;
    std::vector<Run> runs;
    std::vector<Rule> rules;
    std::vector<Segment> segments;
};

struct Options {
    float fontSize = 32.0f;
    TextMetrics* metrics = nullptr;
    std::string family = "Cambria Math";
};

bool layoutFormula(std::string_view formula, const Options& options, Layout& out,
                   std::string& error);

// 只查语法（链接期用）：不量宽、不排版，也不求值。
bool validateFormula(std::string_view formula, std::string& error);

}  // namespace math
}  // namespace v1
}  // namespace mf
