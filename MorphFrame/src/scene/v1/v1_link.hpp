#pragma once

// ===========================================================================
// v1_link.hpp —— `.mfscene` **v1** 的链接层（design\mfscene-v1.md §3 / §4 / §5.1 / §9.2 / §B1 / §11）
// ===========================================================================
//
// 解析层只说"作者写了什么"，这一层才第一次拿表说话：
//
//   · 类型表：哪些类型词认识（global / group / rect / ellipse / line / path / text）、
//     哪些是**留词但未实现**（math / particles，§11）、哪些是**死词**（roundrect / curve /
//     plot / grid / ticks / dim / angle / brace / glow，附录 C·C4、D·D5、§9.1）。
//   · 属性表：每个类型允许哪些属性路径（§9.2 + §B1 + §4 + §10）。
//   · 不需要求值就能判的结构规则：text|format 二选一、points|count 互斥、
//     valign 要 size、有 width 要有 stroke、面形至少要 color 或 stroke……
//
// **不做值类型检查。** 设计文档没有写"每个属性的值是什么类型"（at 是向量、rot 是数字、
// visible 是枚举……这些是隐式的），现在硬写一张类型表就是发明规格。那一步要等文档补。
// 所以这一层只判"名字认不认识 / 组合对不对"，不判"值的类型对不对"。
// ===========================================================================

#include <string>
#include <string_view>
#include <vector>

#include "scene/v1/v1_ast.hpp"

namespace mf {
namespace v1 {

enum class Severity : unsigned char {
    Error,  // 硬错误：这个场景跑不了
    Note    // 「认识但未实现」：名字合法，但 v1 画不出来（§11 要求与"不认识"分开报）
};

const char* severityName(Severity s);

struct Diagnostic {
    Severity severity = Severity::Error;
    int line = 0;
    int col = 0;
    std::string message;
};

struct LinkStats {
    int nodes = 0;
    int attrs = 0;
    int attrsKnown = 0;
    int attrsUnknown = 0;
    int attrsUnchecked = 0;  // 所在类型不认识 / 未实现，没法判属性
    int tables = 0;          // 折过的帧表张数
    int errors = 0;
    int notes = 0;
    int unknownTypes = 0;
    int unimplementedTypes = 0;
};

struct LinkResult {
    std::vector<Diagnostic> diags;
    LinkStats stats;
    std::vector<std::pair<std::string, int>> typeCounts;  // 按类型名计数（摘要用）
};

// 链接一个解析好的场景。返回 false 表示有 Error（Note 不影响返回值）。
bool linkScene(const Scene& scene, LinkResult& out);

// 报告文本（`--link` 打印的东西）。没有诊断时只有摘要。
// 给了 source 时，每条诊断都带上 §11 的源窗口；不给就只有"行:列 + 消息"。
std::string formatLinkReport(const LinkResult& result, const std::string& path,
                             const std::string* source = nullptr);

// 读文件 → 解析 → 链接 → 出文本。成功（无 Error）返回 true。
bool linkSceneFile(const std::string& pathUtf8, std::string& outText);

// ---------------------------------------------------------------------------
// §5.1 的"分组规则"审计
// ---------------------------------------------------------------------------
// §5.1 说这条规则"可机械检查，不用逐条判"：
//   出现在两个以上类型里的属性进组（place / paint / stack / type）；只在一个类型里出现的平铺。
//
// 实现里属性表是**逐条写的**（§9.2 / §B1 的表才是权威）。这个函数把两边的差算出来：
// 返回每一条"按 §5.1 该平铺却进了组 / 该进组却平铺"的描述。空 = 规则与表完全一致。
//
// 它同时是一个证据：如果某条属性只出现在一个类型里却进了组，多半说明**另一个类型的
// 属性表漏了这一条**（`paint.arrow` 就是这么被抓出来的 —— 附录 A·A5 说开放 path 也能有箭头，
// 但 §9.2 的 path 那行没写）。
std::vector<std::string> auditGroupingRule();

// ---------------------------------------------------------------------------
// 只读名字表（编辑器补全 / 着色用；不改变链接行为）
// ---------------------------------------------------------------------------
// 表只有一份，就是上面那两张（类型分类 + 属性表）。编辑器不另抄语言知识，所以从这里读。
// 补全用的聚合接口在 v1_names.hpp（把函数名 / 内建值 / 枚举词 / 颜色角色也拼进来）。
void implementedTypeWords(std::vector<std::string>& out);  // 已实现（表里有的）
void reservedTypeWords(std::vector<std::string>& out);     // 留词（未实现）+ 死词（已删）
// 某个类型允许的属性路径。返回 false = 这个类型词不认识（out 不动）。
// `value.*` 这种通配**不**列出来（它不是一条能写的路径）。
bool attrPathsOfType(std::string_view type, std::vector<std::string>& out);
void attrPathsOfAllTypes(std::vector<std::string>& out);

}  // namespace v1
}  // namespace mf
