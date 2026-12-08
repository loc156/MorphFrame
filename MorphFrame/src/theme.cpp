// ===========================================================================
// theme.cpp —— 三套主题预设
// ===========================================================================
//
// 这三套是为了「先各跑一张图看效果」准备的，色值都是初值，随便改 ——
// 改完重新编译，同一张 poster 就能对比。
//
// 判断标准只有一条：**画面里是不是只有一个元素是「亮」的**。
// 如果一眼扫过去有好几处抢眼，就是主题配错了，不是内容的问题。
// ===========================================================================

#include "theme.hpp"

namespace mf {

const std::vector<Theme>& allThemes() {
    static const std::vector<Theme> themes = {
        // ---------------------------------------------------------------
        // 深场（Deep Field）—— 暗底 + 暖白墨 + 单一暖色强调
        // 适合粒子、发光类内容；公式在暗底上「量感」偏弱。
        // ---------------------------------------------------------------
        Theme{
            "deep", "深场",
            /*bg      */ Color::rgb(0x0E1116),
            /*ink     */ Color::rgb(0xE8E4DB),
            /*inkDim  */ Color::rgb(0x7A8288),
            /*accent  */ Color::rgb(0xDFA24C),
            /*accent2 */ Color::rgb(0x79C7B4),
            /*surface */ Color::rgb(0x1A2027),
            "Segoe UI", "Consolas",
            /*hair */ 1.0f, /*body */ 1.6f, /*heavy */ 2.4f,
            /*misreg*/ false, /*misregOffset*/ 0.0f, /*misregMinSize*/ 34.0f,
            /*glow*/ 0.07f, /*vignette*/ 0.24f, /*grain*/ 0.05f,
        },

        // ---------------------------------------------------------------
        // 制图台（Drafting Table）—— 暖白纸 + 近黑墨 + 朱红
        // 像工程制图 / 老教科书。靠标注线、方格、纸感建立层次，
        // 是最适合硬核数学的一套。
        // ---------------------------------------------------------------
        Theme{
            "paper", "制图台",
            /*bg      */ Color::rgb(0xF4F1E9),
            /*ink     */ Color::rgb(0x1B1C20),
            /*inkDim  */ Color::rgb(0x8A8880),
            /*accent  */ Color::rgb(0xC0392B),
            /*accent2 */ Color::rgb(0x2C5E6B),
            /*surface */ Color::rgb(0xE7E2D6),
            "Segoe UI", "Consolas",
            /*hair */ 1.0f, /*body */ 1.7f, /*heavy */ 2.8f,
            /*misreg*/ false, /*misregOffset*/ 0.0f, /*misregMinSize*/ 34.0f,
            /*glow*/ 0.0f, /*vignette*/ 0.10f, /*grain*/ 0.06f,
        },

        // ---------------------------------------------------------------
        // 套印（Misregistration）—— 米色纸 + 双色错位，像旧印刷品
        // 辨识度最高，但「硬核数学」用它显得文艺；适合章节卡和片头。
        // ---------------------------------------------------------------
        Theme{
            "misreg", "套印",
            /*bg      */ Color::rgb(0xEFE9DD),
            /*ink     */ Color::rgb(0x1A1A1A),
            /*inkDim  */ Color::rgb(0x8A8175),
            /*accent  */ Color::rgb(0xD24B33),
            /*accent2 */ Color::rgb(0x2F4F6F),
            /*surface */ Color::rgb(0xE2DACA),
            "Segoe UI", "Consolas",
            /*hair */ 1.0f, /*body */ 1.8f, /*heavy */ 3.0f,
            /*misreg*/ true, /*misregOffset*/ 1.2f, /*misregMinSize*/ 34.0f,
            /*glow*/ 0.0f, /*vignette*/ 0.08f, /*grain*/ 0.07f,
        },

        // ---------------------------------------------------------------
        // 虚空（Void）—— 纯黑底 + 冷青/洋红，给观赏性粒子、光晕那条线用
        //
        // 黑底和另外三套的材质规则不一样，三条都在这里关掉：
        //   · grain：材质层是 `bg ± 0.045`，在 #000 上就是 ±11/255 的雪花，
        //     「纯黑」会变成「脏黑」；粒子片也不想要纸纹。
        //   · vignette：黑底上压暗等于没压（四角本来就是黑的），空间感交给 glow 节点。
        //   · glow：背景提亮在黑底上会变成一块灰雾，同理关掉。
        // 两个强调色一冷一暖：冷青做主体，洋红只做第二焦点（设计规则没变：一帧一个焦点）。
        // ---------------------------------------------------------------
        Theme{
            "void", "虚空",
            /*bg      */ Color::rgb(0x000000),
            /*ink     */ Color::rgb(0xF2F5F7),
            /*inkDim  */ Color::rgb(0x5B6570),
            /*accent  */ Color::rgb(0x54E6D6),
            /*accent2 */ Color::rgb(0xFF5C8A),
            /*surface */ Color::rgb(0x0B1014),
            "Segoe UI", "Consolas",
            /*hair */ 1.0f, /*body */ 1.6f, /*heavy */ 2.4f,
            /*misreg*/ false, /*misregOffset*/ 0.0f, /*misregMinSize*/ 34.0f,
            /*glow*/ 0.0f, /*vignette*/ 0.0f, /*grain*/ 0.0f,
        },
    };
    return themes;
}

const Theme* findTheme(const std::string& name) {
    for (const Theme& t : allThemes()) {
        if (t.name == name) return &t;
    }
    return nullptr;
}

const Theme& defaultTheme() { return allThemes().front(); }

std::string themeNameList() {
    std::string s;
    for (const Theme& t : allThemes()) {
        if (!s.empty()) s += "|";
        s += t.name;
    }
    return s;
}

namespace {

Color mixColor(const Color& a, const Color& b, float t) {
    return Color{a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t,
                 a.a + (b.a - a.a) * t};
}

// 在背景亮度上做一个**对称**的绝对偏移（±d），形成一明一暗两种斑点。
// 关键：偏移量是绝对值而不是「朝白/朝黑混合」—— 后者在浅底上会让暗点远强于亮点，
// 整幅画面被压暗 6%（实测 243.8 → 227.8）。
Color shiftColor(const Color& c, float d) {
    const auto clamp01 = [](float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); };
    return Color{clamp01(c.r + d), clamp01(c.g + d), clamp01(c.b + d), c.a};
}

}  // namespace

void drawBackdrop(DrawList& dl, const Theme& theme) {
    // 一块远大于画布的矩形：输出是方图/竖版时，边条也不会露出没上材质的地方。
    const Rect page{-4000.0f, -4000.0f, 10000.0f, 10000.0f};
    const Vec2 center{960.0f, 540.0f};

    // 1. 中心提亮。纯色底之所以「平板」，是因为整幅只有一个亮度；
    //    给中心加 5~8% 的亮度，眼睛就会读成「有光」而不是「一块颜色」。
    if (theme.glow > 0.0f) {
        const Color inner = mixColor(theme.bg, Color::rgb(0xFFFFFF), theme.glow);
        dl.radial(page, center, 1250.0f, inner.fade(1.0f), theme.bg.fade(1.0f));
    }

    // 2. 噪点。叠在渐变之上、内容之下：它是「纸」的一部分，不该盖住文字。
    if (theme.grain > 0.0f) {
        const float d = 0.045f;  // ±11.5/255，肉眼差不多「盯着才看见」
        dl.grain(page, 256.0f, shiftColor(theme.bg, +d).fade(theme.grain),
                 shiftColor(theme.bg, -d).fade(theme.grain));
    }

    // 3. 暗角。四角压暗一点，画面就有边界感，不会「飘出去」。
    if (theme.vignette > 0.0f) {
        dl.radial(page, center, 1050.0f, Color::rgb(0x000000).fade(0.0f),
                  Color::rgb(0x000000).fade(theme.vignette));
    }
}

}  // namespace mf
