#pragma once

// ===========================================================================
// x_ast.hpp —— `.xmfscene` 的语法树（design\x-layer-v1.md）
// ===========================================================================
//
// x 的 m 部分（节点 / 属性 / 值源 / 表达式）直接复用 v1 的 AST；
// 这一层只多出三种加载期语句：let / fn / repeat。
//
// 故意把三种语句塞进一个 Stmt（而不是 variant）：
//   · 它们都只活到脱糖期，怎么好写怎么来；
//   · 每种字段都很少，一个 fat struct 比「基类 + 四种派生」少一层间接。
// 真正的语义在 x_desugar.cpp，这里只存"作者写了什么"。
// ===========================================================================

#include <memory>
#include <string>
#include <vector>

#include "scene/v1/v1_ast.hpp"

namespace mf {
namespace x {

struct Stmt;
using StmtPtr = std::unique_ptr<Stmt>;

struct Stmt {
    enum class Kind : unsigned char { Let, Fn, Repeat, Node };

    Kind kind = Kind::Node;
    int line = 0;
    int col = 0;

    // ---- Let / 节点共用：名字 ----
    std::string name;

    // ---- Let ----
    v1::ValueSource value;  // 表达式 / 帧表 / 列表
    bool local = false;     // true = repeat 体内的局部 let

    // ---- Fn ----
    std::vector<std::string> params;
    v1::ExprPtr fnBody;

    // ---- Repeat ----
    // 三种形态：
    //   repeat N as i            → repeatIsList=false, count
    //   repeat [..] as v, i      → repeatIsList=true,  items
    //   repeat listLet as v, i   → repeatIsList=true,  count（items 为空，由脱糖器解析列表 let）
    bool repeatIsList = false;
    v1::ExprPtr count;               // 计数，或「列表 let」的名字表达式
    std::vector<v1::ExprPtr> items;  // repeat [..] as v, i
    std::string valueName;           // 列表形态的 v
    std::string indexName;           // i
    std::vector<StmtPtr> body;       // 局部 let + 节点

    // ---- Node ----
    std::string type;
    std::vector<v1::Attr> attrs;
    std::vector<StmtPtr> children;
};

struct Scene {
    std::vector<StmtPtr> stmts;
};

}  // namespace x
}  // namespace mf
