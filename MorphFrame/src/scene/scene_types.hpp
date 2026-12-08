#pragma once

// ===========================================================================
// scene_types.hpp —— 场景语言的值 / 轨道 / AST / 诊断
// ===========================================================================
//
// 正式语法规则见 docs/language-syntax.md。这里只放数据结构，三条对应
// scene-model.md 的约定不能破：
//
//   1. 一切都是时间的函数：属性 = 常量 or 关键帧轨道，没有第三种来源（§3.2）。
//   2. 没有「动画对象」这一层：动画只是属性上的关键帧（§16）。
//   3. 纯函数：这些结构**只读**，求值不写回任何东西，所以任意跳帧、乱序、
//      并行渲染都不会互相影响（§1）。
//
// 这一层不 include 任何 Windows 头，和 draw_list.hpp 一样只在 std + 主题上工作。
// ===========================================================================

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "render/draw_list.hpp"
#include "scene_expr.hpp"
#include "scene_formula.hpp"
#include "theme.hpp"

namespace mf {
namespace scene {

// ===========================================================================
// 主题角色
// ===========================================================================
// 场景文件里不写色值，写「角色名」：ink / inkDim / accent ...。这样同一个场景
// 换 --theme 立刻是另一套配色，而版式（谁大谁小、谁让位）完全不变。
//
// 同理线宽写 hair / body / heavy，字体写 body / mono —— 都是主题的一部分。
// 需要一次性颜色时才写 #RRGGBB。
enum class ColorRole : int { None = -1, Bg = 0, Ink, InkDim, Accent, Accent2, Surface };
enum class WidthRole : int { None = -1, Hair = 0, Body, Heavy };
enum class FontRole : int { None = -1, Body = 0, Mono };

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

// 给报错用的候选清单：「可用：bg / ink / ...」。
inline std::string colorRoleList() {
    std::string s;
    for (int i = 0; i <= static_cast<int>(ColorRole::Surface); ++i) {
        if (!s.empty()) s += " / ";
        s += colorRoleName(static_cast<ColorRole>(i));
    }
    return s;
}

inline std::string widthRoleList() {
    std::string s;
    for (int i = 0; i <= static_cast<int>(WidthRole::Heavy); ++i) {
        if (!s.empty()) s += " / ";
        s += widthRoleName(static_cast<WidthRole>(i));
    }
    return s;
}

inline bool parseColorRole(std::string_view name, ColorRole& out) {
    for (int i = 0; i <= static_cast<int>(ColorRole::Surface); ++i) {
        const ColorRole r = static_cast<ColorRole>(i);
        if (name == colorRoleName(r)) {
            out = r;
            return true;
        }
    }
    return false;
}

inline bool parseWidthRole(std::string_view name, WidthRole& out) {
    for (int i = 0; i <= static_cast<int>(WidthRole::Heavy); ++i) {
        const WidthRole r = static_cast<WidthRole>(i);
        if (name == widthRoleName(r)) {
            out = r;
            return true;
        }
    }
    return false;
}

inline Color roleColor(const Theme& th, ColorRole r) {
    switch (r) {
        case ColorRole::Bg: return th.bg;
        case ColorRole::Ink: return th.ink;
        case ColorRole::InkDim: return th.inkDim;
        case ColorRole::Accent: return th.accent;
        case ColorRole::Accent2: return th.accent2;
        case ColorRole::Surface: return th.surface;
        default: return Color{};
    }
}

inline float roleWidth(const Theme& th, WidthRole r) {
    switch (r) {
        case WidthRole::Hair: return th.hair;
        case WidthRole::Body: return th.body;
        case WidthRole::Heavy: return th.heavy;
        default: return 1.0f;
    }
}

// ===========================================================================
// 值
// ===========================================================================
// 只有五种字面量形态。**没有 record / list / 函数值** —— 那些等表达式层一起来
// （见 docs/language-syntax.md「这一版没有的东西」）。
//
// 颜色和线宽是「引用」而不是立即值：具体色值要等 --theme 定下来才知道，
// 所以求值时才解析。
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
    // Text：字符串字面量；Word：不带引号的标识符（on / sin / left / mono …）。
    // 两者的区别只在于「有没有引号」，链接期按属性类型判断该收哪一种。
    std::string text;
    // 源码里这个值的位置（编辑器改值用：只替换这一段）。列按码点，闭区间。
    int line = 0;
    int col = 0;
    int endCol = 0;
};

// ===========================================================================
// 缓动
// ===========================================================================
// 缓动作用在归一化时间 u ∈ [0,1] 上，**不作用在值上**（scene-model §5.1）。
// 加曲线就改这张表；名字进场景文件，所以是契约的一部分。
enum class Ease : int { Linear = 0, In, Out, InOut };

inline const char* easeName(Ease e) {
    switch (e) {
        case Ease::In: return "ease-in";
        case Ease::Out: return "ease-out";
        case Ease::InOut: return "ease-in-out";
        default: return "linear";
    }
}

inline std::string easeList() { return "linear / ease-in / ease-out / ease-in-out"; }

inline bool parseEase(std::string_view name, Ease& out) {
    if (name == "linear") {
        out = Ease::Linear;
        return true;
    }
    if (name == "ease-in") {
        out = Ease::In;
        return true;
    }
    if (name == "ease-out") {
        out = Ease::Out;
        return true;
    }
    if (name == "ease-in-out") {
        out = Ease::InOut;
        return true;
    }
    return false;
}

inline double easeU(Ease e, double u) {
    u = std::clamp(u, 0.0, 1.0);
    switch (e) {
        case Ease::In: return u * u;
        case Ease::Out: return 1.0 - (1.0 - u) * (1.0 - u);
        case Ease::InOut: return u < 0.5 ? 2.0 * u * u : 1.0 - 2.0 * (1.0 - u) * (1.0 - u);
        default: return u;
    }
}

// ===========================================================================
// 轨道
// ===========================================================================
struct Keyframe {
    double time = 0.0;  // 秒
    double over = 0.0;  // 到下一个关键帧的时长；链接期补齐，最后一个不用
    bool timeSet = false;
    bool overSet = false;
    Ease ease = Ease::Linear;
    Value value;
    int line = 0;
    // 源码里 `@` 后面那段时间的**位置**（编辑器拖关键帧时只替换这一段）
    int timeLine = 0;         // 1 起
    int timeCol = 0;          // 1 起，按码点
    int timeEndCol = 0;       // 闭区间，按码点（表达式也能整段换掉）
    bool timeLiteral = true;  // 时间是纯数字？表达式（`@t1`）不给拖 —— 拖了会冲掉推导
    // `over 时长` 的位置（改时长用；和 time 一样是闭区间、按码点）
    int overLine = 0;
    int overCol = 0;
    int overEndCol = 0;
    bool overLiteral = false;
};

struct Track {
    bool isConstant = true;
    // 第三种来源：表达式（`= 200 + 920 * frac(t / 6)`）。它和常量/关键帧一样，
    // 只是「时间的函数」的一种写法 —— 判断逻辑不会因为它是表达式而特殊对待。
    bool isExpr = false;
    Value constant;
    Expr expr;
    std::vector<Keyframe> keys;  // isConstant == false 时：time 升序
    int line = 0;

    // 轨道的结束时间（自动时长用，`scene-model.md` §14B）。
    // 表达式**不参与**：它一直在变，没有「结束」。要定长度就写场景级 `.duration`。
    double endTime() const {
        if (isConstant || isExpr || keys.empty()) return 0.0;
        return keys.back().time;
    }
};

struct PropDecl {
    std::string key;
    Track track;
    int line = 0;
    int col = 0;
};

struct NodeDecl {
    std::string type;
    std::string name;
    int line = 0;
    int col = 0;
    std::vector<PropDecl> props;
    std::vector<NodeDecl> children;
    int order = 0;  // 展平后的声明顺序（稳定排序的最后一个键）
    // 只有 repeat 展开出来的节点会写：`（repeat 第 3 次：i=2）`。诊断里带上去，
    // 否则 20 个副本报错时全指着模板那一行，看不出是哪一次出的问题。
    std::string expandNote;
    // 只有 `math` 节点用：加载期就把公式源码解析成语法树，之后每帧只是排版。
    // 放在这里的原因和「表达式在解析期就编译好」一样：语法错误要当场报，不要等渲染。
    FormulaPtr formula;
};

struct SceneDecl {
    std::string path;
    double canvasW = 1920.0;
    double canvasH = 1080.0;
    std::vector<PropDecl> props;  // 根节点属性（canvas / duration）
    std::vector<NodeDecl> children;
    int nodeCount = 0;
    double explicitDuration = -1.0;   // `.duration`，负数 = 没写
    double duration = 0.0;            // 生效的时长（显式优先，否则取最晚轨道结束）
    std::vector<std::string> lines;   // 原文，报错时贴出来
};

// ===========================================================================
// 采样
// ===========================================================================
// 一条轨道在时刻 t 的样子：一段（a -> b）加一个**已经套过缓动**的 u。
// b == nullptr 表示「钳住了」（第一个关键帧之前 / 最后一个之后），取 a 就好。
//
// 区间时长用关键帧自己的 over；over 比两帧之间的间隔短时，走完就停在那儿等
// 下一个关键帧（「提前到位」是合法的）。这跟 scene-model §3.3 的钳制规则一致。
struct Sample {
    const Value* a = nullptr;
    const Value* b = nullptr;
    double u = 0.0;
};

inline Sample sampleAt(const Track& tr, double t) {
    if (tr.isConstant || tr.keys.empty()) return Sample{&tr.constant, nullptr, 0.0};

    const std::vector<Keyframe>& k = tr.keys;
    if (t <= k.front().time) return Sample{&k.front().value, nullptr, 0.0};
    if (t >= k.back().time) return Sample{&k.back().value, nullptr, 0.0};

    std::size_t i = 0;
    for (std::size_t j = 0; j < k.size(); ++j) {
        if (k[j].time <= t) {
            i = j;
        } else {
            break;
        }
    }
    if (i + 1 >= k.size()) return Sample{&k[i].value, nullptr, 0.0};

    const double gap = k[i + 1].time - k[i].time;
    const double dur = k[i].over > 0.0 ? k[i].over : gap;
    const double u = dur > 0.0 ? (t - k[i].time) / dur : 1.0;
    return Sample{&k[i].value, &k[i + 1].value, easeU(k[i].ease, u)};
}

// ===========================================================================
// 文字模板
// ===========================================================================
// 文字是**唯一**能显示数字的节点类型，而数字要跟着时间变（读数面板、帧号）。
// 表达式层还没做，所以这一版只给一个「填洞」机制：
//
//     format "位移 {v:.2f} m"   +   value: 0 -> 6.4 @0 over 6
//     format "frame {frame:04d}   t {t:.3f}s"
//
// 洞里能填的变量只有四个：`v`（本节点的 value）、`t`、`frame`、`fps`。
// 这不是表达式——没有算术、没有函数，所以不会把语言推到「图灵完备」那一步。
struct TextVars {
    double value = 0.0;
    bool hasValue = false;
    double t = 0.0;
    long long frame = 0;
    double fps = 60.0;
};

namespace detail {

inline bool buildSpecFormat(const std::string& spec, bool isInteger, const char* fallback,
                            std::string& fmt, std::string& error, const std::string& whole) {
    if (spec.empty()) {
        fmt = fallback;
        return true;
    }

    std::size_t p = 0;
    std::string flags;
    // 先吃标志位：0 = 补零，+ = 强制显示符号（读数里 -0.500 / +0.866 都要能看出来），
    // - / 空格照抄 printf 的意思。
    while (p < spec.size() &&
           (spec[p] == '0' || spec[p] == '+' || spec[p] == '-' || spec[p] == ' ')) {
        flags.push_back(spec[p]);
        ++p;
    }
    std::string width;
    while (p < spec.size() && spec[p] >= '0' && spec[p] <= '9') width.push_back(spec[p++]);
    std::string prec;
    if (p < spec.size() && spec[p] == '.') {
        ++p;
        std::string digits;
        while (p < spec.size() && spec[p] >= '0' && spec[p] <= '9') digits.push_back(spec[p++]);
        if (digits.empty()) {
            error = "文字模板的格式 `" + spec + "` 里小数点后面缺位数";
            return false;
        }
        prec = "." + digits;
    }
    if (p >= spec.size()) {
        error = "文字模板的格式 `" + spec + "` 少了结尾：要 `f`（小数）或 `d`（整数）";
        return false;
    }
    const char conv = spec[p++];
    if (p != spec.size()) {
        error = "文字模板的格式 `" + spec + "` 多了一个字符 `" + spec.substr(p) + "`";
        return false;
    }
    if (conv == 'd') {
        if (!isInteger) {
            error = "`{" + whole + "}` 里不能用 `d`：它是小数，请用 `f`（例如 `{t:.2f}`）";
            return false;
        }
        fmt = "%" + flags + width + "lld";
        return true;
    }
    if (conv == 'f') {
        if (isInteger) {
            error = "`{" + whole + "}` 里不能用 `f`：" + whole + " 是整数，请写 `04d`";
            return false;
        }
        fmt = "%" + flags + width + (prec.empty() ? ".2f" : prec + "f");
        return true;
    }
    error = "文字模板的格式 `" + spec + "` 结尾要是 `f` 或 `d`，这里是 `" + std::string(1, conv) + "`";
    return false;
}

}  // namespace detail

inline std::string expandTextTemplate(const std::string& pattern, const TextVars& vars,
                                      std::string& error) {
    std::string out;
    for (std::size_t i = 0; i < pattern.size();) {
        const char c = pattern[i];
        if (c == '{') {
            if (i + 1 < pattern.size() && pattern[i + 1] == '{') {
                out.push_back('{');
                i += 2;
                continue;
            }
            const std::size_t close = pattern.find('}', i + 1);
            if (close == std::string::npos) {
                error = "文字模板里的 `{` 没有对应的 `}`";
                return std::string();
            }
            const std::string body = pattern.substr(i + 1, close - i - 1);
            i = close + 1;

            std::string name = body;
            std::string spec;
            const std::size_t colon = body.find(':');
            if (colon != std::string::npos) {
                name = body.substr(0, colon);
                spec = body.substr(colon + 1);
            }

            std::string fmt;
            std::string err;
            if (name == "v") {
                if (!vars.hasValue) {
                    error = "文字模板里用了 `{v}`，但这个节点没有 `.value`";
                    return std::string();
                }
                if (!detail::buildSpecFormat(spec, false, "%.2f", fmt, err, body)) {
                    error = err;
                    return std::string();
                }
                char buf[96];
                std::snprintf(buf, sizeof buf, fmt.c_str(), vars.value);
                out += buf;
            } else if (name == "t") {
                if (!detail::buildSpecFormat(spec, false, "%.2f", fmt, err, body)) {
                    error = err;
                    return std::string();
                }
                char buf[96];
                std::snprintf(buf, sizeof buf, fmt.c_str(), vars.t);
                out += buf;
            } else if (name == "fps") {
                if (!detail::buildSpecFormat(spec, false, "%.0f", fmt, err, body)) {
                    error = err;
                    return std::string();
                }
                char buf[96];
                std::snprintf(buf, sizeof buf, fmt.c_str(), vars.fps);
                out += buf;
            } else if (name == "frame") {
                if (!detail::buildSpecFormat(spec, true, "%lld", fmt, err, body)) {
                    error = err;
                    return std::string();
                }
                char buf[96];
                std::snprintf(buf, sizeof buf, fmt.c_str(), vars.frame);
                out += buf;
            } else {
                error = "文字模板里不认识 `{" + name + "}`，可用：{v} / {t} / {frame} / {fps}";
                return std::string();
            }
            continue;
        }
        if (c == '}' && i + 1 < pattern.size() && pattern[i + 1] == '}') {
            out.push_back('}');
            i += 2;
            continue;
        }
        if (c == '}') {
            error = "文字模板里单独出现了 `}`（要写 `}}` 才是字符本身）";
            return std::string();
        }
        out.push_back(c);
        ++i;
    }
    return out;
}

// ===========================================================================
// 诊断
// ===========================================================================
// 一条错误 = 位置 + 一句话 + 可选的「下一步」。文案全部是中文，因为写场景的人
// 是中文用户，报错质量决定试错体验（scene-model §10）。硬停，不做错误恢复。
struct Diag {
    int line = 0;  // 1 起；0 = 没有位置（文件级错误）
    int col = 0;
    std::string message;
    std::string hint;

    bool empty() const { return message.empty(); }
};

// 把原文里的一行拿出来给报错用（超长截断，带省略号）。
inline std::string sourceLineFor(const std::vector<std::string>& lines, int line) {
    if (line <= 0 || static_cast<std::size_t>(line) > lines.size()) return std::string();
    std::string s = lines[static_cast<std::size_t>(line - 1)];
    constexpr std::size_t kMax = 110;
    if (s.size() > kMax) {
        std::size_t cut = kMax;
        while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;
        s = s.substr(0, cut) + "…";
    }
    return s;
}

// 报错的样子（这是**契约**，文档里贴的就是它）：
//
//   场景文件 scenes\poster.mfscene 第 12 行第 9 列：不认识的节点类型 `cirlce`
//     12 | cirlce c at (0,0) {
//        | ^
//     可用类型：group / rect / roundrect / ellipse / line / text / grid / ticks / plot
//     是不是想写 `circle`？
//
inline std::string formatDiag(const std::string& path, const std::vector<std::string>& lines,
                              const Diag& d) {
    std::string out = "场景文件 " + path;
    if (d.line > 0) {
        out += " 第 " + std::to_string(d.line) + " 行";
        if (d.col > 0) out += "第 " + std::to_string(d.col) + " 列";
    }
    out += "：" + d.message + "\n";

    const std::string src = sourceLineFor(lines, d.line);
    if (!src.empty()) {
        const std::string num = std::to_string(d.line);
        out += "  " + num + " | " + src + "\n";
        // 列号要按终端显示宽度对齐：UTF-8 的多字节字符占 2 格。原文里的中文
        // 在 PowerShell 里是双宽，所以按「码点计数」补空格会让 ^ 偏左。
        std::string pad;
        const std::size_t limit = std::min<std::size_t>(static_cast<std::size_t>(std::max(d.col - 1, 0)),
                                                       src.size());
        std::size_t i = 0;
        while (i < limit) {
            const unsigned char c = static_cast<unsigned char>(src[i]);
            if (c < 0x80) {
                pad += ' ';
                i += 1;
            } else {
                // 双宽字符：两个空格，但 `^` 的定位按码点数算，所以这里只数一次。
                std::size_t len = 1;
                if ((c & 0xE0) == 0xC0) len = 2;
                else if ((c & 0xF0) == 0xE0) len = 3;
                else if ((c & 0xF8) == 0xF0) len = 4;
                pad += "  ";
                i += len;
            }
        }
        out += "  " + std::string(num.size(), ' ') + " | " + pad + "^\n";
    }
    if (!d.hint.empty()) out += "  " + d.hint + "\n";
    return out;
}

}  // namespace scene
}  // namespace mf
