// ===========================================================================
// v1_eval.cpp —— §7 的求值实现
// ===========================================================================
//
// 一处实现决定要说清楚：**四个缓动的曲线**。§6 只给了名字（linear / easeIn /
// easeOut / easeInOut），没给公式。这里用最常用的二次曲线：
//   linear    u
//   easeIn    u²
//   easeOut   1-(1-u)²
//   easeInOut u<0.5 ? 2u² : 1-2(1-u)²
// 选它的理由：单调、端点精确（0→0、1→1）、不需要参数、和"缓动"这个词的常识一致。
// 哪天真要换成三次或贝塞尔，动这一个函数就够。
// ===========================================================================

#include "scene/v1/v1_eval.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

namespace mf {
namespace v1 {
namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

bool isFiniteNumber(double v) { return std::isfinite(v); }

double clampd(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }

// §7.3 的 hash(x)：确定性，0..1。用 splitmix64 的收尾函数打散 double 的位模式 ——
// 关键是「同样的 x 永远同样的结果」，跨帧、跨顺序都不依赖任何状态（§2 推论 3）。
double hashOf(double x) {
    std::uint64_t bits = 0;
    static_assert(sizeof(bits) == sizeof(x), "double 必须 8 字节");
    std::memcpy(&bits, &x, sizeof(bits));
    bits *= 0x9E3779B97F4A7C15ull;
    bits ^= bits >> 30;
    bits *= 0xBF58476D1CE4E5B9ull;
    bits ^= bits >> 27;
    bits *= 0x94D049BB133111EBull;
    bits ^= bits >> 31;
    return static_cast<double>(bits >> 11) * (1.0 / 9007199254740992.0);  // 53 位 → [0,1)
}

class Evaluator {
public:
    Evaluator(const EvalContext& ctx, EvalReport& report) : ctx_(ctx), rep_(report) {}

    bool eval(const Expr& e, Value& out);

private:
    bool evalIdent(const Expr& e, Value& out);
    bool evalCall(const Expr& e, Value& out);
    bool evalUnary(const Expr& e, Value& out);
    bool evalBinary(const Expr& e, Value& out);
    bool evalField(const Expr& e, Value& out);

    bool evalAll(const std::vector<ExprPtr>& args, std::vector<Value>& outs);
    bool callBuiltin(const Expr& at, const std::string& name, const std::vector<Value>& args,
                     Value& out);

    bool fail(const Expr& at, std::string message, Value& out) {
        rep_.add(at.line, at.col, true, std::move(message));
        out = makeNumber(kNaN);
        return false;
    }

    // 定义域错误：求值成 NaN 并汇报，但不中断（§7.4）
    Value domainNaN(const Expr& at, std::string message) {
        rep_.add(at.line, at.col, false, std::move(message));
        return makeNumber(kNaN);
    }

    const EvalContext& ctx_;
    EvalReport& rep_;
};

// ---------------------------------------------------------------------------
// 内置量
// ---------------------------------------------------------------------------
bool Evaluator::evalIdent(const Expr& e, Value& out) {
    const std::string& n = e.text;
    if (n == "t" || n == "frame" || n == "fps") {
        if (ctx_.constantOnly) {
            return fail(e, "帧表的键和键值都是常量，不能出现 " + n + "（§6）", out);
        }
        if (n == "t") {
            out = makeNumber(ctx_.t);
        } else if (n == "frame") {
            out = makeNumber(static_cast<double>(ctx_.frame));
        } else {
            out = makeNumber(ctx_.fps);
        }
        return true;
    }
    if (ctx_.pointScope && (n == "i" || n == "u")) {
        out = makeNumber(n == "i" ? ctx_.pointI : ctx_.pointU);
        return true;
    }
    if (ctx_.pathScope && (n == "len" || n == "head")) {
        out = makeNumber(n == "len" ? ctx_.pathLen : ctx_.pathLen * ctx_.pathProg);
        return true;
    }
    if (ctx_.roles != nullptr) {
        const Rgba* role = nullptr;
        if (n == "bg") role = &ctx_.roles->bg;
        else if (n == "bgAlt") role = &ctx_.roles->bgAlt;
        else if (n == "fg") role = &ctx_.roles->fg;
        else if (n == "fgDim") role = &ctx_.roles->fgDim;
        else if (n == "accent") role = &ctx_.roles->accent;
        else if (n == "accent2") role = &ctx_.roles->accent2;
        if (role != nullptr) {
            out = makeColor(*role);
            return true;
        }
    }
    if (n == "pi") {
        out = makeNumber(3.14159265358979323846);
        return true;
    }
    if (n == "tau") {
        out = makeNumber(6.28318530717958647692);
        return true;
    }
    if (n == "e") {
        out = makeNumber(2.71828182845904523536);
        return true;
    }
    // 作用域内建值出了它该在的地方就没人绑定：给一句能照做的提示，而不是让它变成枚举值
    if (n == "i" || n == "u") {
        return fail(e, "\"" + n + "\" 只在 .point 的值里有意义（§9.3：i 是序号、u 是 i/(count-1)）",
                    out);
    }

    // 其余一切都是**枚举值**（left / mono / on / easeOut …）。
    // 枚举词表不在这一层闭合：`monochrome` 这种拼错的名字要到"这个属性的值类型"那一步
    // 才会被抓住 —— 那需要一张属性→值类型的表，设计文档还没写（见 v1_link.hpp 的说明）。
    out = makeEnum(n);
    return true;
}

// ---------------------------------------------------------------------------
// 一元 / 二元 / 取分量
// ---------------------------------------------------------------------------
bool Evaluator::evalUnary(const Expr& e, Value& out) {
    Value v;
    if (!eval(*e.a, v)) {
        out = makeNumber(kNaN);
        return false;
    }
    switch (e.unOp) {
        case UnOp::Not:
            if (!v.isBool()) return fail(e, std::string("not 要布尔（比较的结果），这里是") +
                                               valueKindName(v.kind), out);
            out = makeBool(!v.boolean);
            return true;
        case UnOp::Neg:
            if (v.isNumber()) {
                out = makeNumber(-v.number);
                return true;
            }
            if (v.isVector()) {
                out = makeVector(-v.vec.x, -v.vec.y);
                return true;
            }
            return fail(e, std::string("负号只能用数字或向量，这里是") + valueKindName(v.kind), out);
        case UnOp::Pos:
            if (v.isNumber() || v.isVector()) {
                out = v;
                return true;
            }
            return fail(e, std::string("正号只能用数字或向量，这里是") + valueKindName(v.kind), out);
    }
    return fail(e, "不认识的一元运算", out);
}

bool Evaluator::evalField(const Expr& e, Value& out) {
    Value v;
    if (!eval(*e.a, v)) {
        out = makeNumber(kNaN);
        return false;
    }
    if (!v.isVector() && !v.isColor()) {
        return fail(e, std::string("取分量要向量或颜色，这里是") + valueKindName(v.kind), out);
    }

    // 颜色取分量（§13.13）：.r/.g/.b/.a → 0..1 的数字。
    // **不统一底层表示**，各取各的：向量只认 .x/.y，颜色只认 .r/.g/.b/.a。
    if (v.isColor()) {
        if (e.axis == FieldAxis::X || e.axis == FieldAxis::Y) {
            return fail(e, "颜色没有 .x / .y，用 .r / .g / .b / .a（§13.13）", out);
        }
        switch (e.axis) {
            case FieldAxis::R: out = makeNumber(v.color.r); break;
            case FieldAxis::G: out = makeNumber(v.color.g); break;
            case FieldAxis::B: out = makeNumber(v.color.b); break;
            default: out = makeNumber(v.color.a); break;
        }
        return true;
    }
    if (e.axis != FieldAxis::X && e.axis != FieldAxis::Y) {
        return fail(e, "向量只有 .x / .y，没有 .r / .g / .b / .a（§13.13）", out);
    }
    out = makeNumber(e.axis == FieldAxis::X ? v.vec.x : v.vec.y);
    return true;
}

bool Evaluator::evalBinary(const Expr& e, Value& out) {
    // 逻辑运算短路（守卫写法）
    if (e.binOp == BinOp::And || e.binOp == BinOp::Or) {
        Value left;
        if (!eval(*e.a, left)) {
            out = makeNumber(kNaN);
            return false;
        }
        if (!left.isBool()) {
            return fail(e, std::string("and / or 要布尔，这里是") + valueKindName(left.kind), out);
        }
        if (e.binOp == BinOp::And && !left.boolean) {
            out = makeBool(false);
            return true;
        }
        if (e.binOp == BinOp::Or && left.boolean) {
            out = makeBool(true);
            return true;
        }
        Value right;
        if (!eval(*e.b, right)) {
            out = makeNumber(kNaN);
            return false;
        }
        if (!right.isBool()) {
            return fail(e, std::string("and / or 要布尔，这里是") + valueKindName(right.kind), out);
        }
        out = makeBool(right.boolean);
        return true;
    }

    Value a;
    Value b;
    if (!eval(*e.a, a)) {
        out = makeNumber(kNaN);
        return false;
    }
    if (!eval(*e.b, b)) {
        out = makeNumber(kNaN);
        return false;
    }

    // 比较：只有数字能比（§7.1 "比较 → bool" 只挂在数字上；颜色不能比较，§12）
    if (e.binOp == BinOp::Lt || e.binOp == BinOp::Le || e.binOp == BinOp::Gt ||
        e.binOp == BinOp::Ge || e.binOp == BinOp::Eq || e.binOp == BinOp::Ne) {
        // 颜色只认 == / !=（§13.13）：比的是 RGBA 精确相等 —— 主题角色与 rgba() 常量能对上，
        // 插值出来的颜色本来就不该指望相等。比大小没有意义，仍然只给数字。
        if (a.isColor() || b.isColor()) {
            if (!a.isColor() || !b.isColor()) {
                return fail(e, "颜色只能和颜色比（§13.13）", out);
            }
            if (e.binOp != BinOp::Eq && e.binOp != BinOp::Ne) {
                return fail(e, "颜色只能比 == / !=，比大小没有意义（§13.13）", out);
            }
            const bool same = a.color.r == b.color.r && a.color.g == b.color.g &&
                              a.color.b == b.color.b && a.color.a == b.color.a;
            out = makeBool(e.binOp == BinOp::Eq ? same : !same);
            return true;
        }
        if (!a.isNumber() || !b.isNumber()) {
            const char* bad = !a.isNumber() ? valueKindName(a.kind) : valueKindName(b.kind);
            return fail(e, std::string("只有数字能比较，这里是") + bad, out);
        }
        // NaN 的比较一律为 false（IEEE）：这里不额外报错，NaN 早就被上游报过了。
        switch (e.binOp) {
            case BinOp::Lt: out = makeBool(a.number < b.number); break;
            case BinOp::Le: out = makeBool(a.number <= b.number); break;
            case BinOp::Gt: out = makeBool(a.number > b.number); break;
            case BinOp::Ge: out = makeBool(a.number >= b.number); break;
            case BinOp::Eq: out = makeBool(a.number == b.number); break;
            default: out = makeBool(a.number != b.number); break;
        }
        return true;
    }

    const bool bothNum = a.isNumber() && b.isNumber();
    const bool bothVec = a.isVector() && b.isVector();
    if (!bothNum && !bothVec && !(a.isVector() && b.isNumber()) && !(a.isNumber() && b.isVector())) {
        std::string msg = std::string("不能对 ") + valueKindName(a.kind) + " 和 " +
                          valueKindName(b.kind) + " 做 " + binOpSymbol(e.binOp);
        if (a.isColor() || b.isColor()) msg += "（颜色不能加减，§12）";
        return fail(e, std::move(msg), out);
    }

    if (bothNum) {
        const double x = a.number;
        const double y = b.number;
        if (hasNaN(a) || hasNaN(b)) {
            out = makeNumber(kNaN);  // NaN 透传，不重复报
            return true;
        }
        double r = 0.0;
        switch (e.binOp) {
            case BinOp::Add: r = x + y; break;
            case BinOp::Sub: r = x - y; break;
            case BinOp::Mul: r = x * y; break;
            case BinOp::Div:
                if (y == 0.0) {
                    out = domainNaN(e, "除零");
                    return true;
                }
                r = x / y;
                break;
            case BinOp::Mod:
                if (y == 0.0) {
                    out = domainNaN(e, "对 0 取余");
                    return true;
                }
                r = std::fmod(x, y);
                break;
            case BinOp::Pow:
                r = std::pow(x, y);
                break;
            default:
                return fail(e, "不认识的二元运算", out);
        }
        if (!isFiniteNumber(r)) {
            out = domainNaN(e, "结果不是有限数（§7.4）");
            return true;
        }
        out = makeNumber(r);
        return true;
    }

    if (bothVec) {
        if (e.binOp == BinOp::Add) {
            out = makeVector(a.vec.x + b.vec.x, a.vec.y + b.vec.y);
            return true;
        }
        if (e.binOp == BinOp::Sub) {
            out = makeVector(a.vec.x - b.vec.x, a.vec.y - b.vec.y);
            return true;
        }
        return fail(e, std::string("向量之间只能 + / -（数乘写 数 * 向量），这里是 ") +
                           binOpSymbol(e.binOp), out);
    }

    // 数乘 / 数除
    const Value& vv = a.isVector() ? a : b;
    const double s = a.isVector() ? b.number : a.number;
    if (e.binOp == BinOp::Mul) {
        out = makeVector(vv.vec.x * s, vv.vec.y * s);
        return true;
    }
    if (e.binOp == BinOp::Div) {
        if (s == 0.0) {
            out = domainNaN(e, "除以 0");
            return true;
        }
        out = makeVector(vv.vec.x / s, vv.vec.y / s);
        return true;
    }
    return fail(e, std::string("向量只能被数乘 / 数除，这里是 ") + binOpSymbol(e.binOp), out);
}

// ---------------------------------------------------------------------------
// 函数（§7.3）
// ---------------------------------------------------------------------------
bool Evaluator::evalAll(const std::vector<ExprPtr>& args, std::vector<Value>& outs) {
    outs.clear();
    outs.reserve(args.size());
    bool ok = true;
    for (const ExprPtr& a : args) {
        Value v;
        if (!eval(*a, v)) ok = false;
        outs.push_back(std::move(v));
    }
    return ok;
}

bool Evaluator::callBuiltin(const Expr& at, const std::string& name, const std::vector<Value>& args,
                            Value& out) {
    auto arity = [&](std::size_t n) {
        if (args.size() == n) return true;
        fail(at, name + " 要 " + std::to_string(n) + " 个参数，给了 " +
                      std::to_string(args.size()) + " 个", out);
        return false;
    };
    auto num = [&](std::size_t i) {
        if (args[i].isNumber()) return true;
        fail(at, name + " 的第 " + std::to_string(i + 1) + " 个参数要是数字，这里是" +
                      valueKindName(args[i].kind) + (args[i].isColor() ? "（颜色不能取分量，§12）" : ""),
             out);
        return false;
    };

    // ---- 颜色 ----
    if (name == "rgba") {
        if (!arity(4)) return false;
        for (std::size_t i = 0; i < 4; ++i) {
            if (!num(i)) return false;
        }
        Rgba c;
        c.r = clampd(args[0].number, 0.0, 255.0) / 255.0;
        c.g = clampd(args[1].number, 0.0, 255.0) / 255.0;
        c.b = clampd(args[2].number, 0.0, 255.0) / 255.0;
        c.a = clampd(args[3].number, 0.0, 1.0);  // §8：四分量必填、越界夹取
        out = makeColor(c);
        return true;
    }
    if (name == "mix") {
        if (!arity(3)) return false;
        if (!args[0].isColor() || !args[1].isColor()) {
            return fail(at, std::string("mix 的前两个参数要是颜色（mix 是为颜色存在的；"
                                        "数字插值写 lerp），这里是 ") +
                               valueKindName(args[0].isColor() ? args[1].kind : args[0].kind), out);
        }
        if (!num(2)) return false;
        out = makeColor(lerpColor(args[0].color, args[1].color, args[2].number));
        return true;
    }
    if (name == "fade") {
        if (!arity(2)) return false;
        if (!args[0].isColor()) {
            return fail(at, std::string("fade 的第一个参数要是颜色，这里是") +
                               valueKindName(args[0].kind), out);
        }
        if (!num(1)) return false;
        Rgba c = args[0].color;
        c.a = clampd(c.a * args[1].number, 0.0, 1.0);  // 叠乘：fade(c, 1) 是原样
        out = makeColor(c);
        return true;
    }

    // ---- 随机 ----
    if (name == "hash") {
        if (!arity(1)) return false;
        if (!num(0)) return false;
        out = makeNumber(hashOf(args[0].number));
        return true;
    }

    if (name == "atan2") {
        if (!arity(2)) return false;
        if (!num(0) || !num(1)) return false;
        out = makeNumber(std::atan2(args[0].number, args[1].number));
        return true;
    }
    if (name == "pow" || name == "hypot" || name == "min" || name == "max") {
        if (!arity(2)) return false;
        if (!num(0) || !num(1)) return false;
        const double x = args[0].number;
        const double y = args[1].number;
        if (hasNaN(args[0]) || hasNaN(args[1])) {
            out = makeNumber(kNaN);
            return true;
        }
        double r = 0.0;
        if (name == "pow") {
            r = std::pow(x, y);
        } else if (name == "hypot") {
            r = std::hypot(x, y);
        } else if (name == "min") {
            r = x < y ? x : y;
        } else {
            r = x > y ? x : y;
        }
        if (!isFiniteNumber(r)) {
            out = domainNaN(at, name + " 的结果不是有限数（§7.4）");
            return true;
        }
        out = makeNumber(r);
        return true;
    }

    if (name == "clamp" || name == "lerp" || name == "smoothstep") {
        if (!arity(3)) return false;
        if (!num(0) || !num(1) || !num(2)) return false;
        const double a0 = args[0].number;
        const double a1 = args[1].number;
        const double a2 = args[2].number;
        if (hasNaN(args[0]) || hasNaN(args[1]) || hasNaN(args[2])) {
            out = makeNumber(kNaN);
            return true;
        }
        if (name == "clamp") {
            out = makeNumber(clampd(a0, a1, a2));
            return true;
        }
        if (name == "lerp") {
            out = makeNumber(a0 + (a1 - a0) * a2);
            return true;
        }
        // smoothstep(edge0, edge1, x)：标准 Hermite
        if (a0 == a1) {
            out = makeNumber(a2 >= a0 ? 1.0 : 0.0);
            return true;
        }
        const double u = clampd((a2 - a0) / (a1 - a0), 0.0, 1.0);
        out = makeNumber(u * u * (3.0 - 2.0 * u));
        return true;
    }

    // ---- 一元数学 ----
    if (!arity(1)) return false;
    if (!num(0)) return false;
    const double x = args[0].number;
    if (hasNaN(args[0])) {
        out = makeNumber(kNaN);
        return true;
    }
    double r = 0.0;
    if (name == "sin") {
        r = std::sin(x);
    } else if (name == "cos") {
        r = std::cos(x);
    } else if (name == "tan") {
        r = std::tan(x);
    } else if (name == "exp") {
        r = std::exp(x);
    } else if (name == "log") {
        if (x <= 0.0) {
            out = domainNaN(at, "log 的参数要大于 0");
            return true;
        }
        r = std::log(x);
    } else if (name == "sqrt") {
        if (x < 0.0) {
            out = domainNaN(at, "sqrt 的参数不能是负数");
            return true;
        }
        r = std::sqrt(x);
    } else if (name == "abs") {
        r = std::fabs(x);
    } else if (name == "sign") {
        r = (x > 0.0) - (x < 0.0);
    } else if (name == "floor") {
        r = std::floor(x);
    } else if (name == "ceil") {
        r = std::ceil(x);
    } else if (name == "round") {
        r = std::round(x);
    } else if (name == "frac") {
        r = x - std::floor(x);
    } else {
        return fail(at, "不认识的函数 " + name + "（§7.3 的函数表是闭的）", out);
    }
    if (!isFiniteNumber(r)) {
        out = domainNaN(at, name + " 的结果不是有限数（§7.4）");
        return true;
    }
    out = makeNumber(r);
    return true;
}

bool Evaluator::evalCall(const Expr& e, Value& out) {
    // `if` 是唯一的惰性函数：条件先算，只算一个分支（§7.3）
    if (e.text == "if") {
        if (e.args.size() != 3) {
            return fail(e, "if 要 3 个参数（条件, 真值, 假值），给了 " +
                               std::to_string(e.args.size()) + " 个", out);
        }
        Value cond;
        if (!eval(*e.args[0], cond)) {
            out = makeNumber(kNaN);
            return false;
        }
        if (!cond.isBool()) {
            return fail(e, std::string("if 的条件要是布尔（比较 / 逻辑的结果），这里是") +
                               valueKindName(cond.kind), out);
        }
        return eval(cond.boolean ? *e.args[1] : *e.args[2], out);
    }

    std::vector<Value> args;
    const bool ok = evalAll(e.args, args);
    if (!ok) {
        out = makeNumber(kNaN);
        return false;
    }
    return callBuiltin(e, e.text, args, out);
}

// ---------------------------------------------------------------------------
bool Evaluator::eval(const Expr& e, Value& out) {
    switch (e.kind) {
        case ExprKind::Number:
            out = makeNumber(e.number);
            return true;
        case ExprKind::String:
            out = makeString(e.text);
            return true;
        case ExprKind::Ident:
            return evalIdent(e, out);
        case ExprKind::Call:
            return evalCall(e, out);
        case ExprKind::Vector: {
            if (e.args.size() != 2) return fail(e, "向量要两个分量", out);
            Value x;
            Value y;
            const bool okx = eval(*e.args[0], x);
            const bool oky = eval(*e.args[1], y);
            if (!okx || !oky) {
                out = makeVector(kNaN, kNaN);
                return false;
            }
            if (!x.isNumber() || !y.isNumber()) {
                const ValueKind bad = x.isNumber() ? y.kind : x.kind;
                return fail(e, std::string("向量的两个分量都要是数字，这里是") + valueKindName(bad),
                            out);
            }
            out = makeVector(x.number, y.number);
            return true;
        }
        case ExprKind::Field:
            return evalField(e, out);
        case ExprKind::Unary:
            return evalUnary(e, out);
        case ExprKind::Binary:
            return evalBinary(e, out);
    }
    return fail(e, "不认识的表达式节点", out);
}

}  // namespace

// ---------------------------------------------------------------------------
// 公开接口
// ---------------------------------------------------------------------------
void EvalReport::add(int line, int col, bool fatal, std::string message) {
    if (!origin.empty()) message += "（" + origin + "）";
    for (const EvalIssue& it : issues) {
        if (it.line == line && it.col == col && it.message == message) return;  // 同一处只记一次
    }
    issues.push_back(EvalIssue{line, col, fatal, std::move(message)});
}

int EvalReport::fatalCount() const {
    int n = 0;
    for (const EvalIssue& it : issues) {
        if (it.fatal) ++n;
    }
    return n;
}

int EvalReport::domainCount() const {
    int n = 0;
    for (const EvalIssue& it : issues) {
        if (!it.fatal) ++n;
    }
    return n;
}

double applyEasing(Easing e, double u) {
    switch (e) {
        case Easing::None:
        case Easing::Linear:
            return u;
        case Easing::EaseIn:
            return u * u;
        case Easing::EaseOut:
            return 1.0 - (1.0 - u) * (1.0 - u);
        case Easing::EaseInOut:
            return u < 0.5 ? 2.0 * u * u : 1.0 - 2.0 * (1.0 - u) * (1.0 - u);
    }
    return u;
}

Rgba clampColor(const Rgba& c) {
    Rgba out;
    out.r = clampd(c.r, 0.0, 1.0);
    out.g = clampd(c.g, 0.0, 1.0);
    out.b = clampd(c.b, 0.0, 1.0);
    out.a = clampd(c.a, 0.0, 1.0);
    return out;
}

// 附录 A·A1：全语言只有一条插值规则 —— sRGB 逐分量直插、直通 alpha。
// `mix()` 和颜色轨道必须走这一条，否则 §6 的"表 ≡ 表达式"对颜色不成立。
Rgba lerpColor(const Rgba& a, const Rgba& b, double u) {
    Rgba out;
    out.r = a.r + (b.r - a.r) * u;
    out.g = a.g + (b.g - a.g) * u;
    out.b = a.b + (b.b - a.b) * u;
    out.a = a.a + (b.a - a.a) * u;
    return clampColor(out);
}

bool evalExpr(const Expr& e, const EvalContext& ctx, Value& out, EvalReport& report) {
    const int fatalBefore = report.fatalCount();
    Evaluator ev(ctx, report);
    const bool ok = ev.eval(e, out);
    // 报告可能被多个表达式共用，所以只判"这一次有没有新增 fatal"
    return ok && report.fatalCount() == fatalBefore;
}

}  // namespace v1
}  // namespace mf
