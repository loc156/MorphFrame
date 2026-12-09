#pragma once

// ===========================================================================
// x_desugar.hpp —— `.xmfscene` → v1::Scene（design\x-layer-v1.md §8）
// ===========================================================================
//
// 只做加载期展开：let 内联、fn 代入、repeat 克隆、template / inherit 实例化。
// 产物是**普通 v1 AST**，之后走原有的 link / prepare / evaluate / render。
// ===========================================================================

#include <string>
#include <vector>

#include "scene/v1/v1_ast.hpp"
#include "scene/x/x_ast.hpp"

namespace mf {
namespace x {

struct Diag {
    int line = 0;
    int col = 0;
    std::string message;
};

struct Result {
    v1::Scene scene;
    std::vector<Diag> diags;
    int nodes = 0;
    int repeats = 0;

    bool ok() const { return diags.empty(); }
};

bool desugar(const Scene& in, Result& out);

}  // namespace x
}  // namespace mf
