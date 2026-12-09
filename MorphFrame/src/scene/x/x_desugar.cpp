// ===========================================================================
// x_desugar.cpp —— x::Scene → v1::Scene（design\x-layer-v1.md §8–§9）
// ===========================================================================
//
// 这里只做加载期展开，不产生新运行时概念：
//   let  → 深拷贝绑定的表达式 / 帧表；
//   fn   → 实参代入 + 递归内联；
//   repeat → 按 index / 列表项克隆节点，替换 $i 与 i/v。
//
// 作用域规则按 spec：不 shadow、只引用前面定义的名字、fn 无递归/前向引用。
// 常量上下文（@ / over / repeat 计数 / 列表项）用 v1::evalExpr(constantOnly)
// 判，错误归到 x 层。
// ===========================================================================

#include "scene/x/x_desugar.hpp"

#include <cmath>
#include <cstdio>
#include <deque>
#include <limits>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "scene/v1/v1_eval.hpp"
#include "scene/v1/v1_names.hpp"
#include "scene/v1/v1_value.hpp"

namespace mf {
namespace x {
namespace {

constexpr int kMaxRepeat = 4096;
constexpr int kMaxNodes = 100000;
constexpr int kMaxCallDepth = 64;

// ---------------------------------------------------------------------------
// 深拷贝（v1 AST 是 unique_ptr，没有拷贝构造）
// ---------------------------------------------------------------------------
v1::ExprPtr cloneExpr(const v1::Expr& e) {
    auto c = std::make_unique<v1::Expr>();
    c->kind = e.kind;
    c->line = e.line;
    c->col = e.col;
    c->text = e.text;
    c->number = e.number;
    c->binOp = e.binOp;
    c->unOp = e.unOp;
    c->axis = e.axis;
    for (const v1::ExprPtr& a : e.args) c->args.push_back(cloneExpr(*a));
    if (e.a) c->a = cloneExpr(*e.a);
    if (e.b) c->b = cloneExpr(*e.b);
    return c;
}

v1::Key cloneKey(const v1::Key& k) {
    v1::Key c;
    c.line = k.line;
    c.col = k.col;
    c.easing = k.easing;
    if (k.time) c.time = cloneExpr(*k.time);
    if (k.value) c.value = cloneExpr(*k.value);
    if (k.over) c.over = cloneExpr(*k.over);
    return c;
}

v1::ValueSource cloneValue(const v1::ValueSource& v) {
    v1::ValueSource c;
    c.kind = v.kind;
    c.line = v.line;
    c.col = v.col;
    if (v.expr) c.expr = cloneExpr(*v.expr);
    for (const v1::Key& k : v.keys) c.keys.push_back(cloneKey(k));
    for (const v1::ExprPtr& item : v.items) c.items.push_back(cloneExpr(*item));
    return c;
}

std::string formatNumber(double v) {
    if (std::isfinite(v) && std::floor(v) == v && std::fabs(v) < 1.0e15) {
        return std::to_string(static_cast<long long>(v));
    }
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.17g", v);
    return buf;
}

v1::ExprPtr makeNumber(double v, const std::string& text, int line, int col) {
    auto e = std::make_unique<v1::Expr>();
    e->kind = v1::ExprKind::Number;
    e->number = v;
    e->text = text.empty() ? formatNumber(v) : text;
    e->line = line;
    e->col = col;
    return e;
}

// ---------------------------------------------------------------------------
// 作用域
// ---------------------------------------------------------------------------
struct Binding {
    enum class Kind : unsigned char { Expr, Table, List };
    Kind kind = Kind::Expr;
    v1::ExprPtr expr;      // Expr
    v1::ValueSource source;  // Table / List
    int line = 0;
    int col = 0;
};

struct FnBinding;
struct TemplateBinding;

struct Scope {
    std::unordered_map<std::string, const Binding*> vars;
    std::unordered_map<std::string, const FnBinding*> fns;
    std::unordered_map<std::string, const TemplateBinding*> templates;
};

struct FnBinding {
    const Stmt* decl = nullptr;
    Scope defScope;  // 定义处可见的绑定快照（只存指针，Binding 生命周期 >= 调用）
};

struct TemplateBinding {
    const Stmt* decl = nullptr;
    Scope defScope;  // 模板定义处可见的 let / fn / 模板快照
};

struct RepeatCtx {
    std::string indexName;
    long long index = 0;
};

// 模板体子节点的平行树：source 是 x 模板里的 Stmt（按名字覆盖时用它），
// node 是已生成 v1 节点（名字已加实例前缀）。
struct TemplateChildInfo {
    const Stmt* source = nullptr;
    v1::Node* node = nullptr;
    std::vector<TemplateChildInfo> children;
};

// ---------------------------------------------------------------------------
// Desugarer
// ---------------------------------------------------------------------------
class Desugarer {
public:
    explicit Desugarer(Result& out) : out_(out) { buildForbidden(); }

    bool run(const Scene& in);

private:
    void buildForbidden() {
        std::vector<std::string> names;
        v1::functionNames(names);
        for (const std::string& s : names) forbidden_.insert(s);
        names.clear();
        v1::builtinValueNames(names);
        for (const std::string& s : names) forbidden_.insert(s);
        names.clear();
        v1::colorRoleNames(names);
        for (const std::string& s : names) forbidden_.insert(s);
        names.clear();
        v1::easingNames(names);
        for (const std::string& s : names) forbidden_.insert(s);
        forbidden_.insert("v");  // repeat 的值内建名
    }

    bool fail(int line, int col, std::string msg) {
        out_.diags.push_back(Diag{line, col, std::move(msg)});
        return false;
    }
    bool fail(const v1::Expr& e, std::string msg) { return fail(e.line, e.col, std::move(msg)); }

    bool precollect(const Scene& in);
    bool runTop(const Scene& in);

    bool defineLet(const Stmt& stmt, Scope& scope, bool local,
                   std::deque<Binding>& storage);
    bool defineFn(const Stmt& stmt, Scope& scope);
    bool defineTemplate(const Stmt& stmt, Scope& scope);

    bool inlineExpr(const v1::Expr& e, const Scope& scope, int depth, v1::ExprPtr& out);
    bool inlineCall(const FnBinding& fn, const v1::Expr& call, const Scope& caller, int depth,
                    v1::ExprPtr& out);
    bool inlineValue(const v1::ValueSource& v, const Scope& scope, int depth,
                     v1::ValueSource& out);
    bool constNumber(const v1::Expr& e, int line, int col, const char* what, double& out);

    bool desugarRepeat(const Stmt& stmt, const Scope& scope, std::vector<v1::NodePtr>& target,
                       bool topLevel);
    bool desugarInherit(const Stmt& stmt, const Scope& scope, const RepeatCtx* rn,
                        const std::string& origin, bool topLevel,
                        std::vector<v1::NodePtr>& target);
    bool desugarTemplateChild(const Stmt& stmt, const Scope& scope, const std::string& prefix,
                              const std::string& origin, std::vector<v1::NodePtr>& target,
                              TemplateChildInfo* infoOut);
    bool mergeTemplateChildOverride(v1::Node& target, const TemplateChildInfo& info,
                                    const Stmt& overrideStmt, const Scope& scope,
                                    const RepeatCtx* rn, const std::string& origin);
    bool desugarNode(const Stmt& stmt, const Scope& scope, const RepeatCtx* rn,
                     const std::string& origin, bool topLevel,
                     std::vector<v1::NodePtr>& target);
    bool expandName(const std::string& name, const RepeatCtx& rn, int line, int col,
                    std::string& out);
    bool addName(const std::string& name, int line, int col);

    Result& out_;
    std::deque<Binding> bindings_;  // 顶层 let 的稳定存储
    std::deque<FnBinding> fns_;     // 顶层 fn 的稳定存储
    std::deque<TemplateBinding> templates_;  // 顶层 template 的稳定存储
    std::unordered_map<std::string, int> allNames_;  // 顶层 let/fn 名字 → 行
    std::unordered_map<std::string, int> allTemplateNames_;  // 顶层模板名 → 行
    std::unordered_map<std::string, std::pair<int, int>> nodeNames_;
    std::unordered_set<std::string> forbidden_;
    int globalCount_ = 0;
    int nodeCount_ = 0;
};

bool Desugarer::run(const Scene& in) {
    if (!precollect(in)) return false;
    if (!runTop(in)) return false;
    if (globalCount_ > 1) {
        return fail(1, 1, "global 只能有一个");
    }
    out_.nodes = nodeCount_;
    return out_.ok();
}

bool Desugarer::precollect(const Scene& in) {
    for (const StmtPtr& stmt : in.stmts) {
        if (!stmt) continue;
        if (stmt->kind == Stmt::Kind::Template) {
            if (forbidden_.count(stmt->name) != 0) {
                return fail(stmt->line, stmt->col,
                            "模板名 " + stmt->name + " 是内置名/函数名/颜色角色");
            }
            const auto it = allTemplateNames_.find(stmt->name);
            if (it != allTemplateNames_.end()) {
                return fail(stmt->line, stmt->col,
                            "模板名 " + stmt->name + " 重复定义（前一个在第 " +
                                std::to_string(it->second) + " 行）");
            }
            allTemplateNames_.emplace(stmt->name, stmt->line);
            continue;
        }
        if (stmt->kind != Stmt::Kind::Let && stmt->kind != Stmt::Kind::Fn) continue;
        if (forbidden_.count(stmt->name) != 0) {
            return fail(stmt->line, stmt->col,
                        "名字 " + stmt->name + " 是内置名/函数名/颜色角色，x 层不能遮蔽");
        }
        const auto it = allNames_.find(stmt->name);
        if (it != allNames_.end()) {
            return fail(stmt->line, stmt->col,
                        "名字 " + stmt->name + " 重复定义（前一个在第 " +
                            std::to_string(it->second) + " 行）");
        }
        allNames_.emplace(stmt->name, stmt->line);
    }
    return true;
}

bool Desugarer::runTop(const Scene& in) {
    Scope top;
    for (const StmtPtr& stmt : in.stmts) {
        if (!stmt) continue;
        switch (stmt->kind) {
            case Stmt::Kind::Let:
                if (!defineLet(*stmt, top, false, bindings_)) return false;
                break;
            case Stmt::Kind::Fn:
                if (!defineFn(*stmt, top)) return false;
                break;
            case Stmt::Kind::Template:
                if (!defineTemplate(*stmt, top)) return false;
                break;
            case Stmt::Kind::Inherit:
                if (!desugarInherit(*stmt, top, nullptr, /*origin=*/"",
                                    /*topLevel=*/true, out_.scene.nodes))
                    return false;
                break;
            case Stmt::Kind::Repeat:
                if (!desugarRepeat(*stmt, top, out_.scene.nodes, /*topLevel=*/true)) return false;
                break;
            case Stmt::Kind::Node:
                if (!desugarNode(*stmt, top, nullptr, /*origin=*/"", /*topLevel=*/true,
                                 out_.scene.nodes))
                    return false;
                break;
        }
    }
    return true;
}

bool Desugarer::defineLet(const Stmt& stmt, Scope& scope, bool local,
                          std::deque<Binding>& storage) {
    if (forbidden_.count(stmt.name) != 0) {
        return fail(stmt.line, stmt.col,
                    "名字 " + stmt.name + " 是内置名/函数名/颜色角色，x 层不能遮蔽");
    }
    if (allTemplateNames_.count(stmt.name) != 0) {
        return fail(stmt.line, stmt.col,
                    "名字 " + stmt.name + " 和模板重名（x 层不混用两个名字空间）");
    }
    if (scope.vars.count(stmt.name) != 0 || scope.fns.count(stmt.name) != 0) {
        return fail(stmt.line, stmt.col, "名字 " + stmt.name + " 重复定义");
    }
    if (local && allNames_.count(stmt.name) != 0) {
        return fail(stmt.line, stmt.col,
                    "局部 let " + stmt.name + " 和顶层名字重名（x 层不 shadow）");
    }

    v1::ValueSource value;
    if (!inlineValue(stmt.value, scope, 0, value)) return false;

    Binding b;
    b.line = stmt.line;
    b.col = stmt.col;
    if (value.kind == v1::ValueSource::Kind::Expr) {
        b.kind = Binding::Kind::Expr;
        b.expr = std::move(value.expr);
    } else if (value.kind == v1::ValueSource::Kind::Table) {
        if (local) return fail(stmt.line, stmt.col, "repeat 体内的 let 只能是表达式");
        b.kind = Binding::Kind::Table;
        b.source = std::move(value);
    } else {
        if (local) return fail(stmt.line, stmt.col, "repeat 体内的 let 只能是表达式");
        b.kind = Binding::Kind::List;
        b.source = std::move(value);
        for (const v1::ExprPtr& item : b.source.items) {
            double number = 0.0;
            if (!constNumber(*item, item->line, item->col, "列表项", number)) return false;
        }
    }

    storage.push_back(std::move(b));
    scope.vars[stmt.name] = &storage.back();
    return true;
}

bool Desugarer::defineFn(const Stmt& stmt, Scope& scope) {
    if (forbidden_.count(stmt.name) != 0) {
        return fail(stmt.line, stmt.col,
                    "名字 " + stmt.name + " 是内置名/函数名/颜色角色，x 层不能遮蔽");
    }
    if (allTemplateNames_.count(stmt.name) != 0) {
        return fail(stmt.line, stmt.col,
                    "名字 " + stmt.name + " 和模板重名（x 层不混用两个名字空间）");
    }
    if (scope.vars.count(stmt.name) != 0 || scope.fns.count(stmt.name) != 0) {
        return fail(stmt.line, stmt.col, "名字 " + stmt.name + " 重复定义");
    }
    std::unordered_set<std::string> seen;
    for (const std::string& p : stmt.params) {
        if (forbidden_.count(p) != 0) {
            return fail(stmt.line, stmt.col,
                        "fn 参数 " + p + " 是内置名/函数名，x 层不能遮蔽");
        }
        if (!seen.insert(p).second) {
            return fail(stmt.line, stmt.col, "fn 参数 " + p + " 重复");
        }
        if (scope.vars.count(p) != 0 || scope.fns.count(p) != 0 || allNames_.count(p) != 0) {
            return fail(stmt.line, stmt.col,
                        "fn 参数 " + p + " 和已有的 let/fn 重名（x 层不 shadow）");
        }
    }

    FnBinding fn;
    fn.decl = &stmt;
    fn.defScope = scope;
    fns_.push_back(std::move(fn));
    scope.fns[stmt.name] = &fns_.back();
    return true;
}

bool Desugarer::defineTemplate(const Stmt& stmt, Scope& scope) {
    if (forbidden_.count(stmt.name) != 0) {
        return fail(stmt.line, stmt.col,
                    "模板名 " + stmt.name + " 是内置名/函数名，x 层不能遮蔽");
    }
    if (scope.templates.count(stmt.name) != 0) {
        return fail(stmt.line, stmt.col, "模板名 " + stmt.name + " 重复定义");
    }
    if (allNames_.count(stmt.name) != 0) {
        return fail(stmt.line, stmt.col,
                    "模板名 " + stmt.name + " 和 let / fn 重名（x 层不混用两个名字空间）");
    }

    if (stmt.paramDefaults.size() != stmt.params.size()) {
        return fail(stmt.line, stmt.col, "内部错误：模板参数和默认值数量不一致");
    }
    std::unordered_set<std::string> seen;
    for (std::size_t i = 0; i < stmt.params.size(); ++i) {
        const std::string& p = stmt.params[i];
        if (forbidden_.count(p) != 0) {
            return fail(stmt.line, stmt.col,
                        "模板参数 " + p + " 是内置名/函数名，x 层不能遮蔽");
        }
        if (!seen.insert(p).second) {
            return fail(stmt.line, stmt.col, "模板参数 " + p + " 重复");
        }
        if (scope.vars.count(p) != 0 || scope.fns.count(p) != 0 ||
            scope.templates.count(p) != 0 || allNames_.count(p) != 0) {
            return fail(stmt.line, stmt.col,
                        "模板参数 " + p + " 和已有的 let / fn / 模板重名（x 层不 shadow）");
        }
        (void)i;
    }

    TemplateBinding tb;
    tb.decl = &stmt;
    tb.defScope = scope;
    templates_.push_back(std::move(tb));
    scope.templates[stmt.name] = &templates_.back();
    return true;
}

bool Desugarer::inlineExpr(const v1::Expr& e, const Scope& scope, int depth,
                           v1::ExprPtr& out) {
    if (depth > kMaxCallDepth) {
        return fail(e, "fn 内联太深（超过 " + std::to_string(kMaxCallDepth) + " 层，可能有递归）");
    }

    switch (e.kind) {
        case v1::ExprKind::Number:
        case v1::ExprKind::String:
            out = cloneExpr(e);
            return true;

        case v1::ExprKind::Ident: {
            const auto v = scope.vars.find(e.text);
            if (v != scope.vars.end()) {
                const Binding& b = *v->second;
                if (b.kind != Binding::Kind::Expr) {
                    return fail(e, "名字 " + e.text + " 是" +
                                        (b.kind == Binding::Kind::Table ? "帧表" : "列表") +
                                        " let，不能当表达式用");
                }
                out = cloneExpr(*b.expr);
                return true;
            }
            const auto later = allNames_.find(e.text);
            if (later != allNames_.end()) {
                return fail(e, "名字 " + e.text + " 用在了定义之前（它定义在第 " +
                                    std::to_string(later->second) + " 行）");
            }
            out = cloneExpr(e);
            return true;
        }

        case v1::ExprKind::Call: {
            const auto f = scope.fns.find(e.text);
            if (f != scope.fns.end()) return inlineCall(*f->second, e, scope, depth, out);
            if (scope.vars.count(e.text) != 0) {
                return fail(e, "名字 " + e.text + " 是 let，不是函数");
            }
            const auto later = allNames_.find(e.text);
            if (later != allNames_.end()) {
                return fail(e, "函数 " + e.text + " 用在了定义之前（它定义在第 " +
                                    std::to_string(later->second) + " 行）");
            }
            auto c = std::make_unique<v1::Expr>();
            c->kind = v1::ExprKind::Call;
            c->line = e.line;
            c->col = e.col;
            c->text = e.text;
            for (const v1::ExprPtr& arg : e.args) {
                v1::ExprPtr a;
                if (!inlineExpr(*arg, scope, depth, a)) return false;
                c->args.push_back(std::move(a));
            }
            out = std::move(c);
            return true;
        }

        case v1::ExprKind::Vector: {
            auto c = std::make_unique<v1::Expr>();
            c->kind = v1::ExprKind::Vector;
            c->line = e.line;
            c->col = e.col;
            for (const v1::ExprPtr& arg : e.args) {
                v1::ExprPtr a;
                if (!inlineExpr(*arg, scope, depth, a)) return false;
                c->args.push_back(std::move(a));
            }
            out = std::move(c);
            return true;
        }

        case v1::ExprKind::Field:
        case v1::ExprKind::Unary: {
            auto c = std::make_unique<v1::Expr>();
            c->kind = e.kind;
            c->line = e.line;
            c->col = e.col;
            c->axis = e.axis;
            c->unOp = e.unOp;
            v1::ExprPtr a;
            if (!inlineExpr(*e.a, scope, depth, a)) return false;
            c->a = std::move(a);
            out = std::move(c);
            return true;
        }

        case v1::ExprKind::Binary: {
            auto c = std::make_unique<v1::Expr>();
            c->kind = v1::ExprKind::Binary;
            c->line = e.line;
            c->col = e.col;
            c->binOp = e.binOp;
            v1::ExprPtr a;
            v1::ExprPtr b;
            if (!inlineExpr(*e.a, scope, depth, a)) return false;
            if (!inlineExpr(*e.b, scope, depth, b)) return false;
            c->a = std::move(a);
            c->b = std::move(b);
            out = std::move(c);
            return true;
        }
    }
    return fail(e, "内部错误：未知表达式种类");
}

bool Desugarer::inlineCall(const FnBinding& fn, const v1::Expr& call, const Scope& caller,
                           int depth, v1::ExprPtr& out) {
    if (!fn.decl || !fn.decl->fnBody) return fail(call, "内部错误：fn 没有函数体");
    if (call.args.size() != fn.decl->params.size()) {
        return fail(call, "fn " + fn.decl->name + " 要 " +
                              std::to_string(fn.decl->params.size()) + " 个参数，实际给了 " +
                              std::to_string(call.args.size()) + " 个");
    }

    std::vector<v1::ExprPtr> args;
    args.reserve(call.args.size());
    for (const v1::ExprPtr& arg : call.args) {
        v1::ExprPtr a;
        if (!inlineExpr(*arg, caller, depth + 1, a)) return false;
        args.push_back(std::move(a));
    }

    Scope child = fn.defScope;
    std::deque<Binding> params;
    for (std::size_t i = 0; i < fn.decl->params.size(); ++i) {
        Binding b;
        b.kind = Binding::Kind::Expr;
        b.expr = cloneExpr(*args[i]);
        b.line = call.line;
        b.col = call.col;
        params.push_back(std::move(b));
        child.vars[fn.decl->params[i]] = &params.back();
    }

    return inlineExpr(*fn.decl->fnBody, child, depth + 1, out);
}

bool Desugarer::constNumber(const v1::Expr& e, int line, int col, const char* what,
                            double& out) {
    v1::EvalContext ctx;
    ctx.constantOnly = true;
    v1::EvalReport report;
    v1::Value value;
    const bool ok = v1::evalExpr(e, ctx, value, report);
    if (!ok) {
        std::string detail = "不是常量表达式";
        for (const v1::EvalIssue& issue : report.issues) {
            if (issue.fatal) {
                detail = issue.message;
                break;
            }
        }
        return fail(line, col, std::string(what) + " 必须是常量：" + detail);
    }
    if (!value.isNumber() || !std::isfinite(value.number)) {
        return fail(line, col, std::string(what) + " 必须是有限数字");
    }
    out = value.number;
    return true;
}

bool Desugarer::inlineValue(const v1::ValueSource& v, const Scope& scope, int depth,
                            v1::ValueSource& out) {
    out = v1::ValueSource{};
    out.line = v.line;
    out.col = v.col;

    if (v.kind == v1::ValueSource::Kind::Expr) {
        if (!v.expr) return fail(v.line, v.col, "内部错误：空表达式");
        if (v.expr->kind == v1::ExprKind::Ident) {
            const auto it = scope.vars.find(v.expr->text);
            if (it != scope.vars.end()) {
                const Binding& b = *it->second;
                if (b.kind == Binding::Kind::Table) {
                    out = cloneValue(b.source);
                    out.line = v.line;
                    out.col = v.col;
                    return true;
                }
                if (b.kind == Binding::Kind::List) {
                    return fail(v.expr->line, v.expr->col,
                                "列表 let " + v.expr->text + " 只能作为 repeat 的列表源");
                }
            }
        }
        out.kind = v1::ValueSource::Kind::Expr;
        return inlineExpr(*v.expr, scope, depth, out.expr);
    }

    if (v.kind == v1::ValueSource::Kind::Table) {
        out.kind = v1::ValueSource::Kind::Table;
        for (const v1::Key& k : v.keys) {
            v1::Key c;
            c.line = k.line;
            c.col = k.col;
            c.easing = k.easing;
            if (!k.time || !inlineExpr(*k.time, scope, depth, c.time)) return false;
            double number = 0.0;
            if (!constNumber(*c.time, k.line, k.col, "帧表键", number)) return false;
            if (!k.value || !inlineExpr(*k.value, scope, depth, c.value)) return false;
            if (k.over) {
                if (!inlineExpr(*k.over, scope, depth, c.over)) return false;
                if (!constNumber(*c.over, k.line, k.col, "over 时长", number)) return false;
            }
            out.keys.push_back(std::move(c));
        }
        return true;
    }

    out.kind = v1::ValueSource::Kind::List;
    for (const v1::ExprPtr& item : v.items) {
        v1::ExprPtr c;
        if (!inlineExpr(*item, scope, depth, c)) return false;
        out.items.push_back(std::move(c));
    }
    return true;
}

bool Desugarer::expandName(const std::string& name, const RepeatCtx& rn, int line, int col,
                           std::string& out) {
    const std::string token = "$" + rn.indexName;
    if (name.find(token) == std::string::npos) {
        return fail(line, col, "repeat 体内的有名节点 " + name + " 必须含 " + token);
    }
    out = name;
    std::size_t pos = 0;
    while ((pos = out.find(token, pos)) != std::string::npos) {
        out.replace(pos, token.size(), std::to_string(rn.index));
        pos += 1;
    }
    if (out.find('$') != std::string::npos) {
        return fail(line, col, "节点名 " + name + " 里有未知的 $ 模板（这里只认 " + token + "）");
    }
    return true;
}

bool Desugarer::addName(const std::string& name, int line, int col) {
    if (name.empty()) return true;
    const auto it = nodeNames_.find(name);
    if (it != nodeNames_.end()) {
        return fail(line, col, "节点名 " + name + " 重复（前一个在第 " +
                                   std::to_string(it->second.first) + " 行）");
    }
    nodeNames_.emplace(name, std::make_pair(line, col));
    return true;
}

bool Desugarer::desugarTemplateChild(const Stmt& stmt, const Scope& scope,
                                     const std::string& prefix, const std::string& origin,
                                     std::vector<v1::NodePtr>& target,
                                     TemplateChildInfo* infoOut) {
    if (infoOut != nullptr) {
        infoOut->source = &stmt;
        infoOut->node = nullptr;
        infoOut->children.clear();
    }
    if (stmt.kind != Stmt::Kind::Node) {
        return fail(stmt.line, stmt.col, "模板体里只能是普通节点");
    }
    if (stmt.type == "global") {
        return fail(stmt.line, stmt.col, "模板体里不能有 global");
    }
    if (stmt.name.empty()) {
        return fail(stmt.line, stmt.col,
                    "模板体里的子节点必须有名字（实例化时加实例名前缀）");
    }
    if (stmt.name.find('$') != std::string::npos) {
        return fail(stmt.line, stmt.col, "模板体里的子节点名不能有 $");
    }
    if (nodeCount_ >= kMaxNodes) {
        return fail(stmt.line, stmt.col, "展开后的节点超过 100000");
    }

    auto node = std::make_unique<v1::Node>();
    node->type = stmt.type;
    node->name = prefix + "_" + stmt.name;
    node->line = stmt.line;
    node->col = stmt.col;
    node->origin = origin;
    if (infoOut != nullptr) infoOut->node = node.get();

    for (const v1::Attr& attr : stmt.attrs) {
        v1::Attr a;
        a.path = attr.path;
        a.line = attr.line;
        a.col = attr.col;
        a.origin = origin;
        if (!inlineValue(attr.value, scope, 0, a.value)) return false;
        node->attrs.push_back(std::move(a));
    }

    for (const StmtPtr& child : stmt.children) {
        if (!child) continue;
        if (child->kind != Stmt::Kind::Node) {
            return fail(child->line, child->col, "模板体里的节点不能写 x 语句");
        }
        if (!desugarTemplateChild(*child, scope, node->name, origin, node->children,
                                  infoOut != nullptr ? &infoOut->children.emplace_back() : nullptr))
            return false;
    }

    if (!addName(node->name, stmt.line, stmt.col)) return false;
    ++nodeCount_;
    target.push_back(std::move(node));
    return true;
}

bool Desugarer::mergeTemplateChildOverride(v1::Node& target, const TemplateChildInfo& info,
                                           const Stmt& overrideStmt, const Scope& scope,
                                           const RepeatCtx* rn, const std::string& origin) {
    (void)rn;
    if (overrideStmt.kind != Stmt::Kind::Node) {
        return fail(overrideStmt.line, overrideStmt.col, "覆盖模板子节点必须是节点");
    }
    if (overrideStmt.type != target.type) {
        return fail(overrideStmt.line, overrideStmt.col,
                    "覆盖模板子节点 " + overrideStmt.name + " 的类型要跟模板一样（" +
                        target.type + "，这里是 " + overrideStmt.type + "）");
    }

    for (const v1::Attr& attr : overrideStmt.attrs) {
        v1::Attr a;
        a.path = attr.path;
        a.line = attr.line;
        a.col = attr.col;
        a.origin = origin;
        if (!inlineValue(attr.value, scope, 0, a.value)) return false;
        bool replaced = false;
        for (v1::Attr& prev : target.attrs) {
            if (prev.path == a.path) {
                prev = std::move(a);
                replaced = true;
                break;
            }
        }
        if (!replaced) target.attrs.push_back(std::move(a));
    }

    for (const StmtPtr& child : overrideStmt.children) {
        if (!child) continue;
        if (child->kind != Stmt::Kind::Node) {
            return fail(child->line, child->col,
                        "覆盖模板子节点时只收属性和嵌套的模板子节点；不能写 repeat / inherit");
        }
        if (child->name.empty()) {
            return fail(child->line, child->col, "覆盖模板子节点时，嵌套节点必须有名字");
        }
        bool merged = false;
        for (const TemplateChildInfo& ci : info.children) {
            if (ci.source != nullptr && ci.source->name == child->name) {
                if (!mergeTemplateChildOverride(*ci.node, ci, *child, scope, rn, origin))
                    return false;
                merged = true;
                break;
            }
        }
        if (!merged) {
            return fail(child->line, child->col,
                        "覆盖模板子节点 " + overrideStmt.name + " 时不能新增子节点 " +
                            child->name + "；新子节点写在外层 inherit 体里");
        }
    }
    return true;
}

bool Desugarer::desugarInherit(const Stmt& stmt, const Scope& scope, const RepeatCtx* rn,
                               const std::string& origin, bool topLevel,
                               std::vector<v1::NodePtr>& target) {
    const auto it = scope.templates.find(stmt.base);
    if (it == scope.templates.end()) {
        const auto later = allTemplateNames_.find(stmt.base);
        if (later != allTemplateNames_.end()) {
            return fail(stmt.line, stmt.col,
                        "模板 " + stmt.base + " 用在了定义之前（它定义在第 " +
                            std::to_string(later->second) + " 行）");
        }
        return fail(stmt.line, stmt.col, "不认识的模板 " + stmt.base);
    }
    const TemplateBinding& tb = *it->second;
    const Stmt& decl = *tb.decl;
    if (decl.type == "global") {
        return fail(stmt.line, stmt.col, "模板不能以 global 为基类型");
    }
    if (stmt.args.size() > decl.params.size()) {
        return fail(stmt.line, stmt.col,
                    "模板 " + decl.name + " 最多 " + std::to_string(decl.params.size()) +
                        " 个参数，实际给了 " + std::to_string(stmt.args.size()));
    }

    std::vector<v1::ExprPtr> args;
    args.reserve(stmt.args.size());
    for (const v1::ExprPtr& arg : stmt.args) {
        v1::ExprPtr a;
        if (!inlineExpr(*arg, scope, 0, a)) return false;
        args.push_back(std::move(a));
    }

    Scope paramScope = tb.defScope;
    std::deque<Binding> params;
    for (std::size_t i = 0; i < decl.params.size(); ++i) {
        v1::ExprPtr value;
        if (i < args.size()) {
            value = cloneExpr(*args[i]);
        } else if (decl.paramDefaults[i]) {
            if (!inlineExpr(*decl.paramDefaults[i], paramScope, 0, value)) return false;
        } else {
            return fail(stmt.line, stmt.col,
                        "继承 " + decl.name + " 缺参数 " + decl.params[i] + "（它没有默认值）");
        }
        Binding b;
        b.kind = Binding::Kind::Expr;
        b.expr = std::move(value);
        b.line = stmt.line;
        b.col = stmt.col;
        params.push_back(std::move(b));
        paramScope.vars[decl.params[i]] = &params.back();
    }

    std::string instanceOrigin = origin;
    if (!instanceOrigin.empty()) instanceOrigin += "；";
    instanceOrigin += "inherit " + stmt.base;

    auto node = std::make_unique<v1::Node>();
    node->type = decl.type;
    node->line = stmt.line;
    node->col = stmt.col;
    node->origin = instanceOrigin;

    if (stmt.name.empty()) {
        return fail(stmt.line, stmt.col, "inherit 的实例节点必须有名字");
    }
    if (rn != nullptr) {
        if (!expandName(stmt.name, *rn, stmt.line, stmt.col, node->name)) return false;
    } else {
        if (stmt.name.find('$') != std::string::npos) {
            return fail(stmt.line, stmt.col, "节点名里的 $ 只能出现在 repeat 体内");
        }
        node->name = stmt.name;
    }

    // 模板体的属性：参数作用域；先放进去，等继承体覆盖。
    for (const v1::Attr& attr : decl.attrs) {
        v1::Attr a;
        a.path = attr.path;
        a.line = attr.line;
        a.col = attr.col;
        a.origin = instanceOrigin;
        if (!inlineValue(attr.value, paramScope, 0, a.value)) return false;
        node->attrs.push_back(std::move(a));
    }

    // 模板体的结构：每个实例的子节点加「实例名_」前缀，避免多次实例化撞名。
    std::vector<TemplateChildInfo> templateChildren;
    templateChildren.reserve(decl.children.size());
    for (const StmtPtr& child : decl.children) {
        if (!child) continue;
        TemplateChildInfo info;
        if (!desugarTemplateChild(*child, paramScope, node->name, instanceOrigin,
                                  node->children, &info))
            return false;
        templateChildren.push_back(std::move(info));
    }

    // 继承体的属性：调用处作用域；同路径替换，新路径追加。
    for (const v1::Attr& attr : stmt.attrs) {
        v1::Attr a;
        a.path = attr.path;
        a.line = attr.line;
        a.col = attr.col;
        a.origin = instanceOrigin;
        if (!inlineValue(attr.value, scope, 0, a.value)) return false;
        bool replaced = false;
        for (v1::Attr& prev : node->attrs) {
            if (prev.path == a.path) {
                prev = std::move(a);
                replaced = true;
                break;
            }
        }
        if (!replaced) node->attrs.push_back(std::move(a));
    }

    for (const StmtPtr& child : stmt.children) {
        if (!child) continue;
        if (child->kind == Stmt::Kind::Node && !child->name.empty()) {
            bool overridden = false;
            for (const TemplateChildInfo& info : templateChildren) {
                if (info.source != nullptr && info.source->name == child->name) {
                    if (!mergeTemplateChildOverride(*info.node, info, *child, scope, rn,
                                                    instanceOrigin))
                        return false;
                    overridden = true;
                    break;
                }
            }
            if (overridden) continue;
        }
        if (child->kind == Stmt::Kind::Node) {
            if (!desugarNode(*child, scope, rn, instanceOrigin, /*topLevel=*/false,
                             node->children))
                return false;
        } else if (child->kind == Stmt::Kind::Repeat) {
            if (!desugarRepeat(*child, scope, node->children, /*topLevel=*/false))
                return false;
        } else if (child->kind == Stmt::Kind::Inherit) {
            if (!desugarInherit(*child, scope, rn, instanceOrigin, /*topLevel=*/false,
                                node->children))
                return false;
        } else {
            return fail(child->line, child->col, "inherit 体里不能有 let / fn");
        }
    }

    if (nodeCount_ >= kMaxNodes) {
        return fail(stmt.line, stmt.col, "展开后的节点超过 100000");
    }
    if (!addName(node->name, stmt.line, stmt.col)) return false;
    ++nodeCount_;
    (void)topLevel;
    target.push_back(std::move(node));
    return true;
}

bool Desugarer::desugarRepeat(const Stmt& stmt, const Scope& scope,
                              std::vector<v1::NodePtr>& target, bool topLevel) {
    if (stmt.body.empty()) {
        return fail(stmt.line, stmt.col, "repeat 体里没有节点");
    }
    ++out_.repeats;

    struct Item {
        double value = 0.0;
        std::string text;
        int line = 0;
        int col = 0;
    };
    std::vector<Item> items;
    long long count = 0;

    if (stmt.repeatIsList) {
        if (!stmt.items.empty()) {
            for (const v1::ExprPtr& item : stmt.items) {
                v1::ExprPtr inlined;
                if (!inlineExpr(*item, scope, 0, inlined)) return false;
                double number = 0.0;
                if (!constNumber(*inlined, item->line, item->col, "repeat 列表项", number))
                    return false;
                Item it;
                it.value = number;
                it.text = inlined->kind == v1::ExprKind::Number ? inlined->text
                                                                : formatNumber(number);
                it.line = item->line;
                it.col = item->col;
                items.push_back(std::move(it));
            }
        } else {
            if (!stmt.count) return fail(stmt.line, stmt.col, "repeat 缺列表源");
            if (stmt.count->kind != v1::ExprKind::Ident) {
                return fail(stmt.count->line, stmt.count->col,
                            "repeat 的列表源必须是列表字面量或列表 let");
            }
            const auto it = scope.vars.find(stmt.count->text);
            if (it == scope.vars.end() || it->second->kind != Binding::Kind::List) {
                return fail(stmt.count->line, stmt.count->col,
                            "repeat 的列表源 " + stmt.count->text + " 不是列表 let");
            }
            const Binding& b = *it->second;
            for (const v1::ExprPtr& item : b.source.items) {
                double number = 0.0;
                if (!constNumber(*item, item->line, item->col, "repeat 列表项", number))
                    return false;
                Item v;
                v.value = number;
                v.text = item->kind == v1::ExprKind::Number ? item->text : formatNumber(number);
                v.line = item->line;
                v.col = item->col;
                items.push_back(std::move(v));
            }
        }
        if (items.empty()) return fail(stmt.line, stmt.col, "repeat 的列表不能为空");
        if (items.size() > static_cast<std::size_t>(kMaxRepeat)) {
            return fail(stmt.line, stmt.col, "repeat 的列表超过 4096 项");
        }
        count = static_cast<long long>(items.size());
    } else {
        if (!stmt.count) return fail(stmt.line, stmt.col, "repeat 缺计数");
        v1::ExprPtr inlined;
        if (!inlineExpr(*stmt.count, scope, 0, inlined)) return false;
        double number = 0.0;
        if (!constNumber(*inlined, stmt.line, stmt.col, "repeat 计数", number)) return false;
        if (number < 1.0 || number > static_cast<double>(kMaxRepeat) ||
            std::floor(number) != number) {
            return fail(stmt.line, stmt.col, "repeat 计数要是 1..4096 的整数");
        }
        count = static_cast<long long>(number);
    }

    for (long long index = 0; index < count; ++index) {
        Scope iter = scope;
        std::deque<Binding> locals;

        Binding ib;
        ib.kind = Binding::Kind::Expr;
        ib.expr = makeNumber(static_cast<double>(index), std::to_string(index), stmt.line,
                             stmt.col);
        ib.line = stmt.line;
        ib.col = stmt.col;
        locals.push_back(std::move(ib));
        iter.vars[stmt.indexName] = &locals.back();

        if (stmt.repeatIsList) {
            const Item& item = items[static_cast<std::size_t>(index)];
            Binding vb;
            vb.kind = Binding::Kind::Expr;
            vb.expr = makeNumber(item.value, item.text, item.line, item.col);
            vb.line = item.line;
            vb.col = item.col;
            locals.push_back(std::move(vb));
            iter.vars[stmt.valueName] = &locals.back();
        }

        // 局部 let 必须在节点前（parser 已保证顺序；这里再防一手）
        bool sawNode = false;
        for (const StmtPtr& child : stmt.body) {
            if (!child) continue;
            if (child->kind == Stmt::Kind::Let) {
                if (sawNode) {
                    return fail(child->line, child->col,
                                "repeat 体的局部 let 必须写在所有节点前面");
                }
                if (!defineLet(*child, iter, /*local=*/true, locals)) return false;
                continue;
            }
            sawNode = true;
            RepeatCtx rn;
            rn.indexName = stmt.indexName;
            rn.index = index;
            std::string origin = "repeat 第 " + std::to_string(index + 1) + " 轮，" +
                                 stmt.indexName + "=" + std::to_string(index);
            if (stmt.repeatIsList) {
                origin += "，" + stmt.valueName + "=" +
                          items[static_cast<std::size_t>(index)].text;
            }
            if (child->kind == Stmt::Kind::Node) {
                if (!desugarNode(*child, iter, &rn, origin, topLevel, target)) return false;
            } else if (child->kind == Stmt::Kind::Inherit) {
                if (!desugarInherit(*child, iter, &rn, origin, topLevel, target))
                    return false;
            } else {
                return fail(child->line, child->col, "repeat 体里只能是局部 let 或节点");
            }
        }
        if (!sawNode) {
            return fail(stmt.line, stmt.col, "repeat 体里没有节点（只有局部 let）");
        }
    }
    return true;
}

bool Desugarer::desugarNode(const Stmt& stmt, const Scope& scope, const RepeatCtx* rn,
                            const std::string& origin, bool topLevel,
                            std::vector<v1::NodePtr>& target) {
    if (nodeCount_ >= kMaxNodes) {
        return fail(stmt.line, stmt.col, "展开后的节点超过 100000");
    }

    auto node = std::make_unique<v1::Node>();
    node->type = stmt.type;
    node->line = stmt.line;
    node->col = stmt.col;
    node->origin = origin;

    if (stmt.name.empty()) {
        node->name.clear();
    } else if (rn != nullptr) {
        if (!expandName(stmt.name, *rn, stmt.line, stmt.col, node->name)) return false;
    } else {
        if (stmt.name.find('$') != std::string::npos) {
            return fail(stmt.line, stmt.col,
                        "节点名里的 $ 只能出现在 repeat 体内");
        }
        node->name = stmt.name;
    }

    if (node->type == "global") {
        if (!topLevel) return fail(stmt.line, stmt.col, "global 只能写在顶层");
        ++globalCount_;
        if (globalCount_ > 1) return fail(stmt.line, stmt.col, "global 只能有一个");
        if (!stmt.children.empty()) {
            return fail(stmt.line, stmt.col, "global 里只能写属性（canvas / duration）");
        }
    }

    for (const v1::Attr& attr : stmt.attrs) {
        v1::Attr a;
        a.path = attr.path;
        a.line = attr.line;
        a.col = attr.col;
        a.origin = origin;
        if (!inlineValue(attr.value, scope, 0, a.value)) return false;
        node->attrs.push_back(std::move(a));
    }

    for (const StmtPtr& child : stmt.children) {
        if (!child) continue;
        if (child->kind == Stmt::Kind::Node) {
            if (!desugarNode(*child, scope, rn, origin, /*topLevel=*/false, node->children))
                return false;
        } else if (child->kind == Stmt::Kind::Repeat) {
            if (rn != nullptr) {
                return fail(child->line, child->col, "repeat 不能嵌套");
            }
            if (!desugarRepeat(*child, scope, node->children, /*topLevel=*/false))
                return false;
        } else if (child->kind == Stmt::Kind::Inherit) {
            if (!desugarInherit(*child, scope, rn, origin, /*topLevel=*/false,
                                node->children))
                return false;
        } else {
            return fail(child->line, child->col, "节点里不能有 let / fn");
        }
    }

    if (!addName(node->name, stmt.line, stmt.col)) return false;
    ++nodeCount_;
    target.push_back(std::move(node));
    return true;
}

}  // namespace

bool desugar(const Scene& in, Result& out) {
    out = Result{};
    Desugarer d(out);
    return d.run(in);
}

}  // namespace x
}  // namespace mf
