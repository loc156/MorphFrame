// ===========================================================================
// editor_views.cpp —— 编辑器的「画」：布局 + 五个视图 + 命中测试
// ===========================================================================
//
// 规矩（和 editor.cpp 的分工）：
//
//   · 这里**只画**，不写盘、不改模型（除了 buildUi 顺手填的文字度量缓存）。
//     所有几何都从 layoutFor() 来，指针和键盘走的 hitTest* 用的是同一份 ——
//     所以点到的一定是画出来的东西。
//   · 视图默认只开「文本 + 控制台」。其余三个（画面 / 节点树 / 数据面板）是
//     可以随时打开的独立视窗：顶栏的小开关点一下就开，`:view` 命令也能开。
//   · 文本视图是主视图：词法着色 + 行号 + 光标 + 补全浮层。着色用的是
//     `ed::tokenizeForEditor()`（v1 lexer）的 token 位置，**没有第二套词法**。
//   · 预览就是 v1::evaluateFrame 出来的那张 DrawList 平移到预览矩形里 —— 和播放器、
//     导出是同一套绘制指令。
//
// 视觉规格：纸面底 + 实心面板 + 只画横分隔线；墨色三级 + 一个强调色。
// 强调色给「此刻的焦点」：播放头、文本光标。语法着色只用 accent2 / ink / inkDim。
// ===========================================================================

#include "editor_internal.hpp"
#include "scene/v1/v1_names.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace mf {
namespace ed {
namespace {

// 下面两个在文件后半定义，但布局（computeLayout）要先用：错误横幅的几何要在布局里算一次，
// 画和点才有同一份矩形（点了就跳到出错那一行）。
std::vector<std::string> wrapUtf8(const std::string& s, std::size_t perLine, std::size_t maxLines);
const std::string& overlayError(const Editor& e);
// 光标跟随要用：一行里第 col 列的像素偏移（定义在本文件后半）
float colOffset(Editor& e, const std::string& line, int col);
// DrawList::text 的 align / valign 取值（和 scene 层的 alignValue / valignValue 一致）
constexpr int kLeft = 0;
constexpr int kCenter = 1;
constexpr int kRight = 2;
constexpr int kTop = 0;
constexpr int kMiddle = 1;
constexpr int kBottom = 2;

std::string fileName(const std::string& path) {
    const std::size_t cut = path.find_last_of("\\/");
    return cut == std::string::npos ? path : path.substr(cut + 1);
}

// ===========================================================================
// 视图名：命令、--editor-view 和顶栏小开关共用一张表
// ===========================================================================

struct ViewInfo {
    const char* name;   // 命令里写这个
    const char* label;  // 顶栏上显示这个
};

const ViewInfo kViewInfo[ViewCount] = {
    {"text", "文本"},      {"preview", "画面"}, {"tree", "节点"},
    {"inspector", "数据"}, {"console", "控制台"},
};

// ===========================================================================
// 布局
// ===========================================================================
// 一处算完，画和点共用。缩放在这里统一乘进去：字号、行高、栏宽、面板间距
// 全部跟着走 —— 「字太小」不能只调字号，行高不跟就会挤成一团。

Layout computeLayout(const Editor& e) {
    Layout L;
    L.w = e.drawW;
    L.h = e.drawH;
    L.scale = std::clamp(e.uiScale, 0.6f, 3.5f);
    const float s = L.scale;

    const auto px = [s](float v) { return std::round(v * s); };
    L.margin = px(14.0f);
    L.rowH = px(22.0f);
    L.lineH = px(18.0f);
    L.panelHeader = px(26.0f);
    L.topBar = px(34.0f);
    L.bottomBar = px(88.0f);
    L.consoleLine = px(19.0f);
    L.gutterW = px(46.0f);
    L.textPad = px(8.0f);
    L.fsTitle = px(15.0f);
    L.fsBody = px(13.0f);
    L.fsSmall = px(12.0f);
    L.fsTiny = px(11.0f);
    L.fsMono = px(14.0f);

    L.hasText = e.view[ViewText];
    L.hasPreview = e.view[ViewPreview];
    L.hasTree = e.view[ViewTree];
    L.hasInspector = e.view[ViewInspector];
    L.hasConsole = e.view[ViewConsole];

    // ---- 1. 每个槽里有几个视图（决定这个槽占不占地方）----
    int slotCount[DockCount] = {0, 0, 0, 0, 0};
    for (int v = 0; v < ViewCount; ++v) {
        L.viewOn[v] = e.view[v];
        L.viewIndex[v] = -1;
        L.viewFolded[v] = false;
        if (e.view[v]) {
            const int d = std::clamp(static_cast<int>(e.dock[v]), 0, DockCount - 1);
            ++slotCount[d];
        } else {
            L.viewRect[v] = Rect{};  // 关着的视图没有矩形（命中测试也找不到它）
        }
    }
    const bool hasLeft = slotCount[DockLeft] > 0;
    const bool hasRight = slotCount[DockRight] > 0;
    const bool hasConsoleBar = slotCount[DockConsole] > 0;
    const bool hasTop = slotCount[DockCenterTop] > 0;
    const bool hasBottom = slotCount[DockCenterBottom] > 0;

    // ---- 2. 控制台高度：没拖过就跟着输出行数长（和以前一样），拖过就用拖出来的 ----
    float conH = 0.0f;
    if (hasConsoleBar) {
        if (e.dockConsoleH > 0.0f) {
            conH = e.dockConsoleH * s;
        } else {
            const int outLines = std::clamp(static_cast<int>(e.con.output.size()), 0, 12);
            conH = L.consoleLine * static_cast<float>(outLines + 1) + L.margin;
        }
        conH = std::clamp(conH, L.consoleLine * 1.5f, static_cast<float>(L.h) * 0.55f);
    }

    L.top = Rect{0.0f, 0.0f, static_cast<float>(L.w), L.topBar};
    L.bottom = Rect{0.0f, static_cast<float>(L.h) - L.bottomBar, static_cast<float>(L.w),
                    L.bottomBar};
    const float bodyTop = L.topBar;
    const float bodyBottom = static_cast<float>(L.h) - L.bottomBar - conH;
    const float bodyH = std::max(80.0f, bodyBottom - bodyTop);

    // ---- 3. 左右栏宽：没拖过用默认公式（和改造前逐像素一致）；两侧一起夹，给中列留活路 ----
    //
    // **空槽必须是 0 宽**：栏宽是「最小 140」夹出来的，那个下限只对「里面有视图」的槽有意义。
    // 以前这里无条件 clamp —— 于是「只开文本 + 控制台」（默认布局）时，左右两个空槽各占
    // 140 逻辑像素，正文两侧各空出一条看不见的纸带，文本框白白窄掉 280（150% 屏上是 420），
    // 而且点在纸带上还会把焦点抢走（viewAtPoint 找不到视图 → Focus::None）。
    const float defaultLeftW = std::min(px(320.0f), std::max(px(190.0f), L.w * 0.17f));
    const float defaultRightW = std::min(px(470.0f), std::max(px(250.0f), L.w * 0.27f));
    float leftW = hasLeft ? (e.dockLeftW > 0.0f ? e.dockLeftW * s : defaultLeftW) : 0.0f;
    float rightW = hasRight ? (e.dockRightW > 0.0f ? e.dockRightW * s : defaultRightW) : 0.0f;
    const float minCenter = px(180.0f);
    const float maxSide = std::max(px(120.0f), L.w * 0.45f);
    if (hasLeft) {
        leftW = std::clamp(leftW, px(140.0f), maxSide);
    } else {
        leftW = 0.0f;
    }
    if (hasRight) {
        rightW = std::clamp(rightW, px(140.0f), maxSide);
    } else {
        rightW = 0.0f;
    }
    if (leftW + rightW > static_cast<float>(L.w) - minCenter) {
        rightW = std::max(0.0f, static_cast<float>(L.w) - minCenter - leftW);
    }

    L.slot[DockLeft] = Rect{0.0f, bodyTop, leftW, bodyH};
    L.slot[DockRight] = Rect{static_cast<float>(L.w) - rightW, bodyTop, rightW, bodyH};
    L.slot[DockConsole] = Rect{0.0f, bodyBottom, static_cast<float>(L.w), conH};
    L.console = L.slot[DockConsole];

    // ---- 4. 中列，再上下切一刀 ----
    const float centerX = leftW;
    const float centerW = std::max(minCenter, static_cast<float>(L.w) - leftW - rightW);
    L.main = Rect{centerX, bodyTop, centerW, bodyH};

    const float wantSplit = e.dockCenterSplit > 0.0f ? e.dockCenterSplit : 0.52f;
    L.centerSplit = std::clamp(wantSplit, 0.15f, 0.85f);
    float topH = bodyH;
    if (hasTop && hasBottom) {
        topH = std::round(bodyH * L.centerSplit);
        // 上下各留 90：**上界不能小于下界**（`std::clamp` 的 lo > hi 是未定义行为）。
        // 窗口很矮 + 控制台拖得很高时 bodyH 会小于 180，这一条以前直接踩进 UB。
        const float minTop = std::min(px(90.0f), bodyH);
        const float maxTop = std::max(minTop, bodyH - px(90.0f));
        topH = std::clamp(topH, minTop, maxTop);
    } else if (!hasTop && hasBottom) {
        topH = 0.0f;
    }
    L.slot[DockCenterTop] = Rect{centerX, bodyTop, centerW, topH};
    L.slot[DockCenterBottom] = Rect{centerX, bodyTop + topH, centerW, bodyH - topH};

    // ---- 5. 每个视图：落在自己槽里，按槽内顺序竖排，比例由 weight 决定 ----
    //
    // 默认 weight 全是 1 → 等分，和改造前逐像素相同。拖过缝之后就按拖出来的比例
    // （weight 存的是逻辑像素，这里按总和归一，所以窗口缩放时比例不变）。
    // 折叠的视图只占一条标题栏，剩下的空间给同槽的其它视图。
    const float seam = px(2.0f);
    const float minH = px(40.0f);
    const float foldH = L.panelHeader + px(6.0f);
    for (int d = 0; d < DockCount; ++d) {
        const std::vector<int> order = slotViewsInOrder(e, d);
        const Rect sr = L.slot[d];
        const int total = static_cast<int>(order.size());
        L.slotViews[d] = total;
        if (total == 0) continue;

        // 先算出这个槽里「要分的像素」：扣掉缝和折叠条
        float fixed = seam * static_cast<float>(total - 1);
        float flex = 0.0f;
        for (int v : order) {
            L.viewFolded[v] = e.viewFolded[v];
            if (e.viewFolded[v]) {
                fixed += foldH - seam;  // 折叠条比正常段少一条缝
            } else {
                flex += std::max(0.01f, e.viewWeight[v]);
            }
        }
        const float avail = std::max(0.0f, sr.h - fixed);
        const float unit = flex > 0.0f ? avail / flex : 0.0f;

        float y = sr.y;
        for (int i = 0; i < total; ++i) {
            const int v = order[static_cast<std::size_t>(i)];
            const float h =
                e.viewFolded[v] ? foldH : std::max(minH, unit * std::max(0.01f, e.viewWeight[v]));
            L.viewRect[v] = Rect{sr.x, y, sr.w, h};
            L.viewIndex[v] = i;
            y += h + seam;
        }
        // 槽内相邻两段之间的缝（可拖）：只给「两边都没折叠」的那几条
        for (int i = 0; i + 1 < total; ++i) {
            const int va = order[static_cast<std::size_t>(i)];
            const int vb = order[static_cast<std::size_t>(i + 1)];
            if (e.viewFolded[va] || e.viewFolded[vb]) continue;
            const Rect ra = L.viewRect[va];
            SlotSeam sm;
            sm.dock = d;
            sm.index = i;
            sm.rect = Rect{sr.x, ra.y + ra.h, sr.w, std::max(4.0f, seam + px(2.0f))};
            L.seams.push_back(sm);
        }
    }

    // 旧字段 = 各视图矩形（画法一行不用改）
    L.text = L.viewRect[ViewText];
    L.preview = L.viewRect[ViewPreview];
    L.tree = L.viewRect[ViewTree];
    L.inspector = L.viewRect[ViewInspector];

    // 预览里留一圈边：画面贴边会显得像贴纸。
    // **标题栏下面才开始画画面**：以前只扣了半个标题栏，场景的纸底会伸进标题行里
    // （标题字压在画面上，看着像画面「顶穿」了面板）。折叠了也留下空矩形：
    // renderSceneInto 靠它判「有没有地方画」。
    L.previewInner = Rect{L.preview.x + L.margin, L.preview.y + L.panelHeader,
                          std::max(40.0f, L.preview.w - 2.0f * L.margin),
                          std::max(30.0f, L.preview.h - L.panelHeader - L.margin)};

    // ---- 6. 四条分隔条 ----
    const float grip = std::max(6.0f, px(7.0f));
    L.splitOn[SplitLeft] = hasLeft;
    L.split[SplitLeft] = Rect{leftW - grip * 0.5f, bodyTop, grip, bodyH};
    L.splitOn[SplitRight] = hasRight;
    L.split[SplitRight] = Rect{static_cast<float>(L.w) - rightW - grip * 0.5f, bodyTop, grip, bodyH};
    L.splitOn[SplitConsole] = hasConsoleBar;
    L.split[SplitConsole] = Rect{0.0f, bodyBottom - grip * 0.5f, static_cast<float>(L.w), grip};
    L.splitOn[SplitCenter] = hasTop && hasBottom;
    L.split[SplitCenter] = Rect{centerX, bodyTop + topH - grip * 0.5f, centerW, grip};

    // ---- 6.5 横向滚动条：内容比面板宽才出现（压在文本面板底边）----
    // 宽度由 buildUi 在布局之前算好（见 ensureContentWidth），这里只读。
    if (L.hasText && !L.viewFolded[ViewText]) {
        const float barH = px(9.0f);
        const float visible = std::max(40.0f, L.text.right() - (L.text.x + L.gutterW) - L.textPad);
        L.hScrollOn = e.text.contentW > visible + px(4.0f);
        if (L.hScrollOn) {
            L.hScroll = Rect{L.text.x + L.gutterW, L.text.bottom() - barH - px(1.0f),
                             L.text.w - L.gutterW - L.textPad, barH};
        }
    }

    // ---- 7. 查找栏（浮在文本面板右上角，不重排正文）----
    // 做成浮层而不是插进去：这样打开/关闭查找不会动光标、滚动、行号和命中测试的几何。
    L.findOn = e.find.open && L.hasText;
    if (L.findOn) {
        const float w = std::min(px(360.0f), std::max(px(220.0f), L.text.w * 0.45f));
        L.findBar = Rect{L.text.right() - w - L.textPad,
                         L.text.y + L.panelHeader + px(2.0f), w, L.rowH};
    }

    // ---- 8. 错误横幅的矩形：几何在这里算一次，画（buildOverlay）和点（点它跳行）共用 ----
    const std::string& err = overlayError(e);
    if (!err.empty()) {
        const Rect area = L.hasPreview ? L.preview : L.main;
        const float boxW = std::min(760.0f * s, area.w - 32.0f * s);
        if (boxW >= 200.0f) {
            const float lineH = 15.0f * s;
            const std::size_t perLine =
                static_cast<std::size_t>(std::max(20.0f, boxW / std::max(7.0f, L.fsBody)));
            const std::vector<std::string> lines = wrapUtf8(err, perLine, 6);
            const float boxH = lineH * static_cast<float>(lines.size()) + 34.0f * s;
            L.errorBanner = Rect{area.x + 16.0f * s, area.y + 16.0f * s, boxW, boxH};
            L.errorOn = true;
        }
    }
    return L;
}

// 自由布局的命中/命名放在文件后半的「对外」一节（它们就是 Layout + Editor 的纯查询）。

// 顶栏那排小开关：等宽（3 个汉字 + 左右留白），不量文字，位置是确定的
constexpr float kChipChars = 3.0f;

float chipWidth(const Layout& L) { return L.fsBody * kChipChars + 20.0f * L.scale; }

Rect chipRectImpl(const Layout& L, int chip) {
    // 右端往左排：控制台 / 数据 / 节点 / 画面 / 文本
    const float w = chipWidth(L);
    const float gap = 6.0f * L.scale;
    const int fromRight = (ViewCount - 1) - chip;
    const float x1 = static_cast<float>(L.w) - L.margin - static_cast<float>(fromRight) * (w + gap);
    const float h = L.topBar - 8.0f * L.scale;
    return Rect{x1 - w, 4.0f * L.scale, w, h};
}

// ===========================================================================
// 等宽字体的字宽：着色分段和光标位置都靠它
// ===========================================================================
// 代码区是等宽字体，所以纯 ASCII 的宽度可以直接乘（不用每段都去 CreateTextLayout）；
// 含中文的段才交给后端量 —— 中文是回退字体，宽度不能猜。

void ensureMetricsImpl(Editor& e) {
    const Theme& th = themeOf(e);
    // 存的是**取整后**的字号，比较也得按取整后的比：不然 1.25 这种缩放每帧都判
    // 「不一样」，白算两次 measureText。
    const float wantSize = std::round(14.0f * e.uiScale);
    if (e.monoAdv > 0.0f && e.monoFont == th.fontMono && std::abs(e.monoSize - wantSize) < 0.01f) {
        return;
    }
    const float size = wantSize;
    const float ten = e.renderer.measureText("0000000000", size, false, th.fontMono);
    const float wide = e.renderer.measureText("中中中中中中中中中中", size, false, th.fontMono);
    e.monoAdv = ten > 0.0f ? ten / 10.0f : size * 0.55f;
    e.monoWide = wide > 0.0f ? wide / 10.0f : size;
    e.monoSize = size;
    e.monoFont = th.fontMono;
    // 字宽变了，「最长一行多宽」也跟着变：`contentW` 只按文本版本缓存，
    // 不在这里作废的话，`:zoom` / 换主题之后横向滚动条还是旧尺度的那条。
    e.text.contentWVersion = -1;
}

bool isAsciiOnly(const std::string& s) {
    for (char c : s) {
        if (static_cast<unsigned char>(c) >= 0x80) return false;
    }
    return true;
}

// 码点数
int colsOf(const std::string& s) {
    int n = 0;
    for (char c : s) {
        if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) ++n;
    }
    return n;
}

// 前 n 个码点（n < 0 = 全部）
std::string prefixCols(const std::string& s, int n) {
    if (n <= 0) return std::string();
    int i = 0;
    for (std::size_t k = 0; k < s.size(); ++k) {
        if ((static_cast<unsigned char>(s[k]) & 0xC0) == 0x80) continue;
        if (i == n) return s.substr(0, k);
        ++i;
    }
    return s;
}

float widthOf(Editor& e, const std::string& s) {
    if (s.empty()) return 0.0f;
    if (isAsciiOnly(s)) return static_cast<float>(s.size()) * e.monoAdv;
    const float w = e.renderer.measureText(s, e.monoSize, false, e.monoFont);
    // 量不出来（渲染器还没 init：自检就是这种状态）时不能返回 0 —— 0 宽会让
    // 「最长一行多宽」「光标在哪儿」全算成 0，横滚 / 选词的自检就会假通过或假失败。
    if (w > 0.0f) return w;
    return static_cast<float>(colsOf(s)) * (e.monoWide > 0.0f ? e.monoWide : e.monoSize);
}

// ===========================================================================
// 语法着色：用 token 的位置切段（没有第二套词法）
// ===========================================================================

enum class Ink { Text, Structure, Dim, Comment };

struct Span {
    int col = 1;     // 1 起（码点）
    int endCol = 1;  // 不含
    Ink ink = Ink::Text;
};

// 三个词表都从 v1 的只读名字表来（v1_names.hpp），编辑器不另抄语言知识
const std::vector<std::string>& typeWords() {
    static const std::vector<std::string> v = [] {
        std::vector<std::string> out;
        v1::typeNames(out);
        std::vector<std::string> reserved;
        v1::reservedTypeNames(reserved);  // 留词 / 死词也着色：它们确实是这门语言的词
        out.insert(out.end(), reserved.begin(), reserved.end());
        return out;
    }();
    return v;
}

// 关键字 + 枚举词 + 颜色角色 + 缓动名：都是「写在值里 / 表里的语言词」
const std::vector<std::string>& keywordWords() {
    static const std::vector<std::string> v = [] {
        std::vector<std::string> out;
        v1::keywordNames(out);
        v1::colorRoleNames(out);
        v1::easingNames(out);
        std::vector<std::string> paths;
        v1::allAttrPathNames(paths);
        for (const std::string& path : paths) {
            std::vector<std::string> words;
            v1::attrEnumWords(path, words);
            out.insert(out.end(), words.begin(), words.end());
        }
        return out;
    }();
    return v;
}

// 函数名 + 内建值（t / pi / i / len …）
const std::vector<std::string>& exprWords() {
    static const std::vector<std::string> v = [] {
        std::vector<std::string> out;
        v1::functionNames(out);
        std::vector<std::string> values;
        v1::builtinValueNames(values);
        out.insert(out.end(), values.begin(), values.end());
        return out;
    }();
    return v;
}

bool inWords(const std::vector<std::string>& words, const std::string& s) {
    return std::find(words.begin(), words.end(), s) != words.end();
}

Ink inkOfIdent(const std::string& word) {
    if (inWords(typeWords(), word) || inWords(keywordWords(), word) || inWords(exprWords(), word)) {
        return Ink::Structure;
    }
    return Ink::Text;
}

Ink inkOfToken(const scene::Token& t) {
    switch (t.kind) {
        case scene::TokKind::String:
        case scene::TokKind::Color:
        case scene::TokKind::Number:
            return Ink::Text;
        case scene::TokKind::Ident:
            return inkOfIdent(t.text);
        case scene::TokKind::Newline:
        case scene::TokKind::End:
            return Ink::Text;
        default:
            return Ink::Dim;
    }
}

// 这一行的注释从第几列开始（0 = 没有）。规则和词法一致：
// `#` 后面跟十六进制数字是颜色（`#C0392B`），否则吃到行尾是注释。
int commentColOf(const std::string& line) {
    bool inStr = false;
    int col = 1;
    std::size_t i = 0;
    while (i < line.size()) {
        const unsigned char c = static_cast<unsigned char>(line[i]);
        if (inStr) {
            if (c == '\\' && i + 1 < line.size()) i += 2;
            else i += 1;
            ++col;
            if (c == '"' && i > 0 && line[i - 1] == '"') inStr = false;
            continue;
        }
        if (c == '"') {
            inStr = true;
            i += 1;
            ++col;
            continue;
        }
        if (c == '#') {
            std::size_t j = i + 1;
            int hex = 0;
            const auto isHex = [](unsigned char h) {
                return (h >= '0' && h <= '9') || (h >= 'a' && h <= 'f') || (h >= 'A' && h <= 'F');
            };
            while (j < line.size() && hex < 8 && isHex(static_cast<unsigned char>(line[j]))) {
                ++j;
                ++hex;
            }
            if (hex >= 6) {  // 颜色字面量：跳过它
                col += hex + 1;
                i = j;
                continue;
            }
            return col;
        }
        i += 1;
        ++col;  // 这一行只用来找注释，# 一定在 ASCII 位置，按字节走就够
    }
    return 0;
}

// 把一行切成同色的连续段，铺满 [1, 行尾+1)。ti 是 token 游标（按行顺序走，一次到底）。
std::vector<Span> lineSpans(const std::string& line, const std::vector<scene::Token>& toks,
                            std::size_t& ti, int lineNo) {
    std::vector<Span> spans;
    const int len = colsOf(line);

    while (ti < toks.size() && toks[ti].line < lineNo) ++ti;

    struct Tok {
        int col;
        int endCol;
        Ink ink;
    };
    std::vector<Tok> lineToks;
    for (std::size_t k = ti; k < toks.size() && toks[k].line == lineNo; ++k) {
        const scene::Token& t = toks[k];
        if (t.kind == scene::TokKind::Newline || t.kind == scene::TokKind::End) continue;
        int endCol = t.col + colsOf(t.text);
        Ink ink = inkOfToken(t);
        // `.` + 标识符 合成一段（属性名），颜色按属性名走
        if (t.kind == scene::TokKind::Dot && k + 1 < toks.size() &&
            toks[k + 1].line == lineNo && toks[k + 1].kind == scene::TokKind::Ident) {
            endCol = toks[k + 1].col + colsOf(toks[k + 1].text);
            ink = Ink::Structure;
        }
        if (t.kind == scene::TokKind::Ident && k > 0 && toks[k - 1].kind == scene::TokKind::Dot &&
            toks[k - 1].line == lineNo) {
            continue;  // 已经并进上一段
        }
        lineToks.push_back(Tok{t.col, std::min(endCol, len + 1), ink});
    }

    if (lineToks.empty()) {
        spans.push_back(Span{1, len + 1, Ink::Text});
    } else {
        // 段尾 = 下一个 token 的起点（空白跟着上一段走，这样段与段之间没有缝）
        for (std::size_t k = 0; k < lineToks.size(); ++k) {
            const int start = (k == 0) ? 1 : lineToks[k].col;
            const int end = (k + 1 < lineToks.size()) ? lineToks[k + 1].col : len + 1;
            if (end <= start) continue;
            spans.push_back(Span{start, end, lineToks[k].ink});
        }
        // 第一个 token 之前的缩进：跟着第一个 token 的颜色（不然会空一段）
    }

    // 注释：从注释列到行尾统一压成一段
    const int cc = commentColOf(line);
    if (cc > 0 && cc <= len) {
        std::vector<Span> out;
        for (const Span& sp : spans) {
            if (sp.endCol <= cc) {
                out.push_back(sp);
            } else if (sp.col >= cc) {
                // 落在注释里的段：丢掉（下面统一补一段）
            } else {
                out.push_back(Span{sp.col, cc, sp.ink});
            }
        }
        out.push_back(Span{cc, len + 1, Ink::Comment});
        spans.swap(out);
    }

    // 合并相邻同色段
    std::vector<Span> merged;
    for (const Span& sp : spans) {
        if (sp.endCol <= sp.col) continue;
        if (!merged.empty() && merged.back().ink == sp.ink && merged.back().endCol == sp.col) {
            merged.back().endCol = sp.endCol;
        } else {
            merged.push_back(sp);
        }
    }
    return merged;
}

Color inkColor(const Theme& th, Ink ink) {
    switch (ink) {
        case Ink::Structure:
            return th.accent2;
        case Ink::Dim:
            return th.inkDim;
        case Ink::Comment:
            // 注释压一档但不能压没了：场景文件里注释常常占一半以上篇幅，
            // 用 inkDim 原色会整篇发灰、看着像「没写完」。
            return th.ink.fade(0.62f);
        default:
            return th.ink;
    }
}

// ===========================================================================
// 顶栏：文件名 / 光标 / 状态 + 视图小开关（「窗口菜单」就藏在这排开关里）
// ===========================================================================

void buildTopBar(Editor& e, const Theme& th, const Layout& L, DrawList& ui) {
    ui.rect(L.top, th.surface);
    ui.line(Vec2{0.0f, L.topBar - 0.5f}, Vec2{static_cast<float>(L.w), L.topBar - 0.5f}, 1.0f,
            th.inkDim.fade(0.18f));

    // 左：文件名 + 未写入标记
    std::string name = fileName(e.path);
    if (e.dirty) name += " *";
    const float innerH = L.topBar - 8.0f * L.scale;
    ui.text(Rect{L.margin, 4.0f * L.scale, 340.0f * L.scale, innerH}, name, L.fsBody, th.ink,
            kLeft, kMiddle, th.fontBody);

    // 中：光标位置 / 帧 / 节点 / 状态。**右边界要夹到小开关左边**，而且宁可少写几段：
    // 缩放大了之后这串字比右端那排开关还长，硬塞会换行，换行就会挤进下一行。
    const float chipsLeft = chipRectImpl(L, 0).x;
    const float metaX = L.margin + 348.0f * L.scale;
    const float metaW = std::max(0.0f, chipsLeft - metaX - L.margin);
    const std::string caretText = "第 " + countText(e.text.caretLine) + " 行 " +
                                  countText(e.text.caretCol) + " 列";
    const std::string frameText =
        "帧 " + countText(e.frame) + "/" + countText(e.totalFrames - 1);
    const std::string nodeText = "节点 " + countText(static_cast<long long>(e.flat.size()));
    // 等宽字体一个字大约 0.55 个字号宽；按可用宽度挑能放下的最长版本
    const float perChar = std::max(6.0f, L.fsSmall * 0.55f);
    const int room = static_cast<int>(metaW / perChar);
    std::string meta;
    if (room >= 46) {
        meta = caretText + "   " + frameText + "   " + nodeText;
    } else if (room >= 28) {
        meta = caretText + "   " + frameText;
    } else if (room >= 10) {
        meta = caretText;
    }
    if (!meta.empty()) {
        ui.text(Rect{metaX, 4.0f * L.scale, metaW, innerH}, meta, L.fsSmall, th.inkDim, kLeft,
                kMiddle, th.fontMono);
    }

    // 右：视图小开关（从右往左排）。开着 = 有底 + 墨色，关着 = 只有暗字
    for (int v = 0; v < ViewCount; ++v) {
        const Rect r = chipRectImpl(L, v);
        const bool on = e.view[v];
        if (on) ui.roundRect(r, 3.0f * L.scale, th.inkDim.fade(0.16f));
        ui.text(r, kViewInfo[v].label, L.fsSmall, on ? th.ink : th.inkDim, kCenter, kMiddle,
                th.fontBody);
    }
}

// ===========================================================================
// 节点树
// ===========================================================================

void buildTree(Editor& e, const Theme& th, const Layout& L, DrawList& ui) {
    const Rect r = L.tree;
    const float fw = r.w;
    ui.rect(r, th.surface);
    ui.line(Vec2{r.x + fw - 0.5f, r.y}, Vec2{r.x + fw - 0.5f, r.bottom()}, 1.0f,
            th.inkDim.fade(0.18f));

    const std::string head = "节点 " + countText(static_cast<long long>(e.flat.size()));
    ui.text(Rect{r.x + L.margin, r.y, fw - 2.0f * L.margin, L.panelHeader}, head, L.fsSmall,
            th.inkDim, kLeft, kMiddle, th.fontBody);
    ui.line(Vec2{r.x, r.y + L.panelHeader - 0.5f}, Vec2{r.x + fw, r.y + L.panelHeader - 0.5f},
            1.0f, th.inkDim.fade(0.14f));

    const float listTop = r.y + L.panelHeader;
    const float listBottom = r.bottom();
    float y = listTop - static_cast<float>(e.treeScroll);
    for (std::size_t i = 0; i < e.flat.size(); ++i) {
        const float rowTop = y;
        y += L.rowH;
        if (y <= listTop || rowTop >= listBottom - 1.0f) continue;
        if (rowTop + L.rowH > listBottom) break;  // 半截行不画：会被下一块面板切成两半
        const NodeRef& ref = e.flat[i];
        const bool sel = (static_cast<int>(i) == e.selected);
        if (sel) {
            ui.rect(Rect{r.x, rowTop, fw, L.rowH}, th.accent.fade(0.10f));
            ui.rect(Rect{r.x, rowTop, 2.0f, L.rowH}, th.accent);
        }
        const std::string nodeName = ref.node->name.empty() ? std::string("(未命名)") : ref.node->name;
        const float x = r.x + L.margin + static_cast<float>(ref.depth) * 12.0f * L.scale;
        ui.text(Rect{x, rowTop, fw - (x - r.x) - 90.0f * L.scale, L.rowH}, nodeName, L.fsSmall,
                th.ink, kLeft, kMiddle, th.fontBody);
        ui.text(Rect{r.right() - L.margin - 80.0f * L.scale, rowTop, 80.0f * L.scale, L.rowH},
                ref.node->type, L.fsTiny, th.inkDim, kRight, kMiddle, th.fontMono);
    }
}

// ===========================================================================
// 文本视图（主视图）
// ===========================================================================

// 文本区的几何：画和点共用
struct TextGeom {
    float contentTop = 0.0f;
    float contentBottom = 0.0f;
    float lineX = 0.0f;   // 正文左端（已含行号槽）
    float textX = 0.0f;   // 第一列文字的 x（含横向滚动）
    float width = 0.0f;   // 正文可见宽度
};

// 横向滚动条占的高度：出现时正文底边要让出来，否则最后一行会被那条滑块压住半截
float hScrollHeight(const Layout& L) { return L.hScrollOn ? std::round(9.0f * L.scale) : 0.0f; }

TextGeom textGeom(const Editor& e, const Layout& L) {
    TextGeom g;
    const Rect r = L.text;
    g.contentTop = r.y + L.panelHeader;
    g.contentBottom = r.bottom() - 2.0f * L.scale - hScrollHeight(L);
    g.lineX = r.x + L.gutterW;
    g.textX = g.lineX - static_cast<float>(e.text.scrollX);
    g.width = std::max(40.0f, r.right() - g.lineX - L.textPad);
    return g;
}

int visibleLines(const Layout& L) {
    const float h = L.text.h - L.panelHeader - 2.0f * L.scale - hScrollHeight(L);
    return std::max(1, static_cast<int>(h / L.lineH));
}

// 解析错误里的行号（"… 第 12 行第 3 列：…" → 12）。拿不到就 0。
// 不能直接抓第一个数字：报错串前面带着文件路径（`scenes\errors\e01-type.mfscene`），
// 那里就有数字。要认「第 <数字> 行」这个形状。
int errorLine(const Editor& e) {
    const std::string& s = e.parseError;
    const std::string key = "第 ";
    std::size_t p = s.find(key);
    while (p != std::string::npos) {
        std::size_t i = p + key.size();
        int n = 0;
        bool any = false;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
            n = n * 10 + (s[i] - '0');
            ++i;
            any = true;
        }
        if (any) {
            // 报错文案是「第 4 行第 1 列」，数字和「行」之间有一个空格
            std::size_t j = i;
            while (j < s.size() && s[j] == ' ') ++j;
            if (s.compare(j, 3, "行") == 0) return n;  // "行" 在 UTF-8 里是 3 字节
        }
        p = s.find(key, p + key.size());
    }
    return 0;
}

// 让光标留在可见范围里（滚动条是「跟着光标走」，不是用户自己拖）
void ensureCaretVisibleImpl(Editor& e, const Layout& L) {
    const int lines = visibleLines(L);
    const int caretLine = e.text.caretLine;
    const int firstLine = e.text.scrollY / std::max(1, static_cast<int>(L.lineH)) + 1;
    if (caretLine < firstLine) {
        e.text.scrollY = (caretLine - 1) * static_cast<int>(L.lineH);
    } else if (caretLine > firstLine + lines - 1) {
        e.text.scrollY = (caretLine - lines) * static_cast<int>(L.lineH);
    }
    const int maxScroll =
        std::max(0, (e.src.lineCount() - lines + 1) * static_cast<int>(L.lineH));
    e.text.scrollY = std::clamp(e.text.scrollY, 0, maxScroll);

    // 横向也要跟着光标：场景文件的行很长（注释成段），一敲就跑到面板外面，
    // 只跟着纵向滚的话「正在打的字」是看不见的 —— 这也是「光标丢了」的来源之一。
    if (!L.hasText) return;
    ensureMetricsImpl(e);
    const TextGeom g = textGeom(e, L);
    const std::string line = e.src.lineText(caretLine);
    const float caretX = colOffset(e, line, e.text.caretCol);
    const float width = g.width;
    if (caretX < static_cast<float>(e.text.scrollX)) {
        e.text.scrollX = std::max(0, static_cast<int>(caretX) - 2);
    } else if (caretX > static_cast<float>(e.text.scrollX) + width - e.monoAdv) {
        e.text.scrollX = std::max(0, static_cast<int>(caretX - width) + static_cast<int>(e.monoAdv));
    }
    const int maxX = static_cast<int>(textMaxScrollX(e, L));
    e.text.scrollX = std::clamp(e.text.scrollX, 0, maxX);
}

// 一行里第 col 列（1 起）的像素偏移
float colOffset(Editor& e, const std::string& line, int col) {
    const int want = std::clamp(col - 1, 0, colsOf(line));
    return widthOf(e, prefixCols(line, want));
}

// 像素 → 列（1 起）。落在字符中间也算这个字符之后（点击的感觉和记事本一致）
int colAtOffset(Editor& e, const std::string& line, float px) {
    if (px <= 0.0f) return 1;
    int col = 1;
    float x = 0.0f;
    std::size_t i = 0;
    while (i < line.size()) {
        const unsigned char lead = static_cast<unsigned char>(line[i]);
        std::size_t len = 1;
        if ((lead & 0xE0) == 0xC0) len = 2;
        else if ((lead & 0xF0) == 0xE0) len = 3;
        else if ((lead & 0xF8) == 0xF0) len = 4;
        len = std::min(len, line.size() - i);
        const std::string ch = line.substr(i, len);
        const float w = widthOf(e, ch);
        if (x + w * 0.5f > px) return col;
        x += w;
        ++col;
        i += len;
    }
    return col;
}

void buildTextView(Editor& e, const Theme& th, const Layout& L, DrawList& ui) {
    ensureMetricsImpl(e);
    const Rect r = L.text;
    const TextGeom g = textGeom(e, L);
    ui.rect(r, th.surface);

    // ---- 头：文件名 + 解析状态 ----
    std::string head = "文本 · " + fileName(e.path);
    ui.text(Rect{r.x + L.margin, r.y, r.w * 0.55f, L.panelHeader}, head, L.fsSmall,
            e.view[ViewText] && e.focus == Focus::Text ? th.ink : th.inkDim, kLeft, kMiddle,
            th.fontBody);
    if (!e.parseError.empty()) {
        ui.text(Rect{r.x + r.w * 0.45f - L.margin, r.y, r.w * 0.55f, L.panelHeader},
                "第 " + countText(static_cast<long long>(errorLine(e))) + " 行没解析过 · 磁盘上还是上一版",
                L.fsTiny, th.accent, kRight, kMiddle, th.fontBody);
    } else if (e.dirty) {
        ui.text(Rect{r.x + r.w * 0.45f - L.margin, r.y, r.w * 0.55f, L.panelHeader},
                "有改动没写进磁盘（Ctrl+S 重试）", L.fsTiny, th.inkDim, kRight, kMiddle,
                th.fontBody);
    }
    ui.line(Vec2{r.x, r.y + L.panelHeader - 0.5f}, Vec2{r.right(), r.y + L.panelHeader - 0.5f},
            1.0f, th.inkDim.fade(0.14f));

    // ---- 当前行底色 ----
    const float caretY =
        g.contentTop + static_cast<float>(e.text.caretLine - 1) * L.lineH -
        static_cast<float>(e.text.scrollY);
    if (caretY > g.contentTop - L.lineH && caretY < g.contentBottom && e.focus == Focus::Text) {
        ui.rect(Rect{r.x, caretY, r.w, L.lineH}, th.inkDim.fade(0.07f));
    }

    // ---- 行号 ----
    const int lines = visibleLines(L);
    const int firstLine = std::max(1, e.text.scrollY / std::max(1, static_cast<int>(L.lineH)) + 1);
    const int lastLine = std::min(e.src.lineCount(), firstLine + lines - 1);
    for (int ln = firstLine; ln <= lastLine; ++ln) {
        const float y = g.contentTop + static_cast<float>(ln - 1) * L.lineH -
                        static_cast<float>(e.text.scrollY);
        if (y < g.contentTop - 1.0f) continue;
        const std::string num = countText(ln);
        ui.text(Rect{r.x, y, L.gutterW - L.textPad, L.lineH}, num, L.fsSmall,
                ln == e.text.caretLine ? th.ink : th.inkDim.fade(0.7f), kRight, kTop, th.fontMono);
    }
    ui.line(Vec2{r.x + L.gutterW - L.textPad * 0.5f, g.contentTop},
            Vec2{r.x + L.gutterW - L.textPad * 0.5f, g.contentBottom}, 1.0f,
            th.inkDim.fade(0.12f));

    // ---- 查找命中：所有匹配铺淡色，当前那个加个框 ----
    // 画在正文之前；选区在它之后画（选区比查找更重要，压在上面才对）。
    if (e.find.open && e.find.valid && !e.find.hits.empty()) {
        for (std::size_t i = 0; i < e.find.hits.size(); ++i) {
            const std::size_t from = e.find.hits[i].first;
            const std::size_t to = e.find.hits[i].second;
            int l0 = 1;
            int c0 = 1;
            int l1 = 1;
            int c1 = 1;
            e.src.caretFromByte(from, l0, c0);
            e.src.caretFromByte(to, l1, c1);
            if (l1 < firstLine || l0 > lastLine) continue;  // 不在可见范围
            const bool cur = (static_cast<int>(i) == e.find.current);
            for (int ln = std::max(firstLine, l0); ln <= std::min(lastLine, l1); ++ln) {
                const float y = g.contentTop + static_cast<float>(ln - 1) * L.lineH -
                                static_cast<float>(e.text.scrollY);
                if (y + L.lineH > g.contentBottom) break;
                const std::string line = e.src.lineText(ln);
                const int fc = (ln == l0) ? c0 : 1;
                const int tc = (ln == l1) ? c1 : colsOf(line) + 1;
                const float x0 = g.textX + colOffset(e, line, fc);
                const float x1 = g.textX + colOffset(e, line, tc);
                const Rect box{x0, y, std::max(2.0f * L.scale, x1 - x0), L.lineH};
                // 非当前命中也要**看得见**：14% 的 inkDim 压在纸面上只差十来个色阶，
                // 等于没标（用户会说「全都找到了吗」）。给它一个能数出来的淡底 + 一条下沿，
                // 当前那一处仍然用强调色，一眼分得开。
                ui.rect(box, cur ? th.accent.fade(0.32f) : th.inkDim.fade(0.22f));
                if (cur) {
                    ui.rect(Rect{box.x, box.y + box.h - 1.5f * L.scale, box.w,
                                 std::max(1.0f, 1.5f * L.scale)},
                            th.accent);
                }
            }
        }
    }

    // ---- 选区：先铺底色，再画字（否则底色会盖住文字）----
    // 选区用 inkDim 的低透明度，不用 accent：一帧里 accent 只给"此刻的焦点"（播放头 + 光标）。
    if (e.text.hasSelection()) {
        const int s0Line = std::min(e.text.anchorLine, e.text.caretLine);
        const int s1Line = std::max(e.text.anchorLine, e.text.caretLine);
        const bool anchorFirst = (e.text.anchorLine < e.text.caretLine) ||
                                 (e.text.anchorLine == e.text.caretLine &&
                                  e.text.anchorCol <= e.text.caretCol);
        const int s0Col = anchorFirst ? e.text.anchorCol : e.text.caretCol;
        const int s1Col = anchorFirst ? e.text.caretCol : e.text.anchorCol;
        for (int ln = std::max(firstLine, s0Line); ln <= std::min(lastLine, s1Line); ++ln) {
            const float y = g.contentTop + static_cast<float>(ln - 1) * L.lineH -
                            static_cast<float>(e.text.scrollY);
            if (y + L.lineH > g.contentBottom) break;
            const std::string line = e.src.lineText(ln);
            const int fromCol = (ln == s0Line) ? s0Col : 1;
            const int toCol = (ln == s1Line) ? s1Col : colsOf(line) + 1;
            const float x0 = g.textX + colOffset(e, line, fromCol);
            const float x1 = g.textX + colOffset(e, line, toCol);
            // 空行也要看得见：至少给一个字宽
            const float w = std::max(3.0f * L.scale, x1 - x0);
            ui.rect(Rect{x0, y, w, L.lineH}, th.inkDim.fade(0.22f));
        }
    }

    // ---- 正文：按词法分段上色 ----
    std::size_t ti = 0;
    while (ti < e.tokens.size() && e.tokens[ti].line < firstLine) ++ti;
    for (int ln = firstLine; ln <= lastLine; ++ln) {
        const float y = g.contentTop + static_cast<float>(ln - 1) * L.lineH -
                        static_cast<float>(e.text.scrollY);
        if (y + L.lineH > g.contentBottom) break;
        const std::string line = e.src.lineText(ln);
        const std::vector<Span> spans = lineSpans(line, e.tokens, ti, ln);
        // 这一行正在打输入法：光标之后的字要整体右移「组合串的宽度」，
        // 否则组合串会**压在正文上**（用户看到的就是「字跑到别处去了」）。
        const bool composingHere = e.imeActive && !e.imeText.empty() &&
                                   e.focus == Focus::Text && ln == e.text.caretLine;
        const float imeW = composingHere ? widthOf(e, e.imeText) : 0.0f;
        const int imeCol = e.text.caretCol;
        float x = g.textX;
        const auto drawSeg = [&](const std::string& seg, Ink ink) {
            if (seg.empty()) return;
            // 盒子给到面板右端：D2D 的文字是**按盒子宽度排版**的，给窄了会折行。
            // 超出面板的部分由视图裁剪挡住（以前靠「后面那块盖住」，自由布局之后靠不住了）。
            const float boxW = std::max(40.0f, r.right() - x + imeW);
            ui.text(Rect{x, y, boxW, L.lineH + 4.0f * L.scale}, seg, L.fsMono, inkColor(th, ink),
                    kLeft, kTop, th.fontMono);
            x += widthOf(e, seg);
        };
        for (const Span& sp : spans) {
            const int from = sp.col - 1;
            const int to = sp.endCol - 1;
            const std::string spanHead = prefixCols(line, from);
            const std::string seg = prefixCols(line, to).substr(spanHead.size());
            if (seg.empty()) continue;
            if (!composingHere || sp.endCol <= imeCol) {
                drawSeg(seg, sp.ink);
                continue;
            }
            if (sp.col >= imeCol) {
                x += imeW;  // 整段都在光标之后：整体右移
                drawSeg(seg, sp.ink);
                continue;
            }
            // 跨着光标（比如光标在一个标识符中间）：切成两段，后一段右移
            const std::string before = prefixCols(seg, imeCol - sp.col);
            const std::string tail = seg.substr(before.size());
            drawSeg(before, sp.ink);
            x += imeW;
            drawSeg(tail, sp.ink);
        }
    }

    // ---- 输入法组合串（还没确定的那几个字）----
    // 我们自己画：输入法的浮层只能定位到「矩形一角」，而组合串要贴着光标一个字一个字往后走。
    if (e.imeActive && !e.imeText.empty() && e.focus == Focus::Text) {
        const float cx = g.textX + colOffset(e, e.src.lineText(e.text.caretLine), e.text.caretCol);
        const float w = widthOf(e, e.imeText);
        if (cx + w >= g.lineX - 1.0f && caretY >= g.contentTop - 1.0f &&
            caretY + L.lineH <= g.contentBottom + 1.0f) {
            // 底下垫一层背景：组合串换字时长度会跳，垫了底才不会看到上一帧的残影
            ui.rect(Rect{cx, caretY, w + 1.0f * L.scale, L.lineH}, th.bg);
            ui.text(Rect{cx, caretY, std::max(40.0f, r.right() - cx + w), L.lineH + 4.0f * L.scale},
                    e.imeText, L.fsMono, th.ink, kLeft, kTop, th.fontMono);
            // 下划线：组合串的通用视觉，等于告诉人「这几个字还没确定」
            ui.rect(Rect{cx, caretY + L.lineH - 1.0f * L.scale, w, std::max(1.0f, 1.2f * L.scale)},
                    th.accent);
        }
    }

    // ---- 光标 ----
    if (e.focus == Focus::Text) {
        const std::string line = e.src.lineText(e.text.caretLine);
        const float cx = g.textX + colOffset(e, line, e.text.caretCol);
        if (cx >= g.lineX - 1.0f && caretY >= g.contentTop - 1.0f &&
            caretY + L.lineH <= g.contentBottom + 1.0f) {
            ui.rect(Rect{cx, caretY + 2.0f * L.scale, std::max(1.5f, 1.6f * L.scale),
                         L.lineH - 3.0f * L.scale},
                    th.accent);
        }
    }

    // ---- 横向滚动条：可拖（Shift+滚轮也能滚，但那条要记快捷键）----
    if (L.hScrollOn) {
        const Rect bar = L.hScroll;
        const Rect thumb = hScrollThumb(e, L);
        ui.rect(Rect{bar.x, bar.y + bar.h * 0.5f - 1.5f * L.scale, bar.w, 3.0f * L.scale},
                th.inkDim.fade(0.14f));
        ui.roundRect(thumb, 3.0f * L.scale,
                     (e.hbarDrag ? th.accent : th.inkDim).fade(e.hbarDrag ? 0.9f : 0.45f));
    }

    // ---- 滚动条（只有内容超出才画）----
    const int totalH = e.src.lineCount() * static_cast<int>(L.lineH);
    const int viewH = static_cast<int>(g.contentBottom - g.contentTop);
    if (totalH > viewH + 1 && viewH > 10) {
        const float barH = std::max(20.0f, static_cast<float>(viewH) * static_cast<float>(viewH) /
                                               static_cast<float>(totalH));
        const float barY = g.contentTop +
                           static_cast<float>(viewH - static_cast<int>(barH)) *
                               static_cast<float>(e.text.scrollY) /
                               static_cast<float>(std::max(1, totalH - viewH));
        ui.rect(Rect{r.right() - 5.0f * L.scale, barY, 3.0f * L.scale, barH},
                th.inkDim.fade(0.35f));
    }
}

// ---- 补全浮层 ----
// 位置跟着光标走：下面放不下就翻到上面。候选来自词法表 + 文件里已有的标识符。

constexpr std::size_t kCompRows = 8;

Rect compRect(Editor& e, const Layout& L) {
    ensureMetricsImpl(e);
    const TextGeom g = textGeom(e, L);
    const std::string line = e.src.lineText(e.text.caretLine);
    const float cx = g.textX + colOffset(e, line, e.text.caretCol);
    const float w = std::min(270.0f * L.scale, std::max(160.0f * L.scale, g.width * 0.7f));
    const float rowH = L.rowH;
    const std::size_t rows = std::min(kCompRows, e.text.items.size());
    const float h = rowH * static_cast<float>(rows) + 6.0f * L.scale;
    float y = g.contentTop + static_cast<float>(e.text.caretLine - 1) * L.lineH -
              static_cast<float>(e.text.scrollY) + L.lineH + 2.0f;
    if (y + h > g.contentBottom) {
        y = std::max(g.contentTop, y - L.lineH - h - 4.0f);
    }
    const float x = std::min(cx, static_cast<float>(L.w) - w - 8.0f * L.scale);
    return Rect{x, y, w, h};
}

void buildCompletion(Editor& e, const Theme& th, const Layout& L, DrawList& ui) {
    if (!e.text.comp || e.text.items.empty()) return;
    const Rect r = compRect(e, L);
    const float rowH = L.rowH;
    ui.roundRect(r, 4.0f * L.scale, th.surface);
    ui.rectOutline(r, 1.0f, th.inkDim.fade(0.45f));
    const int rows = static_cast<int>(std::min(kCompRows, e.text.items.size()));
    for (int i = 0; i < rows; ++i) {
        const int idx = i + e.text.compScroll;
        if (idx < 0 || idx >= static_cast<int>(e.text.items.size())) break;
        const CompItem& it = e.text.items[static_cast<std::size_t>(idx)];
        const float y = r.y + 3.0f * L.scale + static_cast<float>(i) * rowH;
        if (idx == e.text.compSel) {
            ui.rect(Rect{r.x, y, r.w, rowH}, th.inkDim.fade(0.16f));
            ui.rect(Rect{r.x, y, 2.0f * L.scale, rowH}, th.ink);
        }
        ui.text(Rect{r.x + 8.0f * L.scale, y, r.w - 90.0f * L.scale, rowH}, it.text, L.fsMono,
                th.ink, kLeft, kMiddle, th.fontMono);
        ui.text(Rect{r.x + r.w - 84.0f * L.scale, y, 76.0f * L.scale, rowH}, it.note, L.fsTiny,
                th.inkDim, kRight, kMiddle, th.fontBody);
    }
}

// ===========================================================================
// 数据面板（右栏：轨道 / 节点表 / 体检）
// ===========================================================================

constexpr float kTabChars = 4.0f;

float tabWidth(const Layout& L) { return L.fsBody * kTabChars + 16.0f * L.scale; }

const char* const kTabNames[3] = {"轨道", "节点表", "体检"};
Rect tabRectImpl(const Layout& L, int i) {
    const float w = tabWidth(L);
    return Rect{L.inspector.x + L.margin + static_cast<float>(i) * w, L.inspector.y, w,
                L.panelHeader};
}

// 轨道面板的几何：**画**和**点选**共用同一份，不然点不到画出来的东西
struct TrackGeom {
    float trackX = 0.0f;
    float trackW = 1.0f;
    float rowY0 = 0.0f;
};

TrackGeom trackGeom(const Layout& L) {
    TrackGeom g;
    const Rect r = L.inspector;
    g.trackX = r.x + 132.0f * L.scale;
    g.trackW = std::max(40.0f, r.right() - g.trackX - L.margin);
    g.rowY0 = r.y + L.panelHeader + 18.0f * L.scale;
    return g;
}

void buildTabs(Editor& e, const Theme& th, const Layout& L, DrawList& ui) {
    for (int i = 0; i < 3; ++i) {
        const Rect r = tabRectImpl(L, i);
        const bool active = (e.tab == i);
        ui.text(r, kTabNames[i], L.fsSmall, active ? th.ink : th.inkDim, kLeft, kMiddle,
                th.fontBody);
        if (active) {
            ui.rect(Rect{r.x, r.bottom() - 2.0f, tabWidth(L) - 12.0f * L.scale, 2.0f}, th.ink);
        }
    }
}

// 界面文字一律「不许折行」：D2D 的文字是**按盒子宽度**排版的，盒子给窄了它会折行，
// 多出来的那半行画在下一行上（数据面板被拖窄时最清楚：`(120, 62)` 变成两行）。
// 渲染端的换行设置是场景层共用的（`size` 是「排版盒」，可能真的指望它折行），
// 所以不改渲染端 —— 这里给盒子一个**下限宽度**，多出来的部分由视图裁剪挡住。
Rect noWrapBox(const Layout& L, Rect box) {
    const float minW = 220.0f * L.scale;
    if (box.w < minW) box.w = minW;
    return box;
}

void buildTrackList(Editor& e, const Theme& th, const Layout& L, DrawList& ui) {
    const Rect r = L.inspector;
    const float listTop = r.y + L.panelHeader;

    const scene::NodeDecl* node = nullptr;
    if (e.selected >= 0 && e.selected < static_cast<int>(e.flat.size())) {
        node = e.flat[static_cast<std::size_t>(e.selected)].node;
    }
    if (node == nullptr) {
        ui.text(Rect{r.x + L.margin, listTop + 16.0f * L.scale, r.w - 2.0f * L.margin,
                     24.0f * L.scale},
                "左边选一个节点，这里显示它的属性轨道", L.fsSmall, th.inkDim, kLeft, kTop,
                th.fontBody);
        return;
    }

    // 时间轴：和底部播放头用同一把尺子（time → x），这是这个面板有用的前提
    const TrackGeom g = trackGeom(L);
    const double duration = static_cast<double>(e.totalFrames) / std::max(1.0, e.fps);
    const auto xOfTime = [&](double seconds) {
        if (duration <= 0.0) return g.trackX;
        const double u = std::clamp(seconds / duration, 0.0, 1.0);
        return g.trackX + static_cast<float>(u) * g.trackW;
    };
    const float axisY = listTop + 10.0f * L.scale;

    for (double s = 0.0; s <= duration + 0.001; s += 1.0) {
        const float x = xOfTime(s);
        ui.line(Vec2{x, axisY}, Vec2{x, r.bottom() - 8.0f * L.scale}, 1.0f, th.inkDim.fade(0.08f));
    }
    {
        const float x = xOfTime(static_cast<double>(e.frame) / std::max(1.0, e.fps));
        ui.line(Vec2{x, listTop}, Vec2{x, r.bottom() - 8.0f * L.scale}, 1.0f, th.accent.fade(0.75f));
    }

    float y = listTop + 18.0f * L.scale;
    if (!e.drag.hint.empty()) {
        ui.text(Rect{r.x + L.margin, r.bottom() - 26.0f * L.scale, r.w - 2.0f * L.margin,
                     20.0f * L.scale},
                e.drag.hint, L.fsTiny, th.accent, kLeft, kMiddle, th.fontBody);
    }
    for (std::size_t pi = 0; pi < node->props.size(); ++pi) {
        const scene::PropDecl& p = node->props[pi];
        if (y + L.rowH > r.bottom() - 4.0f * L.scale) break;
        ui.text(Rect{r.x + L.margin, y, 120.0f * L.scale, L.rowH}, p.key, L.fsSmall, th.ink,
                kLeft, kMiddle, th.fontMono);

        if (p.track.isExpr) {
            const std::string note = "表达式 · 源码第 " + countText(p.track.line) + " 行";
            ui.text(noWrapBox(L, Rect{g.trackX, y, g.trackW, L.rowH}), note, L.fsSmall, th.inkDim, kLeft,
                    kMiddle, th.fontMono);
        } else if (p.track.isConstant) {
            ui.text(noWrapBox(L, Rect{g.trackX, y, g.trackW, L.rowH}), valueText(p.track.constant), L.fsSmall,
                    th.inkDim, kLeft, kMiddle, th.fontMono);
        } else {
            // 关键帧：小方块，横坐标 = time*fps 那条尺子。
            // **实心 = 时间是纯数字（可以拖）；空心 = 时间是表达式（拖了会冲掉推导）**
            for (std::size_t ki = 0; ki < p.track.keys.size(); ++ki) {
                const scene::Keyframe& k = p.track.keys[ki];
                const float x = xOfTime(k.time);
                const bool beingDragged = e.drag.active && e.drag.prop == pi && e.drag.key == ki;
                const float mw = 5.0f * L.scale;
                const Rect mark{x - mw * 0.5f, y + 5.0f * L.scale, mw, 12.0f * L.scale};
                if (k.timeLiteral) {
                    ui.rect(mark, beingDragged ? th.accent : th.ink);
                } else {
                    ui.rectOutline(mark, 1.0f, th.inkDim);
                }
                if (beingDragged) {
                    char buf[32];
                    std::snprintf(buf, sizeof buf, "%s s", formatTime(e.drag.currentTime).c_str());
                    ui.text(Rect{x + 8.0f * L.scale, y - 2.0f, 120.0f * L.scale, L.rowH}, buf,
                            L.fsTiny, th.accent, kLeft, kMiddle, th.fontMono);
                }
            }
            if (!p.track.keys.empty()) {
                ui.text(noWrapBox(L, Rect{g.trackX, y, g.trackW, L.rowH}), valueText(p.track.keys.back().value),
                        L.fsSmall, th.inkDim, kRight, kMiddle, th.fontMono);
            }
        }
        y += L.rowH;
    }
}

void buildNodeTable(Editor& e, const Theme& th, const Layout& L, DrawList& ui) {
    const Rect r = L.inspector;
    const float listTop = r.y + L.panelHeader;

    // 逐节点归因有没有接上。v1 的 EvalStats 只给总指令数（没有「这条指令归哪个节点」的账），
    // 所以 perNode 是空的 —— 这时候不能画一排 0，那读起来像「谁都不费」，和标题的总数打架。
    const bool attributed = !e.stats.perNode.empty();

    // 预览关着就**没有本帧的统计**（求值只在画预览时发生）：直说，别显示一个假的 0
    std::string head;
    if (!L.hasPreview) {
        head = "预览关着，本帧没求值（打开「画面」才统计）";
    } else if (!attributed && e.stats.totalCommands > 0) {
        head = "本帧 " + countText(e.stats.totalCommands) +
               " 条指令（v1 只给总数：逐节点归因没接）";
    } else {
        head = "本帧 " + countText(e.stats.totalCommands) + " 条指令（按指令数降序）";
    }
    ui.text(Rect{r.x + L.margin, listTop, r.w - 2.0f * L.margin, L.rowH}, head, L.fsTiny,
            th.inkDim, kLeft, kMiddle, th.fontMono);

    std::vector<int> order(e.flat.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = static_cast<int>(i);
    std::stable_sort(order.begin(), order.end(), [&e](int a, int b) {
        const long long ca = cmdsOf(e, e.flat[static_cast<std::size_t>(a)].node);
        const long long cb = cmdsOf(e, e.flat[static_cast<std::size_t>(b)].node);
        if (ca != cb) return ca > cb;
        return a < b;
    });

    long long maxCmds = 1;
    for (int i : order) {
        maxCmds = std::max(maxCmds, cmdsOf(e, e.flat[static_cast<std::size_t>(i)].node));
    }

    const float rowsTop = listTop + L.rowH + 4.0f * L.scale;
    const float barX = r.x + 150.0f * L.scale;
    const float barW = std::max(30.0f, r.w - 150.0f * L.scale - 70.0f * L.scale);
    float y = rowsTop - static_cast<float>(e.tableScroll);
    for (int idx : order) {
        const float rowTop = y;
        y += L.rowH;
        if (y <= rowsTop || rowTop >= r.bottom()) continue;
        const scene::NodeDecl& n = *e.flat[static_cast<std::size_t>(idx)].node;
        const long long cmds = cmdsOf(e, &n);
        if (idx == e.selected) {
            ui.rect(Rect{r.x, rowTop, r.w, L.rowH}, th.accent.fade(0.06f));
        }
        ui.text(Rect{r.x + L.margin, rowTop, 136.0f * L.scale, L.rowH},
                n.name.empty() ? std::string("(未命名)") : n.name, L.fsSmall,
                cmds > 0 ? th.ink : th.inkDim, kLeft, kMiddle, th.fontBody);
        ui.rect(Rect{barX, rowTop + 8.0f * L.scale, barW, 6.0f * L.scale}, th.inkDim.fade(0.10f));
        if (cmds > 0) {
            const float w = barW * static_cast<float>(cmds) / static_cast<float>(maxCmds);
            ui.rect(Rect{barX, rowTop + 8.0f * L.scale, std::max(2.0f, w), 6.0f * L.scale},
                    th.ink.fade(0.55f));
        }
        ui.text(Rect{r.right() - 62.0f * L.scale, rowTop, 50.0f * L.scale, L.rowH},
                attributed ? countText(cmds) : std::string("—"), L.fsTiny, th.inkDim, kRight,
                kMiddle, th.fontMono);
    }
}

// 按**码点**折行（面板宽度固定，长句要折，不然会盖住下一行）。
std::vector<std::string> wrapUtf8(const std::string& s, std::size_t perLine, std::size_t maxLines) {
    std::vector<std::string> lines;
    std::string cur;
    std::size_t count = 0;
    for (std::size_t i = 0; i < s.size();) {
        const unsigned char lead = static_cast<unsigned char>(s[i]);
        std::size_t len = 1;
        if ((lead & 0xE0) == 0xC0) len = 2;
        else if ((lead & 0xF0) == 0xE0) len = 3;
        else if ((lead & 0xF8) == 0xF0) len = 4;
        len = std::min(len, s.size() - i);
        if (count == perLine) {
            // 别让标点落在行首（中文排版基本要求，看起来差别很大）
            const std::string next = s.substr(i, len);
            const bool punctuation = next == "，" || next == "。" || next == "、" ||
                                     next == "；" || next == "：" || next == "）" ||
                                     next == "」" || next == "！" || next == "？";
            if (punctuation) {
                cur += next;
                i += len;
                continue;
            }
            lines.push_back(cur);
            cur.clear();
            count = 0;
            if (lines.size() + 1 == maxLines) break;
        }
        cur.append(s, i, len);
        i += len;
        ++count;
    }
    if (!lines.empty() && lines.size() + 1 >= maxLines && cur.size() + 0 < s.size()) {
        if (lines.size() >= maxLines) lines.resize(maxLines - 1);
    }
    if (!cur.empty()) lines.push_back(cur);
    if (lines.size() > maxLines) lines.resize(maxLines);
    return lines;
}

// 每条体检占的矩形。画和点共用这份：点一行就跳到那一行。
std::vector<Rect> findingRects(const Editor& e, const Layout& L) {
    std::vector<Rect> out;
    const Rect r = L.inspector;
    const float listTop = r.y + L.panelHeader;
    const std::size_t perLine = static_cast<std::size_t>(
        std::max(14.0f, (r.w - 76.0f * L.scale - L.margin) / std::max(6.0f, L.fsSmall)));
    const float lineH = 16.0f * L.scale;
    float y = listTop + L.rowH + 4.0f * L.scale;
    for (const Finding& f : e.findings) {
        const std::vector<std::string> lines = wrapUtf8(f.text, perLine, 3);
        const float blockH = lineH * static_cast<float>(lines.size()) + 4.0f * L.scale;
        if (y + blockH > r.bottom() - 4.0f * L.scale) break;
        out.push_back(Rect{r.x, y, r.w, blockH});
        y += blockH;
    }
    return out;
}

void buildFindings(Editor& e, const Theme& th, const Layout& L, DrawList& ui) {
    const Rect r = L.inspector;
    const float listTop = r.y + L.panelHeader;

    const std::string head =
        e.findings.empty() ? std::string("体检：没发现可以清理的东西")
                           : ("体检： " + countText(static_cast<long long>(e.findings.size())) +
                              " 条可以看看");
    ui.text(Rect{r.x + L.margin, listTop, r.w - 2.0f * L.margin, L.rowH}, head, L.fsTiny,
            th.inkDim, kLeft, kMiddle, th.fontBody);

    const std::size_t perLine = static_cast<std::size_t>(
        std::max(14.0f, (r.w - 76.0f * L.scale - L.margin) / std::max(6.0f, L.fsSmall)));
    const float lineH = 16.0f * L.scale;
    const std::vector<Rect> rows = findingRects(e, L);
    std::size_t i = 0;
    for (const Finding& f : e.findings) {
        if (i >= rows.size()) break;  // 放不下的不再画（和矩形表一致）
        const Rect row = rows[i++];
        const std::vector<std::string> lines = wrapUtf8(f.text, perLine, 3);
        ui.text(Rect{r.x + L.margin, row.y, 60.0f * L.scale, lineH},
                f.line > 0 ? ("第 " + countText(f.line) + " 行") : std::string("场景"), L.fsTiny,
                th.inkDim, kLeft, kTop, th.fontMono);
        float ly = row.y;
        for (const std::string& line : lines) {
            ui.text(Rect{r.x + L.margin + 62.0f * L.scale, ly, r.w - L.margin * 2.0f - 62.0f * L.scale,
                         lineH},
                    line, L.fsSmall, th.ink, kLeft, kTop, th.fontBody);
            ly += lineH;
        }
    }
}

void buildInspector(Editor& e, const Theme& th, const Layout& L, DrawList& ui) {
    const Rect r = L.inspector;
    ui.rect(r, th.surface);
    ui.line(Vec2{r.x + 0.5f, r.y}, Vec2{r.x + 0.5f, r.bottom()}, 1.0f, th.inkDim.fade(0.18f));
    buildTabs(e, th, L, ui);
    ui.line(Vec2{r.x, r.y + L.panelHeader - 0.5f}, Vec2{r.right(), r.y + L.panelHeader - 0.5f},
            1.0f, th.inkDim.fade(0.14f));

    if (e.tab == 1) {
        buildNodeTable(e, th, L, ui);
    } else if (e.tab == 2) {
        buildFindings(e, th, L, ui);
    } else {
        buildTrackList(e, th, L, ui);
    }
}

// ===========================================================================
// 画面预览：场景由 renderSceneInto 画在下面，这里只加边框和角标
// ===========================================================================

void buildPreviewFrame(Editor& e, const Theme& th, const Layout& L, DrawList& ui) {
    const Rect r = L.preview;
    // **不要铺底色**：场景是在这之前画进这块矩形的（渲染目标已经用主题底色清过屏），
    // 铺一层 surface 会把画面整个盖掉 —— 第一版就这么翻的车。
    ui.line(Vec2{r.x, r.y + 0.5f}, Vec2{r.right(), r.y + 0.5f}, 1.0f, th.inkDim.fade(0.14f));
    ui.rectOutline(L.previewInner, 1.0f, th.inkDim.fade(0.18f));
    ui.text(Rect{r.x + L.margin, r.y, 340.0f * L.scale, L.panelHeader},
            "画面 · " + themeOf(e).label + " · 第 " + countText(e.frame) + " 帧", L.fsTiny,
            th.inkDim, kLeft, kMiddle, th.fontBody);
    if (e.playing) {
        ui.text(Rect{r.right() - 200.0f * L.scale - L.margin, r.y, 200.0f * L.scale, L.panelHeader},
                "播放中（Ctrl+空格 暂停）", L.fsTiny, th.accent, kRight, kMiddle, th.fontBody);
    }
}

// ===========================================================================
// 控制台：所有设置都在这里（不开菜单栏）
// ===========================================================================

void buildConsole(Editor& e, const Theme& th, const Layout& L, DrawList& ui) {
    const Rect r = L.console;
    ui.rect(r, th.surface);
    ui.line(Vec2{r.x, r.y + 0.5f}, Vec2{r.right(), r.y + 0.5f}, 1.0f, th.inkDim.fade(0.18f));

    // 输出：贴底往上排（最新的在最下面，紧挨着输入行）。行数按**面板实际高度**夹：
    // 控制台被拖矮过，写死的 12 行就会盖住输入行。
    const int fitRows = std::max(
        0, static_cast<int>((r.h - L.consoleLine - L.margin) / std::max(1.0f, L.consoleLine)));
    const int outRows =
        std::clamp(static_cast<int>(e.con.output.size()), 0, std::min(12, fitRows));
    for (int i = 0; i < outRows; ++i) {
        const std::string& line =
            e.con.output[e.con.output.size() - static_cast<std::size_t>(outRows - i)];
        const float y = r.y + L.margin * 0.5f + static_cast<float>(i) * L.consoleLine;
        ui.text(Rect{r.x + L.margin, y, r.w - 2.0f * L.margin, L.consoleLine}, line, L.fsTiny,
                th.inkDim, kLeft, kMiddle, th.fontMono);
    }

    // 输入行
    const float iy = r.bottom() - L.consoleLine - L.margin * 0.35f;
    ui.text(Rect{r.x + L.margin, iy, 14.0f * L.scale, L.consoleLine}, ":", L.fsSmall,
            e.focus == Focus::Console ? th.ink : th.inkDim, kLeft, kMiddle, th.fontMono);
    const float ix = r.x + L.margin + 14.0f * L.scale;
    ui.text(Rect{ix, iy, std::max(20.0f, r.right() - ix - L.margin), L.consoleLine}, e.con.input,
            L.fsSmall, th.ink, kLeft, kMiddle, th.fontMono);
    if (e.focus == Focus::Console) {
        ensureMetricsImpl(e);
        const std::string before =
            e.con.input.substr(0, std::min<std::size_t>(static_cast<std::size_t>(e.con.caret),
                                                        e.con.input.size()));
        const float caretX = ix + widthOf(e, before);
        ui.rect(Rect{caretX, iy + 3.0f * L.scale, std::max(1.0f, 1.2f * L.scale),
                     L.consoleLine - 6.0f * L.scale},
                th.accent);
    } else if (e.con.input.empty()) {
        ui.text(Rect{ix, iy, std::max(20.0f, r.right() - ix - L.margin), L.consoleLine},
                "Ctrl+P 敲命令（:help 看全部）", L.fsTiny, th.inkDim.fade(0.9f), kLeft, kMiddle,
                th.fontBody);
    }
}

// ===========================================================================
// 底栏：帧开销热条 + 播放头
// ===========================================================================
//
// 热条就是「整理各帧数据」的那一半：一眼看出哪一段最贵（几万条指令的帧通常就是
// 曲线采样 / 粒子数给多了）。采样是增量的（每个心跳算一个点），开窗不会卡住。

void buildBottomBar(Editor& e, const Theme& th, const Layout& L, DrawList& ui) {
    const Rect r = L.bottom;
    const float x0 = L.margin;
    const float x1 = static_cast<float>(L.w) - L.margin;
    ui.rect(r, th.surface);
    ui.line(Vec2{0.0f, r.y + 0.5f}, Vec2{static_cast<float>(L.w), r.y + 0.5f}, 1.0f,
            th.inkDim.fade(0.18f));

    // ---- 热条 ----
    const float heatTop = r.y + 18.0f * L.scale;
    const float heatH = 15.0f * L.scale;
    const std::size_t n = e.heat.size();
    long long peak = 0;
    for (long long v : e.heat) peak = std::max(peak, v);
    const long long now = e.stats.totalCommands;
    // 「采样中」「采样完了全是 0 条」「根本没得采（场景没解析过）」是三件事，别混
    const bool sampled = !e.heat.empty() &&
                         std::none_of(e.heat.begin(), e.heat.end(),
                                      [](long long v) { return v < 0; });
    std::string label = "帧开销";
    if (e.heat.empty()) {
        label += e.parseError.empty() ? " · 采样中…" : " · 场景没解析过，没有热条";
    } else if (sampled) {
        label += " · 采样 " + countText(static_cast<long long>(n)) + " 点 · 峰值 " +
                 countText(peak) + " 条";
        // 预览关着的时候不求值，所以「本帧」没有数 —— 直说，别显示一个假的 0
        label += L.hasPreview ? (" · 本帧 " + countText(now) + " 条")
                              : std::string(" · 本帧未求值（预览关着）");
    } else {
        label += " · 采样中…";
    }
    ui.text(Rect{x0, r.y + 3.0f * L.scale, 700.0f * L.scale, 14.0f * L.scale}, label, L.fsTiny,
            th.inkDim, kLeft, kTop, th.fontMono);

    ui.line(Vec2{x0, heatTop + heatH + 0.5f}, Vec2{x1, heatTop + heatH + 0.5f}, 1.0f,
            th.inkDim.fade(0.14f));
    if (n > 0 && peak > 0) {
        const float slot = (x1 - x0) / static_cast<float>(n);
        const int nowSample = static_cast<int>(e.frame / std::max(1, e.heatStep));
        for (std::size_t i = 0; i < n; ++i) {
            const long long v = e.heat[i];
            if (v < 0) continue;
            const float h = std::max(1.0f, heatH * static_cast<float>(v) / static_cast<float>(peak));
            const bool isNow = (static_cast<int>(i) == nowSample);  // `near` 是 Windows 的宏，别用
            ui.rect(Rect{x0 + slot * static_cast<float>(i), heatTop + heatH - h,
                         std::max(2.0f, slot - 1.0f), h},
                    // 「此刻」用强调色，不要用墨色：纯黑那一条在纸面上像画坏了
                    isNow ? th.accent : th.inkDim.fade(0.45f));
        }
    }

    // ---- 播放头 ----
    const float trackY = r.y + 52.0f * L.scale;
    const float barH = std::max(3.0f, 5.0f * L.scale);
    ui.roundRect(Rect{x0, trackY - barH * 0.5f, x1 - x0, barH}, barH * 0.5f, th.inkDim.fade(0.22f));
    const double duration = static_cast<double>(e.totalFrames) / std::max(1.0, e.fps);
    const double seconds = static_cast<double>(e.frame) / std::max(1.0, e.fps);
    const double u = duration > 0.0 ? std::clamp(seconds / duration, 0.0, 1.0) : 0.0;
    const float travel = static_cast<float>(u) * (x1 - x0);
    if (travel > 1.0f) {
        ui.roundRect(Rect{x0, trackY - barH * 0.5f, travel, barH}, barH * 0.5f, th.accent);
    }
    const float knob = 5.0f * L.scale;
    ui.ellipse(Rect{x0 + travel - knob, trackY - knob, knob * 2.0f, knob * 2.0f}, th.accent);

    // ---- 读数（左）+ 按键提示（右）：各占一半，不打架 ----
    const float rowY = r.y + 62.0f * L.scale;
    char sec[80];
    std::snprintf(sec, sizeof sec, "%.2f / %.2f s   %lld / %lld 帧", seconds, duration, e.frame,
                  e.totalFrames - 1);
    ui.text(Rect{x0, rowY, 360.0f * L.scale, 14.0f * L.scale}, sec, L.fsTiny, th.inkDim, kLeft,
            kTop, th.fontMono);
    const std::string hint = e.focus == Focus::Text
                                 ? "Esc 松开文本焦点 · Ctrl+F 查找 · Ctrl+P 命令 · Ctrl+S 写盘"
                                 : "空格 播放 · ←→ 逐帧 · 1/2/3 数据面板 · Ctrl+P 命令";
    ui.text(Rect{static_cast<float>(L.w) * 0.42f, rowY, static_cast<float>(L.w) * 0.58f - L.margin,
                 14.0f * L.scale},
            hint, L.fsTiny, th.inkDim, kRight, kTop, th.fontBody);
}

// ===========================================================================
// 错误浮层 / 改值框
// ===========================================================================

// 哪一段错误要显示（读盘错 > 解析错 > 求值错 > 渲染设备错）：布局和绘制都用它，规则只写一处
const std::string& overlayError(const Editor& e) {
    if (!e.loadError.empty()) return e.loadError;
    if (!e.parseError.empty()) return e.parseError;
    if (!e.evalError.empty()) return e.evalError;
    // 渲染设备出错时窗口里什么都画不出来 —— 不把原因摆出来就只是一个「空白窗口」
    return e.gfxError;
}

void buildOverlay(Editor& e, const Theme& th, const Layout& L, DrawList& ui) {
    if (!L.errorOn) return;  // 矩形是布局算的：画和点共用同一份
    const std::string& err = overlayError(e);
    const Rect box = L.errorBanner;
    const float boxW = box.w;
    const float boxH = box.h;
    const float boxX = box.x;
    const float boxY = box.y;
    const float lineH = 15.0f * L.scale;
    const std::size_t perLine =
        static_cast<std::size_t>(std::max(20.0f, boxW / std::max(7.0f, L.fsBody)));
    const std::vector<std::string> lines = wrapUtf8(err, perLine, 6);
    ui.roundRect(Rect{boxX, boxY, boxW, boxH}, 6.0f * L.scale, th.surface);
    ui.rectOutline(Rect{boxX, boxY, boxW, boxH}, 1.0f, th.accent.fade(0.7f));
    // 有行号就说明「点一下能跳过去」—— 提示写在横幅右下角
    if (e.errorLine > 0) {
        ui.text(Rect{boxX, boxY, boxW - 12.0f * L.scale, boxH}, "点这里跳到第 " +
                    countText(e.errorLine) + " 行",
                L.fsTiny, th.accent, kRight, kBottom, th.fontBody);
    }
    float y = boxY + 10.0f * L.scale;
    for (const std::string& line : lines) {
        ui.text(Rect{boxX + 12.0f * L.scale, y, boxW - 24.0f * L.scale, lineH}, line, L.fsSmall,
                th.ink, kLeft, kTop, th.fontBody);
        y += lineH;
    }
    // 底部提示按「是哪一类错误」换：读写 / 外部改动这类，让人做的不是改代码而是重读或覆盖
    const char* footer = !e.loadError.empty()
                             ? "Ctrl+R 从磁盘重读；要覆盖磁盘上的版本就用 :save"
                             : (e.parseError.empty() && e.evalError.empty()
                                    ? "渲染设备出问题了：关掉重开；还不行就是驱动 / RDP 的限制"
                                    : "改好这一段就自动重解析；Ctrl+R 从磁盘重读");
    ui.text(Rect{boxX + 12.0f * L.scale, boxY + boxH - 20.0f * L.scale, boxW - 24.0f * L.scale,
                 16.0f * L.scale},
            footer, L.fsTiny, th.inkDim, kLeft, kTop, th.fontBody);
}

// ---- 查找栏（浮在文本面板右上角）----
// 和改值框同一个路子：一个输入框 + 右边一个「第 几个/共几个」，关的时候不占地方。
void buildFindBar(Editor& e, const Theme& th, const Layout& L, DrawList& ui) {
    if (!L.findOn) return;
    const Rect r = L.findBar;
    ui.roundRect(r, 4.0f * L.scale, th.surface);
    ui.rectOutline(r, 1.0f, th.accent.fade(0.55f));
    const char* prompt = "查找";
    const float pad = 8.0f * L.scale;
    const float promptW = L.fsSmall * 2.4f;
    ui.text(Rect{r.x + pad, r.y, promptW, r.h}, prompt, L.fsSmall, th.inkDim, kLeft, kMiddle,
            th.fontBody);
    // 输入区
    const float inputX = r.x + pad + promptW + 4.0f * L.scale;
    const float countW = L.fsSmall * 7.0f;
    const Rect input{inputX, r.y, std::max(20.0f, r.right() - inputX - countW - pad), r.h};
    const std::string shown = e.find.query.empty() ? std::string("（输入要查找的文字）") : e.find.query;
    ui.text(input, shown, L.fsMono, e.find.query.empty() ? th.inkDim.fade(0.7f) : th.ink, kLeft,
            kMiddle, th.fontMono);
    // 光标跟在查询串后面
    ensureMetricsImpl(e);
    const float qW = e.find.query.empty() ? 0.0f : widthOf(e, e.find.query);
    const float cx = inputX + qW;
    if (cx < input.right() - 2.0f) {
        ui.rect(Rect{cx + 1.0f * L.scale, r.y + 4.0f * L.scale, std::max(1.5f, 1.6f * L.scale),
                     r.h - 8.0f * L.scale},
                th.accent);
    }
    // 右侧计数
    std::string count;
    if (!e.find.valid) count = "…";
    else if (e.find.hits.empty()) count = "0/0";
    else count = countText(e.find.current + 1) + "/" + countText(
                     static_cast<long long>(e.find.hits.size()));
    ui.text(Rect{r.right() - countW - pad, r.y, countW, r.h}, count, L.fsSmall,
            e.find.hits.empty() && e.find.valid ? th.accent2 : th.inkDim, kRight, kMiddle,
            th.fontMono);
}

// ---- 双击改值的输入框（画在右栏上，像个浮层）----
//
// 只有「值」这一行文本 + 候选 chips 的小面板，不做多行、不做光标移动：
// 改完回车提交，Esc 取消。**提交失败时框不关**，错误显示在框下面 —— 这是它和
// 「猜你想要什么」的分界：编辑器只负责把你说的话写进文件，写不进去就直说。

constexpr float kValueChipChars = 6.0f;

void buildValueEditor(Editor& e, const Theme& th, const Layout& L, DrawList& ui) {
    if (!e.ve.active) return;
    const float x = e.ve.x;
    const float y = e.ve.y;
    const float w = e.ve.w;
    const float h = 46.0f * L.scale;
    const float chipW = L.fsMono * kValueChipChars + 14.0f * L.scale;
    const float chipH = 22.0f * L.scale;

    ui.roundRect(Rect{x, y, w, h}, 4.0f * L.scale, th.surface);
    ui.rectOutline(Rect{x, y, w, h}, 1.0f, th.ink);
    ui.text(Rect{x + 8.0f * L.scale, y + 2.0f * L.scale, w - 16.0f * L.scale, 14.0f * L.scale},
            "改 " + e.ve.label, L.fsTiny, th.inkDim, kLeft, kTop, th.fontMono);
    // 光标用一个细竖条字形（不引排版测量）
    ui.text(Rect{x + 8.0f * L.scale, y + 18.0f * L.scale, w - 16.0f * L.scale, 22.0f * L.scale},
            e.ve.text + "▏", L.fsMono, th.ink, kLeft, kTop, th.fontMono);

    float cy = y + h + 6.0f * L.scale;
    float cx = x;
    for (const std::string& word : e.ve.words) {
        if (cx + chipW > x + w) {
            cx = x;
            cy += chipH + 4.0f * L.scale;
        }
        ui.roundRect(Rect{cx, cy, chipW, chipH}, 3.0f * L.scale, th.inkDim.fade(0.12f));
        ui.text(Rect{cx + 6.0f * L.scale, cy, chipW - 12.0f * L.scale, chipH}, word, L.fsTiny,
                th.ink, kLeft, kMiddle, th.fontMono);
        cx += chipW + 6.0f * L.scale;
    }
    if (!e.ve.error.empty()) {
        float ey = cy + (e.ve.words.empty() ? 0.0f : chipH + 6.0f * L.scale);
        ui.text(Rect{x, ey, w, 34.0f * L.scale}, e.ve.error, L.fsTiny, th.accent, kLeft, kTop,
                th.fontBody);
    }
}

// ===========================================================================
// 主区空态
// ===========================================================================

void buildEmptyMain(const Theme& th, const Layout& L, DrawList& ui) {
    ui.text(Rect{L.main.x + L.margin, L.main.y + L.margin, L.main.w - 2.0f * L.margin,
                 L.rowH * 2.0f},
            "没有打开任何视图：点顶栏的「文本 / 画面 / 节点 / 数据」，或者 :view text", L.fsBody,
            th.inkDim, kLeft, kTop, th.fontBody);
}

// ===========================================================================
// 自由布局的两件事：分隔条 + 拖视图时的高亮
// ===========================================================================
// 分隔条的规矩：**平时只画一条 hair 线**（这套设计语言不画粗边框），鼠标压上去变 accent；
// 拖动中整条变 accent。可点区域比线宽（7px），不然根本点不中。

void buildSplits(Editor& e, const Theme& th, const Layout& L, DrawList& ui) {
    for (int k = 0; k < SplitCount; ++k) {
        if (!L.splitOn[k]) continue;
        const Rect r = L.split[k];
        const bool active = (e.layoutDrag.split == k);
        const bool hover = (e.layoutDrag.split < 0 && e.layoutDrag.hover == k);
        if (active) {
            if (k == SplitConsole || k == SplitCenter) {
                ui.rect(Rect{r.x, r.y + r.h * 0.5f - 1.0f, r.w, 2.0f}, th.accent);
            } else {
                ui.rect(Rect{r.x + r.w * 0.5f - 1.0f, r.y, 2.0f, r.h}, th.accent);
            }
            continue;
        }
        // 平时不画粗线；鼠标压上来才亮一条（可发现性靠光标 + 这条高亮）
        if (k == SplitLeft || k == SplitRight) {
            if (hover) {
                ui.rect(Rect{r.x + r.w * 0.5f - 1.0f, r.y, 2.0f, r.h}, th.accent.fade(0.5f));
            }
        } else {
            if (hover) {
                ui.rect(Rect{r.x, r.y + r.h * 0.5f - 1.0f, r.w, 2.0f}, th.accent.fade(0.5f));
            }
        }
    }

    // ---- 槽内相邻两段之间的缝（同槽排序之后才会出现的一条条横缝）----
    for (std::size_t i = 0; i < L.seams.size(); ++i) {
        const SlotSeam& sm = L.seams[i];
        const bool active = (e.layoutDrag.seam == static_cast<int>(i));
        const bool hover = (e.layoutDrag.seam < 0 && e.layoutDrag.hoverSeam == static_cast<int>(i));
        if (!active && !hover) continue;  // 平时不画：面板之间的 2px 缝本身就是边界
        const Rect r = sm.rect;
        ui.rect(Rect{r.x, r.y + r.h * 0.5f - 1.0f, r.w, 2.0f},
                active ? th.accent : th.accent.fade(0.5f));
    }
}

// 拖标题栏时：把落点那个槽整块点亮，并在中间写一句「放到 左栏」
// 同槽内还会画一条**插入线**：告诉你松手之后它会插在哪两段之间（不是只换槽、位置随机）。
void buildDockHint(const Editor& e, const Theme& th, const Layout& L, DrawList& ui) {
    if (e.layoutDrag.view < 0 || !e.layoutDrag.moved) return;
    const int d = std::clamp(e.layoutDrag.dropDock, 0, DockCount - 1);
    const Rect r = slotHintRect(L, d);
    if (r.w < 8.0f || r.h < 8.0f) return;
    ui.rect(r, th.accent.fade(0.10f));
    ui.rectOutline(r, 1.0f, th.accent.fade(0.7f));

    // 插入位置：落在两段之间就画一条横线；空槽就画在槽中间
    const std::vector<int> order = slotViewsInOrder(e, d);
    float lineY = r.y + r.h * 0.5f;
    const int idx = e.layoutDrag.dropIndex;
    if (idx >= 0 && order.size() > 1) {
        if (idx <= 0) {
            lineY = L.viewRect[order.front()].y;
        } else if (idx >= static_cast<int>(order.size())) {
            const Rect last = L.viewRect[order.back()];
            lineY = last.y + last.h;
        } else {
            const Rect above = L.viewRect[order[static_cast<std::size_t>(idx - 1)]];
            lineY = above.y + above.h + 1.0f * L.scale;
        }
    }
    ui.rect(Rect{r.x, lineY - 1.5f * L.scale, r.w, 3.0f * L.scale}, th.accent);

    const std::string label = std::string("放到 ") + dockLabel(d);
    const float boxW = L.fsBody * (static_cast<float>(label.size()) + 2.0f);
    ui.roundRect(Rect{r.cx() - boxW * 0.5f, r.cy() - L.rowH, boxW, L.rowH * 2.0f - 6.0f * L.scale},
                 4.0f * L.scale, th.surface);
    ui.text(Rect{r.cx() - boxW * 0.5f, r.cy() - L.rowH, boxW, L.rowH * 2.0f - 6.0f * L.scale},
            label, L.fsBody, th.ink, kCenter, kMiddle, th.fontBody);
}

}  // namespace

// ===========================================================================
// 对外：布局 + 命中测试
// ===========================================================================

// 某个槽里的视图、按显示顺序。**纯查询**：顺序表里登记的先用，缺的按 ViewKind 补在后面。
// 这样新开一个视图不需要任何「记得去登记」的同步代码，也不会因为忘了而消失。
std::vector<int> slotViewsInOrder(const Editor& e, int dock) {
    const int d = std::clamp(dock, 0, DockCount - 1);
    std::vector<int> out;
    out.reserve(ViewCount);
    const auto here = [&e, d](int v) {
        return e.view[v] && std::clamp(static_cast<int>(e.dock[v]), 0, DockCount - 1) == d;
    };
    for (int v : e.slotOrder[d]) {
        if (v < 0 || v >= ViewCount || !here(v)) continue;
        if (std::find(out.begin(), out.end(), v) != out.end()) continue;
        out.push_back(v);
    }
    for (int v = 0; v < ViewCount; ++v) {
        if (!here(v)) continue;
        if (std::find(out.begin(), out.end(), v) != out.end()) continue;
        out.push_back(v);
    }
    return out;
}

Layout layoutFor(const Editor& e) { return computeLayout(e); }

// 最长一行多宽（横向滚动条的上界）。要扫全文，所以按 src.version 缓存。
// 必须在 layoutFor 之前算 —— 布局要拿它决定「要不要出现滚动条」。
void ensureContentWidth(Editor& e) {
    if (e.text.contentWVersion == e.src.version) return;
    ensureMetricsImpl(e);
    float widest = 0.0f;
    for (int ln = 1; ln <= e.src.lineCount(); ++ln) {
        const std::string line = e.src.lineText(ln);
        if (line.empty()) continue;
        const float w = widthOf(e, line);
        if (w > widest) widest = w;
    }
    e.text.contentW = widest;
    e.text.contentWVersion = e.src.version;
}

void ensureMetrics(Editor& e) { ensureMetricsImpl(e); }

void ensureCaretVisible(Editor& e, const Layout& L) { ensureCaretVisibleImpl(e, L); }

// 正文可见宽度：扣掉行号槽和右侧留白（各处算的是同一个数，别各写一份）
float textVisibleWidth(const Layout& L) {
    return std::max(40.0f, L.text.right() - (L.text.x + L.gutterW) - L.textPad);
}

// 横向滚动的上界：内容宽 - 可见宽。**上界由内容决定**，不是拍一个 8000px ——
// 以前 Shift+滚轮按 8000 夹，两下就把正文滚出屏幕，屏幕上只剩空白，
// 看着像「文件内容没了」。滚轮 / 拖滚动条 / 光标跟随现在都走这一份。
float textMaxScrollX(Editor& e, const Layout& L) {
    if (!L.hasText) return 0.0f;
    ensureContentWidth(e);
    return std::max(0.0f, e.text.contentW - textVisibleWidth(L));
}

void clampTextScroll(Editor& e, const Layout& L) {
    const int lines = visibleLines(L);
    const int maxScroll =
        std::max(0, (e.src.lineCount() - lines + 1) * static_cast<int>(L.lineH));
    e.text.scrollY = std::clamp(e.text.scrollY, 0, maxScroll);
    e.text.scrollX = std::clamp(e.text.scrollX, 0, static_cast<int>(textMaxScrollX(e, L)));
}

// 横向滚动条的滑块矩形：**画和拖共用这一份**。以前拖动按「轨道宽 → 内容宽」换算，
// 而滑块自己的行程是「轨道宽 - 滑块宽」，两个比例不一样，于是鼠标按住滑块一拖，
// 滑块就从鼠标底下跑掉了（越到右边差得越多）。
Rect hScrollThumb(const Editor& e, const Layout& L) {
    const Rect bar = L.hScroll;
    const float visible = textVisibleWidth(L);
    const float content = std::max(visible + 1.0f, e.text.contentW);
    const float thumbW = std::max(24.0f * L.scale, bar.w * std::min(1.0f, visible / content));
    const float maxScroll = std::max(0.0f, content - visible);
    const float t = maxScroll > 0.0f
                        ? std::clamp(static_cast<float>(e.text.scrollX) / maxScroll, 0.0f, 1.0f)
                        : 0.0f;
    return Rect{bar.x + (bar.w - thumbW) * t, bar.y, thumbW, bar.h};
}

const char* viewName(int v) {
    if (v < 0 || v >= ViewCount) return "";
    return kViewInfo[v].name;
}

const char* viewLabel(int v) {
    if (v < 0 || v >= ViewCount) return "";
    return kViewInfo[v].label;
}

int viewFromName(const std::string& s) {
    for (int i = 0; i < ViewCount; ++i) {
        if (s == kViewInfo[i].name) return i;
    }
    return -1;
}

const char* inspectorTabName(int i) {
    if (i < 0 || i > 2) return "";
    return kTabNames[i];
}

const Theme& themeOf(const Editor& e) {
    if (e.themes.empty()) return defaultTheme();
    const int i = std::clamp(e.themeIndex, 0, static_cast<int>(e.themes.size()) - 1);
    return *e.themes[static_cast<std::size_t>(i)];
}

// ---- 自由布局的命名与命中（纯查询：只用 Layout + Editor 的字段）----

const char* dockName(int d) {
    switch (d) {
        case DockLeft: return "left";
        case DockRight: return "right";
        case DockCenterTop: return "top";
        case DockCenterBottom: return "bottom";
        case DockConsole: return "console";
        default: return "";
    }
}

const char* dockLabel(int d) {
    switch (d) {
        case DockLeft: return "左栏";
        case DockRight: return "右栏";
        case DockCenterTop: return "中上";
        case DockCenterBottom: return "中下";
        case DockConsole: return "控制台";
        default: return "";
    }
}

int dockFromName(const std::string& s) {
    for (int d = 0; d < DockCount; ++d) {
        if (s == dockName(d)) return d;
    }
    return -1;
}

int splitAtPoint(const Layout& L, int x, int y) {
    const float fx = static_cast<float>(x);
    const float fy = static_cast<float>(y);
    const auto inside = [&](int k) {
        const Rect r = L.split[k];
        return L.splitOn[k] && fx >= r.x && fx <= r.right() && fy >= r.y && fy <= r.bottom();
    };
    // 中心的先判：它和左右两条竖条在角上会重叠
    if (inside(SplitCenter)) return SplitCenter;
    if (inside(SplitLeft)) return SplitLeft;
    if (inside(SplitRight)) return SplitRight;
    if (inside(SplitConsole)) return SplitConsole;
    return -1;
}

int seamAtPoint(const Layout& L, int x, int y) {
    const float fx = static_cast<float>(x);
    const float fy = static_cast<float>(y);
    for (std::size_t i = 0; i < L.seams.size(); ++i) {
        const Rect r = L.seams[i].rect;
        if (fx >= r.x && fx <= r.right() && fy >= r.y && fy <= r.bottom()) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int dropIndexAt(const Layout& L, int x, int y, int dock, int movingView) {
    (void)x;
    const int d = std::clamp(dock, 0, DockCount - 1);
    const Rect s = L.slot[d];
    const float fy = static_cast<float>(y);
    // 用「各段中点」判插入位置：在中点之上 → 插到它前面。正在拖的这个视图不算。
    std::vector<int> inside;
    for (int v = 0; v < ViewCount; ++v) {
        if (v == movingView || !L.viewOn[v] || L.viewIndex[v] < 0) continue;
        const Rect r = L.viewRect[v];
        if (r.y + r.h * 0.5f < s.y || r.y + r.h * 0.5f > s.y + s.h) continue;  // 不在这个槽里
        inside.push_back(v);
    }
    std::sort(inside.begin(), inside.end(),
              [&L](int a, int b) { return L.viewIndex[a] < L.viewIndex[b]; });
    int idx = 0;
    for (int v : inside) {
        const Rect r = L.viewRect[v];
        if (fy > r.y + r.h * 0.5f) ++idx;
    }
    return idx;
}

int dockAtPoint(const Layout& L, int x, int y) {
    // 判据按**屏幕比例**，不看现在的槽宽 —— 否则「拖到空着的左栏」永远命中不了。
    const float w = static_cast<float>(L.w);
    const float bottomBarTop = static_cast<float>(L.h) - L.bottomBar;
    if (y >= bottomBarTop) return DockCenterBottom;  // 落在底栏上：不换槽（给最中性的那个）
    if (L.slot[DockConsole].h > 0.0f && y >= L.slot[DockConsole].y) return DockConsole;
    if (x < w * 0.22f) return DockLeft;
    if (x > w * 0.78f) return DockRight;
    const float mid = static_cast<float>(L.topBar) +
                      (bottomBarTop - static_cast<float>(L.topBar)) * 0.5f;
    return (y < mid) ? DockCenterTop : DockCenterBottom;
}

// 拖拽提示用的矩形。
//
// **空槽的 slot 宽高是 0**（它本来就不该占位置），于是以前 `if (r.w < 4) return;`
// 把提示整个吞了 —— 把视图拖到空着的左/右栏时屏幕上一点反应都没有，看着像
// 「不允许放这里」。这就是「必须开个节点窗口才能把文本/画面挪到左右」那种绕法的来源。
// 这里按**屏幕比例**给一个示意框，判据和 dockAtPoint() 完全一致。
Rect slotHintRect(const Layout& L, int dock) {
    const int d = std::clamp(dock, 0, DockCount - 1);
    const Rect sr = L.slot[d];
    if (sr.w >= 8.0f && sr.h >= 8.0f) return sr;  // 有视图的槽就用真实几何
    const float w = static_cast<float>(L.w);
    const float bottomBarTop = static_cast<float>(L.h) - L.bottomBar;
    const float bodyTop = static_cast<float>(L.topBar);
    const float conH = L.slot[DockConsole].h;
    const float bodyBottom = std::max(bodyTop + 80.0f, bottomBarTop - conH);
    const float bodyH = bodyBottom - bodyTop;
    const float sideW = std::max(std::round(120.0f * L.scale), w * 0.16f);
    const float centerX = L.slot[DockLeft].w;
    const float centerW = std::max(80.0f, w - centerX - L.slot[DockRight].w);
    const float splitH = bodyH * L.centerSplit;
    switch (d) {
        case DockLeft:
            return Rect{0.0f, bodyTop, sideW, bodyH};
        case DockRight:
            return Rect{w - sideW, bodyTop, sideW, bodyH};
        case DockConsole:
            // 控制台空着的时候：给它一条底部的横条（拖进来之后它就会长出来）
            if (conH >= 8.0f) return sr;
            return Rect{0.0f, bodyBottom - std::round(110.0f * L.scale), w,
                        std::round(110.0f * L.scale)};
        case DockCenterBottom:
            return Rect{centerX, bodyTop + splitH, centerW, std::max(40.0f, bodyH - splitH)};
        default:
            return Rect{centerX, bodyTop, centerW, std::max(40.0f, splitH)};
    }
}

bool viewTitleAt(const Editor& e, const Layout& L, int x, int y, int& view) {
    for (int v = 0; v < ViewCount; ++v) {
        if (!e.view[v] || v == ViewConsole) continue;  // 控制台没标题栏（顶边是分隔条）
        const Rect r = L.viewRect[v];
        if (r.w <= 0.0f || r.h <= 0.0f) continue;
        if (static_cast<float>(x) >= r.x && static_cast<float>(x) <= r.right() &&
            static_cast<float>(y) >= r.y && static_cast<float>(y) < r.y + L.panelHeader) {
            view = v;
            return true;
        }
    }
    return false;
}

Rect chipRect(const Layout& L, int chip) { return chipRectImpl(L, chip); }

int chipAt(const Layout& L, int x, int y) {
    for (int v = 0; v < ViewCount; ++v) {
        const Rect r = chipRectImpl(L, v);
        if (static_cast<float>(x) >= r.x && static_cast<float>(x) <= r.right() &&
            static_cast<float>(y) >= r.y && static_cast<float>(y) <= r.bottom()) {
            return v;
        }
    }
    return -1;
}

int tabAt(const Layout& L, int x, int y) {
    if (!L.hasInspector) return -1;
    if (static_cast<float>(y) < L.inspector.y ||
        static_cast<float>(y) > L.inspector.y + L.panelHeader) {
        return -1;
    }
    for (int i = 0; i < 3; ++i) {
        const Rect r = tabRectImpl(L, i);
        if (static_cast<float>(x) >= r.x && static_cast<float>(x) <= r.x + tabWidth(L)) return i;
    }
    return -1;
}

bool textHitTest(Editor& e, const Layout& L, int x, int y, int& line, int& col) {
    if (!L.hasText) return false;
    ensureMetricsImpl(e);
    const Rect r = L.text;
    if (static_cast<float>(x) < r.x || static_cast<float>(x) > r.right() ||
        static_cast<float>(y) < r.y || static_cast<float>(y) > r.bottom()) {
        return false;
    }
    const TextGeom g = textGeom(e, L);
    if (static_cast<float>(y) < g.contentTop) return false;
    const int row = static_cast<int>((static_cast<float>(y) - g.contentTop +
                                      static_cast<float>(e.text.scrollY)) /
                                     L.lineH);
    line = std::clamp(row + 1, 1, std::max(1, e.src.lineCount()));
    const std::string text = e.src.lineText(line);
    col = colAtOffset(e, text, static_cast<float>(x) - g.textX);
    return true;
}

bool caretRect(Editor& e, const Layout& L, Rect& out) {
    if (!L.hasText || L.viewFolded[ViewText] || e.focus != Focus::Text) return false;
    ensureMetricsImpl(e);
    const TextGeom g = textGeom(e, L);
    const float y = g.contentTop + static_cast<float>(e.text.caretLine - 1) * L.lineH -
                    static_cast<float>(e.text.scrollY);
    // 光标滚出可视区就不给矩形：输入法没地方摆，摆上去会贴到别的面板上
    if (y + L.lineH <= g.contentTop || y >= g.contentBottom) return false;
    const float x = g.textX + colOffset(e, e.src.lineText(e.text.caretLine), e.text.caretCol);
    out = Rect{x, y, std::max(1.5f, 1.6f * L.scale), L.lineH};
    return true;
}

int findingAt(const Editor& e, const Layout& L, int y) {
    if (!L.hasInspector || e.tab != 2) return -1;
    const std::vector<Rect> rows = findingRects(e, L);
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (static_cast<float>(y) >= rows[i].y && static_cast<float>(y) <= rows[i].bottom()) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int hitTestTree(const Editor& e, const Layout& L, int y) {
    if (!L.hasTree) return -1;
    const float listTop = L.tree.y + L.panelHeader;
    if (static_cast<float>(y) < listTop) return -1;
    // 面板下面那块空白不算「第 n 行」：不夹住的话，点空白会选中一个屏幕上根本没画的行
    if (static_cast<float>(y) > L.tree.bottom()) return -1;
    const int row = static_cast<int>((static_cast<float>(y) - listTop +
                                      static_cast<float>(e.treeScroll)) /
                                     L.rowH);
    if (row < 0 || row >= static_cast<int>(e.flat.size())) return -1;
    return row;
}

bool consoleHitTest(const Layout& L, int x, int y) {
    if (!L.hasConsole) return false;
    return static_cast<float>(y) >= L.console.y && static_cast<float>(y) <= L.console.bottom() &&
           static_cast<float>(x) >= L.console.x &&
           static_cast<float>(x) <= L.console.right();
}

int hitTestKey(const Editor& e, const Layout& L, int x, int y, std::size_t& propIndex,
               std::size_t& keyIndex) {
    if (!L.hasInspector || e.tab != 0) return 0;
    if (e.selected < 0 || e.selected >= static_cast<int>(e.flat.size())) return 0;
    const scene::NodeDecl* node = e.flat[static_cast<std::size_t>(e.selected)].node;
    const TrackGeom g = trackGeom(L);
    const double duration = static_cast<double>(e.totalFrames) / std::max(1.0, e.fps);
    for (std::size_t p = 0; p < node->props.size(); ++p) {
        const float rowY = g.rowY0 + L.rowH * static_cast<float>(p);
        if (static_cast<float>(y) < rowY || static_cast<float>(y) > rowY + L.rowH) continue;
        const scene::Track& tr = node->props[p].track;
        for (std::size_t k = 0; k < tr.keys.size(); ++k) {
            const double u =
                duration > 0.0 ? std::clamp(tr.keys[k].time / duration, 0.0, 1.0) : 0.0;
            const float kx = g.trackX + static_cast<float>(u) * g.trackW;
            if (std::abs(static_cast<float>(x) - kx) <= 6.0f * L.scale) {
                propIndex = p;
                keyIndex = k;
                return 1;
            }
        }
    }
    return 0;
}

ValueTarget hitTestValue(const Editor& e, const Layout& L, int x, int y) {
    ValueTarget t;
    if (e.selected < 0 || e.selected >= static_cast<int>(e.flat.size())) return t;
    const scene::NodeDecl* node = e.flat[static_cast<std::size_t>(e.selected)].node;
    const TrackGeom g = trackGeom(L);

    const auto fill = [&e, node, &t](const scene::Value& v, const scene::PropDecl& p) {
        if (v.line <= 0) return false;
        const std::size_t ln = static_cast<std::size_t>(v.line);
        t.ok = true;
        t.line = v.line;
        t.col = v.col;
        t.endCol = v.endCol;
        t.label = node->name + "." + p.key;
        t.nodeType = node->type;
        t.prop = p.key;
        t.isColor = (v.kind == scene::ValueKind::Color);
        t.text = e.src.text.substr(
            e.src.lineBegin[ln] + e.src.byteInLine(ln, v.col),
            e.src.byteInLine(ln, v.endCol + 1) - e.src.byteInLine(ln, v.col));
        return true;
    };

    std::size_t prop = 0;
    std::size_t key = 0;
    if (hitTestKey(e, L, x, y, prop, key)) {
        fill(node->props[prop].track.keys[key].value, node->props[prop]);
        return t;
    }
    for (prop = 0; prop < node->props.size(); ++prop) {
        const float rowY = g.rowY0 + L.rowH * static_cast<float>(prop);
        if (static_cast<float>(y) < rowY || static_cast<float>(y) > rowY + L.rowH) continue;
        const scene::PropDecl& p = node->props[prop];
        if (!p.track.isConstant || p.track.isExpr) return t;  // 表达式不在这里改
        if (static_cast<float>(x) < g.trackX - 40.0f * L.scale) return t;
        fill(p.track.constant, p);
        return t;
    }
    return t;
}

// ===========================================================================
// 对外：一帧的界面 + 预览
// ===========================================================================

// 折叠的视图：只剩一条标题栏。内容不画（省下来的地方给同槽的其它视图）。
void buildFoldedBar(Editor& e, const Theme& th, const Layout& L, int v, DrawList& ui) {
    const Rect r = L.viewRect[v];
    if (r.w < 4.0f || r.h < 4.0f) return;
    static const char* const kName[ViewCount] = {"文本", "画面", "节点", "数据", "控制台"};
    ui.rect(r, th.surface);
    ui.rect(Rect{r.x, r.y, r.w, 2.0f * L.scale}, th.inkDim.fade(0.10f));
    ui.text(Rect{r.x + L.textPad, r.y, r.w - 2.0f * L.textPad, r.h},
            std::string("▸ ") + kName[v] + "（已折叠，双击标题栏展开）", L.fsSmall,
            e.focus != Focus::None ? th.inkDim : th.inkDim.fade(0.8f), kLeft, kMiddle,
            th.fontBody);
}

void buildUi(Editor& e, DrawList& ui) {
    const Theme& th = themeOf(e);
    ensureContentWidth(e);   // 布局要读它：先算再 layoutFor
    const Layout L = layoutFor(e);
    ensureMetricsImpl(e);
    // **不要**在这里铺满背景：中间那块要留给场景（场景先画，界面后叠），
    // 铺一层 bg 会把场景整个盖掉 —— 第一版就这么翻的车。
    ui.clear();
    // 界面文字一律不折行：面板一窄（把文本拖到左栏 / 窗口拉小），每行都会按盒子宽折行，
    // 折出来的那半行画在**下一行**上 —— 用户看到的就是「两行字叠在一起、字被压扁」。
    // 场景的 `text` 有它自己的语义（`size` 是排版盒），所以只给界面这一层开。
    ui.setTextNoWrap(true);

    buildTopBar(e, th, L, ui);
    // 五个视图各画各的矩形（自由布局之后，谁在哪由 L.viewRect 说了算）。
    // 顺序无所谓（它们不重叠），但控制台要最后：它的上边界压在别人下面一格。
    // 折叠的视图只画一条标题栏，内容整块跳过（不然会溢出到邻居身上）。
    // **每个视图裁到自己的矩形**：改了自由布局之后，面板右边 / 下面可能什么都没有，
    // 长注释行溢出的字会直接画到邻居身上（用户截图里那种「两栏文字」就是这么来的）。
    const auto view = [&](int v) {
        if (L.viewFolded[v]) buildFoldedBar(e, th, L, v, ui);
        else if (v == ViewTree) buildTree(e, th, L, ui);
        else if (v == ViewText) buildTextView(e, th, L, ui);
        else if (v == ViewPreview) buildPreviewFrame(e, th, L, ui);
        else if (v == ViewInspector) buildInspector(e, th, L, ui);
        else if (v == ViewConsole) buildConsole(e, th, L, ui);
    };
    for (int v = 0; v < ViewCount; ++v) {
        if (!L.viewOn[v]) continue;
        const Rect r = L.viewRect[v];
        if (r.w < 2.0f || r.h < 2.0f) continue;
        ui.pushClip(r);
        view(v);
        ui.popClip();
    }
    buildSplits(e, th, L, ui);      // 分隔条压在面板边界上
    buildBottomBar(e, th, L, ui);
    if (!L.hasText && !L.hasPreview) buildEmptyMain(th, L, ui);
    buildOverlay(e, th, L, ui);
    buildDockHint(e, th, L, ui);      // 拖标题栏时的高亮
    buildFindBar(e, th, L, ui);       // 查找栏（浮层，压在最上面的正文之上）
    buildValueEditor(e, th, L, ui);   // 输入框压在行上面
    buildCompletion(e, th, L, ui);    // 补全浮层在最上层
}

void renderSceneInto(Editor& e, DrawList& out, const Layout& L) {
    out.clear();
    // 预览关着、或者折叠了，都不求值：折叠只留一条标题栏，没地方画；
    // 而且「折叠 = 不看它」应该顺便把那一帧的求值成本省下来。
    if (!L.hasPreview || L.viewFolded[ViewPreview]) return;
    const int vw = std::max(120, static_cast<int>(L.previewInner.w));
    const int vh = std::max(80, static_cast<int>(L.previewInner.h));
    e.stats.perNode.clear();
    // 场景自己也可能画到画布外面（负坐标 / 超大的 rect），所以预览也要裁 —— 否则会糊到邻居身上
    out.pushClip(L.previewInner);
    if (!evaluateFrame(e, out, vw, vh, &e.stats)) {
        out.popClip();
        return;
    }
    out.translateAll(L.previewInner.x, L.previewInner.y);
    out.popClip();
}

}  // namespace ed
}  // namespace mf
