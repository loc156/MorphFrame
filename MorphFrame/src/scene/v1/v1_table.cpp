// ===========================================================================
// v1_table.cpp —— §6 帧表的折叠与取样
// ===========================================================================

#include "scene/v1/v1_table.hpp"

#include <cmath>
#include <limits>

namespace mf {
namespace v1 {
namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

bool sameKind(ValueKind a, ValueKind b) { return a == b; }

double clampUnit(double v) { return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v); }

}  // namespace

Value lerpValue(const Value& a, const Value& b, double u) {
    if (a.kind != b.kind) return makeNumber(kNaN);
    switch (a.kind) {
        case ValueKind::Number:
            return makeNumber(a.number + (b.number - a.number) * u);
        case ValueKind::Vector:
            return makeVector(a.vec.x + (b.vec.x - a.vec.x) * u,
                              a.vec.y + (b.vec.y - a.vec.y) * u);
        case ValueKind::Color:
            return makeColor(lerpColor(a.color, b.color, u));
        default:
            // 枚举 / 字符串不插值：调用方应该走阶跃路径；走到这里说明逻辑错了，
            // 返回后一个键的值（"取后一个键的值"），至少不会画出垃圾。
            return b;
    }
}

bool buildFrameTable(const ValueSource& tableAst, FrameTable& out, EvalReport& report) {
    out = FrameTable{};
    out.line = tableAst.line;
    out.col = tableAst.col;

    if (tableAst.kind != ValueSource::Kind::Table) {
        report.add(tableAst.line, tableAst.col, true, "这不是帧表");
        return false;
    }

    EvalContext ctx;
    ctx.constantOnly = true;  // §6：键与键值都不许出现 t / frame / fps

    bool ok = true;
    for (const Key& k : tableAst.keys) {
        TableKey key;
        key.line = k.line;
        key.col = k.col;
        key.easing = k.easing;

        Value timeValue;
        if (!evalExpr(*k.time, ctx, timeValue, report)) ok = false;
        if (!timeValue.isNumber()) {
            report.add(k.line, k.col, true, "键时间要是数字");
            ok = false;
            continue;
        }

        Value value;
        if (!evalExpr(*k.value, ctx, value, report)) ok = false;
        if (hasNaN(value)) {
            report.add(k.line, k.col, false, "键值算出来是 NaN（§7.4：会汇报，但不中断）");
        }

        key.time = timeValue.number;
        key.value = value;
        if (k.over) {
            Value overValue;
            if (!evalExpr(*k.over, ctx, overValue, report)) ok = false;
            if (!overValue.isNumber()) {
                report.add(k.line, k.col, true, "over 后面要是数字（秒）");
                ok = false;
            } else if (overValue.number < 0.0) {
                report.add(k.line, k.col, true, "over 不能是负数");
                ok = false;
            } else {
                key.over = overValue.number;
            }
        }
        out.keys.push_back(std::move(key));
    }

    if (out.keys.empty()) {
        report.add(out.line, out.col, true, "空帧表不是值");
        return false;
    }

    // ---- §6：键时间必须递增（同刻多键允许：瞬间切换，后写者生效）----
    for (std::size_t i = 1; i < out.keys.size(); ++i) {
        if (out.keys[i].time < out.keys[i - 1].time) {
            report.add(out.keys[i].line, out.keys[i].col, true,
                       "键时间必须递增：上一帧在 " + std::to_string(out.keys[i - 1].time) +
                           " 秒，这一帧在 " + std::to_string(out.keys[i].time) + " 秒");
            ok = false;
        }
    }

    // ---- §6：值类型必须一致；能不能插值由类型决定 ----
    const ValueKind first = out.keys.front().value.kind;
    out.interpolable = out.keys.front().value.interpolable();
    for (const TableKey& k : out.keys) {
        if (!sameKind(k.value.kind, first)) {
            report.add(k.line, k.col, true,
                       std::string("同一张表的键值类型要一致：这里是") + valueKindName(k.value.kind) +
                           "，前面是" + valueKindName(first));
            ok = false;
        }
        // §6：不可插值类型写缓动 = **报错**（缓动是"区间内怎么走"，台阶没有区间内）
        if (k.easing != Easing::None && !k.value.interpolable()) {
            report.add(k.line, k.col, true,
                       std::string(valueKindName(k.value.kind)) +
                           " 不能插值，写缓动没有意义（§6：对不可插值类型写缓动是报错）");
            ok = false;
        }
    }
    return ok;
}

Value sampleTable(const FrameTable& table, double t) {
    const std::vector<TableKey>& keys = table.keys;
    if (keys.empty()) return makeNumber(kNaN);

    // 找最后一个 time <= t 的键（同刻多键时，最后写的那个生效）
    std::size_t idx = 0;
    bool found = false;
    for (std::size_t i = 0; i < keys.size(); ++i) {
        if (keys[i].time <= t) {
            idx = i;
            found = true;
        } else {
            break;
        }
    }
    if (!found) return keys.front().value;          // 首键之前：保持首值
    if (idx + 1 >= keys.size()) return keys[idx].value;  // 末键之后：保持末值

    const TableKey& a = keys[idx];
    const TableKey& b = keys[idx + 1];

    if (!table.interpolable) return a.value;  // 阶跃：区间内保持本键值

    const double d = (a.over >= 0.0) ? a.over : (b.time - a.time);
    if (d <= 0.0) return b.value;  // over = 0：同刻切换
    double u = clampUnit((t - a.time) / d);
    u = applyEasing(a.easing, u);
    return lerpValue(a.value, b.value, u);
}

}  // namespace v1
}  // namespace mf
