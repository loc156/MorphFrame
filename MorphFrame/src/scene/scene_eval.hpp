#pragma once

// ===========================================================================
// scene_eval.hpp —— 求值：场景 + 帧号 → DrawList
// ===========================================================================
// 这是 scene-model.md §1 那个纯函数的实现入口：
//
//     evaluateScene(场景, 帧号) -> DrawList
//
// 里面没有缓存、没有"上一帧"、没有全局时钟。同一个输入永远得到同一张表，
// 所以跳帧 / 倒放 / 并行渲染 / 断点续渲全是免费的（§1）。
// ===========================================================================

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "render/draw_list.hpp"
#include "scene_types.hpp"
#include "theme.hpp"

namespace mf {
namespace scene {

// 文字量测：公式排版必须知道每个字的宽度（分数要对齐、上标要贴边）。
// 由渲染器实现（DWrite 实测）。**没有渲染器的时候传 nullptr**（`--check` / `--check-frames`），
// 求值层退化成按字宽估算 —— 只影响位置，不影响指令条数，也不出图。
struct TextMetrics {
    virtual ~TextMetrics() = default;
    virtual float width(std::string_view utf8, float sizePx, bool italic) const = 0;
};

struct EvalParams {
    long long frame = 0;
    double fps = 60.0;
    int renderW = 1920;  // 实际渲染像素（含 ssaa）；相机负责把设计单位缩过去
    int renderH = 1080;
    const Theme* theme = nullptr;   // 空 = defaultTheme()
    const TextMetrics* metrics = nullptr;  // 空 = 公式用近似字宽
};

// 一帧的**统计**（给编辑器 / 诊断用，可选）。默认不传，行为完全不变。
//
// 为什么要有它：DrawList 是一张扁平的指令表，指令**不带节点身份** ——
// 所以「这个节点这一帧贡献了多少条指令」原设计里查不到。编辑器要回答「谁最重」
// （决定减采样 / 拆节点），就只能在这一层顺手记一笔。
struct EvalStats {
    long long totalCommands = 0;
    // 按节点累计本帧指令数（含 misreg 的 ghost 那一遍）。指针指向同一个 SceneDecl 里的节点，
    // 调用方可以直接拿自己遍历出来的节点指针来对。
    std::vector<std::pair<const NodeDecl*, long long>> perNode;
};

bool evaluateScene(const SceneDecl& scene, const EvalParams& params, DrawList& out,
                   std::string& error, EvalStats* stats = nullptr);

}  // namespace scene
}  // namespace mf
