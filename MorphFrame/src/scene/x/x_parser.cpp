// ===========================================================================
// x_parser.cpp —— `.xmfscene` 的递归下降（design\x-layer-v1.md §2–§6）
// ===========================================================================
//
// m 部分（节点 / 属性 / 值源 / 帧表 / 表达式）与 v1_parser.cpp 同构；这里多出：
//   let NAME = <值源>          （顶层；repeat 体内可局部 let）
//   fn NAME(a,b) = <表达式>     （顶层）
//   repeat N as i { … } / repeat [..] as v, i { … }
//
// 与 v1 的一处刻意差异：`let` / `fn` 以**行尾**结束。解析完表达式后检查下一个
// token 的行号必须大于起始行；这条规则只属于 x，m 的「换行 = 空白」不变。
// ===========================================================================

#include "scene/x/x_parser.hpp"

#include <string>
#include <utility>
#include <vector>

#include "scene/v1/v1_lexer.hpp"

namespace mf {
namespace x {
namespace {

bool isCmpTok(v1::Tok k) {
    return k == v1::Tok::Lt || k == v1::Tok::Le || k == v1::Tok::Gt || k == v1::Tok::Ge ||
           k == v1::Tok::EqEq || k == v1::Tok::NotEq;
}

v1::BinOp cmpOpOf(v1::Tok k) {
    switch (k) {
        case v1::Tok::Lt: return v1::BinOp::Lt;
        case v1::Tok::Le: return v1::BinOp::Le;
        case v1::Tok::Gt: return v1::BinOp::Gt;
        case v1::Tok::Ge: return v1::BinOp::Ge;
        case v1::Tok::EqEq: return v1::BinOp::Eq;
        default: return v1::BinOp::Ne;
    }
}

bool hasDollar(const std::string& s) { return s.find('$') != std::string::npos; }

class Parser {
public:
    Parser(std::vector<v1::Token> toks, v1::ParseError& err)
        : toks_(std::move(toks)), err_(err) {}

    bool parseFile(Scene& out);

private:
    const v1::Token& peek(std::size_t k = 0) const {
        const std::size_t i = pos_ + k;
        return i < toks_.size() ? toks_[i] : toks_.back();
    }
    v1::Tok kind(std::size_t k = 0) const { return peek(k).kind; }
    const std::string& text(std::size_t k = 0) const { return peek(k).text; }

    v1::Token take() {
        const v1::Token t = peek();
        if (pos_ + 1 < toks_.size()) ++pos_;
        return t;
    }
    bool accept(v1::Tok k) {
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
    bool fail(const v1::Token& at, std::string msg) {
        return fail(at.line, at.col, std::move(msg));
    }

    bool expect(v1::Tok k, const char* what) {
        if (accept(k)) return true;
        return fail(peek(), std::string("这里要") + what + "，实际是 " +
                               v1::tokName(peek().kind) + "（第 " +
                               std::to_string(peek().line) + " 行第 " +
                               std::to_string(peek().col) + " 列）");
    }

    bool expectWord(const char* word, const char* what) {
        if (kind() == v1::Tok::Ident && text() == word) {
            take();
            return true;
        }
        return fail(peek(), std::string("这里要") + what + "（写 " + word + "）");
    }

    // let / fn 的行尾规则：整条语句必须在一行内，且下一个 token 在下一行（或文件尾）。
    bool macroEndsOnLine(int line, int col, const char* what) {
        if (pos_ > 0 && toks_[pos_ - 1].line != line) {
            return fail(line, col, std::string(what) + " 必须一行写完（中间不能换行）");
        }
        if (kind() == v1::Tok::End) return true;
        if (peek().line > line) return true;
        return fail(peek(), std::string(what) + " 必须一行写完（到行尾结束，不能在同一行接东西）");
    }

    bool parseTopStmt(StmtPtr& out);
    bool parseNode(StmtPtr& out, bool insideRepeat, bool plainOnly = false);
    bool parseNodeBody(Stmt& node, bool insideRepeat, bool plainOnly = false);
    bool parseRepeat(StmtPtr& out);
    bool parseRepeatBody(Stmt& out);
    bool parseLet(StmtPtr& out, bool local);
    bool parseUse(StmtPtr& out);
    bool parseFn(StmtPtr& out);
    bool parseTemplate(StmtPtr& out);
    bool parseTemplateBody(Stmt& out);
    bool parseInherit(StmtPtr& out, bool insideRepeat);
    bool parseAttr(Stmt& owner, v1::Attr& out);
    bool parseValue(v1::ValueSource& out);
    bool parseTable(v1::ValueSource& out);
    bool parseTimeOrParen(v1::ExprPtr& out, const char* what);

    bool parseExpr(v1::ExprPtr& out) { return parseOr(out); }
    bool parseOr(v1::ExprPtr& out);
    bool parseAnd(v1::ExprPtr& out);
    bool parseNot(v1::ExprPtr& out);
    bool parseCmp(v1::ExprPtr& out);
    bool parseAdd(v1::ExprPtr& out);
    bool parseMul(v1::ExprPtr& out);
    bool parsePow(v1::ExprPtr& out);
    bool parseUnary(v1::ExprPtr& out);
    bool parsePostfix(v1::ExprPtr& out);
    bool parsePrimary(v1::ExprPtr& out);
    bool parseCallArgs(const v1::Token& name, v1::ExprPtr& out);

    v1::ExprPtr makeNumber(const v1::Token& t) {
        auto e = std::make_unique<v1::Expr>();
        e->kind = v1::ExprKind::Number;
        e->text = t.text;
        e->number = t.number;
        e->line = t.line;
        e->col = t.col;
        return e;
    }
    static v1::ExprPtr makeBinary(v1::BinOp op, v1::ExprPtr a, v1::ExprPtr b,
                                  const v1::Token& at) {
        auto e = std::make_unique<v1::Expr>();
        e->kind = v1::ExprKind::Binary;
        e->binOp = op;
        e->line = at.line;
        e->col = at.col;
        e->a = std::move(a);
        e->b = std::move(b);
        return e;
    }

    std::vector<v1::Token> toks_;
    v1::ParseError& err_;
    std::size_t pos_ = 0;
};

// ---------------------------------------------------------------------------
// 顶层 / 节点
// ---------------------------------------------------------------------------
bool Parser::parseFile(Scene& out) {
    while (kind() != v1::Tok::End) {
        StmtPtr stmt;
        if (!parseTopStmt(stmt)) return false;
        out.stmts.push_back(std::move(stmt));
    }
    return true;
}

bool Parser::parseTopStmt(StmtPtr& out) {
    if (kind() == v1::Tok::Ident) {
        const std::string& word = text();
        if (word == "let") return parseLet(out, false);
        if (word == "fn") return parseFn(out);
        if (word == "repeat") return parseRepeat(out);
        if (word == "template") return parseTemplate(out);
        if (word == "inherit") return parseInherit(out, false);
        if (word == "use") return parseUse(out);
    }
    return parseNode(out, false);
}

bool Parser::parseNode(StmtPtr& out, bool insideRepeat, bool plainOnly) {
    if (kind() != v1::Tok::Ident) {
        return fail(peek(), std::string("这里要一个节点（以类型词开头），实际是 ") +
                                v1::tokName(kind()));
    }
    if (text() == "let" || text() == "fn" || text() == "repeat" || text() == "template" ||
        text() == "inherit" || text() == "use") {
        return fail(peek(), "这里要一个节点，实际是 x 语句 " + text());
    }

    const v1::Token typeTok = take();
    auto stmt = std::make_unique<Stmt>();
    stmt->kind = Stmt::Kind::Node;
    stmt->type = typeTok.text;
    stmt->line = typeTok.line;
    stmt->col = typeTok.col;

    if (kind() == v1::Tok::Ident) {
        stmt->name = take().text;
        if (hasDollar(stmt->name) && (!insideRepeat || plainOnly)) {
            // 顶层/普通节点/模板体里的名字里出现 $ 是 x 层的错；repeat 体里由脱糖器替换。
            return fail(typeTok, "节点名里的 $ 只能出现在 repeat 体内（写成 name$i）");
        }
    }

    if (!accept(v1::Tok::LBrace)) {
        return fail(peek(), "节点 " + stmt->type + " 后面要跟 {（v1 的节点必须带块）");
    }
    if (!parseNodeBody(*stmt, insideRepeat, plainOnly)) return false;
    out = std::move(stmt);
    return true;
}

bool Parser::parseNodeBody(Stmt& node, bool insideRepeat, bool plainOnly) {
    for (;;) {
        if (accept(v1::Tok::RBrace)) return true;
        if (kind() == v1::Tok::End) {
            return fail(node.line, node.col, "节点 " + node.type + " 没有闭合（缺 }）");
        }
        if (kind() == v1::Tok::Dot) {
            v1::Attr attr;
            if (!parseAttr(node, attr)) return false;
            node.attrs.push_back(std::move(attr));
            continue;
        }
        if (kind() == v1::Tok::Ident) {
            const std::string& word = text();
            if (plainOnly &&
                (word == "let" || word == "fn" || word == "repeat" || word == "template" ||
                 word == "inherit")) {
                return fail(peek(),
                            "模板体里的节点不能写 x 语句（let / fn / repeat / inherit / template）");
            }
            if (word == "let") {
                return fail(peek(),
                            "let 只能写在顶层，或 repeat 体的开头；普通节点块里不能写");
            }
            if (word == "use") {
                return fail(peek(), "use 只能写在顶层（库文件也是顶层）");
            }
            if (word == "fn") {
                return fail(peek(), "fn 只能写在顶层");
            }
            if (word == "template") {
                return fail(peek(), "template 只能写在顶层");
            }
            if (word == "inherit") {
                StmtPtr child;
                if (!parseInherit(child, insideRepeat)) return false;
                node.children.push_back(std::move(child));
                continue;
            }
            if (word == "repeat") {
                if (insideRepeat) {
                    return fail(peek(), "repeat 不能嵌套（v1 只允许一层）");
                }
                StmtPtr child;
                if (!parseRepeat(child)) return false;
                node.children.push_back(std::move(child));
                continue;
            }
            StmtPtr child;
            if (!parseNode(child, insideRepeat, plainOnly)) return false;
            node.children.push_back(std::move(child));
            continue;
        }
        return fail(peek(), std::string("节点体里只能是属性（.名字 = 值）或子节点，实际是 ") +
                                v1::tokName(kind()));
    }
}

// ---------------------------------------------------------------------------
// let / fn / repeat
// ---------------------------------------------------------------------------
bool Parser::parseLet(StmtPtr& out, bool local) {
    const v1::Token at = take();  // let
    if (kind() != v1::Tok::Ident) return fail(peek(), "let 后面要跟名字");
    const v1::Token nameTok = take();
    if (hasDollar(nameTok.text)) return fail(nameTok, "let 的名字里不能有 $");

    if (!accept(v1::Tok::Assign)) return fail(peek(), "let 名字后面要跟 =");

    auto stmt = std::make_unique<Stmt>();
    stmt->kind = Stmt::Kind::Let;
    stmt->name = nameTok.text;
    stmt->line = at.line;
    stmt->col = at.col;
    stmt->local = local;

    if (!parseValue(stmt->value)) return false;
    if (local && stmt->value.kind != v1::ValueSource::Kind::Expr) {
        return fail(at, "repeat 体内的 let 只能是表达式（不能绑帧表 / 列表）");
    }
    if (!macroEndsOnLine(at.line, at.col, "let")) return false;

    out = std::move(stmt);
    return true;
}

// `use "库文件"`：只写在顶层，一行一条。路径是字符串字面量（转义已由词法器解好），
// 相对**当前文件**解析；真正加载 / 校验 / 合并都在 x_use.cpp。
bool Parser::parseUse(StmtPtr& out) {
    const v1::Token at = take();  // use
    if (kind() != v1::Tok::String) {
        return fail(peek(), "use 后面要跟库文件路径（写成 use \"std/code.mfdecl\"）");
    }
    const v1::Token pathTok = take();
    auto stmt = std::make_unique<Stmt>();
    stmt->kind = Stmt::Kind::Use;
    stmt->path = pathTok.text;
    stmt->line = at.line;
    stmt->col = at.col;
    if (!macroEndsOnLine(at.line, at.col, "use")) return false;
    out = std::move(stmt);
    return true;
}

bool Parser::parseTemplate(StmtPtr& out) {
    const v1::Token at = take();  // template
    if (kind() != v1::Tok::Ident) return fail(peek(), "template 后面要跟模板名");
    const v1::Token nameTok = take();
    if (hasDollar(nameTok.text)) return fail(nameTok, "模板名里不能有 $");
    if (kind() != v1::Tok::Ident) return fail(peek(), "模板名后面要跟基类型（rect / group / …）");
    const v1::Token baseTok = take();
    if (hasDollar(baseTok.text)) return fail(baseTok, "模板基类型里不能有 $");

    auto stmt = std::make_unique<Stmt>();
    stmt->kind = Stmt::Kind::Template;
    stmt->name = nameTok.text;
    stmt->type = baseTok.text;
    stmt->line = at.line;
    stmt->col = at.col;

    if (accept(v1::Tok::LParen)) {
        if (!accept(v1::Tok::RParen)) {
            for (;;) {
                if (kind() != v1::Tok::Ident) return fail(peek(), "模板参数要是一个名字");
                const v1::Token p = take();
                if (hasDollar(p.text)) return fail(p, "模板参数名里不能有 $");
                stmt->params.push_back(p.text);
                v1::ExprPtr def;
                if (accept(v1::Tok::Assign)) {
                    if (!parseExpr(def)) return false;
                }
                stmt->paramDefaults.push_back(std::move(def));
                if (accept(v1::Tok::Comma)) continue;
                if (accept(v1::Tok::RParen)) break;
                return fail(peek(), "模板参数之间要写 ,，或者用 ) 收尾");
            }
        }
    }

    if (!expect(v1::Tok::LBrace, "一个 {")) return false;
    if (!parseTemplateBody(*stmt)) return false;
    out = std::move(stmt);
    return true;
}

bool Parser::parseTemplateBody(Stmt& out) {
    for (;;) {
        if (accept(v1::Tok::RBrace)) return true;
        if (kind() == v1::Tok::End) {
            return fail(out.line, out.col, "模板体没有闭合（缺 }）");
        }
        if (kind() == v1::Tok::Dot) {
            v1::Attr attr;
            if (!parseAttr(out, attr)) return false;
            out.attrs.push_back(std::move(attr));
            continue;
        }
        if (kind() == v1::Tok::Ident) {
            const std::string& word = text();
            if (word == "let" || word == "fn" || word == "repeat" || word == "inherit" ||
                word == "template") {
                return fail(peek(),
                            "模板体里的节点不能写 x 语句（let / fn / repeat / inherit / template）");
            }
            StmtPtr child;
            if (!parseNode(child, /*insideRepeat=*/false, /*plainOnly=*/true)) return false;
            out.children.push_back(std::move(child));
            continue;
        }
        return fail(peek(), std::string("模板体里只能是属性或普通节点，实际是 ") +
                                v1::tokName(kind()));
    }
}

bool Parser::parseInherit(StmtPtr& out, bool insideRepeat) {
    const v1::Token at = take();  // inherit
    if (kind() != v1::Tok::Ident) return fail(peek(), "inherit 后面要跟模板名");
    const v1::Token baseTok = take();
    if (hasDollar(baseTok.text)) return fail(baseTok, "模板名里不能有 $");
    if (kind() != v1::Tok::Ident) return fail(peek(), "模板名后面要跟实例节点名");
    const v1::Token nameTok = take();
    if (hasDollar(nameTok.text) && !insideRepeat) {
        return fail(nameTok, "节点名里的 $ 只能出现在 repeat 体内（写成 name$i）");
    }

    auto stmt = std::make_unique<Stmt>();
    stmt->kind = Stmt::Kind::Inherit;
    stmt->base = baseTok.text;
    stmt->type = baseTok.text;  // 只用于解析期错误文案；真实类型在脱糖时查模板
    stmt->name = nameTok.text;
    stmt->line = at.line;
    stmt->col = at.col;

    if (accept(v1::Tok::LParen)) {
        if (!accept(v1::Tok::RParen)) {
            for (;;) {
                v1::ExprPtr arg;
                if (!parseExpr(arg)) return false;
                stmt->args.push_back(std::move(arg));
                if (accept(v1::Tok::Comma)) continue;
                if (accept(v1::Tok::RParen)) break;
                return fail(peek(), "inherit 的参数之间要写 ,，或者用 ) 收尾");
            }
        }
    }

    if (!expect(v1::Tok::LBrace, "一个 {")) return false;
    if (!parseNodeBody(*stmt, insideRepeat)) return false;
    out = std::move(stmt);
    return true;
}

bool Parser::parseFn(StmtPtr& out) {    const v1::Token at = take();  // fn
    if (kind() != v1::Tok::Ident) return fail(peek(), "fn 后面要跟函数名");
    const v1::Token nameTok = take();
    if (hasDollar(nameTok.text)) return fail(nameTok, "fn 的名字里不能有 $");

    auto stmt = std::make_unique<Stmt>();
    stmt->kind = Stmt::Kind::Fn;
    stmt->name = nameTok.text;
    stmt->line = at.line;
    stmt->col = at.col;

    if (!expect(v1::Tok::LParen, "一个 (")) return false;
    if (!accept(v1::Tok::RParen)) {
        for (;;) {
            if (kind() != v1::Tok::Ident) return fail(peek(), "fn 的参数要是一个名字");
            const v1::Token p = take();
            if (hasDollar(p.text)) return fail(p, "fn 的参数名里不能有 $");
            stmt->params.push_back(p.text);
            if (accept(v1::Tok::Comma)) continue;
            if (accept(v1::Tok::RParen)) break;
            return fail(peek(), "fn 的参数之间要写 ,，或者用 ) 收尾");
        }
    }
    if (!accept(v1::Tok::Assign)) return fail(peek(), "fn 参数表后面要跟 =");
    if (!parseExpr(stmt->fnBody)) return false;
    if (!macroEndsOnLine(at.line, at.col, "fn")) return false;

    out = std::move(stmt);
    return true;
}

bool Parser::parseRepeat(StmtPtr& out) {
    const v1::Token at = take();  // repeat
    auto stmt = std::make_unique<Stmt>();
    stmt->kind = Stmt::Kind::Repeat;
    stmt->line = at.line;
    stmt->col = at.col;

    if (accept(v1::Tok::LBracket)) {
        stmt->repeatIsList = true;
        for (;;) {
            if (accept(v1::Tok::RBracket)) break;
            if (kind() == v1::Tok::End) return fail(at, "repeat 的列表没有闭合（缺 ]）");
            v1::ExprPtr item;
            if (!parseExpr(item)) return false;
            stmt->items.push_back(std::move(item));
            if (accept(v1::Tok::Comma)) continue;
            if (accept(v1::Tok::RBracket)) break;
            return fail(peek(), "repeat 列表项之间要写 ,，或者用 ] 收尾");
        }
        if (stmt->items.empty()) return fail(at, "repeat 的列表不能为空");
        if (!expectWord("as", "as")) return false;
        if (kind() != v1::Tok::Ident) return fail(peek(), "as 后面要跟值名");
        stmt->valueName = take().text;
        if (hasDollar(stmt->valueName)) return fail(peek(), "repeat 的值名里不能有 $");
        if (!accept(v1::Tok::Comma)) return fail(peek(), "列表形态要写 as 值, 下标");
        if (kind() != v1::Tok::Ident) return fail(peek(), "逗号后面要跟下标名");
        stmt->indexName = take().text;
        if (hasDollar(stmt->indexName)) return fail(peek(), "repeat 的下标名里不能有 $");
    } else {
        if (!parseExpr(stmt->count)) return false;
        if (!expectWord("as", "as")) return false;
        if (kind() != v1::Tok::Ident) return fail(peek(), "as 后面要跟下标名");
        const v1::Token first = take();
        if (hasDollar(first.text)) return fail(first, "repeat 的名字里不能有 $");
        if (accept(v1::Tok::Comma)) {
            // `repeat 列表名 as v, i`：列表源是表达式（必须是列表 let），
            // 值和下标两个名字都在这里。
            stmt->repeatIsList = true;
            stmt->valueName = first.text;
            if (kind() != v1::Tok::Ident) return fail(peek(), "逗号后面要跟下标名");
            stmt->indexName = take().text;
            if (hasDollar(stmt->indexName)) return fail(peek(), "repeat 的下标名里不能有 $");
        } else {
            stmt->indexName = first.text;
        }
    }

    if (stmt->repeatIsList && stmt->valueName == stmt->indexName) {
        return fail(at, "repeat 的值名和下标名不能同名");
    }
    if (!expect(v1::Tok::LBrace, "一个 {")) return false;
    if (!parseRepeatBody(*stmt)) return false;
    out = std::move(stmt);
    return true;
}

bool Parser::parseRepeatBody(Stmt& out) {
    // 开头：0..N 条局部 let
    while (kind() == v1::Tok::Ident && text() == "let") {
        StmtPtr local;
        if (!parseLet(local, true)) return false;
        out.body.push_back(std::move(local));
    }

    for (;;) {
        if (accept(v1::Tok::RBrace)) return true;
        if (kind() == v1::Tok::End) {
            return fail(out.line, out.col, "repeat 体没有闭合（缺 }）");
        }
        if (kind() == v1::Tok::Ident) {
            const std::string& word = text();
            if (word == "let") {
                return fail(peek(), "repeat 体的局部 let 必须写在所有节点前面");
            }
            if (word == "fn") return fail(peek(), "fn 只能写在顶层");
            if (word == "template") return fail(peek(), "template 只能写在顶层");
            if (word == "repeat") return fail(peek(), "repeat 不能嵌套");
            if (word == "global") return fail(peek(), "repeat 体里不能有 global");
            if (word == "inherit") {
                StmtPtr child;
                if (!parseInherit(child, true)) return false;
                out.body.push_back(std::move(child));
                continue;
            }
            StmtPtr child;
            if (!parseNode(child, true)) return false;
            out.body.push_back(std::move(child));
            continue;
        }
        return fail(peek(), std::string("repeat 体里只能是局部 let 或节点，实际是 ") +
                                v1::tokName(kind()));
    }
}

// ---------------------------------------------------------------------------
// 属性 / 值 / 帧表
// ---------------------------------------------------------------------------
bool Parser::parseAttr(Stmt& owner, v1::Attr& out) {
    const v1::Token dot = take();  // '.'
    for (;;) {
        if (kind() != v1::Tok::Ident) {
            return fail(peek(), "属性名：点后面要跟名字（如 .place.at）");
        }
        out.path.push_back(take().text);
        if (!accept(v1::Tok::Dot)) break;
    }
    out.line = dot.line;
    out.col = dot.col;
    if (!accept(v1::Tok::Assign)) {
        return fail(peek(), "属性 ." + out.pathText() + " 后面要跟 =");
    }
    out.value.line = peek().line;
    out.value.col = peek().col;
    if (!parseValue(out.value)) return false;

    if (kind() == v1::Tok::Ident && peek().glued) {
        return fail(peek(), "属性的值后面紧贴着一个名字：是不是漏了运算符？");
    }
    if (kind() != v1::Tok::Dot && kind() != v1::Tok::Ident && kind() != v1::Tok::RBrace &&
        kind() != v1::Tok::End) {
        return fail(peek(), std::string("属性 .") + out.pathText() + " 的值后面不该还有 " +
                                v1::tokName(kind()) + "（是不是漏了运算符或分号？）");
    }
    for (const v1::Attr& other : owner.attrs) {
        if (other.path == out.path) {
            return fail(dot, "同一个节点里 ." + out.pathText() +
                                 " 定义了两次（一条属性只有一条轨道）");
        }
    }
    return true;
}

bool Parser::parseValue(v1::ValueSource& out) {
    if (kind() == v1::Tok::LBrace) {
        out.kind = v1::ValueSource::Kind::Table;
        return parseTable(out);
    }
    if (kind() == v1::Tok::LBracket) {
        const v1::Token open = take();
        out.kind = v1::ValueSource::Kind::List;
        for (;;) {
            if (accept(v1::Tok::RBracket)) break;
            if (kind() == v1::Tok::End) return fail(open, "列表没有闭合（缺 ]）");
            v1::ExprPtr item;
            if (!parseExpr(item)) return false;
            out.items.push_back(std::move(item));
            if (accept(v1::Tok::Comma)) continue;
            if (accept(v1::Tok::RBracket)) break;
            return fail(peek(), "列表项之间要写 ,");
        }
        if (out.items.empty()) return fail(open, "空列表 [] 不是值");
        return true;
    }
    out.kind = v1::ValueSource::Kind::Expr;
    return parseExpr(out.expr);
}

bool Parser::parseTable(v1::ValueSource& out) {
    const v1::Token open = take();
    for (;;) {
        if (accept(v1::Tok::RBrace)) break;
        if (kind() == v1::Tok::End) return fail(open, "帧表没有闭合（缺 }）");
        if (kind() != v1::Tok::At) return fail(peek(), "帧表里每一项都要以 @ 开头");
        v1::Key key;
        const v1::Token at = take();
        key.line = at.line;
        key.col = at.col;
        if (!parseTimeOrParen(key.time, "@")) return false;
        if (!parseExpr(key.value)) return false;
        if (accept(v1::Tok::KwOver)) {
            if (!parseTimeOrParen(key.over, "over")) return false;
        }
        if (kind() == v1::Tok::Ident) {
            v1::Easing e = v1::Easing::None;
            if (v1::easingFromName(text(), e)) {
                take();
                key.easing = e;
            }
        }
        if (!accept(v1::Tok::Semi)) {
            return fail(peek(), "帧表里每一项都要以 ; 结尾（表尾也要）");
        }
        out.keys.push_back(std::move(key));
    }
    if (out.keys.empty()) return fail(open, "空帧表不是值");
    if (out.keys.size() == 1) {
        const v1::Key& k = out.keys.front();
        return fail(k.line, k.col, "只有一个关键帧的表等于常量 —— 直接写那个值");
    }
    return true;
}

bool Parser::parseTimeOrParen(v1::ExprPtr& out, const char* what) {
    if (kind() == v1::Tok::Number) {
        out = makeNumber(take());
        return true;
    }
    if (kind() == v1::Tok::LParen) {
        take();
        if (!parseExpr(out)) return false;
        return expect(v1::Tok::RParen, "一个 )");
    }
    return fail(peek(), std::string(what) + " 后面要一个时间（秒）：数字或 (表达式)");
}

// ---------------------------------------------------------------------------
// 表达式（与 v1 同构）
// ---------------------------------------------------------------------------
bool Parser::parseOr(v1::ExprPtr& out) {
    v1::ExprPtr left;
    if (!parseAnd(left)) return false;
    while (kind() == v1::Tok::KwOr) {
        const v1::Token op = take();
        v1::ExprPtr right;
        if (!parseAnd(right)) return false;
        left = makeBinary(v1::BinOp::Or, std::move(left), std::move(right), op);
    }
    out = std::move(left);
    return true;
}

bool Parser::parseAnd(v1::ExprPtr& out) {
    v1::ExprPtr left;
    if (!parseNot(left)) return false;
    while (kind() == v1::Tok::KwAnd) {
        const v1::Token op = take();
        v1::ExprPtr right;
        if (!parseNot(right)) return false;
        left = makeBinary(v1::BinOp::And, std::move(left), std::move(right), op);
    }
    out = std::move(left);
    return true;
}

bool Parser::parseNot(v1::ExprPtr& out) {
    if (kind() == v1::Tok::KwNot) {
        const v1::Token op = take();
        v1::ExprPtr operand;
        if (!parseCmp(operand)) return false;
        auto e = std::make_unique<v1::Expr>();
        e->kind = v1::ExprKind::Unary;
        e->unOp = v1::UnOp::Not;
        e->line = op.line;
        e->col = op.col;
        e->a = std::move(operand);
        out = std::move(e);
        return true;
    }
    return parseCmp(out);
}

bool Parser::parseCmp(v1::ExprPtr& out) {
    v1::ExprPtr left;
    if (!parseAdd(left)) return false;
    if (isCmpTok(kind())) {
        const v1::Token op = take();
        v1::ExprPtr right;
        if (!parseAdd(right)) return false;
        if (isCmpTok(kind())) return fail(peek(), "比较不能连写（a < b < c 要写 a < b and b < c）");
        left = makeBinary(cmpOpOf(op.kind), std::move(left), std::move(right), op);
    }
    out = std::move(left);
    return true;
}

bool Parser::parseAdd(v1::ExprPtr& out) {
    v1::ExprPtr left;
    if (!parseMul(left)) return false;
    for (;;) {
        const v1::Tok k = kind();
        if (k != v1::Tok::Plus && k != v1::Tok::Minus) break;
        const v1::Token op = take();
        v1::ExprPtr right;
        if (!parseMul(right)) return false;
        left = makeBinary(k == v1::Tok::Plus ? v1::BinOp::Add : v1::BinOp::Sub,
                          std::move(left), std::move(right), op);
    }
    out = std::move(left);
    return true;
}

bool Parser::parseMul(v1::ExprPtr& out) {
    v1::ExprPtr left;
    if (!parsePow(left)) return false;
    for (;;) {
        const v1::Tok k = kind();
        if (k != v1::Tok::Star && k != v1::Tok::Slash && k != v1::Tok::Percent) break;
        const v1::Token op = take();
        v1::ExprPtr right;
        if (!parsePow(right)) return false;
        const v1::BinOp b =
            (k == v1::Tok::Star) ? v1::BinOp::Mul
                                 : (k == v1::Tok::Slash ? v1::BinOp::Div : v1::BinOp::Mod);
        left = makeBinary(b, std::move(left), std::move(right), op);
    }
    out = std::move(left);
    return true;
}

bool Parser::parsePow(v1::ExprPtr& out) {
    v1::ExprPtr base;
    if (!parseUnary(base)) return false;
    if (kind() == v1::Tok::Caret) {
        const v1::Token op = take();
        v1::ExprPtr exponent;
        if (!parsePow(exponent)) return false;
        base = makeBinary(v1::BinOp::Pow, std::move(base), std::move(exponent), op);
    }
    out = std::move(base);
    return true;
}

bool Parser::parseUnary(v1::ExprPtr& out) {
    const v1::Tok k = kind();
    if (k == v1::Tok::Minus || k == v1::Tok::Plus) {
        const v1::Token op = take();
        v1::ExprPtr operand;
        if (!parseUnary(operand)) return false;
        auto e = std::make_unique<v1::Expr>();
        e->kind = v1::ExprKind::Unary;
        e->unOp = (k == v1::Tok::Minus) ? v1::UnOp::Neg : v1::UnOp::Pos;
        e->line = op.line;
        e->col = op.col;
        e->a = std::move(operand);
        out = std::move(e);
        return true;
    }
    return parsePostfix(out);
}

bool Parser::parsePostfix(v1::ExprPtr& out) {
    v1::ExprPtr base;
    if (!parsePrimary(base)) return false;
    while (kind() == v1::Tok::Dot) {
        if (peek(1).kind != v1::Tok::Ident) break;
        const std::string& axisName = peek(1).text;
        if (axisName != "x" && axisName != "y" && axisName != "r" && axisName != "g" &&
            axisName != "b" && axisName != "a") {
            break;
        }
        const v1::Token dot = take();
        const v1::Token axisTok = take();
        auto e = std::make_unique<v1::Expr>();
        e->kind = v1::ExprKind::Field;
        if (axisTok.text == "x") e->axis = v1::FieldAxis::X;
        else if (axisTok.text == "y") e->axis = v1::FieldAxis::Y;
        else if (axisTok.text == "r") e->axis = v1::FieldAxis::R;
        else if (axisTok.text == "g") e->axis = v1::FieldAxis::G;
        else if (axisTok.text == "b") e->axis = v1::FieldAxis::B;
        else e->axis = v1::FieldAxis::A;
        e->line = dot.line;
        e->col = dot.col;
        e->a = std::move(base);
        base = std::move(e);
    }
    out = std::move(base);
    return true;
}

bool Parser::parseCallArgs(const v1::Token& name, v1::ExprPtr& out) {
    auto e = std::make_unique<v1::Expr>();
    e->kind = v1::ExprKind::Call;
    e->text = name.text;
    e->line = name.line;
    e->col = name.col;
    take();
    if (!accept(v1::Tok::RParen)) {
        for (;;) {
            v1::ExprPtr arg;
            if (!parseExpr(arg)) return false;
            e->args.push_back(std::move(arg));
            if (accept(v1::Tok::Comma)) continue;
            if (accept(v1::Tok::RParen)) break;
            return fail(peek(), "函数 " + name.text + " 的实参之间要写 ,，或者用 ) 收尾");
        }
    }
    out = std::move(e);
    return true;
}

bool Parser::parsePrimary(v1::ExprPtr& out) {
    const v1::Token t = peek();
    switch (t.kind) {
        case v1::Tok::Number:
            take();
            out = makeNumber(t);
            return true;
        case v1::Tok::String: {
            take();
            auto e = std::make_unique<v1::Expr>();
            e->kind = v1::ExprKind::String;
            e->text = t.text;
            e->line = t.line;
            e->col = t.col;
            out = std::move(e);
            return true;
        }
        case v1::Tok::Ident: {
            take();
            if (kind() == v1::Tok::LParen) return parseCallArgs(t, out);
            auto e = std::make_unique<v1::Expr>();
            e->kind = v1::ExprKind::Ident;
            e->text = t.text;
            e->line = t.line;
            e->col = t.col;
            out = std::move(e);
            return true;
        }
        case v1::Tok::KwIf:
            take();
            return parseCallArgs(t, out);
        case v1::Tok::LParen: {
            take();
            v1::ExprPtr first;
            if (!parseExpr(first)) return false;
            if (accept(v1::Tok::Comma)) {
                v1::ExprPtr second;
                if (!parseExpr(second)) return false;
                if (kind() == v1::Tok::Comma) return fail(peek(), "向量只有两个分量");
                if (!expect(v1::Tok::RParen, "一个 )")) return false;
                auto e = std::make_unique<v1::Expr>();
                e->kind = v1::ExprKind::Vector;
                e->line = t.line;
                e->col = t.col;
                e->args.push_back(std::move(first));
                e->args.push_back(std::move(second));
                out = std::move(e);
                return true;
            }
            if (!expect(v1::Tok::RParen, "一个 )")) return false;
            out = std::move(first);
            return true;
        }
        default:
            return fail(t, std::string("这里要一个值或表达式，实际是 ") + v1::tokName(t.kind));
    }
}

}  // namespace

bool parseX(std::string_view source, Scene& out, v1::ParseError& error) {
    std::vector<v1::Token> toks;
    v1::LexError lexErr;
    if (!v1::tokenize(source, toks, lexErr, /*allowDollar=*/true)) {
        error.line = lexErr.line;
        error.col = lexErr.col;
        error.message = std::move(lexErr.message);
        return false;
    }
    out.stmts.clear();
    Parser parser(std::move(toks), error);
    return parser.parseFile(out);
}

}  // namespace x
}  // namespace mf
