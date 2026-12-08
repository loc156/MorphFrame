// ===========================================================================
// scene_expr.cpp —— 表达式：类型检查 + 求值
// ===========================================================================
//
// 一条纪律：**任何算不出有限数字的情况都当错误**。除零、sqrt(负数)、log(0)、
// 溢出到 inf 都不静默变成 0 或 NaN —— 因为画面上的症状会是「这个元素不见了」，
// 那种 bug 比一行报错难查十倍。

#include "scene_expr.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <utility>

namespace mf {
namespace scene {
namespace {

struct FuncSpec {
    const char* name;
    int arity;
};

const FuncSpec kFunctions[] = {
    {"sin", 1},   {"cos", 1},   {"tan", 1},   {"abs", 1},   {"sqrt", 1},
    {"floor", 1}, {"ceil", 1},  {"round", 1}, {"frac", 1},  {"exp", 1},
    {"log", 1},   {"sign", 1},
    {"pow", 2},   {"mod", 2},   {"min", 2},   {"max", 2},   {"hypot", 2},
    {"atan2", 2},
    {"clamp", 3}, {"lerp", 3},
    // `pick(条件, 真值, 假值)`：条件来自比较（假 0 / 真 1）。它只决定**值**，
    // 不决定节点在不在 —— 所以不算「语句级 if」（§4.3）。
    {"pick", 3},
    // `hash(x)`：确定性随机（[0,1)），同一个 x 永远同一个结果、跨机器一致。
    // 粒子的每实例随机量靠它；比 `frac(sin(x) * 43758.5453)` 靠谱（后者依赖浮点尾数）。
    {"hash", 1},
};

const FuncSpec* findFunction(const std::string& name) {
    for (const FuncSpec& f : kFunctions) {
        if (name == f.name) return &f;
    }
    return nullptr;
}

std::string joinFunctionNames() {
    std::string s;
    for (const FuncSpec& f : kFunctions) {
        if (!s.empty()) s += " / ";
        s += f.name;
    }
    return s;
}

// 「是不是想写 x？」——函数名都很短，拼错的概率高，猜一下值得。
int editDistance(const std::string& a, const std::string& b) {
    std::vector<int> prev(b.size() + 1);
    std::vector<int> cur(b.size() + 1);
    for (std::size_t j = 0; j <= b.size(); ++j) prev[j] = static_cast<int>(j);
    for (std::size_t i = 1; i <= a.size(); ++i) {
        cur[0] = static_cast<int>(i);
        for (std::size_t j = 1; j <= b.size(); ++j) {
            const int cost = a[i - 1] == b[j - 1] ? 0 : 1;
            cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + cost});
        }
        prev = cur;
    }
    return prev[b.size()];
}

std::string suggestFunction(const std::string& name) {
    std::string best;
    int bestDistance = 3;
    for (const FuncSpec& f : kFunctions) {
        const int d = editDistance(f.name, name);
        if (d < bestDistance) {
            bestDistance = d;
            best = f.name;
        }
    }
    if (best.empty()) return std::string();
    return "是不是想写 `" + best + "`？";
}

bool isVariable(const std::string& name) {
    return name == "t" || name == "frame" || name == "fps" || name == "pi" || name == "tau" ||
           name == "e" || name == "u";
}

double variableValue(const std::string& name, const ExprVars& vars) {
    if (name == "t") return vars.t;
    if (name == "u") return vars.u;      // 曲线参数：只在 curve 的 x/y 里有意义
    if (name == "idx") return vars.idx;  // 第几颗粒子：只在 particles 里有意义
    if (name == "frame") return static_cast<double>(vars.frame);
    if (name == "fps") return vars.fps;
    // 三个常量：写全了比让用户自己敲 3.14159… 靠谱
    if (name == "pi") return 3.14159265358979323846;
    if (name == "tau") return 6.28318530717958647692;
    return 2.71828182845904523536;  // e
}

// 确定性随机：同一个输入永远同一个 [0,1) 结果，**跨机器逐位一致** —— 没有种子、没有状态。
// 实现是把 double 的位模式丢进 splitmix64，取高 53 位。
// 为什么不用 `frac(sin(x) * 43758.5453)`：那个依赖 sin 的浮点尾数，
// 换编译器/机器可能差最后几位，而场景的验收标准是「同一帧逐像素相同」。
double hashUnit(double x) {
    std::uint64_t v = 0;
    static_assert(sizeof(v) == sizeof(x), "hash 要对 double 的位模式做混合");
    std::memcpy(&v, &x, sizeof(v));
    v += 0x9E3779B97F4A7C15ull;
    v = (v ^ (v >> 30)) * 0xBF58476D1CE4E5B9ull;
    v = (v ^ (v >> 27)) * 0x94D049BB133111EBull;
    v ^= (v >> 31);
    return static_cast<double>(v >> 11) * (1.0 / 9007199254740992.0);  // 2^53
}

const char* opName(char op) {
    switch (op) {
        case '+': return "+";
        case '-': return "-";
        case '*': return "*";
        case '/': return "/";
        case '%': return "%";
        default: return "?";
    }
}

const char* cmpName(CmpOp c) {
    switch (c) {
        case CmpOp::Lt: return "<";
        case CmpOp::Le: return "<=";
        case CmpOp::Gt: return ">";
        case CmpOp::Ge: return ">=";
        case CmpOp::Eq: return "==";
        default: return "!=";
    }
}

// 除法和取模单独检查分母，其余的 NaN/无穷统一在这一层报。
bool checkFinite(double v, const std::string& what, std::string& error) {
    if (std::isfinite(v)) return true;
    error = what + " 的结果不是有限数字（检查定义域：除以 0 / sqrt 负数 / log 0）";
    return false;
}

bool checkType(const Expr& e, ExprType& type, std::string& error, int depth, unsigned vars);

bool requireNumber(const Expr& e, std::string& error, int depth, const std::string& who,
                   unsigned vars) {
    ExprType t;
    if (!checkType(e, t, error, depth + 1, vars)) return false;
    if (t == ExprType::Number) return true;
    error = who + " 只吃数字，这里是一个向量";
    return false;
}

bool checkType(const Expr& e, ExprType& type, std::string& error, int depth, unsigned vars) {
    if (depth > 32) {
        error = "表达式嵌套太深（上限 32 层）";
        return false;
    }

    switch (e.kind) {
        case Expr::Kind::Number:
            type = ExprType::Number;
            return true;

        case Expr::Kind::Var:
            if (e.name == "u" && !(vars & kVarU)) {
                // `u` 不是全局变量：它是「沿曲线 0..1」的参数，只在 curve 的 x/y 里有意义。
                error = "`u` 只在 `curve` 的 `x` / `y` 表达式里能用（它是沿曲线的位置 0..1）";
                return false;
            }
            if (e.name == "idx" && !(vars & kVarIdx)) {
                error = "`idx` 只在 `particles` 的 `x` / `y` / `size` / `fade` 里能用"
                        "（它是第几颗粒子，0..count-1）";
                return false;
            }
            if (isVariable(e.name) || e.name == "u" || e.name == "idx") {
                type = ExprType::Number;
                return true;
            }
            error = "表达式里不认识 `" + e.name + "`，可用：" + exprVarList() +
                    ((vars & kVarU) ? "，外加 `u`（曲线参数）" : "") +
                    ((vars & kVarIdx) ? "，外加 `idx`（第几颗粒子）" : "");
            return false;

        case Expr::Kind::Vec2: {
            if (e.args.size() != 2) {
                error = "向量要两个分量：`(x, y)`";
                return false;
            }
            for (const Expr& a : e.args) {
                if (!requireNumber(a, error, depth, "向量的分量", vars)) return false;
            }
            type = ExprType::Vec2;
            return true;
        }

        case Expr::Kind::Unary:
            if (e.args.size() != 1) {
                error = "一元运算符少了操作数";
                return false;
            }
            if (!requireNumber(e.args[0], error, depth, std::string("`") + e.op + "`", vars)) {
                return false;
            }
            type = ExprType::Number;
            return true;

        case Expr::Kind::Binary:
            if (e.args.size() != 2) {
                error = "运算符 `" + std::string(opName(e.op)) + "` 两边都要有值";
                return false;
            }
            for (const Expr& a : e.args) {
                if (!requireNumber(a, error, depth,
                                   "`" + std::string(opName(e.op)) + "` 的左边和右边", vars)) {
                    return false;
                }
            }
            type = ExprType::Number;
            return true;

        case Expr::Kind::Compare:
            if (e.args.size() != 2) {
                error = std::string("比较 `") + cmpName(e.cmp) + "` 两边都要有值";
                return false;
            }
            for (const Expr& a : e.args) {
                if (!requireNumber(a, error, depth,
                                   std::string("比较 `") + cmpName(e.cmp) + "` 的左边和右边",
                                   vars)) {
                    return false;
                }
            }
            type = ExprType::Number;  // 比较产出 0/1，不是新类型
            return true;

        case Expr::Kind::Call: {
            const FuncSpec* spec = findFunction(e.name);
            if (spec == nullptr) {
                const std::string near = suggestFunction(e.name);
                error = "表达式里不认识函数 `" + e.name + "`" +
                        (near.empty() ? std::string() : "（" + near + "）") + "，可用：" +
                        exprFunctionList();
                return false;
            }
            if (static_cast<int>(e.args.size()) != spec->arity) {
                error = "`" + e.name + "` 要 " + std::to_string(spec->arity) + " 个参数，这里给了 " +
                        std::to_string(e.args.size()) + " 个";
                return false;
            }
            for (const Expr& a : e.args) {
                if (!requireNumber(a, error, depth, "`" + e.name + "` 的参数", vars)) return false;
            }
            type = ExprType::Number;
            return true;
        }

        default:
            error = "表达式节点类型未知";
            return false;
    }
}

bool eval(const Expr& e, const ExprVars& vars, ExprValue& out, std::string& error);

bool evalScalar(const Expr& e, const ExprVars& vars, double& out, std::string& error,
                const std::string& who) {
    ExprValue v;
    if (!eval(e, vars, v, error)) return false;
    if (v.type != ExprType::Number) {
        error = who + " 要数字，这里算出来是向量";
        return false;
    }
    out = v.x;
    return true;
}

bool eval(const Expr& e, const ExprVars& vars, ExprValue& out, std::string& error) {
    switch (e.kind) {
        case Expr::Kind::Number:
            out.type = ExprType::Number;
            out.x = e.number;
            return true;

        case Expr::Kind::Var:
            out.type = ExprType::Number;
            out.x = variableValue(e.name, vars);
            return true;

        case Expr::Kind::Vec2: {
            double x = 0.0;
            double y = 0.0;
            if (!evalScalar(e.args[0], vars, x, error, "向量的第一个分量")) return false;
            if (!evalScalar(e.args[1], vars, y, error, "向量的第二个分量")) return false;
            out.type = ExprType::Vec2;
            out.x = x;
            out.y = y;
            return true;
        }

        case Expr::Kind::Unary: {
            double v = 0.0;
            if (!evalScalar(e.args[0], vars, v, error, "`-`")) return false;
            out.type = ExprType::Number;
            out.x = -v;
            return true;
        }

        case Expr::Kind::Binary: {
            double a = 0.0;
            double b = 0.0;
            if (!evalScalar(e.args[0], vars, a, error, "运算符左边")) return false;
            if (!evalScalar(e.args[1], vars, b, error, "运算符右边")) return false;

            const std::string who = std::string("`") + opName(e.op) + "`";
            if ((e.op == '/' || e.op == '%') && b == 0.0) {
                error = who + " 的右边是 0（不能除以 0）";
                return false;
            }

            double r = 0.0;
            switch (e.op) {
                case '+': r = a + b; break;
                case '-': r = a - b; break;
                case '*': r = a * b; break;
                case '/': r = a / b; break;
                case '%': r = std::fmod(a, b); break;
                default: error = "不认识的运算符"; return false;
            }
            if (!checkFinite(r, who, error)) return false;
            out.type = ExprType::Number;
            out.x = r;
            return true;
        }

        case Expr::Kind::Compare: {
            double a = 0.0;
            double b = 0.0;
            if (!evalScalar(e.args[0], vars, a, error, "比较左边")) return false;
            if (!evalScalar(e.args[1], vars, b, error, "比较右边")) return false;
            bool r = false;
            switch (e.cmp) {
                case CmpOp::Lt: r = a < b; break;
                case CmpOp::Le: r = a <= b; break;
                case CmpOp::Gt: r = a > b; break;
                case CmpOp::Ge: r = a >= b; break;
                case CmpOp::Eq: r = a == b; break;
                default: r = a != b; break;
            }
            out.type = ExprType::Number;
            out.x = r ? 1.0 : 0.0;
            return true;
        }

        case Expr::Kind::Call: {
            double a[3] = {0.0, 0.0, 0.0};
            for (std::size_t i = 0; i < e.args.size() && i < 3; ++i) {
                if (!evalScalar(e.args[i], vars, a[i], error, "`" + e.name + "` 的参数")) {
                    return false;
                }
            }
            const std::string who = "`" + e.name + "`";
            double r = 0.0;
            if (e.name == "sin") r = std::sin(a[0]);
            else if (e.name == "cos") r = std::cos(a[0]);
            else if (e.name == "tan") r = std::tan(a[0]);
            else if (e.name == "abs") r = std::fabs(a[0]);
            else if (e.name == "sqrt") r = std::sqrt(a[0]);
            else if (e.name == "floor") r = std::floor(a[0]);
            else if (e.name == "ceil") r = std::ceil(a[0]);
            else if (e.name == "round") r = std::round(a[0]);
            else if (e.name == "frac") r = a[0] - std::floor(a[0]);
            else if (e.name == "exp") r = std::exp(a[0]);
            else if (e.name == "log") r = std::log(a[0]);
            else if (e.name == "sign") r = a[0] > 0.0 ? 1.0 : (a[0] < 0.0 ? -1.0 : 0.0);
            else if (e.name == "pow") r = std::pow(a[0], a[1]);
            else if (e.name == "mod") {
                if (a[1] == 0.0) {
                    error = "`mod` 的第二个参数是 0（不能对 0 取模）";
                    return false;
                }
                r = std::fmod(a[0], a[1]);
            } else if (e.name == "min") r = std::min(a[0], a[1]);
            else if (e.name == "max") r = std::max(a[0], a[1]);
            else if (e.name == "hypot") r = std::hypot(a[0], a[1]);
            else if (e.name == "atan2") r = std::atan2(a[0], a[1]);
            else if (e.name == "clamp") r = std::min(std::max(a[0], a[1]), a[2]);
            else if (e.name == "lerp") r = a[0] + (a[1] - a[0]) * a[2];
            else if (e.name == "pick") r = a[0] != 0.0 ? a[1] : a[2];  // 条件来自比较（0/1）
            else if (e.name == "hash") r = hashUnit(a[0]);
            else {
                error = "不认识的函数 `" + e.name + "`";
                return false;
            }
            if (!checkFinite(r, who, error)) return false;
            out.type = ExprType::Number;
            out.x = r;
            return true;
        }

        default:
            error = "表达式节点类型未知";
            return false;
    }
}

int countNodes(const Expr& e) {
    int n = 1;
    for (const Expr& a : e.args) n += countNodes(a);
    return n;
}

}  // namespace

std::string exprVarList() { return "t / frame / fps / pi / tau / e"; }

std::string exprFunctionList() { return joinFunctionNames(); }

void exprFunctionNames(std::vector<std::string>& out) {
    out.clear();
    for (const FuncSpec& f : kFunctions) out.push_back(f.name);
}

void exprVarNames(std::vector<std::string>& out) {
    // 和 exprVarList() 同一个来源，另外补上只在特定节点里合法的两个（u / idx）
    out = {"t", "frame", "fps", "pi", "tau", "e", "u", "idx"};
}

bool checkExpr(const Expr& e, ExprType& type, std::string& error, unsigned vars) {
    error.clear();
    const int nodes = countNodes(e);
    if (nodes > 512) {
        error = "表达式太长（" + std::to_string(nodes) + " 个节点，上限 512）";
        return false;
    }
    return checkType(e, type, error, 0, vars);
}

int exprNodeCount(const Expr& e) { return countNodes(e); }

bool exprHasTimeVar(const Expr& e, std::string& name) {
    if (e.kind == Expr::Kind::Var) {
        // `u` 在这里理论上进不来（checkExpr(vars=false) 先挡住了），一起报是为了消息好懂。
        if (e.name == "t" || e.name == "frame" || e.name == "fps" || e.name == "u") {
            name = e.name;
            return true;
        }
        return false;
    }
    for (const Expr& a : e.args) {
        if (exprHasTimeVar(a, name)) return true;
    }
    return false;
}

bool evalExpr(const Expr& e, const ExprVars& vars, ExprValue& out, std::string& error) {
    error.clear();
    return eval(e, vars, out, error);
}

}  // namespace scene
}  // namespace mf
