#pragma once

// ===========================================================================
// v1_value.hpp —— v1 表达式的**值**（design\mfscene-v1.md §7.1）
// ===========================================================================
//
// 只有五种值，没有第六种：
//
//   数字   double
//   布尔   bool            —— **只存在于表达式内部**，不设 bool 属性
//   向量   (x, y)          —— 两个分量都能被 `.x` / `.y` 取出来
//   颜色   sRGB、非预乘、0..1 —— **可构造、不可分解**（拿不到分量、不能比较、不能加减）
//   字符串 无运算（动态文字交给 text 模板）
//   枚举   只能被 if 选中（`left` / `mono` / `on` / `easeOut` …）
//
// 这里刻意**没有**的东西：颜色分量（§12 不做）、bool 字面量（§7.4）、
// 字符串运算（§12）、颜色算术（§12）。少了它们，值层就不会偷偷长出规格外的能力。
// ===========================================================================

#include <string>

namespace mf {
namespace v1 {

struct Vec2 {
    double x = 0.0;
    double y = 0.0;
};

// sRGB、非预乘、0..1。**0..255 只是 rgba() 字面量的刻度**，不是存储单位（§8）。
struct Rgba {
    double r = 0.0;
    double g = 0.0;
    double b = 0.0;
    double a = 1.0;
};

enum class ValueKind : unsigned char {
    Number,
    Bool,
    Vector,
    Color,
    String,
    Enum
};

const char* valueKindName(ValueKind k);

struct Value {
    ValueKind kind = ValueKind::Number;
    double number = 0.0;   // Number（NaN 是合法的：§7.4 定义域错误就求值成 NaN）
    bool boolean = false;  // Bool
    Vec2 vec;              // Vector
    Rgba color;            // Color
    std::string text;      // String 的内容 / Enum 的名字

    bool isNumber() const { return kind == ValueKind::Number; }
    bool isBool() const { return kind == ValueKind::Bool; }
    bool isVector() const { return kind == ValueKind::Vector; }
    bool isColor() const { return kind == ValueKind::Color; }
    bool isString() const { return kind == ValueKind::String; }
    bool isEnum() const { return kind == ValueKind::Enum; }

    // §6：能插值的只有数字 / 向量 / 颜色；枚举 / 字符串在键处阶跃。
    bool interpolable() const { return isNumber() || isVector() || isColor(); }
};

Value makeNumber(double v);
Value makeBool(bool v);
Value makeVector(double x, double y);
Value makeColor(const Rgba& c);
Value makeString(std::string s);
Value makeEnum(std::string name);

// NaN 透传用：任何运算只要有一个 NaN 输入，就不必再报一次错。
bool hasNaN(const Value& v);

}  // namespace v1
}  // namespace mf
