// ===========================================================================
// x_print.cpp —— v1::Scene → `.mfscene` 文本
// ===========================================================================
//
// 表达式打印带优先级：只在需要时加括号，保证重新 parse 后还是同一棵树。
// 帧表 / 列表按可读格式展开；不保留注释（§11：--desugar 不保留注释）。
// ===========================================================================

#include "scene/x/x_print.hpp"

#include <cmath>
#include <cstdio>
#include <string>

namespace mf {
namespace x {
namespace {

int precedence(const v1::Expr& e) {
    switch (e.kind) {
        case v1::ExprKind::Binary:
            switch (e.binOp) {
                case v1::BinOp::Or: return 1;
                case v1::BinOp::And: return 2;
                case v1::BinOp::Lt:
                case v1::BinOp::Le:
                case v1::BinOp::Gt:
                case v1::BinOp::Ge:
                case v1::BinOp::Eq:
                case v1::BinOp::Ne: return 4;
                case v1::BinOp::Add:
                case v1::BinOp::Sub: return 5;
                case v1::BinOp::Mul:
                case v1::BinOp::Div:
                case v1::BinOp::Mod: return 6;
                case v1::BinOp::Pow: return 7;
            }
            return 4;
        case v1::ExprKind::Unary:
            return e.unOp == v1::UnOp::Not ? 3 : 8;
        case v1::ExprKind::Field: return 9;
        default: return 10;
    }
}

std::string escapeString(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 2);
    for (const char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else out.push_back(c);
    }
    return out;
}

std::string numberText(const v1::Expr& e) {
    if (!e.text.empty()) return e.text;
    if (std::isfinite(e.number) && std::floor(e.number) == e.number &&
        std::fabs(e.number) < 1.0e15) {
        return std::to_string(static_cast<long long>(e.number));
    }
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.17g", e.number);
    return buf;
}

const char* axisName(v1::FieldAxis a) {
    switch (a) {
        case v1::FieldAxis::X: return "x";
        case v1::FieldAxis::Y: return "y";
        case v1::FieldAxis::R: return "r";
        case v1::FieldAxis::G: return "g";
        case v1::FieldAxis::B: return "b";
        case v1::FieldAxis::A: return "a";
    }
    return "x";
}

std::string exprText(const v1::Expr& e, int parent);
std::string wrap(const std::string& text, int childPrec, int parentPrec) {
    if (childPrec < parentPrec) return "(" + text + ")";
    return text;
}

std::string exprText(const v1::Expr& e, int parent) {
    const int prec = precedence(e);
    std::string text;
    switch (e.kind) {
        case v1::ExprKind::Number: text = numberText(e); break;
        case v1::ExprKind::String: text = "\"" + escapeString(e.text) + "\""; break;
        case v1::ExprKind::Ident: text = e.text; break;
        case v1::ExprKind::Call: {
            text = e.text + "(";
            for (std::size_t i = 0; i < e.args.size(); ++i) {
                if (i > 0) text += ", ";
                text += exprText(*e.args[i], 0);
            }
            text += ")";
            break;
        }
        case v1::ExprKind::Vector: {
            text = "(";
            if (!e.args.empty()) text += exprText(*e.args[0], 0);
            if (e.args.size() > 1) {
                text += ", ";
                text += exprText(*e.args[1], 0);
            }
            text += ")";
            break;
        }
        case v1::ExprKind::Field:
            text = exprText(*e.a, 9) + "." + axisName(e.axis);
            break;
        case v1::ExprKind::Unary: {
            if (e.unOp == v1::UnOp::Not) {
                text = "not " + exprText(*e.a, 3);
            } else {
                const char* op = e.unOp == v1::UnOp::Neg ? "-" : "+";
                text = std::string(op) + exprText(*e.a, 8);
            }
            break;
        }
        case v1::ExprKind::Binary: {
            const char* op = v1::binOpSymbol(e.binOp);
            const bool rightAssoc = e.binOp == v1::BinOp::Pow;
            const int lp = rightAssoc ? prec + 1 : prec;
            const int rp = rightAssoc ? prec : prec + 1;
            text = exprText(*e.a, lp) + " " + op + " " + exprText(*e.b, rp);
            break;
        }
    }
    return wrap(text, prec, parent);
}

void appendIndent(std::string& out, int indent) { out.append(static_cast<std::size_t>(indent), ' '); }

void printValue(const v1::ValueSource& v, int indent, std::string& out);

void printKey(const v1::Key& k, int indent, std::string& out) {
    appendIndent(out, indent);
    out += "@";
    if (k.time->kind == v1::ExprKind::Number) {
        out += exprText(*k.time, 0);
    } else {
        out += "(";
        out += exprText(*k.time, 0);
        out += ")";
    }
    out += " ";
    out += exprText(*k.value, 0);
    if (k.over) {
        out += " over ";
        if (k.over->kind == v1::ExprKind::Number) {
            out += exprText(*k.over, 0);
        } else {
            out += "(";
            out += exprText(*k.over, 0);
            out += ")";
        }
    }
    if (k.easing != v1::Easing::None) {
        out += " ";
        out += v1::easingName(k.easing);
    }
    out += ";\n";
}

void printValue(const v1::ValueSource& v, int indent, std::string& out) {
    switch (v.kind) {
        case v1::ValueSource::Kind::Expr:
            if (v.expr) out += exprText(*v.expr, 0);
            break;
        case v1::ValueSource::Kind::Table:
            out += "{\n";
            for (const v1::Key& k : v.keys) printKey(k, indent + 2, out);
            appendIndent(out, indent);
            out += "}";
            break;
        case v1::ValueSource::Kind::List:
            out += "[";
            for (std::size_t i = 0; i < v.items.size(); ++i) {
                if (i > 0) out += ", ";
                out += exprText(*v.items[i], 0);
            }
            out += "]";
            break;
    }
}

void printNode(const v1::Node& n, int indent, std::string& out) {
    appendIndent(out, indent);
    out += n.type;
    if (!n.name.empty()) {
        out += " ";
        out += n.name;
    }
    out += " {\n";
    for (const v1::Attr& a : n.attrs) {
        appendIndent(out, indent + 2);
        out += ".";
        out += a.pathText();
        out += " = ";
        printValue(a.value, indent + 2, out);
        out += "\n";
    }
    for (const v1::NodePtr& child : n.children) {
        if (child) printNode(*child, indent + 2, out);
    }
    appendIndent(out, indent);
    out += "}\n";
}

}  // namespace

std::string printScene(const v1::Scene& scene) {
    std::string out;
    for (const v1::NodePtr& n : scene.nodes) {
        if (!n) continue;
        if (!out.empty()) out += "\n";
        printNode(*n, 0, out);
    }
    return out;
}

}  // namespace x
}  // namespace mf
