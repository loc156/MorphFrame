// ===========================================================================
// player.cpp —— 预览窗口：看片子用，不是运行时
// ===========================================================================
//
// 每帧的路径和导出完全一样：
//
//   v1::evaluateFrame(场景, t) → DrawList ──┐
//   控制条自己也是一张 DrawList ────────────┼→ Renderer::drawWindow()
//                                           └→ 同一个 paint()
//
// 所以窗口里看到的和 `-o x.png` 导出的那一帧是同一套绘制指令，不会「预览一个样、
// 导出另一个样」。
//
// 前端只有一条：`.mfscene` 走 v1（解析 → 链接 → 准备 → 求值）。
//
// 播放头是**播放器的状态**，场景本身仍然只是「帧号 → 图」：
//   · 播放 = 按真实时间推进帧号（这里用 GetTickCount64，只影响「下一帧是几」）
//   · 拖进度条 = 直接改帧号再求值，不需要播到那儿
//   · 打断播放、跳帧、倒着拖，都不会让画面进入别的状态
// ===========================================================================

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>

#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>

#include "player.hpp"
#include "render/dc_canvas.hpp"
#include "render/draw_list.hpp"
#include "render/renderer_d2d.hpp"
#include "scene/v1/v1_dump.hpp"
#include "scene/v1/v1_link.hpp"
#include "scene/v1/v1_parser.hpp"
#include "scene/v1/v1_scene.hpp"
#include "scene/x/x_desugar.hpp"
#include "scene/x/x_parser.hpp"
#include "scene/x/x_use.hpp"
#include "text_util.hpp"
#include "theme.hpp"

namespace mf {
namespace {

constexpr int kBarH = 68;         // 底部控制条高度（像素）
constexpr int kMargin = 24;       // 控制条左右留白
constexpr UINT_PTR kTimerId = 1;  // ~8ms 的心跳，只用来推进播放头
constexpr UINT kTimerMs = 8;

struct Player {
    Renderer renderer;

    // 场景：v1 语法树 + 折好的帧表（§6 的键在加载时折成常量）。
    // 注意：`v1Prepared.scene` 指向 `v1Scene` 的地址，所以**必须**是成员、不能是局部变量搬进来，
    // 否则指针悬空。
    v1::Scene v1Scene;
    v1::PreparedScene v1Prepared;
    // blur 场景要走设备上下文出图再贴到窗口上（账单第 ③ 条）。设备与目标按尺寸复用。
    DcCanvas dcCanvas;
    std::string v1Source;  // 诊断要带源窗口
    std::string path;  // UTF-8
    std::wstring title;

    std::vector<const Theme*> themes;
    int themeIndex = 0;

    double fps = 60.0;
    long long totalFrames = 1;
    long long frame = 0;
    // 播放头是**秒**（浮点），帧号由它派生：frame = floor(playhead * fps)。
    // 别把帧号当累积量 —— 8ms 的心跳加 8ms 再取整，会把小数部分丢掉，播放就变成慢放。
    double playhead = 0.0;

    bool playing = false;
    bool dragging = false;
    unsigned long long lastTickMs = 0;

    std::string loadError;   // 解析失败（R 重试）
    std::string evalError;   // 求值失败（某一帧炸了）
    std::string gfxError;    // 渲染目标错误（一般下一帧自愈）
    bool painted = false;    // 首帧画成功就打印一行日志
    int drawW = 1;
    int drawH = 1;
};

const Theme& themeOf(const Player& p) {
    if (p.themes.empty()) return defaultTheme();
    const int i = std::clamp(p.themeIndex, 0, static_cast<int>(p.themes.size()) - 1);
    return *p.themes[static_cast<std::size_t>(i)];
}

// 颜色角色 / 字体角色的值是**宿主契约**（§A1 / §B4·5），这里把主题映射过去。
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

class PlayerV1Metrics final : public v1::TextMetrics {
public:
    explicit PlayerV1Metrics(Renderer& renderer) : renderer_(&renderer) {}
    float width(std::string_view utf8, float sizePx, std::string_view family) override {
        return renderer_->measureText(utf8, sizePx, false, family);
    }

private:
    Renderer* renderer_ = nullptr;
};

std::wstring fileNameOf(const std::string& path) {
    const std::size_t cut = path.find_last_of("\\/");
    return toWide(cut == std::string::npos ? path : path.substr(cut + 1));
}

void refreshTitle(Player& p) {
    wchar_t buf[512];
    std::swprintf(buf, sizeof buf / sizeof buf[0], L"MorphFrame — %s — %s (%d/%d)",
                  fileNameOf(p.path).c_str(), toWide(themeOf(p).name).c_str(),
                  p.themeIndex + 1, static_cast<int>(p.themes.size()));
    p.title = buf;
}

// 读场景。失败**不清空**当前场景：敲错一个字符不该让画面变黑，
// 错误显示在画面里，改完按 R 再读一次。
bool loadScene(Player& p) {
    std::string error;

    // 解析 → 链接 → 准备（折帧表）。任一失败都把中文诊断塞进 loadError，
    // 画面里显示它、按 R 重试。
    if (!v1::loadSceneSource(p.path, p.v1Source, error)) {
        p.loadError = error;
        return false;
    }
    // 先解析/链接到**临时**对象，成功才搬进来：读失败时画面要保持上一版能跑的。
    v1::Scene parsed;
    x::SourceBook book;  // use 库文件的行号区间（诊断改写要用）
    if (endsWithNoCase(p.path, ".xmfscene")) {
        x::Scene xparsed;
        v1::ParseError perr;
        if (!x::parseX(p.v1Source, xparsed, perr)) {
            p.loadError = v1::formatDiagnostic(p.path, p.v1Source, perr.line, perr.col,
                                               perr.message);
            return false;
        }
        std::vector<x::Diag> useDiags;
        if (!x::loadUses(p.path, xparsed, book, useDiags)) {
            const x::Diag& first = useDiags.front();
            p.loadError = v1::formatDiagnostic(p.path, p.v1Source, first.line, first.col,
                                               "use：" + first.message);
            return false;
        }
        x::Result desugared;
        if (!x::desugar(xparsed, desugared)) {
            book.rewriteAll(desugared.diags);
            const x::Diag* first = desugared.diags.empty() ? nullptr : &desugared.diags.front();
            p.loadError = first == nullptr
                              ? std::string("x 脱糖失败")
                              : v1::formatDiagnostic(p.path, p.v1Source, first->line,
                                                     first->col, first->message);
            return false;
        }
        parsed = std::move(desugared.scene);
    } else {
        v1::ParseError perr;
        if (!v1::parseScene(p.v1Source, parsed, perr)) {
            p.loadError =
                v1::formatDiagnostic(p.path, p.v1Source, perr.line, perr.col, perr.message);
            return false;
        }
    }
    v1::LinkResult link;
    if (!v1::linkScene(parsed, link)) {
        book.rewriteAll(link.diags);  // 库里的错误报在 use 行、消息里写真实位置
        p.loadError = v1::formatLinkReport(link, p.path, &p.v1Source);
        return false;
    }
    // 搬进来之后 prepared 才指向它的新家（PreparedScene 里的指针必须是成员的地址）
    p.v1Scene = std::move(parsed);
    v1::EvalReport rep;
    v1::prepareScene(p.v1Scene, p.v1Prepared, rep);
    p.totalFrames = static_cast<long long>(std::llround(p.v1Prepared.duration * p.fps));
    if (p.totalFrames < 1) p.totalFrames = 1;
    if (p.frame >= p.totalFrames) p.frame = p.totalFrames - 1;
    p.loadError.clear();
    p.evalError.clear();
    std::printf("播放器：已读 %s（%d 节点，%.2fs）\n", p.path.c_str(), p.v1Scene.countNodes(),
                p.v1Prepared.duration);
    std::fflush(stdout);
    return true;
}

bool evaluateFrame(Player& p, DrawList& out, int widthPx, int heightPx) {
    // v1 的画布在场景里（§4 的 global.canvas），求值不看窗口尺寸 —— 画面由 draw_list 的
    // 相机按 canvas 铺满。这两个参数留着是为了和编辑器 / 导出的求值函数同一个形状。
    (void)widthPx;
    (void)heightPx;
    PlayerV1Metrics metrics(p.renderer);
    v1::EvalReport rep;
    const double t = static_cast<double>(p.frame) / p.fps;
    const bool ok = v1::evaluateFrame(p.v1Prepared, v1HostOf(themeOf(p)), &metrics, t, p.frame,
                                      p.fps, out, rep);
    if (!ok) {
        // 致命错误：只显示第一条（不然画面里写不下）
        p.evalError = rep.issues.empty() ? std::string("v1 求值失败") : rep.issues.front().message;
        return false;
    }
    p.evalError.clear();
    return true;
}

void setFrame(Player& p, long long frame) {
    p.frame = std::clamp<long long>(frame, 0, p.totalFrames - 1);
    p.playhead = static_cast<double>(p.frame) / p.fps;  // 播放头跟着走，否则一播放会跳回去
}

void seekFromX(Player& p, int x, int clientW) {
    const float x0 = static_cast<float>(kMargin);
    const float x1 = static_cast<float>(clientW - kMargin);
    if (x1 <= x0) return;
    float ratio = (static_cast<float>(x) - x0) / (x1 - x0);
    ratio = std::clamp(ratio, 0.0f, 1.0f);
    setFrame(p, static_cast<long long>(std::llround(ratio * static_cast<double>(p.totalFrames - 1))));
}

// 控制条：和场景内容一样，也是一张 DrawList（像素坐标，不套相机）。
void buildHud(const Player& p, DrawList& hud, int w, int sceneH) {
    const Theme& th = themeOf(p);
    const float top = static_cast<float>(sceneH);
    const float barW = static_cast<float>(w);

    hud.rect({0.0f, top, barW, static_cast<float>(kBarH)}, th.surface);
    hud.line({0.0f, top + 0.5f}, {barW, top + 0.5f}, 1.0f, th.inkDim.fade(0.35f));

    // 进度条
    const float x0 = static_cast<float>(kMargin);
    const float x1 = static_cast<float>(w - kMargin);
    const float trackY = top + 20.0f;
    const double ratio =
        p.totalFrames > 1 ? static_cast<double>(p.frame) / static_cast<double>(p.totalFrames - 1)
                          : 0.0;
    const float travel = (x1 - x0) * static_cast<float>(ratio);
    hud.roundRect({x0, trackY, x1 - x0, 6.0f}, 3.0f, th.inkDim.fade(0.22f));
    if (travel > 1.0f) hud.roundRect({x0, trackY, travel, 6.0f}, 3.0f, th.accent);
    hud.ellipse({x0 + travel - 7.0f, trackY - 4.0f, 14.0f, 14.0f}, th.accent);

    // 状态行
    char line1[256];
    std::snprintf(line1, sizeof line1, "%s  frame %04lld / %04lld   t %.3fs   %s   %.0f fps",
                  p.playing ? "▶" : "❚❚", p.frame, p.totalFrames - 1,
                  static_cast<double>(p.frame) / p.fps, th.name.c_str(), p.fps);
    hud.text({x0, top + 36.0f, x1 - x0, 24.0f}, line1, 16.0f, th.inkDim, 0, 0, th.fontMono);

    hud.text({x0, top + 36.0f, x1 - x0, 24.0f},
             "[空格] 播放  [← →] 逐帧  [T] 主题  [R] 重读  [Esc] 退出", 16.0f, th.inkDim, 2, 0,
             th.fontBody);

    // 含 blur 的场景在预览里走设备上下文（见 WM_PAINT），所以不再需要"预览不生效"的提示。
    if (p.v1Prepared.usesBlur) {
        const float pillW = 210.0f;
        const float pillX = barW - pillW - kMargin;
        hud.roundRect({pillX, top - 44.0f, pillW, 32.0f}, 8.0f, th.surface.fade(0.94f));
        hud.text({pillX, top - 39.0f, pillW, 24.0f}, "含 blur · 设备上下文出图", 14.0f, th.accent, 2,
                 0, th.fontBody);
    }

    // 错误面板：盖在画面上，带换行（D2D 的 DrawText 会在盒子里折行）
    std::string error = p.loadError;
    if (error.empty()) error = p.evalError;
    if (error.empty()) error = p.gfxError;
    if (!error.empty()) {
        const float boxW = std::min(barW - 2.0f * kMargin, 1100.0f);
        const float boxX = (barW - boxW) * 0.5f;
        hud.roundRect({boxX, 24.0f, boxW, 170.0f}, 10.0f, th.surface.fade(0.97f));
        hud.rectOutline({boxX, 24.0f, boxW, 170.0f}, 1.0f, th.accent.fade(0.7f));
        hud.text({boxX + 20.0f, 40.0f, boxW - 40.0f, 108.0f}, error, 17.0f, th.ink, 0, 0,
                 th.fontMono);
        hud.text({boxX + 20.0f, 156.0f, boxW - 40.0f, 24.0f}, "改好文件后按 R 重读", 15.0f,
                 th.inkDim, 0, 0, th.fontBody);
    }
}

void repaint(HWND hwnd) { ::InvalidateRect(hwnd, nullptr, FALSE); }

Player* playerOf(HWND hwnd) {
    return reinterpret_cast<Player*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
}

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    Player* p = playerOf(hwnd);

    switch (msg) {
        case WM_CREATE: {
            const CREATESTRUCTW* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
            p = static_cast<Player*>(cs->lpCreateParams);
            ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(p));
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;  // 全屏自绘，别让系统先刷一遍（会闪）
        case WM_SIZE: {
            if (p == nullptr) return 0;
            const int w = std::max(1, static_cast<int>(LOWORD(lp)));
            const int h = std::max(1, static_cast<int>(HIWORD(lp)));
            p->drawW = w;
            p->drawH = h;
            if (p->renderer.hasWindowTarget()) {
                std::string error;
                if (!p->renderer.resizeWindowTarget(w, h, error)) p->gfxError = error;
            }
            return 0;
        }
        case WM_TIMER: {
            if (p == nullptr) return 0;
            const unsigned long long now = ::GetTickCount64();
            if (p->playing) {
                double dt = static_cast<double>(now - p->lastTickMs) / 1000.0;
                dt = std::clamp(dt, 0.0, 0.1);  // 卡顿/休眠回来时别一次跳半个片子
                p->playhead += dt;
                const double duration = static_cast<double>(p->totalFrames) / p->fps;
                if (duration > 0.0 && p->playhead >= duration) {
                    p->playhead = std::fmod(p->playhead, duration);  // 循环播放
                }
                const long long next =
                    static_cast<long long>(std::floor(p->playhead * p->fps));
                p->frame = std::clamp<long long>(next, 0, p->totalFrames - 1);
                repaint(hwnd);
            }
            p->lastTickMs = now;
            return 0;
        }
        case WM_PAINT: {
            if (p == nullptr) return 0;
            PAINTSTRUCT ps;
            ::BeginPaint(hwnd, &ps);

            RECT rc = {};
            ::GetClientRect(hwnd, &rc);
            const int w = std::max(1, static_cast<int>(rc.right));
            const int h = std::max(1, static_cast<int>(rc.bottom));
            const int sceneH = std::max(1, h - kBarH);

            if (!p->renderer.hasWindowTarget()) {
                std::string error;
                if (!p->renderer.createWindowTarget(hwnd, w, h, error)) {
                    p->gfxError = error;
                    ::EndPaint(hwnd, &ps);
                    return 0;
                }
                p->gfxError.clear();
            }

            DrawList sceneList;
            DrawList hud;
            evaluateFrame(*p, sceneList, w, sceneH);  // 失败时 sceneList 是空的/上一帧的
            // 窗口和 canvas 一般不是一个尺寸（默认 1600x900 看 1920x1080）：等比缩放居中，
            // 不能按 1:1 画 —— 那样只是把右下角裁掉，预览和出图对不上。
            sceneList.applyCamera(
                cameraForCanvas(p->v1Prepared.canvasW, p->v1Prepared.canvasH, w, sceneH));
            buildHud(*p, hud, w, sceneH);

            std::string error;
            bool painted = false;
            if (p->v1Prepared.usesBlur) {
                // 预览里的 blur：设备上下文离屏渲染 → 整张贴到窗口上。
                // 代价是每帧一次 CPU 往返（D1 实测 2–8ms），换来预览和出图一模一样。
                PixelBuffer frame;
                if (p->dcCanvas.render(p->renderer, sceneList, w, sceneH, themeOf(*p).bg, frame,
                                       error, false)) {
                    painted = p->renderer.drawWindowPixels(frame, &hud, themeOf(*p).bg, error);
                }
            } else {
                painted = p->renderer.drawWindow(sceneList, &hud, themeOf(*p).bg, error);
            }
            if (!painted) {
                if (!error.empty()) p->gfxError = error;
            } else {
                p->gfxError.clear();
                if (!p->painted) {
                    p->painted = true;
                    // 一行日志：窗口是不是真的画出来了（无头验证 / 排查黑窗时有用）
                    std::printf("播放器：首帧已绘制 %dx%d（场景区 %d 高，控制条 %d）\n", w, h,
                                sceneH, kBarH);
                    std::fflush(stdout);
                }
            }

            ::EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_KEYDOWN: {
            if (p == nullptr) return 0;
            const bool shift = (::GetKeyState(VK_SHIFT) & 0x8000) != 0;
            const long long step = shift ? 10 : 1;
            switch (wp) {
                case VK_SPACE:
                    p->playing = !p->playing;
                    p->lastTickMs = ::GetTickCount64();
                    break;
                case VK_LEFT:
                    p->playing = false;
                    setFrame(*p, p->frame - step);
                    break;
                case VK_RIGHT:
                    p->playing = false;
                    setFrame(*p, p->frame + step);
                    break;
                case VK_HOME:
                    p->playing = false;
                    setFrame(*p, 0);
                    break;
                case VK_END:
                    p->playing = false;
                    setFrame(*p, p->totalFrames - 1);
                    break;
                case VK_ESCAPE:
                    ::DestroyWindow(hwnd);
                    return 0;
                case 'R':
                    loadScene(*p);
                    break;
                case 'T':
                    if (!p->themes.empty()) {
                        p->themeIndex = (p->themeIndex + 1) % static_cast<int>(p->themes.size());
                    }
                    refreshTitle(*p);
                    ::SetWindowTextW(hwnd, p->title.c_str());
                    break;
                default:
                    return 0;
            }
            repaint(hwnd);
            return 0;
        }
        case WM_MOUSEWHEEL: {
            if (p == nullptr) return 0;
            const int delta = GET_WHEEL_DELTA_WPARAM(wp);
            p->playing = false;
            setFrame(*p, p->frame - (delta > 0 ? 1 : -1));
            repaint(hwnd);
            return 0;
        }
        case WM_LBUTTONDOWN: {
            if (p == nullptr) return 0;
            RECT rc = {};
            ::GetClientRect(hwnd, &rc);
            const int y = static_cast<int>(GET_Y_LPARAM(lp));
            if (y >= static_cast<int>(rc.bottom) - kBarH) {
                p->dragging = true;
                p->playing = false;
                ::SetCapture(hwnd);
                seekFromX(*p, static_cast<int>(GET_X_LPARAM(lp)), static_cast<int>(rc.right));
                repaint(hwnd);
            }
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (p == nullptr || !p->dragging) return 0;
            RECT rc = {};
            ::GetClientRect(hwnd, &rc);
            seekFromX(*p, static_cast<int>(GET_X_LPARAM(lp)), static_cast<int>(rc.right));
            repaint(hwnd);
            return 0;
        }
        case WM_LBUTTONUP: {
            if (p == nullptr) return 0;
            if (p->dragging) {
                p->dragging = false;
                ::ReleaseCapture();
            }
            return 0;
        }
        case WM_DROPFILES: {
            if (p == nullptr) return 0;
            const HDROP drop = reinterpret_cast<HDROP>(wp);
            wchar_t pathW[1024] = {};
            const UINT n = ::DragQueryFileW(drop, 0, pathW, 1024);
            if (n > 0) {
                p->path = toUtf8(std::wstring(pathW));
                p->frame = 0;
                p->playing = false;
                loadScene(*p);
                refreshTitle(*p);
                ::SetWindowTextW(hwnd, p->title.c_str());
                repaint(hwnd);
            }
            ::DragFinish(drop);
            return 0;
        }
        case WM_GETMINMAXINFO: {
            MINMAXINFO* mmi = reinterpret_cast<MINMAXINFO*>(lp);
            mmi->ptMinTrackSize.x = 640;
            mmi->ptMinTrackSize.y = 420;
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

}  // namespace

int runPlayer(const PlayerOptions& opt) {
    ::SetProcessDPIAware();  // 让客户区像素 = 我们算的像素，不然高分屏上整体被系统缩放

    Player p;
    p.path = opt.sceneFile;
    p.fps = opt.fps > 0.0 ? opt.fps : 60.0;
    for (const Theme& t : allThemes()) p.themes.push_back(&t);
    p.themeIndex = 0;
    for (std::size_t i = 0; i < p.themes.size(); ++i) {
        if (p.themes[i]->name == opt.theme) p.themeIndex = static_cast<int>(i);
    }
    p.drawW = opt.width;
    p.drawH = opt.height;

    std::string error;
    if (!p.renderer.init(error)) {
        std::printf("错误：%s\n", error.c_str());
        return 1;
    }

    // 首读失败也开窗：画面里显示那条中文错误，改好按 R 就行。
    loadScene(p);
    refreshTitle(p);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof wc;
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &wndProc;
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"MorphFramePlayerWindow";
    if (::RegisterClassExW(&wc) == 0) {
        const DWORD err = ::GetLastError();
        // 1410 = ERROR_CLASS_ALREADY_EXISTS。
        // 交互模式里可以连续 `--play` 好几次，窗口类在同一个进程里只注册一次就够了，
        // 这里必须当成成功 —— 否则「关掉窗口就再也打不开」。
        if (err != ERROR_CLASS_ALREADY_EXISTS) {
            std::printf("错误：注册窗口类失败（Win32 %lu）\n",
                        static_cast<unsigned long>(err));
            return 1;
        }
    }

    RECT rc = {0, 0, opt.width, opt.height};
    ::AdjustWindowRectEx(&rc, WS_OVERLAPPEDWINDOW, FALSE, 0);
    HWND hwnd = ::CreateWindowExW(0, wc.lpszClassName, p.title.c_str(), WS_OVERLAPPEDWINDOW,
                                  CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left,
                                  rc.bottom - rc.top, nullptr, nullptr, wc.hInstance, &p);
    if (hwnd == nullptr) {
        std::printf("错误：建窗口失败（Win32 %lu）\n", static_cast<unsigned long>(::GetLastError()));
        return 1;
    }

    ::DragAcceptFiles(hwnd, TRUE);
    ::SetTimer(hwnd, kTimerId, kTimerMs, nullptr);
    ::ShowWindow(hwnd, SW_SHOW);
    ::UpdateWindow(hwnd);
    std::printf("播放器：%s（%lld 帧，%.0f fps，主题 %s）\n", p.path.c_str(),
                p.totalFrames - 1, p.fps, themeOf(p).name.c_str());
    std::fflush(stdout);

    MSG msg = {};
    while (::GetMessageW(&msg, nullptr, 0, 0) > 0) {
        ::TranslateMessage(&msg);
        ::DispatchMessageW(&msg);
    }

    p.renderer.destroyWindowTarget();
    // 窗口类注销掉：这样进程里重复 `--play` 也不会攒下一堆类，
    // 而且下次注册一定是干净的（注册失败那条分支只是兜底）。
    ::UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return static_cast<int>(msg.wParam);
}

}  // namespace mf
