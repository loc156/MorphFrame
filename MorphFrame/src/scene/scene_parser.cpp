// ===========================================================================
// scene_parser.cpp —— 语法分析 + 链接
// ===========================================================================
//
// 语法是**面向行**的（这是 docs/language-syntax.md 定下的形状，不是偷懒）：
//   · 一行一条语句，换行是语句的结束符。
//   · `{` 必须是这一行的最后一个字符，`}` 必须独占一行。
//   · 属性行以 `.` 开头；节点行以类型关键字开头。两者在词法上就分开了。
//
// 这样做的代价是「一行不能塞两条语句」，换来的是报错永远能指到一行上，
// 以及一个长文件不会读成一堵墙（scene-model §17.3 的五种视觉纹理）。
// ===========================================================================

#include "scene_parser.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <unordered_map>
#include <unordered_set>

#include "scene_lexer.hpp"
#include "text_util.hpp"

namespace mf {
namespace scene {
namespace {

// ===========================================================================
// 属性表（类型 → 属性 → 值类型）
// ===========================================================================
enum class PType : std::uint8_t {
    Number,
    Vec2,
    Scale,
    Color,
    Text,
    Word,
    Width,
    Font,
    Flag,
    // 只能是表达式（curve 的 x / y：它们是 `u` 的函数，不是时间的轨道）
    ExprOnly,
};

struct PropSpec {
    const char* name;
    PType type;
    const char* const* words;  // Word / Flag 的合法取值
    int wordCount;
    bool required;
};

const char* const kLayerWords[] = {"back", "main", "front"};
const char* const kFlagWords[] = {"on", "off"};
const char* const kBleedWords[] = {"on", "off", "auto"};
const char* const kAlignWords[] = {"left", "center", "right"};
const char* const kValignWords[] = {"top", "middle", "bottom"};
const char* const kAxisWords[] = {"x", "y"};
const char* const kFnWords[] = {"sin", "cos"};
const char* const kFontWords[] = {"body", "mono"};
const char* const kArrowWords[] = {"none", "end", "start", "both"};
// 文字锚点：box 的哪个点落在节点位置上。两段式（`right-middle`）比两个属性好写。
const char* const kAnchorWords[] = {
    "left-top",    "left-middle",    "left-bottom",
    "center-top",  "center-middle",  "center-bottom",
    "right-top",   "right-middle",   "right-bottom"};
// 尺寸线的端点样式：刻度 / 箭头 / 什么都不画
const char* const kDimStyleWords[] = {"tick", "arrow", "none"};
// particles 的笔形：实心点 / 径向光斑（观赏性那条线用 glow）
const char* const kParticleShapeWords[] = {"dot", "glow"};

// `let` 的名字规则和内置量（表达式里已经占用的名字不能再当 let）
bool isIdentName(const std::string& s) {
    if (s.empty()) return false;
    const unsigned char first = static_cast<unsigned char>(s[0]);
    if (!((first >= 'A' && first <= 'Z') || (first >= 'a' && first <= 'z') || first == '_')) {
        return false;
    }
    for (const char c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (!((u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || (u >= '0' && u <= '9') ||
              u == '_')) {
            return false;
        }
    }
    return true;
}

bool isBuiltinVar(const std::string& s) {
    static const char* const names[] = {"t", "frame", "fps", "pi", "tau", "e", "u", "true", "false"};
    for (const char* n : names) {
        if (s == n) return true;
    }
    return false;
}

template <std::size_t N>
constexpr int countOf(const char* const (&)[N]) {
    return static_cast<int>(N);
}

// 所有节点共用的属性（变换 / 层次 / 可见性）。
// `size` 不在这里：group 没有包围盒，line 用 from/to。
std::vector<PropSpec> baseProps() {
    std::vector<PropSpec> p;
    p.push_back({"at", PType::Vec2, nullptr, 0, false});
    p.push_back({"alpha", PType::Number, nullptr, 0, false});
    p.push_back({"rot", PType::Number, nullptr, 0, false});
    p.push_back({"scale", PType::Scale, nullptr, 0, false});
    p.push_back({"pivot", PType::Vec2, nullptr, 0, false});
    p.push_back({"layer", PType::Word, kLayerWords, countOf(kLayerWords), false});
    p.push_back({"z", PType::Number, nullptr, 0, false});
    p.push_back({"visible", PType::Flag, kFlagWords, countOf(kFlagWords), false});
    p.push_back({"bleed", PType::Word, kBleedWords, countOf(kBleedWords), false});
    return p;
}

std::vector<PropSpec> withBox(std::vector<PropSpec> own) {
    std::vector<PropSpec> p = baseProps();
    p.push_back({"size", PType::Vec2, nullptr, 0, true});
    for (const PropSpec& s : own) p.push_back(s);
    return p;
}

struct TypeEntry {
    std::vector<PropSpec> props;
    bool reserved = false;
    const char* note = nullptr;
};

const std::vector<std::string>& implementedTypeNames() {
    static const std::vector<std::string> names = {"group",     "rect", "roundrect", "ellipse",
                                                   "line",      "text", "curve",     "grid",
                                                   "ticks",     "plot", "dim",       "angle",
                                                   "math",      "glow", "particles"};
    return names;
}

const std::vector<std::string>& reservedTypeNames() {
    static const std::vector<std::string> names = {"field"};
    return names;
}

const std::unordered_map<std::string, TypeEntry>& typeTable() {
    static const std::unordered_map<std::string, TypeEntry> table = [] {
        std::unordered_map<std::string, TypeEntry> t;

        t["group"] = TypeEntry{baseProps(), false, nullptr};

        {
            std::vector<PropSpec> own;
            own.push_back({"fill", PType::Color, nullptr, 0, false});
            own.push_back({"stroke", PType::Color, nullptr, 0, false});
            own.push_back({"width", PType::Width, nullptr, 0, false});
            t["rect"] = TypeEntry{withBox(own), false, nullptr};
        }
        {
            std::vector<PropSpec> own;
            own.push_back({"radius", PType::Number, nullptr, 0, true});
            own.push_back({"fill", PType::Color, nullptr, 0, false});
            t["roundrect"] = TypeEntry{withBox(own), false, nullptr};
        }
        {
            std::vector<PropSpec> own;
            own.push_back({"fill", PType::Color, nullptr, 0, false});
            own.push_back({"stroke", PType::Color, nullptr, 0, false});
            own.push_back({"width", PType::Width, nullptr, 0, false});
            t["ellipse"] = TypeEntry{withBox(own), false, nullptr};
        }
        {
            std::vector<PropSpec> p = baseProps();
            p.push_back({"from", PType::Vec2, nullptr, 0, true});
            p.push_back({"to", PType::Vec2, nullptr, 0, true});
            p.push_back({"color", PType::Color, nullptr, 0, false});
            p.push_back({"width", PType::Width, nullptr, 0, false});
            p.push_back({"dash", PType::Vec2, nullptr, 0, false});
            p.push_back({"arrow", PType::Word, kArrowWords, countOf(kArrowWords), false});
            p.push_back({"arrow-size", PType::Number, nullptr, 0, false});
            t["line"] = TypeEntry{p, false, nullptr};
        }
        {
            // 参数曲线：x / y 是 `u`（0..1）的表达式，每帧重算点集。
            std::vector<PropSpec> p = baseProps();
            p.push_back({"x", PType::ExprOnly, nullptr, 0, true});
            p.push_back({"y", PType::ExprOnly, nullptr, 0, true});
            p.push_back({"samples", PType::Number, nullptr, 0, false});
            p.push_back({"progress", PType::Number, nullptr, 0, false});
            p.push_back({"color", PType::Color, nullptr, 0, false});
            p.push_back({"width", PType::Width, nullptr, 0, false});
            p.push_back({"cursor", PType::Number, nullptr, 0, false});
            p.push_back({"cursor-size", PType::Number, nullptr, 0, false});
            p.push_back({"cursor-color", PType::Color, nullptr, 0, false});
            p.push_back({"cursor-hole", PType::Number, nullptr, 0, false});
            t["curve"] = TypeEntry{p, false, nullptr};
        }
        {
            std::vector<PropSpec> own;
            own.push_back({"text", PType::Text, nullptr, 0, false});
            own.push_back({"format", PType::Text, nullptr, 0, false});
            own.push_back({"value", PType::Number, nullptr, 0, false});
            own.push_back({"font-size", PType::Number, nullptr, 0, false});
            own.push_back({"color", PType::Color, nullptr, 0, false});
            own.push_back({"font", PType::Font, kFontWords, countOf(kFontWords), false});
            own.push_back({"align", PType::Word, kAlignWords, countOf(kAlignWords), false});
            own.push_back({"valign", PType::Word, kValignWords, countOf(kValignWords), false});
            own.push_back({"anchor", PType::Word, kAnchorWords, countOf(kAnchorWords), false});
            // text 是唯一允许省略 size 的节点：省了就按实测文字尺寸画（见 draw_list 的 autoSize）。
            // 标签要「贴在某个点旁边」正是靠这个 + anchor。
            std::vector<PropSpec> p = baseProps();
            p.push_back({"size", PType::Vec2, nullptr, 0, false});
            for (const PropSpec& s : own) p.push_back(s);
            t["text"] = TypeEntry{p, false, nullptr};
        }
        {
            // glow：一团光（径向渐变，中心是 color，到 radius 处完全透明）。
            // 「观赏性」那条线的基本笔刷：黑底上叠几层就是发光/光晕。
            std::vector<PropSpec> p = baseProps();
            p.push_back({"radius", PType::Number, nullptr, 0, true});
            p.push_back({"color", PType::Color, nullptr, 0, false});
            t["glow"] = TypeEntry{p, false, nullptr};
        }
        {
            // particles：每帧按 `idx` 求值 N 个点（封闭节点）。**不积分、不记上一帧** ——
            // 位置是 f(idx, t)，所以拖进度条仍然随便拖。x / y / size / fade 是 `idx` 的
            // 表达式（必须写表达式，写常量会报错）。
            std::vector<PropSpec> p = baseProps();
            p.push_back({"count", PType::Number, nullptr, 0, true});
            p.push_back({"x", PType::Number, nullptr, 0, true});
            p.push_back({"y", PType::Number, nullptr, 0, true});
            p.push_back({"dot-size", PType::Number, nullptr, 0, false});
            p.push_back({"fade", PType::Number, nullptr, 0, false});
            p.push_back({"shape", PType::Word, kParticleShapeWords, countOf(kParticleShapeWords),
                         false});
            p.push_back({"color", PType::Color, nullptr, 0, false});
            p.push_back({"trail", PType::Number, nullptr, 0, false});
            p.push_back({"trail-dt", PType::Number, nullptr, 0, false});
            p.push_back({"trail-fade", PType::Number, nullptr, 0, false});
            t["particles"] = TypeEntry{p, false, nullptr};
        }
        {
            // dim：尺寸标注。两端点 → 尺寸线 + 端点刻度/箭头 + 居中标签。
            // 教科书里「这一段有多长」的那个画法，以前只能拿 line + text 手拼。
            std::vector<PropSpec> p = baseProps();
            p.push_back({"from", PType::Vec2, nullptr, 0, true});
            p.push_back({"to", PType::Vec2, nullptr, 0, true});
            p.push_back({"style", PType::Word, kDimStyleWords, countOf(kDimStyleWords), false});
            p.push_back({"gap", PType::Number, nullptr, 0, false});
            p.push_back({"tick-length", PType::Number, nullptr, 0, false});
            p.push_back({"witness", PType::Flag, kFlagWords, countOf(kFlagWords), false});
            p.push_back({"label", PType::Text, nullptr, 0, false});
            p.push_back({"label-size", PType::Number, nullptr, 0, false});
            p.push_back({"label-gap", PType::Number, nullptr, 0, false});
            p.push_back({"color", PType::Color, nullptr, 0, false});
            p.push_back({"width", PType::Width, nullptr, 0, false});
            t["dim"] = TypeEntry{p, false, nullptr};
        }
        {
            // angle：角弧。顶点就是 at，from / to 是**两条边的方向向量**（不必是单位向量），
            // radius 决定弧的半径。弧在 C++ 里折成折线（每 0.05 弧度一段）。
            std::vector<PropSpec> p = baseProps();
            p.push_back({"from", PType::Vec2, nullptr, 0, true});
            p.push_back({"to", PType::Vec2, nullptr, 0, true});
            p.push_back({"radius", PType::Number, nullptr, 0, true});
            p.push_back({"label", PType::Text, nullptr, 0, false});
            p.push_back({"label-size", PType::Number, nullptr, 0, false});
            p.push_back({"label-gap", PType::Number, nullptr, 0, false});
            p.push_back({"color", PType::Color, nullptr, 0, false});
            p.push_back({"width", PType::Width, nullptr, 0, false});
            t["angle"] = TypeEntry{p, false, nullptr};
        }
        {
            // math：公式。`formula` 是源码，加载期解析成语法树（见 scene_formula.hpp），
            // 排版在求值层做（和 curve 一样，节点内部是封闭的）。
            std::vector<PropSpec> own;
            own.push_back({"formula", PType::Text, nullptr, 0, true});
            // 多行公式逐行显示：`lines` = 只画前几行（0 = 一行都不画）。
            // 它是数字属性，轨道和表达式都能用；排版位置按**全部行**算，逐行出现时下面的不会跳。
            own.push_back({"lines", PType::Number, nullptr, 0, false});
            own.push_back({"font-size", PType::Number, nullptr, 0, false});
            own.push_back({"color", PType::Color, nullptr, 0, false});
            own.push_back({"font", PType::Font, kFontWords, countOf(kFontWords), false});
            own.push_back({"align", PType::Word, kAlignWords, countOf(kAlignWords), false});
            own.push_back({"valign", PType::Word, kValignWords, countOf(kValignWords), false});
            own.push_back({"anchor", PType::Word, kAnchorWords, countOf(kAnchorWords), false});
            std::vector<PropSpec> p = baseProps();
            p.push_back({"size", PType::Vec2, nullptr, 0, false});
            for (const PropSpec& s : own) p.push_back(s);
            t["math"] = TypeEntry{p, false, nullptr};
        }
        {
            std::vector<PropSpec> own;
            own.push_back({"step", PType::Number, nullptr, 0, true});
            own.push_back({"color", PType::Color, nullptr, 0, false});
            own.push_back({"width", PType::Width, nullptr, 0, false});
            t["grid"] = TypeEntry{withBox(own), false, nullptr};
        }
        {
            std::vector<PropSpec> p = baseProps();
            p.push_back({"axis", PType::Word, kAxisWords, countOf(kAxisWords), false});
            p.push_back({"count", PType::Number, nullptr, 0, true});
            p.push_back({"step", PType::Number, nullptr, 0, true});
            p.push_back({"length", PType::Number, nullptr, 0, false});
            p.push_back({"color", PType::Color, nullptr, 0, false});
            p.push_back({"width", PType::Width, nullptr, 0, false});
            // 刻度数字：`ticks` 自己知道每根刻度在哪，标签就该由它一起画 ——
            // 以前是「9 根刻度一条语句 + 9 个 text 手抄」（p1-ruler 探针的原始痛点）。
            p.push_back({"tick-labels", PType::Flag, kFlagWords, countOf(kFlagWords), false});
            p.push_back({"tick-format", PType::Text, nullptr, 0, false});
            p.push_back({"tick-start", PType::Number, nullptr, 0, false});
            p.push_back({"tick-step", PType::Number, nullptr, 0, false});
            p.push_back({"tick-gap", PType::Number, nullptr, 0, false});
            p.push_back({"tick-size", PType::Number, nullptr, 0, false});
            p.push_back({"tick-color", PType::Color, nullptr, 0, false});
            p.push_back({"tick-font", PType::Font, kFontWords, countOf(kFontWords), false});
            t["ticks"] = TypeEntry{p, false, nullptr};
        }
        {
            std::vector<PropSpec> own;
            own.push_back({"fn", PType::Word, kFnWords, countOf(kFnWords), false});
            own.push_back({"amp", PType::Number, nullptr, 0, false});
            own.push_back({"cycles", PType::Number, nullptr, 0, false});
            own.push_back({"phase", PType::Number, nullptr, 0, false});
            own.push_back({"baseline", PType::Number, nullptr, 0, false});
            own.push_back({"samples", PType::Number, nullptr, 0, false});
            own.push_back({"color", PType::Color, nullptr, 0, false});
            own.push_back({"width", PType::Width, nullptr, 0, false});
            own.push_back({"cursor", PType::Number, nullptr, 0, false});
            own.push_back({"cursor-size", PType::Number, nullptr, 0, false});
            own.push_back({"cursor-color", PType::Color, nullptr, 0, false});
            own.push_back({"cursor-hole", PType::Number, nullptr, 0, false});
            own.push_back({"guide", PType::Flag, kFlagWords, countOf(kFlagWords), false});
            own.push_back({"guide-color", PType::Color, nullptr, 0, false});
            own.push_back({"guide-alpha", PType::Number, nullptr, 0, false});
            t["plot"] = TypeEntry{withBox(own), false, nullptr};
        }

        // 还没实现的封闭节点（写了会明确报「还没实现」，而不是报「不认识类型」）
        t["field"] = TypeEntry{baseProps(), true, "内部还是黑盒"};
        return t;
    }();
    return table;
}

const TypeEntry* findType(const std::string& name) {
    const auto& t = typeTable();
    const auto it = t.find(name);
    return it == t.end() ? nullptr : &it->second;
}

const PropSpec* findSpec(const TypeEntry& entry, const std::string& key) {
    for (const PropSpec& s : entry.props) {
        if (key == s.name) return &s;
    }
    return nullptr;
}

std::string joinNames(const std::vector<std::string>& names) {
    std::string s;
    for (const std::string& n : names) {
        if (!s.empty()) s += " / ";
        s += n;
    }
    return s;
}

std::string propNameList(const TypeEntry& entry) {
    std::string s;
    for (const PropSpec& p : entry.props) {
        if (!s.empty()) s += " / ";
        s += p.name;
    }
    return s;
}

// ===========================================================================
// 报错小工具
// ===========================================================================
int editDistance(const std::string& a, const std::string& b) {
    std::vector<int> prev(b.size() + 1);
    std::vector<int> cur(b.size() + 1);
    for (std::size_t j = 0; j <= b.size(); ++j) prev[j] = static_cast<int>(j);
    for (std::size_t i = 1; i <= a.size(); ++i) {
        cur[0] = static_cast<int>(i);
        for (std::size_t j = 1; j <= b.size(); ++j) {
            const int cost = a[i - 1] == b[j - 1] ? 0 : 1;
            cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + cost});
        }
        prev = cur;
    }
    return prev[b.size()];
}

// 「是不是想写 x？」——只在真的像的时候才说，不乱猜。
std::string suggest(const std::vector<std::string>& candidates, const std::string& target) {
    std::string best;
    int bestDistance = 3;
    for (const std::string& c : candidates) {
        const int d = editDistance(c, target);
        if (d < bestDistance) {
            bestDistance = d;
            best = c;
        }
    }
    if (best.empty()) return std::string();
    return "是不是想写 `" + best + "`？";
}

// 秒数怎么写进报错里：`2` 比 `2.000000` 好读。
std::string secondsText(double v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%g", v);
    return buf;
}

std::string describeValue(const Value& v) {
    switch (v.kind) {
        case ValueKind::Number: {
            char buf[64];
            std::snprintf(buf, sizeof buf, "%g", v.number.value);
            return std::string("数字 ") + buf;
        }
        case ValueKind::Vec2: {
            char buf[96];
            std::snprintf(buf, sizeof buf, "向量 (%g, %g)", static_cast<double>(v.vec.x),
                          static_cast<double>(v.vec.y));
            return buf;
        }
        case ValueKind::Color:
            return v.color.role != ColorRole::None
                       ? std::string("颜色角色 `") + colorRoleName(v.color.role) + "`"
                       : std::string("颜色 " + v.text);
        case ValueKind::Text:
            return "字符串 \"" + v.text + "\"";
        case ValueKind::Word:
            return "名字 `" + v.text + "`";
        default:
            return "未知值";
    }
}

// ===========================================================================
// 语法分析
// ===========================================================================
class Parser {
public:
    Parser(const std::vector<Token>& tokens, SceneDecl& out, bool extended = false)
        : toks_(tokens), out_(out), extended_(extended) {}

    bool run() {
        skipNewlines();
        while (!is(TokKind::End)) {
            if (is(TokKind::Dot)) {
                PropDecl p;
                if (!parseProp(p)) return false;
                out_.props.push_back(std::move(p));
            } else if (isWord("let")) {
                // `let` 是 .xmfscene 的扩展语法（编译期内联，见 parseLet）
                if (!extended_) {
                    return fail("`let` 只在 .xmfscene 里能用",
                                "这个文件是 .mfscene（简单方言，没有局部变量）："
                                "把它改名成 .xmfscene，或者把表达式直接写进属性里");
                }
                if (!parseLet()) return false;
            } else if (isWord("repeat")) {
                // `repeat` 也是 .xmfscene 的扩展：加载期展开成普通节点（§12.3）
                if (!parseRepeat(out_.children)) return false;
            } else if (is(TokKind::Ident)) {
                NodeDecl n;
                if (!parseNode(n)) return false;
                out_.children.push_back(std::move(n));
            } else if (is(TokKind::RBrace)) {
                return fail("多了一个 `}`", "文件顶层没有需要闭合的花括号");
            } else {
                return fail("这一行看起来既不是属性行也不是节点",
                            "顶层只能写 `.属性: 值`（例如 `.canvas: (1920, 1080)`）、"
                            "`let 名字 = 表达式`（仅 .xmfscene）或者节点"
                            "（以类型关键字开头，例如 `rect bg ...`）");
            }
            skipNewlines();
        }
        return true;
    }

    Diag& diag() { return diag_; }

private:
    // ---- token 小工具 ----
    const Token& cur() const { return toks_[i_]; }
    bool is(TokKind k) const { return toks_[i_].kind == k; }
    bool isWord(const char* w) const { return is(TokKind::Ident) && cur().text == w; }
    void advance() {
        if (i_ + 1 < toks_.size()) ++i_;
    }
    bool eof() const { return is(TokKind::End); }

    bool fail(const std::string& message, const std::string& hint = std::string()) {
        diag_.line = cur().line;
        diag_.col = cur().col;
        diag_.message = message;
        diag_.hint = hint;
        return false;
    }

    bool failAt(const Token& t, const std::string& message, const std::string& hint = std::string()) {
        diag_.line = t.line;
        diag_.col = t.col;
        diag_.message = message;
        diag_.hint = hint;
        return false;
    }

    void skipNewlines() {
        while (is(TokKind::Newline)) advance();
    }

    // 语句结束：换行或文件结尾。多出来的 token 直接报错（一行只能一条语句）。
    bool expectNewline() {
        if (is(TokKind::End)) return true;
        if (is(TokKind::Newline)) {
            advance();
            return true;
        }
        return fail(std::string("这里多了 ") + tokenKindName(cur().kind) +
                        "：一行只能写一条语句",
                    "表达式要换行就换行写；`{` 必须是一行的最后一个字符");
    }

    // 词法层把 `-` 单独当 token（它既可能是负号也可能是减法），所以值的位置上
    // 由语法决定：这里收「- 数字」。
    bool expectNumber(double& out) {
        bool negate = false;
        if (is(TokKind::Minus)) {
            negate = true;
            advance();
        }
        if (!is(TokKind::Number)) {
            return fail("这里要一个数字" +
                            (is(TokKind::Ident) ? "（`" + cur().text + "` 是名字，要写数字）"
                                                : std::string()),
                        "");
        }
        out = negate ? -cur().number : cur().number;
        advance();
        return true;
    }

    // 时间位置（关键帧的 `@时间`、`over 时长`）：数字字面量，或者**任意不含时间变量的
    // 常量表达式**（`@t0 + 0.2`、`@1 + 7 * (1 - sqrt(0.3 / 2.2))`）。
    //
    // 为什么允许表达式：阈值/推导出来的时间点是「解出来的数」，以前只能在注释里写推导、
    // 在四个地方抄同一个 5.415。折叠放在**加载期** —— 产出的 keyframe.time 仍然是数字，
    // 运行时零改动（docs/language-syntax.md §3.4、§12.1 的三条约束）。
    bool expectConstNumber(double& out) {
        // 统一按表达式解析：`@1 + 0.5` 和 `@t0 + 0.5` 必须一样能写。
        // 纯字面量也走这条（`@2` 就是一个 Number 节点），代价只有解析期的一次折叠。
        const Token start = cur();
        const std::size_t startIdx = i_;
        Expr e;
        if (!parseExpression(e)) return false;  // 里面会做 let 展开
        ExprType type = ExprType::Number;
        std::string err;
        if (!checkExpr(e, type, err, 0)) {
            return failAt(start, "时间位置要一个常量表达式：" + err,
                          "时间在加载期就要定下来，不能含 t / frame / fps");
        }
        if (type != ExprType::Number) {
            return failAt(start, "时间位置要一个数字，这里算出来是向量",
                          "例如 `@1.5`、`@t0 + 0.2`");
        }
        std::string varName;
        if (exprHasTimeVar(e, varName)) {
            return failAt(start, "时间位置不能含 `" + varName + "`",
                          "时间在加载期就要定下来：`@1.5`、`@1 + 7 * (1 - sqrt(0.3 / 2.2))` 都行；"
                          "含 t / frame / fps 的写法只能在属性值里用");
        }
        ExprVars vars{};  // 已经没有时间变量了；pi / tau / e 照常由表达式层解析
        ExprValue v;
        if (!evalExpr(e, vars, v, err)) {
            return failAt(start, "时间表达式算不出来：" + err, "");
        }
        out = v.x;
        // 记下这段源码的范围（编辑器拖关键帧要替换它）。范围的终点 = 刚才吃掉的最后一个
        // token 的末尾；纯数字才算「可拖」，表达式（@t1 / @1+0.5）拖了会把推导冲掉。
        lastNumLine_ = start.line;
        lastNumStartCol_ = start.col;
        // 「可拖」= 源码里就是一个数字 token。注意不能用 AST 判：
        // `let t1 = 2.5` 的 `@t1` 展开之后也是 Number，但那是**名字**，
        // 拖了就把推导冲掉了 —— 所以看的是 token 的形状，不是折叠后的值。
        lastNumLiteral_ = (start.kind == TokKind::Number) && (i_ == startIdx + 1);
        int endCol = start.col;
        if (i_ > 0) {
            const Token& last = toks_[i_ - 1];
            endCol = last.col + cpWidth(last.text) - 1;
        }
        lastNumEndCol_ = std::max(start.col, endCol);
        return true;
    }

    // 一个 token 在源码里占几个**码点**（列号就是按码点数出来的）
    static int cpWidth(const std::string& s) {
        int n = 0;
        for (std::size_t i = 0; i < s.size(); ++i) {
            if ((static_cast<unsigned char>(s[i]) & 0xC0) != 0x80) ++n;
        }
        return std::max(1, n);
    }

    bool parseOptionalEase(Ease& ease) {
        if (!is(TokKind::Ident)) return true;
        Ease parsed = Ease::Linear;
        if (parseEase(cur().text, parsed)) {
            ease = parsed;
            advance();
            return true;
        }
        if (cur().text.rfind("ease", 0) == 0) {
            return fail("不认识的缓动 `" + cur().text + "`", "可用：" + easeList());
        }
        return true;
    }

    // ---- 值 ----
    bool parseValue(Value& v) {
        switch (cur().kind) {
            case TokKind::Minus: {
                advance();
                if (!is(TokKind::Number)) {
                    return fail("`-` 后面要跟数字", "负号只能直接贴在数字前面：`-130`");
                }
                v.kind = ValueKind::Number;
                v.number.value = -cur().number;
                v.number.role = WidthRole::None;
                advance();
                return true;
            }
            case TokKind::Number:
                v.kind = ValueKind::Number;
                v.number.value = cur().number;
                v.number.role = WidthRole::None;
                advance();
                return true;
            case TokKind::Color:
                v.kind = ValueKind::Color;
                v.color.role = ColorRole::None;
                v.color.rgb = cur().color;
                v.text = cur().text;
                advance();
                return true;
            case TokKind::String:
                v.kind = ValueKind::Text;
                v.text = cur().text;
                advance();
                return true;
            case TokKind::Ident:
                v.kind = ValueKind::Word;
                v.text = cur().text;
                advance();
                return true;
            case TokKind::LParen: {
                advance();
                double x = 0.0;
                double y = 0.0;
                if (!expectNumber(x)) return false;
                if (is(TokKind::Plus) || is(TokKind::Minus) || is(TokKind::Star) ||
                    is(TokKind::Slash) || is(TokKind::Percent)) {
                    return fail("向量里的算式前面要加 `=`",
                                "写成 `size = (200 * cos(t), 40)`；不加 `=` 的话分量只能是数字");
                }
                if (!is(TokKind::Comma)) {
                    return fail("向量的两个数之间要有逗号：`(x, y)`", "");
                }
                advance();
                if (!expectNumber(y)) return false;
                if (!is(TokKind::RParen)) {
                    return fail("向量少了结尾的 `)`", "写法是 `(x, y)`");
                }
                advance();
                v.kind = ValueKind::Vec2;
                v.vec = Vec2{static_cast<float>(x), static_cast<float>(y)};
                return true;
            }
            default:
                return fail("这里要一个值：数字 / `(x, y)` / 颜色 / `\"字符串\"` / 名字", "");
        }
    }

    // ---- 表达式（docs/language-syntax.md §4.3）----
    //
    // 优先级：一元负号 > `* / %` > `+ -`，括号改变结合。故意**没有**比较、逻辑、
    // 三元运算符 —— 这一版只要「一个时间函数」，不要一门语言。
    bool parseExpression(Expr& e) {
        if (!parseCompare(e)) return false;
        // `let` 是编译期展开：这里把名字换成它绑定的表达式树（深拷贝）。
        // 走完这一步，属性里剩下的表达式和「手抄 7 遍」完全等价 —— 运行时零改动。
        return substituteLocals(e);
    }

    // 比较：优先级最低、**不可连写**（`a < b < c` 直接报错 —— 比较产出 0/1，
    // 连写会把 0/1 再拿去比，几乎肯定是写错了）。
    bool parseCompare(Expr& e) {
        if (!parseAdd(e)) return false;
        const TokKind k = cur().kind;
        CmpOp op = CmpOp::Lt;
        switch (k) {
            case TokKind::Lt: op = CmpOp::Lt; break;
            case TokKind::Le: op = CmpOp::Le; break;
            case TokKind::Gt: op = CmpOp::Gt; break;
            case TokKind::Ge: op = CmpOp::Ge; break;
            case TokKind::EqEq: op = CmpOp::Eq; break;
            case TokKind::Ne: op = CmpOp::Ne; break;
            default: return true;
        }
        advance();
        Expr rhs;
        if (!parseAdd(rhs)) return false;
        if (is(TokKind::Lt) || is(TokKind::Le) || is(TokKind::Gt) || is(TokKind::Ge) ||
            is(TokKind::EqEq) || is(TokKind::Ne)) {
            return fail("比较不能连写（`a < b < c`）",
                        "比较只产出 0/1；判区间要拆开：`pick(a < b, 1, 0) * pick(b < c, 1, 0)`");
        }
        Expr cmp;
        cmp.kind = Expr::Kind::Compare;
        cmp.cmp = op;
        cmp.args.push_back(std::move(e));
        cmp.args.push_back(std::move(rhs));
        e = std::move(cmp);
        return true;
    }

    // ---- let：加载期展开 ----
    //
    // 为什么展开而不是运行时变量：展开后「帧号 → 表达式树」的纯函数性质一点没变，
    // 跳帧契约、--scrub-check、播放器全都不用碰。代价是表达式树变大（和手抄一样大）。
    bool parseLet() {
        advance();  // `let`
        if (!is(TokKind::Ident)) {
            return fail("`let` 后面要一个名字", "例如 `let K = clamp((t - 8) / 6.5, 0, 1)`");
        }
        const Token nameTok = cur();
        const std::string name = nameTok.text;
        advance();

        if (!isIdentName(name)) {
            return fail("`let` 的名字只能用字母、数字、下划线，而且不能以数字开头", "");
        }
        if (isBuiltinVar(name)) {
            return fail("`" + name + "` 是内置变量，不能当 `let` 的名字",
                        "内置变量：" + exprVarList());
        }
        if (lookupLocal(name) != nullptr) {
            return fail("`let " + name + "` 重复定义", "同一个作用域里名字只能定义一次");
        }
        if (!is(TokKind::Equals)) {
            return fail("`let " + name + "` 后面要写 `=` 和表达式", "例如 `let K = t / 6`");
        }
        advance();

        Expr e;
        if (!parseExpression(e)) return false;  // 这里已经把更早的 let 展开掉了
        // 立刻检查一遍：拼错名字 / 用了不认识的函数，要在这里就报，
        // 不能等到某个属性用到它时才发现（那时报错位置已经跑偏了）。
        ExprType type = ExprType::Number;
        std::string exprError;
        if (!checkExpr(e, type, exprError, 0)) {
            return fail("`let " + name + "` 的表达式不对：" + exprError,
                        "`let` 可以引用前面定义的 let、内置量（" + exprVarList() +
                            "）和函数；自引用不行（只能往后引用）");
        }
        if (exprNodeCount(e) > 512) {
            return fail("`let " + name + "` 的表达式太大了（" +
                            std::to_string(exprNodeCount(e)) + " 个节点）",
                        "单个表达式上限 512 个节点；把公式拆成两个 let");
        }
        locals_.push_back(LocalBinding{name, std::move(e), nameTok.line, nameTok.col});
        return true;
    }

    const Expr* lookupLocal(const std::string& name) const {
        for (auto it = locals_.rbegin(); it != locals_.rend(); ++it) {
            if (it->name == name) return &it->expr;
        }
        return nullptr;
    }

    // 把 Var 节点换成绑定的表达式（深拷贝）。展开后仍然走原来的上限检查。
    bool substituteLocals(Expr& e) {
        if (!locals_.empty() && !substituteInto(e)) return false;
        return true;
    }

    bool substituteInto(Expr& e) {
        if (e.kind == Expr::Kind::Var) {
            const Expr* bound = lookupLocal(e.name);
            if (bound == nullptr) return true;  // 不是 let，交给 checkExpr 报错
            const std::string name = e.name;
            if (std::find(expanding_.begin(), expanding_.end(), name) != expanding_.end()) {
                return fail("`let " + name + "` 自己引用了自己", "只能引用前面定义的 let");
            }
            expanding_.push_back(name);
            e = *bound;  // 深拷贝（Expr 是值语义）
            for (Expr& child : e.args) {
                if (!substituteInto(child)) return false;
            }
            expanding_.pop_back();
            return true;
        }
        for (Expr& child : e.args) {
            if (!substituteInto(child)) return false;
        }
        return true;
    }

    struct LocalBinding {
        std::string name;
        Expr expr;
        int line = 0;
        int col = 0;
    };

    // ---- repeat：加载期展开（docs/language-syntax.md §12.3）----
    //
    //   repeat 9 as i { … }                    计数：i = 0..8
    //   repeat [3, 5, 2] as v, i { … }          值列表：v 取列表里的值，i = 0..n-1
    //
    // `i` / `v` 是**编译期常量**：体内表达式在解析时先换成占位符 Var("$i")，
    // 每轮克隆后填成数字字面量。和 `let` 一样，展开产出的 SceneDecl 和手抄完全一样 ——
    // 运行时零改动，所以 `--scrub-check` 天然通过。
    //
    // 节点名：全场景唯一（collectNames），所以体内**每个有名节点**的名字都要带 `$i`
    // （`text n$i` → n0 / n1 …）。不带就直接报错 —— 否则 N 次迭代会撞名；
    // 自动改名又会让生成出来的东西谁也指不到（将来 `ref` 用得上）。
    bool parseRepeat(std::vector<NodeDecl>& target) {
        const Token kw = cur();
        if (!extended_) {
            return fail("`repeat` 只在 .xmfscene 里能用",
                        "这个文件是 .mfscene（简单方言，没有重复语法）："
                        "把它改名成 .xmfscene，或者把重复的节点手写完");
        }
        advance();  // `repeat`

        std::vector<double> values;
        bool listForm = false;
        double count = 0.0;
        if (is(TokKind::LBracket)) {
            listForm = true;
            advance();
            for (;;) {
                if (is(TokKind::RBracket)) {
                    advance();
                    break;
                }
                if (is(TokKind::Newline)) {
                    advance();
                    continue;
                }
                double v = 0.0;
                if (!expectConstNumber(v)) return false;
                values.push_back(v);
                if (is(TokKind::Comma)) {
                    advance();
                    continue;
                }
                if (!is(TokKind::RBracket)) {
                    return fail("值列表里的各项之间要写逗号",
                                "写成 `[3, 5, 2, 7]`；每一项都是常量表达式");
                }
            }
            if (values.empty()) {
                return failAt(kw, "`repeat` 的值列表是空的", "至少写一个值，例如 `[3, 5, 2]`");
            }
            count = static_cast<double>(values.size());
        } else {
            if (!expectConstNumber(count)) return false;
        }
        if (count < 1.0 || count > 4096.0 || count != std::floor(count)) {
            return failAt(kw, "`repeat` 的次数要是 1 ~ 4096 的整数，这里是 " + numText(count),
                          "按值列表重复时次数由列表长度决定");
        }

        if (!isWord("as")) {
            return fail("`repeat` 后面要写 `as 名字`",
                        "例如 `repeat 9 as i {`、`repeat [1, 2] as v, i {`");
        }
        advance();
        if (!is(TokKind::Ident)) {
            return fail("`as` 后面要一个名字", "例如 `as i`（下标）或 `as v, i`（值、下标）");
        }
        const std::string firstName = cur().text;
        advance();
        std::string indexName = firstName;
        std::string valueName;
        if (listForm) {
            if (!is(TokKind::Comma)) {
                return fail("按值列表重复要写 `as 值名, 下标名`",
                            "例如 `repeat [3, 5, 2] as v, i {`：第一个名字拿值，第二个拿下标");
            }
            advance();
            if (!is(TokKind::Ident)) {
                return fail("`as 值名,` 后面要写下标名", "例如 `as v, i`");
            }
            valueName = firstName;
            indexName = cur().text;
            advance();
        }
        if (!valueName.empty() && indexName == valueName) {
            return fail("`repeat` 的值名和下标名不能同名", "例如 `as v, i`");
        }
        for (const std::string* nm : {&indexName, &valueName}) {
            if (nm->empty()) continue;
            if (isBuiltinVar(*nm)) {
                return fail("`" + *nm + "` 是内置变量，不能当 `repeat` 的名字",
                            "内置变量：" + exprVarList());
            }
            if (lookupLocal(*nm) != nullptr) {
                return fail("`repeat` 的名字 `" + *nm + "` 和已有的 `let` 撞了",
                            "换一个名字，或者把 repeat 写在那个 let 之前");
            }
        }

        if (!is(TokKind::LBrace)) {
            return fail("`repeat` 的体要用 `{` 开始",
                        "`{` 必须是一行的最后一个字符，体里的语句从下一行开始");
        }
        const Token open = cur();
        advance();
        if (!expectNewline()) return false;

        // 体内的 i / v：绑成占位符，走的是 let 那条「解析期替换」的路
        const std::string indexMark = "$" + indexName;
        const std::string valueMark = "$" + valueName;
        const std::size_t mark = locals_.size();
        locals_.push_back(LocalBinding{indexName, placeholderExpr(indexMark), kw.line, kw.col});
        if (listForm) {
            locals_.push_back(LocalBinding{valueName, placeholderExpr(valueMark), kw.line, kw.col});
        }

        std::vector<NodeDecl> body;
        std::vector<PropDecl> bodyProps;
        ++repeatDepth_;
        const bool parsed = parseBody(body, bodyProps, open);
        --repeatDepth_;
        locals_.resize(mark);
        if (!parsed) return false;

        if (!bodyProps.empty()) {
            return failAtLine(bodyProps.front().line, bodyProps.front().col,
                              "`repeat` 的体里不能写 `.属性` 行",
                              "属性属于具体节点：把 `.alpha` 之类写到体里那个节点上");
        }
        if (!requireIndexInNames(body, indexMark)) return false;

        for (std::size_t k = 0; k < static_cast<std::size_t>(count); ++k) {
            std::vector<NodeDecl> copy = body;
            const double value = listForm ? values[k] : 0.0;
            replacePlaceholders(copy, indexMark, static_cast<double>(k));
            if (listForm) replacePlaceholders(copy, valueMark, value);
            std::string note = "（repeat 第 " + std::to_string(k + 1) + " 次：" + indexName + "=" +
                               std::to_string(k);
            if (listForm) note += ", " + valueName + "=" + numText(value);
            note += "）";
            for (NodeDecl& n : copy) {
                renameNodes(n, indexMark, std::to_string(k));
                annotateNodes(n, note);
                target.push_back(std::move(n));
            }
        }
        return true;
    }

    static Expr placeholderExpr(const std::string& marker) {
        Expr e;
        e.kind = Expr::Kind::Var;
        e.name = marker;
        return e;
    }

    static std::string numText(double v) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%g", v);
        return std::string(buf);
    }

    bool failAtLine(int line, int col, const std::string& message, const std::string& hint) {
        diag_.line = line;
        diag_.col = col;
        diag_.message = message;
        diag_.hint = hint;
        return false;
    }

    static std::string replaceAll(std::string s, const std::string& from, const std::string& to) {
        if (from.empty()) return s;
        std::size_t pos = 0;
        while ((pos = s.find(from, pos)) != std::string::npos) {
            s.replace(pos, from.size(), to);
            pos += to.size();
        }
        return s;
    }

    bool requireIndexInNames(const std::vector<NodeDecl>& nodes, const std::string& marker) {
        for (const NodeDecl& n : nodes) {
            if (!n.name.empty() && n.name.find(marker) == std::string::npos) {
                return failAtLine(n.line, n.col,
                                  "`repeat` 里的节点 `" + n.name + "` 名字里没有 `" + marker + "`",
                                  "体内的节点名要当模板用：写成 `" + n.name + marker +
                                      "`（展开成 " + n.name + "0、" + n.name +
                                      "1 …）；否则每次迭代都会重名");
            }
            if (!requireIndexInNames(n.children, marker)) return false;
        }
        return true;
    }

    static void renameNodes(NodeDecl& n, const std::string& marker, const std::string& text) {
        n.name = replaceAll(n.name, marker, text);
        for (NodeDecl& c : n.children) renameNodes(c, marker, text);
    }

    static void annotateNodes(NodeDecl& n, const std::string& note) {
        n.expandNote = note;
        for (NodeDecl& c : n.children) annotateNodes(c, note);
    }

    static void replacePlaceholdersInExpr(Expr& e, const std::string& marker, double value) {
        if (e.kind == Expr::Kind::Var && e.name == marker) {
            e.kind = Expr::Kind::Number;
            e.number = value;
            e.name.clear();
            e.args.clear();
            return;
        }
        for (Expr& a : e.args) replacePlaceholdersInExpr(a, marker, value);
    }

    static void replacePlaceholders(std::vector<NodeDecl>& nodes, const std::string& marker,
                                    double value) {
        for (NodeDecl& n : nodes) replacePlaceholders(n, marker, value);
    }

    static void replacePlaceholders(NodeDecl& n, const std::string& marker, double value) {
        for (PropDecl& p : n.props) {
            if (p.track.isExpr) replacePlaceholdersInExpr(p.track.expr, marker, value);
        }
        for (NodeDecl& c : n.children) replacePlaceholders(c, marker, value);
    }

    bool parseAdd(Expr& e) {
        if (!parseMul(e)) return false;
        for (;;) {
            const TokKind k = cur().kind;
            if (k != TokKind::Plus && k != TokKind::Minus) return true;
            advance();
            Expr rhs;
            if (!parseMul(rhs)) return false;
            Expr bin;
            bin.kind = Expr::Kind::Binary;
            bin.op = (k == TokKind::Plus) ? '+' : '-';
            bin.args.push_back(std::move(e));
            bin.args.push_back(std::move(rhs));
            e = std::move(bin);
        }
    }

    bool parseMul(Expr& e) {
        if (!parseUnary(e)) return false;
        for (;;) {
            const TokKind k = cur().kind;
            if (k != TokKind::Star && k != TokKind::Slash && k != TokKind::Percent) return true;
            advance();
            Expr rhs;
            if (!parseUnary(rhs)) return false;
            Expr bin;
            bin.kind = Expr::Kind::Binary;
            bin.op = k == TokKind::Star ? '*' : (k == TokKind::Slash ? '/' : '%');
            bin.args.push_back(std::move(e));
            bin.args.push_back(std::move(rhs));
            e = std::move(bin);
        }
    }

    bool parseUnary(Expr& e) {
        if (is(TokKind::Minus)) {
            advance();
            Expr inner;
            if (!parseUnary(inner)) return false;
            Expr un;
            un.kind = Expr::Kind::Unary;
            un.op = '-';
            un.args.push_back(std::move(inner));
            e = std::move(un);
            return true;
        }
        if (is(TokKind::Plus)) {  // 一元 +：允许，但没什么用
            advance();
            return parseUnary(e);
        }
        return parsePrimary(e);
    }

    bool parsePrimary(Expr& e) {
        if (is(TokKind::Number)) {
            e = Expr{};
            e.kind = Expr::Kind::Number;
            e.number = cur().number;
            advance();
            return true;
        }
        if (is(TokKind::Ident)) {
            const std::string name = cur().text;
            advance();
            if (!is(TokKind::LParen)) {  // 变量或常量
                e = Expr{};
                e.kind = Expr::Kind::Var;
                e.name = name;
                return true;
            }
            const Token open = cur();
            advance();  // '('
            Expr call;
            call.kind = Expr::Kind::Call;
            call.name = name;
            if (!is(TokKind::RParen)) {
                for (;;) {
                    Expr arg;
                    if (!parseExpression(arg)) return false;
                    call.args.push_back(std::move(arg));
                    if (is(TokKind::Comma)) {
                        advance();
                        continue;
                    }
                    break;
                }
            }
            if (!is(TokKind::RParen)) {
                return failAt(open, "函数 `" + name + "` 少了结尾的 `)`",
                              "写法是 `sin(x)`、`clamp(x, 0, 1)`");
            }
            advance();
            e = std::move(call);
            return true;
        }
        if (is(TokKind::LParen)) {
            advance();
            Expr first;
            if (!parseExpression(first)) return false;
            if (is(TokKind::Comma)) {  // 向量字面量
                advance();
                Expr second;
                if (!parseExpression(second)) return false;
                if (!is(TokKind::RParen)) {
                    return fail("向量少了结尾的 `)`", "写法是 `(x, y)`");
                }
                advance();
                Expr vec;
                vec.kind = Expr::Kind::Vec2;
                vec.args.push_back(std::move(first));
                vec.args.push_back(std::move(second));
                e = std::move(vec);
                return true;
            }
            if (!is(TokKind::RParen)) {
                return fail("括号没闭合", "表达式里的括号要成对");
            }
            advance();
            e = std::move(first);
            return true;
        }
        return fail("表达式里这里要一个数、变量、函数或括号",
                    "例如 `= 200 + 920 * frac(t / 6)`、`= (960 + 400 * sin(t), 540)`");
    }

    // ---- 属性行 ----
    // 两种形态（docs/language-syntax.md §3.3）：
    //   .alpha: 0 -> 1 @0.2 over 0.6     单区间，一行
    //   .alpha {                          多关键帧，块（**没有冒号**）
    //     0.0 @0.2
    //     1.0 @0.8 over 0.6 ease-out
    //   }
    bool parseProp(PropDecl& p) {
        p.line = cur().line;
        p.col = cur().col;
        advance();  // '.'
        if (!is(TokKind::Ident)) {
            return fail("`.` 后面要写属性名，例如 `.alpha: 0 -> 1`", "");
        }
        p.key = cur().text;
        advance();

        if (is(TokKind::LBrace)) {
            if (!parseKeyBlock(p.track)) return false;
        } else {
            if (!is(TokKind::Colon)) {
                return fail("属性行要写成 `.名字: 值`（少了 `:`）",
                            "一行写完的轨道要冒号；多关键帧的块直接 `{}`，不写冒号");
            }
            advance();
            if (!parseInlineTrack(p.track)) return false;
        }
        p.track.line = p.line;
        return expectNewline();
    }

    // 带源码范围的值解析：`Value::line/col/endCol` 就是编辑器改值时要替换的那一段。
    bool parseValueSpanned(Value& v) {
        const Token start = cur();
        const std::size_t startIdx = i_;
        if (!parseValue(v)) return false;
        v.line = start.line;
        v.col = start.col;
        int endCol = start.col;
        if (i_ > startIdx) {
            const Token& last = toks_[i_ - 1];
            endCol = last.col + cpWidth(last.text) - 1;
        }
        v.endCol = std::max(start.col, endCol);
        return true;
    }

    bool parseInlineTrack(Track& track) {
        // 属性后面直接跟 `{`：那是「多关键帧块」的形状，而头部的 `{` 是**子节点体**。
        // 这个错很容易犯（头部现在也认轨道了），所以给一条说得清的话。
        if (is(TokKind::LBrace)) {
            return fail("多关键帧要写成 `.名字 { … }` 放进花括号里",
                        "头部的 `{` 是子节点体，装不下关键帧块；一行轨道可以写 `alpha 0 -> 1 @0 "
                        "over 0.6`，多个关键帧就写 `.alpha { 0 @0 … }`");
        }
        // 第三种来源：`.x: = 200 + 920 * frac(t / 6)`
        if (is(TokKind::Equals)) {
            advance();
            track.isConstant = false;
            track.isExpr = true;
            if (!parseExpression(track.expr)) return false;
            if (is(TokKind::Arrow) || is(TokKind::At) || isWord("over")) {
                return fail("表达式已经是时间的函数了，后面不能再接 `->` / `@` / `over`",
                            "要分段动，就把表达式写在常量位置，或者改用关键帧");
            }
            return true;
        }

        Value a;
        if (!parseValueSpanned(a)) return false;

        if (is(TokKind::Arrow)) {
            advance();
            Value b;
            if (!parseValueSpanned(b)) return false;

            Keyframe k0;
            Keyframe k1;
            k0.line = toks_[i_ - 1].line;
            k1.line = k0.line;
            k0.value = a;
            k1.value = b;

            double start = 0.0;
            int startLine = 0;
            int startCol = 0;
            int startEndCol = 0;
            bool startLiteral = false;
            if (is(TokKind::At)) {
                const Token at = cur();
                advance();
                if (!expectConstNumber(start)) return false;
                startLine = lastNumLine_;
                startCol = lastNumStartCol_;
                startEndCol = lastNumEndCol_;
                startLiteral = lastNumLiteral_;
                if (start < 0.0) {
                    return failAt(at, "时间不能是负数", "轨道的时间是「第几秒」");
                }
            }

            double over = 0.0;
            bool hasOver = false;
            int overLine = 0;
            int overCol = 0;
            int overEndCol = 0;
            bool overLiteral = false;
            if (isWord("over")) {
                const Token overTok = cur();
                advance();
                if (!expectConstNumber(over)) return false;
                overLine = lastNumLine_;
                overCol = lastNumStartCol_;
                overEndCol = lastNumEndCol_;
                overLiteral = lastNumLiteral_;
                if (over < 0.0) {
                    return failAt(overTok, "`over` 后面不能是负数", "`over 0.6` 表示这段用 0.6 秒");
                }
                hasOver = true;
            }
            Ease ease = Ease::Linear;
            if (!parseOptionalEase(ease)) return false;

            if (!hasOver) {
                return fail("一行写完的轨道少了 `over 时长`",
                            "写法是 `起值 -> 终值 @起始 over 时长`；瞬间跳变写 `over 0`");
            }
            k0.time = start;
            k0.over = over;
            k0.overSet = true;
            k0.ease = ease;
            k1.time = start + over;
            // 一行写法里只有**起点**能从源码拖（终点是 start + over，不是一个数）。
            // 但 `over` 自己的位置记在 k0 上 —— 改时长就靠它（P4 双击改值）。
            if (overLine > 0) {
                k0.overLine = overLine;
                k0.overCol = overCol;
                k0.overEndCol = overEndCol;
                k0.overLiteral = overLiteral;
            }
            if (startLine > 0) {
                k0.timeSet = true;
                k0.timeLine = startLine;
                k0.timeCol = startCol;
                k0.timeEndCol = startEndCol;
                k0.timeLiteral = startLiteral;
            }

            track.isConstant = false;
            track.keys.clear();
            track.keys.push_back(std::move(k0));
            track.keys.push_back(std::move(k1));
            return true;
        }

        if (is(TokKind::At) || isWord("over")) {
            return fail("只有一个值后面不能写 `@` 或 `over`",
                        "要动起来就写 `起值 -> 终值 @起始 over 时长`；多个关键帧用 `{ }` 块");
        }
        Ease dummy = Ease::Linear;
        if (is(TokKind::Ident) && parseEase(cur().text, dummy)) {
            return fail("常量后面不用写缓动", "缓动挂在关键帧上：`1.0 @2.0 over 0.6 ease-out`");
        }

        track.isConstant = true;
        track.constant = a;
        return true;
    }

    bool parseKeyBlock(Track& track) {
        const Token open = cur();
        advance();  // '{'
        if (!expectNewline()) return false;

        std::vector<Keyframe> keys;
        for (;;) {
            if (eof()) {
                return failAt(open, "关键帧块没有闭合", "第 " + std::to_string(open.line) +
                                                            " 行的 `{` 一直没等到 `}`");
            }
            if (is(TokKind::Newline)) {
                advance();
                continue;
            }
            if (is(TokKind::RBrace)) {
                advance();
                break;
            }

            Keyframe k;
            k.line = cur().line;
            if (is(TokKind::Equals)) {
                return fail("关键帧的值不能是表达式",
                            "表达式本身就已经随时间变了；关键帧的值是常量，时间写在 `@` 后面");
            }
            if (!parseValueSpanned(k.value)) return false;
            if (is(TokKind::At)) {
                advance();
                if (!expectConstNumber(k.time)) return false;
                if (k.time < 0.0) return fail("时间不能是负数", "");
                k.timeSet = true;
                k.timeLine = lastNumLine_;
                k.timeCol = lastNumStartCol_;
                k.timeEndCol = lastNumEndCol_;
                k.timeLiteral = lastNumLiteral_;
            }
            if (isWord("over")) {
                advance();
                if (!expectConstNumber(k.over)) return false;
                k.overLine = lastNumLine_;
                k.overCol = lastNumStartCol_;
                k.overEndCol = lastNumEndCol_;
                k.overLiteral = lastNumLiteral_;
                if (k.over < 0.0) return fail("`over` 后面不能是负数", "");
                k.overSet = true;
            }
            if (!parseOptionalEase(k.ease)) return false;
            if (!expectNewline()) return false;
            keys.push_back(std::move(k));
        }

        if (keys.empty()) {
            return failAt(open, "关键帧块是空的", "至少要有一个关键帧，例如 `0.0 @0`");
        }
        if (!keys.front().timeSet) keys.front().time = 0.0;
        for (std::size_t i = 1; i < keys.size(); ++i) {
            if (!keys[i].timeSet) {
                return fail("第 " + std::to_string(i + 1) + " 个关键帧少了时间",
                            "除第一个之外都要写 `@秒数`，例如 `1.0 @2.0`");
            }
        }

        track.isConstant = false;
        track.keys = std::move(keys);
        return true;
    }

    // ---- 节点 ----
    void addHeaderProp(NodeDecl& n, const std::string& key, Value value, int line, int col) {
        PropDecl p;
        p.key = key;
        p.line = line;
        p.col = col;
        p.track.isConstant = true;
        p.track.line = line;
        p.track.constant = std::move(value);
        n.props.push_back(std::move(p));
    }

    bool parseNode(NodeDecl& n) {
        const Token head = cur();
        n.line = head.line;
        n.col = head.col;
        n.type = head.text;
        advance();

        // 名字：跟着类型后面，且**不是这个类型的属性名**。
        // （`rect at (0,0) ...` 里 `at` 是属性，不是名字。）
        if (is(TokKind::Ident) && !isPropName(n.type, cur().text)) {
            n.name = cur().text;
            advance();
        }

        // text 节点的「位置参数」：直接跟一个字符串就是内容。
        if (n.type == "text" && is(TokKind::String)) {
            Value v;
            v.kind = ValueKind::Text;
            v.text = cur().text;
            addHeaderProp(n, "text", std::move(v), cur().line, cur().col);
            advance();
        }

        // 头部属性 = 属性行去掉冒号：**常量 / 关键帧轨道 / 表达式三种都行**，和 `.key: …` 同构。
        //
        // 以前这里只认常量（表达式是后来单独加的一条分支，轨道根本进不来），于是
        // 「值从哪来」决定了「这条写在哪」—— 那是最费脑的一条规则，而且文档里
        // 三种说法互相打架（§1.3 说是风格、§3.1 说是硬规则、§4.3 说头部能写表达式）。
        // 现在头部和块里共用 parseInlineTrack()，规则只剩一条：
        // **多关键帧必须进花括号**（头部没有位置放 `key { … }`，那个 `{}` 是子节点体）。
        while (is(TokKind::Ident)) {
            const std::string key = cur().text;
            const Token keyToken = cur();
            advance();
            PropDecl p;
            p.key = key;
            p.line = keyToken.line;
            p.col = keyToken.col;
            if (!parseInlineTrack(p.track)) return false;
            p.track.line = keyToken.line;
            n.props.push_back(std::move(p));
        }

        if (is(TokKind::LBrace)) {
            const Token open = cur();
            advance();
            if (!expectNewline()) return false;
            if (!parseBody(n.children, n.props, open)) return false;
        } else {
            if (!expectNewline()) return false;
        }
        return true;
    }

    bool parseBody(std::vector<NodeDecl>& children, std::vector<PropDecl>& props,
                   const Token& open) {
        for (;;) {
            if (eof()) {
                return failAt(open, "花括号没有闭合", "第 " + std::to_string(open.line) +
                                                         " 行的 `{` 一直没等到 `}`");
            }
            if (is(TokKind::Newline)) {
                advance();
                continue;
            }
            if (is(TokKind::RBrace)) {
                advance();
                return expectNewline();
            }
            if (is(TokKind::Dot)) {
                PropDecl p;
                if (!parseProp(p)) return false;
                props.push_back(std::move(p));
                continue;
            }
            if (isWord("let")) {
                return fail("`let` 只能写在顶层",
                            "块里只能用外层已经定义好的 let；要新的名字就提到文件开头");
            }
            if (isWord("repeat")) {
                if (repeatDepth_ > 0) {
                    return fail("`repeat` 不能嵌套",
                                "v1 只支持一层：把内层手写出来，或者合并成一个值列表");
                }
                if (!parseRepeat(children)) return false;
                continue;
            }
            if (is(TokKind::Ident)) {
                NodeDecl n;
                if (!parseNode(n)) return false;
                children.push_back(std::move(n));
                continue;
            }
            return fail("花括号里只能写 `.属性` 行或子节点",
                        "子节点以类型关键字开头（`rect` / `text` / ...），属性行以 `.` 开头");
        }
    }

    static bool isPropName(const std::string& type, const std::string& key) {
        const TypeEntry* entry = findType(type);
        if (entry == nullptr) return false;
        return findSpec(*entry, key) != nullptr;
    }

    const std::vector<Token>& toks_;
    SceneDecl& out_;
    std::size_t i_ = 0;
    Diag diag_;
    bool extended_ = false;                    // .xmfscene（允许 let 等扩展语法）
    int repeatDepth_ = 0;                      // >0 = 正在解析 repeat 的体（禁止再嵌一层）
    std::vector<LocalBinding> locals_;         // `let` 绑定的表达式（编译期展开用）
    std::vector<std::string> expanding_;       // 正在展开的名字（防自引用）

    // 上一次 `expectConstNumber` 吃掉的源码范围（关键帧时间的可编辑区间）
    int lastNumLine_ = 0;
    int lastNumStartCol_ = 0;
    int lastNumEndCol_ = 0;
    bool lastNumLiteral_ = false;
};

// ===========================================================================
// 链接：查类型 / 属性 / 值 / 轨道
// ===========================================================================
std::string nodeLabel(const NodeDecl& n) {
    if (n.name.empty()) return "`" + n.type + "` 节点" + n.expandNote;
    return "节点 `" + n.name + "`（" + n.type + "）" + n.expandNote;
}

bool checkValue(Value& v, const PropSpec& spec, const NodeDecl& n, Diag& diag, int line, int col) {
    // 变量名别用 `where`：MSVC 里它是 C++/CLI 的上下文关键字，报错会很难懂。
    const std::string what = nodeLabel(n) + "的属性 `" + spec.name + "`";
    // 值写成了一个名字：最常见的原因是「用了 let 但漏了 `=`」，
    // 所以凡是真的当值用（不是词/颜色），都顺手提示一下。
    std::string nameHint;
    if (v.kind == ValueKind::Word) {
        nameHint = std::string("（`let` 的名字要写在 `= ` 后面：`.") + spec.name + ": = " + v.text +
                   "`）";
    }
    switch (spec.type) {
        case PType::Number:
            if (v.kind != ValueKind::Number) {
                diag = Diag{line, col, what + " 要一个数字，这里是" + describeValue(v), nameHint};
                return false;
            }
            return true;

        case PType::Vec2:
            if (v.kind != ValueKind::Vec2) {
                diag = Diag{line, col,
                            what + " 要一个向量 `(x, y)`，这里是" + describeValue(v),
                            "两个数用逗号隔开，括号是圆的"};
                return false;
            }
            return true;

        case PType::Scale:
            if (v.kind == ValueKind::Vec2) return true;
            if (v.kind == ValueKind::Number) {
                const float s = static_cast<float>(v.number.value);
                v.kind = ValueKind::Vec2;
                v.vec = Vec2{s, s};
                return true;
            }
            diag = Diag{line, col,
                        what + " 要么写一个数（等比），要么写 `(x, y)`，这里是" +
                            describeValue(v),
                        ""};
            return false;

        case PType::Color:
            if (v.kind == ValueKind::Color) return true;
            if (v.kind == ValueKind::Word) {
                ColorRole role = ColorRole::None;
                if (parseColorRole(v.text, role)) {
                    v.kind = ValueKind::Color;
                    v.color.role = role;
                    v.color.rgb = Color{};
                    return true;
                }
                std::vector<std::string> roles;
                for (int i = 0; i <= static_cast<int>(ColorRole::Surface); ++i) {
                    roles.emplace_back(colorRoleName(static_cast<ColorRole>(i)));
                }
                const std::string closest = suggest(roles, v.text);
                diag = Diag{line, col, what + " 不认识颜色 `" + v.text + "`",
                            (closest.empty() ? std::string() : closest + "  ") + "主题颜色：" +
                                colorRoleList() + "；也可以直接写 `#RRGGBB`"};
                return false;
            }
            diag = Diag{line, col,
                        what + " 要一个颜色，这里是" + describeValue(v),
                        "写主题颜色（" + colorRoleList() + "）或者 `#RRGGBB`"};
            return false;

        case PType::Text:
            if (v.kind == ValueKind::Text) return true;
            diag = Diag{line, col,
                        what + " 要一个带引号的字符串，这里是" + describeValue(v),
                        ""};
            return false;

        case PType::Width:
            if (v.kind == ValueKind::Number) return true;
            if (v.kind == ValueKind::Word) {
                WidthRole role = WidthRole::None;
                if (parseWidthRole(v.text, role)) {
                    v.number.role = role;
                    v.number.value = 0.0;
                    return true;
                }
                std::vector<std::string> roles;
                for (int i = 0; i <= static_cast<int>(WidthRole::Heavy); ++i) {
                    roles.push_back(widthRoleName(static_cast<WidthRole>(i)));
                }
                const std::string closest = suggest(roles, v.text);
                diag = Diag{line, col, what + " 不认识线宽 `" + v.text + "`",
                            (closest.empty() ? std::string() : closest + "  ") + "线宽：" +
                                widthRoleList() + "；也可以直接写数字"};
                return false;
            }
            diag = Diag{line, col,
                        what + " 要一个线宽（" + widthRoleList() + " 或数字），这里是" +
                            describeValue(v),
                        ""};
            return false;

        case PType::Font:
            if (v.kind == ValueKind::Text) return true;
            if (v.kind == ValueKind::Word) {
                for (int i = 0; i < spec.wordCount; ++i) {
                    if (v.text == spec.words[i]) return true;
                }
                diag = Diag{line, col, what + " 不认识字体角色 `" + v.text + "`",
                            "字体角色：body / mono；要指定族名就写带引号的 \"Segoe UI\""};
                return false;
            }
            diag = Diag{line, col,
                        what + " 要 `body` / `mono` 或带引号的族名，这里是" + describeValue(v),
                        ""};
            return false;

        case PType::Word:
        case PType::Flag: {
            if (v.kind != ValueKind::Word) {
                diag = Diag{line, col,
                            what + " 要一个名字，这里是" + describeValue(v),
                            ""};
                return false;
            }
            for (int i = 0; i < spec.wordCount; ++i) {
                if (v.text == spec.words[i]) return true;
            }
            std::string allowed;
            std::vector<std::string> words;
            words.reserve(static_cast<std::size_t>(std::max(0, spec.wordCount)));
            for (int i = 0; i < spec.wordCount; ++i) {
                if (!allowed.empty()) allowed += " / ";
                allowed += spec.words[i];
                words.emplace_back(spec.words[i]);
            }
            // 「是不是想写 `inkDim`？」—— 属性名和类型名早就有这条，值这一层以前没有，
            // 于是 `inkdim` / `left-midle` 这类只能自己对着可用列表一个个找。
            const std::string closest = suggest(words, v.text);
            diag = Diag{line, col, what + " 不认识 `" + v.text + "`",
                        (closest.empty() ? std::string() : closest + "  ") + "只能是：" + allowed};
            return false;
        }
        default:
            return true;
    }
}

bool checkTrack(PropDecl& p, const PropSpec& spec, const NodeDecl& n, Diag& diag) {
    Track& tr = p.track;
    // `curve` 的 x / y 只能是表达式：它们是 `u`（沿曲线 0..1）的函数，
    // 不是「时间的轨道」。反过来，写常量在这里也没有意义。
    // `particles` 的 x / y / dot-size / fade 同理，只是绑的是 `idx`（第几颗粒子）。
    const bool wantsExpr = spec.type == PType::ExprOnly;
    const bool particleProp =
        n.type == "particles" &&
        (spec.name == std::string("x") || spec.name == std::string("y") ||
         spec.name == std::string("dot-size") || spec.name == std::string("fade"));
    unsigned varFlags = 0;
    if (wantsExpr) varFlags |= kVarU;
    if (particleProp) varFlags |= kVarIdx;
    if ((wantsExpr || particleProp) && !tr.isExpr) {
        diag = Diag{p.line, p.col,
                    nodeLabel(n) + "的属性 `" + spec.name + "` 要写成表达式",
                    wantsExpr ? "它是 `u` 的函数（沿曲线 0..1），例如 `.x: = 1520 * u`"
                              : "它是 `idx` 的函数（第几颗粒子），例如 `.x: = 400 * cos(idx)`；"
                                "注意 x / y 是**局部坐标**（原点是节点的 at）"};
        return false;
    }
    if (tr.isConstant) {
        if (!checkValue(tr.constant, spec, n, diag, p.line, p.col)) return false;
        return true;
    }

    // 表达式（第三种来源）。只有「数值型」属性能写，并且算出来的类型要对得上。
    if (tr.isExpr) {
        const bool numeric = spec.type == PType::Number || spec.type == PType::Width ||
                             spec.type == PType::Vec2 || spec.type == PType::Scale ||
                             wantsExpr;
        if (!numeric) {
            diag = Diag{p.line, p.col,
                        nodeLabel(n) + "的属性 `" + spec.name + "` 不能写表达式",
                        "能写表达式的是数字、线宽、向量（`at` / `size` / `from` / `to` …）；"
                        "颜色、字符串、名字、开关不行"};
            return false;
        }
        ExprType type = ExprType::Number;
        std::string err;
        // 只有 curve 的 x / y 里 `u` 才有意义，别处写 `u` 直接报错。
        if (!checkExpr(tr.expr, type, err, varFlags)) {
            std::string extra;
            if (varFlags & kVarU) extra += "，外加 `u`（曲线参数）";
            if (varFlags & kVarIdx) extra += "，外加 `idx`（第几颗粒子）";
            diag = Diag{p.line, p.col,
                        nodeLabel(n) + "的属性 `" + spec.name + "` 的表达式：" + err,
                        "变量：" + exprVarList() + extra};
            return false;
        }
        if (spec.type == PType::Vec2 && type != ExprType::Vec2) {
            diag = Diag{p.line, p.col,
                        nodeLabel(n) + "的属性 `" + spec.name + "` 要向量，表达式算出来是数字",
                        "写成 `= (x, y)` 这种形式，两个分量各自可以是表达式"};
            return false;
        }
        if ((spec.type == PType::Number || spec.type == PType::Width || wantsExpr) &&
            type != ExprType::Number) {
            diag = Diag{p.line, p.col,
                        nodeLabel(n) + "的属性 `" + spec.name + "` 要数字，表达式算出来是向量",
                        ""};
            return false;
        }
        return true;  // Scale 两种都收（数字 = 等比）
    }

    if (tr.keys.size() < 2) {
        diag = Diag{p.line, p.col,
                    nodeLabel(n) + "的属性 `" + spec.name + "` 的轨道只有一个关键帧",
                    "一个关键帧等于常量，直接写值就好"};
        return false;
    }

    for (std::size_t i = 0; i < tr.keys.size(); ++i) {
        Keyframe& k = tr.keys[i];
        if (!checkValue(k.value, spec, n, diag, k.line, p.col)) return false;
        if (k.value.kind != tr.keys.front().value.kind) {
            diag = Diag{k.line, 0,
                        nodeLabel(n) + "的属性 `" + spec.name + "` 的关键帧值类型不一致",
                        "同一条轨道上的值要同一种类型"};
            return false;
        }
        if (i == 0) continue;

        const Keyframe& prev = tr.keys[i - 1];
        const double gap = k.time - prev.time;
        if (gap < 0.0) {
            diag = Diag{k.line, 0,
                        nodeLabel(n) + "的属性 `" + spec.name + "` 关键帧时间倒退了",
                        "上一帧在 " + secondsText(prev.time) + " 秒，这一帧在 " +
                            secondsText(k.time) + " 秒"};
            return false;
        }
        if (prev.overSet && prev.over > gap + 1e-9) {
            diag = Diag{k.line, 0,
                        nodeLabel(n) + "的属性 `" + spec.name + "` 关键帧区间重叠",
                        "从 " + secondsText(prev.time) + " 秒起要走 " + secondsText(prev.over) +
                            " 秒，但下一个关键帧在 " + secondsText(k.time) + " 秒"};
            return false;
        }
        if (!prev.overSet) tr.keys[i - 1].over = gap;
    }
    tr.keys.back().over = 0.0;  // 最后一帧没有下一段
    return true;
}

void collectNames(const NodeDecl& n, std::unordered_map<std::string, int>& names, Diag& diag,
                  bool& ok) {
    if (!ok) return;
    if (!n.name.empty()) {
        const auto it = names.find(n.name);
        if (it != names.end()) {
            diag = Diag{n.line, n.col, "节点名 `" + n.name + "` 重复了",
                        "第 " + std::to_string(it->second) + " 行已经用过这个名字"};
            ok = false;
            return;
        }
        names.emplace(n.name, n.line);
    }
    for (const NodeDecl& c : n.children) collectNames(c, names, diag, ok);
}

bool linkNode(NodeDecl& n, Diag& diag, int& nodeCount, double& duration, bool& ok) {
    if (!ok) return false;
    if (++nodeCount > 100000) {
        diag = Diag{n.line, n.col, "节点数超过上限 100000", "拆成多个场景文件分别渲染"};
        ok = false;
        return false;
    }

    const TypeEntry* entry = findType(n.type);
    if (entry == nullptr) {
        std::string hint = "可用类型：" + joinNames(implementedTypeNames());
        // 变量名别用 `near`：MSVC 把 near/far 当自家关键字，报错会很难懂。
        const std::string closest = suggest(implementedTypeNames(), n.type);
        if (!closest.empty()) hint = closest + "  " + hint;
        diag = Diag{n.line, n.col, "不认识的节点类型 `" + n.type + "`", hint};
        ok = false;
        return false;
    }
    if (entry->reserved) {
        diag = Diag{n.line, n.col,
                    "节点类型 `" + n.type + "` 还没实现（" + entry->note + "）",
                    "保留的类型名：" + joinNames(reservedTypeNames()) +
                        "；它们对外只暴露三个插头：时间 / 图层 / 变换"};
        ok = false;
        return false;
    }

    // 属性：重复定义 / 未知属性 / 值类型
    std::unordered_map<std::string, int> seen;
    for (PropDecl& p : n.props) {
        const auto dup = seen.find(p.key);
        if (dup != seen.end()) {
            diag = Diag{p.line, p.col,
                        nodeLabel(n) + "的属性 `" + p.key + "` 重复定义",
                        "第 " + std::to_string(dup->second) +
                            " 行已经写过；一个属性只能有一条轨道（要叠加就再包一层 group）"};
            ok = false;
            return false;
        }
        seen.emplace(p.key, p.line);

        const PropSpec* spec = findSpec(*entry, p.key);
        if (spec == nullptr) {
            std::vector<std::string> names;
            names.reserve(entry->props.size());
            for (const PropSpec& s : entry->props) names.emplace_back(s.name);
            const std::string closest = suggest(names, p.key);
            diag = Diag{p.line, p.col, nodeLabel(n) + "没有属性 `" + p.key + "`",
                        (closest.empty() ? std::string() : closest + "  ") +
                            "可用属性：" + propNameList(*entry)};
            ok = false;
            return false;
        }
        if (!checkTrack(p, *spec, n, diag)) {
            ok = false;
            return false;
        }
    }

    // 必需属性
    for (const PropSpec& s : entry->props) {
        if (!s.required) continue;
        if (seen.find(s.name) != seen.end()) continue;
        diag = Diag{n.line, n.col, nodeLabel(n) + "缺属性 `" + s.name + "`",
                    std::string("`") + n.type + "` 节点必须有 `" + s.name + "`"};
        ok = false;
        return false;
    }

    // 面形节点：至少要有一个填色或描边，否则它是看不见的
    if ((n.type == "rect" || n.type == "ellipse") && seen.find("fill") == seen.end() &&
        seen.find("stroke") == seen.end()) {
        diag = Diag{n.line, n.col, nodeLabel(n) + "既没有 `fill` 也没有 `stroke`",
                    "至少要写一个，否则这个节点什么也不画"};
        ok = false;
        return false;
    }

    // text：text / format 二选一，模板要能过
    if (n.type == "text") {
        const PropDecl* textProp = nullptr;
        const PropDecl* formatProp = nullptr;
        const PropDecl* valueProp = nullptr;
        for (const PropDecl& p : n.props) {
            if (p.key == "text") textProp = &p;
            if (p.key == "format") formatProp = &p;
            if (p.key == "value") valueProp = &p;
        }
        if (textProp != nullptr && formatProp != nullptr) {
            diag = Diag{n.line, n.col, nodeLabel(n) + "同时写了 `text` 和 `format`",
                        "二选一：固定内容用 `text \"...\"`，要填数字用 `format \"...{t:.2f}...\"`"};
            ok = false;
            return false;
        }
        if (textProp == nullptr && formatProp == nullptr) {
            diag = Diag{n.line, n.col, nodeLabel(n) + "没有内容",
                        "text 节点要写 `text \"内容\"`（或者直接跟一个字符串）或 `format \"模板\"`"};
            ok = false;
            return false;
        }
        if (formatProp != nullptr) {
            if (!formatProp->track.isConstant) {
                diag = Diag{formatProp->line, formatProp->col,
                            nodeLabel(n) + "的 `format` 不能是轨道",
                            "模板本身是常量；要变的数字放在 `value` 里，模板里写 `{v:.2f}`"};
                ok = false;
                return false;
            }
            TextVars vars;
            vars.hasValue = valueProp != nullptr;
            std::string err;
            (void)expandTextTemplate(formatProp->track.constant.text, vars, err);
            if (!err.empty()) {
                diag = Diag{formatProp->line, formatProp->col,
                            nodeLabel(n) + "的文字模板有问题：" + err, ""};
                ok = false;
                return false;
            }
        } else if (valueProp != nullptr) {
            diag = Diag{valueProp->line, valueProp->col,
                        nodeLabel(n) + "写了 `value` 却没有 `format`",
                        "`value` 只用来填模板里的 `{v}`；固定内容用 `text`"};
            ok = false;
            return false;
        }
    }

    // ticks：要画刻度数字时，模板也得在加载期过一遍（和 text 的 format 同一套检查）。
    // 放在这里而不是求值层：`--check` 就该报，不用等渲一帧。
    if (n.type == "ticks") {
        const PropDecl* formatProp = nullptr;
        for (const PropDecl& p : n.props) {
            if (p.key == "tick-format") formatProp = &p;
        }
        if (formatProp != nullptr) {
            if (!formatProp->track.isConstant) {
                diag = Diag{formatProp->line, formatProp->col,
                            nodeLabel(n) + "的 `label-format` 不能是轨道",
                            "刻度数字是模板（例如 `{v:.0f}`），不是动画属性"};
                ok = false;
                return false;
            }
            TextVars vars;
            vars.hasValue = true;
            std::string err;
            (void)expandTextTemplate(formatProp->track.constant.text, vars, err);
            if (!err.empty()) {
                diag = Diag{formatProp->line, formatProp->col,
                            nodeLabel(n) + "的刻度标签模板有问题：" + err,
                            "模板里 `{v}` 是这根刻度的值（`label-start + label-step * i`）"};
                ok = false;
                return false;
            }
        }
    }

    for (PropDecl& p : n.props) {
        duration = std::max(duration, p.track.endTime());
    }
    for (NodeDecl& c : n.children) {
        if (!linkNode(c, diag, nodeCount, duration, ok)) return false;
    }
    return ok;
}

// math 节点的公式在这里解析：和表达式一样，**语法错误要在加载期就报**，
// 不能拖到某一帧渲染时才发现（那时报错位置全丢了）。
bool linkFormulas(NodeDecl& n, Diag& diag) {
    if (n.type == "math") {
        const PropDecl* src = nullptr;
        for (const PropDecl& p : n.props) {
            if (p.key == "formula") src = &p;
        }
        if (src != nullptr) {
            FormulaPtr tree;
            std::string err;
            if (!parseFormula(src->track.constant.text, tree, err)) {
                diag = Diag{src->line, src->col, err,
                            "公式写法见 docs/language-syntax.md §5.9（`frac(a, b)` / `x^2` / `sqrt(x)`）"};
                return false;
            }
            n.formula = tree;
        }
    }
    for (NodeDecl& c : n.children) {
        if (!linkFormulas(c, diag)) return false;
    }
    return true;
}

bool linkScene(SceneDecl& scene, Diag& diag) {
    // 根属性：目前只有 canvas
    std::unordered_map<std::string, int> rootSeen;
    for (PropDecl& p : scene.props) {
        if (p.key != "canvas" && p.key != "duration") {
            diag = Diag{p.line, p.col, "场景顶层只能写 `.canvas`，这里是 `." + p.key + "`",
                        "画布写 `.canvas: (1920, 1080)`；其余属性属于具体节点"};
            return false;
        }
        if (rootSeen.count(p.key) != 0) {
            diag = Diag{p.line, p.col, "`." + p.key + "` 重复定义", ""};
            return false;
        }
        rootSeen.emplace(p.key, p.line);
        if (p.track.isExpr || !p.track.isConstant) {
            diag = Diag{p.line, p.col, "`." + p.key + "` 不能是轨道或表达式",
                        "画布和时长都是一整段就定下来的东西"};
            return false;
        }
        if (p.key == "duration") {
            if (p.track.constant.kind != ValueKind::Number) {
                diag = Diag{p.line, p.col,
                            "`.duration` 要一个数字（秒），这里是" +
                                describeValue(p.track.constant),
                            "例如 `.duration: 6`"};
                return false;
            }
            const double d = p.track.constant.number.value;
            if (!(d > 0.0)) {
                diag = Diag{p.line, p.col, "`.duration` 要大于 0", ""};
                return false;
            }
            scene.explicitDuration = d;
            continue;
        }
        if (p.track.constant.kind != ValueKind::Vec2) {
            diag = Diag{p.line, p.col,
                        "`.canvas` 要一个向量 `(宽, 高)`，这里是" + describeValue(p.track.constant),
                        "例如 `.canvas: (1920, 1080)`"};
            return false;
        }
        const double w = static_cast<double>(p.track.constant.vec.x);
        const double h = static_cast<double>(p.track.constant.vec.y);
        if (!(w > 0.0) || !(h > 0.0)) {
            diag = Diag{p.line, p.col, "`.canvas` 的宽高要大于 0", ""};
            return false;
        }
        scene.canvasW = w;
        scene.canvasH = h;
    }

    // 名字唯一
    std::unordered_map<std::string, int> names;
    bool ok = true;
    for (const NodeDecl& n : scene.children) collectNames(n, names, diag, ok);
    if (!ok) return false;

    int nodeCount = 0;
    double duration = 0.0;
    for (NodeDecl& n : scene.children) {
        if (!linkNode(n, diag, nodeCount, duration, ok)) return false;
        if (!linkFormulas(n, diag)) return false;
    }
    scene.nodeCount = nodeCount;
    // 显式 `.duration` 优先；否则取最晚的关键帧结束时间
    // （表达式不参与：它一直在变，没有「结束」）。
    scene.duration = scene.explicitDuration > 0.0 ? scene.explicitDuration : duration;

    // 声明顺序（稳定排序的最后一个键）
    int order = 0;
    std::vector<NodeDecl*> stack;
    for (NodeDecl& n : scene.children) stack.push_back(&n);
    // 先序展平，保证和文件里的顺序一致
    struct Walk {
        int& order;
        void operator()(NodeDecl& n) {
            n.order = order++;
            for (NodeDecl& c : n.children) (*this)(c);
        }
    } walk{order};
    for (NodeDecl& n : scene.children) walk(n);
    return true;
}

}  // namespace

std::string sceneTypeList() { return joinNames(implementedTypeNames()); }

// ---- 只读词表：给编辑器做补全（语言知识只有这一份，编辑器不再抄一份）----

void sceneTypeNames(std::vector<std::string>& out) {
    out = implementedTypeNames();
    for (const std::string& n : reservedTypeNames()) out.push_back(n);
}

void scenePropertyKeyNames(std::vector<std::string>& out) {
    out.clear();
    // 根节点的两条不在任何类型表里（它们只出现在顶层）
    out.push_back("canvas");
    out.push_back("duration");
    for (const std::string& type : implementedTypeNames()) {
        const TypeEntry* entry = findType(type);
        if (entry == nullptr) continue;
        for (const PropSpec& p : entry->props) {
            if (std::find(out.begin(), out.end(), std::string(p.name)) == out.end()) {
                out.push_back(p.name);
            }
        }
    }
}

void sceneKeywordNames(std::vector<std::string>& out) {
    out.clear();
    // 加载期语法（§12.1 / §12.3）
    for (const char* k : {"let", "repeat", "as"}) out.push_back(k);
    // 轨道语法（§3.3 / §3.4 / §3.6）
    for (const char* k : {"over", "linear", "ease-in", "ease-out", "ease-in-out"}) {
        out.push_back(k);
    }
    // 属性表里的枚举词（flag / 名字 / 锚点 / 端点样式）：直接用表本身
    for (const char* w : kLayerWords) out.push_back(w);
    for (const char* w : kFlagWords) out.push_back(w);
    for (const char* w : kBleedWords) out.push_back(w);
    for (const char* w : kAlignWords) out.push_back(w);
    for (const char* w : kValignWords) out.push_back(w);
    for (const char* w : kAxisWords) out.push_back(w);
    for (const char* w : kFontWords) out.push_back(w);
    for (const char* w : kArrowWords) out.push_back(w);
    for (const char* w : kAnchorWords) out.push_back(w);
    for (const char* w : kDimStyleWords) out.push_back(w);
    for (const char* w : kParticleShapeWords) out.push_back(w);
    // 颜色 / 线宽角色名（同一个来源：scene_types 里的枚举名）
    for (int i = 0; i <= static_cast<int>(ColorRole::Surface); ++i) {
        out.push_back(colorRoleName(static_cast<ColorRole>(i)));
    }
    for (int i = 0; i <= static_cast<int>(WidthRole::Heavy); ++i) {
        out.push_back(widthRoleName(static_cast<WidthRole>(i)));
    }
    // 去重（枚举词之间有重叠：on / off / left …）
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
}

// 属性允许的「名字」清单（编辑器做候选下拉用）。
// 候选表只有一份 —— 就是属性表本身；别在编辑器里再抄一遍词表（抄了必然漂移）。
bool scenePropertyWords(const std::string& nodeType, const std::string& prop,
                        std::vector<std::string>& out) {
    out.clear();
    const auto& table = typeTable();
    const auto it = table.find(nodeType);
    if (it == table.end()) return false;
    const PropSpec* spec = findSpec(it->second, prop);
    if (spec == nullptr || spec->wordCount <= 0) return false;
    for (int i = 0; i < spec->wordCount; ++i) out.push_back(spec->words[i]);
    return true;
}

bool parseSceneText(const std::string& source, const std::string& path, SceneDecl& out,
                    std::string& error, bool extended, Diag* outDiag) {
    out = SceneDecl{};
    out.path = path;

    // 留着原文：报错要贴出那一行
    out.lines.clear();
    std::string line;
    for (const char c : source) {
        if (c == '\n') {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            out.lines.push_back(line);
            line.clear();
        } else {
            line.push_back(c);
        }
    }
    if (!line.empty()) {
        if (line.back() == '\r') line.pop_back();
        out.lines.push_back(line);
    }

    std::vector<Token> tokens;
    Diag diag;
    if (!tokenize(source, tokens, diag)) {
        error = formatDiag(path, out.lines, diag);
        if (outDiag != nullptr) *outDiag = diag;
        return false;
    }

    Parser parser(tokens, out, extended);
    if (!parser.run()) {
        const Diag& d = parser.diag();
        if (outDiag != nullptr) *outDiag = d;
        error = formatDiag(path, out.lines, d);
        return false;
    }
    if (!linkScene(out, diag)) {
        error = formatDiag(path, out.lines, diag);
        if (outDiag != nullptr) *outDiag = diag;
        return false;
    }
    if (outDiag != nullptr) *outDiag = Diag{};
    return true;
}

bool loadSceneFile(const std::string& path, SceneDecl& out, std::string& error) {
    const std::wstring wpath = toWide(path);
    std::ifstream in{std::filesystem::path(wpath), std::ios::binary};
    if (!in) {
        error = "场景文件打不开：" + path + "\n";
        return false;
    }
    std::string source((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    stripUtf8Bom(source);
    // 扩展名决定方言：`.xmfscene` 允许 `let` 这类加载期展开的扩展语法，
    // `.mfscene` 保持简单（同样的内容写进 .mfscene 会报「只在 .xmfscene 里能用」）。
    const bool extended = endsWithNoCase(path, ".xmfscene");
    return parseSceneText(source, path, out, error, extended);
}

}  // namespace scene
}  // namespace mf
