// ===========================================================================
// v1_parser.cpp —— §3 / §5 / §6 / §7 的语法实现
// ===========================================================================
//
// 写法是"递归下降 + 一层一层照抄文法"。§7.2 的优先级在那五行里，一个字符都不用猜：
//
//   or    := and ("or" and)*
//   and   := not ("and" not)*
//   not   := ["not"] cmp
//   cmp   := add [("<"|"<="|">"|">="|"=="|"!=") add]      # 不连写
//   add   := mul (("+"|"-") mul)*
//   mul   := pow (("*"|"/"|"%") pow)*
//   pow   := unary ("^" pow)                              # 右结合
//   unary := ("-"|"+") unary | postfix
//   postfix := primary ("." ("x"|"y"))*
//
// 注意 `not := ["not"] cmp` 这条：`not` 绑得**比比较松**，所以 `not a < b` 是 `not (a < b)`。
// 这不是笔误，是按文法抄的。
// ===========================================================================

#include "scene/v1/v1_parser.hpp"

#include <utility>
#include <vector>

#include "scene/v1/v1_lexer.hpp"

namespace mf {
namespace v1 {
namespace {

bool isCmpTok(Tok k) {
    return k == Tok::Lt || k == Tok::Le || k == Tok::Gt || k == Tok::Ge || k == Tok::EqEq ||
           k == Tok::NotEq;
}

BinOp cmpOpOf(Tok k) {
    switch (k) {
        case Tok::Lt: return BinOp::Lt;
        case Tok::Le: return BinOp::Le;
        case Tok::Gt: return BinOp::Gt;
        case Tok::Ge: return BinOp::Ge;
        case Tok::EqEq: return BinOp::Eq;
        default: return BinOp::Ne;
    }
}

class Parser {
public:
    Parser(std::vector<Token> toks, ParseError& err) : toks_(std::move(toks)), err_(err) {}

    bool parseFile(Scene& out);

private:
    // ---- token 游标 ----
    const Token& peek(std::size_t k = 0) const {
        const std::size_t i = pos_ + k;
        return i < toks_.size() ? toks_[i] : toks_.back();
    }
    Tok kind(std::size_t k = 0) const { return peek(k).kind; }

    Token take() {
        const Token t = peek();
        if (pos_ + 1 < toks_.size()) ++pos_;
        return t;
    }

    bool accept(Tok k) {
        if (kind() != k) return false;
        ++pos_;
        return true;
    }

    bool fail(int line, int col, std::string msg) {
        err_.line = line;
        err_.col = col;
        err_.message = std::move(msg);
        return false;
    }
    bool fail(const Token& at, std::string msg) { return fail(at.line, at.col, std::move(msg)); }

    bool expect(Tok k, const char* what) {
        if (accept(k)) return true;
        return fail(peek(), std::string("这里要") + what + "，实际是 " +
                               tokName(peek().kind) + "（第 " + std::to_string(peek().line) +
                               " 行第 " + std::to_string(peek().col) + " 列）");
    }

    // ---- 节点 / 属性 / 值 ----
    bool parseNode(NodePtr& out);
    bool parseAttr(Node& owner, Attr& out);
    bool parseValue(ValueSource& out);
    bool parseTable(ValueSource& out);
    bool parseTimeOrParen(ExprPtr& out, const char* what);

    // ---- 表达式 ----
    bool parseExpr(ExprPtr& out) { return parseOr(out); }
    bool parseOr(ExprPtr& out);
    bool parseAnd(ExprPtr& out);
    bool parseNot(ExprPtr& out);
    bool parseCmp(ExprPtr& out);
    bool parseAdd(ExprPtr& out);
    bool parseMul(ExprPtr& out);
    bool parsePow(ExprPtr& out);
    bool parseUnary(ExprPtr& out);
    bool parsePostfix(ExprPtr& out);
    bool parsePrimary(ExprPtr& out);
    bool parseCallArgs(const Token& name, ExprPtr& out);

    ExprPtr makeNumber(const Token& t) {
        auto e = std::make_unique<Expr>();
        e->kind = ExprKind::Number;
        e->text = t.text;
        e->number = t.number;
        e->line = t.line;
        e->col = t.col;
        return e;
    }

    static ExprPtr makeBinary(BinOp op, ExprPtr a, ExprPtr b, const Token& at) {
        auto e = std::make_unique<Expr>();
        e->kind = ExprKind::Binary;
        e->binOp = op;
        e->line = at.line;
        e->col = at.col;
        e->a = std::move(a);
        e->b = std::move(b);
        return e;
    }

    std::vector<Token> toks_;
    ParseError& err_;
    std::size_t pos_ = 0;
};

// ---------------------------------------------------------------------------
// 文件 / 节点 / 属性
// ---------------------------------------------------------------------------
bool Parser::parseFile(Scene& out) {
    while (kind() != Tok::End) {
        // 顶层只允许节点。写成 `.alpha = 1` 是 §3 之前的旧方言，给一条明确的错。
        if (kind() == Tok::Dot) {
            return fail(peek(),
                        "属性必须写在节点的 { } 里面（v1 取消了头部属性，见 §3）");
        }
        NodePtr node;
        if (!parseNode(node)) return false;
        out.nodes.push_back(std::move(node));
    }

    // §4：global 唯一、块内只允许属性、位置任意
    const Node* global = nullptr;
    for (const NodePtr& n : out.nodes) {
        if (n->type != "global") continue;
        if (global != nullptr) {
            return fail(n->line, n->col, "global 只能有一个（前一个在第 " +
                                             std::to_string(global->line) + " 行）");
        }
        global = n.get();
    }
    if (global != nullptr && !global->children.empty()) {
        const Node& c = *global->children.front();
        return fail(c.line, c.col,
                    "global 里只能写属性（canvas / duration），不能有子节点 " + c.type);
    }
    return true;
}

bool Parser::parseNode(NodePtr& out) {
    const Token typeTok = peek();
    if (typeTok.kind != Tok::Ident) {
        return fail(typeTok, std::string("这里要一个节点（以类型词开头），实际是 ") +
                                 tokName(typeTok.kind));
    }
    take();

    auto node = std::make_unique<Node>();
    node->type = typeTok.text;
    node->line = typeTok.line;
    node->col = typeTok.col;

    // 名字可选：`rect { }` 和 `rect card { }` 都合法。
    // 判定只看"下一个 token 是不是名字"，**不查类型表**（§3）。
    if (kind() == Tok::Ident) node->name = take().text;

    if (!accept(Tok::LBrace)) {
        return fail(peek(), "节点 " + node->type + " 后面要跟 {（v1 的节点必须带块，见 §3）");
    }

    for (;;) {
        if (accept(Tok::RBrace)) break;
        if (kind() == Tok::End) {
            return fail(typeTok, "节点 " + node->type + " 没有闭合（缺 }）");
        }
        if (kind() == Tok::Dot) {
            Attr attr;
            if (!parseAttr(*node, attr)) return false;
            node->attrs.push_back(std::move(attr));
            continue;
        }
        if (kind() == Tok::Ident) {
            NodePtr child;
            if (!parseNode(child)) return false;
            node->children.push_back(std::move(child));
            continue;
        }
        return fail(peek(), std::string("节点体里只能是属性（.名字 = 值）或子节点（类型词 … { }），"
                                        "实际是 ") +
                                tokName(kind()));
    }

    out = std::move(node);
    return true;
}

bool Parser::parseAttr(Node& owner, Attr& out) {
    const Token dot = peek();
    take();  // '.'

    for (;;) {
        if (kind() != Tok::Ident) {
            return fail(peek(), "属性名：点后面要跟名字（如 .place.at）");
        }
        out.path.push_back(take().text);
        if (!accept(Tok::Dot)) break;  // N 级路径（§5）
    }
    out.line = dot.line;
    out.col = dot.col;

    if (!accept(Tok::Assign)) {
        return fail(peek(), "属性 ." + out.pathText() +
                                " 后面要跟 =（v1 统一用 =，见 §5；"
                                "如果这里是想取向量分量，只有 .x / .y 是取分量）");
    }

    out.value.line = peek().line;
    out.value.col = peek().col;
    if (!parseValue(out.value)) return false;

    // 值后面只可能接：下一条属性（.）、子节点（名字）、块尾（}）或文件尾。
    // 别的一律是"两个值挨在一起"这类漏写运算符。
    if (kind() == Tok::Ident && peek().glued) {
        // 典型现场：`.x = 1e-6`。v1 里小写 e 是欧拉常数，所以那是 `1` `e` `-` `6`；
        // 不特意拦一下，用户会收到"节点 e 后面要跟 {"这种看不出因果的错。
        return fail(peek(), "属性的值后面紧贴着一个名字：是不是想写 1E-6 这类指数？"
                            "指数必须用大写 E（小写 e 永远是欧拉常数，见 §8）");
    }
    if (kind() != Tok::Dot && kind() != Tok::Ident && kind() != Tok::RBrace &&
        kind() != Tok::End) {
        return fail(peek(), std::string("属性 .") + out.pathText() + " 的值后面不该还有 " +
                                tokName(kind()) + "（是不是漏了运算符或分号？）");
    }

    for (const Attr& other : owner.attrs) {
        if (other.path == out.path) {
            return fail(dot, "同一个节点里 ." + out.pathText() +
                                 " 定义了两次（一条属性只有一条轨道，见 §5；上一次在第 " +
                                 std::to_string(other.line) + " 行）");
        }
    }
    return true;
}

bool Parser::parseValue(ValueSource& out) {
    if (kind() == Tok::LBrace) {
        out.kind = ValueSource::Kind::Table;
        return parseTable(out);
    }
    // §9.3 的点表：`[ (x,y), (x,y) … ]`。
    // 列表**只在这里**出现；表达式里没有列表（§12），所以 parseExpr 里没有 '[' 分支。
    if (kind() == Tok::LBracket) {
        const Token open = take();
        out.kind = ValueSource::Kind::List;
        for (;;) {
            if (accept(Tok::RBracket)) break;
            if (kind() == Tok::End) return fail(open, "列表没有闭合（缺 ]）");
            ExprPtr item;
            if (!parseExpr(item)) return false;
            out.items.push_back(std::move(item));
            if (accept(Tok::Comma)) continue;
            if (accept(Tok::RBracket)) break;
            return fail(peek(), "列表项之间要写 ,（最后一项后面不写也可以）");
        }
        if (out.items.empty()) return fail(open, "空列表 [] 不是值");
        return true;
    }
    out.kind = ValueSource::Kind::Expr;
    return parseExpr(out.expr);
}

bool Parser::parseTable(ValueSource& out) {
    const Token open = take();  // '{'
    for (;;) {
        if (accept(Tok::RBrace)) break;
        if (kind() == Tok::End) return fail(open, "帧表没有闭合（缺 }）");
        if (kind() != Tok::At) {
            return fail(peek(), std::string("帧表里每一项都要以 @ 开头（写成 @0 值; ），实际是 ") +
                                    tokName(kind()));
        }
        Key key;
        const Token at = take();
        key.line = at.line;
        key.col = at.col;

        if (!parseTimeOrParen(key.time, "@")) return false;
        if (!parseExpr(key.value)) return false;
        if (accept(Tok::KwOver)) {
            if (!parseTimeOrParen(key.over, "over")) return false;
        }
        if (kind() == Tok::Ident) {
            Easing e = Easing::None;
            if (easingFromName(peek().text, e)) {
                take();
                key.easing = e;
            }
        }
        if (!accept(Tok::Semi)) {
            return fail(peek(), "帧表里每一项都要以 ; 结尾（表尾那一项也要，见 §6）");
        }
        out.keys.push_back(std::move(key));
    }

    if (out.keys.empty()) {
        return fail(open, "空帧表不是值（要么写常量，要么给至少两个关键帧）");
    }
    if (out.keys.size() == 1) {
        const Key& k = out.keys.front();
        return fail(k.line, k.col, "只有一个关键帧的表等于常量 —— 直接写那个值");
    }
    return true;
}

// `@ 时间`（§6：只收数字字面量；要写推导式用括号）与 `over 时长`
bool Parser::parseTimeOrParen(ExprPtr& out, const char* what) {
    if (kind() == Tok::Number) {
        out = makeNumber(take());
        return true;
    }
    if (kind() == Tok::LParen) {
        take();
        if (!parseExpr(out)) return false;
        return expect(Tok::RParen, "一个 )");
    }
    return fail(peek(), std::string(what) +
                             " 后面要一个时间（秒）：只收数字字面量，推导式要加括号 " +
                             what + "(1 + 2)");
}

// ---------------------------------------------------------------------------
// 表达式：一层一层照抄 §7.2
// ---------------------------------------------------------------------------
bool Parser::parseOr(ExprPtr& out) {
    ExprPtr left;
    if (!parseAnd(left)) return false;
    while (kind() == Tok::KwOr) {
        const Token op = take();
        ExprPtr right;
        if (!parseAnd(right)) return false;
        left = makeBinary(BinOp::Or, std::move(left), std::move(right), op);
    }
    out = std::move(left);
    return true;
}

bool Parser::parseAnd(ExprPtr& out) {
    ExprPtr left;
    if (!parseNot(left)) return false;
    while (kind() == Tok::KwAnd) {
        const Token op = take();
        ExprPtr right;
        if (!parseNot(right)) return false;
        left = makeBinary(BinOp::And, std::move(left), std::move(right), op);
    }
    out = std::move(left);
    return true;
}

bool Parser::parseNot(ExprPtr& out) {
    if (kind() == Tok::KwNot) {
        const Token op = take();
        ExprPtr operand;
        if (!parseCmp(operand)) return false;
        auto e = std::make_unique<Expr>();
        e->kind = ExprKind::Unary;
        e->unOp = UnOp::Not;
        e->line = op.line;
        e->col = op.col;
        e->a = std::move(operand);
        out = std::move(e);
        return true;
    }
    return parseCmp(out);
}

bool Parser::parseCmp(ExprPtr& out) {
    ExprPtr left;
    if (!parseAdd(left)) return false;
    if (isCmpTok(kind())) {
        const Token op = take();
        ExprPtr right;
        if (!parseAdd(right)) return false;
        if (isCmpTok(kind())) {
            return fail(peek(), "比较不能连写（a < b < c 要写成 a < b and b < c，见 §7.2）");
        }
        left = makeBinary(cmpOpOf(op.kind), std::move(left), std::move(right), op);
    }
    out = std::move(left);
    return true;
}

bool Parser::parseAdd(ExprPtr& out) {
    ExprPtr left;
    if (!parseMul(left)) return false;
    for (;;) {
        const Tok k = kind();
        if (k != Tok::Plus && k != Tok::Minus) break;
        const Token op = take();
        ExprPtr right;
        if (!parseMul(right)) return false;
        left = makeBinary(k == Tok::Plus ? BinOp::Add : BinOp::Sub, std::move(left),
                          std::move(right), op);
    }
    out = std::move(left);
    return true;
}

bool Parser::parseMul(ExprPtr& out) {
    ExprPtr left;
    if (!parsePow(left)) return false;
    for (;;) {
        const Tok k = kind();
        if (k != Tok::Star && k != Tok::Slash && k != Tok::Percent) break;
        const Token op = take();
        ExprPtr right;
        if (!parsePow(right)) return false;
        const BinOp b = (k == Tok::Star) ? BinOp::Mul : (k == Tok::Slash ? BinOp::Div : BinOp::Mod);
        left = makeBinary(b, std::move(left), std::move(right), op);
    }
    out = std::move(left);
    return true;
}

bool Parser::parsePow(ExprPtr& out) {
    ExprPtr base;
    if (!parseUnary(base)) return false;
    if (kind() == Tok::Caret) {
        const Token op = take();
        ExprPtr exponent;
        if (!parsePow(exponent)) return false;  // 右结合
        base = makeBinary(BinOp::Pow, std::move(base), std::move(exponent), op);
    }
    out = std::move(base);
    return true;
}

bool Parser::parseUnary(ExprPtr& out) {
    const Tok k = kind();
    if (k == Tok::Minus || k == Tok::Plus) {
        const Token op = take();
        ExprPtr operand;
        if (!parseUnary(operand)) return false;
        auto e = std::make_unique<Expr>();
        e->kind = ExprKind::Unary;
        e->unOp = (k == Tok::Minus) ? UnOp::Neg : UnOp::Pos;
        e->line = op.line;
        e->col = op.col;
        e->a = std::move(operand);
        out = std::move(e);
        return true;
    }
    return parsePostfix(out);
}

bool Parser::parsePostfix(ExprPtr& out) {
    ExprPtr base;
    if (!parsePrimary(base)) return false;
    while (kind() == Tok::Dot) {
        // ---- 这里有一个真歧义，判据写死在下面 ----
        // §3 说「换行 = 空白」，所以 `.canvas = (1920, 1080)` 下一个 token 就是
        // 「.duration」的 `.`；而 §7.2 的 postfix 也是「.」开头。两句都合法的语言里，
        // 唯一自洽的读法是：**只有 .x / .y 才是取分量**（§7.2 的字面写法），
        // 其余的点一律留给上层当「下一条属性」。
        //
        // 反过来不能再看后一个 token 去猜：`(0, 1).y` 后面紧跟 `.stack.alpha` 时，
        // 若因为「.y 后面是 .」就放弃取分量，`.y` 会被当成一条叫 y.stack.alpha 的属性
        // —— 那是之前踩过的坑。所以 `.x` / `.y`（以及颜色的 `.r/.g/.b/.a`）在表达式里一律是取分量。
        // 代价只有一种：值后面紧跟一条名字就叫 x 或 y 的属性时会被吃掉。v1 的属性表里
        // 没有这种顶层名字（`.value.x` 走的是属性路径循环，不经过这里）。
        if (peek(1).kind != Tok::Ident) break;
        const std::string& axisName = peek(1).text;
        if (axisName != "x" && axisName != "y" && axisName != "r" && axisName != "g" &&
            axisName != "b" && axisName != "a") {
            break;
        }

        const Token dot = take();
        const Token axisTok = take();
        auto e = std::make_unique<Expr>();
        e->kind = ExprKind::Field;
        if (axisTok.text == "x") e->axis = FieldAxis::X;
        else if (axisTok.text == "y") e->axis = FieldAxis::Y;
        else if (axisTok.text == "r") e->axis = FieldAxis::R;
        else if (axisTok.text == "g") e->axis = FieldAxis::G;
        else if (axisTok.text == "b") e->axis = FieldAxis::B;
        else e->axis = FieldAxis::A;
        e->line = dot.line;
        e->col = dot.col;
        e->a = std::move(base);
        base = std::move(e);
    }
    out = std::move(base);
    return true;
}

bool Parser::parseCallArgs(const Token& name, ExprPtr& out) {
    auto e = std::make_unique<Expr>();
    e->kind = ExprKind::Call;
    e->text = name.text;
    e->line = name.line;
    e->col = name.col;

    take();  // '('
    if (!accept(Tok::RParen)) {
        for (;;) {
            ExprPtr arg;
            if (!parseExpr(arg)) return false;
            e->args.push_back(std::move(arg));
            if (accept(Tok::Comma)) continue;
            if (accept(Tok::RParen)) break;
            return fail(peek(), "函数 " + name.text + " 的实参之间要写 ,，或者用 ) 收尾");
        }
    }
    out = std::move(e);
    return true;
}

bool Parser::parsePrimary(ExprPtr& out) {
    const Token t = peek();
    switch (t.kind) {
        case Tok::Number:
            take();
            out = makeNumber(t);
            return true;
        case Tok::String: {
            take();
            auto e = std::make_unique<Expr>();
            e->kind = ExprKind::String;
            e->text = t.text;
            e->line = t.line;
            e->col = t.col;
            out = std::move(e);
            return true;
        }
        case Tok::Ident: {
            take();
            if (kind() == Tok::LParen) return parseCallArgs(t, out);
            auto e = std::make_unique<Expr>();
            e->kind = ExprKind::Ident;
            e->text = t.text;
            e->line = t.line;
            e->col = t.col;
            out = std::move(e);
            return true;
        }
        case Tok::KwIf: {
            // §7.3：if 是函数（惰性求值），写法同普通调用；惰性是求值期的事，这里只建 Call。
            take();
            return parseCallArgs(t, out);
        }
        case Tok::LParen: {
            take();
            ExprPtr first;
            if (!parseExpr(first)) return false;
            if (accept(Tok::Comma)) {
                // 向量 (x, y)
                ExprPtr second;
                if (!parseExpr(second)) return false;
                if (kind() == Tok::Comma) {
                    return fail(peek(), "向量只有两个分量（要取分量写 .x / .y，见 §7.1）");
                }
                if (!expect(Tok::RParen, "一个 )")) return false;
                auto e = std::make_unique<Expr>();
                e->kind = ExprKind::Vector;
                e->line = t.line;
                e->col = t.col;
                e->args.push_back(std::move(first));
                e->args.push_back(std::move(second));
                out = std::move(e);
                return true;
            }
            if (!expect(Tok::RParen, "一个 )")) return false;
            out = std::move(first);  // 括号只是分组，不进树
            return true;
        }
        default:
            return fail(t, std::string("这里要一个值或表达式，实际是 ") + tokName(t.kind));
    }
}

}  // namespace

bool parseScene(std::string_view source, Scene& out, ParseError& error) {
    std::vector<Token> toks;
    LexError lexErr;
    if (!tokenize(source, toks, lexErr)) {
        error.line = lexErr.line;
        error.col = lexErr.col;
        error.message = std::move(lexErr.message);
        return false;
    }
    out.nodes.clear();
    Parser parser(std::move(toks), error);
    return parser.parseFile(out);
}

}  // namespace v1
}  // namespace mf
