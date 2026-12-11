// ===========================================================================
// x_use.cpp —— `use "…mfdecl"`：加载库文件、检查"只许声明"、把声明插回 use 的位置
// ===========================================================================
//
// 三件事，按顺序做：
//   1. 解析：每个库文件用**同一条** x 前端解析（所以语法完全一样）；
//   2. 校验：只允许 let / fn / template —— 节点、global、repeat、inherit 全部报错，
//      库文件因此不会被误当成"0 节点的场景"；
//   3. 合并：库里的语句插回 use 那一行（依赖在前），行号整体加 lineBase，
//      并记下 use 的位置给 SourceBook::rewrite 用。
//
// 缓存 / 增量不做：一个入口 use 多少行就重新读多少行。库文件都是一两百行，
// 这点 I/O 比"缓存失效"的坑便宜。
// ===========================================================================

#include "scene/x/x_use.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "scene/v1/v1_dump.hpp"    // v1::loadSceneSource
#include "scene/v1/v1_parser.hpp"  // v1::ParseError
#include "scene/x/x_parser.hpp"    // x::parseX
#include "text_util.hpp"           // toWide / toUtf8

namespace mf {
namespace x {
namespace {

// 每个库占 100 万行区间：入口文件不可能有 100 万行，库文件更不可能。
constexpr int kLibLineBase = 1000000;

void addDiag(std::vector<Diag>& diags, int line, int col, std::string message) {
    diags.push_back(Diag{line, col, std::move(message)});
}

std::string kindText(const Stmt& s) {
    switch (s.kind) {
        case Stmt::Kind::Let: return "let";
        case Stmt::Kind::Fn: return "fn";
        case Stmt::Kind::Template: return "template";
        case Stmt::Kind::Repeat: return "repeat";
        case Stmt::Kind::Inherit: return "inherit";
        case Stmt::Kind::Use: return "use";
        case Stmt::Kind::Node: return "节点 " + s.type;
    }
    return "语句";
}

bool declOnly(const Stmt& s) {
    return s.kind == Stmt::Kind::Let || s.kind == Stmt::Kind::Fn ||
           s.kind == Stmt::Kind::Template || s.kind == Stmt::Kind::Use;
}

// ---------------------------------------------------------------------------
// 行号平移：库文件的 AST 整体加 base
// ---------------------------------------------------------------------------
// 只在合并库文件时用。入口文件 base = 0，一个字节都不动。
void shiftTree(v1::Expr* e, int base);

void shiftKey(v1::Key& k, int base) {
    k.line += base;
    shiftTree(k.time.get(), base);
    shiftTree(k.value.get(), base);
    shiftTree(k.over.get(), base);
}

void shiftValue(v1::ValueSource& v, int base) {
    v.line += base;
    shiftTree(v.expr.get(), base);
    for (v1::Key& k : v.keys) shiftKey(k, base);
    for (v1::ExprPtr& item : v.items) shiftTree(item.get(), base);
}

void shiftAttr(v1::Attr& a, int base) {
    a.line += base;
    shiftValue(a.value, base);
}

void shiftTree(v1::Expr* e, int base) {
    if (e == nullptr) return;
    e->line += base;
    for (v1::ExprPtr& a : e->args) shiftTree(a.get(), base);
    shiftTree(e->a.get(), base);
    shiftTree(e->b.get(), base);
}

void shiftStmt(Stmt& s, int base) {
    s.line += base;
    shiftValue(s.value, base);
    shiftTree(s.fnBody.get(), base);
    for (v1::ExprPtr& d : s.paramDefaults) shiftTree(d.get(), base);
    shiftTree(s.count.get(), base);
    for (v1::ExprPtr& i : s.items) shiftTree(i.get(), base);
    for (v1::Attr& a : s.attrs) shiftAttr(a, base);
    for (StmtPtr& b : s.body) {
        if (b) shiftStmt(*b, base);
    }
    for (StmtPtr& c : s.children) {
        if (c) shiftStmt(*c, base);
    }
    for (v1::ExprPtr& arg : s.args) shiftTree(arg.get(), base);
}

// ---------------------------------------------------------------------------
// 路径
// ---------------------------------------------------------------------------
std::filesystem::path toPath(const std::string& utf8) {
    return std::filesystem::path(toWide(utf8));
}

std::string normalizePath(const std::filesystem::path& p) {
    std::error_code ec;
    const std::filesystem::path c = std::filesystem::weakly_canonical(p, ec);
    if (!ec && !c.empty()) return toUtf8(c.wstring());
    return toUtf8(p.lexically_normal().wstring());
}

// ---------------------------------------------------------------------------
// 递归展开
// ---------------------------------------------------------------------------
// `base` 是**当前文件**的行号原点（入口 = 0）；`parentIndex` 是这个文件在
// book.libs 里的下标（入口 = -1）。`out` 拿到的是"use 已经换成库声明"的语句表。
void resolveFile(const std::string& filePath, int base, int parentIndex,
                 std::vector<StmtPtr>& stmts, std::vector<std::string>& active, SourceBook& book,
                 std::vector<Diag>& diags, std::vector<StmtPtr>& out) {
    const std::filesystem::path baseDir = toPath(filePath).parent_path();

    for (StmtPtr& stmt : stmts) {
        if (stmt == nullptr) continue;
        if (stmt->kind != Stmt::Kind::Use) {
            shiftStmt(*stmt, base);
            out.push_back(std::move(stmt));
            continue;
        }

        const std::string usePath = stmt->path;
        const int useLine = stmt->line + base;
        const int useCol = stmt->col;

        if (!isDeclFile(usePath)) {
            addDiag(diags, useLine, useCol,
                    "库文件要用 .mfdecl 后缀：「" + usePath + "」");
            continue;
        }

        const std::filesystem::path target = (baseDir / toPath(usePath)).lexically_normal();
        const std::string targetUtf8 = toUtf8(target.wstring());
        const std::string canon = normalizePath(target);

        if (std::find(active.begin(), active.end(), canon) != active.end()) {
            addDiag(diags, useLine, useCol, "循环 use：「" + usePath + "」已经被引入过");
            continue;
        }

        std::string source;
        std::string readError;
        if (!v1::loadSceneSource(targetUtf8, source, readError)) {
            addDiag(diags, useLine, useCol,
                    "读不了库文件「" + usePath + "」：" + readError);
            continue;
        }

        Scene lib;
        v1::ParseError parseError;
        if (!parseX(source, lib, parseError)) {
            addDiag(diags, useLine, useCol,
                    "库文件「" + usePath + "」第 " + std::to_string(parseError.line) + " 行：" +
                        parseError.message);
            continue;
        }

        bool bad = false;
        for (const StmtPtr& s : lib.stmts) {
            if (s == nullptr || declOnly(*s)) continue;
            addDiag(diags, useLine, useCol,
                    "库文件「" + usePath + "」第 " + std::to_string(s->line) + " 行：这里是 " +
                        kindText(*s) + "；库文件只能写 let / fn / template");
            bad = true;
        }
        if (bad) continue;

        // 登记这个库（行号区间 + 它的 use 位置），再递归展开它自己的 use。
        const int index = static_cast<int>(book.libs.size());
        LibFile info;
        info.path = usePath;
        info.lineBase = (index + 1) * kLibLineBase;
        info.useLine = useLine;
        info.useCol = useCol;
        info.parent = parentIndex;
        info.source = std::move(source);
        book.libs.push_back(std::move(info));

        active.push_back(canon);
        std::vector<StmtPtr> libStmts;
        resolveFile(targetUtf8, book.libs[static_cast<std::size_t>(index)].lineBase, index,
                    lib.stmts, active, book, diags, libStmts);
        active.pop_back();

        for (StmtPtr& s : libStmts) out.push_back(std::move(s));
    }
}

}  // namespace

bool isDeclFile(const std::string& path) {
    static const char* kSuffix = ".mfdecl";
    const std::size_t n = std::char_traits<char>::length(kSuffix);
    if (path.size() < n) return false;
    for (std::size_t i = 0; i < n; ++i) {
        const unsigned char a = static_cast<unsigned char>(path[path.size() - n + i]);
        const unsigned char b = static_cast<unsigned char>(kSuffix[i]);
        if (std::tolower(a) != std::tolower(b)) return false;
    }
    return true;
}

bool SourceBook::rewrite(int& line, int& col, std::string& message) const {
    bool changed = false;
    // 嵌套 use 可能连着跳好几层；每跳一层 line 都会变小（父文件的 use 行），
    // 所以循环一定会结束。上限只是防御。
    for (int hop = 0; hop < 32; ++hop) {
        const LibFile* hit = nullptr;
        for (const LibFile& lib : libs) {
            if (line >= lib.lineBase && line < lib.lineBase + kLibLineBase) {
                hit = &lib;
                break;
            }
        }
        if (hit == nullptr) break;
        const int local = line - hit->lineBase;
        message = "库文件「" + hit->path + "」第 " + std::to_string(local) + " 行：" + message;
        line = hit->useLine;
        col = hit->useCol;
        changed = true;
    }
    return changed;
}

bool loadUses(const std::string& entryPath, Scene& scene, SourceBook& book,
              std::vector<Diag>& diags) {
    book.entryPath = entryPath;
    std::vector<std::string> active;
    active.push_back(normalizePath(toPath(entryPath)));

    std::vector<StmtPtr> merged;
    resolveFile(entryPath, 0, -1, scene.stmts, active, book, diags, merged);
    scene.stmts = std::move(merged);
    book.rewriteAll(diags);
    return diags.empty();
}

}  // namespace x
}  // namespace mf
