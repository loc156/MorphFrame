// ===========================================================================
// v1_link.cpp —— 链接层：类型表 / 属性表 / 结构规则 / §5.1 审计
// ===========================================================================
//
// 表的来源**只有四个地方**（写完这一层之后，凡是要查"这个属性合不合法"都来这里）：
//   §4   global 的属性（canvas / duration）
//   §9.2 四个几何类型 + line
//   §B1  text
//   §10  group
// 附录 A/B/C/D 里的**语义**规则（"有 width 要有 stroke"、"text|format 二选一"……）
// 单独写成结构检查，不塞进表里 —— 表只回答"有没有这个词"。
// ===========================================================================

#include "scene/v1/v1_link.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <functional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "scene/v1/v1_dump.hpp"   // formatDiagnostic（诊断要带源窗口）
#include "scene/v1/v1_math.hpp"   // math 公式的链接期语法校验
#include "scene/v1/v1_parser.hpp"
#include "scene/v1/v1_table.hpp"
#include "scene/v1/v1_types.hpp"
#include "text_util.hpp"

namespace mf {
namespace v1 {
namespace {

// ---------------------------------------------------------------------------
// 类型分类（§11：区分"不认识"与"认识但未实现"）
// ---------------------------------------------------------------------------
enum class TypeKind : unsigned char { Implemented, Unimplemented, Dead, Unknown };

const char* deadHint(const std::string& name) {
    if (name == "roundrect") return "v1 没有 roundrect：用 rect + .radius（§9.1）";
    if (name == "curve") return "curve 已并入 path（§9.1）";
    if (name == "plot") return "plot 已删除（§9.1）";
    if (name == "grid" || name == "ticks" || name == "dim" || name == "angle")
        return "附录 C：不进核心，用 line / path 手拼（C3 有配方）";
    if (name == "brace") return "附录 C：brace 从来没存在过";
    if (name == "glow") return "glow 已删：用 stack.blur + 同一几何两份（附录 D·D3）";
    return nullptr;
}

const char* unimplementedHint(const std::string& name) {
    if (name == "particles") return "particles 是留词，等 x 层 repeat（附录 D·D5、§13.20）";
    return nullptr;
}

// 留词 + 死词的名字。补全里要看得见它们（写下去会得到上面两条 hint）。
// 只在 reservedTypeWords() 里用；和 hint 函数放在一起，加词时只改这一处。
const char* const kReservedTypes[] = {"particles", "roundrect", "curve", "plot",
                                      "grid",      "ticks",     "dim",   "angle",
                                      "brace",     "glow"};

// ---------------------------------------------------------------------------
// 属性表：类型 → 允许的属性路径
// ---------------------------------------------------------------------------
// "value.*" 是通配：§B3 的 `value.<名字>` 是 N 级路径（§5.1 允许 N 级）。
struct AttrTable {
    std::map<std::string, std::set<std::string>> byType;

    void add(std::string_view type, std::string_view path) {
        byType[std::string(type)].insert(std::string(path));
    }
    void addAll(std::string_view type, const std::vector<std::string_view>& paths) {
        for (std::string_view p : paths) add(type, p);
    }
    const std::set<std::string>* find(std::string_view type) const {
        const auto it = byType.find(std::string(type));
        return it == byType.end() ? nullptr : &it->second;
    }
};

const std::vector<std::string_view>& placeBase() {
    static const std::vector<std::string_view> v = {"place.at", "place.pivot", "place.rot",
                                                    "place.scale"};
    return v;
}

AttrTable buildTable() {
    AttrTable t;
    const std::vector<std::string_view> placeSized = {"place.at", "place.size", "place.pivot",
                                                     "place.rot", "place.scale"};
    const std::vector<std::string_view> gradient = {
        "paint.gradient",       "paint.gradientFrom",   "paint.gradientTo",
        "paint.gradientCenter", "paint.gradientRadius", "paint.gradientUnits"};
    const std::vector<std::string_view> stackDrawable = {
        "stack.alpha", "stack.visible", "stack.layer", "stack.z", "stack.clip", "stack.blur"};
    const std::vector<std::string_view> stackPlain = {"stack.alpha", "stack.visible",
                                                      "stack.layer", "stack.z"};
    const std::vector<std::string_view> strokeCore = {"paint.stroke",  "paint.width",
                                                      "paint.cap",     "paint.join",
                                                      "paint.dash",    "paint.dashOffset"};

    // §4 global
    t.add("global", "canvas");
    t.add("global", "duration");

    // §10 group：没有 size（要盒子放 rect）、没有 clip（无形状）、没有 blur（D1 只做节点级）
    t.addAll("group", placeBase());
    t.addAll("group", stackPlain);

    // §9.2 rect：含 radius（roundrect 并入）
    t.addAll("rect", placeSized);
    t.add("rect", "radius");
    t.add("rect", "paint.color");
    t.add("rect", "paint.color2");
    t.addAll("rect", gradient);
    t.addAll("rect", strokeCore);
    t.addAll("rect", stackDrawable);

    // §9.2 ellipse：同 rect，无 radius
    t.addAll("ellipse", placeSized);
    t.add("ellipse", "paint.color");
    t.add("ellipse", "paint.color2");
    t.addAll("ellipse", gradient);
    t.addAll("ellipse", strokeCore);
    t.addAll("ellipse", stackDrawable);

    // §9.2 line：没有 size / 没有 stroke；有 from / to / progress / arrow
    t.addAll("line", placeBase());
    t.add("line", "place.from");
    t.add("line", "place.to");
    t.add("line", "paint.progress");
    // §9.2（G8 收口后）：line **只有纯色墨**。渐变只给填充（A2），而 line 没有面可填 ——
    // 所以 `paint.color2` / `paint.gradient*` 在 line 上是"不认识的属性"，不是"未实现"。
    t.add("line", "paint.color");
    t.add("line", "paint.width");
    t.add("line", "paint.cap");
    t.add("line", "paint.join");
    t.add("line", "paint.dash");
    t.add("line", "paint.dashOffset");
    t.add("line", "paint.arrow");
    t.add("line", "paint.arrowSize");
    t.addAll("line", stackDrawable);

    // §9.2 path：没有 size（点是局部坐标）；点表 / 点函数二选一
    t.addAll("path", placeBase());
    t.add("path", "points");
    t.add("path", "count");
    t.add("path", "point");
    t.add("path", "closed");
    t.add("path", "smooth");
    t.add("path", "tension");
    // §9.2 的 path 那行把 progress 写成了平铺，但附录 A·A7 明说
    // 「progress 现出现在 line 与 path 两个类型 ⇒ 按 §5.1 必须进组，**暂归 paint**」。
    // 规则 + A7 的说明比 §9.2 行末的一个裸词更有分量，所以这里是 paint.progress。
    t.add("path", "paint.progress");
    t.add("path", "paint.color");
    t.add("path", "paint.color2");
    t.addAll("path", gradient);
    t.addAll("path", strokeCore);
    // 附录 A·A5：箭头给「line 与**开放** path」。§9.2 的 path 那行漏了这两个，
    // 但 §5.1 的分组规则要求 paint.arrow / paint.arrowSize 至少出现在两个类型里
    // —— 收进来之后规则才自洽（审计会证明这一点）。
    t.add("path", "paint.arrow");
    t.add("path", "paint.arrowSize");
    t.addAll("path", stackDrawable);

    // 附录 B·B1 text：只有墨（没有描边 / 宽度 / 渐变），clip 无意义
    t.addAll("text", placeSized);
    t.add("text", "type.font");
    t.add("text", "type.fontSize");
    t.add("text", "type.lineHeight");
    t.add("text", "type.align");
    t.add("text", "type.valign");
    t.add("text", "type.anchor");
    t.add("text", "type.lines");
    t.add("text", "text");
    t.add("text", "format");
    t.add("text", "value");
    t.add("text", "value.*");  // §B3 的命名槽：.value.<名字>
    t.add("text", "paint.color");
    t.add("text", "stack.alpha");
    t.add("text", "stack.visible");
    t.add("text", "stack.layer");
    t.add("text", "stack.z");
    t.add("text", "stack.blur");

    // 附录 B 的 math（窄范围）：一行公式；字体固定 Cambria Math，属性只有布局 / 字号 /
    // 锚点 / 墨 / 常规 stack。没有渐变、描边、size（公式宽度由排版算出来）。
    t.addAll("math", placeBase());
    t.add("math", "type.fontSize");
    t.add("math", "type.anchor");
    t.add("math", "formula");
    t.add("math", "paint.color");
    t.add("math", "stack.alpha");
    t.add("math", "stack.visible");
    t.add("math", "stack.layer");
    t.add("math", "stack.z");
    t.add("math", "stack.blur");

    return t;
}

const AttrTable& table() {
    static const AttrTable t = buildTable();
    return t;
}

bool attrAllowed(const std::set<std::string>& set, const std::string& path) {
    if (set.count(path) != 0) return true;
    // §B3：`.value.<名字>` 是 N 级路径，表里用 value.* 通配
    if (set.count("value.*") != 0 && path.rfind("value.", 0) == 0) return true;
    return false;
}

// ---------------------------------------------------------------------------
// 小工具
// ---------------------------------------------------------------------------
std::string joinTypes(const std::set<std::string>& types) {
    std::string s;
    for (const std::string& t : types) {
        if (!s.empty()) s += "、";
        s += t;
    }
    return s;
}

// 值是不是一个裸标识符（枚举写法的样子）。不做求值，只认"作者写的是一个名字"。
const std::string* identValue(const Attr& a) {
    if (a.value.kind != ValueSource::Kind::Expr) return nullptr;
    const Expr* e = a.value.expr.get();
    if (e == nullptr || e->kind != ExprKind::Ident) return nullptr;
    return &e->text;
}

// §11 之外的"说人话"提示：名字合法但在这个类型上没意义时，直接告诉他该用什么。
std::string attrHint(const std::string& type, const std::string& path) {
    if (type == "group" && path == "place.size")
        return "group 没有 size（§10：要盒子就放一个 rect）";
    if (type == "group" && path == "stack.clip")
        return "group 没有形状，当不了裁剪载体（§10：clip 的载体是 rect / path）";
    if (type == "group" && path == "stack.blur")
        return "模糊只做节点级，不做组级（附录 D·D1）";
    if (type == "path" && path == "place.size")
        return "path 没有 size：它的点是局部坐标（§9.2）";
    if (type == "path" && path == "progress")
        return "path 的 progress 也在 paint 组里：写 .paint.progress（§5.1、附录 A·A7）";
    if (type == "ellipse" && path == "radius")
        return "ellipse 没有 radius：圆 = size 两分量相等（§9.1）";
    if (type == "line" && path == "paint.stroke")
        return "line 没有 stroke：它自己的墨就是 paint.color（附录 A·A7）";
    if (type == "line" && (path == "paint.color2" || path.rfind("paint.gradient", 0) == 0))
        return "line 没有填充，而渐变只给填充（附录 A·A2）；线的渐变不存在，要渐变就画一条 path";
    if (type == "text" && (path == "paint.stroke" || path == "paint.width" ||
                           path.rfind("paint.gradient", 0) == 0))
        return "文字只有墨：没有描边、没有宽度、没有渐变（附录 B·B1）";
    if (type == "text" && path == "stack.clip")
        return "文字没有子节点，clip 没有意义（附录 B·B1）";
    if (path == "stack.bleed") return "bleed 已删除（附录 A·A6）";
    if (path.rfind("stack.mask", 0) == 0 || path == "mask") return "mask 不做（§10、§12）";
    return std::string();
}

// ---------------------------------------------------------------------------
// 链接
// ---------------------------------------------------------------------------
struct Linker {
    LinkResult& out;
    const Node* currentNode_ = nullptr;

    std::string withOrigin(std::string msg) const {
        if (currentNode_ != nullptr && !currentNode_->origin.empty()) {
            msg += "（" + currentNode_->origin + "）";
        }
        return msg;
    }

    void error(int line, int col, std::string msg) {
        out.diags.push_back(
            Diagnostic{Severity::Error, line, col, withOrigin(std::move(msg))});
    }
    void note(int line, int col, std::string msg) {
        out.diags.push_back(
            Diagnostic{Severity::Note, line, col, withOrigin(std::move(msg))});
    }

    void countType(const std::string& type) {
        for (auto& kv : out.typeCounts) {
            if (kv.first == type) {
                ++kv.second;
                return;
            }
        }
        out.typeCounts.emplace_back(type, 1);
    }

    void linkNode(const Node& n, int depth) {
        (void)depth;
        const Node* saved = currentNode_;
        currentNode_ = &n;
        ++out.stats.nodes;
        countType(n.type);

        const std::set<std::string>* allowed = table().find(n.type);
        TypeKind kind = TypeKind::Unknown;
        if (allowed != nullptr) {
            kind = TypeKind::Implemented;
        } else if (unimplementedHint(n.type) != nullptr) {
            kind = TypeKind::Unimplemented;
        } else if (deadHint(n.type) != nullptr) {
            kind = TypeKind::Dead;
        }

        if (kind == TypeKind::Unimplemented) {
            ++out.stats.unimplementedTypes;
            note(n.line, n.col, "节点类型 " + n.type + " 认识但未实现：" +
                                    unimplementedHint(n.type));
        } else if (kind == TypeKind::Dead) {
            ++out.stats.unknownTypes;
            error(n.line, n.col, "不认识的节点类型 " + n.type + "（这是 v1 删掉的词）：" +
                                     deadHint(n.type));
        } else if (kind == TypeKind::Unknown) {
            ++out.stats.unknownTypes;
            error(n.line, n.col, "不认识的节点类型 " + n.type);
        }

        if (allowed != nullptr) {
            checkAttrs(n, *allowed);
            checkRules(n, *allowed);
            checkValueTypes(n, *allowed);
            checkScopedNames(n);
        } else {
            // 类型不认识 / 未实现 —— 属性没法判，但也别把它们从计数里漏掉
            out.stats.attrs += static_cast<int>(n.attrs.size());
            out.stats.attrsUnchecked += static_cast<int>(n.attrs.size());
        }

        for (const NodePtr& child : n.children) linkNode(*child, depth + 1);
        currentNode_ = saved;
    }

    // 作用域内建值（§9.3 的 i/u、§13.11 的 len/head）只在特定位置有意义。
    // 求值层当然也会拦，但 `--check` 是写场景的人第一道闸 —— 这里先抓一遍。
    void checkScopedNames(const Node& n) {
        const bool geomNode = (n.type == "path" || n.type == "line");
        for (const Attr& a : n.attrs) {
            const bool pointAttr = (a.path.size() == 1 && a.path[0] == "point");
            // §13.11：len/head 是**由这条路径的几何算出来的**，所以只在 paint.* 里
            // 有定义；写在 place.* / points / count / point / closed 等几何属性里
            // 会循环（也算不出来）。以前 link 只按"节点类型"放行，求值到那里会把
            // len 当枚举值，报一句看不懂的类型错。
            const bool paintAttr = !a.path.empty() && a.path[0] == "paint";
            scanNames(a.value, [&](const Expr& e) {
                if (e.kind != ExprKind::Ident) return;
                const std::string& name = e.text;
                if ((name == "i" || name == "u") && !pointAttr) {
                    error(e.line, e.col,
                          "\"" + name + "\" 只在 .point 的值里有意义（§9.3：i 是序号、u 是 i/(count-1)）");
                }
                if (name == "len" || name == "head") {
                    if (!geomNode) {
                        error(e.line, e.col,
                              "\"" + name + "\" 只在 path / line 的 paint.* 属性值里有意义"
                              "（§13.11：它们是这条路径的弧长）");
                    } else if (!paintAttr) {
                        error(e.line, e.col,
                              "\"" + name + "\" 只能在 path / line 的 paint.* 属性值里用"
                              "（§13.11：len 本身就是由点/形状算出来的，写在几何属性里会循环）");
                    }
                }
            });
        }
    }

    static void scanNames(const ValueSource& v, const std::function<void(const Expr&)>& fn) {
        if (v.kind == ValueSource::Kind::Expr && v.expr) {
            scanExpr(*v.expr, fn);
        } else if (v.kind == ValueSource::Kind::List) {
            for (const ExprPtr& item : v.items) {
                if (item) scanExpr(*item, fn);
            }
        } else {
            for (const Key& k : v.keys) {
                if (k.time) scanExpr(*k.time, fn);
                if (k.value) scanExpr(*k.value, fn);
                if (k.over) scanExpr(*k.over, fn);
            }
        }
    }

    static void scanExpr(const Expr& e, const std::function<void(const Expr&)>& fn) {
        fn(e);
        if (e.a) scanExpr(*e.a, fn);
        if (e.b) scanExpr(*e.b, fn);
        for (const ExprPtr& arg : e.args) {
            if (arg) scanExpr(*arg, fn);
        }
    }
    void checkAttrs(const Node& n, const std::set<std::string>& allowed) {
        for (const Attr& a : n.attrs) {
            ++out.stats.attrs;
            const std::string path = a.pathText();
            if (attrAllowed(allowed, path)) {
                ++out.stats.attrsKnown;
                // 值层面只有两条 §11 明文要求的留词，不求值也能判（作者写的是一个裸名字）
                if (path == "paint.gradient") {
                    const std::string* v = identValue(a);
                    if (v != nullptr && *v == "conic") {
                        note(a.line, a.col,
                             "gradient = conic 认识但未实现（§13.12：词已留）");
                    }
                } else if (path == "paint.arrow") {
                    const std::string* v = identValue(a);
                    if (v != nullptr && *v == "triangle") {
                        note(a.line, a.col,
                             "arrow = triangle 认识但未实现（附录 A·A5：只做 V 线）");
                    }
                }
                continue;
            }
            ++out.stats.attrsUnknown;
            std::string msg = "不认识的属性 ." + path + "（" + n.type + " 没有它）";
            const std::string hint = attrHint(n.type, path);
            if (!hint.empty()) msg += "——" + hint;
            error(a.line, a.col, msg);
        }
    }

    // ---------------------------------------------------------------------
    // §5.2 的属性值类型 + §6 的帧表折叠
    // ---------------------------------------------------------------------
    void copyIssues(const EvalReport& rep) {
        for (const EvalIssue& it : rep.issues) {
            out.diags.push_back(Diagnostic{Severity::Error, it.line, it.col,
                                           withOrigin(it.message)});
        }
    }

    static bool wordIn(const AttrTypeInfo& info, const std::string& word) {
        for (int i = 0; i < info.wordCount; ++i) {
            if (word == info.words[i]) return true;
        }
        return false;
    }

    static std::string wordsText(const AttrTypeInfo& info) {
        std::string s;
        for (int i = 0; i < info.wordCount; ++i) {
            if (i > 0) s += " / ";
            s += info.words[i];
        }
        return s;
    }

    static bool typeMatches(const AttrTypeInfo& info, StaticType t) {
        switch (info.type) {
            case AttrType::Number: return t == StaticType::Number;
            case AttrType::Vector: return t == StaticType::Vector;
            case AttrType::Color: return t == StaticType::Color;
            case AttrType::String: return t == StaticType::String;
            case AttrType::Enum: return t == StaticType::Enum;
            case AttrType::NumberOrVector:
                return t == StaticType::Number || t == StaticType::Vector;
            case AttrType::ListOfVector: return false;  // 表达式不是列表
            case AttrType::ListOrVector: return t == StaticType::Vector;  // 表达式只能给向量
        }
        return false;
    }

    void checkType(const Attr& a, const AttrTypeInfo& info, StaticType t,
                   const std::string& enumName) {
        if (t == StaticType::Unknown) return;  // 判不出来就不说话（保守，留给求值期）
        if (!typeMatches(info, t)) {
            std::string msg = "属性 ." + a.pathText() + " 要" + attrTypeName(info.type) +
                              "，这里是" + staticTypeName(t) + "（§5.2）";
            if (t == StaticType::Bool) {
                msg += "；布尔不是属性类型（§7.1），要写 if(条件, 甲, 乙)";
            }
            if (info.type == AttrType::ListOfVector) msg += "；列表要写在 [ ] 里（§9.3）";
            error(a.line, a.col, std::move(msg));
            return;
        }
        if (info.type == AttrType::Enum && !enumName.empty() && !wordIn(info, enumName)) {
            error(a.line, a.col, "不认识的值 " + enumName + "：." + a.pathText() + " 只收 " +
                                     wordsText(info) + "（§5.2）");
        }
    }

    void checkValueTypes(const Node& n, const std::set<std::string>& allowed) {
        for (const Attr& a : n.attrs) {
            const std::string path = a.pathText();
            if (!attrAllowed(allowed, path)) continue;  // 不认识的属性上面已经报过
            const AttrTypeInfo* info = findAttrType(path);
            if (info == nullptr) continue;  // 没登记类型（不该发生，但别硬报）

            switch (a.value.kind) {
                case ValueSource::Kind::Expr: {
                    EvalReport rep;
                    std::string enumName;
                    const StaticType t = inferExprType(*a.value.expr, &enumName, rep);
                    copyIssues(rep);
                    checkType(a, *info, t, enumName);
                    break;
                }
                case ValueSource::Kind::List: {
                    if (info->type == AttrType::ListOrVector) {
                        // §13.10：dash 的列表是交替长度，每一项都得是数字
                        for (const ExprPtr& item : a.value.items) {
                            EvalReport rep;
                            std::string enumName;
                            const StaticType it = inferExprType(*item, &enumName, rep);
                            copyIssues(rep);
                            if (it != StaticType::Number && it != StaticType::Unknown) {
                                error(item->line, item->col,
                                      "dash 列表里每一项要是数字（§13.10）");
                            }
                        }
                        if ((a.value.items.size() % 2) != 0) {
                            error(a.line, a.col,
                                  "dash 图案要有偶数个长度（画/空交替，§13.10）");
                        }
                        break;
                    }
                    if (info->type != AttrType::ListOfVector) {
                        error(a.line, a.col, "属性 ." + path + " 要" + attrTypeName(info->type) +
                                                 "，给的是列表（§5.2）");
                        break;
                    }
                    for (const ExprPtr& item : a.value.items) {
                        EvalReport rep;
                        std::string enumName;
                        const StaticType t = inferExprType(*item, &enumName, rep);
                        copyIssues(rep);
                        if (t != StaticType::Vector && t != StaticType::Unknown) {
                            error(item->line, item->col,
                                  std::string("列表的每一项要是向量，这里是") +
                                      staticTypeName(t) + "（§9.3）");
                        }
                    }
                    break;
                }
                case ValueSource::Kind::Table: {
                    ++out.stats.tables;
                    FrameTable folded;
                    EvalReport rep;
                    buildFrameTable(a.value, folded, rep);
                    copyIssues(rep);
                    if (folded.keys.empty()) break;
                    // 类型用**第一个键**判（表内部已经保证键值类型一致，§6）
                    const StaticType t = staticTypeOfValue(folded.keys.front().value);
                    checkType(a, *info, t, std::string());
                    // 枚举表的每一个键都要在词表里，不只第一个
                    if (info->type == AttrType::Enum && t == StaticType::Enum) {
                        for (const TableKey& k : folded.keys) {
                            if (k.value.isEnum() && !wordIn(*info, k.value.text)) {
                                error(k.line, k.col, "不认识的值 " + k.value.text + "：." + path +
                                                         " 只收 " + wordsText(*info) + "（§5.2）");
                            }
                        }
                    }
                    break;
                }
            }
        }
    }

    // 附录 A·A2 的三条报错里**能静态判**的部分：
    //   · 选了渐变却没给几何（linear 要 from+to，radial 要 center+radius）
    //   · 给了 color2 却没有模式
    //   · 纯色状态下手了渐变几何属性
    // `gradient` 的值是动态表达式时链接期判不了，留给求值期（那一层也有同样的检查）。
    void checkGradient(const Node& n) {
        const Attr* mode = n.findAttr("paint.gradient");
        const Attr* color2 = n.findAttr("paint.color2");
        const Attr* from = n.findAttr("paint.gradientFrom");
        const Attr* to = n.findAttr("paint.gradientTo");
        const Attr* center = n.findAttr("paint.gradientCenter");
        const Attr* radius = n.findAttr("paint.gradientRadius");
        const Attr* units = n.findAttr("paint.gradientUnits");
        const Attr* geoms[] = {from, to, center, radius, units};

        auto complainStray = [&](const char* why) {
            if (color2 != nullptr) {
                error(color2->line, color2->col,
                      std::string("给了 paint.color2 却没有渐变：") + why + "（附录 A·A2）");
            }
            for (const Attr* a : geoms) {
                if (a == nullptr) continue;
                error(a->line, a->col,
                      std::string("没有渐变却给了渐变几何属性：") + why + "（附录 A·A2）");
            }
        };

        if (mode == nullptr) {
            complainStray("没有 paint.gradient");
            return;
        }
        const std::string* value = identValue(*mode);
        if (value == nullptr) return;  // 动态值：链接期判不了

        if (*value == "none") {
            complainStray("paint.gradient = none");
            return;
        }
        if (*value == "linear") {
            if (from == nullptr || to == nullptr) {
                error(mode->line, mode->col,
                      "linear 渐变要 paint.gradientFrom 和 paint.gradientTo 两个点（附录 A·A2）");
            }
            return;
        }
        if (*value == "radial") {
            if (center == nullptr || radius == nullptr) {
                error(mode->line, mode->col,
                      "radial 渐变要 paint.gradientCenter 和 paint.gradientRadius（附录 A·A2）");
            }
            return;
        }
        // conic：留词，链接期已经在别处报"未实现"
    }
    // 不需要求值的结构规则（都出自附录 A / B 的"报错"清单）
    void checkRules(const Node& n, const std::set<std::string>& allowed) {        const bool isFace = (n.type == "rect" || n.type == "ellipse" || n.type == "path");
        const bool canStroke = allowed.count("paint.stroke") != 0;
        const Attr* color = n.findAttr("paint.color");
        const Attr* stroke = n.findAttr("paint.stroke");

        // 附录 A·A2：面形既无 color 又无 stroke = 错误
        if (isFace && color == nullptr && stroke == nullptr) {
            error(n.line, n.col,
                  std::string("面形 ") + n.type + " 既没有 paint.color 也没有 paint.stroke，"
                  "那就什么都画不出来（附录 A·A2）");
        }
        // 附录 A·A3：有 width 无 stroke；dash / arrow 却既无 color 又无 stroke
        if (canStroke && n.findAttr("paint.width") != nullptr && stroke == nullptr) {
            const Attr* w = n.findAttr("paint.width");
            error(w->line, w->col, "有 paint.width 却没有 paint.stroke（附录 A·A3）");
        }
        for (const char* name : {"paint.dash", "paint.arrow"}) {
            const Attr* a = n.findAttr(name);
            if (a != nullptr && color == nullptr && stroke == nullptr) {
                error(a->line, a->col,
                      std::string("有 ") + name + " 却既没有 paint.color 也没有 paint.stroke"
                      "（附录 A·A3）");
            }
        }
        // 附录 A·A2 的三条报错（能静态判的部分）
        if (n.type == "rect" || n.type == "ellipse" || n.type == "path") checkGradient(n);
        // 附录 B·B2·5：valign 没给 size = 报错（有属性、没作用对象）
        if (n.type == "text") {
            // 附录 B·B3：`{t}` / `{frame}` / `{fps}` 是内置槽，优先级最高；
            // `.value.t` 这类同名的命名槽永远轮不到，按规格应当报错，不是静默忽略。
            for (const char* name : {"t", "frame", "fps"}) {
                const std::string path = std::string("value.") + name;
                if (const Attr* a = n.findAttr(path)) {
                    error(a->line, a->col,
                          "内置模板槽 {" + std::string(name) +
                              "} 优先；.value." + name + " 永远用不到（附录 B·B3）");
                }
            }
            const Attr* valign = n.findAttr("type.valign");
            if (valign != nullptr && n.findAttr("place.size") == nullptr) {
                error(valign->line, valign->col,
                      "type.valign 没有 place.size 就没有作用对象（附录 B·B2 第 5 条）");
            }
            // 附录 B·B1：text 与 format 二选一
            const Attr* textAttr = n.findAttr("text");
            const Attr* fmt = n.findAttr("format");
            if (textAttr != nullptr && fmt != nullptr) {
                error(fmt->line, fmt->col, "text 与 format 二选一，不能都给（附录 B·B1）");
            }
            // 附录 A·A2：文字没有默认色；两样都没有就什么都画不出来（静态可判）。
            if (color == nullptr) {
                error(n.line, n.col,
                      "text 没有 paint.color（附录 A·A2：文字无默认色，不按类型给默认值）");
            }
            if (textAttr == nullptr && fmt == nullptr) {
                error(n.line, n.col,
                      "text 既没有 .text 也没有 .format（附录 B·B1：二选一，且必须有一个）");
            }
        }
        if (n.type == "math") {
            const Attr* formula = n.findAttr("formula");
            if (formula == nullptr) {
                error(n.line, n.col, "math 没有 .formula（公式字符串是唯一内容）");
            } else if (formula->value.kind == ValueSource::Kind::Expr && formula->value.expr &&
                       formula->value.expr->kind == ExprKind::String) {
                std::string mathError;
                if (!math::validateFormula(formula->value.expr->text, mathError)) {
                    error(formula->line, formula->col, "math 公式语法错误：" + mathError);
                }
            }
            if (n.findAttr("paint.color") == nullptr) {
                error(n.line, n.col,
                      "math 没有 paint.color（文字无默认色，不按类型给默认值）");
            }
        }
        // 附录 A·A7：line 的 color 就是它的墨；没有 color 就没有可画的东西。
        if (n.type == "line" && color == nullptr) {
            error(n.line, n.col,
                  "line 没有 paint.color 就没有墨（附录 A·A7：line 的 color 就是它的墨）");
        }
        // §9.2：rect / ellipse 是「盒子」，没有 place.size 画不出盒子。
        if ((n.type == "rect" || n.type == "ellipse") && n.findAttr("place.size") == nullptr) {
            error(n.line, n.col, n.type + " 没有 place.size，画不出盒子（§9.2）");
        }
        // §10：clip 载体是「有形状的节点」（rect / ellipse / path）。
        // line 只有一条线、没有面积；以前 link 放过去，求值层静默不裁子节点。
        if (n.type == "line") {
            if (const Attr* clip = n.findAttr("stack.clip")) {
                error(clip->line, clip->col,
                      "line 没有面积，当不了裁剪载体（§10：载体是 rect / ellipse / path）");
            }
        }
        // §9.3：点表（.points）与点函数（.count + .point）互斥，而且必须成对出现
        if (n.type == "path") {
            const Attr* points = n.findAttr("points");
            const Attr* count = n.findAttr("count");
            const Attr* point = n.findAttr("point");
            if (points != nullptr && (count != nullptr || point != nullptr)) {
                const Attr* other = count != nullptr ? count : point;
                error(other->line, other->col,
                      "points 与 count/point 互斥：一个是「我知道这些点」，一个是一条规则（§9.3）");
            }
            if (points == nullptr) {
                if (point != nullptr && count == nullptr) {
                    error(point->line, point->col, ".point 要配 .count（§9.3：点数得说清楚）");
                }
                if (count != nullptr && point == nullptr) {
                    error(count->line, count->col, ".count 要配 .point（§9.3：没有点的规则画不出路径）");
                }
                if (point == nullptr && count == nullptr) {
                    error(n.line, n.col,
                          "path 既没有 .points 也没有 .count + .point（§9.3：路径没有点可画）");
                }
            }
        }
    }
};

}  // namespace

const char* severityName(Severity s) {
    switch (s) {
        case Severity::Error: return "错误";
        case Severity::Note: return "未实现";
    }
    return "?";
}

bool linkScene(const Scene& scene, LinkResult& out) {
    out = LinkResult{};
    Linker linker{out};
    for (const NodePtr& n : scene.nodes) linker.linkNode(*n, 0);

    for (const Diagnostic& d : out.diags) {
        if (d.severity == Severity::Error) ++out.stats.errors;
        if (d.severity == Severity::Note) ++out.stats.notes;
    }
    return out.stats.errors == 0;
}

// ---------------------------------------------------------------------------
// 只读名字表（编辑器补全用）：就是上面那两张表本身
// ---------------------------------------------------------------------------
void implementedTypeWords(std::vector<std::string>& out) {
    out.clear();
    for (const auto& kv : table().byType) out.push_back(kv.first);  // std::map：按字母序，稳定
}

void reservedTypeWords(std::vector<std::string>& out) {
    out.clear();
    for (const char* name : kReservedTypes) {
        // 万一哪个词以后真实现了（进了属性表），就别再把它列成「留词」
        if (table().find(name) == nullptr) out.emplace_back(name);
    }
}

bool attrPathsOfType(std::string_view type, std::vector<std::string>& out) {
    out.clear();
    const std::set<std::string>* allowed = table().find(type);
    if (allowed == nullptr) return false;
    for (const std::string& path : *allowed) {
        // `value.*` 是 §B3 的 N 级通配，不是一条真能写的路径 —— 补全里不列
        if (path.find('*') != std::string::npos) continue;
        out.push_back(path);
    }
    return true;
}

void attrPathsOfAllTypes(std::vector<std::string>& out) {
    out.clear();
    std::set<std::string> all;
    for (const auto& kv : table().byType) {
        for (const std::string& path : kv.second) {
            if (path.find('*') != std::string::npos) continue;
            all.insert(path);
        }
    }
    out.assign(all.begin(), all.end());
}

std::string formatLinkReport(const LinkResult& result, const std::string& path,
                             const std::string* source) {
    std::string out = "# 链接 " + path + "\n";

    out += "节点 " + std::to_string(result.stats.nodes) + "（";
    for (std::size_t i = 0; i < result.typeCounts.size(); ++i) {
        if (i > 0) out += "、";
        out += result.typeCounts[i].first;
        const int n = result.typeCounts[i].second;
        if (n > 1) out += " " + std::to_string(n);
    }
    if (result.typeCounts.empty()) out += "空";
    out += "）\n";

    out += "属性 " + std::to_string(result.stats.attrs) + " 条（认识 " +
           std::to_string(result.stats.attrsKnown) + "、不认识 " +
           std::to_string(result.stats.attrsUnknown) + "）";
    if (result.stats.attrsUnchecked > 0) {
        out += "，另有 " + std::to_string(result.stats.attrsUnchecked) +
               " 条所在类型不认识、没查";
    }
    out += "\n";
    out += "帧表 " + std::to_string(result.stats.tables) + " 张已折叠\n";
    out += "错误 " + std::to_string(result.stats.errors) + "、未实现 " +
           std::to_string(result.stats.notes) + "\n";

    // 诊断按行列排序：几轮检查各扫一遍同一批属性，不排一下会按"检查顺序"输出，读着像乱码
    std::vector<Diagnostic> ordered = result.diags;
    std::stable_sort(ordered.begin(), ordered.end(), [](const Diagnostic& a, const Diagnostic& b) {
        if (a.line != b.line) return a.line < b.line;
        return a.col < b.col;
    });

    for (const Diagnostic& d : ordered) {
        if (source != nullptr) {
            out += "\n";
            out += formatDiagnostic(path, *source, d.line, d.col,
                                    std::string(severityName(d.severity)) + "：" + d.message);
        } else {
            out += path + ":" + std::to_string(d.line) + ":" + std::to_string(d.col) + "：" +
                   severityName(d.severity) + "：" + d.message + "\n";
        }
    }
    return out;
}

bool linkSceneFile(const std::string& pathUtf8, std::string& outText) {
    // 读文件 / 剥 BOM / 解析 —— 和 --ast 走同一条路，避免两边对不上
    std::string source;
    std::string readError;
    if (!loadSceneSource(pathUtf8, source, readError)) {
        outText = readError + "\n";
        return false;
    }

    Scene scene;
    ParseError perr;
    if (!parseScene(source, scene, perr)) {
        outText = formatDiagnostic(pathUtf8, source, perr.line, perr.col, perr.message);
        return false;
    }

    LinkResult result;
    const bool ok = linkScene(scene, result);
    outText = formatLinkReport(result, pathUtf8, &source);
    return ok;
}

std::vector<std::string> auditGroupingRule() {
    struct Info {
        std::set<std::string> types;
        bool grouped = false;
        bool flat = false;
    };
    std::map<std::string, Info> byName;

    for (const auto& [type, paths] : table().byType) {
        for (const std::string& p : paths) {
            if (p == "value.*") continue;  // 通配不是属性名
            const std::size_t dot = p.rfind('.');
            const std::string name = (dot == std::string::npos) ? p : p.substr(dot + 1);
            Info& info = byName[name];
            info.types.insert(type);
            if (dot == std::string::npos) {
                info.flat = true;
            } else {
                info.grouped = true;
            }
        }
    }

    std::vector<std::string> out;
    for (const auto& [name, info] : byName) {
        const bool shouldGroup = info.types.size() >= 2;
        if (shouldGroup && !info.grouped) {
            out.push_back(name + "：出现在 " + std::to_string(info.types.size()) + " 个类型（" +
                          joinTypes(info.types) + "），按 §5.1 应进组，表里却是平铺");
        } else if (shouldGroup && info.flat) {
            out.push_back(name + "：既平铺又进组（" + joinTypes(info.types) + "）");
        } else if (!shouldGroup && info.grouped) {
            out.push_back(name + "：只在 " + joinTypes(info.types) +
                          " 出现，按 §5.1 应平铺，表里却进了组");
        }
    }
    return out;
}

}  // namespace v1
}  // namespace mf
