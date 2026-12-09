#pragma once

// ===========================================================================
// v1_ast.hpp —— `.mfscene` **v1** 的语法树（只是数据，没有任何语义）
// ===========================================================================
//
// 这一层对应 design\mfscene-v1.md 的 §3（节点）、§5（属性与值源）、§6（帧表）、§7（表达式）。
// **这里没有类型表、没有属性表、没有默认值** —— 那些都在链接期（§3：解析不依赖属性表）。
// 所以本文件里出现的一切都只是"作者写了什么"，不是"它合不合法"。
//
// 一个刻意的取舍：属性与子节点分别存两个 vector。
// §3 允许两者混排（解析必须接受），但顺序对属性没有意义、对子节点才有意义
// （§10：同 layer 同 z 按**先序声明**），所以拆开存反而让顺序语义更清楚。
// ===========================================================================

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace mf {
namespace v1 {

// ---------------------------------------------------------------------------
// 表达式（§7）
// ---------------------------------------------------------------------------
enum class ExprKind : unsigned char {
    Number,  // 数字字面量（文本里怎么写的就怎么记，`1E-6` 不重新格式化）
    String,  // 字符串字面量（已解码转义）
    Ident,   // 名字：t / pi / accent / on / monochrome… 语义全靠链接期，这里一视同仁
    Call,    // 函数调用：sin(x) / rgba(...) / if(...) / mix(...)
    Vector,  // (x, y)
    Field,   // a.x / a.y
    Unary,   // -a / +a / not a
    Binary   // a + b、a < b、a and b ……
};

enum class BinOp : unsigned char {
    Add, Sub, Mul, Div, Mod, Pow,          // 算术（§7.2）
    Lt, Le, Gt, Ge, Eq, Ne,                // 比较（不连写）
    And, Or                                // 逻辑
};

enum class UnOp : unsigned char { Neg, Pos, Not };

// 取分量：向量用 X/Y，颜色用 R/G/B/A（§13.13：**不统一底层表示**，各取各的）
enum class FieldAxis : unsigned char { X, Y, R, G, B, A };

struct Expr;
using ExprPtr = std::unique_ptr<Expr>;

struct Expr {
    ExprKind kind = ExprKind::Number;
    int line = 0;
    int col = 0;

    std::string text;   // Number: 原始字面量；String: 值；Ident/Call: 名字
    double number = 0.0;

    BinOp binOp = BinOp::Add;
    UnOp unOp = UnOp::Neg;
    FieldAxis axis = FieldAxis::X;

    std::vector<ExprPtr> args;  // Call 的实参 / Vector 的两个分量
    ExprPtr a;                  // Unary 的操作数 / Binary 的左边
    ExprPtr b;                  // Binary 的右边
};

const char* binOpSymbol(BinOp op);
const char* unOpName(UnOp op);

// ---------------------------------------------------------------------------
// 帧表（§6）
// ---------------------------------------------------------------------------
enum class Easing : unsigned char { None, Linear, EaseIn, EaseOut, EaseInOut };

// 缓动是**枚举值**不是关键字（§6），写的名字必须是这四个之一。
// 只做名字→枚举的映射；"不可插值类型写缓动 = 报错" 是链接期/求值期的事。
bool easingFromName(std::string_view name, Easing& out);
const char* easingName(Easing e);

struct Key {
    ExprPtr time;    // 键时间（秒）。§6：只收数字字面量，或 `@(表达式)`
    ExprPtr value;   // 键值
    ExprPtr over;    // 可选：`over 时长`
    Easing easing = Easing::None;
    int line = 0;
    int col = 0;
};

// ---------------------------------------------------------------------------
// 值源（§5）：常量/表达式 ｜ 帧表
// ---------------------------------------------------------------------------
// 语法上只有三种形状：`=` 后面是 `{ … }` 就是帧表、是 `[ … ]` 就是列表、否则是一个表达式
// （常量也是表达式 —— `6`、`(1920, 1080)`、`accent` 都是表达式的一种写法）。
//
// 名字叫 **ValueSource（值源）** 而不是 Value，是为了跟求值层的 `Value`（§7.1 的运行时值）
// 分开：这一层只是"作者写了什么形状"，求值层才有"算出来是多少"。
// §5 用的词本来就是"值源 = 常量 ｜ 表达式 ｜ 帧表"。
//
// 列表只在这里出现：§9.3 的点表 `.points = [ (x,y), … ]`。
// **表达式里没有列表**（§12），所以 `[` 只可能出现在属性值的最外层。
struct ValueSource {
    enum class Kind : unsigned char { Expr, Table, List };

    Kind kind = Kind::Expr;
    ExprPtr expr;                // Kind::Expr
    std::vector<Key> keys;       // Kind::Table
    std::vector<ExprPtr> items;  // Kind::List
    int line = 0;
    int col = 0;
};

// ---------------------------------------------------------------------------
// 属性（§5）：`.路径 = 值源`，路径允许 N 级
// ---------------------------------------------------------------------------
struct Attr {
    std::vector<std::string> path;  // `.place.at` → {"place", "at"}
    ValueSource value;
    int line = 0;  // 指向属名的那个 `.`
    int col = 0;
    // x 层专用的来源注记（例如 "repeat 第 2 轮，i=1"）；m 里恒为空。
    // 只用于诊断，不参与链接 / 求值 / 渲染。
    std::string origin;

    std::string pathText() const;  // ".place.at"
};

// ---------------------------------------------------------------------------
// 节点（§3）：`类型词 [名字] { 属性* 子节点* }`
// ---------------------------------------------------------------------------
struct Node;
using NodePtr = std::unique_ptr<Node>;

struct Node {
    std::string type;  // 类型词（"global" / "group" / "rect" …；**解析期不校验**）
    std::string name;  // 可选
    std::vector<Attr> attrs;
    std::vector<NodePtr> children;
    int line = 0;
    int col = 0;
    // 同 Attr::origin：x 的 repeat / 模板展开注记；m 里恒为空。
    std::string origin;

    const Attr* findAttr(std::string_view pathText) const;
};

// ---------------------------------------------------------------------------
// 一整个文件
// ---------------------------------------------------------------------------
struct Scene {
    std::vector<NodePtr> nodes;

    // 统计，给 --ast 的标题行和以后的体检用
    int countNodes() const;
    int countAttrs() const;
    int countTables() const;
};

// ---------------------------------------------------------------------------
// 按名定位节点（§4 的默认名规则）
// ---------------------------------------------------------------------------
// §4：**匿名 `global` 的默认名就是 `global`** —— 节点树 / 补全 / `--set-value global.canvas`
// 全靠这一条。名字是"作者写了什么"以外的唯一默认值，所以解析层**不往 AST 里填它**
// （`--ast` 打的仍然是作者写的东西），改成按名定位的地方统一走下面两个函数。
//
// 显式给了名字的 `global`（`global scene { … }`）就按那个名字找，`global` 不再是它的名字。
std::string_view nodeRefName(const Node& n);  // 匿名非 global 节点 → 空串

// 前序找（含自己 / 含整棵子树）。找不到返回 nullptr。
const Node* findNodeByName(const Node& root, std::string_view name);
const Node* findNodeByName(const Scene& scene, std::string_view name);

}  // namespace v1
}  // namespace mf
