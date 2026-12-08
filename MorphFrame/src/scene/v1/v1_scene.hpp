#pragma once

// ===========================================================================
// v1_scene.hpp —— v1 求值层：场景 + 帧号 → DrawList（design\mfscene-v1.md §2 / §10）
// ===========================================================================
//
// 唯一的硬约束（§2）：**一帧的输出只由（程序, 帧号, 渲染参数）决定**。
// 所以这个类刻意没有成员状态：prepare() 一次（折帧表、读 global），
// evaluateFrame() 只吃 (t, frame, fps)，没有任何"上一帧"的残留。
//
// **这一片只做 global / group / rect。** 别的类型和属性会报「未实现」而不是静默忽略 ——
// 静默忽略等于让画面悄悄少东西，那是 v0.2 踩过的坑（README「表达式不静默变 0」）。
// ===========================================================================

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "render/draw_list.hpp"
#include "scene/v1/v1_ast.hpp"
#include "scene/v1/v1_eval.hpp"
#include "scene/v1/v1_table.hpp"

namespace mf {
namespace v1 {

// 宿主契约（§A1 / §13.14 / §B4·5）：颜色角色的**值**和字体角色的**族名**都由宿主给，
// 语言只认名字。主题在宿主侧，所以 v1 求值层不 include theme —— 由调用方映射好再传进来。
struct RoleColors {
    Color bg;
    Color bgAlt;
    Color fg;
    Color fgDim;
    Color accent;
    Color accent2;
};

struct HostFonts {
    std::string body = "Segoe UI";
    std::string mono = "Consolas";
};

struct HostStyle {
    RoleColors roles;
    HostFonts fonts;
};

// 文字量宽。只有「省略 `place.size`」的 auto-size 才需要它（§B2·2）：
// 给了盒子就只用来对齐和裁切，不用量。做成接口是为了不让求值层直接依赖渲染后端
// （v0.2 走的是同一条路：EvalParams.metrics）。
struct TextMetrics {
    virtual ~TextMetrics() = default;
    virtual float width(std::string_view utf8, float sizePx, std::string_view family) = 0;
};

// 一次准备的产物：`global` 的常量 + 每张帧表的折叠结果（键只折一次，逐帧只取样）
struct PreparedScene {
    double canvasW = 1920.0;
    double canvasH = 1080.0;
    double duration = 2.0;
    bool hasGlobal = false;
    // 场景里有没有 `stack.blur`：有就用设备上下文后端出图（附录 D·D2），没有就走老后端。
    bool usesBlur = false;
    const Scene* scene = nullptr;
    std::unordered_map<const Attr*, FrameTable> tables;  // 只收表属性
};

struct EvalStats {
    int nodesVisited = 0;
    int drawables = 0;
    int commands = 0;
};

bool prepareScene(const Scene& scene, PreparedScene& out, EvalReport& report);

// 求一帧。返回 false 表示有致命错误（类型 / 缺必需属性），但 out 仍然是一张可画的表
// （能画的都画了，方便看出错位）。metrics 可以为空 —— 那时 auto-size 的文字会报错，
// 给了盒子的文字照画。
bool evaluateFrame(const PreparedScene& prepared, const HostStyle& host, TextMetrics* metrics,
                   double t, long long frame, double fps, DrawList& out, EvalReport& report,
                   EvalStats* stats = nullptr);

// 指令表的稳定哈希：`--v1 --scrub-check` 用它比"同一帧两次求值是否一致"（§2 判据）。
std::uint64_t hashDrawList(const DrawList& list);

}  // namespace v1
}  // namespace mf
