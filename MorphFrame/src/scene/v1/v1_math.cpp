#include "scene/v1/v1_math.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "scene/v1/v1_scene.hpp"  // TextMetrics

namespace mf {
namespace v1 {
namespace math {
namespace {

// ---------------------------------------------------------------------------
// 公式语法树
// ---------------------------------------------------------------------------
struct Node {
    enum class Kind : unsigned char { Row, Text, Frac, Sqrt, Script, BigOp };
    Kind kind = Kind::Row;
    std::string text;
    bool italic = false;
    bool integral = false;  // BigOp：∫ 的上下限放右边；∑/∏ 放上下
    std::vector<std::unique_ptr<Node>> kids;
};

using NodePtr = std::unique_ptr<Node>;

NodePtr makeNode(Node::Kind kind) {
    auto n = std::make_unique<Node>();
    n->kind = kind;
    return n;
}

bool isAsciiLetter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
bool isAsciiDigit(char c) {
    return c >= '0' && c <= '9';
}

std::size_t cpLength(unsigned char c) {
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}

bool isOperator(std::string_view s) {
    return s == "+" || s == "-" || s == "=" || s == "<" || s == ">" || s == "≤" ||
           s == "≥" || s == "≠" || s == "×" || s == "·" || s == "±" || s == "∓" ||
           s == "→" || s == "≈";
}

bool isFunctionName(std::string_view s) {
    return s == "sin" || s == "cos" || s == "tan" || s == "cot" || s == "sec" ||
           s == "csc" || s == "ln" || s == "log" || s == "exp" || s == "arcsin" ||
           s == "arccos" || s == "arctan" || s == "sinh" || s == "cosh" ||
           s == "tanh" || s == "lim" || s == "max" || s == "min" || s == "det";
}

std::string greekName(std::string_view name) {
    if (name == "alpha") return "α";
    if (name == "beta") return "β";
    if (name == "gamma") return "γ";
    if (name == "delta") return "δ";
    if (name == "epsilon") return "ε";
    if (name == "zeta") return "ζ";
    if (name == "eta") return "η";
    if (name == "theta") return "θ";
    if (name == "iota") return "ι";
    if (name == "kappa") return "κ";
    if (name == "lambda") return "λ";
    if (name == "mu") return "μ";
    if (name == "nu") return "ν";
    if (name == "xi") return "ξ";
    if (name == "pi") return "π";
    if (name == "rho") return "ρ";
    if (name == "sigma") return "σ";
    if (name == "tau") return "τ";
    if (name == "phi") return "φ";
    if (name == "chi") return "χ";
    if (name == "psi") return "ψ";
    if (name == "omega") return "ω";
    if (name == "Gamma") return "Γ";
    if (name == "Delta") return "Δ";
    if (name == "Theta") return "Θ";
    if (name == "Lambda") return "Λ";
    if (name == "Xi") return "Ξ";
    if (name == "Pi") return "Π";
    if (name == "Sigma") return "Σ";
    if (name == "Phi") return "Φ";
    if (name == "Psi") return "Ψ";
    if (name == "Omega") return "Ω";
    return {};
}

// 单字母变量用斜体；函数名、数字、多字母都正体。
bool italicFor(std::string_view s) {
    if (s.size() == 1) return isAsciiLetter(s[0]);
    // 单个希腊字母（UTF-8 两字节）
    if (s.size() == 2 && (static_cast<unsigned char>(s[0]) & 0xE0) == 0xC0) return true;
    return false;
}

class Parser {
public:
    Parser(std::string_view source, std::string& error) : s_(source), error_(error) {}

    NodePtr parse() {
        NodePtr row = parseRow('\0');
        skipSpace();
        if (!error_.empty()) return nullptr;
        if (!eof()) {
            error_ = "公式里有多余的 " + peekText();
            return nullptr;
        }
        return row;
    }

private:
    std::string_view s_;
    std::size_t i_ = 0;
    std::string& error_;

    bool eof() const { return i_ >= s_.size(); }
    char peek() const { return eof() ? '\0' : s_[i_]; }

    std::string peekText() const {
        if (eof()) return {};
        return std::string(s_.substr(i_, cpLength(static_cast<unsigned char>(s_[i_]))));
    }

    void skipSpace() {
        while (!eof() && (s_[i_] == ' ' || s_[i_] == '\t' || s_[i_] == '\r' || s_[i_] == '\n')) ++i_;
    }

    bool accept(char c) {
        skipSpace();
        if (eof() || s_[i_] != c) return false;
        ++i_;
        return true;
    }

    void skipCp() {
        if (eof()) return;
        i_ += cpLength(static_cast<unsigned char>(s_[i_]));
    }

    NodePtr text(std::string value, bool italic) {
        if (value.empty()) return nullptr;
        NodePtr n = makeNode(Node::Kind::Text);
        n->text = std::move(value);
        n->italic = italic;
        return n;
    }

    NodePtr parseRow(char end) {
        NodePtr row = makeNode(Node::Kind::Row);
        for (;;) {
            skipSpace();
            if (eof()) {
                if (end != '\0') error_ = "公式括号没有闭合";
                return row;
            }
            if (end != '\0' && s_[i_] == end) {
                ++i_;
                return row;
            }
            if (end == '\0' && (s_[i_] == ')' || s_[i_] == ']' || s_[i_] == '}')) {
                error_ = "公式里多了右括号 " + peekText();
                return nullptr;
            }
            NodePtr atom = parseAtom();
            if (!atom) return nullptr;
            atom = parseScripts(std::move(atom));
            if (!atom) return nullptr;
            row->kids.push_back(std::move(atom));
        }
    }

    NodePtr parseScripts(NodePtr base) {
        NodePtr sup;
        NodePtr sub;
        for (;;) {
            skipSpace();
            if (eof() || (s_[i_] != '^' && s_[i_] != '_')) break;
            const bool isSup = s_[i_] == '^';
            ++i_;
            NodePtr arg = parseScriptArg();
            if (!arg) return nullptr;
            if (isSup) {
                if (sup) {
                    error_ = "同一个原子有两个上标";
                    return nullptr;
                }
                sup = std::move(arg);
            } else {
                if (sub) {
                    error_ = "同一个原子有两个下标";
                    return nullptr;
                }
                sub = std::move(arg);
            }
        }
        if (!sup && !sub) return base;
        if (base->kind == Node::Kind::BigOp) {
            // 巨算符的上下限直接挂在 BigOp 上：∑/∏ 排上下，∫ 排右边。
            base->kids.push_back(std::move(sup));
            base->kids.push_back(std::move(sub));
            return base;
        }
        NodePtr script = makeNode(Node::Kind::Script);
        script->kids.push_back(std::move(base));
        script->kids.push_back(std::move(sup));
        script->kids.push_back(std::move(sub));
        return script;
    }

    NodePtr parseScriptArg() {
        skipSpace();
        if (eof()) {
            error_ = "上下标后面没有内容";
            return nullptr;
        }
        if (s_[i_] == '{') {
            ++i_;
            NodePtr row = parseRow('}');
            if (!row) return nullptr;
            return row;
        }
        NodePtr atom = parseAtom();
        if (!atom) return nullptr;
        return atom;
    }

    NodePtr parseAtom() {
        skipSpace();
        if (eof()) {
            error_ = "公式缺内容";
            return nullptr;
        }
        if (s_[i_] == '{') {
            ++i_;
            NodePtr row = parseRow('}');
            if (!row) return nullptr;
            return row;
        }
        if (s_[i_] == '\\') return parseCommand();
        if (isAsciiLetter(s_[i_])) {
            const std::size_t begin = i_;
            while (!eof() && isAsciiLetter(s_[i_])) ++i_;
            std::string word(s_.substr(begin, i_ - begin));
            skipSpace();
            if ((word == "frac" || word == "sqrt") && !eof() &&
                (s_[i_] == '(' || s_[i_] == '{')) {
                return parseFunctionWord(word);
            }
            if (word == "frac" || word == "sqrt") {
                // 没有参数：当普通文本，避免路径上悄悄吞掉。
                return text(word, false);
            }
            return text(std::move(word), italicFor(word));
        }
        if (isAsciiDigit(s_[i_])) {
            const std::size_t begin = i_;
            while (!eof() && (isAsciiDigit(s_[i_]) || s_[i_] == '.')) ++i_;
            return text(std::string(s_.substr(begin, i_ - begin)), false);
        }
        if (peekText() == "∫" || peekText() == "∑" || peekText() == "∏") {
            NodePtr op = makeNode(Node::Kind::BigOp);
            op->text = peekText();
            op->integral = (op->text == "∫");
            skipCp();
            return op;
        }
        if (peekText() == "√") {
            skipCp();
            NodePtr content = parseScriptArg();
            if (!content) return nullptr;
            NodePtr root = makeNode(Node::Kind::Sqrt);
            root->kids.push_back(std::move(content));
            return root;
        }
        if (s_[i_] == '^' || s_[i_] == '_') {
            error_ = "上下标前面缺原子";
            return nullptr;
        }
        const std::string cp = peekText();
        skipCp();
        return text(cp, false);
    }

    NodePtr parseFunctionWord(const std::string& word) {
        if (word == "frac") {
            NodePtr num;
            NodePtr den;
            if (s_[i_] == '{') {
                ++i_;
                num = parseRow('}');
                if (!num) return nullptr;
                if (!accept('{')) {
                    error_ = "frac 后面要跟第二个 {…}";
                    return nullptr;
                }
                den = parseRow('}');
                if (!den) return nullptr;
            } else {
                ++i_;  // '('
                num = parseRowUntilComma();
                if (!num) return nullptr;
                if (!accept(',')) {
                    error_ = "frac(…) 里要用逗号分开分子和分母";
                    return nullptr;
                }
                den = parseRow(')');
                if (!den) return nullptr;
            }
            NodePtr frac = makeNode(Node::Kind::Frac);
            frac->kids.push_back(std::move(num));
            frac->kids.push_back(std::move(den));
            return frac;
        }
        if (word == "sqrt") {
            NodePtr content;
            if (s_[i_] == '{') {
                ++i_;
                content = parseRow('}');
            } else {
                ++i_;
                content = parseRow(')');
            }
            if (!content) return nullptr;
            NodePtr root = makeNode(Node::Kind::Sqrt);
            root->kids.push_back(std::move(content));
            return root;
        }
        return text(word, false);
    }

    NodePtr parseRowUntilComma() {
        NodePtr row = makeNode(Node::Kind::Row);
        int depth = 0;
        for (;;) {
            skipSpace();
            if (eof()) {
                error_ = "frac(…) 没有闭合";
                return nullptr;
            }
            if (s_[i_] == ',' && depth == 0) return row;
            if (s_[i_] == ')' && depth == 0) return row;
            if (s_[i_] == '(') {
                ++depth;
                ++i_;
                NodePtr open = text("(", false);
                row->kids.push_back(std::move(open));
                continue;
            }
            if (s_[i_] == ')') {
                --depth;
                ++i_;
                NodePtr close = text(")", false);
                row->kids.push_back(std::move(close));
                continue;
            }
            NodePtr atom = parseAtom();
            if (!atom) return nullptr;
            atom = parseScripts(std::move(atom));
            if (!atom) return nullptr;
            row->kids.push_back(std::move(atom));
        }
    }

    NodePtr parseCommand() {
        ++i_;  // '\'
        const std::size_t begin = i_;
        while (!eof() && isAsciiLetter(s_[i_])) ++i_;
        const std::string name(s_.substr(begin, i_ - begin));
        if (name.empty()) {
            error_ = "反斜杠后面要跟命令名";
            return nullptr;
        }
        if (name == "frac" || name == "sqrt") {
            skipSpace();
            if (!eof() && (s_[i_] == '(' || s_[i_] == '{')) return parseFunctionWord(name);
            return text(name, false);
        }
        if (name == "sum" || name == "int" || name == "prod") {
            NodePtr op = makeNode(Node::Kind::BigOp);
            op->text = (name == "sum") ? "∑" : (name == "int" ? "∫" : "∏");
            op->integral = (name == "int");
            return op;
        }
        if (name == "left" || name == "right") {
            skipSpace();
            if (eof()) {
                error_ = "\\" + name + " 后面缺分隔符";
                return nullptr;
            }
            const std::string delim = peekText();
            skipCp();
            return text(delim, false);
        }
        if (name == "cdot") return text("·", false);
        if (name == "times") return text("×", false);
        if (name == "le") return text("≤", false);
        if (name == "ge") return text("≥", false);
        if (name == "neq") return text("≠", false);
        if (name == "pm") return text("±", false);
        if (name == "mp") return text("∓", false);
        if (name == "to" || name == "rightarrow") return text("→", false);
        if (name == "infty") return text("∞", false);
        if (const std::string g = greekName(name); !g.empty()) return text(g, true);
        return text(name, false);
    }
};

// ---------------------------------------------------------------------------
// 排版
// ---------------------------------------------------------------------------
struct LBox {
    float w = 0.0f;
    float asc = 0.0f;
    float desc = 0.0f;
    std::vector<Run> runs;
    std::vector<Rule> rules;
    std::vector<Segment> segments;
};

void shift(LBox& box, float dx, float dy) {
    for (Run& r : box.runs) {
        r.x += dx;
        r.baseline += dy;
    }
    for (Rule& r : box.rules) {
        r.x += dx;
        r.y += dy;
    }
    for (Segment& s : box.segments) {
        s.x1 += dx;
        s.y1 += dy;
        s.x2 += dx;
        s.y2 += dy;
    }
}

void append(LBox& dst, LBox&& src) {
    for (Run& r : src.runs) dst.runs.push_back(std::move(r));
    for (Rule& r : src.rules) dst.rules.push_back(std::move(r));
    for (Segment& s : src.segments) dst.segments.push_back(std::move(s));
}

bool metricWidth(const Options& opt, const std::string& text, float size, float& out,
                 std::string& error) {
    if (opt.metrics == nullptr) {
        error = "math 需要文字度量（TextMetrics）";
        return false;
    }
    out = opt.metrics->width(text, size, opt.family);
    return true;
}

bool layoutNode(const Node& node, float size, const Options& opt, LBox& out, std::string& error);

bool layoutRow(const Node& node, float size, const Options& opt, LBox& out, std::string& error) {
    std::string prev;
    bool prevBig = false;
    float cursor = 0.0f;
    for (std::size_t i = 0; i < node.kids.size(); ++i) {
        const Node* child = node.kids[i].get();
        if (child == nullptr) continue;
        LBox box;
        if (!layoutNode(*child, size, opt, box, error)) return false;
        const std::string* cur = (child->kind == Node::Kind::Text) ? &child->text : nullptr;
        const bool curBig = (child->kind == Node::Kind::BigOp);
        if (i > 0) {
            bool space = false;
            if (cur != nullptr && isOperator(*cur)) space = true;
            if (cur != nullptr && *cur == ",") space = false;
            if (!prev.empty() && isOperator(prev)) space = true;
            if (curBig || prevBig) space = true;
            if (space) cursor += size * 0.14f;
        }
        shift(box, cursor, 0.0f);
        out.asc = std::max(out.asc, box.asc);
        out.desc = std::max(out.desc, box.desc);
        out.w += box.w;
        cursor += box.w;
        append(out, std::move(box));
        if (cur != nullptr) {
            prev = *cur;
        } else {
            prev.clear();
        }
        prevBig = curBig;
    }
    return true;
}

bool layoutNode(const Node& node, float size, const Options& opt, LBox& out, std::string& error) {
    switch (node.kind) {
        case Node::Kind::Row:
            return layoutRow(node, size, opt, out, error);

        case Node::Kind::Text: {
            if (node.text.empty()) return true;
            out.w = 0.0f;
            if (!metricWidth(opt, node.text, size, out.w, error)) return false;
            out.asc = size * 0.78f;
            out.desc = size * 0.22f;
            Run r;
            r.text = node.text;
            r.x = 0.0f;
            r.baseline = 0.0f;
            r.size = size;
            r.italic = node.italic;
            out.runs.push_back(std::move(r));
            return true;
        }

        case Node::Kind::Frac: {
            if (node.kids.size() != 2) {
                error = "内部错误：分数缺少分子或分母";
                return false;
            }
            const float childSize = size * 0.82f;
            LBox num;
            LBox den;
            if (!layoutNode(*node.kids[0], childSize, opt, num, error) ||
                !layoutNode(*node.kids[1], childSize, opt, den, error))
                return false;
            const float axis = -size * 0.28f;
            const float gap = size * 0.10f;
            const float pad = size * 0.10f;
            const float width = std::max(num.w, den.w) + pad * 2.0f;
            const float numBaseline = axis - gap - num.desc;
            const float denBaseline = axis + gap + den.asc;
            shift(num, (width - num.w) * 0.5f, numBaseline);
            shift(den, (width - den.w) * 0.5f, denBaseline);
            out.w = width;
            out.asc = std::max(-numBaseline + num.asc, -axis + size * 0.08f);
            out.desc = std::max(denBaseline + den.desc, -axis + size * 0.08f);
            Rule bar;
            bar.x = 0.0f;
            bar.y = axis - std::max(1.0f, size * 0.035f) * 0.5f;
            bar.w = width;
            bar.h = std::max(1.0f, size * 0.035f);
            out.rules.push_back(bar);
            append(out, std::move(num));
            append(out, std::move(den));
            return true;
        }

        case Node::Kind::Sqrt: {
            if (node.kids.size() != 1) {
                error = "内部错误：根号缺内容";
                return false;
            }
            LBox content;
            if (!layoutNode(*node.kids[0], size, opt, content, error)) return false;
            const float radicalW = std::max(size * 0.52f, content.asc * 0.42f);
            const float pad = size * 0.05f;
            shift(content, radicalW + pad, 0.0f);
            out.w = radicalW + pad + content.w;
            const float barY = -std::max(content.asc + size * 0.06f, size * 0.52f);
            out.asc = -barY;
            out.desc = content.desc + size * 0.02f;
            Segment s1;
            s1.x1 = 0.0f;
            s1.y1 = content.asc * 0.38f;
            s1.x2 = radicalW * 0.30f;
            s1.y2 = content.asc * 0.78f;
            Segment s2;
            s2.x1 = s1.x2;
            s2.y1 = s1.y2;
            s2.x2 = radicalW * 0.72f;
            s2.y2 = barY;
            Segment bar;
            bar.x1 = s2.x2;
            bar.y1 = barY;
            bar.x2 = out.w;
            bar.y2 = barY;
            out.segments.push_back(s1);
            out.segments.push_back(s2);
            out.segments.push_back(bar);
            append(out, std::move(content));
            return true;
        }

        case Node::Kind::Script: {
            if (node.kids.empty() || !node.kids[0]) {
                error = "内部错误：上下标缺底";
                return false;
            }
            LBox base;
            if (!layoutNode(*node.kids[0], size, opt, base, error)) return false;
            LBox sup;
            LBox sub;
            const float scriptSize = size * 0.68f;
            if (node.kids.size() > 1 && node.kids[1] &&
                !layoutNode(*node.kids[1], scriptSize, opt, sup, error))
                return false;
            if (node.kids.size() > 2 && node.kids[2] &&
                !layoutNode(*node.kids[2], scriptSize, opt, sub, error))
                return false;
            const float scriptX = base.w + size * 0.02f;
            const float supBaseline = -base.asc * 0.50f;
            const float subBaseline = base.desc * 0.50f;
            shift(sup, scriptX, supBaseline);
            shift(sub, scriptX, subBaseline);
            out.w = base.w + std::max(sup.w, sub.w);
            out.asc = std::max(base.asc, -supBaseline + sup.asc);
            out.desc = std::max(base.desc, subBaseline + sub.desc);
            append(out, std::move(base));
            append(out, std::move(sup));
            append(out, std::move(sub));
            return true;
        }

        case Node::Kind::BigOp: {
            const float glyphSize = size * 1.35f;
            LBox glyph;
            glyph.w = 0.0f;
            if (!metricWidth(opt, node.text, glyphSize, glyph.w, error)) return false;
            glyph.asc = glyphSize * 0.78f;
            glyph.desc = glyphSize * 0.22f;
            Run gr;
            gr.text = node.text;
            gr.x = 0.0f;
            gr.baseline = 0.0f;
            gr.size = glyphSize;
            glyph.runs.push_back(std::move(gr));

            LBox sup;
            LBox sub;
            const float scriptSize = size * 0.66f;
            if (node.kids.size() > 0 && node.kids[0] &&
                !layoutNode(*node.kids[0], scriptSize, opt, sup, error))
                return false;
            if (node.kids.size() > 1 && node.kids[1] &&
                !layoutNode(*node.kids[1], scriptSize, opt, sub, error))
                return false;

            if (node.integral) {
                const float x = glyph.w + size * 0.03f;
                const float supBase = -glyph.asc * 0.45f;
                const float subBase = glyph.desc * 0.45f;
                shift(sup, x, supBase);
                shift(sub, x, subBase);
                out.w = glyph.w + std::max(sup.w, sub.w) + size * 0.03f;
                out.asc = std::max(glyph.asc, -supBase + sup.asc);
                out.desc = std::max(glyph.desc, subBase + sub.desc);
                append(out, std::move(glyph));
                append(out, std::move(sup));
                append(out, std::move(sub));
            } else {
                const float width = std::max(glyph.w, std::max(sup.w, sub.w));
                shift(glyph, (width - glyph.w) * 0.5f, 0.0f);
                const float supBase = -glyph.asc - size * 0.08f - sup.desc;
                const float subBase = glyph.desc + size * 0.08f + sub.asc;
                shift(sup, (width - sup.w) * 0.5f, supBase);
                shift(sub, (width - sub.w) * 0.5f, subBase);
                out.w = width;
                out.asc = std::max(-supBase + sup.asc, glyph.asc);
                out.desc = std::max(subBase + sub.desc, glyph.desc);
                append(out, std::move(sup));
                append(out, std::move(glyph));
                append(out, std::move(sub));
            }
            return true;
        }
    }
    error = "内部错误：未知公式节点";
    return false;
}

}  // namespace

bool validateFormula(std::string_view formula, std::string& error) {
    error.clear();
    if (formula.empty()) {
        error = "formula 是空字符串";
        return false;
    }
    Parser parser(formula, error);
    NodePtr root = parser.parse();
    return root != nullptr;
}

bool layoutFormula(std::string_view formula, const Options& options, Layout& out,
                   std::string& error) {
    out = Layout{};
    error.clear();
    if (formula.empty()) {
        error = "formula 是空字符串";
        return false;
    }
    if (!(options.fontSize > 0.0f)) {
        error = "math 的 type.fontSize 要大于 0";
        return false;
    }
    Parser parser(formula, error);
    NodePtr root = parser.parse();
    if (!root) return false;
    LBox box;
    if (!layoutNode(*root, options.fontSize, options, box, error)) return false;
    if (box.w <= 0.0f) {
        error = "公式排版宽度为 0";
        return false;
    }
    out.width = box.w;
    out.ascent = box.asc;
    out.descent = box.desc;
    out.runs = std::move(box.runs);
    out.rules = std::move(box.rules);
    out.segments = std::move(box.segments);
    return true;
}

}  // namespace math
}  // namespace v1
}  // namespace mf
