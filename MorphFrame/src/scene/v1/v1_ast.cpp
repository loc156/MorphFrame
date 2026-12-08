// ===========================================================================
// v1_ast.cpp —— 语法树上的几个小工具（没有语义，只有打印和统计）
// ===========================================================================

#include "scene/v1/v1_ast.hpp"

namespace mf {
namespace v1 {

const char* binOpSymbol(BinOp op) {
    switch (op) {
        case BinOp::Add: return "+";
        case BinOp::Sub: return "-";
        case BinOp::Mul: return "*";
        case BinOp::Div: return "/";
        case BinOp::Mod: return "%";
        case BinOp::Pow: return "^";
        case BinOp::Lt: return "<";
        case BinOp::Le: return "<=";
        case BinOp::Gt: return ">";
        case BinOp::Ge: return ">=";
        case BinOp::Eq: return "==";
        case BinOp::Ne: return "!=";
        case BinOp::And: return "and";
        case BinOp::Or: return "or";
    }
    return "?";
}

const char* unOpName(UnOp op) {
    switch (op) {
        case UnOp::Neg: return "-";
        case UnOp::Pos: return "+";
        case UnOp::Not: return "not";
    }
    return "?";
}

// §6：缓动是枚举值，就这四个名字。
bool easingFromName(std::string_view name, Easing& out) {
    if (name == "linear") {
        out = Easing::Linear;
        return true;
    }
    if (name == "easeIn") {
        out = Easing::EaseIn;
        return true;
    }
    if (name == "easeOut") {
        out = Easing::EaseOut;
        return true;
    }
    if (name == "easeInOut") {
        out = Easing::EaseInOut;
        return true;
    }
    return false;
}

const char* easingName(Easing e) {
    switch (e) {
        case Easing::None: return "";
        case Easing::Linear: return "linear";
        case Easing::EaseIn: return "easeIn";
        case Easing::EaseOut: return "easeOut";
        case Easing::EaseInOut: return "easeInOut";
    }
    return "?";
}

std::string Attr::pathText() const {
    std::string s;
    for (std::size_t i = 0; i < path.size(); ++i) {
        if (i > 0) s.push_back('.');
        s += path[i];
    }
    return s;
}

const Attr* Node::findAttr(std::string_view pathTextIn) const {
    for (const Attr& a : attrs) {
        if (a.pathText() == pathTextIn) return &a;
    }
    return nullptr;
}

// §4：匿名 global 的默认名。别的类型没有默认名 —— 匿名的 rect / group 就是没名字。
std::string_view nodeRefName(const Node& n) {
    if (!n.name.empty()) return n.name;
    if (n.type == "global") return "global";
    return std::string_view();
}

static const Node* findIn(const Node& n, std::string_view name) {
    if (nodeRefName(n) == name) return &n;
    for (const NodePtr& child : n.children) {
        if (child == nullptr) continue;
        if (const Node* hit = findIn(*child, name)) return hit;
    }
    return nullptr;
}

const Node* findNodeByName(const Node& root, std::string_view name) { return findIn(root, name); }

const Node* findNodeByName(const Scene& scene, std::string_view name) {
    for (const NodePtr& n : scene.nodes) {
        if (n == nullptr) continue;
        if (const Node* hit = findIn(*n, name)) return hit;
    }
    return nullptr;
}

namespace {

int countNodesIn(const Node& n) {
    int total = 1;
    for (const NodePtr& c : n.children) total += countNodesIn(*c);
    return total;
}

int countAttrsIn(const Node& n) {
    int total = static_cast<int>(n.attrs.size());
    for (const NodePtr& c : n.children) total += countAttrsIn(*c);
    return total;
}

int countTablesIn(const Node& n) {
    int total = 0;
    for (const Attr& a : n.attrs) {
        if (a.value.kind == ValueSource::Kind::Table) ++total;
    }
    for (const NodePtr& c : n.children) total += countTablesIn(*c);
    return total;
}

}  // namespace

int Scene::countNodes() const {
    int total = 0;
    for (const NodePtr& n : nodes) total += countNodesIn(*n);
    return total;
}

int Scene::countAttrs() const {
    int total = 0;
    for (const NodePtr& n : nodes) total += countAttrsIn(*n);
    return total;
}

int Scene::countTables() const {
    int total = 0;
    for (const NodePtr& n : nodes) total += countTablesIn(*n);
    return total;
}

}  // namespace v1
}  // namespace mf
