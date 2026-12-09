#pragma once

// ===========================================================================
// editor_model.hpp —— 编辑器的视图模型（**不是**场景语言）
// ===========================================================================
//
// 编辑器的五个视图（轨道 / 节点表 / 体检 / 节点树 / 数据面板）看的不是 v1 的语法树，
// 而是这一套「值 + 轨道 + 节点」的扁平模型：视图只关心「这个属性有几个关键帧、
// 值是什么、源码在哪一行」，不关心 v1 的属性表怎么分组、表达式怎么求值。
//
// 这层和场景语言**没有关系**，只在编辑器里成立：
//
//   · 往里填的是 `ed::parseForEditor()`（v1 解析 → 链接 → 这里的东西）；
//   · 往外读的只有编辑器自己（`editor.cpp` / `editor_views.cpp`）；
//   · 求值不走这里 —— 预览、导出、播放器都是 `v1::evaluateFrame`。
//
// 来历（别误读成「v0.2 复活」）：这些 struct 原先是 `scene/scene_types.hpp` 里
// v0.2 场景语言的那一份，第 2 段把视图搬到 v1 之后，视图还在读它们的**形状**。
// 第 3 段删 v0.2 前端时，把视图真的要用的那几个挑出来、改名成 `ed::`（原来是
// `scene::`）、搬到这里；v0.2 解析器和求值器那份随 `scene_*` 一起删了。
// 所以这里**没有**解析 / 链接 / 求值能力，只有数据。
//
// 没搬过来的（原 `scene_types.hpp` 的余下部分，都只服务 v0.2 前端）：
//
//   · `FontRole` —— 视图模型里没有字体这一格：v1 的 `type.font` 是枚举词，
//     落在 `Value{Word, "body"}` 里；字体角色是求值层的宿主契约（`v1::HostStyle`）。
//   · `parseColorRole` / `roleColor` / `*RoleList` —— 解析与主题映射，编辑器不用
//     （编辑器只把角色名显示出来，不换算成色值）。
//   · `Sample` / `sampleAt` / `easeU` / `parseEase` / `easeName` —— 采样与求值。
//   · `TextVars` / `expandTextTemplate` —— `format` 文字模板（v0.2 的求值期特性）。
//   · 诊断排版 `sourceLineFor` / `formatDiag` —— v1 有自己的 `v1::formatDiagnostic`
//     （带源窗口），编辑器只留这里那个 `Diag` 装词法错误。
//
// 也没搬的几个**字段**（在编辑器里永远为空，会骗下一个人）：
//
//   · `NodeDecl::formula` / `Track::expr` —— 依赖已删的 `scene_formula` / `scene_expr`；
//     表达式在视图模型里只是一个布尔（见下面 `Track::isExpr`）。
//   · `NodeDecl::expandNote` —— 只有 x 层的 `repeat` 展开会写它，v1 没有 repeat。
//   · `SceneDecl::lines` —— v0.2 报错时贴原文用；v1 的诊断自带源窗口。
//   · `SceneDecl::props` —— v0.2 的根属性表；v1 的 `global.canvas` / `duration`
//     已经被适配层折进下面两个字段，这一格没人写也没人读。
// ===========================================================================

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "render/draw_list.hpp"  // Vec2 / Color：值里存的就是这两种

namespace mf {
namespace ed {

// ===========================================================================
// 主题角色
// ===========================================================================
// 场景里不写色值，写「角色名」（`fg` / `accent` …），线宽写 `hair` / `body` / `heavy`。
// 视图只做两件事：把角色名显示出来、判断有没有写。**不换成色值** —— 那是渲染层的事
// （`roleColor` 留在 v0.2 那份里一起删了）。
enum class ColorRole : int { None = -1, Bg = 0, Ink, InkDim, Accent, Accent2, Surface };
enum class WidthRole : int { None = -1, Hair = 0, Body, Heavy };

inline const char* colorRoleName(ColorRole r) {
    switch (r) {
        case ColorRole::Bg: return "bg";
        case ColorRole::Ink: return "ink";
        case ColorRole::InkDim: return "inkDim";
        case ColorRole::Accent: return "accent";
        case ColorRole::Accent2: return "accent2";
        case ColorRole::Surface: return "surface";
        default: return "";
    }
}

inline const char* widthRoleName(WidthRole r) {
    switch (r) {
        case WidthRole::Hair: return "hair";
        case WidthRole::Body: return "body";
        case WidthRole::Heavy: return "heavy";
        default: return "";
    }
}

// ===========================================================================
// 值
// ===========================================================================
// 视图里一个值只有五种形态。颜色和线宽存的是**角色**（加上一份算好的 rgb / 数值），
// 因为显示的是作者写的那个词，不是它算出来的色值。
struct NumRef {
    WidthRole role = WidthRole::None;
    double value = 0.0;
};

struct ColorRef {
    ColorRole role = ColorRole::None;
    Color rgb{};
};

enum class ValueKind : std::uint8_t { Number, Vec2, Color, Text, Word };

struct Value {
    ValueKind kind = ValueKind::Number;
    NumRef number{};
    Vec2 vec{};
    ColorRef color{};
    // Text：字符串字面量；Word：不带引号的标识符（`on` / `left` / `fg` / `mono` …）。
    // 区别只在于「有没有引号」和「是不是颜色角色」，显示与改值都按它选候选。
    std::string text;
    // 源码里这个值的位置（双击改值用：只替换这一段）。列按码点，闭区间。
    int line = 0;
    int col = 0;
    int endCol = 0;
};

// ===========================================================================
// 缓动
// ===========================================================================
// 只存名字，不算曲线：曲线的实现（`easeU`）在求值层，视图模型不需要。
enum class Ease : int { Linear = 0, In, Out, InOut };

// ===========================================================================
// 轨道
// ===========================================================================
struct Keyframe {
    double time = 0.0;  // 秒
    double over = 0.0;  // 到下一个关键帧的时长（源码里写了 `over` 才有）
    bool timeSet = false;
    bool overSet = false;
    Ease ease = Ease::Linear;
    Value value;
    int line = 0;
    // 源码里 `@` 后面那段时间的**位置**（拖动关键帧时只替换这一段）
    int timeLine = 0;         // 1 起
    int timeCol = 0;          // 1 起，按码点
    int timeEndCol = 0;       // 闭区间，按码点（表达式也能整段换掉）
    bool timeLiteral = true;  // 时间是纯数字？表达式（`@t1` / `@1 + 0.5`）不给拖
    // `over 时长` 的位置（改时长用；和 time 一样是闭区间、按码点）
    int overLine = 0;
    int overCol = 0;
    int overEndCol = 0;
    bool overLiteral = false;
};

struct Track {
    bool isConstant = true;
    // 第三种来源：表达式。视图只把它当**布尔**用（显示「表达式 · 源码第 N 行」）——
    // 全项目没有「把表达式格式化成文本」的函数，所以这里**不存表达式树**
    // （第 2 段实测的结论，见 design\v1-spec-gaps.md 的 M1 第 2 条）。
    bool isExpr = false;
    Value constant;
    std::vector<Keyframe> keys;  // isConstant == false 时：time 升序
    int line = 0;
};

struct PropDecl {
    std::string key;  // v1 的**完整属性路径**（`paint.color` / `stack.alpha`）
    Track track;
    int line = 0;
    int col = 0;
    bool generated = false;  // x：来自 repeat / template / inherit，数据面板不给改
};

struct NodeDecl {
    std::string type;
    std::string name;  // v1 的节点名（匿名 `global` 的默认名也是 `global`）
    int line = 0;
    int col = 0;
    bool generated = false;  // x：repeat / template / inherit 展开出来的
    std::vector<PropDecl> props;
    std::vector<NodeDecl> children;
    int order = 0;  // 展平后的声明顺序（稳定排序的最后一个键）
};

struct SceneDecl {
    std::string path;
    double canvasW = 1920.0;
    double canvasH = 1080.0;
    std::vector<NodeDecl> children;
    int nodeCount = 0;
    double explicitDuration = -1.0;  // 源码里写了 `global.duration`？负数 = 没写
    double duration = 0.0;           // 生效的时长（显式优先，否则取最晚的轨道结束）
};

// ===========================================================================
// 一帧的统计（节点表用）
// ===========================================================================
// DrawList 是一张扁平的指令表，指令**不带节点身份**，所以「谁把这一帧撑大了」
// 只能在这一层顺手记一笔。
//
// **注意**：v1 的求值只给总数，`perNode` 现在恒为空（逐节点归因没接）——
// 节点表按「没有归因」显示（标题写明、每行 `—`），不假装每个节点都是 0 条。
struct EvalStats {
    long long totalCommands = 0;
    std::vector<std::pair<const NodeDecl*, long long>> perNode;
};

// ===========================================================================
// 词法（编辑器那一套 token 形状）
// ===========================================================================
// 编辑器**没有第二套词法**：`ed::tokenizeForEditor()` 把 v1 lexer 的 token 映射成
// 这个形状（见 editor_scene.cpp）。这里只按 kind 上色，不带 v1 的语义。
enum class TokKind : std::uint8_t {
    End,
    Newline,
    Ident,
    Number,
    String,
    Color,
    LBrace,
    RBrace,
    LParen,
    RParen,
    LBracket,
    RBracket,
    Comma,
    Colon,
    Dot,
    At,
    Arrow,
    Equals,
    EqEq,
    Ne,
    Lt,
    Le,
    Gt,
    Ge,
    Plus,
    Minus,
    Star,
    Slash,
    Percent,
};

struct Token {
    TokKind kind = TokKind::End;
    std::string text;  // Ident 的名字 / String 的内容 / Number 的原始字面量
    double number = 0.0;
    int line = 1;
    int col = 1;  // 按**码点**数，不是字节（报错的 ^ 要对齐）
};

// 一条词法错误（只有「我切到一半切不动了」这种，解析 / 链接的报错在 v1 那边）
struct Diag {
    int line = 0;  // 1 起；0 = 没有位置
    int col = 0;
    std::string message;
    std::string hint;

    bool empty() const { return message.empty(); }
};

}  // namespace ed
}  // namespace mf
