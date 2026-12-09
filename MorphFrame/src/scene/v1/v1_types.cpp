// ===========================================================================
// v1_types.cpp —— §5.2 的属性类型表 + 表达式静态类型推断
// ===========================================================================

#include "scene/v1/v1_types.hpp"

#include <map>
#include <set>

namespace mf {
namespace v1 {
namespace {

// ---------------------------------------------------------------------------
// 枚举词表（§5.2 的表格逐条抄下来）
// ---------------------------------------------------------------------------
const char* const kOnOff[] = {"on", "off"};
const char* const kOffOn[] = {"off", "on"};  // 同一组，顺序只影响报告里的提示顺序
const char* const kLayer[] = {"back", "main", "front"};
const char* const kCap[] = {"butt", "round", "square"};
const char* const kJoin[] = {"miter", "round", "bevel"};
const char* const kGradient[] = {"none", "linear", "radial", "conic"};  // conic 留词（§13.12）
const char* const kGradientUnits[] = {"object", "user"};
const char* const kArrow[] = {"none", "start", "end", "both", "triangle"};  // triangle 留词（A5）
const char* const kFont[] = {"body", "mono"};
const char* const kAlign[] = {"left", "center", "right"};
const char* const kValign[] = {"top", "middle", "bottom"};

// 颜色角色（§A1）
const char* const kColorRoles[] = {"bg", "bgAlt", "fg", "fgDim", "accent", "accent2"};

template <int N>
constexpr int len(const char* const (&)[N]) {
    return N;
}

const std::map<std::string, AttrTypeInfo>& attrTypes() {
    static const std::map<std::string, AttrTypeInfo> table = [] {
        std::map<std::string, AttrTypeInfo> t;
        auto add = [&t](const char* path, AttrType type) {
            t.emplace(path, AttrTypeInfo{type, nullptr, 0});
        };
        auto addEnum = [&t](const char* path, const char* const* words, int n) {
            t.emplace(path, AttrTypeInfo{AttrType::Enum, words, n});
        };

        // ---- 向量 ----
        for (const char* p : {"place.at", "place.size", "place.pivot", "place.from", "place.to",
                              "canvas", "type.anchor", "paint.gradientFrom",
                              "paint.gradientTo", "paint.gradientCenter"}) {
            add(p, AttrType::Vector);
        }

        // ---- 数字 ----
        for (const char* p : {"place.rot", "radius", "count", "tension", "stack.alpha", "stack.z",
                              "stack.blur", "paint.width", "paint.dashOffset", "paint.arrowSize",
                              "paint.gradientRadius", "paint.progress", "type.fontSize",
                              "type.lineHeight", "type.lines", "value", "duration"}) {
            add(p, AttrType::Number);
        }

        // ---- 特例 ----
        add("place.scale", AttrType::NumberOrVector);
        add("points", AttrType::ListOfVector);
        // §9.3 的点函数：`.point` 的值逐点求值，每个点是向量（i / u 在求值期绑定）。
        add("point", AttrType::Vector);
        // §13.10：dash 收「向量 (段, 间隔)」或「交替长度列表 [6,2,1,2]」
        add("paint.dash", AttrType::ListOrVector);

        // ---- 颜色 ----
        for (const char* p : {"paint.color", "paint.color2", "paint.stroke"}) {
            add(p, AttrType::Color);
        }

        // ---- 字符串 ----
        for (const char* p : {"text", "format", "formula"}) {
            add(p, AttrType::String);
        }

        // ---- 枚举 ----
        addEnum("closed", kOnOff, len(kOnOff));
        addEnum("smooth", kOnOff, len(kOnOff));
        addEnum("stack.visible", kOffOn, len(kOffOn));
        addEnum("stack.clip", kOnOff, len(kOnOff));
        addEnum("stack.layer", kLayer, len(kLayer));
        addEnum("paint.cap", kCap, len(kCap));
        addEnum("paint.join", kJoin, len(kJoin));
        addEnum("paint.gradient", kGradient, len(kGradient));
        addEnum("paint.gradientUnits", kGradientUnits, len(kGradientUnits));
        addEnum("paint.arrow", kArrow, len(kArrow));
        addEnum("type.font", kFont, len(kFont));
        addEnum("type.align", kAlign, len(kAlign));
        addEnum("type.valign", kValign, len(kValign));
        return t;
    }();
    return table;
}

// 全局枚举词集合：用来把"不认识的标识符"和"合法的枚举值"区分开（§7.5：枚举值不是关键字，
// 只能靠位置和词表判）。颜色角色不在这里 —— 它们有自己的一张表。
const std::set<std::string>& allEnumWords() {
    static const std::set<std::string> words = [] {
        std::set<std::string> s;
        for (const auto& kv : attrTypes()) {
            const AttrTypeInfo& info = kv.second;
            for (int i = 0; i < info.wordCount; ++i) s.insert(info.words[i]);
        }
        return s;
    }();
    return words;
}

// ---------------------------------------------------------------------------
// 静态推断
// ---------------------------------------------------------------------------
class Typer {
public:
    Typer(EvalReport& report) : rep_(report) {}

    StaticType infer(const Expr& e, std::string* enumName);

private:
    StaticType fail(const Expr& at, std::string message) {
        rep_.add(at.line, at.col, true, std::move(message));
        return StaticType::Unknown;
    }

    StaticType ident(const Expr& e, std::string* enumName);
    StaticType call(const Expr& e, std::string* enumName);
    StaticType binary(const Expr& e, std::string* enumName);
    StaticType unary(const Expr& e, std::string* enumName);

    EvalReport& rep_;
};

StaticType Typer::ident(const Expr& e, std::string* enumName) {
    const std::string& n = e.text;
    if (n == "t" || n == "frame" || n == "fps" || n == "pi" || n == "tau" || n == "e") {
        return StaticType::Number;
    }
    // 作用域内建值（§9.3 的 i/u、§13.11 的 len/head）都是数字。
    // 作用域本身由求值层保证；这里只保证它们不是错别字，否则链接层会把合法场景拦下来。
    if (n == "i" || n == "u" || n == "len" || n == "head") return StaticType::Number;
    if (isColorRole(n)) return StaticType::Color;
    if (allEnumWords().count(n) != 0) {
        if (enumName != nullptr) *enumName = n;
        return StaticType::Enum;
    }
    // 既不是内置量、不是颜色角色、也不在任何枚举词表里 —— 就是拼错了。
    // （§7.5 说枚举值不是关键字，所以"拼错"和"不认识的枚举"在词法上是一回事，
    //  只能靠全局词表把两者分开。）
    return fail(e, "不认识的名字 " + n + "（不是内置量、不是颜色角色、也不是任何枚举值）");
}

StaticType Typer::call(const Expr& e, std::string* enumName) {
    const std::string& name = e.text;
    auto args = [&](std::size_t n) {
        if (e.args.size() == n) return true;
        fail(e, name + " 要 " + std::to_string(n) + " 个参数，给了 " +
                     std::to_string(e.args.size()) + " 个");
        return false;
    };
    // if：两支的类型必须一致（能一致就取它，不一致就 Unknown，留给求值期）
    if (name == "if") {
        if (!args(3)) return StaticType::Unknown;
        std::string a1;
        std::string a2;
        const StaticType c = infer(*e.args[0], nullptr);
        if (c != StaticType::Bool && c != StaticType::Unknown) {
            return fail(e, std::string("if 的条件要是布尔，这里是") + staticTypeName(c));
        }
        const StaticType t1 = infer(*e.args[1], &a1);
        const StaticType t2 = infer(*e.args[2], &a2);
        if (t1 == StaticType::Unknown || t2 == StaticType::Unknown) return StaticType::Unknown;
        if (t1 != t2) return StaticType::Unknown;  // 两支不同：静态判不了，求值期再说
        if (enumName != nullptr && a1 == a2) *enumName = a1;
        return t1;
    }

    if (name == "rgba") {
        if (!args(4)) return StaticType::Unknown;
        for (const ExprPtr& a : e.args) {
            const StaticType t = infer(*a, nullptr);
            if (t != StaticType::Number && t != StaticType::Unknown) {
                return fail(e, "rgba 的每个分量都要是数字");
            }
        }
        return StaticType::Color;
    }
    if (name == "mix") {
        if (!args(3)) return StaticType::Unknown;
        for (int i = 0; i < 2; ++i) {
            const StaticType t = infer(*e.args[static_cast<std::size_t>(i)], nullptr);
            if (t != StaticType::Color && t != StaticType::Unknown) {
                return fail(e, "mix 的前两个参数要是颜色（数字插值用 lerp）");
            }
        }
        const StaticType u = infer(*e.args[2], nullptr);
        if (u != StaticType::Number && u != StaticType::Unknown) {
            return fail(e, "mix 的第三个参数要是数字");
        }
        return StaticType::Color;
    }
    if (name == "fade") {
        if (!args(2)) return StaticType::Unknown;
        const StaticType c = infer(*e.args[0], nullptr);
        if (c != StaticType::Color && c != StaticType::Unknown) {
            return fail(e, "fade 的第一个参数要是颜色");
        }
        const StaticType u = infer(*e.args[1], nullptr);
        if (u != StaticType::Number && u != StaticType::Unknown) {
            return fail(e, "fade 的第二个参数要是数字（透明度倍数）");
        }
        return StaticType::Color;
    }

    // 其余都是数字函数：参数个数由名字决定，参数都是数字
    int want = 1;
    if (name == "atan2" || name == "pow" || name == "hypot" || name == "min" || name == "max") {
        want = 2;
    } else if (name == "clamp" || name == "lerp" || name == "smoothstep") {
        want = 3;
    } else if (name != "sin" && name != "cos" && name != "tan" && name != "exp" && name != "log" &&
               name != "sqrt" && name != "abs" && name != "sign" && name != "floor" &&
               name != "ceil" && name != "round" && name != "frac" && name != "hash") {
        return fail(e, "不认识的函数 " + name + "（§7.3 的函数表是闭的）");
    }
    if (!args(static_cast<std::size_t>(want))) return StaticType::Unknown;
    for (const ExprPtr& a : e.args) {
        const StaticType t = infer(*a, nullptr);
        if (t != StaticType::Number && t != StaticType::Unknown) {
            return fail(e, name + " 的参数都要是数字，这里是" + staticTypeName(t) +
                               (t == StaticType::Color ? "（颜色不能取分量，§12）" : ""));
        }
    }
    return StaticType::Number;
}

StaticType Typer::unary(const Expr& e, std::string* enumName) {
    const StaticType inner = infer(*e.a, enumName);
    if (e.unOp == UnOp::Not) {
        if (inner != StaticType::Bool && inner != StaticType::Unknown) {
            return fail(e, std::string("not 要布尔，这里是") + staticTypeName(inner));
        }
        return StaticType::Bool;
    }
    if (inner != StaticType::Number && inner != StaticType::Vector && inner != StaticType::Unknown) {
        return fail(e, std::string("正负号只能用数字或向量，这里是") + staticTypeName(inner));
    }
    return inner;
}

StaticType Typer::binary(const Expr& e, std::string* enumName) {
    const StaticType a = infer(*e.a, enumName);
    const StaticType b = infer(*e.b, enumName);
    if (e.binOp == BinOp::And || e.binOp == BinOp::Or) {
        if ((a != StaticType::Bool && a != StaticType::Unknown) ||
            (b != StaticType::Bool && b != StaticType::Unknown)) {
            return fail(e, "and / or 要布尔");
        }
        return StaticType::Bool;
    }
    if (e.binOp == BinOp::Lt || e.binOp == BinOp::Le || e.binOp == BinOp::Gt ||
        e.binOp == BinOp::Ge || e.binOp == BinOp::Eq || e.binOp == BinOp::Ne) {
        // §13.13：颜色只认 == / !=（RGBA 精确相等）；比大小仍然只给数字。
        if (a == StaticType::Color || b == StaticType::Color) {
            if (a != b) return fail(e, "颜色只能和颜色比（§13.13）");
            if (e.binOp != BinOp::Eq && e.binOp != BinOp::Ne) {
                return fail(e, "颜色只能比 == / !=，比大小没有意义（§13.13）");
            }
            return StaticType::Bool;
        }
        if ((a != StaticType::Number && a != StaticType::Unknown) ||
            (b != StaticType::Number && b != StaticType::Unknown)) {
            return fail(e, "只有数字能比较");
        }
        return StaticType::Bool;
    }
    if (a == StaticType::Unknown || b == StaticType::Unknown) return StaticType::Unknown;
    if (a == StaticType::Number && b == StaticType::Number) return StaticType::Number;
    if (a == StaticType::Vector && b == StaticType::Vector &&
        (e.binOp == BinOp::Add || e.binOp == BinOp::Sub)) {
        return StaticType::Vector;
    }
    if ((a == StaticType::Vector && b == StaticType::Number && (e.binOp == BinOp::Mul ||
                                                                e.binOp == BinOp::Div)) ||
        (a == StaticType::Number && b == StaticType::Vector && e.binOp == BinOp::Mul)) {
        return StaticType::Vector;
    }
    std::string msg = std::string("不能对 ") + staticTypeName(a) + " 和 " + staticTypeName(b) +
                      " 做 " + binOpSymbol(e.binOp);
    if (a == StaticType::Color || b == StaticType::Color) msg += "（颜色不能加减，§12）";
    return fail(e, std::move(msg));
}

StaticType Typer::infer(const Expr& e, std::string* enumName) {
    switch (e.kind) {
        case ExprKind::Number: return StaticType::Number;
        case ExprKind::String: return StaticType::String;
        case ExprKind::Ident: return ident(e, enumName);
        case ExprKind::Call: return call(e, enumName);
        case ExprKind::Vector: {
            if (e.args.size() != 2) return fail(e, "向量要两个分量");
            for (const ExprPtr& a : e.args) {
                const StaticType t = infer(*a, nullptr);
                if (t != StaticType::Number && t != StaticType::Unknown) {
                    return fail(e, "向量的分量要是数字，这里是" +
                                       std::string(staticTypeName(t)));
                }
            }
            return StaticType::Vector;
        }
        case ExprKind::Field: {
            const StaticType t = infer(*e.a, nullptr);
            const bool colorChannel = e.axis == FieldAxis::R || e.axis == FieldAxis::G ||
                                      e.axis == FieldAxis::B || e.axis == FieldAxis::A;
            if (t == StaticType::Color) {
                if (!colorChannel) {
                    return fail(e, "颜色没有 .x / .y，用 .r / .g / .b / .a（§13.13）");
                }
                return StaticType::Number;
            }
            if (colorChannel && t != StaticType::Unknown) {
                return fail(e, "向量只有 .x / .y，没有 .r / .g / .b / .a（§13.13）");
            }
            if (t != StaticType::Vector && t != StaticType::Unknown) {
                return fail(e, std::string("取分量要向量或颜色，这里是") + staticTypeName(t));
            }
            return StaticType::Number;
        }
        case ExprKind::Unary: return unary(e, enumName);
        case ExprKind::Binary: return binary(e, enumName);
    }
    return fail(e, "不认识的表达式节点");
}

}  // namespace

const char* attrTypeName(AttrType t) {
    switch (t) {
        case AttrType::Number: return "数字";
        case AttrType::Vector: return "向量";
        case AttrType::Color: return "颜色";
        case AttrType::String: return "字符串";
        case AttrType::Enum: return "枚举";
        case AttrType::ListOfVector: return "向量列表";
        case AttrType::NumberOrVector: return "数字或向量";
        case AttrType::ListOrVector: return "向量或数字列表";
    }
    return "?";
}

const AttrTypeInfo* findAttrType(std::string_view path) {
    const std::map<std::string, AttrTypeInfo>& table = attrTypes();
    const auto it = table.find(std::string(path));
    if (it != table.end()) return &it->second;
    // §B3 的命名槽：`value.<名字>`，值都是数字
    if (path.rfind("value.", 0) == 0) {
        static const AttrTypeInfo kNumber{AttrType::Number, nullptr, 0};
        return &kNumber;
    }
    return nullptr;
}

int colorRoleCount() { return len(kColorRoles); }
const char* colorRoleName(int index) { return kColorRoles[index]; }

bool isColorRole(std::string_view name) {
    for (const char* role : kColorRoles) {
        if (name == role) return true;
    }
    return false;
}

const char* staticTypeName(StaticType t) {
    switch (t) {
        case StaticType::Number: return "数字";
        case StaticType::Bool: return "布尔";
        case StaticType::Vector: return "向量";
        case StaticType::Color: return "颜色";
        case StaticType::String: return "字符串";
        case StaticType::Enum: return "枚举";
        case StaticType::Unknown: return "判不出来";
    }
    return "?";
}

StaticType inferExprType(const Expr& e, std::string* enumName, EvalReport& report) {
    Typer typer(report);
    return typer.infer(e, enumName);
}

StaticType staticTypeOfValue(const Value& v) {
    switch (v.kind) {
        case ValueKind::Number: return StaticType::Number;
        case ValueKind::Bool: return StaticType::Bool;
        case ValueKind::Vector: return StaticType::Vector;
        case ValueKind::Color: return StaticType::Color;
        case ValueKind::String: return StaticType::String;
        case ValueKind::Enum:
            // 颜色角色在求值层是枚举（主题在宿主侧，§13.14），但类型上是**颜色**。
            // 表达式那条路已经这么判了（inferExprType），这里必须一致，否则
            // `.paint.color = { @0 bg; @1 fg; }` 这种表会被判成"枚举不是颜色"。
            return isColorRole(v.text) ? StaticType::Color : StaticType::Enum;
    }
    return StaticType::Unknown;
}

}  // namespace v1
}  // namespace mf
