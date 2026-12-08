// ===========================================================================
// v1_value.cpp —— 值的构造与两个小判定
// ===========================================================================

#include "scene/v1/v1_value.hpp"

#include <cmath>

namespace mf {
namespace v1 {

const char* valueKindName(ValueKind k) {
    switch (k) {
        case ValueKind::Number: return "数字";
        case ValueKind::Bool: return "布尔";
        case ValueKind::Vector: return "向量";
        case ValueKind::Color: return "颜色";
        case ValueKind::String: return "字符串";
        case ValueKind::Enum: return "枚举";
    }
    return "?";
}

Value makeNumber(double v) {
    Value out;
    out.kind = ValueKind::Number;
    out.number = v;
    return out;
}

Value makeBool(bool v) {
    Value out;
    out.kind = ValueKind::Bool;
    out.boolean = v;
    return out;
}

Value makeVector(double x, double y) {
    Value out;
    out.kind = ValueKind::Vector;
    out.vec = Vec2{x, y};
    return out;
}

Value makeColor(const Rgba& c) {
    Value out;
    out.kind = ValueKind::Color;
    out.color = c;
    return out;
}

Value makeString(std::string s) {
    Value out;
    out.kind = ValueKind::String;
    out.text = std::move(s);
    return out;
}

Value makeEnum(std::string name) {
    Value out;
    out.kind = ValueKind::Enum;
    out.text = std::move(name);
    return out;
}

bool hasNaN(const Value& v) {
    switch (v.kind) {
        case ValueKind::Number:
            return std::isnan(v.number);
        case ValueKind::Vector:
            return std::isnan(v.vec.x) || std::isnan(v.vec.y);
        case ValueKind::Color:
            return std::isnan(v.color.r) || std::isnan(v.color.g) || std::isnan(v.color.b) ||
                   std::isnan(v.color.a);
        default:
            return false;
    }
}

}  // namespace v1
}  // namespace mf
