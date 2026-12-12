// ===========================================================================
// commands.cpp —— 命令执行
// ===========================================================================
//
// 这里只有**一条前端**：`.mfscene` → v1（解析 → 链接 → 求值 → 出图 / 出片 / 校验）。
// 内置场景命令已经退休；现在凡是渲染/校验类命令都要求给一个场景文件。
//
// 这里负责：
//   · 场景相关的全部模式：--check / --ast / --scrub-check / --check-frames /
//     --filmstrip / 出片（mp4 / PNG 序列）/ 出图
//   · --check-fixtures / --check-fixtures-x：夹具目录回归
//     （每个夹具头部写 `# expect: 文案片段`）
//   · 播放器 / 编辑器的选项装配（实现在 player.cpp / editor.cpp）
// ===========================================================================

// windows.h 的 min/max 宏会和 std::min/std::max 打架（这个文件里到处都在用）
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "commands.hpp"
#include "editor.hpp"
#include "export_mf.hpp"
#include "frame_pacing.hpp"
#include "player.hpp"
#include "render/dc_canvas.hpp"
#include "render/draw_list.hpp"
#include "render/image_io.hpp"
#include "render/renderer_d2d.hpp"
#include "scene/v1/v1_dump.hpp"
#include "scene/v1/v1_eval.hpp"
#include "scene/v1/v1_link.hpp"
#include "scene/v1/v1_parser.hpp"
#include "scene/v1/v1_scene.hpp"
#include "scene/v1/v1_selftest.hpp"
#include "scene/x/x_desugar.hpp"
#include "scene/x/x_parser.hpp"
#include "scene/x/x_use.hpp"
#include "scene/x/x_print.hpp"
#include "scene/x/x_selftest.hpp"
#include "text_util.hpp"
#include "theme.hpp"

namespace mf {
namespace {

using Clock = std::chrono::steady_clock;

// ---------------------------------------------------------------------------
// 小工具
// ---------------------------------------------------------------------------
std::string joinPath(const std::string& dir, const std::string& name) {
    if (dir.empty()) return name;
    const char last = dir.back();
    if (last == '\\' || last == '/') return dir + name;
    return dir + "\\" + name;
}

std::string frameFileName(long long index) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "f%05lld.png", index);
    return buf;
}

void printProgress(long long done, long long total, Clock::time_point start) {
    if (total <= 0) return;
    const double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
    const double each = done > 0 ? elapsed / static_cast<double>(done) : 0.0;
    const double left = each * static_cast<double>(total - done);
    std::printf("\r  %lld/%lld 帧  %3.0f%%  已用 %.1fs  剩余 %.1fs   ", done + 1, total,
                100.0 * static_cast<double>(done + 1) / static_cast<double>(total), elapsed, left);
    std::fflush(stdout);
}

void clearProgress() {
    std::printf("\r%*s\r", 72, "");
    std::fflush(stdout);
}

// 渲染器是单例：D2D 工厂 + DWrite 建一次就够，每帧只是换目标。
Renderer& sharedRenderer(std::string& error, bool& ok) {
    static Renderer renderer;
    static bool inited = false;
    static std::string initError;
    if (!inited) {
        inited = true;
        renderer.init(initError);
    }
    ok = renderer.ready() && initError.empty();
    if (!ok && error.empty()) error = initError.empty() ? std::string("渲染器初始化失败") : initError;
    return renderer;
}

// ---------------------------------------------------------------------------
// v1 的宿主约定：颜色角色 + 字体角色（§A1 / §B4·5）
// ---------------------------------------------------------------------------
v1::HostStyle hostStyleFromTheme(const Theme& theme) {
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

// 量宽：省略 `place.size` 的文字要靠它（§B2·2）。
class V1Metrics final : public v1::TextMetrics {
public:
    explicit V1Metrics(Renderer& renderer) : renderer_(&renderer) {}
    float width(std::string_view utf8, float sizePx, std::string_view family) override {
        return renderer_->measureText(utf8, sizePx, false, family);
    }

private:
    Renderer* renderer_ = nullptr;
};

void printEvalIssues(const v1::EvalReport& report, const std::string& path,
                     const std::string& source, const x::SourceBook* book = nullptr) {
    // 库文件里出来的诊断：行号是合成行号，先翻回「库文件 X 第 N 行」+ use 位置（x_use.hpp）。
    v1::EvalReport fixed = report;
    if (book != nullptr) book->rewriteAll(fixed.issues);
    for (const v1::EvalIssue& issue : fixed.issues) {
        const std::string message = (issue.fatal ? "错误：" : "提示：") + issue.message;
        std::printf("%s",
                    v1::formatDiagnostic(path, source, issue.line, issue.col, message).c_str());
    }
}

// 出图的后端选择：场景用到 blur 就走设备上下文（D1 的账单），否则走已验证的老后端。
// 用"整片场景"而不是"这一帧"来决定，避免同一段视频里两种后端来回切、抗锯齿抖动。
bool renderV1Frame(Renderer& renderer, DcCanvas& dcCanvas, bool useDc, const DrawList& list,
                   int widthPx, int heightPx, const Theme& theme, PixelBuffer& out,
                   std::string& error, bool software) {
    if (useDc) {
        return dcCanvas.render(renderer, list, widthPx, heightPx, theme.bg, out, error, software);
    }
    return renderer.render(list, widthPx, heightPx, theme.bg, out, error, software);
}

// 输出分辨率的相机（canvas → 输出像素）定义在 render/draw_list.hpp：
// 场景里的坐标一律是 canvas 单位（`global.canvas`）；`--size` 换分辨率时整幅画等比缩放
// 居中，留边交给主题底色。没写 `--size` 时相机是恒等 —— 默认路径必须一个字节都不变。

// ---------------------------------------------------------------------------
// 夹具回归：--check-fixtures
// ---------------------------------------------------------------------------
// 每个夹具头部写一行 `# expect: 文案片段`（可选 `# at: 秒` 给求值期夹具定时间）。
// 判定是级联的：解析挂 → 看文案；解析过但链接挂 → 看文案；都过 → 求值一遍看有没有命中。
std::string fixtureDirective(const std::string& source, const std::string& key) {
    const std::string prefix = "# " + key + ":";
    std::size_t pos = 0;
    while (pos <= source.size()) {
        const std::size_t end = source.find('\n', pos);
        std::string line =
            source.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind(prefix, 0) == 0) {
            std::size_t begin = prefix.size();
            while (begin < line.size() && (line[begin] == ' ' || line[begin] == '\t')) ++begin;
            return line.substr(begin);
        }
        if (end == std::string::npos) break;
        pos = end + 1;
    }
    return {};
}

int runCheckFixtures(const Options& opt, const Theme& theme) {
    namespace fs = std::filesystem;
    const fs::path dir("scenes\\errors");
    if (!fs::exists(dir)) {
        std::printf("错误：找不到夹具目录 %s\n", dir.string().c_str());
        return 1;
    }

    std::string error;
    bool rendererOk = false;
    Renderer& renderer = sharedRenderer(error, rendererOk);
    if (!rendererOk) {
        std::printf("%s\n", error.c_str());
        return 1;
    }
    V1Metrics metrics(renderer);
    const v1::HostStyle host = hostStyleFromTheme(theme);

    std::vector<fs::path> files;
    for (const fs::directory_entry& entry : fs::directory_iterator(dir)) {
        if (entry.is_regular_file() && entry.path().extension() == ".mfscene") {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());

    int total = 0;
    int failed = 0;
    for (const fs::path& path : files) {
        ++total;
        const std::string file = path.string();
        const std::string name = path.filename().string();
        std::string source;
        if (!v1::loadSceneSource(file, source, error)) {
            std::printf("  FAIL %-34s 读不出来：%s\n", name.c_str(), error.c_str());
            ++failed;
            continue;
        }
        const std::string expect = fixtureDirective(source, "expect");
        if (expect.empty()) {
            std::printf("  FAIL %-34s 缺 `# expect:` 指令\n", name.c_str());
            ++failed;
            continue;
        }
        const std::string atText = fixtureDirective(source, "at");
        const double at = atText.empty() ? 0.0 : std::atof(atText.c_str());
        const auto hit = [&](const std::string& text) {
            return text.find(expect) != std::string::npos;
        };

        v1::Scene scene;
        v1::ParseError parseError;
        if (!v1::parseScene(source, scene, parseError)) {
            const std::string message = v1::formatDiagnostic(file, source, parseError.line,
                                                             parseError.col, parseError.message);
            if (hit(message)) {
                std::printf("  PASS %-34s 解析：%s\n", name.c_str(), expect.c_str());
            } else {
                std::printf("  FAIL %-34s 解析报的不是期望的那条\n期望：%s\n实际：%s\n",
                            name.c_str(), expect.c_str(), message.c_str());
                ++failed;
            }
            continue;
        }

        v1::LinkResult link;
        const bool linkOk = v1::linkScene(scene, link);
        const std::string report = v1::formatLinkReport(link, file, &source);
        if (hit(report)) {
            std::printf("  PASS %-34s 链接：%s\n", name.c_str(), expect.c_str());
            continue;
        }

        v1::PreparedScene prepared;
        v1::EvalReport prepareReport;
        v1::prepareScene(scene, prepared, prepareReport);
        DrawList list;
        v1::EvalReport evalReport;
        v1::evaluateFrame(prepared, host, &metrics, at,
                          static_cast<long long>(at * opt.fps + 0.5), opt.fps, list, evalReport);
        bool found = false;
        for (const v1::EvalIssue& issue : evalReport.issues) {
            if (issue.message.find(expect) != std::string::npos) {
                found = true;
                break;
            }
        }
        if (found) {
            std::printf("  PASS %-34s 求值：%s\n", name.c_str(), expect.c_str());
        } else {
            std::printf("  FAIL %-34s 三处都没命中\n期望：%s\n", name.c_str(), expect.c_str());
            if (linkOk && evalReport.issues.empty()) {
                std::printf("（链接与求值都没报错 —— 这条夹具的场景可能已经不违法了）\n");
            }
            ++failed;
        }
    }

    std::printf("\n%s：%d 个夹具，%d 个失败\n", failed == 0 ? "PASS" : "FAIL", total, failed);
    return failed == 0 ? 0 : 1;
}

int runCheckFixturesX(const Options& opt, const Theme& theme) {
    namespace fs = std::filesystem;
    const fs::path dir("scenes\\errors-x");
    if (!fs::exists(dir)) {
        std::printf("错误：找不到 x 夹具目录 %s\n", dir.string().c_str());
        return 1;
    }

    std::string error;
    bool rendererOk = false;
    Renderer& renderer = sharedRenderer(error, rendererOk);
    if (!rendererOk) {
        std::printf("%s\n", error.c_str());
        return 1;
    }
    V1Metrics metrics(renderer);
    const v1::HostStyle host = hostStyleFromTheme(theme);

    std::vector<fs::path> files;
    for (const fs::directory_entry& entry : fs::directory_iterator(dir)) {
        if (entry.is_regular_file() && entry.path().extension() == ".xmfscene") {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());

    int total = 0;
    int failed = 0;
    for (const fs::path& path : files) {
        ++total;
        const std::string file = path.string();
        const std::string name = path.filename().string();
        std::string source;
        if (!v1::loadSceneSource(file, source, error)) {
            std::printf("  FAIL %-34s 读不出来：%s\n", name.c_str(), error.c_str());
            ++failed;
            continue;
        }
        const std::string expect = fixtureDirective(source, "expect");
        if (expect.empty()) {
            std::printf("  FAIL %-34s 缺 `# expect:` 指令\n", name.c_str());
            ++failed;
            continue;
        }
        const std::string atText = fixtureDirective(source, "at");
        const double at = atText.empty() ? 0.0 : std::atof(atText.c_str());
        const auto hit = [&](const std::string& text) {
            return text.find(expect) != std::string::npos;
        };

        x::Scene parsed;
        v1::ParseError parseError;
        if (!x::parseX(source, parsed, parseError)) {
            const std::string message =
                v1::formatDiagnostic(file, source, parseError.line, parseError.col,
                                     parseError.message);
            if (hit(message)) {
                std::printf("  PASS %-34s 解析：%s\n", name.c_str(), expect.c_str());
            } else {
                std::printf("  FAIL %-34s x 解析报的不是期望的那条\n期望：%s\n实际：%s\n",
                            name.c_str(), expect.c_str(), message.c_str());
                ++failed;
            }
            continue;
        }

        x::Result desugared;
        if (!x::desugar(parsed, desugared)) {
            std::string message;
            for (const x::Diag& d : desugared.diags) {
                message += v1::formatDiagnostic(file, source, d.line, d.col, d.message);
                message += "\n";
            }
            if (hit(message)) {
                std::printf("  PASS %-34s 脱糖：%s\n", name.c_str(), expect.c_str());
            } else {
                std::printf("  FAIL %-34s x 脱糖报的不是期望的那条\n期望：%s\n实际：%s\n",
                            name.c_str(), expect.c_str(), message.c_str());
                ++failed;
            }
            continue;
        }

        v1::LinkResult link;
        const bool linkOk = v1::linkScene(desugared.scene, link);
        const std::string report = v1::formatLinkReport(link, file, &source);
        if (hit(report)) {
            std::printf("  PASS %-34s 链接：%s\n", name.c_str(), expect.c_str());
            continue;
        }

        v1::PreparedScene prepared;
        v1::EvalReport prepareReport;
        v1::prepareScene(desugared.scene, prepared, prepareReport);
        DrawList list;
        v1::EvalReport evalReport;
        v1::evaluateFrame(prepared, host, &metrics, at,
                          static_cast<long long>(at * opt.fps + 0.5), opt.fps, list, evalReport);
        bool found = false;
        for (const v1::EvalIssue& issue : prepareReport.issues) {
            if (issue.message.find(expect) != std::string::npos) {
                found = true;
                break;
            }
        }
        if (!found) {
            for (const v1::EvalIssue& issue : evalReport.issues) {
                if (issue.message.find(expect) != std::string::npos) {
                    found = true;
                    break;
                }
            }
        }
        if (found) {
            std::printf("  PASS %-34s 求值：%s\n", name.c_str(), expect.c_str());
        } else {
            std::printf("  FAIL %-34s 三处都没命中\n期望：%s\n", name.c_str(), expect.c_str());
            if (linkOk && prepareReport.issues.empty() && evalReport.issues.empty()) {
                std::printf("（链接与求值都没报错 —— 这条夹具的场景可能已经不违法了）\n");
            }
            ++failed;
        }
    }

    std::printf("\n%s：%d 个 x 夹具，%d 个失败\n", failed == 0 ? "PASS" : "FAIL", total, failed);
    return failed == 0 ? 0 : 1;
}


int runV1Parsed(const Options& opt, const Theme& theme, v1::Scene scene,
                const std::string& source, const std::string& displayPath,
                const x::SourceBook* book = nullptr) {
    std::string error;
    v1::LinkResult link;
    const bool linkOk = v1::linkScene(scene, link);
    if (book != nullptr) book->rewriteAll(link.diags);
    std::printf("%s", v1::formatLinkReport(link, displayPath, &source).c_str());
    if (!linkOk) return 1;
    if (opt.link) return 0;

    v1::PreparedScene prepared;
    v1::EvalReport prepareReport;
    v1::prepareScene(scene, prepared, prepareReport);
    printEvalIssues(prepareReport, displayPath, source, book);
    if (prepareReport.fatalCount() > 0) return 1;

    const int width = std::max(1, static_cast<int>(std::lround(prepared.canvasW)));
    const int height = std::max(1, static_cast<int>(std::lround(prepared.canvasH)));
    // `--size` 是**输出**分辨率，场景的 canvas 仍是坐标系（§9.4：分辨率只影响渲染细节、
    // 不改语义）。没写 `--size` 就输出 canvas 尺寸 —— 这条默认路径必须和 1.0.0 逐字节一致。
    const int outW = opt.sizeGiven ? opt.width : width;
    const int outH = opt.sizeGiven ? opt.height : height;

    if (opt.checkOnly) {
        // §B2·9：--check 要报文字盒溢出，所以真的建一个渲染器当度量源 —— D2D / DWrite
        // 是系统组件，不需要显卡也能建。建不出来就退回「不检查文字」，--check 本身照跑。
        std::string metricError;
        bool metricsOk = false;
        Renderer& checker = sharedRenderer(metricError, metricsOk);
        int fatal = 0;
        if (metricsOk) {
            V1Metrics metrics(checker);
            v1::EvalReport evalReport;
            evalReport.reportTextOverflow = true;
            DrawList ignored;
            const v1::HostStyle host = hostStyleFromTheme(theme);
            v1::evaluateFrame(prepared, host, &metrics, 0.0, 0, opt.fps, ignored, evalReport);
            printEvalIssues(evalReport, displayPath, source, book);
            fatal = evalReport.fatalCount();
        } else {
            std::printf("提示：没有文字度量（%s），跳过第 0 帧的文字诊断\n", metricError.c_str());
        }
        if (outW == width && outH == height) {
            std::printf("画布 %dx%d · 时长 %.2fs%s\n", width, height, prepared.duration,
                        prepared.usesBlur ? " · 含 blur（走设备上下文后端）" : "");
        } else {
            std::printf("画布 %dx%d · 输出 %dx%d · 时长 %.2fs%s\n", width, height, outW, outH,
                        prepared.duration,
                        prepared.usesBlur ? " · 含 blur（走设备上下文后端）" : "");
        }
        return fatal > 0 ? 1 : 0;
    }

    bool rendererOk = false;
    Renderer& renderer = sharedRenderer(error, rendererOk);
    if (!rendererOk) {
        std::printf("%s\n", error.c_str());
        return 1;
    }
    V1Metrics metrics(renderer);
    const v1::HostStyle host = hostStyleFromTheme(theme);

    // ---- 联系表（--filmstrip N）：一屏看完"什么时候发生了什么" ----
    if (opt.filmstrip > 0) {
        const int n = std::clamp(opt.filmstrip, 1, 64);
        const int cols = std::max(1, static_cast<int>(std::ceil(std::sqrt(static_cast<double>(n)))));
        const int rows = (n + cols - 1) / cols;
        const int factor = std::max(1, cols);
        const int tileW = std::max(16, outW / factor);
        const int tileH = std::max(9, outH / factor);

        DcCanvas dcCanvas;
        PixelBuffer sheet;
        sheet.width = tileW * cols;
        sheet.height = tileH * rows;
        sheet.stride = sheet.width * 4;
        sheet.bgra.assign(static_cast<std::size_t>(sheet.stride) * sheet.height, 0);
        const auto toByte = [](float v) {
            return static_cast<std::uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
        };
        for (std::size_t i = 0; i + 3 < sheet.bgra.size(); i += 4) {
            sheet.bgra[i + 0] = toByte(theme.bg.b);
            sheet.bgra[i + 1] = toByte(theme.bg.g);
            sheet.bgra[i + 2] = toByte(theme.bg.r);
            sheet.bgra[i + 3] = 255;
        }

        const long long total = static_cast<long long>(std::llround(prepared.duration * opt.fps));
        PixelBuffer tile;
        bool evalFailed = false;
        for (int i = 0; i < n; ++i) {
            const long long frame = (n == 1 || total <= 1) ? 0 : (total - 1) * i / (n - 1);
            DrawList list;
            v1::EvalReport report;
            if (!v1::evaluateFrame(prepared, host, &metrics, static_cast<double>(frame) / opt.fps,
                                   frame, opt.fps, list, report)) {
                evalFailed = true;
            }
            if (i == 0) printEvalIssues(report, displayPath, source, book);
            list.applyCamera(cameraForCanvas(prepared.canvasW, prepared.canvasH, outW, outH));
            if (!renderV1Frame(renderer, dcCanvas, prepared.usesBlur, list, outW, outH, theme,
                               tile, error, opt.software)) {
                std::printf("错误：第 %lld 帧渲染失败：%s\n", frame, error.c_str());
                return 1;
            }
            if (factor > 1) tile = boxDownsample(tile, factor);

            const int col = i % cols;
            const int row = i / cols;
            const std::size_t copyBytes =
                static_cast<std::size_t>(std::min(tileW, tile.width)) * 4;
            for (int y = 0; y < tileH && y < tile.height; ++y) {
                const std::size_t src = static_cast<std::size_t>(y) * tile.stride;
                const std::size_t dst = static_cast<std::size_t>(row * tileH + y) * sheet.stride +
                                        static_cast<std::size_t>(col * tileW) * 4;
                if (src + copyBytes > tile.bgra.size()) break;
                if (dst + copyBytes > sheet.bgra.size()) break;
                std::memcpy(&sheet.bgra[dst], &tile.bgra[src], copyBytes);
            }
        }

        std::string outPath = opt.out;
        if (outPath.empty()) outPath = "out\\filmstrip.png";
        if (!endsWithNoCase(outPath, ".png")) {
            std::printf("错误：--filmstrip 只写 PNG，-o 的扩展名要是 .png\n");
            return 1;
        }
        if (!writePng(toWide(outPath), sheet, error)) {
            std::printf("%s\n", error.c_str());
            return 1;
        }
        std::printf("v1 联系表：%d 帧 · %d x %d · 每格 %d x %d（帧 0 … %lld）→ %s\n", n,
                    sheet.width, sheet.height, tileW, tileH, total - 1, outPath.c_str());
        return evalFailed ? 1 : 0;
    }

    // ---- 沿时间轴求值 N 帧，只报运行期错误（--check-frames）----
    if (opt.checkFrames > 0) {
        const int n = opt.checkFrames;
        struct Found {
            int line = 0;
            int col = 0;
            bool fatal = false;
            std::string message;
            long long firstFrame = 0;
        };
        std::vector<Found> found;
        int failedFrames = 0;
        long long totalCommands = 0;
        long long minCommands = -1;
        long long maxCommands = 0;

        for (int i = 0; i < n; ++i) {
            const long long frame = static_cast<long long>(
                std::llround(static_cast<double>(i) * prepared.duration * opt.fps / n));
            DrawList list;
            v1::EvalReport report;
            v1::evaluateFrame(prepared, host, &metrics, static_cast<double>(frame) / opt.fps, frame,
                              opt.fps, list, report);
            const long long commands = static_cast<long long>(list.cmds().size());
            totalCommands += commands;
            if (minCommands < 0 || commands < minCommands) minCommands = commands;
            if (commands > maxCommands) maxCommands = commands;
            if (report.issues.empty()) continue;
            ++failedFrames;
            for (const v1::EvalIssue& issue : report.issues) {
                bool known = false;
                for (const Found& prev : found) {
                    if (prev.line == issue.line && prev.col == issue.col &&
                        prev.message == issue.message) {
                        known = true;
                        break;
                    }
                }
                if (known) continue;
                Found item;
                item.line = issue.line;
                item.col = issue.col;
                item.fatal = issue.fatal;
                item.message = issue.message;
                item.firstFrame = frame;
                found.push_back(std::move(item));
            }
        }

        std::printf("v1 扫帧：%d 帧（均匀铺在 %.2fs 上）· 指令数 %lld..%lld（平均 %lld）\n", n,
                    prepared.duration, minCommands < 0 ? 0 : minCommands, maxCommands,
                    totalCommands / (n > 0 ? n : 1));
        if (found.empty()) {
            std::printf("没有运行期问题（§7.4 的定义域错误也没出现）\n");
            return 0;
        }
        for (const Found& item : found) {
            std::printf("%s:%d:%d：%s：第 %lld 帧首次出现：%s\n", displayPath.c_str(), item.line,
                        item.col, item.fatal ? "错误" : "定义域错误", item.firstFrame,
                        item.message.c_str());
        }
        std::printf("有 %d / %d 帧出问题，%d 类问题\n", failedFrames, n,
                    static_cast<int>(found.size()));
        return 1;
    }

    // ---- §2 的判据：同一帧两次求值必须一模一样（打乱顺序 vs 升序）----
    if (opt.scrubCheck > 0) {
        const int frames = opt.scrubCheck;
        const long long total = static_cast<long long>(std::llround(prepared.duration * opt.fps));
        std::vector<long long> order;
        order.reserve(static_cast<std::size_t>(frames));
        for (int i = 0; i < frames; ++i) {
            order.push_back(total <= 1 ? 0 : (total - 1) * i / std::max(1, frames - 1));
        }
        std::vector<std::uint64_t> ascending;
        ascending.reserve(order.size());
        for (const long long frame : order) {
            DrawList list;
            v1::EvalReport report;
            v1::evaluateFrame(prepared, host, &metrics, static_cast<double>(frame) / opt.fps, frame,
                              opt.fps, list, report);
            ascending.push_back(v1::hashDrawList(list));
        }
        std::vector<long long> shuffled = order;
        std::uint64_t seed = 0x9E3779B97F4A7C15ull;
        for (std::size_t i = shuffled.size(); i > 1; --i) {
            seed = seed * 6364136223846793005ull + 1442695040888963407ull;
            std::swap(shuffled[i - 1], shuffled[(seed >> 33) % i]);
        }
        bool same = true;
        for (const long long frame : shuffled) {
            DrawList list;
            v1::EvalReport report;
            v1::evaluateFrame(prepared, host, &metrics, static_cast<double>(frame) / opt.fps, frame,
                              opt.fps, list, report);
            const auto it = std::find(order.begin(), order.end(), frame);
            const std::size_t index = static_cast<std::size_t>(it - order.begin());
            if (v1::hashDrawList(list) != ascending[index]) same = false;
        }
        if (!same) {
            std::printf("v1 抖动校验失败：打乱顺序求值的结果与升序不一致（§2：跨帧有状态了）\n");
            return 1;
        }
        std::printf("v1 抖动校验通过：%d 帧，打乱顺序与升序的指令表哈希一致（§2）\n", frames);
        return 0;
    }

    // ---- 出片：PNG 序列 / mp4 ----
    const bool seqMode = !opt.pngSeqDir.empty();
    const bool videoMode = !seqMode && endsWithNoCase(opt.out, ".mp4");
    if (seqMode || videoMode) {
        long long frames = opt.frames;
        if (frames <= 0) {
            frames = static_cast<long long>(std::llround(prepared.duration * opt.fps));
        }
        if (frames <= 0) frames = 1;

        DcCanvas dcCanvas;
        const int ssaa = std::max(1, opt.ssaa);
        const int renderW = outW * ssaa;
        const int renderH = outH * ssaa;
        const auto start = Clock::now();
        PixelBuffer buffer;
        bool evalFailed = false;

        Mp4Writer mp4;
        if (videoMode) {
            if (!mp4.open(opt.out, outW, outH, opt.fps, opt.bitrate, error)) {
                std::printf("错误：%s\n", error.c_str());
                return 1;
            }
        } else {
            const std::wstring dir = toWide(opt.pngSeqDir);
            if (::CreateDirectoryW(dir.c_str(), nullptr) == 0) {
                const DWORD err = ::GetLastError();
                if (err != ERROR_ALREADY_EXISTS) {
                    std::printf("错误：建不了目录 %s（Win32 错误 %lu）\n", opt.pngSeqDir.c_str(),
                                static_cast<unsigned long>(err));
                    return 1;
                }
            }
        }

        for (long long f = 0; f < frames; ++f) {
            DrawList list;
            v1::EvalReport report;
            if (!v1::evaluateFrame(prepared, host, &metrics, static_cast<double>(f) / opt.fps, f,
                                   opt.fps, list, report)) {
                evalFailed = true;
            }
            // 几千帧里的同一处错误只报一次（否则终端会被刷爆）
            if (f == 0) printEvalIssues(report, displayPath, source, book);
            list.applyCamera(cameraForCanvas(prepared.canvasW, prepared.canvasH, renderW, renderH));

            if (!renderV1Frame(renderer, dcCanvas, prepared.usesBlur, list, renderW, renderH, theme,
                               buffer, error, opt.software)) {
                std::printf("错误：第 %lld 帧渲染失败：%s\n", f, error.c_str());
                if (videoMode) mp4.close(error);
                return 1;
            }
            if (ssaa > 1) buffer = boxDownsample(buffer, ssaa);

            if (videoMode) {
                if (!mp4.writeFrame(buffer, f, error)) {
                    std::printf("错误：第 %lld 帧写入失败：%s\n", f, error.c_str());
                    mp4.close(error);
                    return 1;
                }
            } else {
                const std::string path = joinPath(opt.pngSeqDir, frameFileName(f));
                if (!writePng(toWide(path), buffer, error)) {
                    std::printf("错误：%s\n", error.c_str());
                    return 1;
                }
            }
            printProgress(f, frames, start);
        }
        clearProgress();

        if (videoMode && !mp4.close(error)) {
            std::printf("错误：%s\n", error.c_str());
            return 1;
        }
        const double seconds = std::chrono::duration<double>(Clock::now() - start).count();
        std::printf("v1 出片：%lld 帧 / %dx%d / %.0f fps → %s（%.1f ms/帧）\n", frames, outW, outH,
                    opt.fps, (videoMode ? opt.out : opt.pngSeqDir).c_str(),
                    seconds * 1000.0 / static_cast<double>(frames));
        return evalFailed ? 1 : 0;
    }

    // ---- 出图（默认）----
    const long long frame =
        opt.haveFrame ? opt.frame
                      : static_cast<long long>(std::llround(
                            (opt.haveStill ? opt.still : 0.0) * opt.fps));
    const double t = static_cast<double>(frame) / opt.fps;

    DrawList list;
    v1::EvalStats stats;
    v1::EvalReport report;
    const bool evalOk =
        v1::evaluateFrame(prepared, host, &metrics, t, frame, opt.fps, list, report, &stats);
    printEvalIssues(report, displayPath, source, book);

    const std::string outPath = opt.out.empty() ? std::string("out.png") : opt.out;
    if (!pngOutputPath(outPath)) {
        std::printf("错误：单张图只写 PNG，-o 的扩展名要是 .png（视频用 .mp4）\n");
        return 1;
    }
    const int ssaa = std::max(1, opt.ssaa);
    DcCanvas dcCanvas;
    PixelBuffer buffer;
    list.applyCamera(cameraForCanvas(prepared.canvasW, prepared.canvasH, outW * ssaa, outH * ssaa));
    // --repeat：同一帧连渲 n 次、只写最后一张（量性能用）。以前这个开关只解析、从没用过。
    const int repeats = std::max(1, opt.repeat);
    for (int i = 0; i < repeats; ++i) {
        if (!renderV1Frame(renderer, dcCanvas, prepared.usesBlur, list, outW * ssaa, outH * ssaa,
                           theme, buffer, error, opt.software)) {
            std::printf("%s\n", error.c_str());
            return 1;
        }
    }
    if (ssaa > 1) buffer = boxDownsample(buffer, ssaa);
    if (!writePng(toWide(outPath), buffer, error)) {
        std::printf("%s\n", error.c_str());
        return 1;
    }
    std::printf("v1 出图：t=%.3fs（第 %lld 帧）· 访问 %d 个节点 · %d 条指令 → %s\n", t, frame,
                stats.nodesVisited, stats.commands, outPath.c_str());
    return evalOk ? 0 : 1;
}

// `.mfscene` 里出现 x 语句时给一条「改扩展名」的明确提示，
// 而不是让 v1 parser 报「节点 let 后面要跟 {」。
bool findXConstructLine(const std::string& source, int& line, int& col) {
    std::size_t start = 0;
    int ln = 1;
    while (start <= source.size()) {
        std::size_t end = source.find('\n', start);
        if (end == std::string::npos) end = source.size();
        std::size_t p = start;
        while (p < end && (source[p] == ' ' || source[p] == '\t' || source[p] == '\r')) ++p;
        if (p < end && source[p] != '#') {
            const auto wordAt = [&](const char* w) {
                const std::size_t n = std::strlen(w);
                if (p + n > end || source.compare(p, n, w) != 0) return false;
                return p + n == end || !(std::isalnum(static_cast<unsigned char>(source[p + n])) ||
                                         source[p + n] == '_');
            };
            if (wordAt("let") || wordAt("fn") || wordAt("repeat") || wordAt("use")) {
                line = ln;
                col = static_cast<int>(p - start) + 1;
                return true;
            }
        }
        if (end == source.size()) break;
        start = end + 1;
        ++ln;
    }
    return false;
}

int runV1Source(const Options& opt, const Theme& theme, std::string source,
                std::string displayPath) {
    v1::Scene scene;
    v1::ParseError parseError;
    if (!v1::parseScene(source, scene, parseError)) {
        std::printf("%s", v1::formatDiagnostic(displayPath, source, parseError.line,
                                               parseError.col, "错误：" + parseError.message)
                              .c_str());
        return 1;
    }
    if (opt.fmt) {
        std::printf("%s", x::printScene(scene).c_str());
        return 0;
    }
    if (opt.ast) {
        std::printf("%s", v1::dumpScene(scene, displayPath).c_str());
        return 0;
    }
    return runV1Parsed(opt, theme, std::move(scene), source, displayPath);
}

int runV1File(const Options& opt, const Theme& theme) {
    std::string source;
    std::string error;
    if (!v1::loadSceneSource(opt.sceneFile, source, error)) {
        std::printf("%s\n", error.c_str());
        return 1;
    }

    if (!endsWithNoCase(opt.sceneFile, ".xmfscene")) {
        if (opt.desugar) {
            std::printf("错误：--desugar 只对 .xmfscene 有效（.mfscene 已经是脱糖后的样子）\n");
            return 1;
        }
        int xLine = 0;
        int xCol = 0;
        if (findXConstructLine(source, xLine, xCol)) {
            std::printf("%s", v1::formatDiagnostic(opt.sceneFile, source, xLine, xCol,
                                                   "错误：let / fn / repeat / use 只在 .xmfscene"
                                                   " 里能用（把文件改名成 .xmfscene，或删掉这一行）")
                                  .c_str());
            return 1;
        }
        return runV1Source(opt, theme, std::move(source), opt.sceneFile);
    }

    x::Scene parsed;
    v1::ParseError parseError;
    if (!x::parseX(source, parsed, parseError)) {
        std::printf("%s", v1::formatDiagnostic(opt.sceneFile, source, parseError.line,
                                               parseError.col,
                                               "x 解析：" + parseError.message)
                              .c_str());
        return 1;
    }

    // `use "…mfdecl"`：先把库文件的声明并进来（行号区间 + use 位置记在 book 里）。
    x::SourceBook book;
    std::vector<x::Diag> useDiags;
    if (!x::loadUses(opt.sceneFile, parsed, book, useDiags)) {
        for (const x::Diag& d : useDiags) {
            std::printf("%s", v1::formatDiagnostic(opt.sceneFile, source, d.line, d.col,
                                                   "use： " + d.message)
                                  .c_str());
        }
        return 1;
    }

    x::Result desugared;
    if (!x::desugar(parsed, desugared)) {
        book.rewriteAll(desugared.diags);  // 库里的错误 → 「库文件 X 第 N 行」+ use 位置
        for (const x::Diag& d : desugared.diags) {
            std::printf("%s", v1::formatDiagnostic(opt.sceneFile, source, d.line, d.col,
                                                   "x： " + d.message)
                                  .c_str());
        }
        return 1;
    }

    if (opt.desugar || opt.fmt) {
        std::printf("%s", x::printScene(desugared.scene).c_str());
        return 0;
    }
    if (opt.ast) {
        std::printf("%s", v1::dumpScene(desugared.scene, opt.sceneFile).c_str());
        return 0;
    }
    return runV1Parsed(opt, theme, std::move(desugared.scene), source, opt.sceneFile, &book);
}

int runV1(const Options& opt, const Theme& theme) {
    return runV1File(opt, theme);
}

// 帧节奏样张（彩蛋：60fps 感谢卡）。命令刻意不进 --help / README；
// 改这里时别把那段感谢文字和「60 fps · 0 dropped」弄丢。
// 单独跑时默认渲染整段样张（pacing.mp4）；给 PNG 又没给时间点时选 5.0s。
int renderPacingCard(const Options& opt, const Theme& theme) {
    Options o = opt;
    const bool diagnostic =
        o.ast || o.link || o.checkOnly || o.scrubCheck > 0 || o.checkFrames > 0;
    if (!diagnostic) {
        if (o.out.empty() && o.pngSeqDir.empty() && o.filmstrip <= 0) {
            o.out = (o.haveStill || o.haveFrame) ? "pacing.png" : "pacing.mp4";
        }
        if (endsWithNoCase(o.out, ".png") && !o.haveStill && !o.haveFrame) {
            o.haveStill = true;
            o.still = 5.0;
        }
    }
    return runV1Source(o, theme, std::string(kPacingCard), "<frame-pacing>");
}

}  // namespace

// 单张图的扩展名规则：有扩展名就必须是 .png；没扩展名按老行为写 PNG。
// 以前 `-o a.jpg` 会写出 PNG 字节，下游工具当成 JPEG，打不开还查不出原因。
bool pngOutputPath(const std::string& path) {
    const std::size_t slash = path.find_last_of("\\/");
    const std::size_t dot = path.find_last_of('.');
    const bool hasExtension = dot != std::string::npos && dot + 1 < path.size() &&
                              (slash == std::string::npos || dot > slash);
    return !hasExtension || endsWithNoCase(path, ".png");
}

// ---------------------------------------------------------------------------
// 入口：按 Options 决定干什么
// ---------------------------------------------------------------------------
int execute(const Options& opt) {
    // 命令行层自检：不读场景、不碰渲染，先于一切模式。
    if (opt.selftestCli) return runCliSelfTest();
    const Theme* found = findTheme(opt.theme);
    if (found == nullptr) {
        std::printf("错误：没有叫 %s 的主题（可选：%s）\n", opt.theme.c_str(),
                    themeNameList().c_str());
        return 1;
    }
    // 拷贝一份再覆盖材质参数：命令行只影响这一次渲染，不动主题定义。
    Theme theme = *found;
    if (opt.grain >= 0.0f) theme.grain = opt.grain;
    if (opt.vignette >= 0.0f) theme.vignette = opt.vignette;
    if (opt.glow >= 0.0f) theme.glow = opt.glow;

    // 帧节奏样张：内置演示，只渲染，不读场景文件、不开窗。
    if (opt.framePacing) {
        if (opt.play) {
            std::printf("帧节奏样张只支持渲染（不能和 --play 一起用）\n");
            return 1;
        }
        if (opt.edit || !opt.editorShot.empty() || opt.editorSelfTest) {
            std::printf("帧节奏样张只支持渲染（不能和编辑器一起用）\n");
            return 1;
        }
        if (!opt.setKey.empty() || !opt.setValueTarget.empty()) {
            std::printf("帧节奏样张只支持渲染（不能和 --set-key / --set-value 一起用）\n");
            return 1;
        }
        if (opt.selftestV1 || opt.checkFixtures || opt.checkFixturesX) {
            std::printf("帧节奏样张只支持渲染（不能和自检命令一起用）\n");
            return 1;
        }
        return renderPacingCard(opt, theme);
    }

    // x 层的专用限制已经在各自的入口里处理：播放器/编辑器自己读 x，源码手术
    // 只动 x 源里的手写节点（生成节点由 x_surgery 拒绝）。

    // 播放器：**自己**读场景，读失败也开窗（画面里显示那条中文错误，改完按 R 重试）。
    if (opt.play) {
        PlayerOptions pop;
        pop.sceneFile = opt.sceneFile;
        pop.theme = opt.theme;
        pop.fps = opt.fps;
        pop.width = std::min(opt.width, 1600);
        pop.height = std::min(opt.height, 900);
        return runPlayer(pop);
    }

    // --set-key / --set-value：改文件的两个文本手术，只做这一件事，不渲染。
    // （实现在 v1_surgery：认多级属性路径 / 帧表 / 列表 / `@(表达式)` 的时间。）
    if (!opt.setKey.empty()) {
        std::string error;
        if (!moveKeyframeInFile(opt.sceneFile, opt.setKey, opt.setKeyIndex, opt.setKeyTime, error)) {
            std::printf("%s\n", error.c_str());
            return 1;
        }
        return 0;
    }
    if (!opt.setValueTarget.empty()) {
        std::string error;
        if (!setValueInFile(opt.sceneFile, opt.setValueTarget, opt.setValueText, error)) {
            std::printf("%s\n", error.c_str());
            return 1;
        }
        return 0;
    }

    // --link 也走 runV1File：m 与 x 共用一条「解析/脱糖 → 链接」路径，
    // 打印完报告就在 runV1Parsed 里提前返回，不进入 prepare / 渲染。

    if (opt.selftestV1) return v1::runSelfTest();
    if (opt.selftestX) return runSelfTestX();
    if (opt.checkFixtures) return runCheckFixtures(opt, theme);
    if (opt.checkFixturesX) return runCheckFixturesX(opt, theme);

    // 编辑器（第 3 步）：读 / 改 / 截图都走 v1 前端（和播放器、导出同一个入口）。
    const bool editorMode = opt.edit || !opt.editorShot.empty() || opt.editorSelfTest;
    if (editorMode) {
        EditorOptions eop;
        eop.sceneFile = opt.sceneFile;
        // 编辑器和出图 / 播放器用**同一个**主题：预览里看到的颜色就是导出时的颜色
        // （以前编辑器默认 paper、出图默认 deep，同一个场景在编辑器里是深红、导出是橙，
        //   看上去像 bug）。想要浅色工具窗口就显式 --theme paper —— 那也意味着导出用 paper。
        eop.theme = opt.theme;
        eop.fps = opt.fps;
        eop.width = std::min(std::max(opt.width, 900), 1600);
        eop.height = std::min(std::max(opt.height, 560), 900);
        eop.tab = opt.editorTab;
        eop.openValue = opt.editorOpen;
        eop.zoom = opt.editorZoom;
        eop.views = opt.editorView;
        eop.caret = opt.editorCaret;
        eop.selection = opt.editorSelect;
        eop.complete = opt.editorComplete;
        eop.ime = opt.editorIme;
        eop.command = opt.editorCmd;
        if (opt.editorSelfTest) {
            std::string error;
            if (!runEditorSelfTest(eop, error)) {
                std::printf("%s\n", error.c_str());
                return 1;
            }
            return 0;
        }
        if (!opt.editorShot.empty()) {
            std::string error;
            const long long frame = opt.haveFrame ? opt.frame : 0;
            if (!renderEditorShot(eop, frame, toWide(opt.editorShot), error)) {
                std::printf("%s\n", error.c_str());
                return 1;
            }
            std::printf("写出 %s（编辑器界面，%lld 帧）\n", opt.editorShot.c_str(), frame);
            return 0;
        }
        return runEditor(eop);
    }

    // 剩下的一切都要一个场景文件：v1 是唯一前端。
    if (opt.sceneFile.empty()) {
        std::printf("错误：要一个场景文件（.mfscene）。内置场景已随迁移退休。\n");
        return 1;
    }
    return runV1(opt, theme);
}

}  // namespace mf
