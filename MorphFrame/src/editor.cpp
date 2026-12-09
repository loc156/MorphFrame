// ===========================================================================
// editor.cpp —— 第 3 步：编辑器（窗口 / 键盘鼠标 / 文本手术 / `:` 命令）
// ===========================================================================
//
// 三条边界（editor_internal.hpp 里也写了一遍，改之前先读）：
//
//   1. **没有时序状态。** 窗口里的一切都能由「文件 + 帧号 + 光标」重建：
//      播放头是从起播那一帧和时钟算出来的（不是一帧帧累加的），视图开关是瞬态。
//      唯一的例外是文本缓冲区里「解析不过的那几行」—— 它还没写进磁盘。
//   2. **界面是一张 DrawList。** 画法在 editor_views.cpp，这里只负责状态和输入。
//   3. **预览不写第二份。** v1::evaluateFrame + Renderer::drawWindow，和播放器、导出同一条路。
//
// 「文件永远可解析」这条是编辑器的骨头：
//
//   打字 → 立刻重解析 → 能解析就写盘 → 磁盘上永远是上一版能跑的文件。
//   解析不过 → 只留在内存（顶栏标 `*`），磁盘不动，改好就自动写下去。
//
// 所以本文件里没有「保存」这个状态机：`:save` / Ctrl+S 只是「再试一次」。
// ===========================================================================

#include "editor_internal.hpp"
#include "editor_scene.hpp"
#include "scene/v1/v1_names.hpp"
#include "scene/v1/v1_surgery.hpp"
#include "scene/x/x_surgery.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <imm.h>
#pragma comment(lib, "imm32.lib")
#include <windowsx.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "render/image_io.hpp"
#include "text_util.hpp"

namespace mf {
namespace ed {

// 心跳（热条增量采样 + 播放推进）。两个 TU 里只有这个文件用。
constexpr UINT_PTR kTimerId = 1;
constexpr UINT kTimerMs = 16;

// ===========================================================================
// 模型层的小工具（editor_views.cpp 也用这几个）
// ===========================================================================

std::string countText(long long n) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%lld", n);
    return buf;
}

// 关键帧时间写成源码里的样子：`0.5` / `1.25` / `2`（去掉多余的 0）
std::string formatTime(double t) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.3f", t);
    std::string s(buf);
    while (s.size() > 1 && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s == "-0" ? std::string("0") : s;
}

std::string widthText(const ed::Value& v) {
    if (v.number.role == ed::WidthRole::None) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "%g", v.number.value);
        return buf;
    }
    return ed::widthRoleName(v.number.role);
}

std::string valueText(const ed::Value& v) {
    using ed::ValueKind;
    char buf[80];
    switch (v.kind) {
        case ValueKind::Number:
            return widthText(v);
        case ValueKind::Vec2:
            std::snprintf(buf, sizeof buf, "(%g, %g)", static_cast<double>(v.vec.x),
                          static_cast<double>(v.vec.y));
            return buf;
        case ValueKind::Color:
            if (v.color.role != ed::ColorRole::None) return ed::colorRoleName(v.color.role);
            return "#" + v.text;
        case ValueKind::Text: {
            std::string s = v.text;
            if (s.size() > 20) s = s.substr(0, 20) + "…";
            return "\"" + s + "\"";
        }
        default:
            return v.text;
    }
}

void flattenNodes(const std::vector<ed::NodeDecl>& nodes, int depth, std::vector<NodeRef>& out) {
    for (const ed::NodeDecl& n : nodes) {
        out.push_back(NodeRef{&n, depth});
        flattenNodes(n.children, depth + 1, out);
    }
}

// 场景里有多少条轨道（有 keyframe 或表达式的属性行）
long long trackCount(const ed::SceneDecl& scene, long long* keys) {
    long long tracks = 0;
    long long totalKeys = 0;
    struct Walk {
        long long& t;
        long long& k;
        void operator()(const std::vector<ed::NodeDecl>& nodes) const {
            for (const ed::NodeDecl& n : nodes) {
                for (const ed::PropDecl& p : n.props) {
                    if (p.track.isExpr || !p.track.keys.empty()) ++t;
                    k += static_cast<long long>(p.track.keys.size());
                }
                (*this)(n.children);
            }
        }
    } walk{tracks, totalKeys};
    walk(scene.children);
    if (keys != nullptr) *keys = totalKeys;
    return tracks;
}

long long cmdsOf(const Editor& e, const ed::NodeDecl* node) {
    for (const auto& entry : e.stats.perNode) {
        if (entry.first == node) return entry.second;
    }
    return 0;
}

// 颜色角色 / 字体角色是**宿主契约**（§A1 / §B4·5）：主题在宿主侧，v1 只认名字。
// 这张映射和 player.cpp 的 v1HostOf 必须一致 —— 预览、播放窗口、导出看的是同一份场景。
v1::HostStyle v1HostOf(const Theme& theme) {
    v1::HostStyle host;
    host.roles.bg = theme.bg;
    host.roles.bgAlt = theme.surface;
    host.roles.fg = theme.ink;
    host.roles.fgDim = theme.inkDim;
    host.roles.accent = theme.accent;
    host.roles.accent2 = theme.accent2;
    host.fonts.body = theme.fontBody;
    host.fonts.mono = theme.fontMono;
    return host;
}

// 文字量宽：只有「省略 place.size」的文字才需要它（§B2·2）。和 commands.cpp 的 V1Metrics
// 同一条路 —— 不接的话预览里的文字和导出会差几个像素，「预览和导出是同一套指令」就打折了。
class EditorMetrics final : public v1::TextMetrics {
public:
    explicit EditorMetrics(Renderer& renderer) : renderer_(&renderer) {}
    float width(std::string_view utf8, float sizePx, std::string_view family) override {
        return renderer_->measureText(utf8, sizePx, false, family);
    }

private:
    Renderer* renderer_ = nullptr;
};

namespace {
const Theme& currentTheme(const Editor& e) {
    if (e.themes.empty()) return defaultTheme();
    const int i = std::clamp(e.themeIndex, 0, static_cast<int>(e.themes.size()) - 1);
    return *e.themes[static_cast<std::size_t>(i)];
}
}  // namespace

// 场景换了一份：v1 语法树搬进成员、折一遍帧表。**先搬再折** —— PreparedScene 里
// 存的是指向 v1Scene 的指针（表按 `const Attr*` 索引），折的时候必须已经是新家的地址。
void adoptScene(Editor& e, v1::Scene&& scene) {
    e.v1Scene = std::move(scene);
    v1::EvalReport report;
    (void)v1::prepareScene(e.v1Scene, e.v1Prepared, report);
    // prepare 的报告不单独弹：canvas / duration 写错在链接期已经拦过，真漏下来的
    // 会以 fatal 出现在某一帧的求值报告里（和播放器同一条路）。
}

bool evaluateFrame(Editor& e, DrawList& out, int widthPx, int heightPx,
                   ed::EvalStats* stats) {
    // v1 的画布在场景里（§4 的 global.canvas），求值不看窗口尺寸 —— 画面由 draw_list 的
    // 相机按 canvas 铺满。这两个参数留着是为了调用点不区分「谁在求值」。
    (void)widthPx;
    (void)heightPx;
    const Theme& th = currentTheme(e);
    EditorMetrics metrics(e.renderer);
    v1::EvalReport report;
    v1::EvalStats v1stats;
    const double t = static_cast<double>(e.frame) / std::max(1.0, e.fps);
    const bool ok = v1::evaluateFrame(e.v1Prepared, v1HostOf(th), &metrics, t, e.frame, e.fps, out,
                                      report, &v1stats);
    if (stats != nullptr) {
        stats->totalCommands = v1stats.commands;
        // v1 的 EvalStats 只给总数，没有「每条指令归哪个节点」的账；节点表按「没有归因」
        // 显示（见 buildNodeTable），不假装每个节点都是 0。
        stats->perNode.clear();
    }
    if (!ok) {
        // 致命错误只显示第一条（画面 / 控制台都写不下更多），带行列好让人直接改
        const v1::EvalIssue* first = nullptr;
        for (const v1::EvalIssue& issue : report.issues) {
            if (issue.fatal) {
                first = &issue;
                break;
            }
        }
        if (first == nullptr && !report.issues.empty()) first = &report.issues.front();
        if (first != nullptr) {
            e.evalError = "第 " + countText(first->line) + " 行第 " + countText(first->col) +
                          " 列：" + first->message;
        } else {
            e.evalError = "v1 求值失败";
        }
        return false;
    }
    e.evalError.clear();
    return true;
}

// 热条采样：只由「文件 + 总帧数」决定。默认 24 个点，大场景也不会算太久。
void resetHeat(Editor& e) {
    constexpr int kSamples = 24;
    e.heat.assign(kSamples, -1);
    e.heatStep = std::max(1, static_cast<int>((e.totalFrames + kSamples - 1) / kSamples));
    e.heatNext = 0;
}

bool stepHeat(Editor& e) {
    if (e.heatNext >= static_cast<int>(e.heat.size())) return false;
    const int i = e.heatNext++;
    const long long frame =
        std::min<long long>(e.totalFrames - 1, static_cast<long long>(i) * e.heatStep);
    EditorMetrics metrics(e.renderer);
    DrawList scratch;
    v1::EvalReport report;
    const double t = static_cast<double>(frame) / std::max(1.0, e.fps);
    if (!v1::evaluateFrame(e.v1Prepared, v1HostOf(currentTheme(e)), &metrics, t, frame, e.fps,
                           scratch, report, nullptr)) {
        e.heat[static_cast<std::size_t>(i)] = 0;  // 这一帧求值失败：记 0，不打断界面
    } else {
        e.heat[static_cast<std::size_t>(i)] = static_cast<long long>(scratch.cmds().size());
    }
    return e.heatNext < static_cast<int>(e.heat.size());
}

namespace {

// 下面这些在文件后半定义，但「查找 / 跳到出错行」这些早出现的函数要用到。
void setView(Editor& e, int v, bool on);
void setFocus(Editor& e, Focus f);

// ===========================================================================
// 设置存档：缩放 + 自由布局（停靠 + 四条尺寸）
// ===========================================================================
constexpr std::size_t kMaxConsoleLines = 200;

// 存在 %LOCALAPPDATA%\MorphFrame\editor.conf。放在这里而不是场景目录：
// 界面偏好是「这台机器这个人」的东西，不该弄脏 scenes\。
// 读写失败一律忽略 —— 设置丢了不是错误，开窗失败才是。
//
// 格式就是 `键 = 值` 一行一条（故意做成能手改的样子）：
//
//   zoom = 1.5
//   dock.text = top          # left / right / top / bottom / console
//   dock.tree = left
//   left = 280               # 逻辑像素（乘缩放才是设备像素）
//   right = 440
//   console = 120
//   split = 0.52             # 中列上下比例

std::filesystem::path settingsPath() {
    wchar_t buf[MAX_PATH * 2] = {};
    const DWORD n = ::GetEnvironmentVariableW(L"LOCALAPPDATA", buf,
                                              static_cast<DWORD>(sizeof(buf) / sizeof(buf[0])));
    if (n == 0 || n >= sizeof(buf) / sizeof(buf[0])) return std::filesystem::path();
    return std::filesystem::path(std::wstring(buf, n)) / L"MorphFrame" / L"editor.conf";
}

// 读存档。返回 true = 里面有 zoom（调用方据此决定要不要退回 DPI）。
// 布局那几项读不到就用默认（`dock[]` 已经在 Editor 里给好了）。
bool loadSettings(Editor& e) {
    const std::filesystem::path p = settingsPath();
    if (p.empty()) return false;
    std::ifstream in(p);
    if (!in) return false;
    bool hasZoom = false;
    std::string line;
    while (std::getline(in, line)) {
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(line.substr(0, eq));
        const std::string value = trim(line.substr(eq + 1));
        if (key == "zoom") {
            const double v = std::atof(value.c_str());
            if (v >= 0.6 && v <= 3.5) {
                e.uiScale = static_cast<float>(v);
                hasZoom = true;
            }
        } else if (key.compare(0, 5, "dock.") == 0) {
            const int v = viewFromName(key.substr(5));
            const int d = dockFromName(value);
            if (v >= 0 && d >= 0) e.dock[v] = static_cast<DockKind>(d);
        } else if (key == "left") {
            e.dockLeftW = static_cast<float>(std::atof(value.c_str()));
        } else if (key == "right") {
            e.dockRightW = static_cast<float>(std::atof(value.c_str()));
        } else if (key == "console") {
            e.dockConsoleH = static_cast<float>(std::atof(value.c_str()));
        } else if (key == "split") {
            const double v = std::atof(value.c_str());
            if (v >= 0.15 && v <= 0.85) e.dockCenterSplit = static_cast<float>(v);
        } else if (key.compare(0, 6, "order.") == 0) {
            // order.left = tree,text —— 槽内顺序（名字，不是下标：加视图不会错位）
            const int d = dockFromName(key.substr(6));
            if (d >= 0) {
                std::vector<int> list;
                std::size_t pos = 0;
                while (pos <= value.size()) {
                    const std::size_t comma = value.find(',', pos);
                    const std::string name =
                        trim(value.substr(pos, comma == std::string::npos ? std::string::npos
                                                                         : comma - pos));
                    if (!name.empty()) {
                        const int v = viewFromName(name);
                        if (v >= 0 &&
                            std::find(list.begin(), list.end(), v) == list.end()) {
                            list.push_back(v);
                        }
                    }
                    if (comma == std::string::npos) break;
                    pos = comma + 1;
                }
                e.slotOrder[d] = list;
            }
        } else if (key.compare(0, 7, "weight.") == 0) {
            const int v = viewFromName(key.substr(7));
            const double w = std::atof(value.c_str());
            if (v >= 0 && w > 0.0) e.viewWeight[v] = static_cast<float>(w);
        } else if (key.compare(0, 5, "fold.") == 0) {
            const int v = viewFromName(key.substr(5));
            if (v >= 0) e.viewFolded[v] = (value == "on" || value == "1" || value == "true");
        }
    }
    return hasZoom;
}

void saveSettings(const Editor& e) {
    if (e.readOnly) return;  // 截图模式不写偏好
    const std::filesystem::path p = settingsPath();
    if (p.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::trunc);
    if (!out) return;
    out << "zoom = " << e.uiScale << "\n";
    for (int v = 0; v < ViewCount; ++v) {
        out << "dock." << viewName(v) << " = " << dockName(static_cast<int>(e.dock[v])) << "\n";
    }
    out << "left = " << e.dockLeftW << "\n";
    out << "right = " << e.dockRightW << "\n";
    out << "console = " << e.dockConsoleH << "\n";
    out << "split = " << (e.dockCenterSplit > 0.0f ? e.dockCenterSplit : 0.52f) << "\n";
    // 槽内顺序 / 比例 / 折叠：没改过的就不写（配置文件保持短，手改也好看）
    for (int d = 0; d < DockCount; ++d) {
        if (e.slotOrder[d].empty()) continue;
        out << "order." << dockName(d) << " = ";
        for (std::size_t i = 0; i < e.slotOrder[d].size(); ++i) {
            if (i != 0) out << ",";
            out << viewName(e.slotOrder[d][i]);
        }
        out << "\n";
    }
    for (int v = 0; v < ViewCount; ++v) {
        if (e.viewWeight[v] != 1.0f) out << "weight." << viewName(v) << " = " << e.viewWeight[v] << "\n";
        if (e.viewFolded[v]) out << "fold." << viewName(v) << " = on\n";
    }
}

// 屏幕 DPI → 初始缩放。150% 缩放的笔记本上，不这么做整界面就是「字很小」。
float detectUiScale() {
    HDC dc = ::GetDC(nullptr);
    const int dpi = dc != nullptr ? ::GetDeviceCaps(dc, LOGPIXELSY) : 96;
    if (dc != nullptr) ::ReleaseDC(nullptr, dc);
    return std::clamp(static_cast<float>(dpi > 0 ? dpi : 96) / 96.0f, 1.0f, 3.5f);
}

// ===========================================================================
// 源码文本：编辑器改的是**字节区间**，不是行号
// ===========================================================================
// 为什么不直接按行拼回去：要保住原样的换行（CRLF）、BOM、以及没改的那些字节 ——
// 「读 → 写不做编辑，文件必须逐字节相同」是硬要求。
//
// 路径必须走 wide：narrow 的 `std::ifstream("中文.mfscene")` 会按系统代码页（中文机器是 GBK）
// 解释 UTF-8 的字节，编解码一对不上就是「文件明明在，却说读不了」。
bool readAllText(const std::string& path, SourceText& out, std::string& error) {
    std::ifstream in(std::filesystem::path(toWide(path)), std::ios::binary);
    if (!in) {
        error = "读不了文件：" + path;
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    out.text = ss.str();
    out.bom = out.text.size() >= 3 && static_cast<unsigned char>(out.text[0]) == 0xEF &&
              static_cast<unsigned char>(out.text[1]) == 0xBB &&
              static_cast<unsigned char>(out.text[2]) == 0xBF;
    if (out.bom) out.text.erase(0, 3);
    out.rebuild();
    return true;
}

// 写盘：**先写同目录的 .tmp，再原子替换**。
// 直接 truncate 写的话，进程在写一半时挂掉（编译时 Ctrl+C、断电、崩溃）就留下半截文件 ——
// 而「文件永远可解析」是编辑器的地基，半截文件等于把地基挖了。
bool writeAllText(const std::string& path, const SourceText& src, std::string& error) {
    const std::filesystem::path target(toWide(path));
    std::filesystem::path tmp = target;
    tmp += L".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            error = "写不了文件：" + path;
            return false;
        }
        if (src.bom) out.write("\xEF\xBB\xBF", 3);
        out.write(src.text.data(), static_cast<std::streamsize>(src.text.size()));
        out.flush();
        if (!out) {
            error = "写文件失败：" + path;
            out.close();
            std::error_code ec;
            std::filesystem::remove(tmp, ec);
            return false;
        }
    }
    // 同目录 rename 是原子的（同一个卷），要么旧文件要么新文件，没有中间态
    if (!::MoveFileExW(tmp.c_str(), target.c_str(),
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD err = ::GetLastError();
        std::error_code ec;
        std::filesystem::remove(tmp, ec);
        error = "替换文件失败：" + path + "（Win32 " + std::to_string(err) + "）";
        return false;
    }
    return true;
}

// 通用文本手术：把源码里 (line, col..endCol) 这一段换成 newText。
// 时间是这一段，值也是这一段 —— 所以「拖关键帧」和「双击改值」共用它。
// 失败时 src 不变；`before` 是原来的那段文本（撤销要用）。
bool applySpanText(SourceText& src, int line, int col, int endCol, const std::string& newText,
                   std::string& before, std::string& error) {
    if (line <= 0 || col <= 0 || endCol < col) {
        error = "这一段没有源码位置（内部错误）";
        return false;
    }
    const std::size_t ln = static_cast<std::size_t>(line);
    if (ln >= src.lineBegin.size()) {
        error = "行号超出文件范围";
        return false;
    }
    const std::size_t base = src.lineBegin[ln];
    const std::size_t startIn = src.byteInLine(ln, col);
    const std::size_t endIn = src.byteInLine(ln, endCol + 1);
    if (endIn <= startIn) {
        error = "定位不到这一段";
        return false;
    }
    before = src.text.substr(base + startIn, endIn - startIn);
    if (before == newText) return true;  // 没变
    src.text = src.text.substr(0, base + startIn) + newText + src.text.substr(base + endIn);
    src.rebuild();
    return true;
}

// 把某个关键帧的时间替换成 newTime：只动源码里那一段数字，别的字节不碰。
bool setKeyframeTimeText(SourceText& src, const ed::Keyframe& k, double newTime,
                         std::string& before, std::string& error) {
    if (!k.timeLiteral) {
        error = "这个关键帧的时间是表达式（`@t1` 之类），拖动会冲掉推导；先改成数字再拖";
        return false;
    }
    return applySpanText(src, k.timeLine, k.timeCol, k.timeEndCol, formatTime(newTime), before,
                         error);
}

// ===========================================================================
// 时间线 / 体检
// ===========================================================================

void syncTimeline(Editor& e) {
    // 时长以 v1 折出来的为准（§4：global.duration 优先，否则最晚的键，再不行 2 秒）——
    // 和播放器 / 导出算的是同一个数，编辑器里的总帧数才不会和成片差一帧。
    e.totalFrames = static_cast<long long>(std::llround(e.v1Prepared.duration * e.fps));
    if (e.totalFrames < 1) e.totalFrames = 1;
    if (e.frame >= e.totalFrames) e.frame = e.totalFrames - 1;
    if (e.frame < 0) e.frame = 0;
}

void setFrame(Editor& e, long long frame) {
    e.frame = std::clamp<long long>(frame, 0, std::max(0LL, e.totalFrames - 1));
}

// 两个值是不是同一个（体检用：整条轨道值都一样 == 常量）
bool sameValue(const ed::Value& a, const ed::Value& b) {
    using ed::ValueKind;
    if (a.kind != b.kind) return false;
    switch (a.kind) {
        case ValueKind::Number:
            return a.number.role == b.number.role && a.number.value == b.number.value;
        case ValueKind::Vec2:
            return a.vec.x == b.vec.x && a.vec.y == b.vec.y;
        case ValueKind::Color:
            return a.color.role == b.color.role && a.text == b.text;
        default:
            return a.text == b.text;
    }
}

// ---- 体检：纯声明扫描，不跑求值（重新加载 / 重新解析时算一次）----
//
// 只报**解析期管不到**的东西。两条已经试过了，是死路，别写回来：
//   · 只有 1 个关键帧的轨道 —— 解析期就报错（「轨道只有一个关键帧」）；
//   · 节点重名 —— 链接期就报错（「节点名 `x` 重复了」）。
void collectFindings(Editor& e) {
    e.findings.clear();
    const double duration = static_cast<double>(e.totalFrames) / std::max(1.0, e.fps);

    for (const NodeRef& ref : e.flat) {
        const ed::NodeDecl& n = *ref.node;
        for (const ed::PropDecl& p : n.props) {
            const ed::Track& tr = p.track;
            if (tr.isExpr) continue;

            // 属性 key 是 v1 的完整路径（`stack.visible` / `stack.alpha`），不是 v0.2 的裸名 ——
            // 视图模型换了之后这两条体检最容易静默失效，所以在这里写全。
            if (p.key == "stack.visible" && tr.isConstant &&
                tr.constant.kind == ed::ValueKind::Word && tr.constant.text == "off") {
                e.findings.push_back(
                    Finding{tr.line, "`stack.visible = off` 的节点永远不画（可以删掉）"});
            }
            if (p.key == "stack.alpha" && tr.isConstant &&
                tr.constant.kind == ed::ValueKind::Number) {
                const double v = tr.constant.number.value;
                if (v >= 0.999) {
                    e.findings.push_back(
                        Finding{tr.line, "`stack.alpha` 恒为 1（默认就是 1，可以删掉）"});
                } else if (v <= 0.001) {
                    e.findings.push_back(
                        Finding{tr.line, "`stack.alpha` 恒为 0（这个节点一直不显示）"});
                }
            }
            if (tr.keys.size() >= 2) {
                const double first = tr.keys.front().time;
                const double last = tr.keys.back().time;
                if (last < 0.0 || first > duration) {
                    e.findings.push_back(Finding{tr.line,
                                                 "`" + p.key + "` 整条轨道落在时长之外（" +
                                                     countText(static_cast<long long>(first)) +
                                                     "s ~ " +
                                                     countText(static_cast<long long>(last)) +
                                                     "s）→ 永远被 clamp，动不了"});
                } else if (last > duration + 0.001) {
                    e.findings.push_back(Finding{tr.line,
                                                 "`" + p.key + "` 最后一个关键帧在 " +
                                                     countText(static_cast<long long>(last)) +
                                                     "s，超过时长；后半段看不到"});
                }
                bool allSame = true;
                for (const ed::Keyframe& k : tr.keys) {
                    if (!sameValue(k.value, tr.keys.front().value)) {
                        allSame = false;
                        break;
                    }
                }
                if (allSame) {
                    e.findings.push_back(Finding{tr.line,
                                                 "`" + p.key +
                                                     "` 所有关键帧的值都一样 —— 等于常量，可以只写一个值"});
                }
            }
        }
    }

    if (e.flat.empty()) {
        e.findings.push_back(Finding{0, "场景里没有节点（空场景）"});
    } else if (e.flat.size() > 300) {
        e.findings.push_back(Finding{0, "节点 " + countText(static_cast<long long>(e.flat.size())) +
                                            " 个 —— 同形状的东西可以考虑用 `repeat` 收成一份"});
    }
}

// ===========================================================================
// 文本工作区：一切改文本的动作都从这里过
// ===========================================================================

void invalidateTokens(Editor& e) { e.tokensDirty = true; }

// 默认选中第一个「有东西可看」的节点（有轨道/关键帧的那个），右栏一打开就有内容
void pickDefaultSelection(Editor& e) {
    for (std::size_t i = 0; i < e.flat.size(); ++i) {
        const ed::NodeDecl* n = e.flat[i].node;
        for (const ed::PropDecl& p : n->props) {
            if (p.track.isExpr || !p.track.keys.empty()) {
                e.selected = static_cast<int>(i);
                return;
            }
        }
    }
    e.selected = e.flat.empty() ? -1 : 0;
}

// 磁盘上的内容还是不是「我们认识的那一版」？
// 打字是**自动写盘**的，所以必须挡一下「打开之后别人（另一个窗口 / 外部编辑器 / git）
// 改过这个文件」—— 不然一次按键就把别人的改动吞掉，而屏幕上什么异常都看不到。
bool diskStillOurs(const Editor& e) {
    SourceText disk;
    std::string error;
    if (!readAllText(e.path, disk, error)) return false;  // 读不到也算「不是我们的」
    return disk.text == e.savedText && disk.bom == e.src.bom;
}

// 写盘。force = true 表示「用户明确要求覆盖」（`:save`），跳过外部改动检查。
bool saveText(Editor& e, bool force, std::string& error) {
    if (e.readOnly) return true;  // 截图模式只画不写
    if (!force && !diskStillOurs(e)) {
        error = "文件在打开之后被外部改过（不是这个窗口写的），这一笔没有写盘。"
                "先 :reload 看一遍，确定要覆盖就 :save";
        return false;
    }
    return writeAllText(e.path, e.src, error);
}

// 把工作区文本换成 next：
//   · 换完之后重新解析；不通过就只留一份 + 记 parseError（磁盘不动）
//   · 通过就刷新场景 / 面板 / 热条，并按 save 决定写不写盘
// 返回 true = 现在磁盘上的内容和内存一致（或本来就不需要写）。
bool applyText(Editor& e, const std::string& next, bool save) {
    const bool changed = (next != e.src.text);
    if (changed) {
        e.src.text = next;
        e.src.rebuild();
        invalidateTokens(e);
    }

    // 场景前端只有 v1（design\mfscene-v1.md）：解析 → 链接 → 视图模型。
    // 报错文案与行列都用 v1 的（§11 的源窗口），UI 只认 errorLine / errorCol。
    v1::Scene v1Scene;  // 第 ③ 步预览求值要用它，先在这儿接住
    ed::SceneDecl decl;
    std::string error;
    int errorLine = 0;
    int errorCol = 0;
    if (!parseForEditor(e.src.text, e.path, v1Scene, decl, error, errorLine, errorCol)) {
        e.parseError = error;
        // 结构化位置：UI 靠它做「点横幅跳到出错那一行」
        e.errorLine = errorLine;
        e.errorCol = errorCol > 0 ? errorCol : 1;
        e.dirty = (e.src.text != e.savedText);
        return false;
    }

    e.parseError.clear();
    e.errorLine = 0;
    e.errorCol = 0;
    adoptScene(e, std::move(v1Scene));
    e.scene = std::move(decl);
    e.flat.clear();
    flattenNodes(e.scene.children, 0, e.flat);
    if (e.selected < 0 || e.selected >= static_cast<int>(e.flat.size())) {
        e.selected = -1;
        pickDefaultSelection(e);
    }
    syncTimeline(e);
    collectFindings(e);
    // 热条只在「场景真的变了」时重采：加载时 heat 还是空的（那等于场景变了），
    // 之后每次改文本都重采一遍（24 个点，每个心跳一个，开窗不卡）。
    if (changed || e.heat.empty()) resetHeat(e);

    if (save && e.src.text != e.savedText) {
        if (e.readOnly) {
            // 截图模式：只画不写。当成「已经和磁盘一致」，免得标题上挂个星号
            e.savedText = e.src.text;
        } else {
            std::string ioError;
            if (!saveText(e, /*force=*/false, ioError)) {
                e.loadError = ioError;
                e.dirty = true;
                return false;
            }
            e.savedText = e.src.text;
            e.loadError.clear();
        }
    }
    e.dirty = (e.src.text != e.savedText);
    return true;
}

// 一次编辑：改文本 + 入撤销栈 + 把光标摆到 caretByte。
// 编辑器里所有「改一个字符」的动作都走这里，所以撤销栈的粒度就是一次按键。
void applyEdit(Editor& e, const std::string& next, std::size_t caretByte, std::size_t start,
               const std::string& before, const std::string& after) {
    applyText(e, next, true);
    e.undoStack.push_back(EditRecord{start, before, after});
    if (e.undoStack.size() > 400) e.undoStack.erase(e.undoStack.begin());
    // 新的编辑让「重做」失去意义（标准行为：撤销之后又打字，redo 就没了）
    e.redoStack.clear();
    int line = 1;
    int col = 1;
    e.src.caretFromByte(caretByte, line, col);
    e.text.caretLine = line;
    e.text.caretCol = col;
    e.text.anchorLine = line;  // 编辑之后选区收在光标处
    e.text.anchorCol = col;
    e.text.goalCol = -1;
}

// 行内第 col 列（1 起）的字节偏移：光标操作全用它
std::size_t byteAt(Editor& e, int line, int col) { return e.src.byteAt(line, col); }

int lineCols(const Editor& e, int line) {
    const std::string text = e.src.lineText(line);
    int n = 0;
    for (char c : text) {
        if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) ++n;
    }
    return n;
}

bool isIdentChar(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           c == '-';
}

// 光标左边连续的身份字符（补全前缀）
std::string identPrefix(const Editor& e, int line, int col) {
    const std::string text = e.src.lineText(line);
    const std::size_t caret = e.src.byteInLine(static_cast<std::size_t>(line), col);
    std::size_t p = caret;
    while (p > 0) {
        // 往前退一个码点
        std::size_t q = p - 1;
        while (q > 0 && (static_cast<unsigned char>(text[q]) & 0xC0) == 0x80) --q;
        if (!isIdentChar(static_cast<unsigned char>(text[q]))) break;
        p = q;
    }
    return text.substr(p, caret - p);
}

// ===========================================================================
// 补全：词表全部来自 v1 的只读名字表 + 文件里已有的标识符
// ===========================================================================
// 这是「词法补全」而不是语义补全：它只知道**这门语言有哪些词**，不知道
// 「这个位置该不该出现这个词」。够用 —— 场景文件里八成的时间是在敲属性名。
//
// 表全部从 v1_names.hpp 读（类型词 / 属性路径 / 枚举词 / 颜色角色 / 函数 / 内建值 /
// 关键字 / 缓动），编辑器不另抄语言知识：`--link` 认什么，补全就给什么。

struct WordPool {
    std::vector<CompItem> items;
    std::set<std::string> words;  // 词本身（去重 + 判断「文件里那个词是不是语言词」）
    bool built = false;
};

// 多级属性路径的每一段（去重、按字母序）：`place.at` → at / place。
std::vector<std::string> pathSegments(const std::vector<std::string>& paths) {
    std::set<std::string> segs;
    for (const std::string& path : paths) {
        std::size_t from = 0;
        for (;;) {
            const std::size_t dot = path.find('.', from);
            const std::size_t len = (dot == std::string::npos) ? std::string::npos : dot - from;
            segs.insert(path.substr(from, len));
            if (dot == std::string::npos) break;
            from = dot + 1;
        }
    }
    return std::vector<std::string>(segs.begin(), segs.end());
}

const WordPool& wordPool() {
    static const WordPool pool = [] {
        WordPool p;
        const auto add = [&p](const std::string& text, const char* note) {
            if (!p.words.insert(text).second) return;  // 同一个词只进一次（先到的分类说话）
            p.items.push_back(CompItem{text, note});
        };

        std::vector<std::string> types;
        std::vector<std::string> reserved;
        std::vector<std::string> paths;
        std::vector<std::string> roles;
        std::vector<std::string> funcs;
        std::vector<std::string> values;
        std::vector<std::string> keywords;
        std::vector<std::string> easings;
        v1::typeNames(types);
        v1::reservedTypeNames(reserved);
        v1::allAttrPathNames(paths);
        v1::colorRoleNames(roles);
        v1::functionNames(funcs);
        v1::builtinValueNames(values);
        v1::keywordNames(keywords);
        v1::easingNames(easings);

        for (const std::string& s : keywords) add(s, "关键字");
        for (const std::string& s : types) add(s, "类型");
        for (const std::string& s : reserved) add(s, "类型（未实现）");
        for (const std::string& s : funcs) add(s, "函数");
        for (const std::string& s : values) add(s, "内建值");
        // 属性路径是多级的（`place.at` / `paint.color`）：每一段都进池 ——
        // `.place.` 之后补 `at`、`.p` 之后补 `paint` / `pivot` 都靠它（补全是一次补一级）。
        for (const std::string& field : pathSegments(paths)) add(field, "属性");
        for (const std::string& path : paths) {
            std::vector<std::string> words;
            v1::attrEnumWords(path, words);
            for (const std::string& w : words) add(w, "词");
        }
        for (const std::string& s : roles) add(s, "颜色");
        for (const std::string& s : easings) add(s, "缓动");
        p.built = true;
        return p;
    }();
    return pool;
}

std::string lowerAscii2(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}// 从文件里已经出现过的标识符（节点名 / 走过的属性名）现收一份。
// **语言词跳过**：它们已经在补全池里了，再列一遍只会让同一个词出现两次。
void collectFileWords(const Editor& e, std::vector<CompItem>& out) {
    std::vector<std::string> seen;
    for (const ed::Token& t : e.tokens) {
        if (t.kind != ed::TokKind::Ident) continue;
        if (t.text.size() < 2) continue;
        if (wordPool().words.count(t.text) != 0) continue;  // 语言词：池里有了
        if (std::find(seen.begin(), seen.end(), t.text) != seen.end()) continue;
        seen.push_back(t.text);
        if (seen.size() > 60) break;
        out.push_back(CompItem{t.text, "文件里"});
    }
}

bool compContextIsProp(Editor& e) {
    // 前缀左边那个字符是 `.` → 这多半是在写属性名
    const std::string text = e.src.lineText(e.text.caretLine);
    const std::size_t caret = e.src.byteInLine(static_cast<std::size_t>(e.text.caretLine),
                                              e.text.caretCol);
    std::size_t p = caret;
    while (p > 0) {
        std::size_t q = p - 1;
        while (q > 0 && (static_cast<unsigned char>(text[q]) & 0xC0) == 0x80) --q;
        if (!isIdentChar(static_cast<unsigned char>(text[q]))) {
            return text[q] == '.';
        }
        p = q;
    }
    return false;
}

void compCancel(Editor& e) {
    e.text.comp = false;
    e.text.items.clear();
    e.text.compPrefix.clear();
    e.text.compSel = 0;
    e.text.compScroll = 0;
}

// 重建候选。force = 前缀还没打出来也弹（`.` 之后 / Ctrl+空格）
void compRefresh(Editor& e, bool force) {
    const std::string prefix = identPrefix(e, e.text.caretLine, e.text.caretCol);
    const bool propCtx = compContextIsProp(e);
    if (prefix.empty() && !force) {
        compCancel(e);
        return;
    }

    std::vector<CompItem> pool;
    if (propCtx) {
        // `.` 之后：属性（写全的路径 + 每一段）+ 颜色角色。
        // 属性是多级路径，所以 `place.at` 和 `place` / `at` 都当候选 ——
        // 在 `.` 后面接受 `place.at` 一次补到位；在 `.place.` 后面接受 `at` 也对。
        std::vector<std::string> paths;
        v1::allAttrPathNames(paths);
        for (const std::string& s : paths) pool.push_back(CompItem{s, "属性"});
        for (const std::string& s : pathSegments(paths)) pool.push_back(CompItem{s, "属性"});
        std::vector<std::string> roles;
        v1::colorRoleNames(roles);
        for (const std::string& s : roles) pool.push_back(CompItem{s, "颜色"});
    } else {
        pool = wordPool().items;
        collectFileWords(e, pool);
    }

    const std::string lower = lowerAscii2(prefix);
    std::vector<CompItem> hits;
    for (const CompItem& it : pool) {
        if (!prefix.empty() && lowerAscii2(it.text).compare(0, lower.size(), lower) != 0) continue;
        if (!prefix.empty() && it.text == prefix) continue;  // 已经是完整的词，不用补
        hits.push_back(it);
        if (hits.size() >= 40) break;
    }
    if (hits.empty()) {
        compCancel(e);
        return;
    }
    // 短的在前（更像「同一个词的开头」），同长度按字母
    std::stable_sort(hits.begin(), hits.end(), [](const CompItem& a, const CompItem& b) {
        if (a.text.size() != b.text.size()) return a.text.size() < b.text.size();
        return a.text < b.text;
    });

    e.text.comp = true;
    e.text.items = std::move(hits);
    e.text.compPrefix = prefix;
    e.text.compSel = 0;
    e.text.compScroll = 0;
    e.text.compLine = e.text.caretLine;
    // 前缀长度要按**码点**数回来：`identPrefix` 给的是字节串，中文标识符（很少见，
    // 但 `let 甲 = 1` 是合法的）按字节减列号会把替换区间算到左边去。
    int prefixCols = 0;
    for (char ch : prefix) {
        if ((static_cast<unsigned char>(ch) & 0xC0) != 0x80) ++prefixCols;
    }
    e.text.compCol = e.text.caretCol - prefixCols;
}

void compMove(Editor& e, int delta) {
    if (!e.text.comp || e.text.items.empty()) return;
    const int n = static_cast<int>(e.text.items.size());
    e.text.compSel = ((e.text.compSel + delta) % n + n) % n;
    const int rows = 8;
    if (e.text.compSel < e.text.compScroll) e.text.compScroll = e.text.compSel;
    if (e.text.compSel >= e.text.compScroll + rows) e.text.compScroll = e.text.compSel - rows + 1;
}

bool compAccept(Editor& e) {
    if (!e.text.comp || e.text.items.empty()) return false;
    const std::string word = e.text.items[static_cast<std::size_t>(
                                    std::clamp(e.text.compSel, 0, static_cast<int>(e.text.items.size()) - 1))]
                                .text;
    const std::size_t from = byteAt(e, e.text.compLine, e.text.compCol);
    const std::size_t to = byteAt(e, e.text.caretLine, e.text.caretCol);
    if (to < from) {
        compCancel(e);
        return false;
    }
    std::string next = e.src.text.substr(0, from) + word + e.src.text.substr(to);
    compCancel(e);
    applyEdit(e, next, from + word.size(), from, e.src.text.substr(from, to - from), word);
    return true;
}

// ===========================================================================
// 选区：就是两个点 (anchor, caret)，顺序无关
// ===========================================================================
// 没有 "hasSelection" 这种独立状态：anchor == caret 就是没选。
// 这样可以少一个能跟真相对不上的 bool（关窗、换文件、撤销之后忘记清它）。

struct SelSpan {
    int line0 = 1;  // 前面那个端点（行 / 码点列，都 1 起）
    int col0 = 1;
    int line1 = 1;  // 后面那个端点
    int col1 = 1;
};

SelSpan selectionSpan(const Editor& e) {
    const TextState& t = e.text;
    SelSpan s;
    const bool anchorFirst = (t.anchorLine < t.caretLine) ||
                             (t.anchorLine == t.caretLine && t.anchorCol <= t.caretCol);
    s.line0 = anchorFirst ? t.anchorLine : t.caretLine;
    s.col0 = anchorFirst ? t.anchorCol : t.caretCol;
    s.line1 = anchorFirst ? t.caretLine : t.anchorLine;
    s.col1 = anchorFirst ? t.caretCol : t.anchorCol;
    // 夹到文件范围里（换文件 / 撤销之后端点可能落在外面）
    const int lines = std::max(1, e.src.lineCount());
    s.line0 = std::clamp(s.line0, 1, lines);
    s.line1 = std::clamp(s.line1, 1, lines);
    if (s.line1 < s.line0) {
        std::swap(s.line0, s.line1);
        std::swap(s.col0, s.col1);
    }
    s.col0 = std::clamp(s.col0, 1, lineCols(e, s.line0) + 1);
    s.col1 = std::clamp(s.col1, 1, lineCols(e, s.line1) + 1);
    if (s.line0 == s.line1 && s.col1 < s.col0) std::swap(s.col0, s.col1);
    return s;
}

std::size_t selectionFrom(const Editor& e) {
    const SelSpan s = selectionSpan(e);
    return e.src.byteAt(s.line0, s.col0);
}

std::size_t selectionTo(const Editor& e) {
    const SelSpan s = selectionSpan(e);
    return e.src.byteAt(s.line1, s.col1);
}

std::string selectionText(const Editor& e) {
    if (!e.text.hasSelection()) return std::string();
    const std::size_t a = selectionFrom(e);
    const std::size_t b = selectionTo(e);
    if (b <= a) return std::string();
    return e.src.text.substr(a, b - a);
}

// ===========================================================================
// 文本编辑动作
// ===========================================================================
// 一次编辑统一走 replaceRange：把 [from,to) 换成 s，**一条撤销记录**。
// 「有选区时先删掉再插」也走它 —— 于是选区删除 + 输入是一次可撤销的动作，
// 而不是两次（用户按一次 Ctrl+Z 就该回到按之前）。

void replaceRange(Editor& e, std::size_t from, std::size_t to, const std::string& s,
                  std::size_t caretByte) {
    if (to < from) std::swap(from, to);
    const std::string before = e.src.text.substr(from, to - from);
    if (before == s) return;
    std::string next = e.src.text.substr(0, from) + s + e.src.text.substr(to);
    applyEdit(e, next, caretByte, from, before, s);
}

void insertText(Editor& e, const std::string& s) {
    if (s.empty()) return;
    if (e.text.hasSelection()) {
        const std::size_t from = selectionFrom(e);
        const std::size_t to = selectionTo(e);
        replaceRange(e, from, to, s, from + s.size());
        return;
    }
    const std::size_t at = byteAt(e, e.text.caretLine, e.text.caretCol);
    replaceRange(e, at, at, s, at + s.size());
}

bool deleteSelection(Editor& e) {
    if (!e.text.hasSelection()) return false;
    const std::size_t from = selectionFrom(e);
    const std::size_t to = selectionTo(e);
    replaceRange(e, from, to, std::string(), from);
    return true;
}

void deleteBack(Editor& e) {
    if (deleteSelection(e)) return;  // 有选区：删选区，不碰相邻字符
    const std::size_t at = byteAt(e, e.text.caretLine, e.text.caretCol);
    if (at == 0) return;
    std::size_t from = at - 1;
    // CRLF 是一对：只删掉 `\n` 会在行尾留一个孤立的 `\r`
    if (e.src.text[from] == '\n' && from > 0 && e.src.text[from - 1] == '\r') --from;
    while (from > 0 && (static_cast<unsigned char>(e.src.text[from]) & 0xC0) == 0x80) --from;
    replaceRange(e, from, at, std::string(), from);
}

void deleteForward(Editor& e) {
    if (deleteSelection(e)) return;
    const std::size_t at = byteAt(e, e.text.caretLine, e.text.caretCol);
    if (at >= e.src.text.size()) return;
    std::size_t to = at + 1;
    if (e.src.text[at] == '\r' && to < e.src.text.size() && e.src.text[to] == '\n') ++to;
    while (to < e.src.text.size() && (static_cast<unsigned char>(e.src.text[to]) & 0xC0) == 0x80) {
        ++to;
    }
    replaceRange(e, at, to, std::string(), at);
}

// 回车：带上当前行的缩进（写场景时块里再套块，不缩进很快就看不懂了）
// 换行符跟**文件原本的风格**走：CRLF 的文件里插 LF，文件就永久变成混合换行。
void insertNewline(Editor& e) {
    const std::string line = e.src.lineText(e.text.caretLine);
    std::string indent;
    for (char c : line) {
        if (c == ' ' || c == '\t') indent.push_back(c);
        else break;
    }
    insertText(e, std::string(e.src.eol()) + indent);
}

// Tab：补全开着就接受候选，否则插两个空格（对齐到 2 的倍数）
void insertTab(Editor& e) {
    if (e.text.comp && compAccept(e)) return;
    const int to = ((e.text.caretCol - 1) / 2 + 1) * 2 + 1;
    insertText(e, std::string(static_cast<std::size_t>(std::max(1, to - e.text.caretCol)), ' '));
}

void moveCaret(Editor& e, int dLine, int dCol) {
    const int lines = std::max(1, e.src.lineCount());
    if (dLine != 0) {
        if (e.text.goalCol < 0) e.text.goalCol = e.text.caretCol;
        e.text.caretLine = std::clamp(e.text.caretLine + dLine, 1, lines);
        e.text.caretCol = std::clamp(e.text.goalCol, 1, lineCols(e, e.text.caretLine) + 1);
        return;
    }
    e.text.goalCol = -1;
    int line = e.text.caretLine;
    int col = e.text.caretCol + dCol;
    if (col < 1) {
        if (line > 1) {
            line -= 1;
            col = lineCols(e, line) + 1;
        } else {
            col = 1;
        }
    } else if (col > lineCols(e, line) + 1) {
        if (line < lines) {
            line += 1;
            col = 1;
        } else {
            col = lineCols(e, line) + 1;
        }
    }
    e.text.caretLine = line;
    e.text.caretCol = col;
}

// 带选区的光标移动：shift = 拖动选区另一端（anchor 不动）
//
// **不按 shift 也要把 anchor 拖走**：`moveCaret` 只动光标那一端，anchor 留在原地，
// 于是「没选区的方向键移动」会凭空造出一个 1 字符的选区 —— 症状是一按方向键就
// 好像按住 shift 在选，而且选中的是移动的**反面**（往左走就框住右边的字）；
// 下一次再按又先塌陷选区再走一步，看着就是「一下跳两格」，接着打的字把那截选区替换掉。
// 这一条以前只在「移动前就有选区」的分支里处理 anchor，正常移动那条路漏了。
void moveCaretKey(Editor& e, int dLine, int dCol, bool extend) {
    const TextState before = e.text;
    if (!extend && before.hasSelection()) {
        // 不按 shift 的方向键：先收成「选区的一端」，再走一步 —— 和记事本一致
        const SelSpan s = selectionSpan(e);
        const bool toStart = (dLine < 0) || (dLine == 0 && dCol < 0);
        e.text.caretLine = toStart ? s.line0 : s.line1;
        e.text.caretCol = toStart ? s.col0 : s.col1;
        e.text.clearSelection();
        e.text.goalCol = -1;
        moveCaret(e, dLine, dCol);
        e.text.clearSelection();  // 走完这一步 anchor 还要跟着，否则又冒出选区
        return;
    }
    moveCaret(e, dLine, dCol);
    if (extend) {
        // 原来没选：锚点落在移动前的位置
        if (!before.hasSelection()) {
            e.text.anchorLine = before.caretLine;
            e.text.anchorCol = before.caretCol;
        }
    } else {
        e.text.clearSelection();  // 没选区就是「光标走、选区不出现」
    }
}

void selectAll(Editor& e) {
    e.text.anchorLine = 1;
    e.text.anchorCol = 1;
    e.text.caretLine = e.src.lineCount();
    e.text.caretCol = lineCols(e, e.text.caretLine) + 1;
}

// 双击选词：规则和补全前缀同一套（`isIdentChar`），不另写一套边界判定。
//
// **列必须是「码点数」，不是字节偏移**：以前这里直接 `1 + b`（b 是行内字节偏移），
// 一行里只要有中文，字节数就是码点数的三倍 —— 于是双击中文注释里的英文单词，
// 选出来的区间会甩到右边去（选中半截、或者干脆什么都没选，再打字就是把别处的字顶掉）。
int colOfByteInLine(const std::string& line, std::size_t bytePos) {
    const std::size_t end = std::min(bytePos, line.size());
    int cp = 1;
    for (std::size_t i = 0; i < end; ++i) {
        if ((static_cast<unsigned char>(line[i]) & 0xC0) != 0x80) ++cp;
    }
    return cp;
}

void selectWordAtCaret(Editor& e) {
    const int line = e.text.caretLine;
    const std::string text = e.src.lineText(line);
    const std::size_t caret = e.src.byteInLine(static_cast<std::size_t>(line), e.text.caretCol);
    std::size_t b = caret;
    while (b > 0) {
        std::size_t q = b - 1;
        while (q > 0 && (static_cast<unsigned char>(text[q]) & 0xC0) == 0x80) --q;
        if (!isIdentChar(static_cast<unsigned char>(text[q]))) break;
        b = q;
    }
    std::size_t f = caret;
    while (f < text.size() && isIdentChar(static_cast<unsigned char>(text[f]))) ++f;
    e.text.anchorLine = line;
    e.text.anchorCol = colOfByteInLine(text, b);
    e.text.caretLine = line;
    e.text.caretCol = colOfByteInLine(text, f);
}

void selectLineAtCaret(Editor& e) {
    e.text.anchorLine = e.text.caretLine;
    e.text.anchorCol = 1;
    e.text.caretCol = lineCols(e, e.text.caretLine) + 1;
}

void setCaret(Editor& e, int line, int col, bool extend) {
    const TextState before = e.text;
    const int lines = std::max(1, e.src.lineCount());
    e.text.caretLine = std::clamp(line, 1, lines);
    e.text.caretCol = std::clamp(col, 1, lineCols(e, e.text.caretLine) + 1);
    e.text.goalCol = -1;
    if (extend) {
        if (!before.hasSelection()) {
            e.text.anchorLine = before.caretLine;
            e.text.anchorCol = before.caretCol;
        }
    } else {
        e.text.clearSelection();
    }
}

// ===========================================================================
// 剪贴板（CF_UNICODETEXT）
// ===========================================================================
// 程序内部一律 UTF-8，只有这两行和系统打交道时才转 UTF-16。

bool setClipboardUtf8(const std::string& utf8) {
    const std::wstring w = toWide(utf8);
    if (w.empty()) return false;
    if (!::OpenClipboard(nullptr)) return false;
    bool ok = false;
    if (::EmptyClipboard()) {
        const std::size_t bytes = (w.size() + 1) * sizeof(wchar_t);
        HGLOBAL mem = ::GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (mem != nullptr) {
            void* dst = ::GlobalLock(mem);
            if (dst != nullptr) {
                std::memcpy(dst, w.c_str(), bytes);
                ::GlobalUnlock(mem);
                // SetClipboardData 成功后所有权归系统，不能再 GlobalFree
                ok = ::SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
            }
            if (!ok) ::GlobalFree(mem);
        }
    }
    ::CloseClipboard();
    return ok;
}

std::string getClipboardUtf8() {
    if (!::OpenClipboard(nullptr)) return std::string();
    std::string out;
    HANDLE h = ::GetClipboardData(CF_UNICODETEXT);
    if (h != nullptr) {
        const wchar_t* src = static_cast<const wchar_t*>(::GlobalLock(h));
        if (src != nullptr) {
            out = toUtf8(std::wstring(src));
            ::GlobalUnlock(h);
        }
    }
    ::CloseClipboard();
    return out;
}

// 粘贴进来的文本要先「驯化」：换行统一成这个文件的风格（CRLF 文件里粘进 LF，
// 文件就永久变成混合换行，`改回后逐字节相同` 那条验收就废了），控制字符一律丢掉。
std::string normalizePastedText(const std::string& raw, const char* eol) {
    std::string out;
    out.reserve(raw.size() + 16);
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(raw[i]);
        if (c == '\r') {
            if (i + 1 < raw.size() && raw[i + 1] == '\n') ++i;  // CRLF → 一个换行
            out += eol;
        } else if (c == '\n') {
            out += eol;
        } else if (c == '\t' || c >= 0x20) {
            out.push_back(raw[i]);
        }
        // 其它控制字符（含 NUL）丢掉
    }
    return out;
}

bool copySelection(Editor& e) {
    if (!e.text.hasSelection()) return false;
    // CF_UNICODETEXT 的约定是 CRLF：直接塞 LF 的话，粘到记事本 / Excel 里会变成一行。
    // 粘回来时 normalizePastedText 会再换回这个文件自己的风格，所以一来一回无损。
    return setClipboardUtf8(normalizePastedText(selectionText(e), "\r\n"));
}

bool cutSelection(Editor& e) {
    if (!e.text.hasSelection()) return false;
    if (!copySelection(e)) return false;
    return deleteSelection(e);
}

bool pasteAtCaret(Editor& e) {
    const std::string raw = getClipboardUtf8();
    if (raw.empty()) return false;
    const std::string s = normalizePastedText(raw, e.src.eol());
    if (s.empty()) return false;
    insertText(e, s);
    return true;
}

// ===========================================================================
// 查找（Ctrl+F）/ 跳行
// ===========================================================================
// 纯子串匹配，不走正则：查的都是 `alpha` / `tick-gap` 这种名字，正则只会多一层要记的东西。
// **智能大小写**：查询里有大写就区分大小写，全小写就不区分 —— 想精确时打个大写字母就行。

std::string lowerAsciiCopy(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

// 光标所在字节（查找的起点）
std::size_t caretByteNow(const Editor& e) {
    return e.src.byteAt(e.text.caretLine, e.text.caretCol);
}

// 打进来的字归谁：只有查找栏**有焦点**时才归它。开着但没焦点 = 只显示命中，
// 字该进正文（这条踩过：点回正文接着打字，字全进了查询框）。
bool typingGoesToFind(const Editor& e) {
    return e.find.open && e.find.focused && e.focus == Focus::Text;
}

void findRefresh(Editor& e) {
    FindState& f = e.find;
    f.hits.clear();
    f.valid = true;
    if (f.query.empty()) {
        f.current = -1;
        return;
    }
    bool caseSensitive = false;
    for (unsigned char c : f.query) {
        if (c >= 'A' && c <= 'Z') caseSensitive = true;
    }
    const std::string text =
        caseSensitive ? e.src.text : lowerAsciiCopy(e.src.text);
    const std::string needle = caseSensitive ? f.query : lowerAsciiCopy(f.query);
    for (std::size_t at = text.find(needle); at != std::string::npos;
         at = text.find(needle, at + 1)) {
        f.hits.push_back({at, at + needle.size()});
    }
    f.current = -1;
}

// 选中第 next 个命中（画选区靠的就是这两个端点）
void findSelect(Editor& e, int next) {
    FindState& f = e.find;
    if (next < 0 || next >= static_cast<int>(f.hits.size())) return;
    f.current = next;
    const auto hit = f.hits[static_cast<std::size_t>(next)];
    int l0 = 1;
    int c0 = 1;
    int l1 = 1;
    int c1 = 1;
    e.src.caretFromByte(hit.first, l0, c0);
    e.src.caretFromByte(hit.second, l1, c1);
    e.text.anchorLine = l0;
    e.text.anchorCol = c0;
    e.text.caretLine = l1;
    e.text.caretCol = c1;
    e.text.goalCol = -1;
}

// 从 `fromByte` 往后（dir >= 0）或往前找第一个命中
int findIndexFrom(const FindState& f, std::size_t fromByte, int dir) {
    int next = -1;
    if (dir >= 0) {
        for (std::size_t i = 0; i < f.hits.size(); ++i) {
            if (f.hits[i].first >= fromByte) {
                next = static_cast<int>(i);
                break;
            }
        }
        if (next < 0) next = 0;  // 后面没有了就绕回开头
    } else {
        for (std::size_t i = f.hits.size(); i-- > 0;) {
            if (f.hits[i].second <= fromByte) {
                next = static_cast<int>(i);
                break;
            }
        }
        if (next < 0) next = static_cast<int>(f.hits.size()) - 1;
    }
    return next;
}

// 跳到下一个 / 上一个匹配（把那一处选中）。dir = +1 下一个 / -1 上一个；到头就绕回去。
bool findStep(Editor& e, int dir, bool fromCaret) {
    FindState& f = e.find;
    if (!f.valid) findRefresh(e);
    if (f.hits.empty()) {
        f.current = -1;
        return false;
    }
    int next = f.current;
    if (fromCaret || next < 0) {
        next = findIndexFrom(f, caretByteNow(e), dir);
    } else {
        const int n = static_cast<int>(f.hits.size());
        next = ((next + dir) % n + n) % n;
    }
    findSelect(e, next);
    return true;
}

// 边打字边定位：**起点固定**在打开查找栏那一刻的光标（`origin`），不是当前选中的末尾。
// 以前每个字都从「上一个命中的末尾」往后找，于是打 `alp` 这三个字母就往下跳了三处。
void findFollowTyping(Editor& e) {
    FindState& f = e.find;
    if (!f.valid) findRefresh(e);
    if (f.hits.empty()) {
        f.current = -1;
        return;
    }
    findSelect(e, findIndexFrom(f, f.origin, +1));
}

void findOpen(Editor& e) {
    e.find.open = true;
    e.find.focused = true;
    e.find.origin = caretByteNow(e);
    findRefresh(e);
    if (!e.find.query.empty()) findStep(e, +1, /*fromCaret=*/true);
}

void findClose(Editor& e) {
    e.find.open = false;
    e.find.focused = false;
    e.find.hits.clear();
    e.find.current = -1;
    e.find.valid = false;
}

// 把光标挪到第 line 行第 col 列，并把文本视图打开（点错误横幅 / 体检行都用它）
void jumpToLine(Editor& e, int line, int col) {
    if (line <= 0) return;
    setView(e, ViewText, true);
    setFocus(e, Focus::Text);
    setCaret(e, line, std::max(1, col), false);
    ensureCaretVisible(e, layoutFor(e));
}

// ===========================================================================
// 撤销 / 重做
// ===========================================================================
// 一条 EditRecord 同时描述「改前」和「改后」，所以撤销和重做是同一个记录的两次应用：
//   undo：把 [start, start+after) 换回 before
//   redo：把 [start, start+before) 换成 after
// 新编辑入栈时清空 redo（标准行为：改完又撤销，再打字就没有"重做"了）。

void pushUndo(Editor& e, const EditRecord& r) {
    e.undoStack.push_back(r);
    if (e.undoStack.size() > 400) e.undoStack.erase(e.undoStack.begin());
    e.redoStack.clear();
}

bool undoEdit(Editor& e) {
    if (e.undoStack.empty()) return false;
    const EditRecord r = e.undoStack.back();
    e.undoStack.pop_back();
    if (r.start + r.after.size() > e.src.text.size()) return false;
    const std::string restored = e.src.text.substr(0, r.start) + r.before +
                                 e.src.text.substr(r.start + r.after.size());
    applyText(e, restored, true);
    int line = 1;
    int col = 1;
    e.src.caretFromByte(r.start, line, col);
    e.text.caretLine = line;
    e.text.caretCol = col;
    e.text.anchorLine = line;
    e.text.anchorCol = col;
    e.text.goalCol = -1;
    e.redoStack.push_back(r);
    if (e.redoStack.size() > 400) e.redoStack.erase(e.redoStack.begin());
    return true;
}

bool redoEdit(Editor& e) {
    if (e.redoStack.empty()) return false;
    const EditRecord r = e.redoStack.back();
    e.redoStack.pop_back();
    if (r.start + r.before.size() > e.src.text.size()) return false;
    const std::string restored = e.src.text.substr(0, r.start) + r.after +
                                 e.src.text.substr(r.start + r.before.size());
    applyText(e, restored, true);
    const std::size_t endByte = r.start + r.after.size();
    int line = 1;
    int col = 1;
    e.src.caretFromByte(endByte, line, col);
    e.text.caretLine = line;
    e.text.caretCol = col;
    e.text.anchorLine = line;
    e.text.anchorCol = col;
    e.text.goalCol = -1;
    e.undoStack.push_back(r);
    return true;
}

// ===========================================================================
// 词法结果（着色 + 补全词表用）。失败也保留已经切出来的 token ——
// 敲到一半的字符串/括号不该让整篇代码掉色。
// ===========================================================================

void ensureTokens(Editor& e) {
    if (!e.tokensDirty) return;
    e.tokens.clear();
    ed::Diag diag;
    // 词法只有 v1 这一套（editor_scene.cpp 里把 v1 的 tok 映射成编辑器的 TokKind）；
    // 失败也保留已经切出来的 token —— 敲到一半的字符串不该让整篇代码掉色。
    (void)tokenizeForEditor(e.src.text, e.tokens, diag, e.isX);
    e.tokensDirty = false;
}

// ===========================================================================
// 读取场景
// ===========================================================================

// 文件读得进来就算成功（哪怕解析不过）：**能打开一个坏文件才能修它**。
// 解析结果放在 e.parseError 里，界面照常打开，文本照常可编辑。
bool loadScene(Editor& e) {
    SourceText fresh;
    std::string error;
    if (!readAllText(e.path, fresh, error)) {
        e.loadError = error;
        return false;
    }
    e.loadError.clear();
    e.src = std::move(fresh);
    e.savedText = e.src.text;
    e.dirty = false;
    e.parseError.clear();
    e.scene = ed::SceneDecl{};
    e.scene.path = e.path;
    e.flat.clear();
    e.selected = -1;
    e.frame = std::clamp<long long>(e.frame, 0, std::max(0LL, e.totalFrames - 1));
    e.tokensDirty = true;
    // **撤销栈必须清掉**：它记的是「字节区间」，换了一份文本（重读 / 拖进另一个文件）
    // 那些区间就指向别处了。留着它，Ctrl+Z 会把旧文件的一段插进新文件，还能写盘。
    e.undoStack.clear();
    e.redoStack.clear();
    e.drag = KeyDrag{};
    e.ve = ValueEdit{};
    applyText(e, e.savedText, false);
    e.text.caretLine = 1;
    e.text.caretCol = 1;
    e.text.anchorLine = 1;
    e.text.anchorCol = 1;
    e.text.dragging = false;
    e.text.scrollY = 0;
    e.text.scrollX = 0;
    // 面板自己的滚动也要归零：换了一份文件（或重读一个短文件）之后，
    // 旧的滚动偏移会让列表停在「空白的地方」，看着像节点全没了。
    e.treeScroll = 0;
    e.tableScroll = 0;
    compCancel(e);
    return true;
}

// 只重新解析（拖动预览、撤销的中间步骤用；不碰磁盘）
bool parseInto(Editor& e, const std::string& text, std::string& error) {
    v1::Scene v1Scene;
    ed::SceneDecl decl;
    int errorLine = 0;
    int errorCol = 0;
    if (!parseForEditor(text, e.path, v1Scene, decl, error, errorLine, errorCol)) {
        return false;
    }
    adoptScene(e, std::move(v1Scene));
    e.scene = std::move(decl);
    e.flat.clear();
    flattenNodes(e.scene.children, 0, e.flat);
    if (e.selected >= static_cast<int>(e.flat.size())) e.selected = -1;
    syncTimeline(e);
    return true;
}

// ===========================================================================
// 双击改值（数据面板上的那一小块输入框）
// ===========================================================================

// 按 `节点.属性路径` 找一个值（给 `--editor-open` 用：无头也能把输入框摆出来看）。
// 节点名里没有点，所以**第一个点**是分界 —— 属性路径自己可以多级（`paint.color`）。
bool findValueTarget(const Editor& e, const std::string& nodeDotProp, ValueTarget& t) {
    const std::size_t dot = nodeDotProp.find('.');
    if (dot == std::string::npos) return false;
    const std::string nodeName = nodeDotProp.substr(0, dot);
    const std::string propName = nodeDotProp.substr(dot + 1);
    for (const NodeRef& ref : e.flat) {
        if (ref.node->name != nodeName) continue;
        for (const ed::PropDecl& p : ref.node->props) {
            if (p.key != propName || !p.track.isConstant || p.track.isExpr) continue;
            const ed::Value& v = p.track.constant;
            if (v.line <= 0) return false;
            const std::size_t ln = static_cast<std::size_t>(v.line);
            t.ok = true;
            t.line = v.line;
            t.col = v.col;
            t.endCol = v.endCol;
            t.generated = p.generated;
            t.label = nodeName + "." + propName;
            t.nodeType = ref.node->type;
            t.prop = propName;
            t.isColor = (v.kind == ed::ValueKind::Color);
            t.text = e.src.text.substr(
                e.src.lineBegin[ln] + e.src.byteInLine(ln, v.col),
                e.src.byteInLine(ln, v.endCol + 1) - e.src.byteInLine(ln, v.col));
            return true;
        }
    }
    return false;
}

// 打开改值输入框：候选从**属性表本身**来（颜色给角色名，其余给允许的名字）
void beginValueEdit(Editor& e, const ValueTarget& t, int clickY) {
    const Layout L = layoutFor(e);
    e.ve = ValueEdit{};
    e.ve.active = true;
    e.ve.line = t.line;
    e.ve.col = t.col;
    e.ve.endCol = t.endCol;
    e.ve.generated = t.generated;
    e.ve.text = t.text;
    e.ve.label = t.label + (t.generated ? "（生成源）" : "");
    if (t.isColor) {
        v1::colorRoleNames(e.ve.words);
    } else {
        // 这条属性允许的枚举词（§5.2 的表；不是枚举就空着 —— 数字 / 向量没有候选）
        v1::attrEnumWords(t.prop, e.ve.words);
    }
    const float panelX = L.inspector.x;
    e.ve.x = panelX + 8.0f * L.scale;
    e.ve.w = static_cast<float>(L.w) - panelX - 16.0f * L.scale;
    const float maxY = L.bottom.y - 150.0f * L.scale;
    e.ve.y = std::clamp(static_cast<float>(clickY) - 8.0f * L.scale,
                        L.inspector.y + 34.0f * L.scale,
                        std::max<float>(L.inspector.y + 34.0f * L.scale, maxY));
    e.playing = false;
    e.focus = Focus::Value;
}

bool commitValue(Editor& e) {
    if (!e.ve.active) return false;
    SourceText tmp = e.src;
    std::string before;
    std::string error;
    if (!applySpanText(tmp, e.ve.line, e.ve.col, e.ve.endCol, e.ve.text, before, error)) {
        e.ve.error = error;
        return false;
    }
    // 先确认改完还能解析：不能就把输入框留着，文件一个字都不动
    v1::Scene v1Scene;
    ed::SceneDecl check;
    int errorLine = 0;
    int errorCol = 0;
    if (!parseForEditor(tmp.text, e.path, v1Scene, check, error, errorLine, errorCol)) {
        e.ve.error = error;
        return false;
    }
    const std::size_t ln = static_cast<std::size_t>(e.ve.line);
    const std::size_t start = e.src.lineBegin[ln] + e.src.byteInLine(ln, e.ve.col);
    applyText(e, tmp.text, true);
    pushUndo(e, EditRecord{start, before, e.ve.text});
    e.ve = ValueEdit{};
    e.focus = Focus::Text;
    return true;
}

// ===========================================================================
// 控制台：所有设置都在这儿（没有菜单栏）
// ===========================================================================

void conPrint(Editor& e, const std::string& line) {
    std::string s = line;
    // 控制台只有一行高，太长的消息直接截断（要全文就去看顶栏的错误浮层）
    if (s.size() > 300) s = s.substr(0, 297) + "…";
    e.con.output.push_back(s);
    if (e.con.output.size() > kMaxConsoleLines) {
        e.con.output.erase(e.con.output.begin());
    }
}

void setFocus(Editor& e, Focus f);

void setView(Editor& e, int v, bool on) {
    if (v < 0 || v >= ViewCount) return;
    e.view[v] = on;
    if (!on && e.focus == Focus::Text && v == ViewText) setFocus(e, Focus::None);
    if (!on && e.focus == Focus::Console && v == ViewConsole) setFocus(e, Focus::None);
    if (!on && e.focus == Focus::Preview && v == ViewPreview) setFocus(e, Focus::None);
}

void onlyView(Editor& e, int keep) {
    for (int v = 0; v < ViewCount; ++v) setView(e, v, v == keep);
}

// 把视图放进某个槽的第 index 位（同一个槽 = 排序）。
//
// 顺序表只记「有顺序的槽」，缺的按 ViewKind 补在后面（slotViewsInOrder 的规则）——
// 所以这里必须先按那个规则取出当前顺序，插好之后再整份写回，否则新视图会跳位置。
void moveViewToSlot(Editor& e, int view, int dock, int index) {
    if (view < 0 || view >= ViewCount) return;
    const int d = std::clamp(dock, 0, DockCount - 1);
    // 先从所有槽的顺序表里摘掉（一个视图只能在一个槽里）
    for (int k = 0; k < DockCount; ++k) {
        std::vector<int>& list = e.slotOrder[k];
        list.erase(std::remove(list.begin(), list.end(), view), list.end());
    }
    // 目标槽的当前顺序（不含自己），把空位插进去
    std::vector<int> order = slotViewsInOrder(e, d);
    order.erase(std::remove(order.begin(), order.end(), view), order.end());
    int at = std::clamp(index, 0, static_cast<int>(order.size()));
    // 原来在自己槽的前面被摘掉之后，序号可能少 1 —— 但 order 已经不含自己，
    // 而 dropIndexAt 算的也是「不含自己」的位置，两边一致，不用再修正。
    order.insert(order.begin() + at, view);
    e.dock[view] = static_cast<DockKind>(d);
    e.slotOrder[d] = order;
    e.view[view] = true;
    e.layoutDrag.dropDock = -1;
    e.layoutDrag.dropIndex = -1;
}

// 尺寸/比例/折叠全部回默认（双击分隔条就复位那一条，`:reset` 复位全部）
void resetLayout(Editor& e) {
    e.dockLeftW = 0.0f;
    e.dockRightW = 0.0f;
    e.dockConsoleH = 0.0f;
    e.dockCenterSplit = 0.0f;
    for (int v = 0; v < ViewCount; ++v) {
        e.viewWeight[v] = 1.0f;
        e.viewFolded[v] = false;
    }
    for (int d = 0; d < DockCount; ++d) e.slotOrder[d].clear();
}

void toggleFold(Editor& e, int v) {
    if (v < 0 || v >= ViewCount) return;
    e.viewFolded[v] = !e.viewFolded[v];
    if (e.viewFolded[v]) {
        // 折叠之后内容看不见了：焦点不能在它身上，否则打字打进了看不见的地方
        if (e.focus == Focus::Text && v == ViewText) setFocus(e, Focus::None);
        if (e.focus == Focus::Console && v == ViewConsole) setFocus(e, Focus::None);
        if (e.focus == Focus::Preview && v == ViewPreview) setFocus(e, Focus::None);
    }
}

void setFocus(Editor& e, Focus f) {
    if (f != Focus::Text && e.focus == Focus::Text) compCancel(e);
    e.focus = f;
    if (f == Focus::Console) e.con.histPos = -1;
    if (f != Focus::Console) e.con.input.clear();
}

void setScale(Editor& e, float scale, bool remember) {
    e.uiScale = std::clamp(scale, 0.6f, 3.5f);
    e.monoAdv = 0.0f;  // 字宽缓存作废，下一帧重量
    // 截图模式不写偏好：截一张图不该改用户的设置文件
    if (remember && !e.readOnly) saveSettings(e);
}

void setThemeByName(Editor& e, const std::string& name) {
    for (std::size_t i = 0; i < e.themes.size(); ++i) {
        if (e.themes[i]->name == name || e.themes[i]->label == name) {
            e.themeIndex = static_cast<int>(i);
            e.monoAdv = 0.0f;
            return;
        }
    }
}

void cycleTheme(Editor& e) {
    if (e.themes.empty()) return;
    e.themeIndex = (e.themeIndex + 1) % static_cast<int>(e.themes.size());
    e.monoAdv = 0.0f;
}

// 导出当前帧：走的是和 `-o x.png` 同一条路（v1::evaluateFrame → Renderer::render → WIC）
bool exportFrame(Editor& e, const std::string& path, std::string& error) {
    // 画布尺寸用 v1 折出来的那个（§4 的 global.canvas）：和导出 / 播放器同一个数，
    // `canvas = (1920 * 2, 1080)` 这种算出来的也不会只按字面量猜。
    const int w = std::max(64, static_cast<int>(std::llround(e.v1Prepared.canvasW)));
    const int h = std::max(64, static_cast<int>(std::llround(e.v1Prepared.canvasH)));
    DrawList dl;
    if (!evaluateFrame(e, dl, w, h, nullptr)) {
        error = e.evalError;
        return false;
    }
    const Theme& th = e.themes.empty()
                          ? defaultTheme()
                          : *e.themes[static_cast<std::size_t>(std::clamp(
                                e.themeIndex, 0, static_cast<int>(e.themes.size()) - 1))];
    PixelBuffer buffer;
    if (!e.renderer.render(dl, w, h, th.bg, buffer, error, false)) return false;
    return writePng(toWide(path), buffer, error);
}

void cmdHelp(Editor& e) {
    conPrint(e, ":help                     这一屏");
    conPrint(e, ":zoom 1.5                 界面缩放（字号 / 行高 / 栏宽一起；+0.1 -0.1 也行）");
    conPrint(e, ":theme next               换主题（或 deep / paper / misreg / void）");
    conPrint(e, ":view preview on|off      开 / 关视图（text preview tree inspector console）");
    conPrint(e, ":only text / :layout data  只留一个视图 / 视图预设（text edit data all）");
    conPrint(e, ":tab tracks|table|findings  数据面板的三块");
    conPrint(e, ":dock <视图> <槽>        换停靠：槽 = left / right / top / bottom / console");
    conPrint(e, ":order <视图> <序号>     槽内排序（0 = 槽里最上面）· :weight <视图> <比例>");
    conPrint(e, ":fold / :unfold <视图>   折叠 / 展开那一段（预览折叠时连求值一起停）");
    conPrint(e, ":size left|right|console|split <数值>   拖分隔条等价的命令");
    conPrint(e, ":reset                    尺寸 / 比例 / 折叠全部回默认 · :rects 把几何打进控制台");
    conPrint(e, ":find <文字>             打开查找栏（:findnext 下一个 / :findoff 关掉；F3 也行）");
    conPrint(e, ":copy / :cut / :paste    剪贴板（= Ctrl+C / Ctrl+X / Ctrl+V；:selectall = Ctrl+A）");
    conPrint(e, ":scrollx 120              横向滚动正文（摆截图状态用）");
    conPrint(e, ":goto 300                 跳到第 300 帧（也可以 :goto 2.5s）");
    conPrint(e, ":play / :pause  ·  :reload  ·  :save");
    conPrint(e, ":check                    节点 / 轨道 / 时长 / 本帧指令数");
    conPrint(e, ":export out\\f300.png      把当前帧按画布尺寸导出");
    conPrint(e, ":clear                    清屏");
}

void runCommand(Editor& e, const std::string& raw) {
    std::string line = trim(raw);
    if (!line.empty() && (line[0] == ':' || line[0] == '/')) line.erase(0, 1);
    line = trim(line);
    if (line.empty()) return;

    const std::vector<std::string> args = splitCommandLine(line);
    if (args.empty()) return;
    const std::string cmd = args[0];
    const std::string a1 = args.size() > 1 ? args[1] : std::string();

    conPrint(e, "> " + line);

    if (cmd == "help" || cmd == "?") {
        cmdHelp(e);
        return;
    }
    if (cmd == "zoom" || cmd == "scale" || cmd == "ui") {
        if (a1.empty()) {
            char buf[64];
            std::snprintf(buf, sizeof buf, "界面缩放 %.2f（字号 %.0f px）", e.uiScale,
                          14.0 * e.uiScale);
            conPrint(e, buf);
            return;
        }
        float next = e.uiScale;
        if (a1[0] == '+' || a1[0] == '-') {
            next = e.uiScale + static_cast<float>(std::atof(a1.c_str()));
        } else {
            next = static_cast<float>(std::atof(a1.c_str()));
        }
        if (!(next >= 0.6f && next <= 3.5f)) {
            conPrint(e, "缩放在 0.6 ~ 3.5 之间（现在是 " + std::to_string(e.uiScale) + "）");
            return;
        }
        // UI 缩放不跟着变的话，行高和字号会对不上，所以改的是「整套度量」
        setScale(e, next, true);
        char buf[64];
        std::snprintf(buf, sizeof buf, "界面缩放 → %.2f", e.uiScale);
        conPrint(e, buf);
        return;
    }
    if (cmd == "theme") {
        if (a1.empty() || a1 == "next") {
            cycleTheme(e);
        } else if (findTheme(a1) == nullptr) {
            conPrint(e, "没有这个主题。可用：" + themeNameList());
            return;
        } else {
            setThemeByName(e, a1);
        }
        conPrint(e, "主题 → " + e.themes[static_cast<std::size_t>(e.themeIndex)]->label);
        return;
    }
    if (cmd == "view" || cmd == "show" || cmd == "hide") {
        const int v = viewFromName(a1);
        if (v < 0) {
            conPrint(e, "视图名只有 text / preview / tree / inspector / console");
            return;
        }
        bool on = !e.view[v];
        if (cmd == "show") on = true;
        if (cmd == "hide" || (args.size() > 2 && args[2] == "off")) on = false;
        if (args.size() > 2 && args[2] == "on") on = true;
        setView(e, v, on);
        conPrint(e, std::string(viewLabel(v)) + (on ? " 打开了" : " 关掉了"));
        return;
    }
    if (cmd == "only") {
        const int v = viewFromName(a1);
        if (v < 0) {
            conPrint(e, "视图名只有 text / preview / tree / inspector / console");
            return;
        }
        onlyView(e, v);
        conPrint(e, std::string("只留 ") + viewLabel(v));
        return;
    }
    if (cmd == "layout") {
        const std::string preset = a1.empty() ? "edit" : a1;
        if (preset == "text" || preset == "编辑文本") {
            // 纯文本：只剩编辑器和命令栏（默认就是这个状态）
            for (int v = 0; v < ViewCount; ++v) {
                setView(e, v, v == ViewText || v == ViewConsole);
            }
        } else if (preset == "edit" || preset == "编辑") {
            for (int v = 0; v < ViewCount; ++v) {
                setView(e, v, v == ViewText || v == ViewConsole || v == ViewPreview);
            }
        } else if (preset == "data") {
            for (int v = 0; v < ViewCount; ++v) {
                setView(e, v, v == ViewText || v == ViewTree || v == ViewInspector ||
                                  v == ViewConsole || v == ViewPreview);
            }
        } else if (preset == "all") {
            for (int v = 0; v < ViewCount; ++v) setView(e, v, true);
        } else {
            conPrint(e, "预设只有 text / edit / data / all");
            return;
        }
        conPrint(e, "视图布局 → " + preset);
        return;
    }
    if (cmd == "tab") {
        if (a1 == "tracks" || a1 == "0") e.tab = 0;
        else if (a1 == "table" || a1 == "1") e.tab = 1;
        else if (a1 == "findings" || a1 == "2") e.tab = 2;
        else {
            conPrint(e, "tab 只有 tracks / table / findings");
            return;
        }
        setView(e, ViewInspector, true);
        e.tableScroll = 0;
        conPrint(e, "数据面板 → " + std::string(inspectorTabName(e.tab)));
        return;
    }
    if (cmd == "dock") {
        const int v = viewFromName(a1);
        const std::string target = args.size() > 2 ? args[2] : std::string();
        const int d = dockFromName(target);
        if (v < 0 || d < 0) {
            conPrint(e, "用法：:dock <text|preview|tree|inspector|console> "
                        "<left|right|top|bottom|console>");
            return;
        }
        moveViewToSlot(e, v, d, static_cast<int>(slotViewsInOrder(e, d).size()));
        saveSettings(e);
        conPrint(e, std::string(viewLabel(v)) + " → " + dockLabel(d));
        return;
    }
    // 槽内排序：`:order text 0` = 把文本挪到它所在槽的第一位
    if (cmd == "order") {
        const int v = viewFromName(a1);
        const std::string value = args.size() > 2 ? args[2] : std::string();
        if (v < 0 || value.empty()) {
            conPrint(e, "用法：:order <视图> <序号>（0 = 槽里最上面）");
            return;
        }
        const int d = static_cast<int>(e.dock[v]);
        const int want = std::max(0, std::atoi(value.c_str()));
        moveViewToSlot(e, v, d, want);
        saveSettings(e);
        conPrint(e, std::string(viewLabel(v)) + " → " + dockLabel(d) + " 第 " +
                       std::to_string(std::min(want, static_cast<int>(slotViewsInOrder(e, d).size()))) +
                       " 位");
        return;
    }
    if (cmd == "fold" || cmd == "unfold") {
        const int v = viewFromName(a1);
        if (v < 0) {
            conPrint(e, "用法：:fold <视图>（再执行一次 = 展开）/ :unfold <视图>");
            return;
        }
        const bool want = (cmd == "fold") ? !e.viewFolded[v] : false;
        if (e.viewFolded[v] != want) toggleFold(e, v);
        saveSettings(e);
        conPrint(e, std::string(viewLabel(v)) + (e.viewFolded[v] ? " 已折叠" : " 已展开"));
        return;
    }
    if (cmd == "reset") {
        resetLayout(e);
        saveSettings(e);
        conPrint(e, "布局尺寸 / 比例 / 折叠都回默认");
        return;
    }
    // 剪贴板：Ctrl+C / X / V / A 和这里是**同一批函数**。
    // 命令版不只是备用入口 —— 无头自检没法按 Ctrl（GetKeyState 取的是真实键盘），
    // 有它才能把「复制 → 粘回去」这条链子钉进自检。
    if (cmd == "copy" || cmd == "cut" || cmd == "paste" || cmd == "selectall") {
        if (cmd == "selectall") {
            setView(e, ViewText, true);
            setFocus(e, Focus::Text);
            selectAll(e);
            conPrint(e, "全选（" + countText(static_cast<long long>(e.src.lineCount())) + " 行）");
            return;
        }
        if (cmd == "paste") {
            setView(e, ViewText, true);
            setFocus(e, Focus::Text);
            if (!pasteAtCaret(e)) {
                conPrint(e, "剪贴板里没有文本（或者它是空的）");
                return;
            }
            conPrint(e, "粘贴完成" + (e.dirty ? std::string("（有语法错误，没写盘）")
                                             : std::string("（能解析，已写进磁盘）")));
            return;
        }
        if (!e.text.hasSelection()) {
            conPrint(e, "先选一段（拖选 / Shift+方向键 / :selectall）");
            return;
        }
        int cps = 0;
        for (char ch : selectionText(e)) {
            if ((static_cast<unsigned char>(ch) & 0xC0) != 0x80) ++cps;
        }
        const bool ok = (cmd == "copy") ? copySelection(e) : cutSelection(e);
        conPrint(e, ok ? ((cmd == "copy") ? "已复制 " : "已剪切 ") + countText(cps) + " 个字符"
                       : "剪贴板打不开（别的程序占着？）");
        return;
    }
    // 查找：`:find alpha` 打开查找栏并定位到第一个；`:findnext` 下一个；`:findoff` 关掉
    if (cmd == "find" || cmd == "findnext" || cmd == "findoff") {
        if (cmd == "findoff") {
            findClose(e);
            conPrint(e, "查找栏关掉");
            return;
        }
        if (cmd == "find") {
            const std::size_t sp = raw.find(' ');
            const std::string q = sp == std::string::npos ? std::string() : trim(raw.substr(sp + 1));
            e.find.query = q;
            setView(e, ViewText, true);
            setFocus(e, Focus::Text);
            findOpen(e);
            if (e.find.hits.empty()) {
                conPrint(e, q.empty() ? "查找：输入要查的文字" : ("没找到：" + q));
            } else {
                conPrint(e, "查找 " + q + "：" + countText(static_cast<long long>(e.find.hits.size())) +
                                " 处，第 " + countText(e.find.current + 1) + " 处");
            }
            return;
        }
        if (!e.find.open) e.find.open = true;
        const bool hit = findStep(e, +1, false);
        conPrint(e, hit ? ("第 " + countText(e.find.current + 1) + "/" +
                           countText(static_cast<long long>(e.find.hits.size())) + " 处")
                        : std::string("没有匹配"));
        return;
    }
    // 横向滚动：`:scrollx 120`（截图验收横向滚动条 / 溢出裁剪时要摆出这个状态）
    if (cmd == "scrollx") {
        ensureContentWidth(e);  // 报错信息里要报内容宽：先算一遍
        const int v = std::atoi(a1.c_str());
        e.text.scrollX = std::max(0, v);
        conPrint(e, "横向滚动 → " + countText(e.text.scrollX) + " px（内容宽 " +
                        countText(static_cast<long long>(e.text.contentW)) + "）");
        return;
    }
    // 布局自检：把几何打成文字（好看清「画的和点的是不是同一份」）
    if (cmd == "rects") {
        const Layout L = layoutFor(e);
        const auto n = [](auto v) {
            return countText(static_cast<long long>(std::lround(static_cast<double>(v))));
        };
        conPrint(e, "窗口 " + n(L.w) + "x" + n(L.h) + "  缩放 " +
                       formatTime(static_cast<double>(L.scale)));
        for (int d = 0; d < DockCount; ++d) {
            const Rect r = L.slot[d];
            conPrint(e, std::string(dockLabel(d)) + " 槽 " + n(r.x) + "," + n(r.y) + " " + n(r.w) +
                           "x" + n(r.h));
        }
        for (int v = 0; v < ViewCount; ++v) {
            if (!L.viewOn[v]) continue;
            const Rect r = L.viewRect[v];
            conPrint(e, std::string(viewLabel(v)) + (L.viewFolded[v] ? "（折叠）" : "") + " " + n(r.x) +
                           "," + n(r.y) + " " + n(r.w) + "x" + n(r.h) + "  #" +
                           countText(L.viewIndex[v]));
        }
        return;
    }
    // 槽内比例：`:weight text 2` = 文本那段占同槽总量的 2 份（等分就是每段 1）
    if (cmd == "weight") {
        const int v = viewFromName(a1);
        const std::string value = args.size() > 2 ? args[2] : std::string();
        if (v < 0 || value.empty()) {
            conPrint(e, "用法：:weight <视图> <比例>（等分时每段都是 1）");
            return;
        }
        const double w = std::atof(value.c_str());
        if (!(w > 0.0 && w <= 20.0)) {
            conPrint(e, "比例要在 0 到 20 之间");
            return;
        }
        e.viewWeight[v] = static_cast<float>(w);
        saveSettings(e);
        conPrint(e, std::string(viewLabel(v)) + " 的比例 → " + value);
        return;
    }
    if (cmd == "size") {
        const std::string what = a1;
        const std::string value = args.size() > 2 ? args[2] : std::string();
        if (what.empty() || value.empty()) {
            conPrint(e, "用法：:size <left|right|console|split> <数值>");
            return;
        }
        const double val = std::atof(value.c_str());
        if (what == "left") {
            e.dockLeftW = static_cast<float>(val);
        } else if (what == "right") {
            e.dockRightW = static_cast<float>(val);
        } else if (what == "console") {
            e.dockConsoleH = static_cast<float>(val);
        } else if (what == "split") {
            if (!(val >= 0.15 && val <= 0.85)) {
                conPrint(e, "split（中列上下比例）在 0.15 ~ 0.85 之间");
                return;
            }
            e.dockCenterSplit = static_cast<float>(val);
        } else {
            conPrint(e, "只能改 left / right / console / split");
            return;
        }
        saveSettings(e);
        conPrint(e, "尺寸 → " + what + " = " + value);
        return;
    }
    if (cmd == "goto" || cmd == "frame" || cmd == "seek") {
        if (a1.empty()) {
            conPrint(e, "现在是第 " + countText(e.frame) + " 帧");
            return;
        }
        double v = std::atof(a1.c_str());
        if (!a1.empty() && (a1.back() == 's' || a1.back() == 'S')) {
            setFrame(e, static_cast<long long>(std::llround(v * e.fps)));
        } else {
            setFrame(e, static_cast<long long>(std::llround(v)));
        }
        conPrint(e, "跳到第 " + countText(e.frame) + " 帧");
        return;
    }
    if (cmd == "play" || cmd == "pause") {
        const bool play = (cmd == "play");
        if (e.playing != play) {
            e.playing = play;
            e.playStartMs = ::GetTickCount64();
            e.playStartFrame = e.frame;
        }
        conPrint(e, e.playing ? "播放" : "暂停");
        return;
    }
    if (cmd == "reload" || cmd == "r") {
        if (e.dirty) conPrint(e, "注意：内存里有解析不过的改动，重读会把它们丢掉");
        if (loadScene(e)) {
            conPrint(e, e.parseError.empty() ? "已从磁盘重读" : ("重读了，但解析不过：" + e.parseError));
        } else {
            conPrint(e, e.loadError);
        }
        return;
    }
    if (cmd == "save" || cmd == "w") {
        if (!e.parseError.empty()) {
            conPrint(e, "还有语法错误，没写盘：" + e.parseError);
            return;
        }
        // `:save` 是**用户明确要求**：跳过「外部改过」的检查，直接覆盖
        std::string ioError;
        if (!saveText(e, /*force=*/true, ioError)) {
            conPrint(e, ioError);
            return;
        }
        e.savedText = e.src.text;
        e.dirty = false;
        e.loadError.clear();
        conPrint(e, "已写入 " + e.path + "（" + countText(static_cast<long long>(e.src.text.size())) +
                        " 字节）");
        return;
    }
    if (cmd == "check") {
        if (!e.parseError.empty()) {
            conPrint(e, "解析失败：" + e.parseError);
            return;
        }
        // 不管预览开没开，都按预览尺寸现求一帧（用户主动问，这点代价不算什么）：
        // e.stats 是「上一次绘制」的统计，命令刚敲完的时候它可能还是上一帧的数。
        const Layout L = layoutFor(e);
        DrawList scratch;
        long long cmds = 0;
        if (!evaluateFrame(e, scratch, std::max(120, static_cast<int>(L.previewInner.w)),
                           std::max(80, static_cast<int>(L.previewInner.h)), nullptr)) {
            conPrint(e, "求值失败：" + e.evalError);
            return;
        }
        cmds = static_cast<long long>(scratch.cmds().size());
        long long keys = 0;
        const long long tracks = trackCount(e.scene, &keys);
        char buf[256];
        std::snprintf(buf, sizeof buf,
                      "解析通过：节点 %lld · 轨道 %lld · 关键帧 %lld · 时长 %.2f s（%lld 帧）"
                      " · 本帧 %lld 条指令",
                      static_cast<long long>(e.flat.size()), tracks, keys, e.v1Prepared.duration,
                      e.totalFrames, cmds);
        conPrint(e, buf);
        return;
    }
    if (cmd == "export") {
        if (a1.empty()) {
            conPrint(e, "用法：:export out\\f300.png");
            return;
        }
        std::string error;
        if (!exportFrame(e, a1, error)) {
            conPrint(e, error);
            return;
        }
        conPrint(e, "写出 " + a1 + "（第 " + countText(e.frame) + " 帧）");
        return;
    }
    if (cmd == "clear" || cmd == "cls") {
        e.con.output.clear();
        return;
    }
    conPrint(e, "不认识的命令 `" + cmd + "` —— 敲 :help 看全部");
}

// ===========================================================================
// 窗口
// ===========================================================================

void refreshTitle(Editor& e) {
    const std::size_t cut = e.path.find_last_of("\\/");
    const std::wstring name = toWide(cut == std::string::npos ? e.path : e.path.substr(cut + 1));
    wchar_t buf[512];
    std::swprintf(buf, sizeof buf / sizeof buf[0], L"MorphFrame 编辑器 — %s%s — %s — %.0f%%",
                  name.c_str(), e.dirty ? L" *" : L"", toWide(themeOf(e).name).c_str(),
                  static_cast<double>(e.uiScale * 100.0f));
    e.title = buf;
}

void repaint(HWND hwnd) { ::InvalidateRect(hwnd, nullptr, FALSE); }

Editor* editorOf(HWND hwnd) {
    return reinterpret_cast<Editor*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
}

void togglePlay(Editor& e) {
    e.playing = !e.playing;
    e.playStartMs = ::GetTickCount64();
    e.playStartFrame = e.frame;
}

// ---- 键盘 ----

void textKey(Editor& e, HWND hwnd, WPARAM wp) {
    const bool shift = (::GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool ctrl = (::GetKeyState(VK_CONTROL) & 0x8000) != 0;

    // 查找栏**有焦点**时：方向键以外的键先归它（回车 = 下一个，Esc = 关掉）。
    // 只是「开着」不算 —— 否则点回正文接着打字，字全进了查询框（这条踩过）。
    if (typingGoesToFind(e)) {
        switch (wp) {
            case VK_RETURN:
                findStep(e, shift ? -1 : +1, /*fromCaret=*/false);
                ensureCaretVisible(e, layoutFor(e));
                repaint(hwnd);
                return;
            case VK_ESCAPE:
                findClose(e);
                repaint(hwnd);
                return;
            case VK_BACK: {
                std::string& q = e.find.query;
                while (!q.empty() && (static_cast<unsigned char>(q.back()) & 0xC0) == 0x80) {
                    q.pop_back();
                }
                if (!q.empty()) q.pop_back();
                findRefresh(e);
                findFollowTyping(e);
                ensureCaretVisible(e, layoutFor(e));
                repaint(hwnd);
                return;
            }
            default:
                break;
        }
    }
    switch (wp) {
        case VK_LEFT:
            moveCaretKey(e, 0, -1, shift);
            break;
        case VK_RIGHT:
            moveCaretKey(e, 0, 1, shift);
            break;
        case VK_UP:
            if (e.text.comp) compMove(e, -1);
            else moveCaretKey(e, -1, 0, shift);
            break;
        case VK_DOWN:
            if (e.text.comp) compMove(e, 1);
            else moveCaretKey(e, 1, 0, shift);
            break;
        case VK_HOME: {
            const TextState before = e.text;
            e.text.caretCol = 1;
            if (shift && !before.hasSelection()) {
                e.text.anchorLine = before.caretLine;
                e.text.anchorCol = before.caretCol;
            } else if (!shift) {
                e.text.clearSelection();
            }
            break;
        }
        case VK_END: {
            const TextState before = e.text;
            e.text.caretCol = lineCols(e, e.text.caretLine) + 1;
            if (shift && !before.hasSelection()) {
                e.text.anchorLine = before.caretLine;
                e.text.anchorCol = before.caretCol;
            } else if (!shift) {
                e.text.clearSelection();
            }
            break;
        }
        case VK_PRIOR:
            moveCaretKey(e, -std::max(1, static_cast<int>(layoutFor(e).text.h /
                                                          layoutFor(e).lineH) -
                                         2),
                         0, shift);
            break;
        case VK_NEXT:
            moveCaretKey(e, std::max(1, static_cast<int>(layoutFor(e).text.h /
                                                         layoutFor(e).lineH) -
                                        2),
                         0, shift);
            break;
        case VK_RETURN:
            if (e.text.comp) {
                compAccept(e);
            } else {
                insertNewline(e);
            }
            break;
        case VK_TAB:
            insertTab(e);
            break;
        case VK_BACK:
            deleteBack(e);
            break;
        case VK_DELETE:
            deleteForward(e);
            break;
        case VK_ESCAPE:
            if (e.text.comp) {
                compCancel(e);
            } else if (e.text.hasSelection()) {
                e.text.clearSelection();  // 先取消选区，再按一次才松开焦点
            } else {
                setFocus(e, Focus::None);  // 松开文本焦点，播放器快捷键就回来了
            }
            break;
        case 'A':
            if (ctrl) selectAll(e);
            break;
        case 'C':
            if (ctrl) copySelection(e);
            break;
        case 'X':
            if (ctrl) cutSelection(e);
            break;
        case 'V':
            if (ctrl) pasteAtCaret(e);
            break;
        default:
            // 不认识的键：在文本里就是「没有反应」，别让它掉到播放器快捷键上
            break;
    }
    ensureCaretVisible(e, layoutFor(e));
    repaint(hwnd);
}

void consoleKey(Editor& e, HWND hwnd, WPARAM wp) {
    ConsoleState& c = e.con;
    const std::size_t n = c.input.size();
    switch (wp) {
        case VK_RETURN: {
            const std::string line = c.input;
            c.input.clear();
            c.caret = 0;
            c.histPos = -1;
            if (!trim(line).empty()) {
                c.history.push_back(trim(line));
                if (c.history.size() > 100) c.history.erase(c.history.begin());
            }
            repaint(hwnd);
            runCommand(e, line);
            // 命令跑完可能改了布局（视图 / 缩放），下一帧重算
            repaint(hwnd);
            return;
        }
        case VK_ESCAPE:
            setFocus(e, Focus::Text);
            break;
        case VK_TAB: {
            // 命令名补全（这张表要和 runCommand 的分支对齐：漏一个就等于「打一半按 Tab 没反应」）
            std::vector<std::string> names = {"help",    "zoom",     "theme",   "view",
                                              "only",    "layout",   "tab",     "dock",
                                              "order",   "weight",   "size",    "fold",
                                              "unfold",  "reset",    "rects",   "find",
                                              "findnext", "findoff", "scrollx", "goto",
                                              "play",    "pause",    "reload",  "save",
                                              "check",   "export",   "clear",   "copy",
                                              "cut",     "paste",    "selectall"};
            std::string cur = trim(c.input);
            std::string hit;
            for (const std::string& nm : names) {
                if (!cur.empty() && nm.compare(0, cur.size(), cur) == 0) {
                    hit = nm;
                    break;
                }
            }
            if (!hit.empty()) {
                c.input = hit + " ";
                c.caret = static_cast<int>(c.input.size());
            }
            break;
        }
        case VK_BACK:
            if (c.caret > 0) {
                std::size_t from = static_cast<std::size_t>(c.caret - 1);
                while (from > 0 && (static_cast<unsigned char>(c.input[from]) & 0xC0) == 0x80) --from;
                c.input.erase(from, static_cast<std::size_t>(c.caret) - from);
                c.caret = static_cast<int>(from);
            }
            break;
        case VK_DELETE:
            if (static_cast<std::size_t>(c.caret) < n) {
                std::size_t to = static_cast<std::size_t>(c.caret) + 1;
                while (to < n && (static_cast<unsigned char>(c.input[to]) & 0xC0) == 0x80) ++to;
                c.input.erase(static_cast<std::size_t>(c.caret), to - static_cast<std::size_t>(c.caret));
            }
            break;
        case VK_LEFT:
            if (c.caret > 0) {
                std::size_t from = static_cast<std::size_t>(c.caret - 1);
                while (from > 0 && (static_cast<unsigned char>(c.input[from]) & 0xC0) == 0x80) --from;
                c.caret = static_cast<int>(from);
            }
            break;
        case VK_RIGHT:
            if (static_cast<std::size_t>(c.caret) < n) {
                std::size_t to = static_cast<std::size_t>(c.caret) + 1;
                while (to < n && (static_cast<unsigned char>(c.input[to]) & 0xC0) == 0x80) ++to;
                c.caret = static_cast<int>(to);
            }
            break;
        case VK_HOME:
            c.caret = 0;
            break;
        case VK_END:
            c.caret = static_cast<int>(n);
            break;
        case VK_UP:
            if (!c.history.empty()) {
                if (c.histPos < 0) c.histPos = static_cast<int>(c.history.size()) - 1;
                else c.histPos = std::max(0, c.histPos - 1);
                c.input = c.history[static_cast<std::size_t>(c.histPos)];
                c.caret = static_cast<int>(c.input.size());
            }
            break;
        case VK_DOWN:
            if (!c.history.empty() && c.histPos >= 0) {
                c.histPos += 1;
                if (c.histPos >= static_cast<int>(c.history.size())) {
                    c.histPos = -1;
                    c.input.clear();
                } else {
                    c.input = c.history[static_cast<std::size_t>(c.histPos)];
                }
                c.caret = static_cast<int>(c.input.size());
            }
            break;
        default:
            break;
    }
    repaint(hwnd);
}

// 播放器快捷键（文本没拿焦点时才生效）
void playerKey(Editor& e, HWND hwnd, WPARAM wp) {
    const bool shift = (::GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const long long step = shift ? 10 : 1;
    switch (wp) {
        case VK_SPACE:
            togglePlay(e);
            break;
        case VK_LEFT:
            e.playing = false;
            setFrame(e, e.frame - step);
            break;
        case VK_RIGHT:
            e.playing = false;
            setFrame(e, e.frame + step);
            break;
        case VK_HOME:
            e.playing = false;
            setFrame(e, 0);
            break;
        case VK_END:
            e.playing = false;
            setFrame(e, e.totalFrames - 1);
            break;
        case VK_ESCAPE:
            // **走 WM_CLOSE，不要直接 DestroyWindow**：直接销毁会绕过
            // confirmDiscardDirty ——「解析不过、还没写盘」的那几行会被静默丢掉，
            // 而 README 承诺的是「关窗前会问一句」。Esc 在没文本焦点时就是「关窗」。
            ::PostMessageW(hwnd, WM_CLOSE, 0, 0);
            return;
        case 'T':
            cycleTheme(e);
            break;
        case 'R':
            loadScene(e);
            break;
        case '1':
        case '2':
        case '3':
            e.tab = static_cast<int>(wp - '1');
            e.tableScroll = 0;
            setView(e, ViewInspector, true);  // 换 tab 顺手把数据面板打开：不然按了没反应
            break;
        case VK_TAB:
            e.tab = (e.tab + 1) % 3;
            e.tableScroll = 0;
            break;
        default:
            // 其它字母键在「没有文本焦点」时也没反应：宁可什么都不做，别误触发
            break;
    }
    repaint(hwnd);
}

// ===========================================================================
// 输入法：取组合串 / 摆候选窗
// ===========================================================================
// 组合串是「还没确定」的文本：只显示，不进文件。取它要按 HIMC 的约定来 ——
// 先问长度再取，第二次调用长度会变，所以留一点余量。

std::string imeCompositionUtf8(HWND hwnd, DWORD flags) {
    HIMC ctx = ::ImmGetContext(hwnd);
    if (ctx == nullptr) return std::string();
    std::string out;
    const LONG bytes = ::ImmGetCompositionStringW(ctx, flags, nullptr, 0);
    if (bytes > 0) {
        std::wstring w(static_cast<std::size_t>(bytes) / sizeof(wchar_t) + 1, L'\0');
        const LONG got =
            ::ImmGetCompositionStringW(ctx, flags, w.data(), static_cast<DWORD>(w.size() * sizeof(wchar_t)));
        if (got > 0) {
            w.resize(static_cast<std::size_t>(got) / sizeof(wchar_t));
            out = toUtf8(w);
        }
    }
    ::ImmReleaseContext(hwnd, ctx);
    return out;
}

// 组合串内部的光标位置（UTF-16 下标）。取不到就当 0（显示在末尾之外，不影响结果）
std::size_t imeCompositionCaret(HWND hwnd, DWORD flags) {
    if ((flags & GCS_CURSORPOS) == 0) return 0;
    HIMC ctx = ::ImmGetContext(hwnd);
    if (ctx == nullptr) return 0;
    const DWORD pos = ::ImmGetCompositionStringW(ctx, GCS_CURSORPOS, nullptr, 0);
    ::ImmReleaseContext(hwnd, ctx);
    return static_cast<std::size_t>(pos & 0xFFFF);
}

// 输入法**确定下来**的那几个字落进正文（按当前焦点决定落在哪儿）。
//
// 为什么必须在这里插、而不是等 WM_CHAR：我们处理了 WM_IME_COMPOSITION 就直接 return 0，
// 没走 DefWindowProc —— 那条「兼容用的 WM_CHAR」在很多输入法 / 上下文里根本不发，
// 于是打拼音有组合串、按空格确定了却什么都没落进文件（也就是「注释里写不了中文」）。
// 系统若还是补了一条 WM_CHAR，由 imeEcho 认出来丢掉（见 consumeImeEcho）。
void insertComposedText(Editor& e, const std::string& s) {
    if (s.empty()) return;
    if (e.ve.active) {
        e.ve.text += s;
        return;
    }
    if (typingGoesToFind(e)) {
        e.find.query += s;
        findRefresh(e);
        findFollowTyping(e);
        ensureCaretVisible(e, layoutFor(e));
        return;
    }
    if (e.focus == Focus::Console) {
        e.con.input.insert(static_cast<std::size_t>(e.con.caret), s);
        e.con.caret += static_cast<int>(s.size());
        return;
    }
    if (e.focus == Focus::Text && e.view[ViewText]) {
        if (e.playing) e.playing = false;
        insertText(e, s);
        ensureTokens(e);
        compCancel(e);  // 中文之后不该再挂着一堆英文补全候选
        ensureCaretVisible(e, layoutFor(e));
    }
}

// 系统补来的那条 WM_CHAR 是不是「我们刚插进去的字」？是就吃掉，返回 true。
// 时间窗口给得很短（120ms）：同一次按键的兼容消息立刻就到，人能在这段时间里
// 手打出一个一模一样的字的概率等于零，所以不会误吞用户的输入。
bool consumeImeEcho(Editor& e, const std::string& s, unsigned long long now) {
    if (e.imeEcho.empty() || s.empty()) return false;
    if (now - e.imeEchoAt > 120) {
        e.imeEcho.clear();
        return false;
    }
    if (e.imeEcho.compare(0, s.size(), s) != 0) {
        e.imeEcho.clear();  // 对不上：这是用户真打的字
        return false;
    }
    e.imeEcho.erase(0, s.size());
    return true;
}

// 把输入法的组合窗 / 候选窗摆到光标下面：不给这一步，候选窗会贴在窗口左上角（或者屏幕别处）。
// 坐标是**客户区**坐标（ImmSetCompositionWindow 要的就是它，不是屏幕坐标）。
void imePlaceWindow(HWND hwnd, Editor& e) {
    const Layout L = layoutFor(e);
    Rect caret;
    if (!caretRect(e, L, caret)) return;
    HIMC ctx = ::ImmGetContext(hwnd);
    if (ctx == nullptr) return;
    COMPOSITIONFORM cf{};
    cf.dwStyle = CFS_POINT;
    cf.ptCurrentPos.x = static_cast<LONG>(caret.x);
    cf.ptCurrentPos.y = static_cast<LONG>(caret.y + caret.h);
    ::ImmSetCompositionWindow(ctx, &cf);
    CANDIDATEFORM cand{};
    cand.dwIndex = 0;
    cand.dwStyle = CFS_CANDIDATEPOS;
    cand.ptCurrentPos = cf.ptCurrentPos;
    ::ImmSetCandidateWindow(ctx, &cand);
    // 组合串用等宽字体（和正文一致，不然宽度对不上、下划线会错位）
    LOGFONTW lf{};
    lf.lfHeight = -static_cast<LONG>(L.fsMono);
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    const std::wstring fam = toWide(themeOf(e).fontMono);
    ::lstrcpynW(lf.lfFaceName, fam.c_str(), LF_FACESIZE);
    ::ImmSetCompositionFontW(ctx, &lf);
    ::ImmReleaseContext(hwnd, ctx);
}

// ===========================================================================
// 关窗 / 换文件前的「未写盘」确认
// ===========================================================================
// 打字是自动写盘的，所以 dirty 只可能是「解析不过的那几行」。
// 先试着救一次（这次要是能解析，就自己写进去了），救不了必须让人知道 ——
// 只在 stdout 打一行等于没说：GUI 用户看不到那个控制台。
bool confirmDiscardDirty(Editor& e, const char* what);

// ===========================================================================
// 滚轮
// ===========================================================================
// 方向只在这里定一次：**notch = +1 就是「滚轮向前 / 向上」= 看更前面的内容**，
// 所以所有列表的 scroll 偏移都要**减小**（scroll 是「第一个可见项往下挪了多少像素」）。
//
// 这条以前散在五个地方各写一遍，文本那一路就写成了 `+=`：同一台机器上，
// 节点树往上滚、文本往下滚 —— 用户一句「滚轮反了」就是这个。
int wheelNotch(int delta) { return delta > 0 ? 1 : (delta < 0 ? -1 : 0); }

// notch → scroll 偏移的增量。上滚 = 负数。
int wheelScrollDelta(int notch, int unit) { return -notch * unit; }

bool confirmDiscardDirty(Editor& e, const char* what) {
    if (!e.dirty) return true;
    applyText(e, e.src.text, true);  // 先救一次：这次能解析就写进去了
    if (!e.dirty) return true;
    const std::wstring msg =
        toWide(std::string("还有语法错误，这些改动没有写进磁盘：\n") + e.parseError +
               "\n\n" + what + "就会丢掉它们。仍然继续吗？");
    const int r = ::MessageBoxW(nullptr, msg.c_str(), L"MorphFrame 编辑器",
                                MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2);
    return r == IDYES;
}

// 鼠标落在哪个视图里。自由布局之后**不能再用 x 区间判断**（数据面板可以停在左边）。
int viewAtPoint(const Editor& e, const Layout& L, int x, int y) {
    for (int v = 0; v < ViewCount; ++v) {
        if (!e.view[v]) continue;
        const Rect r = L.viewRect[v];
        if (r.w <= 0.0f || r.h <= 0.0f) continue;
        if (static_cast<float>(x) >= r.x && static_cast<float>(x) <= r.right() &&
            static_cast<float>(y) >= r.y && static_cast<float>(y) <= r.bottom()) {
            return v;
        }
    }
    return -1;
}

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    Editor* e = editorOf(hwnd);

    switch (msg) {
        case WM_CREATE: {
            const CREATESTRUCTW* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
            e = static_cast<Editor*>(cs->lpCreateParams);
            ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(e));
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_SIZE: {
            if (e == nullptr) return 0;
            e->drawW = std::max(1, static_cast<int>(LOWORD(lp)));
            e->drawH = std::max(1, static_cast<int>(HIWORD(lp)));
            ensureCaretVisible(*e, layoutFor(*e));
            if (e->renderer.hasWindowTarget()) {
                std::string error;
                if (!e->renderer.resizeWindowTarget(e->drawW, e->drawH, error)) {
                    e->gfxError = error;
                }
            }
            return 0;
        }
        case WM_TIMER: {
            if (e == nullptr) return 0;
            const unsigned long long now = ::GetTickCount64();
            bool needPaint = false;
            // 热条增量采样：每个心跳算一个点（大场景开窗不会卡一下）
            if (e->heatNext < static_cast<int>(e->heat.size())) {
                stepHeat(*e);
                needPaint = true;
            }
            if (e->playing) {
                // 播放头**由时钟派生**：起始帧 + 经过的秒数 × fps。
                // 不做「每帧 += dt」的累加 —— 那样掉一帧就会累积漂移，
                // 也就不再是「帧号能重建一切」了。
                const double elapsed = static_cast<double>(now - e->playStartMs) / 1000.0;
                const double duration = static_cast<double>(e->totalFrames) / std::max(1.0, e->fps);
                double t = static_cast<double>(e->playStartFrame) / std::max(1.0, e->fps) + elapsed;
                if (duration > 0.0 && t >= duration) t = std::fmod(t, duration);
                setFrame(*e, static_cast<long long>(std::floor(t * e->fps)));
                needPaint = true;
            }
            if (needPaint) repaint(hwnd);
            return 0;
        }
        case WM_PAINT: {
            if (e == nullptr) return 0;
            PAINTSTRUCT ps;
            ::BeginPaint(hwnd, &ps);
            RECT rc = {};
            ::GetClientRect(hwnd, &rc);
            const int w = std::max(1, static_cast<int>(rc.right));
            const int h = std::max(1, static_cast<int>(rc.bottom));
            e->drawW = w;
            e->drawH = h;

            if (!e->renderer.hasWindowTarget()) {
                std::string error;
                if (!e->renderer.createWindowTarget(hwnd, w, h, error)) {
                    e->gfxError = error;
                    ::EndPaint(hwnd, &ps);
                    return 0;
                }
                e->gfxError.clear();
            }

            ensureTokens(*e);
            // 标题跟着主题 / 缩放 / 未写入标记走：在绘制前一刻算一次，省得散落到每个改状态的地方
            {
                const std::wstring before = e->title;
                refreshTitle(*e);
                if (e->title != before) ::SetWindowTextW(hwnd, e->title.c_str());
            }
            const Layout L = layoutFor(*e);
            DrawList sceneList;
            DrawList ui;
            renderSceneInto(*e, sceneList, L);
            buildUi(*e, ui);

            std::string error;
            if (!e->renderer.drawWindow(sceneList, &ui, themeOf(*e).bg, error)) {
                if (!error.empty()) e->gfxError = error;
            } else if (!e->painted) {
                e->painted = true;
                std::printf("编辑器：首帧已绘制 %dx%d（节点 %d，文本 %d 行）\n", w, h,
                            static_cast<int>(e->flat.size()), e->src.lineCount());
                std::fflush(stdout);
            }
            ::EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_KEYDOWN: {
            if (e == nullptr) return 0;
            const bool ctrl = (::GetKeyState(VK_CONTROL) & 0x8000) != 0;

            // 1) 改值输入框开着：键盘全归它
            if (e->ve.active) {
                if (wp == VK_RETURN) {
                    commitValue(*e);
                } else if (wp == VK_ESCAPE) {
                    e->ve = ValueEdit{};
                    e->focus = Focus::Text;
                } else if (wp == VK_BACK) {
                    std::string& s = e->ve.text;
                    while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) {
                        s.pop_back();
                    }
                    if (!s.empty()) s.pop_back();
                }
                repaint(hwnd);
                return 0;
            }

            // 2) Ctrl 组合：不管焦点在谁身上都生效（文本里也常用）
            if (ctrl) {
                switch (wp) {
                    case 'S':
                        applyText(*e, e->src.text, true);
                        conPrint(*e, e->dirty ? ("有语法错误，没写盘：" + e->parseError)
                                              : "已写入磁盘");
                        setView(*e, ViewConsole, true);
                        repaint(hwnd);
                        return 0;
                    case 'Z':
                        // Ctrl+Shift+Z 也是重做（有些编辑器的习惯）
                        if ((::GetKeyState(VK_SHIFT) & 0x8000) != 0) redoEdit(*e);
                        else undoEdit(*e);
                        ensureCaretVisible(*e, layoutFor(*e));
                        repaint(hwnd);
                        return 0;
                    case 'Y':
                        redoEdit(*e);
                        ensureCaretVisible(*e, layoutFor(*e));
                        repaint(hwnd);
                        return 0;
                    case 'F':
                        setView(*e, ViewText, true);
                        setFocus(*e, Focus::Text);
                        e->find.focused = true;
                        findOpen(*e);
                        ensureCaretVisible(*e, layoutFor(*e));
                        repaint(hwnd);
                        return 0;
                    case 'P':
                        setView(*e, ViewConsole, true);
                        setFocus(*e, Focus::Console);
                        repaint(hwnd);
                        return 0;
                    case 'R':
                        loadScene(*e);
                        repaint(hwnd);
                        return 0;
                    case VK_SPACE:
                        togglePlay(*e);
                        repaint(hwnd);
                        return 0;
                    default:
                        // **不要吞掉**：以前这里 `return 0`，于是 Ctrl+A / C / X / V
                        // 全部到不了 textKey —— 「复制粘贴剪切没反应」就是这一行。
                        // 交回给下面的焦点分派（文本视图里那一套 case 才是真正的实现）。
                        break;
                }
            }

            // 3) 控制台
            if (e->focus == Focus::Console) {
                consoleKey(*e, hwnd, wp);
                return 0;
            }

            // 3.5) F3 / Shift+F3：上一个 / 下一个（查找栏关着也能用，用的是上次的查询串）
            if (wp == VK_F3 && e->view[ViewText]) {
                const bool back = (::GetKeyState(VK_SHIFT) & 0x8000) != 0;
                if (e->find.query.empty()) {
                    setView(*e, ViewText, true);
                    setFocus(*e, Focus::Text);
                    findOpen(*e);  // 没有查询串：把栏打开让人输
                } else {
                    findStep(*e, back ? -1 : +1, /*fromCaret=*/!back);
                    ensureCaretVisible(*e, layoutFor(*e));
                }
                repaint(hwnd);
                return 0;
            }

            // 4) 文本
            if (e->focus == Focus::Text && e->view[ViewText]) {
                textKey(*e, hwnd, wp);
                return 0;
            }

            // 5) 其它：播放器快捷键
            playerKey(*e, hwnd, wp);
            return 0;
        }
        case WM_CHAR: {
            if (e == nullptr) return 0;
            const wchar_t ch = static_cast<wchar_t>(wp);
            if (ch == L'\r' || ch == L'\n' || ch == L'\b' || ch == 27 || ch == L'\t') return 0;
            if (ch < 0x20) return 0;  // 控制字符（Ctrl+S 之类）不当文本
            // UTF-16 → UTF-8（BMP 就够；代理对不管）
            char buf[4] = {0, 0, 0, 0};
            if (ch < 0x80) {
                buf[0] = static_cast<char>(ch);
            } else if (ch < 0x800) {
                buf[0] = static_cast<char>(0xC0 | (ch >> 6));
                buf[1] = static_cast<char>(0x80 | (ch & 0x3F));
            } else {
                buf[0] = static_cast<char>(0xE0 | (ch >> 12));
                buf[1] = static_cast<char>(0x80 | ((ch >> 6) & 0x3F));
                buf[2] = static_cast<char>(0x80 | (ch & 0x3F));
            }
            const std::string s(buf);
            // 输入法刚插进去的字，系统可能还会用 WM_CHAR 补一遍：对得上就丢掉
            if (consumeImeEcho(*e, s, ::GetTickCount64())) return 0;
            if (e->ve.active) {
                e->ve.text += s;
                repaint(hwnd);
                return 0;
            }
            if (typingGoesToFind(*e)) {
                // 打一个字就重算匹配，并跳到「打开查找栏时的位置」之后第一个命中（和常规查找栏一致）
                e->find.query += s;
                findRefresh(*e);
                findFollowTyping(*e);
                ensureCaretVisible(*e, layoutFor(*e));
                repaint(hwnd);
                return 0;
            }
            if (e->focus == Focus::Console) {
                e->con.input.insert(static_cast<std::size_t>(e->con.caret), s);
                e->con.caret += static_cast<int>(s.size());
                repaint(hwnd);
                return 0;
            }
            if (e->focus == Focus::Text && e->view[ViewText]) {
                if (e->playing) e->playing = false;  // 编辑时停播（别一边改一边播）
                insertText(*e, s);
                ensureTokens(*e);
                // 打出一个身份字符 / 点：刷新补全；空格和别的符号：收起浮层
                const bool ident = s.size() == 1 && isIdentChar(static_cast<unsigned char>(s[0]));
                if (ident) {
                    compRefresh(*e, false);
                } else if (s == ".") {
                    compRefresh(*e, true);
                } else {
                    compCancel(*e);
                }
                ensureCaretVisible(*e, layoutFor(*e));
                repaint(hwnd);
            }
            return 0;
        }
        case WM_MOUSEHWHEEL: {
            // 横向滚轮（倾斜的滚轮 / 触控板横滑）：以前完全没接，用户滚它没反应
            if (e == nullptr) return 0;
            POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ::ScreenToClient(hwnd, &pt);
            const Layout L = layoutFor(*e);
            if (viewAtPoint(*e, L, pt.x, pt.y) == ViewText) {
                const int notch = wheelNotch(GET_WHEEL_DELTA_WPARAM(wp));
                // 注意方向：横向滚轮向右滚 = notch < 0 = 看更右边的内容
                e->text.scrollX = std::clamp(
                    e->text.scrollX - wheelScrollDelta(notch, static_cast<int>(32.0f * L.scale)), 0,
                    static_cast<int>(textMaxScrollX(*e, L)));
                repaint(hwnd);
            }
            return 0;
        }
        case WM_MOUSEWHEEL: {
            if (e == nullptr) return 0;
            POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ::ScreenToClient(hwnd, &pt);
            const int notch = wheelNotch(GET_WHEEL_DELTA_WPARAM(wp));
            const bool shift = (::GetKeyState(VK_SHIFT) & 0x8000) != 0;
            const int lines = 3;  // Windows 的默认「一格三行」
            const Layout L = layoutFor(*e);
            // **按「鼠标落在哪个视图里」分派**，不用 x 区间猜：数据面板可以停在左边，
            // 节点树可以停在右边 —— 以前写成「x 在文本右边 = 树」那种，滚错面板是必然的。
            const int v = viewAtPoint(*e, L, pt.x, pt.y);
            if (v == ViewText) {
                if (shift) {
                    // Shift+滚轮 = 横向滚：场景里的注释行常常比面板宽，不然只能看到半行。
                    // 上界是「内容宽 - 可见宽」（和拖滚动条同一个数），不是拍脑袋的 8000。
                    e->text.scrollX = std::clamp(
                        e->text.scrollX + wheelScrollDelta(notch, static_cast<int>(12.0f * L.scale)),
                        0, static_cast<int>(textMaxScrollX(*e, L)));
                } else {
                    e->text.scrollY +=
                        wheelScrollDelta(notch, lines * static_cast<int>(L.lineH));
                    clampTextScroll(*e, L);  // 滚轮不跟着光标走
                }
            } else if (v == ViewTree) {
                e->treeScroll += wheelScrollDelta(notch, lines * static_cast<int>(L.rowH));
                const int visible = std::max(1, static_cast<int>(L.tree.h / L.rowH));
                const int maxScroll = std::max(
                    0, static_cast<int>(e->flat.size()) * static_cast<int>(L.rowH) -
                           visible * static_cast<int>(L.rowH));
                e->treeScroll = std::clamp(e->treeScroll, 0, maxScroll);
            } else if (v == ViewInspector && e->tab == 1) {
                const int rows = std::max(0, static_cast<int>(e->flat.size()) - 1);
                const int maxScroll = std::max(0, rows * static_cast<int>(L.rowH));
                e->tableScroll += wheelScrollDelta(notch, lines * static_cast<int>(L.rowH));
                e->tableScroll = std::clamp(e->tableScroll, 0, maxScroll);
            } else if (v == ViewConsole) {
                // 控制台上滚：什么都不做（输出固定在最后几行）。以前这里会翻帧，
                // 读完一条消息顺手滚一下就跳帧，很吓人。
            } else if (L.hasText) {
                e->playing = false;
                setFrame(*e, e->frame - notch);  // 上滚 = 上一帧
            }
            repaint(hwnd);
            return 0;
        }
        case WM_LBUTTONDBLCLK: {
            if (e == nullptr) return 0;
            const Layout L = layoutFor(*e);
            const int x = static_cast<int>(GET_X_LPARAM(lp));
            const int y = static_cast<int>(GET_Y_LPARAM(lp));

            // 双击「槽内的缝」= 这两段回到等分
            const int sm = seamAtPoint(L, x, y);
            if (sm >= 0 && sm < static_cast<int>(L.seams.size())) {
                const SlotSeam& seam = L.seams[static_cast<std::size_t>(sm)];
                const std::vector<int> order = slotViewsInOrder(*e, seam.dock);
                if (seam.index + 1 < static_cast<int>(order.size())) {
                    e->viewWeight[order[static_cast<std::size_t>(seam.index)]] = 1.0f;
                    e->viewWeight[order[static_cast<std::size_t>(seam.index + 1)]] = 1.0f;
                    saveSettings(*e);
                    repaint(hwnd);
                    return 0;
                }
            }

            // 双击四条全局分隔条 = 这一条回到默认（左栏/右栏/控制台/中列比例）
            const int sp = splitAtPoint(L, x, y);
            if (sp >= 0) {
                switch (sp) {
                    case SplitLeft: e->dockLeftW = 0.0f; break;
                    case SplitRight: e->dockRightW = 0.0f; break;
                    case SplitConsole: e->dockConsoleH = 0.0f; break;
                    default: e->dockCenterSplit = 0.0f; break;
                }
                saveSettings(*e);
                repaint(hwnd);
                return 0;
            }

            // 双击视图标题栏 = 折叠 / 展开
            {
                int tv = -1;
                if (tabAt(L, x, y) < 0 && viewTitleAt(*e, L, x, y, tv)) {
                    toggleFold(*e, tv);
                    saveSettings(*e);
                    repaint(hwnd);
                    return 0;
                }
            }

            // 双击文本区 = 选一个词（Ctrl+双击 = 选整行，省掉三击计数）
            if (viewAtPoint(*e, L, x, y) == ViewText) {
                int line = 1;
                int col = 1;
                if (textHitTest(*e, L, x, y, line, col)) {
                    setFocus(*e, Focus::Text);
                    setCaret(*e, line, col, false);
                    if ((::GetKeyState(VK_CONTROL) & 0x8000) != 0) selectLineAtCaret(*e);
                    else selectWordAtCaret(*e);
                    compCancel(*e);
                    repaint(hwnd);
                }
                return 0;
            }

            // 双击（数据面板）= 改值（单击拖动是改时间，两者分工不冲突）
            e->drag = KeyDrag{};
            if (e->tab == 0 && viewAtPoint(*e, L, x, y) == ViewInspector) {
                const ValueTarget t = hitTestValue(*e, L, x, y);
                if (t.ok) {
                    beginValueEdit(*e, t, y);
                    repaint(hwnd);
                }
            }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            if (e == nullptr) return 0;
            const int x = static_cast<int>(GET_X_LPARAM(lp));
            const int y = static_cast<int>(GET_Y_LPARAM(lp));
            const Layout L = layoutFor(*e);

            // 改值输入框开着：点候选直接提交；点框里不动；点外面就取消
            if (e->ve.active) {
                if (static_cast<float>(x) >= e->ve.x && static_cast<float>(x) <= e->ve.x + e->ve.w &&
                    static_cast<float>(y) >= e->ve.y &&
                    static_cast<float>(y) <= e->ve.y + 46.0f * L.scale) {
                    return 0;
                }
                const float chipW = L.fsMono * 6.0f + 14.0f * L.scale;
                const float chipH = 22.0f * L.scale;
                float cy = e->ve.y + 46.0f * L.scale + 6.0f * L.scale;
                float cx = e->ve.x;
                for (const std::string& word : e->ve.words) {
                    if (cx + chipW > e->ve.x + e->ve.w) {
                        cx = e->ve.x;
                        cy += chipH + 4.0f * L.scale;
                    }
                    if (static_cast<float>(x) >= cx && static_cast<float>(x) <= cx + chipW &&
                        static_cast<float>(y) >= cy && static_cast<float>(y) <= cy + chipH) {
                        e->ve.text = word;
                        commitValue(*e);
                        repaint(hwnd);
                        return 0;
                    }
                    cx += chipW + 6.0f * L.scale;
                }
                e->ve = ValueEdit{};
                repaint(hwnd);
                return 0;
            }

            // 顶栏的小开关：视图开关（「窗口菜单」就这一排）
            if (y < static_cast<int>(L.topBar)) {
                const int chip = chipAt(L, x, y);
                if (chip >= 0) {
                    const bool next = !e->view[chip];
                    setView(*e, chip, next);
                    if (next && chip == ViewText) setFocus(*e, Focus::Text);
                    if (next && chip == ViewConsole) setFocus(*e, Focus::Console);
                    repaint(hwnd);
                }
                return 0;
            }

            // 底部：拖进度条
            if (y >= static_cast<int>(L.bottom.y)) {
                e->dragging = true;
                e->playing = false;
                ::SetCapture(hwnd);
                const int usable = std::max(1, static_cast<int>(L.w) - 2 * static_cast<int>(L.margin));
                const double u =
                    std::clamp(static_cast<double>(x - static_cast<int>(L.margin)) / usable, 0.0,
                               1.0);
                setFrame(*e, static_cast<long long>(std::llround(u * (e->totalFrames - 1))));
                repaint(hwnd);
                return 0;
            }

            // 横向滚动条：压在文本面板底边上，比正文先判（拖它不该移动光标）
            if (L.hScrollOn && static_cast<float>(x) >= L.hScroll.x &&
                static_cast<float>(x) <= L.hScroll.right() &&
                static_cast<float>(y) >= L.hScroll.y - 2.0f * L.scale &&
                static_cast<float>(y) <= L.hScroll.bottom() + 2.0f * L.scale) {
                e->hbarDrag = true;
                e->hbarStartX = x;
                e->playing = false;
                ::SetCapture(hwnd);
                // 点在轨道上（不在滑块上）就先跳到那个位置：**滑块中心对准鼠标**，
                // 这样「点一下」和「接着拖」是同一套映射（滑块不会在按下时先跳一下）。
                const Rect thumb = hScrollThumb(*e, L);
                const float travel = std::max(1.0f, L.hScroll.w - thumb.w);
                const float maxScroll = textMaxScrollX(*e, L);
                const float u = std::clamp(
                    (static_cast<float>(x) - thumb.w * 0.5f - L.hScroll.x) / travel, 0.0f, 1.0f);
                e->text.scrollX = static_cast<int>(std::lround(u * maxScroll));
                e->hbarStartScroll = e->text.scrollX;
                repaint(hwnd);
                return 0;
            }

            // 查找栏：压在正文上，所以最前判。点它不移动光标（接着打字就是改查询串）
            if (L.findOn && static_cast<float>(x) >= L.findBar.x &&
                static_cast<float>(x) <= L.findBar.right() && static_cast<float>(y) >= L.findBar.y &&
                static_cast<float>(y) <= L.findBar.bottom()) {
                setFocus(*e, Focus::Text);
                e->find.focused = true;  // 点进查找栏才会吃掉接下来打的字
                repaint(hwnd);
                return 0;
            }

            // 错误横幅：点一下跳到出错那一行（有行号才跳）
            if (L.errorOn && e->errorLine > 0 && static_cast<float>(x) >= L.errorBanner.x &&
                static_cast<float>(x) <= L.errorBanner.right() &&
                static_cast<float>(y) >= L.errorBanner.y &&
                static_cast<float>(y) <= L.errorBanner.bottom()) {
                jumpToLine(*e, e->errorLine, e->errorCol);
                repaint(hwnd);
                return 0;
            }

            // 分隔条：压在面板边界上，所以比面板先判（槽内的缝比全局的四条先判：
            // 它们落在面板内部，和左右两条竖条不重叠，但和「点面板」重叠）
            {
                const int sm = seamAtPoint(L, x, y);
                if (sm >= 0 && sm < static_cast<int>(L.seams.size())) {
                    const SlotSeam& seam = L.seams[static_cast<std::size_t>(sm)];
                    const std::vector<int> order = slotViewsInOrder(*e, seam.dock);
                    if (seam.index + 1 < static_cast<int>(order.size())) {
                        const int va = order[static_cast<std::size_t>(seam.index)];
                        const int vb = order[static_cast<std::size_t>(seam.index + 1)];
                        e->layoutDrag.seam = sm;
                        e->layoutDrag.startY = y;
                        e->layoutDrag.startValue = L.viewRect[va].h;
                        e->layoutDrag.startValue2 = L.viewRect[vb].h;
                        e->playing = false;
                        ::SetCapture(hwnd);
                        repaint(hwnd);
                        return 0;
                    }
                }
                const int sp = splitAtPoint(L, x, y);
                if (sp >= 0) {
                    e->layoutDrag.split = sp;
                    e->layoutDrag.startX = x;
                    e->layoutDrag.startY = y;
                    switch (sp) {
                        case SplitLeft: e->layoutDrag.startValue = L.slot[DockLeft].w; break;
                        case SplitRight: e->layoutDrag.startValue = L.slot[DockRight].w; break;
                        case SplitConsole: e->layoutDrag.startValue = L.slot[DockConsole].h; break;
                        default: e->layoutDrag.startValue = L.centerSplit; break;
                    }
                    e->playing = false;
                    ::SetCapture(hwnd);
                    repaint(hwnd);
                    return 0;
                }
            }

            // 视图标题栏：按住可以把它拖到别的槽（松手才换）。
            // 数据面板的 tab 也算标题栏 —— 所以 tab 命中优先，点 tab 还是切 tab。
            {
                int tv = -1;
                if (tabAt(L, x, y) < 0 && viewTitleAt(*e, L, x, y, tv)) {
                    e->layoutDrag.view = tv;
                    e->layoutDrag.startX = x;
                    e->layoutDrag.startY = y;
                    e->layoutDrag.mouseX = x;
                    e->layoutDrag.mouseY = y;
                    e->layoutDrag.moved = false;
                    ::SetCapture(hwnd);
                    return 0;
                }
            }

            // 照「鼠标落在哪个视图里」分派（自由布局之后不能用 x 区间判断了）
            const int v = viewAtPoint(*e, L, x, y);

            // 控制台：点一下就聚焦输入
            if (v == ViewConsole) {
                setFocus(*e, Focus::Console);
                e->con.caret = static_cast<int>(e->con.input.size());
                repaint(hwnd);
                return 0;
            }

            // 节点树：点一行 = 选中它
            if (v == ViewTree) {
                const int row = hitTestTree(*e, L, y);
                if (row >= 0) e->selected = row;
                setFocus(*e, Focus::None);
                repaint(hwnd);
                return 0;
            }

            // 数据面板：tab / 节点表选行 / 拖关键帧
            if (v == ViewInspector) {
                const int tab = tabAt(L, x, y);
                if (tab >= 0) {
                    e->tab = tab;
                    e->tableScroll = 0;
                    repaint(hwnd);
                    return 0;
                }
                // 体检：点一行跳到那一行（这一栏的用处就是「去改」）
                if (e->tab == 2) {
                    const int row = findingAt(*e, L, y);
                    if (row >= 0 && row < static_cast<int>(e->findings.size())) {
                        const int line = e->findings[static_cast<std::size_t>(row)].line;
                        if (line > 0) jumpToLine(*e, line, 1);
                        repaint(hwnd);
                        return 0;
                    }
                }
                if (e->tab == 1) {
                    const float rowsTop = L.inspector.y + L.panelHeader + L.rowH + 4.0f * L.scale;
                    const int row = static_cast<int>((static_cast<float>(y) - rowsTop +
                                                      static_cast<float>(e->tableScroll)) /
                                                     L.rowH);
                    if (row >= 0 && row < static_cast<int>(e->flat.size())) {
                        // 表格是按指令数排序的，所以要还原出那一行对应哪个节点
                        std::vector<int> order(e->flat.size());
                        for (std::size_t i = 0; i < order.size(); ++i) {
                            order[i] = static_cast<int>(i);
                        }
                        std::stable_sort(order.begin(), order.end(), [e](int a, int b) {
                            const long long ca =
                                cmdsOf(*e, e->flat[static_cast<std::size_t>(a)].node);
                            const long long cb =
                                cmdsOf(*e, e->flat[static_cast<std::size_t>(b)].node);
                            if (ca != cb) return ca > cb;
                            return a < b;
                        });
                        e->selected = order[static_cast<std::size_t>(row)];
                    }
                } else if (e->tab == 0) {
                    std::size_t prop = 0;
                    std::size_t key = 0;
                    if (hitTestKey(*e, L, x, y, prop, key)) {
                        const ed::NodeDecl* node =
                            e->flat[static_cast<std::size_t>(e->selected)].node;
                        const ed::Keyframe& k = node->props[prop].track.keys[key];
                        if (node->props[prop].generated) {
                            e->drag.hint =
                                "这是 x 的 repeat / template / inherit 生成的属性，数据面板只读";
                        } else if (!k.timeLiteral) {
                            e->drag.hint =
                                "这个关键帧的时间是表达式（`@t1` 之类），拖动会冲掉推导 —— "
                                "先改成数字再拖";
                        } else {
                            SourceText tmp = e->src;  // 复用 byteInLine 的换算
                            std::string before;
                            std::string error;
                            if (!setKeyframeTimeText(tmp, k, k.time, before, error)) {
                                e->drag.hint = error;
                            } else {
                                e->drag.active = true;
                                e->drag.prop = prop;
                                e->drag.key = key;
                                e->drag.baseTime = k.time;
                                e->drag.currentTime = k.time;
                                e->drag.baseText = e->src.text;
                                e->drag.current = e->src.text;
                                e->drag.changed = false;
                                e->drag.hint.clear();
                                const std::size_t line = static_cast<std::size_t>(k.timeLine);
                                const std::size_t base = e->src.lineBegin[line];
                                e->drag.start = base + e->src.byteInLine(line, k.timeCol);
                                e->drag.len = e->src.byteInLine(line, k.timeEndCol + 1) -
                                              e->src.byteInLine(line, k.timeCol);
                                e->drag.before = e->src.text.substr(e->drag.start, e->drag.len);
                                e->playing = false;
                                ::SetCapture(hwnd);
                            }
                        }
                    }
                }
                setFocus(*e, Focus::None);
                repaint(hwnd);
                return 0;
            }

            // 文本区：点一下放光标；按住拖就是选；Shift+点从原光标扩选区
            if (v == ViewText) {
                int line = 1;
                int col = 1;
                if (textHitTest(*e, L, x, y, line, col)) {
                    const bool extend = (::GetKeyState(VK_SHIFT) & 0x8000) != 0;
                    setFocus(*e, Focus::Text);
                    e->find.focused = false;  // 点回正文：字该进正文
                    setCaret(*e, line, col, extend);
                    e->text.dragging = true;
                    compCancel(*e);
                    ::SetCapture(hwnd);
                }
                repaint(hwnd);
                return 0;
            }

            // 画面区：点一下播放 / 暂停
            if (v == ViewPreview) {
                setFocus(*e, Focus::Preview);
                togglePlay(*e);
                repaint(hwnd);
                return 0;
            }
            setFocus(*e, Focus::None);
            repaint(hwnd);
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (e == nullptr) return 0;
            const int mx = static_cast<int>(GET_X_LPARAM(lp));
            const int my = static_cast<int>(GET_Y_LPARAM(lp));

            // 拖选：光标跟着鼠标走，anchor 不动
            if (e->text.dragging) {
                const Layout L = layoutFor(*e);
                int hitLine = 1;
                int hitCol = 1;
                if (textHitTest(*e, L, mx, my, hitLine, hitCol)) {
                    e->text.caretLine = hitLine;
                    e->text.caretCol = hitCol;
                    e->text.goalCol = -1;
                } else {
                    // 拖出面板上/下边：按行号估一个（左/右越界已经被 textHitTest 夹住）
                    const float top = L.text.y + L.panelHeader;
                    const float below =
                        static_cast<float>(my) - top + static_cast<float>(e->text.scrollY);
                    const int row = static_cast<int>(below / std::max(1.0f, L.lineH));
                    e->text.caretLine =
                        std::clamp(row + 1, 1, std::max(1, e->src.lineCount()));
                    e->text.caretCol = lineCols(*e, e->text.caretLine) + 1;
                }
                ensureCaretVisible(*e, L);
                repaint(hwnd);
                return 0;
            }

            // 拖横向滚动条：**按滑块自己的行程换算**（轨道宽 - 滑块宽），不是按轨道宽。
            // 以前除以轨道宽，比例对不上，鼠标按住滑块一拖它就往前跑，越到右边越远。
            if (e->hbarDrag) {
                const Layout L = layoutFor(*e);
                const Rect thumb = hScrollThumb(*e, L);
                const float travel = std::max(1.0f, L.hScroll.w - thumb.w);
                const float maxScroll = textMaxScrollX(*e, L);
                const float dx = static_cast<float>(mx - e->hbarStartX);
                const float next = static_cast<float>(e->hbarStartScroll) + dx / travel * maxScroll;
                e->text.scrollX = static_cast<int>(std::lround(std::clamp(next, 0.0f, maxScroll)));
                repaint(hwnd);
                return 0;
            }

            // 拖槽内的缝：两边一起变，比例按像素存（窗口缩放时比例不变）
            if (e->layoutDrag.seam >= 0 &&
                e->layoutDrag.seam < static_cast<int>(layoutFor(*e).seams.size())) {
                const Layout L = layoutFor(*e);
                const SlotSeam& seam = L.seams[static_cast<std::size_t>(e->layoutDrag.seam)];
                const std::vector<int> order = slotViewsInOrder(*e, seam.dock);
                if (seam.index + 1 < static_cast<int>(order.size())) {
                    const int va = order[static_cast<std::size_t>(seam.index)];
                    const int vb = order[static_cast<std::size_t>(seam.index + 1)];
                    const float s = std::max(0.6f, L.scale);
                    const float dy = static_cast<float>(my - e->layoutDrag.startY);
                    const float minH = std::max(60.0f * s, L.panelHeader * 2.0f);
                    const float sum = e->layoutDrag.startValue + e->layoutDrag.startValue2;
                    // 槽本来就不够高时（两段加起来还没有两个最小高），上界会小于下界 ——
                    // `std::clamp` 的 lo > hi 是未定义行为，这里先把上界抬到不小于下界。
                    const float maxA = std::max(minH, sum - minH);
                    float a = std::clamp(e->layoutDrag.startValue + dy, minH, maxA);
                    float b = sum - a;
                    e->viewWeight[va] = std::max(0.01f, a / s);
                    e->viewWeight[vb] = std::max(0.01f, b / s);
                    repaint(hwnd);
                    return 0;
                }
            }

            // 拖分隔条：改的是「逻辑像素」，所以除回 scale 再存
            if (e->layoutDrag.split >= 0) {
                const Layout L = layoutFor(*e);
                const float s = std::max(0.6f, L.scale);
                const int dx = mx - e->layoutDrag.startX;
                const int dy = my - e->layoutDrag.startY;
                switch (e->layoutDrag.split) {
                    case SplitLeft:
                        e->dockLeftW =
                            std::clamp(e->layoutDrag.startValue + static_cast<float>(dx),
                                       L.fsBody * 8.0f, static_cast<float>(L.w) * 0.45f) /
                            s;
                        break;
                    case SplitRight:
                        e->dockRightW =
                            std::clamp(e->layoutDrag.startValue - static_cast<float>(dx),
                                       L.fsBody * 8.0f, static_cast<float>(L.w) * 0.45f) /
                            s;
                        break;
                    case SplitConsole:
                        e->dockConsoleH =
                            std::clamp(e->layoutDrag.startValue - static_cast<float>(dy),
                                       L.consoleLine * 1.5f, static_cast<float>(L.h) * 0.5f) /
                            s;
                        break;
                    default:
                        e->dockCenterSplit = std::clamp(
                            e->layoutDrag.startValue +
                                static_cast<float>(dy) / std::max(1.0f, L.main.h),
                            0.15f, 0.85f);
                        break;
                }
                repaint(hwnd);
                return 0;
            }

            // 拖视图标题栏：只记位置 + 判「有没有真的拖起来」+ 算落点，松手才动模型
            if (e->layoutDrag.view >= 0) {
                e->layoutDrag.mouseX = mx;
                e->layoutDrag.mouseY = my;
                if (std::abs(mx - e->layoutDrag.startX) + std::abs(my - e->layoutDrag.startY) >
                    static_cast<int>(6.0f * std::max(0.6f, e->uiScale))) {
                    e->layoutDrag.moved = true;
                }
                if (e->layoutDrag.moved) {
                    const Layout L = layoutFor(*e);
                    const int d = dockAtPoint(L, mx, my);
                    e->layoutDrag.dropDock = d;
                    e->layoutDrag.dropIndex =
                        dropIndexAt(L, mx, my, d, e->layoutDrag.view);
                }
                repaint(hwnd);
                return 0;
            }

            // 拖关键帧的预览：**不写盘**，每次从 baseText 重新算一份
            if (e->drag.active) {
                const Layout L = layoutFor(*e);
                const float trackX = L.inspector.x + 132.0f * L.scale;
                const float trackW =
                    std::max(40.0f, L.inspector.right() - trackX - L.margin);
                const double duration = static_cast<double>(e->totalFrames) /
                                        std::max(1.0, e->fps);
                const int vx = static_cast<int>(GET_X_LPARAM(lp));
                double t = (static_cast<double>(vx) - trackX) / trackW * duration;
                t = std::max(0.0, t);
                // 默认吸附到帧网格；按住 Alt 不吸附
                if ((::GetKeyState(VK_MENU) & 0x8000) == 0) {
                    t = std::floor(t * e->fps + 0.5) / std::max(1.0, e->fps);
                }
                if (std::abs(t - e->drag.currentTime) > 1e-6) {
                    e->drag.currentTime = t;
                    const std::string candidate = e->drag.baseText.substr(0, e->drag.start) +
                                                  formatTime(t) +
                                                  e->drag.baseText.substr(e->drag.start +
                                                                          e->drag.len);
                    std::string error;
                    if (parseInto(*e, candidate, error)) {
                        e->drag.current = candidate;
                        e->drag.changed = (candidate != e->drag.baseText);
                        e->drag.hint.clear();
                    } else {
                        e->drag.hint = error;  // 撞到相邻关键帧之类：先不应用，提示出来
                    }
                }
                repaint(hwnd);
                return 0;
            }
            // 悬停高亮：只有「鼠标下面这条变了」才重画，别每次移动都整幅重绘
            {
                const Layout L = layoutFor(*e);
                const int hover = splitAtPoint(L, mx, my);
                if (hover != e->layoutDrag.hover) {
                    e->layoutDrag.hover = hover;
                    repaint(hwnd);
                }
            }
            if (!e->dragging) return 0;
            const Layout L = layoutFor(*e);
            const int usable = std::max(1, static_cast<int>(L.w) - 2 * static_cast<int>(L.margin));
            const double u = std::clamp(
                static_cast<double>(GET_X_LPARAM(lp) - static_cast<int>(L.margin)) / usable, 0.0,
                1.0);
            setFrame(*e, static_cast<long long>(std::llround(u * (e->totalFrames - 1))));
            repaint(hwnd);
            return 0;
        }
        case WM_LBUTTONUP: {
            if (e == nullptr) return 0;
            // 松手：横向滚动条拖完
            if (e->hbarDrag) {
                e->hbarDrag = false;
                ::ReleaseCapture();
                repaint(hwnd);
                return 0;
            }
            // 松手：拖选结束（选区留着 —— 选完还要复制/删）
            if (e->text.dragging) {
                e->text.dragging = false;
                ::ReleaseCapture();
                repaint(hwnd);
                return 0;
            }
            // 松手：槽内的缝拖完存盘
            if (e->layoutDrag.seam >= 0) {
                e->layoutDrag.seam = -1;
                ::ReleaseCapture();
                saveSettings(*e);
                repaint(hwnd);
                return 0;
            }
            // 松手：分隔条拖完存盘（尺寸是「人调出来的」，下次开窗还要在）
            if (e->layoutDrag.split >= 0) {
                e->layoutDrag.split = -1;
                ::ReleaseCapture();
                saveSettings(*e);
                repaint(hwnd);
                return 0;
            }
            // 松手：标题栏拖动 —— 真的拖过才动模型，只是点了一下就当没发生。
            // 换槽 + 插到那个位置（同槽内拖动就是排序）。
            if (e->layoutDrag.view >= 0) {
                const int moving = e->layoutDrag.view;
                if (e->layoutDrag.moved) {
                    const Layout L = layoutFor(*e);
                    const int d = std::clamp(e->layoutDrag.dropDock, 0, DockCount - 1);
                    const int want = e->layoutDrag.dropIndex;
                    moveViewToSlot(*e, moving, d, want);
                    saveSettings(*e);
                    setView(*e, moving, true);
                }
                e->layoutDrag = LayoutDrag{};
                ::ReleaseCapture();
                repaint(hwnd);
                return 0;
            }
            if (e->drag.active) {
                ::ReleaseCapture();
                if (e->drag.changed) {
                    // 提交：写盘 + 入撤销栈（松手才写盘）
                    const std::string after = formatTime(e->drag.currentTime);
                    applyText(*e, e->drag.current, true);
                    pushUndo(*e, EditRecord{e->drag.start, e->drag.before, after});
                } else {
                    std::string error;  // 没改动：把预览还原成磁盘上的文本
                    parseInto(*e, e->src.text, error);
                }
                e->drag = KeyDrag{};
                repaint(hwnd);
                return 0;
            }
            if (e->dragging) {
                e->dragging = false;
                ::ReleaseCapture();
            }
            return 0;
        }
        case WM_SETCURSOR: {
            // 分隔条上换成缩放光标、文本区换成 I 形光标：不然没人知道面板能拖
            if (e != nullptr && LOWORD(lp) == HTCLIENT) {
                POINT pt = {};
                ::GetCursorPos(&pt);
                ::ScreenToClient(hwnd, &pt);
                const Layout L = layoutFor(*e);
                if (e->layoutDrag.view >= 0 || e->layoutDrag.split >= 0 ||
                    e->layoutDrag.seam >= 0) {
                    ::SetCursor(::LoadCursorW(nullptr, IDC_SIZEALL));
                    return TRUE;
                }
                if (seamAtPoint(L, pt.x, pt.y) >= 0) {
                    ::SetCursor(::LoadCursorW(nullptr, IDC_SIZENS));
                    return TRUE;
                }
                const int sp = splitAtPoint(L, pt.x, pt.y);
                if (sp == SplitLeft || sp == SplitRight) {
                    ::SetCursor(::LoadCursorW(nullptr, IDC_SIZEWE));
                    return TRUE;
                }
                if (sp == SplitConsole || sp == SplitCenter) {
                    ::SetCursor(::LoadCursorW(nullptr, IDC_SIZENS));
                    return TRUE;
                }
                int tv = -1;
                if (tabAt(L, pt.x, pt.y) < 0 && viewTitleAt(*e, L, pt.x, pt.y, tv)) {
                    ::SetCursor(::LoadCursorW(nullptr, IDC_SIZEALL));
                    return TRUE;
                }
                if (viewAtPoint(*e, L, pt.x, pt.y) == ViewText) {
                    ::SetCursor(::LoadCursorW(nullptr, IDC_IBEAM));
                    return TRUE;
                }
            }
            return ::DefWindowProcW(hwnd, msg, wp, lp);
        }
        // =====================================================================
        // 输入法（中文 / 日文…）
        // =====================================================================
        // 三段式：START 开组合 → COMPOSITION 更新组合串（自绘）→ END 收掉。
        // **确定下来的那几个字在 COMPOSITION(GCS_RESULTSTR) 里一次落进正文**：
        // 我们 return 0 没进 DefWindowProc，那条「兼容用的 WM_CHAR」不保证会来
        // （中文输入法下经常不来，于是「注释里写不了中文」）。
        // 万一系统还是补了一条 WM_CHAR，由 imeEcho 认出来丢掉，不会插两遍。
        case WM_IME_SETCONTEXT: {
            // 组合串我们自绘，所以把系统那个浮层关掉；候选窗（选字列表）留着，它必须由系统画。
            if (e != nullptr && e->focus == Focus::Text) {
                lp &= ~static_cast<LPARAM>(ISC_SHOWUICOMPOSITIONWINDOW);
            }
            return ::DefWindowProcW(hwnd, msg, wp, lp);
        }
        case WM_IME_STARTCOMPOSITION: {
            if (e != nullptr) {
                e->imeActive = true;
                e->imeText.clear();
                e->imeCaret = 0;
                imePlaceWindow(hwnd, *e);
                repaint(hwnd);
            }
            return 0;
        }
        case WM_IME_COMPOSITION: {
            if (e == nullptr) return 0;
            if (lp & GCS_RESULTSTR) {
                const std::string s = imeCompositionUtf8(hwnd, GCS_RESULTSTR);
                e->imeText.clear();
                e->imeActive = false;
                e->imeCaret = 0;
                if (!s.empty()) {
                    insertComposedText(*e, s);
                    e->imeEcho = s;
                    e->imeEchoAt = ::GetTickCount64();
                }
                repaint(hwnd);
                return 0;
            }
            if (lp & GCS_COMPSTR) {
                const std::string s = imeCompositionUtf8(hwnd, static_cast<DWORD>(lp));
                e->imeText = s;
                e->imeActive = !s.empty();
                e->imeCaret = static_cast<int>(imeCompositionCaret(hwnd, static_cast<DWORD>(lp)));
                imePlaceWindow(hwnd, *e);  // 候选窗跟着光标走
                repaint(hwnd);
                return 0;
            }
            return 0;
        }
        case WM_IME_ENDCOMPOSITION: {
            if (e != nullptr) {
                e->imeText.clear();
                e->imeCaret = 0;
                e->imeActive = false;
                repaint(hwnd);
            }
            return 0;
        }
        case WM_DROPFILES: {
            if (e == nullptr) return 0;
            const HDROP drop = reinterpret_cast<HDROP>(wp);
            wchar_t pathW[1024] = {};
            if (::DragQueryFileW(drop, 0, pathW, 1024) > 0) {
                // 换文件之前先把「解析不过的改动」处理掉：能存就存，存不了就问一句
                if (!confirmDiscardDirty(*e, "换文件")) {
                    ::DragFinish(drop);
                    return 0;
                }
                e->path = toUtf8(std::wstring(pathW));
                e->frame = 0;
                e->playing = false;
                loadScene(*e);
                refreshTitle(*e);
                ::SetWindowTextW(hwnd, e->title.c_str());
                repaint(hwnd);
            }
            ::DragFinish(drop);
            return 0;
        }
        case WM_CLOSE: {
            // 关窗时还留着「解析不过的改动」：先试着救一次；救不回来必须让用户知道
            if (e != nullptr && !confirmDiscardDirty(*e, "关窗")) return 0;
            ::DestroyWindow(hwnd);
            return 0;
        }
        case WM_GETMINMAXINFO: {
            MINMAXINFO* mmi = reinterpret_cast<MINMAXINFO*>(lp);
            // 最小窗口跟着缩放走：150% 的屏上，760x480 已经装不下两栏 + 文本了
            const float s = e != nullptr ? std::clamp(e->uiScale, 1.0f, 2.5f) : 1.0f;
            mmi->ptMinTrackSize.x = static_cast<LONG>(720.0f * s);
            mmi->ptMinTrackSize.y = static_cast<LONG>(460.0f * s);
            return 0;
        }
        case WM_DESTROY:
            ::KillTimer(hwnd, kTimerId);
            ::PostQuitMessage(0);
            return 0;
        default:
            return ::DefWindowProcW(hwnd, msg, wp, lp);
    }
}

// ===========================================================================
// 初始化
// ===========================================================================

void applyViewList(Editor& e, const std::string& list) {
    if (list.empty()) return;
    // 认得的写法：视图名 / `all`（全开）/ `none`（全关）。一个都不认得就**退回默认**，
    // 别把用户的视图全关掉 —— 那种「窗口一片空白、还看不出为什么」最难受。
    bool any = false;
    for (int v = 0; v < ViewCount; ++v) e.view[v] = false;
    std::size_t i = 0;
    while (i <= list.size()) {
        const std::size_t comma = list.find(',', i);
        const std::string name =
            trim(list.substr(i, comma == std::string::npos ? std::string::npos : comma - i));
        if (name == "all") {
            for (int v = 0; v < ViewCount; ++v) e.view[v] = true;
            any = true;
        } else if (name == "none") {
            any = true;
        } else {
            const int v = viewFromName(name);
            if (v >= 0) {
                e.view[v] = true;
                any = true;
            }
        }
        if (comma == std::string::npos) break;
        i = comma + 1;
    }
    if (!any) {
        e.view[ViewText] = true;
        e.view[ViewPreview] = false;
        e.view[ViewTree] = false;
        e.view[ViewInspector] = false;
        e.view[ViewConsole] = true;
    }
}

}  // namespace

// ===========================================================================
// 自检：拿真实的文本手术跑一遍，每一步都和磁盘上的文件对一遍
// ===========================================================================
//
// 为什么要有它：窗口里打字这条路**没法从命令行敲**，但没有验证就只能靠手点。
// 这里的每一步走的都是窗口里同一个函数（insertText / undoEdit / compAccept /
// applyText），所以它绿了，就说明「打字 → 重解析 → 能解析就写盘」那条链子是通的。
//
// 结束时**一定会把文件写回原样**（哪怕中途有断言挂了），所以可以随时跑。

void initEditor(Editor& e, const EditorOptions& opt, bool headless);

namespace {

// 磁盘上的字节（含 BOM）是不是这段文本 —— 自检里每一步都要和它比一次
bool diskEquals(const Editor& e, const std::string& text, bool bom) {
    SourceText disk;
    std::string error;
    if (!readAllText(e.path, disk, error)) return false;
    return disk.bom == bom && disk.text == text;
}

// 磁盘上的字节（含 BOM）是不是和内存里的文本一致
bool diskMatches(const Editor& e) { return diskEquals(e, e.src.text, e.src.bom); }

struct Checker {
    int pass = 0;
    int fail = 0;

    void check(const char* what, bool ok) {
        std::printf("  %s  %s\n", ok ? "[OK]" : "[失败]", what);
        std::fflush(stdout);
        if (ok) {
            ++pass;
        } else {
            ++fail;
        }
    }
};

// 自检专用的临时副本：自检要真的打字写盘，但**绝不能碰用户那个场景文件**。
// 以前直接在原文件上跑，进程被中断（比如把 stdout 接给 `Select-Object -First`，
// PowerShell 会在管道关闭时杀掉进程）就会把「临时插入的一行」留在场景里。
// 现在改成拷贝到 %TEMP% 上跑，杀掉最多留个垃圾临时文件。
struct SelfTestCopy {
    std::string path;
    ~SelfTestCopy() {
        if (path.empty()) return;
        std::error_code ec;
        std::filesystem::remove(std::filesystem::path(toWide(path)), ec);
    }
};

std::string makeSelfTestCopy(const std::string& scenePath, std::string& error) {
    SourceText src;
    if (!readAllText(scenePath, src, error)) return std::string();
    // 放在**场景文件旁边**（不是 %TEMP%）：沙箱/权限常常只允许写工作区，
    // 写不进去就等于自检没法跑。后缀必须跟原文件一样 —— `.xmfscene` 走扩展方言。
    std::filesystem::path base(toWide(scenePath));
    const std::wstring ext = base.extension().wstring();
    std::wstring stem = base.stem().wstring();
    std::wstring name = stem + L".selftest" + std::to_wstring(::GetCurrentProcessId()) + ext;
    const std::filesystem::path dest = base.parent_path() / name;
    std::string writeError;
    if (!writeAllText(toUtf8(dest.wstring()), src, writeError)) {
        error = writeError;
        return std::string();
    }
    return toUtf8(dest.wstring());
}

bool selfTestX(const EditorOptions& opt, std::string& error) {
    SelfTestCopy copy;
    EditorOptions o = opt;
    copy.path = makeSelfTestCopy(opt.sceneFile, error);
    if (copy.path.empty()) {
        error = "x 编辑器自检没法准备临时副本：" + error;
        return false;
    }
    o.sceneFile = copy.path;
    Editor e;
    initEditor(e, o, /*headless=*/true);
    e.readOnly = false;
    if (!loadScene(e)) {
        error = "x 编辑器读不了场景：" + e.loadError;
        return false;
    }
    if (!e.parseError.empty()) {
        error = "x 编辑器自检要一个能解析的场景：" + e.parseError;
        return false;
    }

    const std::string original = e.src.text;
    const bool originalBom = e.src.bom;
    Checker c;
    c.check("x 编辑器：按 x 解析", e.isX);
    c.check("x 编辑器：脱糖后场景非空", e.v1Scene.countNodes() > 0);

    // 1) 加一行注释：x 源仍然能走 x 前端，并且写盘。
    const std::string comment = "\n# x 编辑器自检\n";
    const std::string withComment = original + comment;
    applyEdit(e, withComment, withComment.size(), original.size(), "", comment);
    c.check("x 编辑器：注释行写盘", e.parseError.empty() && diskMatches(e));
    c.check("x 编辑器：撤销回原样", undoEdit(e) && e.src.text == original && diskMatches(e));

    // 2) 跨行的 let 是 x 错误：只留在内存，磁盘不动。
    const std::string badMacro = "let a = 1 +\n  2\n" + original;
    applyEdit(e, badMacro, 0, 0, "", "let a = 1 +\n  2\n");
    c.check("x 编辑器：x 解析错误不写盘",
            !e.parseError.empty() && diskEquals(e, original, originalBom));
    c.check("x 编辑器：撤销错误改动", undoEdit(e) && e.src.text == original && diskMatches(e));

    // 3) 手写属性可改；生成属性只读。场景里没有对应目标就跳过，不硬造。
    ValueTarget staticTarget;
    for (const NodeRef& ref : e.flat) {
        if (ref.node->generated) continue;
        for (const ed::PropDecl& p : ref.node->props) {
            if (p.generated || !p.track.isConstant || p.track.isExpr) continue;
            if (p.track.constant.kind != ed::ValueKind::Number) continue;
            if (findValueTarget(e, ref.node->name + "." + p.key, staticTarget)) break;
        }
        if (staticTarget.ok) break;
    }
    if (staticTarget.ok) {
        beginValueEdit(e, staticTarget, 0);
        e.ve.text = "1.5";
        const bool changed = commitValue(e) && e.src.text.find("1.5") != std::string::npos;
        c.check("x 编辑器：手写属性可改", changed && diskMatches(e));
        c.check("x 编辑器：改值可撤销", undoEdit(e) && e.src.text == original && diskMatches(e));
    }

    ValueTarget generatedTarget;
    for (const NodeRef& ref : e.flat) {
        for (const ed::PropDecl& p : ref.node->props) {
            if (!p.generated || !p.track.isConstant || p.track.isExpr) continue;
            if (p.track.constant.kind != ed::ValueKind::Number) continue;
            if (findValueTarget(e, ref.node->name + "." + p.key, generatedTarget)) break;
        }
        if (generatedTarget.ok) break;
    }
    if (generatedTarget.ok) {
        beginValueEdit(e, generatedTarget, 0);
        e.ve.text = "1.5";
        const bool changed = commitValue(e) && e.src.text.find("1.5") != std::string::npos;
        c.check("x 编辑器：生成属性改源", changed && diskMatches(e));
        c.check("x 编辑器：生成属性改源可撤销",
                undoEdit(e) && e.src.text == original && diskMatches(e));
        e.ve = ValueEdit{};
    }

    std::printf("x 编辑器自检：%d 项通过，%d 项失败\n", c.pass, c.fail);
    std::fflush(stdout);
    if (c.fail > 0) {
        error = "x 编辑器自检有 " + std::to_string(c.fail) + " 项失败";
        return false;
    }
    return true;
}

bool selfTest(const EditorOptions& opt, std::string& error) {
    if (endsWithNoCase(opt.sceneFile, ".xmfscene")) return selfTestX(opt, error);
    SelfTestCopy copy;
    EditorOptions o = opt;
    copy.path = makeSelfTestCopy(opt.sceneFile, error);
    if (copy.path.empty()) {
        error = "自检没法准备临时副本：" + error;
        return false;
    }
    o.sceneFile = copy.path;  // 之后一切读写都落在这个副本上
    Editor e;
    initEditor(e, o, /*headless=*/true);
    e.readOnly = false;  // 这个模式要真的写盘（写完会恢复）
    if (!loadScene(e)) {
        error = "读不了场景文件：" + e.loadError;
        return false;
    }
    if (!e.parseError.empty()) {
        error = "自检要一个能解析的场景：" + e.parseError;
        return false;
    }
    const std::string original = e.src.text;
    const bool originalBom = e.src.bom;
    const int originalLines = e.src.lineCount();
    Checker c;
    std::printf("编辑器自检：%s（%d 行，%d 节点）\n", e.path.c_str(), originalLines,
                static_cast<int>(e.flat.size()));

    // ---- 0. 滚轮方向：上滚 = 看更前面的内容（scroll 偏移变小）----
    // 这条以前散在五处各写一遍，文本那一路写反了：同一台机器上树往上滚、文本往下滚。
    {
        c.check("滚轮上滚 → scroll 偏移变小（全列表同一套方向）",
                wheelScrollDelta(wheelNotch(120), 10) == -10 &&
                    wheelScrollDelta(wheelNotch(-120), 10) == 10 &&
                    wheelNotch(0) == 0);
    }

    // ---- 0b. 自由布局：五个视图互不重叠、都在窗口内；换槽 / 全关也不能算出负数 ----
    {
        Editor t;
        initEditor(t, opt, /*headless=*/true);
        for (int v = 0; v < ViewCount; ++v) t.view[v] = true;
        t.drawW = 1600;
        t.drawH = 900;
        const Layout L = layoutFor(t);
        bool ok = true;
        for (int a = 0; a < ViewCount; ++a) {
            const Rect ra = L.viewRect[a];
            if (ra.w < 20.0f || ra.h < 20.0f) ok = false;
            if (ra.x < -1.0f || ra.right() > static_cast<float>(L.w) + 1.0f || ra.y < -1.0f ||
                ra.bottom() > static_cast<float>(L.h) + 1.0f) {
                ok = false;
            }
            for (int b = a + 1; b < ViewCount; ++b) {
                const Rect rb = L.viewRect[b];
                const bool overlap = ra.x < rb.right() - 0.5f && rb.x < ra.right() - 0.5f &&
                                     ra.y < rb.bottom() - 0.5f && rb.y < ra.bottom() - 0.5f;
                if (overlap) ok = false;
            }
        }
        c.check("五个视图默认布局互不重叠、都在窗口内", ok);

        // 把数据面板拖到左栏：应和节点树竖着分，且都在左栏槽里
        t.dock[ViewInspector] = DockLeft;
        const Layout L2 = layoutFor(t);
        const Rect treeR = L2.viewRect[ViewTree];
        const Rect inspR = L2.viewRect[ViewInspector];
        c.check("数据面板换到左栏后与节点树竖分、不越界",
                inspR.x >= L2.slot[DockLeft].x - 1.0f &&
                    inspR.right() <= L2.slot[DockLeft].right() + 1.0f &&
                    std::abs(inspR.h - treeR.h) <= 2.0f && inspR.y > treeR.y);

        // 全部关掉：不能算出负数尺寸（否则命中测试会乱飞）
        for (int v = 0; v < ViewCount; ++v) t.view[v] = false;
        const Layout L3 = layoutFor(t);
        c.check("所有视图都关掉时布局不产生负数尺寸",
                L3.slot[DockLeft].w >= 0.0f && L3.slot[DockCenterTop].h >= 0.0f &&
                    L3.main.w >= 0.0f);

        // ---- 0c. 槽内排序 / 比例 / 折叠 / 缝 ----
        {
            Editor u;
            initEditor(u, opt, /*headless=*/true);
            u.drawW = 1600;
            u.drawH = 900;
            // 树和文本都放左栏（只改 dock，不动顺序表）：顺序按 ViewKind 兜底 → 文本在前
            u.view[ViewTree] = true;  // 默认只有文本 + 控制台是开的
            u.dock[ViewText] = DockLeft;
            u.dock[ViewTree] = DockLeft;
            const Layout A = layoutFor(u);
            c.check("同槽两个视图：没登记顺序时按 ViewKind 排",
                    u.slotOrder[DockLeft].empty() && A.viewRect[ViewText].y < A.viewRect[ViewTree].y);
            moveViewToSlot(u, ViewText, DockLeft, 1);
            const Layout B = layoutFor(u);
            c.check("拖到「节点下面」之后顺序反过来",
                    B.viewRect[ViewTree].y < B.viewRect[ViewText].y);

            // 比例：文本 3 份、节点 1 份 → 高度大约 3:1
            u.viewWeight[ViewText] = 3.0f;
            u.viewWeight[ViewTree] = 1.0f;
            const Layout C = layoutFor(u);
            const float ratio = C.viewRect[ViewText].h / std::max(1.0f, C.viewRect[ViewTree].h);
            c.check("比例 3:1 真的按 3:1 分高度", std::abs(ratio - 3.0f) < 0.35f);

            // 槽内的缝：两段之间正好一条，而且点得中
            bool seamOk = false;
            for (const SlotSeam& sm : C.seams) {
                if (sm.dock != DockLeft) continue;
                seamOk = seamAtPoint(C, static_cast<int>(sm.rect.cx()),
                                     static_cast<int>(sm.rect.cy())) >= 0;
            }
            c.check("槽内两段之间有一条可点的缝", seamOk);

            // 插入位置：落在第一段中点之上 → 插到最前；之下 → 插到它后面
            const int idxTop = dropIndexAt(C, 10, static_cast<int>(C.viewRect[ViewTree].y) + 4,
                                           DockLeft, -1);
            const int idxBottom = dropIndexAt(
                C, 10, static_cast<int>(C.viewRect[ViewText].bottom()) - 4, DockLeft, -1);
            c.check("落点提示算得出插入位置（上 0 / 下 2）", idxTop == 0 && idxBottom == 2);

            // 折叠：那一段只剩一条标题栏，同槽的另一段变高；而且不求值
            const float before = C.viewRect[ViewText].h;
            toggleFold(u, ViewText);
            const Layout D = layoutFor(u);
            c.check("折叠后只剩标题栏、另一段变高",
                    D.viewFolded[ViewText] && D.viewRect[ViewText].h < 40.0f &&
                        D.viewRect[ViewTree].h > C.viewRect[ViewTree].h &&
                        D.viewRect[ViewText].h + D.viewRect[ViewTree].h <= C.viewRect[ViewText].h +
                                                                        C.viewRect[ViewTree].h + 2.0f);
            DrawList scratch;
            u.selected = 0;
            u.view[ViewPreview] = true;
            u.dock[ViewPreview] = DockCenterTop;
            toggleFold(u, ViewPreview);
            renderSceneInto(u, scratch, layoutFor(u));
            c.check("折叠预览之后不再求值（指令数 0）", scratch.cmds().empty() && before > 40.0f);

            // 复位：尺寸/比例/折叠全回默认
            resetLayout(u);
            for (int v = 0; v < ViewCount; ++v) {
                u.viewWeight[v] = 1.0f;
                u.viewFolded[v] = false;
            }
        }
    }

    // ---- 0b2. 空槽不占宽 ----
    // 栏宽是「最小 140」夹出来的，那个下限只该对「里面有视图」的槽生效。
    // 以前无条件 clamp：默认布局（只开文本 + 控制台）时左右两条空栏各占 140，
    // 正文两侧各空出一条点不出东西的纸带，文本框白窄 280（150% 屏上是 420）。
    {
        Editor t;
        initEditor(t, opt, /*headless=*/true);
        t.drawW = 1600;
        t.drawH = 900;
        const bool defaultViews = t.view[ViewText] && t.view[ViewConsole] && !t.view[ViewTree] &&
                                  !t.view[ViewInspector] && !t.view[ViewPreview];
        const Layout L = layoutFor(t);
        const bool emptySides = L.slot[DockLeft].w == 0.0f && L.slot[DockRight].w == 0.0f;
        const bool fullWidth = std::abs(L.text.x) <= 0.5f &&
                               std::abs(L.text.right() - static_cast<float>(L.w)) <= 0.5f;
        c.check("左右栏没视图时不占宽（默认布局正文占满窗口）",
                defaultViews && emptySides && fullWidth);
        // 开一个节点树：左栏才出现，正文跟着让位
        t.view[ViewTree] = true;
        const Layout L2 = layoutFor(t);
        c.check("打开节点树之后左栏才让出宽度",
                L2.slot[DockLeft].w > 0.0f && L2.text.x >= L2.slot[DockLeft].w - 0.5f);
    }

    // ---- 0b3. 画面不许压在自己的标题栏上 ----
    {
        Editor t;
        initEditor(t, opt, /*headless=*/true);
        t.drawW = 1600;
        t.drawH = 900;
        t.view[ViewPreview] = true;
        const Layout L = layoutFor(t);
        c.check("画面从标题栏下面开始（标题不再压在画面上）",
                L.previewInner.y >= L.preview.y + L.panelHeader - 0.5f &&
                    L.previewInner.bottom() <= L.preview.bottom() + 0.5f &&
                    L.previewInner.right() <= L.preview.right() + 0.5f);
    }

    // ---- 0b4. 横向滚动：上界由内容决定，光标跟着走 ----
    // 以前 Shift+滚轮按 8000px 硬夹，两下就把正文滚出屏幕（屏幕上只剩空白，
    // 看着像「文件内容没了」）；而光标移动又完全不横向跟随，长行打一个字就看不见了。
    {
        // 自己造一条超长的行：不能指望场景里碰巧有比面板还宽的注释
        const std::string longLine = std::string(e.src.eol()) + "# " + std::string(300, 'x');
        applyText(e, original + longLine, /*save=*/false);
        setView(e, ViewText, true);
        setFocus(e, Focus::Text);
        const Layout L = layoutFor(e);
        ensureContentWidth(e);
        const float maxX = textMaxScrollX(e, L);
        e.text.scrollX = static_cast<int>(maxX) + 9999;
        clampTextScroll(e, L);
        const bool clamped = e.text.scrollX <= static_cast<int>(maxX) + 1;
        // 就用手上这条探针行（纯 ASCII，宽度确定）：别看「谁最长」——
        // 这个场景里原来就有一条比 300 个字还长的中文公式行。
        const int longest = e.src.lineCount();
        const int longestCols = lineCols(e, longest);
        e.text.scrollX = 0;
        setCaret(e, longest, longestCols + 1, false);
        ensureCaretVisible(e, L);
        const bool followed = e.text.scrollX > 0;
        // 光标真的还在面板里（用画出来的那份几何验证，不是再算一遍式子）
        Rect caret;
        const bool haveCaret = caretRect(e, L, caret);
        const bool visible =
            haveCaret && caret.x >= L.text.x && caret.right() <= L.text.right() + 1.0f;
        c.check("横向滚动：上界由内容决定、长行行尾打字时光标跟着走",
                maxX > 0.0f && clamped && followed && visible);
        if (!(maxX > 0.0f && clamped && followed && visible)) {
            // 挂了就把四个数打出来：不然只知道「这一条红了」，不知道是哪一半
            std::printf("    [细节] maxX=%.1f clamped=%d followed=%d visible=%d "
                        "scrollX=%d contentW=%.1f 行=%d 列=%d\n",
                        static_cast<double>(maxX), clamped ? 1 : 0, followed ? 1 : 0,
                        visible ? 1 : 0, e.text.scrollX, static_cast<double>(e.text.contentW),
                        e.text.caretLine, e.text.caretCol);
        }
        e.text.scrollX = 0;
        applyText(e, original, /*save=*/false);  // 探针不留痕
    }

    // ---- 0d. 查找：命中 / 前进 / 绕回 / 大小写 ----
    // 用自己造的一小段文本测（不能假定场景里有某个词：fx01/fx02 这类场景就没有 `ink`）。
    {
        const std::string eol = e.src.eol();
        const std::string probe =
            eol + "# ZqProbe 探针" + eol + "# 第二处 ZqProbe 探针";
        applyText(e, original + probe, /*save=*/false);
        e.find.query = "ZqProbe";
        findRefresh(e);
        const std::size_t hits = e.find.hits.size();
        c.check("查找：子串找得到（两处探针都命中）", hits == 2);

        const bool first = findStep(e, +1, /*fromCaret=*/true);
        const int firstIdx = e.find.current;
        c.check("查找：第一个命中被选中", first && firstIdx >= 0 && e.text.hasSelection());
        const bool second = findStep(e, +1, /*fromCaret=*/false);
        c.check("查找：下一个会往后走", second && e.find.current != firstIdx);
        for (int i = 0; i < static_cast<int>(hits); ++i) findStep(e, +1, false);
        c.check("查找：走到头绕回开头，序号始终合法",
                e.find.current >= 0 && e.find.current < static_cast<int>(hits));

        // 智能大小写：全小写 → 不区分；带一个大写 → 精确
        e.find.query = "zqprobe";
        findRefresh(e);
        const std::size_t loose = e.find.hits.size();
        e.find.query = "ZQPROBE";
        findRefresh(e);
        const std::size_t exact = e.find.hits.size();
        c.check("查找：全小写不区分大小写，带大写就精确", loose == 2 && exact == 0);

        findClose(e);
        applyText(e, original, /*save=*/false);  // 探针不留痕（也没写盘）
    }

    // ---- 0d2. 查找边打字边定位：起点固定，不许每打一个字往下跳一处 ----
    // 以前每敲一个字符都从「上一个命中的末尾」重新往后找 —— 打 `alp` 三个字母就往
    // 下跳了三处，人根本追不上光标在哪儿。
    {
        const std::string eol = e.src.eol();
        const std::string probe = eol + "# ZqAlpha 探针一" + eol + "# 中间隔一行" + eol +
                                  "# ZqAlpha 探针二";
        applyText(e, original + probe, /*save=*/false);
        setCaret(e, 1, 1, false);
        findOpen(e);  // origin = 文首
        e.find.query = "Z";
        findRefresh(e);
        findFollowTyping(e);
        const int afterOne = e.find.current;
        e.find.query = "Zq";
        findRefresh(e);
        findFollowTyping(e);
        const int afterTwo = e.find.current;
        e.find.query = "ZqAlpha";
        findRefresh(e);
        findFollowTyping(e);
        const int afterAll = e.find.current;
        const std::string picked = selectionText(e);
        findClose(e);
        applyText(e, original, /*save=*/false);
        c.check("查找：边打字边定位停在第一处（不会打一个字跳一处）",
                afterOne == 0 && afterTwo == 0 && afterAll == 0 && picked == "ZqAlpha");
    }

    // ---- 0e. 错误位置：解析不过时能拿到行列，点横幅才跳得过去 ----
    {
        const std::string bad = std::string(e.src.eol()) + "text broken at (0, 0) format \"没闭合";
        applyText(e, original + bad, false);
        c.check("解析不过时带上了行列（UI 靠它跳行）", e.errorLine > 0 && e.errorCol > 0);
        const int errLine = e.errorLine;
        jumpToLine(e, errLine, 1);
        c.check("跳到出错那一行：光标真的到了", e.text.caretLine == errLine);
        applyText(e, original, false);
        c.check("还原之后错误位置清空", e.errorLine == 0 && e.parseError.empty());
    }
    // ---- 0e2. 查找栏抢按键的边界：开着但没焦点不许抢 ----
    {
        e.find.open = true;
        e.find.focused = false;
        setFocus(e, Focus::Text);
        const bool hijack = typingGoesToFind(e);
        e.find.focused = true;
        const bool own = typingGoesToFind(e);
        e.find.focused = false;
        setFocus(e, Focus::None);
        const bool noFocus = typingGoesToFind(e);
        findClose(e);
        c.check("查找栏只有拿到焦点才吃键盘（开着不算）", !hijack && own && !noFocus);
    }

    // ---- 0f. 输入法：组合串的定位矩形 ----
    // 组合串自绘在光标处，输入法的候选窗也要摆在那儿 —— 两件事用的是同一份 caretRect()。
    {
        setView(e, ViewText, true);
        setFocus(e, Focus::Text);
        setCaret(e, 5, 3, false);
        ensureCaretVisible(e, layoutFor(e));  // 前面的自查把视图滚到过第 52 行，这里先滚回来
        Rect caret;
        const bool ok = caretRect(e, layoutFor(e), caret);
        const Rect panel = layoutFor(e).text;
        c.check("组合串定位矩形落在文本面板里",
                ok && caret.x >= panel.x && caret.right() <= panel.right() + 1.0f &&
                    caret.y >= panel.y && caret.bottom() <= panel.bottom() + 1.0f);
        // 折叠 / 没焦点时不该给矩形（输入法无处可摆，画出来也会在别人的地盘上）
        e.viewFolded[ViewText] = true;
        Rect folded;
        const bool hidden = caretRect(e, layoutFor(e), folded);
        e.viewFolded[ViewText] = false;
        setFocus(e, Focus::None);
        Rect unfocused;
        const bool noFocus = caretRect(e, layoutFor(e), unfocused);
        c.check("折叠 / 没焦点时不返回光标矩形", !hidden && !noFocus);
    }

    // ---- 0g. 双击选词：含中文的行上也要选得准 ----
    // 光标列是**码点数**，而选词算出来的是**字节偏移**。以前直接把字节偏移当列号，
    // 一行里只要有中文（字节数是码点的三倍），选出来的区间就整个往右甩了。
    // 用自己造的一行测：不能指望场景里正好有「中文 + 英文标识符」的行。
    {
        const std::string eol = e.src.eol();
        applyText(e, original + eol + "# 中文探针 clamp 在中间", /*save=*/false);
        const int line = e.src.lineCount();
        const std::string t = e.src.lineText(line);
        const std::size_t at = t.find("clamp");
        bool ok = (at != std::string::npos);
        if (ok) {
            // 前面确实有中文（那才是出事的位置）
            bool wideBefore = false;
            for (std::size_t k = 0; k < at; ++k) {
                if ((static_cast<unsigned char>(t[k]) & 0x80) != 0) wideBefore = true;
            }
            ok = wideBefore;
        }
        if (!ok) {
            std::printf("  [失败] 自检探针行没造出来（里面没有 clamp）\n");
            c.check("双击选词：中文行里的英文单词也选得准", false);
        } else {
            setFocus(e, Focus::Text);
            setCaret(e, line, colOfByteInLine(t, at + 2), false);  // 落在词中间
            selectWordAtCaret(e);
            const std::string got = selectionText(e);
            const int fromCol = e.text.anchorCol;
            const int toCol = e.text.caretCol;
            c.check("双击选词：中文行里的英文单词也选得准",
                    got == "clamp" && toCol - fromCol == 5);
            e.text.clearSelection();
        }
        applyText(e, original, /*save=*/false);
    }

    // ---- 0h. 方向键：移动光标不该凭空冒出选区 ----
    // `moveCaret` 只动光标那一端；不按 shift 时 anchor 必须一起走。以前漏了这一半，
    // 于是每按一次方向键就多出 1 个字符的选区 ——「好像一直按着 shift」而且选的是
    // 移动的**反面**（往左走框住右边的字）；再按一次先塌陷选区再走一步 = 「一下跳两格」，
    // 接着打的字就把那截选区替换掉了。
    // 用自己造的一行测：不能指望场景里某一行一定够长（fx01 的行都很短）。
    {
        applyText(e, original + e.src.eol() + "# abcdefghijklmnop", /*save=*/false);
        const int line = e.src.lineCount();
        setFocus(e, Focus::Text);
        setCaret(e, line, 5, false);
        moveCaretKey(e, 0, -1, false);
        const bool leftClean = !e.text.hasSelection() && e.text.caretCol == 4;
        moveCaretKey(e, 0, 1, false);
        moveCaretKey(e, 0, 1, false);
        const bool rightClean = !e.text.hasSelection() && e.text.caretCol == 6;
        moveCaretKey(e, 1, 0, false);
        const bool downClean = !e.text.hasSelection();
        moveCaretKey(e, 0, 1, true);  // 带 shift 才该有选区
        const bool shiftSelects = e.text.hasSelection();
        e.text.clearSelection();
        c.check("方向键移动光标不产生选区（按住 Shift 才选）",
                leftClean && rightClean && downClean && shiftSelects);
        applyText(e, original, /*save=*/false);
    }

    // ---- 0i. 复制 / 粘贴：走的是 Ctrl+C / Ctrl+V 同一批函数 ----
    {
        applyText(e, original + e.src.eol() + "# abcdefghijklmnop", /*save=*/false);
        const int line = e.src.lineCount();
        setFocus(e, Focus::Text);
        setCaret(e, line, 3, false);
        setCaret(e, line, 9, true);  // 选中第 3..9 列 = "abcdef"
        const std::string picked = selectionText(e);
        const bool copied = copySelection(e) && !picked.empty();
        setCaret(e, 1, 1, false);
        const std::string before = e.src.text;
        const bool pasted = pasteAtCaret(e);
        const bool same = e.src.text.size() == before.size() + picked.size() &&
                          e.src.text.compare(0, picked.size(), picked) == 0;
        c.check("复制后粘贴：剪贴板内容原样进正文", copied && pasted && picked == "abcdef" && same);
        // 撤销要回到**粘贴之前**（此时正文里还带着探针行），然后再把探针行去掉
        undoEdit(e);
        const bool undone = (e.src.text == before);
        applyText(e, original, /*save=*/false);
        c.check("粘贴可以撤销回原样", undone && e.src.text == original);
    }

    // ---- 0j. 输入法：结果自己插，系统补的那条 WM_CHAR 要认出来丢掉 ----
    {
        e.imeEcho = "你好";
        e.imeEchoAt = 1000;
        const bool drop1 = consumeImeEcho(e, "你", 1050);
        const bool drop2 = consumeImeEcho(e, "好", 1060);
        const bool emptied = e.imeEcho.empty();
        e.imeEcho = "好";
        e.imeEchoAt = 2000;
        const bool keepOther = !consumeImeEcho(e, "a", 2010);  // 对不上：用户真打的字
        e.imeEcho = "好";
        e.imeEchoAt = 3000;
        const bool keepLate = !consumeImeEcho(e, "好", 4000);  // 隔了 1 秒：不是那条兼容消息
        e.imeEcho.clear();
        c.check("输入法：结果自己插，系统补的 WM_CHAR 不会插第二遍",
                drop1 && drop2 && emptied && keepOther && keepLate);
    }

    // ---- 0k. 空槽也要有拖拽提示 ----
    // 空槽的 slot 是 0 宽 0 高（不占位置），提示框要另算 —— 否则把视图拖到空着的
    // 左/右栏时屏幕上毫无反应，看着像「不允许拖到左右」，只能先开个节点窗口借它的位置。
    {
        Editor t;
        initEditor(t, opt, /*headless=*/true);
        t.drawW = 1600;
        t.drawH = 900;
        const Layout L = layoutFor(t);  // 默认只有文本 + 控制台：左右栏都是空的
        bool ok = true;
        for (int d = 0; d < DockCount; ++d) {
            const Rect r = slotHintRect(L, d);
            if (r.w < 8.0f || r.h < 8.0f) ok = false;
            if (r.x < -1.0f || r.right() > static_cast<float>(L.w) + 1.0f) ok = false;
            if (r.y < -1.0f || r.bottom() > static_cast<float>(L.h) + 1.0f) ok = false;
        }
        c.check("拖拽提示：空槽也有落点框、且都在窗口内", ok);
    }

    // ---- 1. 行尾打字：在第 1 行行尾插一行注释，磁盘必须跟着变 ----
    {
        setCaret(e, 1, lineCols(e, 1) + 1, false);
        // 换行要跟文件走：CRLF 的文件里插一个裸 `\n`，文件当场变混合换行
        insertText(e, std::string(e.src.eol()) + "# 编辑器自检：临时插入的一行");
        bool ok = e.parseError.empty();
        ok = ok && e.src.text.find("# 编辑器自检") != std::string::npos;
        ok = ok && diskMatches(e);  // 解析通过 = 已经写进磁盘
        c.check("插入一行注释：解析通过 + 磁盘同步", ok);
        c.check("插入后多一行", e.src.lineCount() == originalLines + 1);
    }
    // ---- 2. Ctrl+Z：文本和磁盘都逐字节回到原样 ----
    {
        const bool undone = undoEdit(e);
        c.check("撤销一次", undone);
        c.check("撤销后文本逐字节还原", e.src.text == original);
        c.check("撤销后磁盘逐字节还原", diskMatches(e));
        c.check("撤销后没有未写入的改动", !e.dirty);
    }

    // ---- 3. 补全：在一行注释末尾打 ` alp`，吃掉候选 `alpha` ----
    // 挑注释行是因为：往任何**代码行**里塞半个词都会立刻解析失败（那正是第 4 步要测的），
    // 而补全这条链子要在「文件仍然合法」的前提下验证。
    {
        int line = 0;
        for (int i = 1; i <= e.src.lineCount(); ++i) {
            const std::string t = e.src.lineText(i);
            const std::size_t first = t.find_first_not_of(" \t");
            if (first != std::string::npos && t[first] == '#') {
                line = i;
                break;
            }
        }
        if (line == 0) {
            std::printf("  [跳过] 这个场景里没有注释行，补全这一项没测\n");
        } else {
            setCaret(e, line, lineCols(e, line) + 1, false);
            insertText(e, " alp");
            compRefresh(e, false);
            bool hasAlpha = false;
            for (const CompItem& it : e.text.items) {
                if (it.text == "alpha") hasAlpha = true;
            }
            c.check("打 `alp` 之后补全里出现 `alpha`", e.text.comp && hasAlpha);
            for (std::size_t i = 0; i < e.text.items.size(); ++i) {
                if (e.text.items[i].text == "alpha") e.text.compSel = static_cast<int>(i);
            }
            const bool accepted = compAccept(e);
            c.check("接受补全：`alp` → `alpha`",
                    accepted && e.src.lineText(line).find("alpha") != std::string::npos);
            c.check("接受补全后磁盘同步", diskMatches(e));
            const bool back = undoEdit(e) && undoEdit(e);
            c.check("两次撤销回到原始文本", back && e.src.text == original && diskMatches(e));
        }
    }

    // ---- 4. 写一半（未闭合的引号）：只留在内存，磁盘一个字都不动 ----
    {
        const int last = e.src.lineCount();
        const std::string bad = std::string(e.src.eol()) + "text bad at (0, 0) format \"没闭合";
        setCaret(e, last, lineCols(e, last) + 1, false);
        insertText(e, bad);
        const bool keptInMemory = !e.parseError.empty() && e.dirty;
        c.check("未闭合的引号：解析失败但不丢改动", keptInMemory);
        c.check("解析失败时磁盘保持上一版（还是原文件）",
                diskEquals(e, original, originalBom) && e.src.text != original);
        const bool undone = undoEdit(e);
        c.check("撤销回到能解析的版本",
                undone && e.parseError.empty() && e.src.text == original);
        c.check("撤销后磁盘和文本一致", diskMatches(e));
    }

    // ---- 4b. 选区：删一段 → 撤销 → 重做，三步都要逐字节对得上 ----
    {
        // 挑一行注释来删：删代码行可能让文件解析不过（那就不会写盘，测的就不是选区的账了）
        int line = 0;
        for (int i = 1; i < e.src.lineCount(); ++i) {
            const std::string t = e.src.lineText(i);
            const std::size_t first = t.find_first_not_of(" \t");
            if (first != std::string::npos && t[first] == '#') {
                line = i;
                break;
            }
        }
        if (line == 0) {
            std::printf("  [跳过] 没有可删的注释行，选区那几项没测\n");
        } else {
            e.text.anchorLine = line;  // 选整行（含行尾换行：选到下一行行首）
            e.text.anchorCol = 1;
            e.text.caretLine = line + 1;
            e.text.caretCol = 1;
            const std::string cut = selectionText(e);
            c.check("选区=两个点：能取出被选的字节", e.text.hasSelection() && !cut.empty());
            const std::size_t sizeBefore = e.src.text.size();
            c.check("删掉选区后写盘、文件确实变短",
                    deleteSelection(e) && !e.text.hasSelection() &&
                        e.src.text.size() == sizeBefore - cut.size() && diskMatches(e));
            c.check("删选区能撤销回原文", undoEdit(e) && e.src.text == original && diskMatches(e));
            c.check("重做 = 把删除再做一遍",
                    redoEdit(e) && e.src.text.size() == sizeBefore - cut.size() && diskMatches(e));
            c.check("再撤销一次回到原文（redo 记录没把栈弄坏）",
                    undoEdit(e) && e.src.text == original && diskMatches(e));
            // 改动之后 redo 应该失效（标准行为）
            const bool hadRedo = !e.redoStack.empty();
            setCaret(e, 1, 1, false);
            insertText(e, "#");
            c.check("新的编辑让「重做」失效", hadRedo && e.redoStack.empty());
            undoEdit(e);
            c.check("这一步撤销回原文", e.src.text == original && diskMatches(e));
        }
    }

    // ---- 4c. 粘贴的换行归一（CRLF 文件里粘 LF 不能把文件变成混合换行）----
    {
        const std::string raw = "a\r\nb\nc\rd\x01";
        const std::string unix = normalizePastedText(raw, "\n");
        const std::string win = normalizePastedText(raw, "\r\n");
        c.check("粘贴文本：CRLF/CR/LF 统一成一种，控制字符丢掉",
                unix == "a\nb\nc\nd" && win == "a\r\nb\r\nc\r\nd");
    }

    // ---- 5. 换行风格：回车要用**文件原本**那种换行 ----
    // 往 CRLF 的文件里插 LF，文件就永久变成混合换行，`改回后逐字节相同` 这条验收也就废了。
    {
        const bool crlfBefore = e.src.crlf;
        setCaret(e, 1, lineCols(e, 1) + 1, false);
        insertNewline(e);
        bool ok = (e.src.crlf == crlfBefore);
        if (crlfBefore) {
            ok = ok && e.src.text.find("\r\n") != std::string::npos;
        } else {
            ok = ok && e.src.text.find('\r') == std::string::npos;
        }
        c.check("回车沿用文件原本的换行", ok);
        c.check("回车后能撤销回原文本", undoEdit(e) && e.src.text == original && diskMatches(e));
    }

    // ---- 5b. 改带缓动的关键帧值：只换值那一段，缓动还在；改回去逐字节还原 ----
    // 踩过的坑：值区间曾经一直扫到分号，`@2 1 easeInOut;` 改值变成 `@2 0.8;` ——
    // 缓动没了、曲线静默变了，而这一步解析和链接都过（`@2 0.8;` 是合法 v1）。
    // 这里拿真文件来回改一次，两条都要成立：缓动没丢、回来逐字节相同。
    {
        const ed::NodeDecl* node = nullptr;
        const ed::PropDecl* prop = nullptr;
        std::size_t keyIndex = 0;
        for (const NodeRef& ref : e.flat) {
            for (const ed::PropDecl& p : ref.node->props) {
                bool hit = false;
                for (std::size_t k = 0; k < p.track.keys.size(); ++k) {
                    if (p.track.keys[k].ease != ed::Ease::Linear &&
                        p.track.keys[k].value.kind == ed::ValueKind::Number) {
                        node = ref.node;
                        prop = &p;
                        keyIndex = k;
                        hit = true;
                        break;
                    }
                }
                if (hit) break;
            }
            if (node != nullptr) break;
        }
        if (node == nullptr || prop == nullptr) {
            // 自检要一个「写了缓动的数字键」；场景里没有就是没法验，直接判失败
            c.check("改带缓动的关键帧值：缓动还在", false);
            c.check("改回后文件逐字节还原", false);
        } else {
            const ed::Keyframe& key = prop->track.keys[keyIndex];
            const ed::Ease easeBefore = key.ease;
            const double oldValue = key.value.number.value;
            // 原来的值文本：按「值区间」从源码里切出来（endCol 是闭区间，多取一个码点当右边界）
            const std::size_t beginByte = e.src.byteAt(key.value.line, key.value.col);
            const std::size_t endByte = e.src.byteAt(key.value.line, key.value.endCol + 1);
            const std::string oldText =
                endByte > beginByte ? e.src.text.substr(beginByte, endByte - beginByte) : "0";
            const std::string target =
                node->name + "." + prop->key + "@" + std::to_string(keyIndex);
            const std::string newText = formatTime(oldValue + 0.5);

            // ① 窗口里那条路：视图模型的 (line, col, endCol) 直接喂给 applySpanText
            //    （双击改值就是这条）。它圈住的必须**只有值**：既不许带缓动，也不许多一格。
            SourceText tmp = e.src;
            std::string guiBefore;
            std::string guiError;
            bool guiOk = applySpanText(tmp, key.value.line, key.value.col, key.value.endCol, newText,
                                       guiBefore, guiError);
            if (guiOk && guiBefore != oldText) {
                std::printf("    （改值框圈的是 `%s`，不是 `%s`）\n", guiBefore.c_str(),
                            oldText.c_str());
                guiOk = false;
            }
            if (guiOk) {
                v1::Scene tmpScene;
                ed::SceneDecl tmpDecl;
                std::string why;
                int line = 0;
                int col = 0;
                if (!parseForEditor(tmp.text, e.path, tmpScene, tmpDecl, why, line, col)) {
                    guiOk = false;
                } else {
                    std::vector<NodeRef> tmpFlat;
                    flattenNodes(tmpDecl.children, 0, tmpFlat);
                    bool found = false;
                    for (const NodeRef& ref : tmpFlat) {
                        if (ref.node->name != node->name) continue;
                        for (const ed::PropDecl& p : ref.node->props) {
                            if (p.key != prop->key || keyIndex >= p.track.keys.size()) continue;
                            found = p.track.keys[keyIndex].ease == easeBefore;
                        }
                    }
                    guiOk = found;
                }
            }
            c.check("改值框只圈住值（不带缓动、不多一格）", guiOk);

            // ② 命令行那条路：真写盘，再读回来查缓动还在、值变了
            std::string why;
            bool keptEase = false;
            if (v1::setValueInFile(e.path, target, newText, why)) {
                SourceText disk;
                std::string ioError;
                v1::Scene reloaded;
                ed::SceneDecl decl;
                int line = 0;
                int col = 0;
                if (readAllText(e.path, disk, ioError) &&
                    parseForEditor(disk.text, e.path, reloaded, decl, why, line, col)) {
                    std::vector<NodeRef> flatReloaded;
                    flattenNodes(decl.children, 0, flatReloaded);
                    for (const NodeRef& ref : flatReloaded) {
                        if (ref.node->name != node->name) continue;
                        for (const ed::PropDecl& p : ref.node->props) {
                            if (p.key != prop->key || keyIndex >= p.track.keys.size()) continue;
                            const ed::Keyframe& after = p.track.keys[keyIndex];
                            keptEase = after.ease == easeBefore &&
                                       after.value.kind == ed::ValueKind::Number &&
                                       std::fabs(after.value.number.value - (oldValue + 0.5)) < 1e-9;
                        }
                    }
                }
                // 改回原值，要求磁盘逐字节回到 `original`
                std::string backError;
                if (keptEase) v1::setValueInFile(e.path, target, oldText, backError);
            }
            c.check("改带缓动的关键帧值：缓动还在", keptEase);
            c.check("改回后文件逐字节还原", keptEase && diskEquals(e, original, originalBom));
        }
    }

    // ---- 6. 外部改动保护：打开之后别人改过磁盘，自动写盘必须**拒绝** ----
    // 打字即写盘，所以这是唯一会「悄悄吃掉别人改动」的地方，必须挡。
    {
        SourceText alien;
        alien.text = original + std::string(e.src.eol()) + "# 外部改动（自检模拟）";
        alien.bom = originalBom;
        alien.rebuild();
        std::string ioError;
        const bool wrote = writeAllText(e.path, alien, ioError);
        e.loadError.clear();
        setCaret(e, 1, 1, false);
        insertText(e, "#");
        const bool blocked = wrote && !e.loadError.empty() &&
                             diskEquals(e, alien.text, originalBom);
        c.check("磁盘被外部改过时，打字不覆盖它", blocked);
        // 用户明确 :save 才覆盖
        const bool forcedSave = saveText(e, /*force=*/true, ioError);
        if (forcedSave) {
            e.savedText = e.src.text;
            e.dirty = false;
        }
        c.check(":save 能强制覆盖（用户明确要求）",
                forcedSave && diskEquals(e, e.src.text, originalBom));
        c.check("强制覆盖后撤销回原文本", undoEdit(e) && e.src.text == original);
    }

    // ---- 7. 结尾：把文件恢复成最开始的字节（含 BOM）----
    {
        bool restored = true;
        if (e.src.text != original || e.src.bom != originalBom) {
            SourceText back;
            back.text = original;
            back.bom = originalBom;
            back.rebuild();
            std::string ioError;
            restored = writeAllText(e.path, back, ioError);
        }
        c.check("文件恢复成原样", restored && diskEquals(e, original, originalBom));
    }

    std::printf("自检：%d 项通过，%d 项失败\n", c.pass, c.fail);
    std::fflush(stdout);
    if (c.fail > 0) {
        error = "编辑器自检有 " + countText(c.fail) + " 项失败";
        return false;
    }
    return true;
}

}  // namespace

void initEditor(Editor& e, const EditorOptions& opt, bool headless) {
    e.path = opt.sceneFile;
    e.isX = endsWithNoCase(e.path, ".xmfscene");
    e.fps = opt.fps > 0.0 ? opt.fps : 60.0;
    for (const Theme& t : allThemes()) e.themes.push_back(&t);
    e.themeIndex = 0;
    if (const Theme* t = findTheme(opt.theme)) {
        for (std::size_t i = 0; i < e.themes.size(); ++i) {
            if (e.themes[i] == t) e.themeIndex = static_cast<int>(i);
        }
    }
    e.drawW = opt.width;
    e.drawH = opt.height;

    // 视图：默认只有「文本 + 控制台」—— 打开就是文本编辑器，别的按需打开
    e.view[ViewText] = true;
    e.view[ViewPreview] = false;
    e.view[ViewTree] = false;
    e.view[ViewInspector] = false;
    e.view[ViewConsole] = true;
    applyViewList(e, opt.views);

    // 缩放 / 自由布局：
    //   截图（headless）= 全默认（同一份东西在谁的机器上都一样，--editor-zoom 可覆盖）
    //   开窗 = 先读存档（缩放 + 停靠 + 四条尺寸），没有存档就用 DPI 当缩放
    if (opt.zoom > 0.0f) {
        e.uiScale = std::clamp(opt.zoom, 0.6f, 3.5f);
        if (!headless) {
            bool hasZoom = loadSettings(e);  // 布局照读，缩放用命令行给的
            (void)hasZoom;
            e.uiScale = std::clamp(opt.zoom, 0.6f, 3.5f);
        }
    } else if (headless) {
        e.uiScale = 1.0f;
    } else {
        e.uiScale = loadSettings(e) ? e.uiScale : detectUiScale();
    }
    e.focus = Focus::Text;
}

int runEditorImpl(const EditorOptions& opt) {
    ::SetProcessDPIAware();

    Editor e;
    initEditor(e, opt, /*headless=*/false);

    std::string error;
    if (!e.renderer.init(error)) {
        std::printf("错误：%s\n", error.c_str());
        return 1;
    }
    const bool readOk = loadScene(e);
    refreshTitle(e);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof wc;
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;  // 双击改值要 CS_DBLCLKS
    wc.lpfnWndProc = &wndProc;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"MorphFrameEditorWindow";
    if (::RegisterClassExW(&wc) == 0 && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        std::printf("错误：注册窗口类失败（Win32 %lu）\n",
                    static_cast<unsigned long>(::GetLastError()));
        return 1;
    }

    RECT rc = {0, 0, opt.width, opt.height};
    ::AdjustWindowRectEx(&rc, WS_OVERLAPPEDWINDOW, FALSE, 0);
    HWND hwnd = ::CreateWindowExW(0, wc.lpszClassName, e.title.c_str(), WS_OVERLAPPEDWINDOW,
                                  CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left,
                                  rc.bottom - rc.top, nullptr, nullptr, wc.hInstance, &e);
    if (hwnd == nullptr) {
        std::printf("错误：建窗口失败（Win32 %lu）\n",
                    static_cast<unsigned long>(::GetLastError()));
        return 1;
    }

    ::DragAcceptFiles(hwnd, TRUE);
    ::SetTimer(hwnd, kTimerId, kTimerMs, nullptr);
    ::ShowWindow(hwnd, SW_SHOW);
    ::UpdateWindow(hwnd);
    conPrint(e, "打开 " + e.path);
    if (!readOk) conPrint(e, e.loadError);
    else if (!e.parseError.empty()) conPrint(e, "解析不过（磁盘上的文件就是坏的）：" + e.parseError);
    conPrint(e, "敲 : 开头的命令，:help 看全部；Ctrl+P 聚焦命令栏");
    std::printf("编辑器：%s（节点 %d，%lld 帧，主题 %s，缩放 %.2f）\n", e.path.c_str(),
                static_cast<int>(e.flat.size()), e.totalFrames - 1, themeOf(e).name.c_str(),
                static_cast<double>(e.uiScale));
    std::fflush(stdout);

    MSG msg = {};
    while (::GetMessageW(&msg, nullptr, 0, 0) > 0) {
        ::TranslateMessage(&msg);
        ::DispatchMessageW(&msg);
    }

    e.renderer.destroyWindowTarget();
    ::UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return static_cast<int>(msg.wParam);
}

// ===========================================================================
// 无头：把界面离屏渲成一张图
// ===========================================================================

bool renderEditorShotImpl(const EditorOptions& opt, long long frame, const std::wstring& outPath,
                          std::string& error) {    Editor e;
    initEditor(e, opt, /*headless=*/true);
    e.readOnly = true;  // 截图只画不写：截一张图不该改动被截的文件
    if (!e.renderer.init(error)) return false;
    // 读不进来才算失败；解析不过也要能截图（验证错误态长什么样）
    if (!loadScene(e)) {
        error = e.loadError;
        return false;
    }
    setFrame(e, frame);
    e.drawW = opt.width;
    e.drawH = opt.height;
    e.tab = std::clamp(opt.tab, 0, 2);
    if (e.tab != 0 && opt.openValue.empty()) setView(e, ViewInspector, true);

    if (!opt.caret.empty()) {
        const std::size_t colon = opt.caret.find(':');
        if (colon != std::string::npos) {
            e.text.caretLine = std::atoi(opt.caret.substr(0, colon).c_str());
            e.text.caretCol = std::atoi(opt.caret.c_str() + colon + 1);
            e.text.caretLine = std::clamp(e.text.caretLine, 1, std::max(1, e.src.lineCount()));
            e.text.caretCol =
                std::clamp(e.text.caretCol, 1, std::max(1, lineCols(e, e.text.caretLine) + 1));
            e.text.anchorLine = e.text.caretLine;
            e.text.anchorCol = e.text.caretCol;
        }
    }
    // 选区：`<行>:<列>-<行>:<列>`（锚点在前、光标在后；反过来也行）
    if (!opt.selection.empty()) {
        const std::size_t dash = opt.selection.find('-');
        if (dash != std::string::npos) {
            const std::string a0 = opt.selection.substr(0, dash);
            const std::string a1 = opt.selection.substr(dash + 1);
            const std::size_t c0 = a0.find(':');
            const std::size_t c1 = a1.find(':');
            if (c0 != std::string::npos && c1 != std::string::npos) {
                e.text.anchorLine = std::atoi(a0.substr(0, c0).c_str());
                e.text.anchorCol = std::atoi(a0.c_str() + c0 + 1);
                e.text.caretLine = std::atoi(a1.substr(0, c1).c_str());
                e.text.caretCol = std::atoi(a1.c_str() + c1 + 1);
                for (int pass = 0; pass < 2; ++pass) {
                    int& line = (pass == 0) ? e.text.anchorLine : e.text.caretLine;
                    int& col = (pass == 0) ? e.text.anchorCol : e.text.caretCol;
                    line = std::clamp(line, 1, std::max(1, e.src.lineCount()));
                    col = std::clamp(col, 1, std::max(1, lineCols(e, line) + 1));
                }
            }
        }
    }
    if (!opt.openValue.empty()) {
        // 无头截图用：把改值框直接摆出来（窗口里是双击打开的）。
        // 改值框是画在数据面板上的，面板关着就得先开 —— 不然摆出来也在屏幕外。
        setView(e, ViewInspector, true);
        e.tab = 0;
        if (!e.flat.empty()) e.selected = 0;
        ValueTarget t;
        if (findValueTarget(e, opt.openValue, t)) beginValueEdit(e, t, 260);
    }
    // 补全浮层：把前缀打进文本再刷新，验证的是和打字时同一个函数
    if (!opt.complete.empty()) {
        insertText(e, opt.complete);
        compRefresh(e, true);
    }
    // 输入法组合串：直接把状态摆出来（截图模式不经过真输入法）
    if (!opt.ime.empty()) {
        e.imeActive = true;
        e.imeText = opt.ime;
        setFocus(e, Focus::Text);
    }
    if (!opt.command.empty()) {
        // 允许 `;` 串起来：截图验收常常要「关掉一个视图 + 再排序」两三条才到位
        std::size_t from = 0;
        for (;;) {
            const std::size_t semi = opt.command.find(';', from);
            const std::string one = trim(opt.command.substr(
                from, semi == std::string::npos ? std::string::npos : semi - from));
            if (!one.empty()) runCommand(e, one);
            if (semi == std::string::npos) break;
            from = semi + 1;
        }
        // 命令里可能开了视图 / 改了缩放：布局在下一帧自己重算
    }

    ensureTokens(e);
    ensureCaretVisible(e, layoutFor(e));
    // 无头版本没有 timer：热条一次算完（正常开窗是每个心跳算一个点，避免卡一下）
    while (stepHeat(e)) {
    }
    const Layout L = layoutFor(e);
    DrawList sceneList;
    DrawList ui;
    renderSceneInto(e, sceneList, L);
    buildUi(e, ui);

    // 场景 + 界面拼成一帧：两边都在设备像素空间，直接接上就行
    DrawList all;
    all.append(sceneList);
    all.append(ui);

    PixelBuffer buffer;
    if (!e.renderer.render(all, opt.width, opt.height, themeOf(e).bg, buffer, error, false)) {
        return false;
    }
    return writePng(outPath, buffer, error);
}

// 自检的对外实现（真正的测试体在上面那个匿名 namespace 里，免得污染 mf::ed 的接口）
bool runEditorSelfTestImpl(const EditorOptions& opt, std::string& error) {
    return selfTest(opt, error);
}

}  // namespace ed

// ===========================================================================
// 对外的入口（editor.hpp 声明的就是这几个）
// ===========================================================================
// 实现全在 mf::ed 里：public 头只暴露「开窗 / 截屏 / 自检 / 两条文本手术」，
// 调用方（cli / commands）不需要知道编辑器的状态长什么样。

int runEditor(const EditorOptions& opt) { return ed::runEditorImpl(opt); }

bool renderEditorShot(const EditorOptions& opt, long long frame, const std::wstring& outPath,
                      std::string& error) {
    return ed::renderEditorShotImpl(opt, frame, outPath, error);
}

bool runEditorSelfTest(const EditorOptions& opt, std::string& error) {
    return ed::runEditorSelfTestImpl(opt, error);
}

bool moveKeyframeInFile(const std::string& path, const std::string& nodeAndProp, int keyIndex,
                        double newTime, std::string& error) {
    if (endsWithNoCase(path, ".xmfscene"))
        return x::moveKeyframeInFile(path, nodeAndProp, keyIndex, newTime, error);
    return v1::moveKeyframeInFile(path, nodeAndProp, keyIndex, newTime, error);
}

bool setValueInFile(const std::string& path, const std::string& target, const std::string& text,
                    std::string& error) {
    if (endsWithNoCase(path, ".xmfscene")) return x::setValueInFile(path, target, text, error);
    return v1::setValueInFile(path, target, text, error);
}

}  // namespace mf
