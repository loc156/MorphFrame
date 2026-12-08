// ===========================================================================
// scene_formula.cpp —— 公式源码 → 小语法树
// ===========================================================================
//
// 递归下降，不搞词法/语法两趟：公式短、形状固定，一趟扫完最省事。
// 位置按**码点**算（不是字节），这样中文下标报错时列号不会跳。
// ===========================================================================

#include "scene_formula.hpp"

#include <cstddef>

#include <cstdint>
#include <string>
#include <vector>

namespace mf {
namespace scene {
namespace {

// --- UTF-8 解码：公式里会出现 Δ / θ / → / ′ 这些，按码点处理最省心 ---
std::vector<std::uint32_t> toCodepoints(const std::string& s) {
    std::vector<std::uint32_t> out;
    out.reserve(s.size());
    std::size_t i = 0;
    while (i < s.size()) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        std::uint32_t cp = 0;
        int extra = 0;
        if (c < 0x80) {
            cp = c;
        } else if ((c & 0xE0) == 0xC0) {
            cp = c & 0x1Fu;
            extra = 1;
        } else if ((c & 0xF0) == 0xE0) {
            cp = c & 0x0Fu;
            extra = 2;
        } else if ((c & 0xF8) == 0xF0) {
            cp = c & 0x07u;
            extra = 3;
        } else {
            cp = 0xFFFD;
        }
        ++i;
        for (int k = 0; k < extra && i < s.size(); ++k, ++i) {
            cp = (cp << 6) | (static_cast<unsigned char>(s[i]) & 0x3Fu);
        }
        out.push_back(cp);
    }
    return out;
}

void appendUtf8(std::string& out, std::uint32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

bool isSpace(std::uint32_t c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
bool isDigit(std::uint32_t c) { return c >= '0' && c <= '9'; }
bool isLower(std::uint32_t c) { return c >= 'a' && c <= 'z'; }
bool isUpper(std::uint32_t c) { return c >= 'A' && c <= 'Z'; }
bool isLetter(std::uint32_t c) { return isLower(c) || isUpper(c) || c >= 0x80; }

// 这些名字按**正体**排（数学惯例：函数名不斜体），结构上只是普通文字。
bool isUprightFunction(const std::string& name) {
    static const char* const names[] = {"sin",  "cos",  "tan",  "cot",  "sec",   "csc",
                                       "log",  "ln",   "exp",  "lim",  "max",   "min",
                                       "abs",  "arcsin", "arccos", "arctan", "det"};
    for (const char* n : names) {
        if (name == n) return true;
    }
    return false;
}
// 会打断「文字段」的字符：结构符号 + 各种括号。
// 括号必须单独成原子 —— 否则 `[frac(1, 2)]` 会读成文字段 `[frac`，函数调用不见了，
// 公式里就直接印出 "frac(1, 2)" 四个字母（这个坑踩过）。
bool isStructural(std::uint32_t c) {
    return c == '{' || c == '}' || c == '(' || c == ')' || c == '[' || c == ']' || c == ',' ||
           c == '^' || c == '_';
}

class Parser {
public:
    explicit Parser(const std::vector<std::uint32_t>& cps) : cps_(cps) {}

    FormulaPtr parseTop(std::string& error) {
        FormulaPtr row = parseRow(error);
        if (!row) return nullptr;
        if (pos_ < cps_.size()) {
            // 只剩 `}` 会走到这里
            fail(error, "这里多了一个 `" + glyph() + "`");
            return nullptr;
        }
        return row;
    }

private:
    const std::vector<std::uint32_t>& cps_;
    std::size_t pos_ = 0;

    std::string glyph() const {
        std::string s;
        if (pos_ < cps_.size()) appendUtf8(s, cps_[pos_]);
        return s;
    }

    void fail(std::string& error, const std::string& what) const {
        error = "公式第 " + std::to_string(pos_ + 1) + " 个字符：" + what;
    }

    void skipSpaces() {
        while (pos_ < cps_.size() && isSpace(cps_[pos_])) ++pos_;
    }

    // 读一段连续文字：直到结构符号、空格或**非 ASCII** 为止。
    // 非 ASCII（′ Δ θ 中文……）单独成原子：这样 `f′` 是「f + ′」，f 才能排斜体；
    // `Δy` 是「Δ + y」，y 也是变量。
    std::string readRun() {
        std::string s;
        while (pos_ < cps_.size() && cps_[pos_] < 0x80 && !isSpace(cps_[pos_]) &&
               !isStructural(cps_[pos_])) {
            appendUtf8(s, cps_[pos_]);
            ++pos_;
        }
        return s;
    }

    FormulaPtr makeRow(std::vector<FormulaPtr> kids) {
        if (kids.size() == 1) return kids[0];
        auto n = std::make_shared<FormulaNode>();
        n->kind = FKind::Row;
        n->kids = std::move(kids);
        return n;
    }

    // row := item*；在函数参数里遇到**同一层**的 `,` / `)` 就停（交给调用方）。
    // 显式括号要数层数：`frac(f(2 + h) - f(2), h)` 里第一个 `)` 属于 f(...)，
    // 不是 frac 的结束。
    FormulaPtr parseRow(std::string& error, bool inCall = false) {
        std::vector<FormulaPtr> items;
        int depth = 0;
        for (;;) {
            skipSpaces();
            if (pos_ >= cps_.size()) break;
            const std::uint32_t c = cps_[pos_];
            if (c == '}') break;
            if (inCall && depth == 0 && (c == ',' || c == ')')) break;
            if (c == '(') ++depth;
            else if (c == ')') --depth;
            FormulaPtr item = parseItem(error);
            if (!item) return nullptr;
            // 上标 / 下标紧跟在后面就挂上去。**上下都有的挂成 Limits**（竖着叠），
            // 只有一边的还是 Script（贴着小角标）—— `x^2` 和 `∫_0^∞` 用的是同一条语法。
            //
            // 顺手在这里记「后面有空格」：这个循环本来就会 skipSpaces()，
            // 如果在循环外面再判一次「刚才是空格吗」，永远是 false（踩过，白查半小时）。
            FormulaPtr sub;
            FormulaPtr sup;
            bool spaced = false;
            for (;;) {
                const std::size_t beforeSpaces = pos_;
                skipSpaces();
                if (pos_ > beforeSpaces) spaced = true;
                if (pos_ >= cps_.size()) break;
                const std::uint32_t sc = cps_[pos_];
                if (sc != '^' && sc != '_') break;
                const bool isSup = (sc == '^');
                const std::size_t at = pos_;
                ++pos_;
                FormulaPtr operand = parseScriptOperand(error);
                if (!operand) {
                    pos_ = at;
                    return nullptr;
                }
                if (isSup) {
                    sup = operand;
                } else {
                    sub = operand;
                }
            }
            if (sub && sup) {
                auto n = std::make_shared<FormulaNode>();
                n->kind = FKind::Limits;
                n->kids.push_back(item);
                n->kids.push_back(sub);
                n->kids.push_back(sup);
                item = n;
            } else if (sub || sup) {
                auto n = std::make_shared<FormulaNode>();
                n->kind = FKind::Script;
                n->sup = (sup != nullptr);
                n->kids.push_back(item);
                n->kids.push_back(sub != nullptr ? sub : sup);
                item = n;
            }
            item->spaceAfter = spaced;
            items.push_back(item);
        }
        return makeRow(std::move(items));
    }

    // 上标/下标的操作数：分组、一串数字、或单个字符
    FormulaPtr parseScriptOperand(std::string& error) {
        skipSpaces();
        if (pos_ >= cps_.size()) {
            fail(error, "`^` / `_` 后面缺内容（可以写 `x^2` 或 `x^{n+1}`）");
            return nullptr;
        }
        const std::uint32_t c = cps_[pos_];
        if (c == '{') {
            ++pos_;
            FormulaPtr inner = parseRow(error);
            if (!inner) return nullptr;
            if (pos_ >= cps_.size() || cps_[pos_] != '}') {
                fail(error, "`{` 没有配上 `}`");
                return nullptr;
            }
            ++pos_;
            return inner;
        }
        // 数字串
        if (isDigit(c)) {
            std::string s;
            while (pos_ < cps_.size() && isDigit(cps_[pos_])) {
                appendUtf8(s, cps_[pos_]);
                ++pos_;
            }
            auto n = std::make_shared<FormulaNode>();
            n->kind = FKind::Text;
            n->text = s;
            return n;
        }
        // 单个字母 / 符号
        if (isStructural(c)) {
            fail(error, "`^` / `_` 后面要跟一个字母、数字或 `{...}`");
            return nullptr;
        }
        std::string s;
        appendUtf8(s, c);
        ++pos_;
        auto n = std::make_shared<FormulaNode>();
        n->kind = FKind::Text;
        n->text = s;
        return n;
    }

    // item := 分组 | 函数调用 | 文字段
    FormulaPtr parseItem(std::string& error) {
        const std::uint32_t c = cps_[pos_];
        if (c == '{') {
            ++pos_;
            FormulaPtr inner = parseRow(error);
            if (!inner) return nullptr;
            if (pos_ >= cps_.size() || cps_[pos_] != '}') {
                fail(error, "`{` 没有配上 `}`");
                return nullptr;
            }
            ++pos_;
            return inner;
        }
        if (c == '}') {
            fail(error, "这里多了一个 `}`");
            return nullptr;
        }
        // 括号：一律单独成原子（大小不跟着内容变，v1 先这样）。
        // `(` `)` `[` `]` 走同一条 —— 少一个特例，就少一处「忘了处理」。
        if (c == '(' || c == ')' || c == '[' || c == ']') {
            ++pos_;
            auto n = std::make_shared<FormulaNode>();
            n->kind = FKind::Text;
            appendUtf8(n->text, c);
            return n;
        }
        if (c == ',') {
            ++pos_;
            auto n = std::make_shared<FormulaNode>();
            n->kind = FKind::Text;
            n->text = ",";
            return n;
        }
        // `->` 写作「趋于」的箭头（和场景语言里关键帧的箭头同一个符号，好记）
        if (c == '-' && pos_ + 1 < cps_.size() && cps_[pos_ + 1] == '>') {
            pos_ += 2;
            auto n = std::make_shared<FormulaNode>();
            n->kind = FKind::Text;
            n->text = "→";
            return n;
        }
        // 小写字母串后面紧跟 `(` → 可能是函数调用。
        // 单字母（`f(x)` 的 f）不算：数学里 f 就是变量名，括号照常显示。
        if (isLower(c)) {
            const std::size_t save = pos_;
            std::string name;
            while (pos_ < cps_.size() && isLower(cps_[pos_])) {
                appendUtf8(name, cps_[pos_]);
                ++pos_;
            }
            if (name.size() >= 2 && pos_ < cps_.size() && cps_[pos_] == '(') {
                if (name == "frac" || name == "sqrt") {
                    ++pos_;  // 吃掉 `(`
                    return parseCall(name, error);
                }
                if (isUprightFunction(name)) {
                    // sin / cos / lim 这类：正体排，括号交给后面的 item 正常处理
                    pos_ = save + static_cast<std::size_t>(name.size());
                    auto n = std::make_shared<FormulaNode>();
                    n->kind = FKind::Text;
                    n->text = name;
                    return n;
                }
                pos_ = save + static_cast<std::size_t>(name.size());
                error = "公式里没有 `" + name + "` 这个排版命令（现有：frac / sqrt；上标 `^`、下标 `_`）";
                return nullptr;
            }
            pos_ = save;
        }
        // 其余：一段文字（含单个非 ASCII 字符）
        if (c >= 0x80) {
            ++pos_;
            auto n = std::make_shared<FormulaNode>();
            n->kind = FKind::Text;
            appendUtf8(n->text, c);
            return n;
        }
        const std::string run = readRun();
        if (run.empty()) {
            fail(error, "这里不认识 `" + glyph() + "`");
            return nullptr;
        }
        auto n = std::make_shared<FormulaNode>();
        n->kind = FKind::Text;
        n->text = run;
        return n;
    }

    // 已经吃掉了 `(`，参数用逗号分隔，`)` 结束
    FormulaPtr parseCall(const std::string& name, std::string& error) {
        std::vector<FormulaPtr> args;
        skipSpaces();
        if (pos_ < cps_.size() && cps_[pos_] == ')') {
            ++pos_;
        } else {
            for (;;) {
                FormulaPtr arg = parseRow(error, true);  // 参数里遇到 `,` / `)` 就停
                if (!arg) return nullptr;
                args.push_back(arg);
                skipSpaces();
                if (pos_ >= cps_.size()) {
                    fail(error, "`" + name + "(` 没有配上 `)`");
                    return nullptr;
                }
                if (cps_[pos_] == ',') {
                    ++pos_;
                    continue;
                }
                if (cps_[pos_] == ')') {
                    ++pos_;
                    break;
                }
                fail(error, "`" + name + "(...)` 里这个位置只能写 `,` 或 `)`");
                return nullptr;
            }
        }

        if (name == "frac") {
            if (args.size() != 2) {
                error = "`frac` 要两个参数：`frac(分子, 分母)`";
                return nullptr;
            }
            auto n = std::make_shared<FormulaNode>();
            n->kind = FKind::Frac;
            n->kids = {args[0], args[1]};
            return n;
        }
        if (name == "sqrt") {
            if (args.size() != 1) {
                error = "`sqrt` 要一个参数：`sqrt(x)`";
                return nullptr;
            }
            auto n = std::make_shared<FormulaNode>();
            n->kind = FKind::Sqrt;
            n->kids = {args[0]};
            return n;
        }
        error = "公式里没有 `" + name + "` 这个排版命令（现有：frac / sqrt；上标用 `^`，下标用 `_`）";
        return nullptr;
    }
};

}  // namespace

// 一个 `math` 节点可以有**多行**（源码里换行）：一行一条公式，行高各自算，
// 因此「上一行的分母压着下一行」这种重叠在结构上就不可能出现。
// 行首的空格算**缩进**（公式里空格本来不显示，这里给它一个用处）。
bool parseFormula(const std::string& src, FormulaPtr& out, std::string& error) {
    out.reset();
    const std::vector<std::uint32_t> cps = toCodepoints(src);

    // 先按换行切（必须在 Parser 之前切：词法里换行算空格，会被吃掉）
    std::vector<std::vector<std::uint32_t>> rows(1);
    for (std::uint32_t c : cps) {
        if (c == '\n') {
            rows.emplace_back();
        } else {
            rows.back().push_back(c);
        }
    }
    while (rows.size() > 1 && rows.back().empty()) rows.pop_back();  // 末尾空行不算一行

    std::vector<FormulaPtr> lines;
    std::vector<float> indents;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        std::size_t lead = 0;
        while (lead < rows[i].size() && rows[i][lead] == ' ') ++lead;
        // 一个空格 = 一个词距（和 gapBetween 里的口径一致），缩进就靠它
        indents.push_back(0.25f * static_cast<float>(lead));
        std::vector<std::uint32_t> body(rows[i].begin() + static_cast<std::ptrdiff_t>(lead),
                                        rows[i].end());
        Parser parser(body);
        std::string lineError;
        FormulaPtr node = parser.parseTop(lineError);
        if (!node) {
            error = rows.size() > 1 ? ("公式第 " + std::to_string(i + 1) + " 行：" + lineError)
                                    : lineError;
            return false;
        }
        lines.push_back(node);
    }

    if (lines.empty()) {
        error = "公式是空的";
        return false;
    }
    if (lines.size() == 1) {
        out = lines.front();
        return true;
    }
    auto n = std::make_shared<FormulaNode>();
    n->kind = FKind::Lines;
    n->kids = std::move(lines);
    n->indents = std::move(indents);
    out = n;
    return true;
}

}  // namespace scene
}  // namespace mf
