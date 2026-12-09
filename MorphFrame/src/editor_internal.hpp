#pragma once

// ===========================================================================
// editor_internal.hpp —— 编辑器的状态，以及它的两半实现之间的约定
// ===========================================================================
//
// 编辑器拆成两个编译单元（一个两千行、一个三千行的文件没人看得下去）：
//
//   editor.cpp        窗口 / 键盘鼠标 / 文本手术 / `:` 命令 / 文件 IO / CLI 入口
//   editor_views.cpp  布局 + 五个视图的画法 + 补全浮层 + 命中测试
//
// **几何只有一份**：layoutFor() 算出来的矩形同时给「画」和「点」用，
// 所以点到的一定是画出来的东西（这是轨道视图一直以来的规矩，现在推广到全部视图）。
//
// 三条边界（改之前先读一遍）：
//
//   1. **没有时序状态。** 窗口里的一切都能由「文件 + 帧号 + 光标」重建：
//      播放头是帧号派生出来的（不是累加出来的秒数），视图开关是瞬态。
//      唯一的例外是文本缓冲区里「解析不过的那几行」—— 它还没写进磁盘。
//   2. **界面是一张 DrawList。** 和播放器的 HUD 同一条路：panel / 行 / 关键字 /
//      播放头全是 rect / roundRect / line / text。不引 UI 框架，不用 GDI 控件。
//   3. **预览不写第二份。** v1::evaluateFrame + Renderer::drawWindow，和播放器、导出同一条路。
//
// 视觉规格：纸面底 + 实心面板 + 只画横分隔线；墨色三级 + 一个强调色
// （强调色给播放头**和文本光标**——它们都是「此刻的焦点」）；数字一律等宽。
// ===========================================================================

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

#include "editor.hpp"
#include "editor_model.hpp"
#include "render/draw_list.hpp"
#include "render/renderer_d2d.hpp"
#include "scene/v1/v1_scene.hpp"
#include "theme.hpp"

namespace mf {
namespace ed {

// ===========================================================================
// 视图
// ===========================================================================
// 顺序就是顶栏小开关的顺序，也是 `:` 命令里的名字。
enum ViewKind : int {
    ViewText = 0,      // 文本编辑器（默认开，也是唯一"主"视图）
    ViewPreview,       // 画面预览
    ViewTree,          // 节点树
    ViewInspector,     // 数据面板（轨道 / 节点表 / 体检，内部有 tab）
    ViewConsole,       // 控制台（默认开：所有设置都在这儿）
    ViewCount
};

const char* viewName(int v);   // "text" / "preview" / ...（命令和 --editor-view 用）
const char* viewLabel(int v);  // "文本" / "画面" / ...（顶栏小开关上显示）
int viewFromName(const std::string& s);  // -1 = 不认识
const char* inspectorTabName(int i);     // 0 轨道 / 1 节点表 / 2 体检

// 键盘归谁。焦点是瞬态（和「选中了哪个节点」同档），不是时序状态。
enum class Focus : int { Text = 0, Preview, Console, Value, None };

// ===========================================================================
// 自由布局：停靠槽 + 分隔条
// ===========================================================================
// 布局模型故意做得很小，但真的自由：
//
//   ┌──────────── 顶栏 ────────────┐
//   │ 左栏 │      中上        │ 右栏 │   ← 三块并排（每块是一个「槽」）
//   │      ├───────────────┤      │
//   │      │      中下        │      │   ← 中列再上下切一刀
//   ├────────── 控制台 ───────────┤   ← 横跨整宽
//   ├────────── 底栏（时间轴）──────┤
//
// **任意视图可以停在任意槽里**（`:dock` 或把它的标题栏拖过去）。槽内是竖排的，
// 顺序和每一段的比例都能改（拖标题栏排序、拖槽内的缝调比例、双击标题栏折叠）。
// 这是「自由布局」的全部 —— 不做任意停靠/浮动窗口：那需要一套真正的 dock 系统，
// 而这里连控件树都没有（UI 就是一张 DrawList）。
enum DockKind : int {
    DockLeft = 0,      // 左栏
    DockRight,         // 右栏
    DockCenterTop,     // 中列上半
    DockCenterBottom,  // 中列下半
    DockConsole,       // 底部横条
    DockCount
};

const char* dockName(int d);   // "left" / "right" / "top" / "bottom" / "console"（命令用）
const char* dockLabel(int d);  // "左栏" / ...（拖拽提示上显示）
int dockFromName(const std::string& s);  // -1 = 不认识

// 四条可拖的分隔条
enum SplitKind : int { SplitLeft = 0, SplitRight, SplitConsole, SplitCenter, SplitCount };

// 槽内相邻两个视图之间的那条缝（每个槽里 n 个视图就有 n-1 条）。
// 和上面四条「全局分隔条」不是一回事：那四条改的是整栏的宽高，这些改的是同栏内部的分配。
struct SlotSeam {
    Rect rect;
    int dock = 0;
    int index = 0;  // 在槽的显示顺序里，第 index 与 index+1 个视图之间
};

// 正在拖什么（鼠标的瞬态；和「选中了哪个节点」同档，不是时序状态）
struct LayoutDrag {
    int split = -1;  // 正在拖的全局分隔条（SplitKind），-1 = 没有
    int seam = -1;   // 正在拖的槽内缝（Layout::seams 的下标），-1 = 没有
    int view = -1;   // 正在拖的视图标题栏（ViewKind），-1 = 没有
    int hover = -1;  // 鼠标悬在哪条分隔条上（只用来把线画亮 + 换光标）
    int hoverSeam = -1;  // 悬在槽内缝上（下标）
    int startX = 0;
    int startY = 0;
    int mouseX = 0;
    int mouseY = 0;
    float startValue = 0.0f;
    float startValue2 = 0.0f;  // 缝的另一半（拖的时候两边一起变）
    int dropDock = -1;         // 拖动中：鼠标现在指着哪个槽（-1 = 还在原地附近）
    int dropIndex = -1;        // 拖动中：插到那个槽的第几位（0 = 最上面）
    bool moved = false;
};

// ===========================================================================
// 模型
// ===========================================================================

struct NodeRef {
    const ed::NodeDecl* node = nullptr;
    int depth = 0;
};

// 体检的一条：行号 + 一句话（建议写在句子里，别分两列）
struct Finding {
    int line = 0;
    std::string text;
};

// 补全候选：词 + 它是什么（显示在右边，让人知道自己在补什么）
struct CompItem {
    std::string text;
    std::string note;
};

// 源码文本 + 行索引。编辑器改的是**字节区间**，不是行号：
// 要保住原样的换行（CRLF）、BOM、以及没改过的那些字节。
struct SourceText {
    std::string text;
    bool bom = false;
    // 文件用的是 CRLF 吗？**回车和跨行删除都跟它走** —— 往 CRLF 的 Windows 文件里插 LF，
    // 文件就永久变成混合换行，「改回后逐字节相同」那条验收也就废了。
    bool crlf = false;
    std::vector<std::size_t> lineBegin;  // 1 起；[0] 不用
    std::vector<std::size_t> lineEnd;    // 1 起；行尾（不含 \r\n）

    int version = 0;  // rebuild() 每调用一次就 ++：布局用它判断「最长行宽」要不要重算

    void rebuild() {
        ++version;
        lineBegin.assign(1, 0);
        lineEnd.assign(1, 0);
        std::size_t i = 0;
        for (;;) {
            const std::size_t nl = text.find('\n', i);
            std::size_t end = (nl == std::string::npos) ? text.size() : nl;
            if (end > i && text[end - 1] == '\r') --end;
            lineBegin.push_back(i);
            lineEnd.push_back(end);
            if (nl == std::string::npos) break;
            i = nl + 1;
        }
        crlf = text.find("\r\n") != std::string::npos;
    }

    // 这个文件该用的换行
    const char* eol() const { return crlf ? "\r\n" : "\n"; }

    int lineCount() const { return static_cast<int>(lineBegin.size()) - 1; }

    // 行内 1 起**码点**列 → 行内字节偏移（列超出就返回行尾）
    std::size_t byteInLine(std::size_t line, int col) const {
        if (line >= lineBegin.size()) return 0;
        const std::size_t b = lineBegin[line];
        const std::size_t e = lineEnd[line];
        std::size_t i = b;
        int cp = 1;
        while (i < e && cp < col) {
            ++i;
            while (i < e && (static_cast<unsigned char>(text[i]) & 0xC0) == 0x80) ++i;
            ++cp;
        }
        return i - b;
    }

    // 行内 1 起码点列 → 全文字节偏移
    std::size_t byteAt(int line, int col) const {
        if (line < 1 || line > lineCount()) return text.size();
        const std::size_t ln = static_cast<std::size_t>(line);
        return lineBegin[ln] + byteInLine(ln, col);
    }

    // 全文字节偏移 → (行, 码点列)，1 起
    void caretFromByte(std::size_t byte, int& line, int& col) const {
        line = 1;
        col = 1;
        std::size_t lo = 1, hi = static_cast<std::size_t>(lineCount());
        while (lo <= hi) {
            const std::size_t mid = (lo + hi) / 2;
            if (lineBegin[mid] <= byte) {
                line = static_cast<int>(mid);
                lo = mid + 1;
            } else {
                hi = mid - 1;
            }
        }
        const std::size_t ln = static_cast<std::size_t>(line);
        const std::size_t end = std::min(byte, lineEnd[ln]);
        int cp = 1;
        for (std::size_t i = lineBegin[ln]; i < end; ++i) {
            if ((static_cast<unsigned char>(text[i]) & 0xC0) != 0x80) ++cp;
        }
        col = cp;
    }

    std::string lineText(int line) const {
        if (line < 1 || line > lineCount()) return std::string();
        const std::size_t ln = static_cast<std::size_t>(line);
        return text.substr(lineBegin[ln], lineEnd[ln] - lineBegin[ln]);
    }
};

// 一次文本编辑（撤销栈里的一条）：字节区间 + 改前/改后的文本
struct EditRecord {
    std::size_t start = 0;
    std::string before;
    std::string after;
};

// 拖动关键帧的临时状态。拖动过程**不写盘**：每次移动都从 baseText 重新算一份预览，
// 松手才提交。这样中途出现解析错误也不会把文件写坏。
struct KeyDrag {
    bool active = false;
    std::size_t prop = 0;
    std::size_t key = 0;
    std::size_t start = 0;  // 源码字节区间（在 baseText 里）
    std::size_t len = 0;
    std::string before;     // 原来那段时间的文本（撤销用）
    double baseTime = 0.0;
    std::string baseText;   // 拖动开始时的完整文本（BOM 已剥）
    std::string current;    // 当前预览文本
    double currentTime = 0.0;
    bool changed = false;
    std::string hint;       // 拖不了 / 撞车时的提示（画在轨道面板标题上）
};

// 双击改值的输入框状态
struct ValueEdit {
    bool active = false;
    int line = 0;
    int col = 0;
    int endCol = 0;
    bool generated = false;          // x：生成节点属性，提交时拒绝
    std::string text;                // 正在输入的内容（UTF-8）
    std::string error;               // 上一次提交失败的原因（显示在框下面）
    std::string label;               // 「title.color」这种，让人知道在改什么
    std::vector<std::string> words;  // 候选（颜色角色 / 属性允许的名字）
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
};

// 文本编辑器的瞬态：光标 + 选区 + 滚动 + 补全浮层
//
// 选区就是**两个点**：`(anchor, caret)`，谁在前谁在后无所谓（比较时取 min/max）。
// 于是「没有选区」= anchor 和 caret 相等，不需要额外的 bool —— 少一个能对不上的状态。
struct TextState {
    int caretLine = 1;  // 1 起（活动端）
    int caretCol = 1;   // 1 起，可以等于行长 + 1（行尾）
    int anchorLine = 1; // 选区另一端；和 caret 相同 = 没有选区
    int anchorCol = 1;
    int scrollY = 0;    // 像素
    int scrollX = 0;
    // 最长一行有多宽（横向滚动条的上界）。布局要在 const 里读到它，
    // 所以由布局自己惰性算 + 缓存：文本一改（src.version 变）才重算一次。
    mutable float contentW = 0.0f;
    mutable int contentWVersion = -1;
    int goalCol = -1;   // 上下移动时保持的目标列
    bool dragging = false;  // 正在用鼠标拖选（和底栏拖播放头的 `Editor::dragging` 不是一回事）

    bool hasSelection() const { return anchorLine != caretLine || anchorCol != caretCol; }
    void clearSelection() {
        anchorLine = caretLine;
        anchorCol = caretCol;
    }

    bool comp = false;         // 补全浮层开着？
    int compLine = 0;          // 被替换区间的起点（行 / 码点列），
    int compCol = 0;           //   起点 = 光标 - 前缀长度
    std::string compPrefix;    // 已经打出来的前缀
    std::vector<CompItem> items;
    int compSel = 0;
    int compScroll = 0;
};

// 查找栏：`Ctrl+F` 打开。查询串一改就重算匹配（纯子串，不解析正则）；
// 智能大小写：全小写的查询不区分大小写，带大写就区分 —— 找一个名字时不用切开关。
struct FindState {
    bool open = false;
    bool focused = false;  // 查询框有焦点：打进来的字进 query；没焦点就进正文
    std::string query;
    std::vector<std::pair<std::size_t, std::size_t>> hits;  // 字节区间 [from, to)
    int current = -1;   // 当前是第几个（-1 = 还没定位）
    bool valid = false; // hits 和 (query, 文本) 对得上吗
    // 打开查找栏那一刻的光标字节。**边打字边定位用它当起点**：
    // 每打一个字都从「当前选中项的末尾」重新往后找的话，打三个字就往下跳了三处。
    std::size_t origin = 0;
};

// 控制台：一行输入 + 若干行输出 + 历史
struct ConsoleState {
    std::string input;
    int caret = 0;                   // 输入行的字节位置
    std::vector<std::string> output;  // 只留最后 200 行
    std::vector<std::string> history;
    int histPos = -1;
};

struct Editor {
    // ---- 场景与渲染 ----
    Renderer renderer;
    // 视图模型（轨道 / 节点表 / 体检 / 节点树在这上面读）。**不是**求值用的那一份：
    // 预览求值只认下面那棵 v1 语法树（和播放器 / 导出同一条路）。
    ed::SceneDecl scene;
    // v1 语法树 + 折好的帧表（§6 的键在加载时折成常量）。PreparedScene 里存的是
    // 「指向 v1Scene 的指针」，所以这两份**必须**是成员、而且每次重新解析都要成对换掉 ——
    // 换成局部变量就是悬空指针（播放器那边踩过这条，见 player.cpp 的注释）。
    v1::Scene v1Scene;
    v1::PreparedScene v1Prepared;
    std::string path;
    bool isX = false;  // 打开的是 .xmfscene：文本照常编辑，数据面板里生成节点只读
    std::vector<NodeRef> flat;  // 前序遍历（只读视图）
    int selected = -1;
    int treeScroll = 0;

    // ---- 视图与焦点 ----
    bool view[ViewCount] = {true, false, false, false, true};
    Focus focus = Focus::Text;
    int tab = 0;  // inspector：0 轨道 / 1 节点表 / 2 体检
    int tableScroll = 0;
    float uiScale = 1.0f;  // 界面缩放（DPI 初值，`:zoom` 可改）

    // ---- 数据面板 ----
    ed::EvalStats stats;         // 当前帧的统计（节点表用，求值时顺手记）
    std::vector<Finding> findings;  // 体检结果（重新加载时重算）

    // ---- 帧开销热条（增量采样：每个心跳算一个点，开窗不卡）----
    std::vector<long long> heat;  // -1 = 还没算
    int heatStep = 1;
    int heatNext = 0;

    // ---- 输入法组合串 ----
    // 输入法给的是 UTF-16，我们存成 UTF-8 直接画在光标处（自绘，所以组合串能跟着光标走）。
    // 组合串本身**不进正文**；最终结果在 WM_IME_COMPOSITION 里一次落进去。
    std::string imeText;
    int imeCaret = 0;  // 组合串内部的光标（UTF-16 下标；0 = 不显示）
    bool imeActive = false;
    // 已经落进正文、但系统**可能还会补一条 WM_CHAR** 的那几个字（UTF-8）。
    // 系统补来的那一条对得上就丢掉，对不上说明是用户真打的字，照常插入。
    std::string imeEcho;
    unsigned long long imeEchoAt = 0;

    // ---- 文本（工作区）----
    SourceText src;
    std::string savedText;   // 上一次写盘的文本（判断 `*` 用）
    bool dirty = false;      // 有解析不过、还没写盘的内容
    std::vector<EditRecord> undoStack;
    std::vector<EditRecord> redoStack;  // 撤销时把反向记录压进来（Ctrl+Y）
    TextState text;
    FindState find;
    std::vector<ed::Token> tokens;  // 词法结果（着色 + 补全词表用）
    bool tokensDirty = true;

    // 等宽字体的字宽（画的时候算一次，命中测试和光标定位也用它）。
    // 不存这个就只能每段都去 CreateTextLayout —— 一帧几百次，白给。
    float monoAdv = 0.0f;
    float monoWide = 0.0f;
    float monoSize = 0.0f;
    std::string monoFont;

    // ---- 拖 / 双击改值 ----
    KeyDrag drag;
    ValueEdit ve;

    // ---- 自由布局：每个视图停在哪、四条尺寸（0 = 用默认公式，见 computeLayout）----
    DockKind dock[ViewCount] = {DockCenterTop, DockCenterBottom, DockLeft, DockRight, DockConsole};
    float dockLeftW = 0.0f;      // 逻辑像素（乘 uiScale 才是设备像素）
    float dockRightW = 0.0f;
    float dockConsoleH = 0.0f;
    float dockCenterSplit = 0.0f;  // 中列上下比例，0 = 默认 0.52
    // 槽内：显示顺序 + 每一段的比例（逻辑像素，layout 里按总和归一）+ 折叠
    // 顺序存的是视图下标（ViewKind），**只存「有顺序的槽」**；查的时候缺的按 ViewKind 补在后面，
    // 这样「新开一个视图」不需要任何同步代码，也不会因为忘了登记而消失。
    std::vector<int> slotOrder[DockCount];
    float viewWeight[ViewCount] = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
    bool viewFolded[ViewCount] = {false, false, false, false, false};
    LayoutDrag layoutDrag;
    // 横向滚动条的拖动（文本面板底部）：文档里的长注释行常常比面板宽
    bool hbarDrag = false;
    int hbarStartX = 0;
    int hbarStartScroll = 0;

    // ---- 控制台 ----
    ConsoleState con;

    // ---- 主题 ----
    std::vector<const Theme*> themes;
    int themeIndex = 0;

    // ---- 时间：全部由帧号派生（不是「播放了多久」这种状态）----
    double fps = 60.0;
    long long totalFrames = 1;
    long long frame = 0;
    bool playing = false;
    unsigned long long playStartMs = 0;   // 起播那一刻的时钟
    long long playStartFrame = 0;         // 起播那一刻的帧号
    bool dragging = false;                // 拖底部进度条

    // ---- 状态串 ----
    std::string loadError;   // 读/写文件失败
    std::string parseError;  // 文本解析错误（中文，带行号）
    int errorLine = 0;       // 出错位置（结构化）：点横幅 / 体检行就跳到这儿
    int errorCol = 0;
    std::string evalError;   // 求值错误
    std::string gfxError;    // 渲染设备错误
    std::wstring title;
    int drawW = 1600;
    int drawH = 900;
    bool painted = false;
    // 无头截图：只画，不写盘（截一张图不该改动被截的文件）
    bool readOnly = false;
};

// ===========================================================================
// 布局：一份几何，画和点共用
// ===========================================================================

// 当前主题（找不到就兜底）
const Theme& themeOf(const Editor& e);

struct Layout {
    int w = 0;
    int h = 0;
    float scale = 1.0f;

    // 度量（全部已经乘过 scale）
    float margin = 14.0f;
    float rowH = 22.0f;         // 表格行高
    float lineH = 18.0f;        // 文本行高
    float panelHeader = 26.0f;
    float topBar = 34.0f;
    float bottomBar = 92.0f;
    float consoleLine = 19.0f;
    float gutterW = 46.0f;      // 文本行号槽
    float textPad = 8.0f;

    float fsTitle = 15.0f;
    float fsBody = 13.0f;
    float fsSmall = 12.0f;
    float fsTiny = 11.0f;
    float fsMono = 14.0f;  // 代码字号比正文大一号：这是主视图

    // 区域（**旧名字保留**：各视图的画法只认「我自己的矩形」，不知道自己在哪个槽里；
    // 这样从固定三栏改成自由布局，五个 build 函数一行都不用改）
    Rect top;
    Rect bottom;
    Rect console;
    Rect tree;
    Rect inspector;
    Rect main;  // 中列（错误浮层、空态用它）
    Rect text;
    Rect preview;
    bool hasText = false;
    bool hasPreview = false;
    bool hasTree = false;
    bool hasInspector = false;
    bool hasConsole = false;

    // 预览里那圈边框（画和点共用）
    Rect previewInner;

    // ---- 自由布局 ----
    Rect slot[DockCount];              // 五个槽的矩形
    Rect viewRect[ViewCount];          // 每个视图最终的矩形
    bool viewOn[ViewCount] = {};       // 这个视图现在开着吗
    bool viewFolded[ViewCount] = {};   // 折叠了（只剩一条标题栏）
    int viewIndex[ViewCount] = {};     // 在槽内的显示序号（-1 = 不在任何槽里）
    int slotViews[DockCount] = {};     // 每个槽里有几个视图（含折叠的）
    Rect split[SplitCount];            // 四条全局分隔条的可点区域
    bool splitOn[SplitCount] = {};     // 这条分隔条现在有没有意义（两侧都有东西）
    float centerSplit = 0.52f;         // 中列上下比例（实际用到的值）
    std::vector<SlotSeam> seams;       // 槽内相邻视图之间的缝（每个槽 n-1 条）
    Rect findBar;                      // 查找栏（文本面板顶部，打开时才有）
    bool findOn = false;
    Rect hScroll;                      // 横向滚动条（内容比面板宽时才有）
    bool hScrollOn = false;
    Rect errorBanner;                  // 错误横幅（点它跳到出错那一行）
    bool errorOn = false;
};

Layout layoutFor(const Editor& e);

// 顶栏那排视图小开关的矩形（i 是 ViewKind）
Rect chipRect(const Layout& L, int chip);
int chipAt(const Layout& L, int x, int y);
// inspector 顶部的 tab（0/1/2）
int tabAt(const Layout& L, int x, int y);

// ---- 自由布局的命中（画和点共用同一份几何）----
int splitAtPoint(const Layout& L, int x, int y);   // -1 / SplitKind
int seamAtPoint(const Layout& L, int x, int y);    // -1 / Layout::seams 下标
// 拖标题栏时：落在哪个槽（松手时用它）
int dockAtPoint(const Layout& L, int x, int y);
int dropIndexAt(const Layout& L, int x, int y, int dock, int movingView);
// 拖拽提示框：空槽的 slot 是 0 宽 0 高（不占位置），提示要另算一个示意框，
// 否则「拖到空着的左/右栏」屏幕上毫无反应 —— 看着像不允许拖过去。
Rect slotHintRect(const Layout& L, int dock);
// 体检列表第 y 像素落在哪一条（-1 = 没有）—— 点一行跳到那一行
int findingAt(const Editor& e, const Layout& L, int y);
// 最长一行多宽（横向滚动条的上界）：按文本版本缓存，文本没变就不重扫
void ensureContentWidth(Editor& e);
// 槽内显示顺序（纯查询：顺序表里没有的按 ViewKind 补在后面）
std::vector<int> slotViewsInOrder(const Editor& e, int dock);
// 鼠标是不是在某视图的标题栏上（拖动把手）。控制台没有标题栏。
bool viewTitleAt(const Editor& e, const Layout& L, int x, int y, int& view);
// 文本光标在屏幕（设备像素）上的矩形。输入法要用它摆组合串 / 候选窗；
// 自绘的组合串也画在这里。false = 文本视图看不见（没焦点 / 折叠 / 关着）。
bool caretRect(Editor& e, const Layout& L, Rect& out);

// ===========================================================================
// 界面：纯函数（给定模型 + 尺寸 → DrawList）
// ===========================================================================
// buildUi 要量文字的宽度（文本视图的着色分段、光标 x），所以拿的是 Renderer 的
// 非 const 引用 —— 界面层多用了一个现成能力，渲染端一行没改。
void buildUi(Editor& e, DrawList& ui);

// 把场景画进预览那块矩形：按预览尺寸求值，再整体平移过去。
// 预览关掉时就什么都不画（返回空表），不另外跑一遍求值。
void renderSceneInto(Editor& e, DrawList& out, const Layout& L);

// 文字度量缓存（等宽字体的字宽）：画和点共用。切主题 / 改缩放时自动重算。
void ensureMetrics(Editor& e);

// 光标留在可见范围里（滚动是跟着光标走的；横向也一样 —— 否则长行的光标会跑出面板）
void ensureCaretVisible(Editor& e, const Layout& L);

// 只夹到合法范围、不跟着光标（滚轮用：滚轮不应该被光标拽回去）
void clampTextScroll(Editor& e, const Layout& L);

// 文本区的可见宽度 / 横向滚动的上界。三处（滚轮、拖滚动条、光标跟随）必须用同一份，
// 不然「能滚到哪里」就会各说各话：以前 Shift+滚轮按 8000px 硬夹，
// 一滚就把正文滚出屏幕，屏幕上只剩空白 —— 用户看到的就是「文件没了」。
float textVisibleWidth(const Layout& L);
float textMaxScrollX(Editor& e, const Layout& L);
// 横向滚动条的滑块（画和拖共用一份几何，不然拖着拖着滑块就跑掉了）
Rect hScrollThumb(const Editor& e, const Layout& L);

// ===========================================================================
// 命中测试（和画法共用 trackGeom / textGeom 这些几何）
// ===========================================================================
bool textHitTest(Editor& e, const Layout& L, int x, int y, int& line, int& col);
int hitTestTree(const Editor& e, const Layout& L, int y);
bool consoleHitTest(const Layout& L, int x, int y);
int hitTestKey(const Editor& e, const Layout& L, int x, int y, std::size_t& propIndex,
               std::size_t& keyIndex);

struct ValueTarget {
    bool ok = false;
    int line = 0;
    int col = 0;
    int endCol = 0;
    bool generated = false;  // x：来自 repeat / template / inherit
    std::string label;
    std::string text;
    std::string nodeType;  // 查候选名字用
    std::string prop;
    bool isColor = false;
};
ValueTarget hitTestValue(const Editor& e, const Layout& L, int x, int y);

// ===========================================================================
// 模型层的小工具（editor.cpp 里实现；两个 TU 都用）
// ===========================================================================
std::string countText(long long n);
// 关键帧时间写成源码里的样子：`0.5` / `1.25` / `2`（去掉多余的 0）
std::string formatTime(double t);
// 值的摘要（只读视图用；别和 scene 层的 describeValue 混）
std::string valueText(const ed::Value& v);
void flattenNodes(const std::vector<ed::NodeDecl>& nodes, int depth, std::vector<NodeRef>& out);
long long trackCount(const ed::SceneDecl& scene, long long* keys);
long long cmdsOf(const Editor& e, const ed::NodeDecl* node);

// 换一份场景：v1 语法树搬进 e.v1Scene，再折一遍帧表（先搬再折 —— PreparedScene 里
// 存的是指向 v1Scene 的指针）。解析失败时不要调它：失败要保持上一版能跑的。
void adoptScene(Editor& e, v1::Scene&& scene);

// 求值当前帧（预览、导出、统计共用同一条路）。失败时写 e.evalError。
// 这条就是播放器 / 导出那条：v1::evaluateFrame + 宿主的颜色角色 + 真字宽。
bool evaluateFrame(Editor& e, DrawList& out, int widthPx, int heightPx,
                   ed::EvalStats* stats = nullptr);

// 热条采样：算一个点。返回 true = 还有下一个。
bool stepHeat(Editor& e);
void resetHeat(Editor& e);

}  // namespace ed
}  // namespace mf
