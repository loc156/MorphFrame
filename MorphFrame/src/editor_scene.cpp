// ===========================================================================
// editor_scene.cpp —— v1 语法树 → 编辑器视图模型（迁移第 2 段的适配层）
// ===========================================================================
//
// 映射表（和 mfscene-v1.md §5 / §6 / §9 对齐；改之前先看 editor_scene.hpp 的三条约定）：
//
//   v1 写法                       视图模型
//   ----------------------------  ------------------------------------------------
//   .place.at = (960, 540)        PropDecl{"place.at", isConstant, Vec2{960,540}}
//   .paint.color = fg             PropDecl{"paint.color", isConstant, Color{Ink}}
//   .stack.layer = main           PropDecl{"stack.layer", isConstant, Word{"main"}}
//   .text = "你好"                PropDecl{"text", isConstant, Text{"你好"}}
//   .radius = -2                  PropDecl{"radius", isConstant, Number{-2}}（带符号也是字面量）
//   .place.rot = 0.3 + t          PropDecl{…, isExpr=true}（expr 留空，视图只当布尔用）
//   .points = [ (0,0), (1,1) ]    PropDecl{…, isExpr=true}（视图模型没有列表）
//   .stack.alpha = { @0 0; @2 1 } PropDecl{…, keys={Keyframe{0,…,value 0}, Keyframe{2,…,value 1}}}
//
// 位置：每个值都填 line / col / endCol（按码点、闭区间），endCol 走
// `v1::valueSpanInSource`（v1_surgery 里那个值结尾扫描器，只有一份）。
// 关键帧的时间也带位置（timeLine / timeCol / timeEndCol），拖关键帧要用；
// 时间不是纯数字（`@(1 + 7 * …)`）时 timeLiteral = false —— 拖动会冲掉推导，不给拖。
//
// 时长：v1 的规则（§4）—— 写了 `global.duration` 就用它，否则取所有帧表最晚的键，
// 再不行退回 2 秒。和 v1::prepareScene 同一条口径（视图模型只用来算帧数）。
// ===========================================================================

#include "editor_scene.hpp"

#include <cmath>
#include <cstdio>
#include <string>

#include "scene/v1/v1_ast.hpp"
#include "scene/v1/v1_dump.hpp"
#include "scene/v1/v1_eval.hpp"
#include "scene/v1/v1_lexer.hpp"
#include "scene/v1/v1_link.hpp"
#include "scene/v1/v1_parser.hpp"
#include "scene/v1/v1_surgery.hpp"
#include "scene/v1/v1_table.hpp"
#include "scene/v1/v1_types.hpp"

namespace mf {
namespace ed {
namespace {

// ---------------------------------------------------------------------------
// 小工具
// ---------------------------------------------------------------------------

// 数字字面量（含 `-2` / `+2` 这种带符号的）：§7.1 把带符号的数字也算数字字面量。
bool numberLiteral(const v1::Expr& e, double& out) {
    if (e.kind == v1::ExprKind::Number) {
        out = e.number;
        return true;
    }
    if (e.kind == v1::ExprKind::Unary && (e.unOp == v1::UnOp::Neg || e.unOp == v1::UnOp::Pos) &&
        e.a) {
        double inner = 0.0;
        if (!numberLiteral(*e.a, inner)) return false;
        out = (e.unOp == v1::UnOp::Neg) ? -inner : inner;
        return true;
    }
    return false;
}

// 随时间 / 求值作用域变化的名字：不能折成常量（折了视图就会把会动的值显示成死的）。
bool timeOrScopeName(const std::string& n) {
    return n == "t" || n == "frame" || n == "fps" ||  // §7.1 的内建量
           n == "i" || n == "u" ||                   // §9.3 点函数的作用域内建值
           n == "len" || n == "head";                // §13.11 路径自己的几何量
}

// v1 的六个颜色角色 → 视图模型的 ColorRole（主题角色的映射，和播放器 §A1 那份一致）
bool colorRoleOf(const std::string& name, scene::ColorRole& out) {
    if (name == "bg") out = scene::ColorRole::Bg;
    else if (name == "bgAlt") out = scene::ColorRole::Surface;
    else if (name == "fg") out = scene::ColorRole::Ink;
    else if (name == "fgDim") out = scene::ColorRole::InkDim;
    else if (name == "accent") out = scene::ColorRole::Accent;
    else if (name == "accent2") out = scene::ColorRole::Accent2;
    else return false;
    return true;
}

// 纯字面量 → 视图模型的值。false = 这不是字面量（调用方按表达式处理）。
// 注意枚举词和颜色角色都走 Ident：颜色角色先判，这样 `.paint.color = fg` 在
// 数据面板里显示 `fg`（而不是一个算好的色值），双击改值也能给颜色候选。
bool literalValue(const v1::Expr& e, scene::Value& out) {
    double num = 0.0;
    if (numberLiteral(e, num)) {
        out.kind = scene::ValueKind::Number;
        out.number.role = scene::WidthRole::None;
        out.number.value = num;
        return true;
    }
    switch (e.kind) {
        case v1::ExprKind::String:
            out.kind = scene::ValueKind::Text;
            out.text = e.text;
            return true;
        case v1::ExprKind::Vector: {
            if (e.args.size() != 2) return false;
            double x = 0.0;
            double y = 0.0;
            if (!numberLiteral(*e.args[0], x) || !numberLiteral(*e.args[1], y)) return false;
            out.kind = scene::ValueKind::Vec2;
            out.vec = Vec2{static_cast<float>(x), static_cast<float>(y)};
            return true;
        }
        case v1::ExprKind::Ident: {
            scene::ColorRole role = scene::ColorRole::None;
            if (colorRoleOf(e.text, role)) {
                out.kind = scene::ValueKind::Color;
                out.color.role = role;
                return true;
            }
            // 会动 / 作用域内的名字不是字面量：交给表达式那条路（视图里显示「表达式 · 第 N 行」）
            if (timeOrScopeName(e.text)) return false;
            // 其余名字（枚举词、`pi` / `tau` / `e`）原样保留：
            // 显示 "tau" 比显示 6.28319 更接近作者写的东西，改值也不会把它悄悄换成小数。
            out.kind = scene::ValueKind::Word;
            out.text = e.text;
            return true;
        }
        default:
            return false;
    }
}

// 折出来的常量 → 视图模型的值（帧表键值用：作者可能写 `@0 2 * 3`，链接期已经折好）
scene::Value valueFromFolded(const v1::Value& v) {
    scene::Value out;
    switch (v.kind) {
        case v1::ValueKind::Number:
            out.kind = scene::ValueKind::Number;
            out.number.value = v.number;
            break;
        case v1::ValueKind::Vector:
            out.kind = scene::ValueKind::Vec2;
            out.vec = Vec2{static_cast<float>(v.vec.x), static_cast<float>(v.vec.y)};
            break;
        case v1::ValueKind::Color: {
            out.kind = scene::ValueKind::Color;
            out.color.role = scene::ColorRole::None;
            const auto toByte = [](double c) {
                const double x = c < 0.0 ? 0.0 : (c > 1.0 ? 1.0 : c);
                return static_cast<int>(x * 255.0 + 0.5);
            };
            out.color.rgb = Color{static_cast<float>(v.color.r), static_cast<float>(v.color.g),
                                  static_cast<float>(v.color.b), static_cast<float>(v.color.a)};
            // 视图模型里的 Color 用 `text` 存十六进制（valueText 拼成 `#RRGGBB`）
            char hex[16];
            std::snprintf(hex, sizeof hex, "%02X%02X%02X", toByte(v.color.r), toByte(v.color.g),
                          toByte(v.color.b));
            out.text = hex;
            break;
        }
        case v1::ValueKind::String:
            out.kind = scene::ValueKind::Text;
            out.text = v.text;
            break;
        case v1::ValueKind::Enum:
            out.kind = scene::ValueKind::Word;
            out.text = v.text;
            break;
        case v1::ValueKind::Bool:
            // bool 不是属性类型（§5.2），只有表达式内部才有；这里只求不给视图爆掉
            out.kind = scene::ValueKind::Word;
            out.text = v.boolean ? "on" : "off";
            break;
    }
    return out;
}

scene::Ease easeOf(v1::Easing e) {
    switch (e) {
        case v1::Easing::Linear: return scene::Ease::Linear;
        case v1::Easing::EaseIn: return scene::Ease::In;
        case v1::Easing::EaseOut: return scene::Ease::Out;
        case v1::Easing::EaseInOut: return scene::Ease::InOut;
        default: return scene::Ease::Linear;
    }
}

// 值在源码里的列区间。扫不出来就退回起点（值的文本片段会退化成 1 个字符，
// 改值那一步会自己校验改完能不能解析，所以这里不硬报错）。
void fillPositions(const std::string& source, int& line, int& col, int& endCol) {
    endCol = col;
    if (source.empty() || line <= 0 || col <= 0) return;
    v1::SourceSpan span;
    std::string error;
    if (v1::valueSpanInSource(source, line, col, /*stopAtSpace=*/false, span, error)) {
        endCol = (span.endLine == span.line) ? span.endCol : span.col;
    }
}

// 从头往后扫一个"单独的词"（关键帧时间 / over 时长）：跨行的话不给拖，退回起点。
void fillWordPositions(const std::string& source, int line, int col, int& endCol, bool& onOneLine) {
    endCol = col;
    onOneLine = true;
    if (source.empty() || line <= 0 || col <= 0) return;
    v1::SourceSpan span;
    std::string error;
    if (v1::valueSpanInSource(source, line, col, /*stopAtSpace=*/true, span, error)) {
        endCol = span.endCol;
        onOneLine = (span.endLine == span.line);
    }
}

// ---------------------------------------------------------------------------
// 值源 → 轨道
// ---------------------------------------------------------------------------
void convertValueSource(const v1::Attr& attr, const std::string& source, scene::Track& tr) {
    tr.line = attr.line;
    const v1::ValueSource& vs = attr.value;

    switch (vs.kind) {
        case v1::ValueSource::Kind::Expr: {
            scene::Value literal;
            if (vs.expr && literalValue(*vs.expr, literal)) {
                literal.line = vs.expr->line;
                literal.col = vs.expr->col;
                fillPositions(source, literal.line, literal.col, literal.endCol);
                tr.isConstant = true;
                tr.isExpr = false;
                tr.constant = literal;
            } else {
                // 表达式：视图只把 isExpr 当布尔用，expr 留空（见 editor_scene.hpp 第 2 条）
                tr.isConstant = false;
                tr.isExpr = true;
            }
            return;
        }
        case v1::ValueSource::Kind::List:
            // 列表只有点表 / dash 图案（§9.3 / §13.10）：视图模型没有这一格，按表达式显示
            tr.isConstant = false;
            tr.isExpr = true;
            return;
        case v1::ValueSource::Kind::Table:
            break;
    }

    // ---- 帧表 ----
    // 键时间 / 键值 / over 都是常量表达式（§6），链接期已经折叠好；这里拿折叠结果当数值，
    // 键值仍然优先按「字面量」映射一遍 —— 这样 `@0 fg` 显示的是角色名，不是算好的色值。
    v1::FrameTable folded;
    v1::EvalReport report;
    v1::buildFrameTable(vs, folded, report);

    tr.isConstant = false;
    tr.isExpr = false;
    tr.keys.reserve(vs.keys.size());
    for (std::size_t i = 0; i < vs.keys.size(); ++i) {
        const v1::Key& k = vs.keys[i];
        scene::Keyframe kf;
        kf.timeSet = true;
        kf.line = k.line;
        kf.timeLine = k.line;
        kf.timeCol = k.col + 1;  // key.col 指向 `@`，时间从下一个字符开始
        bool oneLine = true;
        fillWordPositions(source, kf.timeLine, kf.timeCol, kf.timeEndCol, oneLine);
        kf.timeLiteral = (k.time != nullptr && k.time->kind == v1::ExprKind::Number) && oneLine;
        kf.ease = easeOf(k.easing);
        if (i < folded.keys.size()) kf.time = folded.keys[i].time;

        if (k.value) {
            scene::Value keyValue;
            if (!literalValue(*k.value, keyValue) && i < folded.keys.size()) {
                keyValue = valueFromFolded(folded.keys[i].value);
            }
            keyValue.line = k.value->line;
            keyValue.col = k.value->col;
            fillPositions(source, keyValue.line, keyValue.col, keyValue.endCol);
            kf.value = keyValue;
        }

        if (k.over) {
            kf.overSet = true;
            if (i < folded.keys.size() && folded.keys[i].over >= 0.0) kf.over = folded.keys[i].over;
            kf.overLine = k.over->line;
            kf.overCol = k.over->col;
            bool overOneLine = true;
            fillWordPositions(source, kf.overLine, kf.overCol, kf.overEndCol, overOneLine);
            kf.overLiteral = (k.over->kind == v1::ExprKind::Number) && overOneLine;
        }
        tr.keys.push_back(std::move(kf));
    }
}

// ---------------------------------------------------------------------------
// 节点
// ---------------------------------------------------------------------------
void convertNode(const v1::Node& n, const std::string& source, scene::NodeDecl& out,
                 int& order, double& maxKeyTime) {
    out.type = n.type;
    out.name = n.name;
    // §4：匿名 `global` 的默认名就是 `global` —— 节点树显示它，`global.canvas` 这类
    // 按名定位的操作（视图选中 / 改值目标）也要能找得到。
    if (out.name.empty() && out.type == "global") out.name = "global";
    out.line = n.line;
    out.col = n.col;
    out.order = order++;

    out.props.reserve(n.attrs.size());
    for (const v1::Attr& a : n.attrs) {
        scene::PropDecl p;
        p.key = a.pathText();  // 完整路径（paint.color）：和 --set-value 的写法一致
        p.line = a.line;
        p.col = a.col;
        convertValueSource(a, source, p.track);
        if (!p.track.keys.empty()) {
            const double last = p.track.keys.back().time;
            if (last > maxKeyTime) maxKeyTime = last;
        }
        out.props.push_back(std::move(p));
    }

    out.children.reserve(n.children.size());
    for (const v1::NodePtr& c : n.children) {
        if (!c) continue;
        out.children.emplace_back();
        convertNode(*c, source, out.children.back(), order, maxKeyTime);
    }
}

}  // namespace

void toViewModel(const v1::Scene& src, const std::string& path, const std::string& source,
                 scene::SceneDecl& out) {
    out = scene::SceneDecl{};
    out.path = path;

    int order = 0;
    double maxKeyTime = 0.0;
    out.children.reserve(src.nodes.size());
    for (const v1::NodePtr& n : src.nodes) {
        if (!n) continue;
        out.children.emplace_back();
        convertNode(*n, source, out.children.back(), order, maxKeyTime);
    }
    out.nodeCount = order;

    // ---- global：canvas / duration（§4：位置任意、匿名的名字就是 global）----
    const v1::Node* global = nullptr;
    for (const v1::NodePtr& n : src.nodes) {
        if (n && n->type == "global") {
            global = n.get();
            break;
        }
    }
    double explicitDuration = -1.0;
    if (global != nullptr) {
        if (const v1::Attr* canvas = global->findAttr("canvas")) {
            const v1::Expr* e =
                (canvas->value.kind == v1::ValueSource::Kind::Expr) ? canvas->value.expr.get()
                                                                    : nullptr;
            scene::Value v;
            if (e != nullptr && literalValue(*e, v) && v.kind == scene::ValueKind::Vec2) {
                out.canvasW = v.vec.x;
                out.canvasH = v.vec.y;
            }
        }
        if (const v1::Attr* duration = global->findAttr("duration")) {
            const v1::Expr* e = (duration->value.kind == v1::ValueSource::Kind::Expr)
                                    ? duration->value.expr.get()
                                    : nullptr;
            const bool literal = e != nullptr && e->kind == v1::ExprKind::Number;
            if (literal) {
                explicitDuration = e->number;
            } else if (e != nullptr) {
                // `global.duration = 6 * 1.5` 这种也是常量，折一下
                v1::EvalContext ctx;
                ctx.constantOnly = true;
                v1::EvalReport report;
                v1::Value v;
                if (v1::evalExpr(*e, ctx, v, report) && v.isNumber()) explicitDuration = v.number;
            }
        }
    }
    out.explicitDuration = explicitDuration;
    if (explicitDuration > 0.0) {
        out.duration = explicitDuration;
    } else if (maxKeyTime > 0.0) {
        out.duration = maxKeyTime;  // 和 v1::prepareScene 一样：自动时长 = 最晚的键
    } else {
        out.duration = 2.0;
    }
}

bool parseForEditor(const std::string& text, const std::string& path, v1::Scene& outScene,
                    scene::SceneDecl& outDecl, std::string& error, int& line, int& col) {
    line = 0;
    col = 0;

    v1::Scene scene;
    v1::ParseError parseError;
    if (!v1::parseScene(text, scene, parseError)) {
        error = v1::formatDiagnostic(path, text, parseError.line, parseError.col,
                                     parseError.message);
        line = parseError.line;
        col = parseError.col;
        return false;
    }

    // 链接（§3：解析不依赖属性表，属性 / 类型 / 结构规则都在这一层）
    v1::LinkResult link;
    if (!v1::linkScene(scene, link)) {
        error = v1::formatLinkReport(link, path, &text);
        for (const v1::Diagnostic& d : link.diags) {
            if (d.severity != v1::Severity::Error) continue;
            line = d.line;
            col = d.col;
            break;
        }
        return false;
    }

    toViewModel(scene, path, text, outDecl);
    outScene = std::move(scene);
    return true;
}

// ---------------------------------------------------------------------------
// 词法：v1 token → 编辑器认的 scene::TokKind
// ---------------------------------------------------------------------------
// 编辑器那一侧只按 token 的 kind 上色（editor_views.cpp 的 inkOfToken），所以映射只要
// **颜色等价**就够，不需要把 v1 的语义带过去。三处「v0.2 没有对应词」的处理：
//   · `;`（帧表的分隔符）→ Comma：都是标点，都上 Dim 色；
//   · `^`（幂）→ Star：算术运算符，都上 Dim 色；
//   · `if` / `and` / `or` / `not` / `over`（§7.5 的五个保留字）→ Ident，**text 原样保留**：
//     着色和补全都靠词表认它们（v1 那边它们不是「类型词」而是关键字，见 v1_names）。
namespace {

scene::TokKind mapKind(v1::Tok k) {
    switch (k) {
        case v1::Tok::End: return scene::TokKind::End;
        case v1::Tok::Ident: return scene::TokKind::Ident;
        case v1::Tok::Number: return scene::TokKind::Number;
        case v1::Tok::String: return scene::TokKind::String;
        case v1::Tok::LBrace: return scene::TokKind::LBrace;
        case v1::Tok::RBrace: return scene::TokKind::RBrace;
        case v1::Tok::LParen: return scene::TokKind::LParen;
        case v1::Tok::RParen: return scene::TokKind::RParen;
        case v1::Tok::LBracket: return scene::TokKind::LBracket;
        case v1::Tok::RBracket: return scene::TokKind::RBracket;
        case v1::Tok::Comma: return scene::TokKind::Comma;
        case v1::Tok::Semi: return scene::TokKind::Comma;  // 见上
        case v1::Tok::At: return scene::TokKind::At;
        case v1::Tok::Dot: return scene::TokKind::Dot;
        case v1::Tok::Assign: return scene::TokKind::Equals;
        case v1::Tok::Plus: return scene::TokKind::Plus;
        case v1::Tok::Minus: return scene::TokKind::Minus;
        case v1::Tok::Star: return scene::TokKind::Star;
        case v1::Tok::Slash: return scene::TokKind::Slash;
        case v1::Tok::Percent: return scene::TokKind::Percent;
        case v1::Tok::Caret: return scene::TokKind::Star;  // 见上
        case v1::Tok::Lt: return scene::TokKind::Lt;
        case v1::Tok::Le: return scene::TokKind::Le;
        case v1::Tok::Gt: return scene::TokKind::Gt;
        case v1::Tok::Ge: return scene::TokKind::Ge;
        case v1::Tok::EqEq: return scene::TokKind::EqEq;
        case v1::Tok::NotEq: return scene::TokKind::Ne;
        case v1::Tok::KwIf:
        case v1::Tok::KwAnd:
        case v1::Tok::KwOr:
        case v1::Tok::KwNot:
        case v1::Tok::KwOver: return scene::TokKind::Ident;  // 见上（text 保留原词）
    }
    return scene::TokKind::Ident;
}

}  // namespace

bool tokenizeForEditor(const std::string& text, std::vector<scene::Token>& out, scene::Diag& diag) {
    std::vector<v1::Token> tokens;
    v1::LexError error;
    const bool ok = v1::tokenize(text, tokens, error);

    out.clear();
    out.reserve(tokens.size());
    for (const v1::Token& t : tokens) {
        scene::Token e;
        e.kind = mapKind(t.kind);
        e.text = t.text;  // Ident 的名字 / String 的内容 / Number 的原始字面量
        e.number = t.number;
        e.line = t.line;
        e.col = t.col;  // 两边都是 1 起、按码点
        out.push_back(std::move(e));
    }

    diag = scene::Diag{};
    if (!ok) {
        diag.line = error.line;
        diag.col = error.col;
        diag.message = error.message;
    }
    return ok;
}

}  // namespace ed
}  // namespace mf
