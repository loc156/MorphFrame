// ===========================================================================
// cli.cpp —— 参数解析 / 交互模式 / 命令脚本
// ===========================================================================

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <string>
#include <vector>

#include "cli.hpp"
#include "commands.hpp"
#include "text_util.hpp"
#include "theme.hpp"

namespace mf {
namespace {

// 双击启动时在结尾停一下，否则窗口一闪就没了，什么都看不见。
// 从终端里跑（stdin 被重定向或本来就是管道）就不停，免得卡住脚本。
void pauseIfConsole() {
    DWORD mode = 0;
    if (::GetConsoleMode(::GetStdHandle(STD_INPUT_HANDLE), &mode) == 0) return;
    std::printf("\n按回车退出…");
    std::fflush(stdout);
    std::string dummy;
    std::getline(std::cin, dummy);
}

bool needValue(std::size_t i, const std::vector<std::string>& args, const char* name,
               std::string& error) {
    if (i + 1 >= args.size()) {
        error = std::string("参数 ") + name + " 后面缺值";
        return false;
    }
    return true;
}

// 数值参数一律要求「整段都是数字」。以前直接 strtod / strtoll：`--still abc` 会变成 0、
// `--frame 3x` 会变成 3 —— 打错一个字符就悄悄出错的帧，还不报错。
bool parseDoubleArg(const std::string& text, const char* name, double& out, std::string& error) {
    if (text.empty()) {
        error = std::string(name) + " 缺少数值";
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const double value = std::strtod(text.c_str(), &end);
    if (end == text.c_str() || *end != '\0' || errno == ERANGE || !std::isfinite(value)) {
        error = std::string(name) + " 不是合法数字「" + text + "」";
        return false;
    }
    out = value;
    return true;
}

bool parseIntArg(const std::string& text, const char* name, long long& out, std::string& error) {
    if (text.empty()) {
        error = std::string(name) + " 缺少数值";
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const long long value = std::strtoll(text.c_str(), &end, 10);
    if (end == text.c_str() || *end != '\0' || errno == ERANGE) {
        error = std::string(name) + " 不是合法整数「" + text + "」";
        return false;
    }
    out = value;
    return true;
}

// 一条命令的统一入口：交互模式和命令文件都走这里。
// 返回：0 成功 / 1 执行失败 / 2 用法错误 / -1 要求退出。
//
// **一行的内容 = `MorphFrame.exe` 后面那串参数**（不含 exe 本身），三种入口完全一致：
//
//   命令行：  MorphFrame.exe --frame 12 -o a.png
//   提示符：  morphframe> --frame 12 -o a.png
//   命令文件：--frame 12 -o a.png
//
// 另外允许两种行首（都只是让手敲更顺）：
//   · 第一个词是 `.mfscene` 场景文件 → 自动补成 `--scene-file <它>`，和命令行一致
//   · 第一个词是 `render` → 去掉它再解析（等价于不写）
// 提示符自己的词只有：help / ? / version / exit / quit。
//
// 早先的版本在这里另设了一道「只认 render」的闸门，结果把 parseArgs 本来就认识的
// help / version 挡在外面，冒出「不认识的命令：help（试试 help）」这种自己打自己脸的提示。
int dispatchLine(const std::vector<std::string>& tokens) {
    if (tokens.empty()) return 0;

    // 「第一个词是场景文件」这条在三个入口里都成立（命令行 / 提示符 / 命令文件），
    // 所以统一补成 `--scene-file <它>`。放在最后再跑一遍，`render a.mfscene` 也认。
    const auto normalizeBareScene = [](std::vector<std::string>& args) {
        if (!args.empty() && !args[0].empty() && args[0][0] != '-' &&
            isScenePath(args[0])) {
            args.insert(args.begin(), "--scene-file");
        }
    };

    std::vector<std::string> args = tokens;
    if (!args[0].empty() && args[0][0] != '-') {
        const std::string head = lowerAscii(args[0]);
        if (head == "exit" || head == "quit") return -1;
        if (head == "render") {
            args.erase(args.begin());
        } else if (head != "help" && head != "?" && head != "version" &&
                   !isScenePath(args[0])) {
            // 后缀拼错（`a.mfsence`）和"乱敲一个词"不是一回事：前者要给一条能自查的提示，
            // 否则用户只会读成"这软件不认识我的文件"。
            if (looksLikeTypoedScene(tokens[0])) {
                std::printf(
                    "不认识的命令：%s\n"
                    "  这像是个场景文件，但后缀不是 .mfscene / .xmfscene（是不是拼错了？）\n"
                    "  （一行写的是 MorphFrame.exe 后面那串参数，help 看用法）\n",
                    tokens[0].c_str());
            } else {
                std::printf(
                    "不认识的命令：%s（一行写的是 MorphFrame.exe 后面那串参数，help 看用法）\n",
                    tokens[0].c_str());
            }
            return 2;
        }
    }
    normalizeBareScene(args);

    Options opt;
    std::string error;
    if (!parseArgs(args, opt, error)) {
        std::printf("参数错误：%s\n", error.c_str());
        return 2;
    }
    if (opt.wantHelp) {
        printHelp();
        return 0;
    }
    if (opt.wantVersion) {
        printVersion();
        return 0;
    }
    return execute(opt);
}

}  // namespace

void printVersion() {
    std::printf("MorphFrame 1.0.0\n");
    std::printf("  编译器   MSVC %d，__cplusplus = %ld\n", _MSC_VER, static_cast<long>(__cplusplus));
#ifdef _DEBUG
    std::printf("  配置     Debug\n");
#else
    std::printf("  配置     Release\n");
#endif
#if defined(_M_X64)
    std::printf("  架构     x64\n");
#elif defined(_M_IX86)
    std::printf("  架构     x86\n");
#else
    std::printf("  架构     其他\n");
#endif
}

void printHelp() {
    std::printf(
        "用法（三种入口，命令的写法是同一条规矩）：\n"
        "  MorphFrame.exe [选项]            直接执行\n"
        "  MorphFrame.exe 场景.mfscene [选项]  第一个参数直接给场景文件\n"
        "  MorphFrame.exe                   不带参数 → 进交互模式，一行一条命令\n"
        "  MorphFrame.exe 命令.txt           把文件拖到 exe 上 → 逐行执行里面的命令\n"
        "\n"
        "  一行写什么 = MorphFrame.exe 后面那串参数（不含 exe 本身），例如：\n"
        "    命令行：   MorphFrame.exe --frame 12 -o a.png\n"
        "    提示符：   morphframe> --frame 12 -o a.png\n"
        "    命令文件： --frame 12 -o a.png\n"
        "  提示符/命令文件里另外允许两种行首：\n"
        "    scenes\\wave.mfscene --theme paper -o w.png   第一个词是场景文件（同命令行）\n"
        "    render --frame 12 -o a.png                    前缀 render 可省略\n"
        "  提示符自己的词：help / ? / version / exit / quit；# 开头的行是注释。\n"
        "  拖进来的东西（第一个参数是绝对路径）会把「它本身 / 它所在目录」设成工作目录，\n"
        "  所以 -o shots\\a.png 这类相对路径有确定的基准：\n"
        "    拖 .mfscene / .xmfscene = 第 0 帧写同目录 out.png（播放 / 编辑仍用 --play / --edit）；\n"
        "    拖文件夹 = 切到该目录后进交互模式；拖 .txt = 当命令脚本逐行执行。\n"
        "  命令行里第一个参数给文件夹、后面还有参数时，文件夹只当相对路径的基准。\n"
        "\n"
        "取哪一帧（单张图）\n"
        "  --still <秒>      指定时刻（小数秒，例如 3.2）\n"
        "  --frame <n>       指定帧号（整数）\n"
        "  都不给 = 第 0 帧\n"
        "\n"
        "输出\n"
        "  -o, --out <路径>  扩展名决定干什么：\n"
        "                      .png  → 单张图（默认 out.png）\n"
        "                      .mp4  → 视频（配合 --frames）\n"
        "                     其它扩展名直接报错（不会偷偷写成 PNG）\n"
        "  --frames <n>      视频帧数，默认 fps*2（2 秒）\n"
        "  --bitrate <bps>   视频码率，默认按分辨率自动估\n"
        "  --png-seq <目录>  写 PNG 序列（f00000.png ...），给 ffmpeg 之类用\n"
        "  --size <WxH>      输出分辨率：整幅画面等比缩放居中（留边是主题底色），\n"
        "                    不写就跟随场景 global.canvas；视频要求偶数\n"
        "  --fps <n>         帧率，默认 60\n"
        "  --ssaa <n>        超采样 1-4，默认 1（2 = 渲 2 倍再缩回）\n"
        "\n"
        "外观\n"
        "  --scene-file <文件>  用 .mfscene / .xmfscene 场景文件\n"
        "  --check           解析 + 链接 + 第 0 帧求值（查运行期错误与文字盒溢出，不出图）\n"
        "  --ast             按 v1 语法解析场景文件并打印节点树（不链接、不求值、不渲染）\n"
        "  --link            按 v1 语法链接：查类型 / 属性 / 结构规则，区分不认识与未实现\n"
        "  --selftest-v1     v1 语法 + 链接 + §5.1 审计的自检（退出码非 0 就是挂了）\n"
        "  --check-fixtures  跑 scenes\\errors 下的夹具（头部写 `# expect: 文案片段`，缺了就报）\n"
        "  --check-fixtures-x 跑 scenes\\errors-x 下的 x 夹具（同一套 `# expect:` 约定）\n"
        "  --selftest-x      x 前端自检（验收样本：design\\x-layer\\fourier-square.xmfscene）\n"
        "  --selftest-cli    命令行自检：参数校验 / 输出路由（不读场景、不渲染）\n"
        "  --desugar         把 .xmfscene 展开成 .mfscene 打到 stdout（不链接、不渲染）\n"
        "  --fmt             把 .mfscene 打印成规范格式（x 上等价于 --desugar）\n"
        "  --check-frames <n> 沿时间轴均匀求值 n 帧，只报运行期错误（除零 / NaN）\n"
        "  --play            开预览窗口看这个场景（空格播放 / ←→ 逐帧 / T 主题 / R 重读）\n"
        "  --edit            开编辑器（文本编辑器 + 可开关的数据视图 + 控制台）\n"
        "  --editor-shot <png> 不开窗口，把编辑器界面离屏渲成一张图（验证排版用）\n"
        "  --editor-view <列表> 截图/开窗时打开哪些视图（text,preview,tree,inspector,console）\n"
        "  --editor-zoom <n> 界面缩放（1 = 100%%；不给则开窗按 DPI、截图按 1）\n"
        "  --editor-caret <行:列> 把文本光标摆到这儿\n"
        "  --editor-select <行:列-行:列> 把选区摆出来（验证选区绘制）\n"
        "  --editor-complete <前缀> 打一段前缀并弹出补全（验证补全排版）\n"
        "  --editor-cmd <命令> 先跑一条 `:` 命令再截图（例如 --editor-cmd \"view preview on\"）\n"
        "  --editor-selftest 编辑器自检：打字 / 撤销 / 补全 / 未闭合错误（改完文件恢复原样）\n"
        "  --filmstrip <n>   把 n 帧等距拼成一张联系表（审节奏用，写 -o x.png）\n"
        "  --theme <名>      paper / deep / misreg / void，默认 deep\n"
        "  --grain <0..1>    纸纹/颗粒强度（0 = 关，只影响本次渲染）\n"
        "  --vignette <0..1> 暗角强度\n"
        "  --glow <0..1>     中心提亮强度\n"
        "  --no-grain        等同 --grain 0\n"
        "\n"
        "调试\n"
        "  --repeat <n>      同一帧渲 n 次（只写最后一张，量性能）\n"
        "  --scrub-check <n> 抖动校验：挑 n 帧先打乱顺序渲、再升序渲，比像素哈希（§1.1）\n"
        "  --seed <n>        --scrub-check 的随机种子，默认 12345\n"
        "  --software        走 WARP 软件光栅（慢，但不依赖显卡，输出更可复现）\n"
        "  --version         版本与构建信息\n"
        "  --help, -h        这一屏\n"
        "\n"
        "场景文件：.mfscene / .xmfscene；说明见 README 和 docs。\n"
        "库文件：.mfdecl（只能写 let / fn / template），用 use \"x.mfdecl\" 引入。\n"
        "示例：scenes\\hello.mfscene；x 示例：examples\\fourier-square.xmfscene。\n");
}

bool parseArgs(const std::vector<std::string>& args, Options& opt, std::string& error) {
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];

        if (a == "--help" || a == "-h" || a == "help" || a == "?") {
            opt.wantHelp = true;
        } else if (a == "--version" || a == "version") {
            opt.wantVersion = true;
        } else if (a == "--still") {
            if (!needValue(i, args, "--still", error)) return false;
            opt.haveStill = true;
            if (!parseDoubleArg(args[++i], "--still", opt.still, error)) return false;
            if (opt.still < 0.0) {
                error = "--still 不能是负数";
                return false;
            }
        } else if (a == "--frame") {
            if (!needValue(i, args, "--frame", error)) return false;
            opt.haveFrame = true;
            if (!parseIntArg(args[++i], "--frame", opt.frame, error)) return false;
            if (opt.frame < 0) {
                error = "--frame 不能是负数";
                return false;
            }
        } else if (a == "--out" || a == "-o") {
            if (!needValue(i, args, "--out", error)) return false;
            opt.out = args[++i];
        } else if (a == "--frames") {
            if (!needValue(i, args, "--frames", error)) return false;
            if (!parseIntArg(args[++i], "--frames", opt.frames, error)) return false;
        } else if (a == "--bitrate") {
            if (!needValue(i, args, "--bitrate", error)) return false;
            long long bitrate = 0;
            if (!parseIntArg(args[++i], "--bitrate", bitrate, error)) return false;
            if (bitrate < 0 || bitrate > 2000000000LL) {
                error = "--bitrate 要在 0..2000000000 之间（0 = 自动）";
                return false;
            }
            opt.bitrate = static_cast<int>(bitrate);
        } else if (a == "--png-seq") {
            if (!needValue(i, args, "--png-seq", error)) return false;
            opt.pngSeqDir = args[++i];
        } else if (a == "--fps") {
            if (!needValue(i, args, "--fps", error)) return false;
            if (!parseDoubleArg(args[++i], "--fps", opt.fps, error)) return false;
            if (!(opt.fps > 0.0) || opt.fps > 1000.0) {
                error = "--fps 要在 (0, 1000] 之间";
                return false;
            }
        } else if (a == "--frame-pacing") {
            // 帧节奏样张：见 commands.cpp 的 renderPacingCard()。
            opt.framePacing = true;
        } else if (a == "--size") {
            if (!needValue(i, args, "--size", error)) return false;
            const std::string value = args[++i];
            const std::size_t sep = value.find_first_of("xX");
            if (sep == std::string::npos || sep == 0 || sep + 1 >= value.size()) {
                error = "--size 的格式是 WxH，例如 1920x1080";
                return false;
            }
            long long w = 0;
            long long h = 0;
            if (!parseIntArg(value.substr(0, sep), "--size 宽", w, error)) return false;
            if (!parseIntArg(value.substr(sep + 1), "--size 高", h, error)) return false;
            if (w < 16 || w > 8192 || h < 16 || h > 8192) {
                error = "--size 超范围（每边 16..8192）";
                return false;
            }
            opt.width = static_cast<int>(w);
            opt.height = static_cast<int>(h);
            opt.sizeGiven = true;
        } else if (a == "--ssaa") {
            if (!needValue(i, args, "--ssaa", error)) return false;
            long long value = 0;
            if (!parseIntArg(args[++i], "--ssaa", value, error)) return false;
            if (value < 1 || value > 4) {
                error = "--ssaa 只能是 1..4";
                return false;
            }
            opt.ssaa = static_cast<int>(value);
        } else if (a == "--repeat") {
            if (!needValue(i, args, "--repeat", error)) return false;
            long long value = 0;
            if (!parseIntArg(args[++i], "--repeat", value, error)) return false;
            if (value < 1 || value > 10000) {
                error = "--repeat 只能是 1..10000";
                return false;
            }
            opt.repeat = static_cast<int>(value);
        } else if (a == "--software") {
            opt.software = true;
        } else if (a == "--scene") {
            error = "--scene 已移除；请用 --scene-file <场景文件>";
            return false;
        } else if (a == "--scene-file") {
            if (!needValue(i, args, "--scene-file", error)) return false;
            opt.sceneFile = args[++i];
        } else if (a == "--check") {
            opt.checkOnly = true;
        } else if (a == "--ast") {
            opt.ast = true;
        } else if (a == "--link") {
            opt.link = true;
        } else if (a == "--check-fixtures") {
            opt.checkFixtures = true;
        } else if (a == "--check-fixtures-x") {
            opt.checkFixturesX = true;
        } else if (a == "--selftest-v1") {
            opt.selftestV1 = true;
        } else if (a == "--selftest-cli") {
            opt.selftestCli = true;
        } else if (a == "--selftest-x") {
            opt.selftestX = true;
        } else if (a == "--desugar") {
            opt.desugar = true;
        } else if (a == "--fmt") {
            opt.fmt = true;
        } else if (a == "--check-frames") {
            if (!needValue(i, args, "--check-frames", error)) return false;
            long long value = 0;
            if (!parseIntArg(args[++i], "--check-frames", value, error)) return false;
            if (value < 1 || value > 10000) {
                error = "--check-frames 只能是 1..10000";
                return false;
            }
            opt.checkFrames = static_cast<int>(value);
        } else if (a == "--play") {
            opt.play = true;
        } else if (a == "--edit") {
            opt.edit = true;
        } else if (a == "--editor-open") {
            if (!needValue(i, args, "--editor-open", error)) return false;
            opt.editorOpen = args[++i];
        } else if (a == "--set-value") {
            if (!needValue(i, args, "--set-value", error)) return false;
            opt.setValueTarget = args[++i];
            if (!needValue(i, args, "--set-value", error)) return false;
            opt.setValueText = args[++i];
        } else if (a == "--set-key") {
            if (!needValue(i, args, "--set-key", error)) return false;
            opt.setKey = args[++i];
            if (!needValue(i, args, "--set-key", error)) return false;
            long long index = 0;
            if (!parseIntArg(args[++i], "--set-key 序号", index, error)) return false;
            if (index < 0 || index > 100000) {
                error = "--set-key 的序号要在 0..100000 之间";
                return false;
            }
            opt.setKeyIndex = static_cast<int>(index);
            if (!needValue(i, args, "--set-key", error)) return false;
            if (!parseDoubleArg(args[++i], "--set-key 时间", opt.setKeyTime, error)) return false;
        } else if (a == "--editor-tab") {
            if (!needValue(i, args, "--editor-tab", error)) return false;
            long long value = 0;
            if (!parseIntArg(args[++i], "--editor-tab", value, error)) return false;
            if (value < 0 || value > 2) {
                error = "--editor-tab 只能是 0 / 1 / 2";
                return false;
            }
            opt.editorTab = static_cast<int>(value);
        } else if (a == "--editor-selftest") {
            opt.editorSelfTest = true;
        } else if (a == "--editor-zoom") {
            if (!needValue(i, args, "--editor-zoom", error)) return false;
            double value = 0.0;
            if (!parseDoubleArg(args[++i], "--editor-zoom", value, error)) return false;
            if (!(value > 0.0) || value > 10.0) {
                error = "--editor-zoom 要在 (0, 10] 之间";
                return false;
            }
            opt.editorZoom = static_cast<float>(value);
        } else if (a == "--editor-view") {
            if (!needValue(i, args, "--editor-view", error)) return false;
            opt.editorView = args[++i];
        } else if (a == "--editor-caret") {
            if (!needValue(i, args, "--editor-caret", error)) return false;
            opt.editorCaret = args[++i];
        } else if (a == "--editor-select") {
            if (!needValue(i, args, "--editor-select", error)) return false;
            opt.editorSelect = args[++i];
        } else if (a == "--editor-ime") {
            if (!needValue(i, args, "--editor-ime", error)) return false;
            opt.editorIme = args[++i];
        } else if (a == "--editor-complete") {
            if (!needValue(i, args, "--editor-complete", error)) return false;
            opt.editorComplete = args[++i];
        } else if (a == "--editor-cmd") {
            if (!needValue(i, args, "--editor-cmd", error)) return false;
            opt.editorCmd = args[++i];
        } else if (a == "--editor-shot") {
            if (!needValue(i, args, "--editor-shot", error)) return false;
            opt.editorShot = args[++i];
        } else if (a == "--filmstrip") {
            if (!needValue(i, args, "--filmstrip", error)) return false;
            long long value = 0;
            if (!parseIntArg(args[++i], "--filmstrip", value, error)) return false;
            if (value < 1 || value > 64) {
                error = "--filmstrip 只能是 1..64";
                return false;
            }
            opt.filmstrip = static_cast<int>(value);
        } else if (a == "--scrub-check") {
            if (!needValue(i, args, "--scrub-check", error)) return false;
            long long value = 0;
            if (!parseIntArg(args[++i], "--scrub-check", value, error)) return false;
            if (value < 1 || value > 1000) {
                error = "--scrub-check 只能是 1..1000";
                return false;
            }
            opt.scrubCheck = static_cast<int>(value);
        } else if (a == "--seed") {
            if (!needValue(i, args, "--seed", error)) return false;
            long long value = 0;
            if (!parseIntArg(args[++i], "--seed", value, error)) return false;
            if (value < 0 || value > 4294967295LL) {
                error = "--seed 要在 0..4294967295 之间";
                return false;
            }
            opt.scrubSeed = static_cast<unsigned int>(value);
        } else if (a == "--theme") {
            if (!needValue(i, args, "--theme", error)) return false;
            opt.theme = args[++i];
            opt.themeGiven = true;
        } else if (a == "--grain") {
            if (!needValue(i, args, "--grain", error)) return false;
            double value = 0.0;
            if (!parseDoubleArg(args[++i], "--grain", value, error)) return false;
            opt.grain = static_cast<float>(value);
        } else if (a == "--vignette") {
            if (!needValue(i, args, "--vignette", error)) return false;
            double value = 0.0;
            if (!parseDoubleArg(args[++i], "--vignette", value, error)) return false;
            opt.vignette = static_cast<float>(value);
        } else if (a == "--glow") {
            if (!needValue(i, args, "--glow", error)) return false;
            double value = 0.0;
            if (!parseDoubleArg(args[++i], "--glow", value, error)) return false;
            opt.glow = static_cast<float>(value);
        } else if (a == "--no-grain") {
            opt.grain = 0.0f;
        } else {
            error = "不认识的参数「" + a + "」";
            return false;
        }
    }

    if (opt.width < 16 || opt.width > 8192 || opt.height < 16 || opt.height > 8192) {
        error = "--size 超范围（每边 16..8192）";
        return false;
    }
    if (opt.ssaa < 1 || opt.ssaa > 4) {
        error = "--ssaa 只能是 1..4";
        return false;
    }
    if (opt.repeat < 1 || opt.repeat > 10000) {
        error = "--repeat 只能是 1..10000";
        return false;
    }
    if (opt.frames > 1000000) {
        error = "--frames 太大了";
        return false;
    }
    if (opt.scrubCheck < 0 || opt.scrubCheck > 1000) {
        error = "--scrub-check 只能是 1..1000";
        return false;
    }
    if (opt.checkFrames < 0 || opt.checkFrames > 10000) {
        error = "--check-frames 只能是 1..10000";
        return false;
    }
    if (opt.filmstrip < 0 || opt.filmstrip > 64) {
        error = "--filmstrip 只能是 1..64";
        return false;
    }
    if (findTheme(opt.theme) == nullptr) {
        error = "--theme 不认识「" + opt.theme + "」，可选：" + themeNameList();
        return false;
    }
    const auto badRange = [](float v) { return v > 1.0f || (v < 0.0f && v != -1.0f); };
    if (badRange(opt.grain) || badRange(opt.vignette) || badRange(opt.glow)) {
        error = "--grain / --vignette / --glow 的范围是 0..1";
        return false;
    }
    if (opt.checkOnly && opt.sceneFile.empty() && !opt.framePacing) {
        error = "--check 要配合 --scene-file 用（它查的是场景文件，不是内置场景）";
        return false;
    }
    if (opt.ast && opt.sceneFile.empty() && !opt.framePacing) {
        error = "--ast 要配合 --scene-file 用（它解析的是场景文件，不是内置场景）";
        return false;
    }
    if (opt.link && opt.sceneFile.empty() && !opt.framePacing) {
        error = "--link 要配合 --scene-file 用（它链接的是场景文件，不是内置场景）";
        return false;
    }
    if (opt.desugar && opt.sceneFile.empty() && !opt.framePacing) {
        error = "--desugar 要配合 --scene-file 用（它展开的是 .xmfscene）";
        return false;
    }
    if (opt.fmt && opt.sceneFile.empty() && !opt.framePacing) {
        error = "--fmt 要配合 --scene-file 用（它格式化的是场景文件）";
        return false;
    }
    if (opt.play && opt.sceneFile.empty() && !opt.framePacing) {
        error = "--play 要配合 --scene-file 用（预览窗口看的是场景文件）";
        return false;
    }
    if ((!opt.setKey.empty() || !opt.setValueTarget.empty()) && opt.sceneFile.empty() &&
        !opt.framePacing) {
        error = "--set-key / --set-value 要配合 --scene-file 用（它们改的是场景文件）";
        return false;
    }
    if ((opt.edit || !opt.editorShot.empty()) && opt.sceneFile.empty() && !opt.framePacing) {
        error = "--edit / --editor-shot 要配合 --scene-file 用（编辑器看的是场景文件）";
        return false;
    }
    if (!opt.framePacing && !opt.sceneFile.empty() && !isExistingFile(opt.sceneFile)) {
        error = "找不到场景文件「" + opt.sceneFile + "」";
        return false;
    }
    return true;
}

int run(const std::vector<std::string>& args) {
    if (args.empty()) return runInteractive();

    std::vector<std::string> rest = args;

    // ---- 拖进来的东西决定「工作目录」 ----
    //
    // 从 Explorer 拖到 exe 上时，进程的当前目录**不是**被拖文件所在的目录
    // （常见是 exe 自己的目录，或者 System32）。于是里面的相对路径
    // （-o shots\a.png、--scene-file scenes\x.mfscene）会落在莫名其妙的地方。
    //
    // 规则很简单：第一个参数是**绝对路径**（=拖进来的），就把它（文件夹）
    // 或它所在目录（文件）设成工作目录。手敲的相对路径不动 —— 那是你自己选的目录。
    if (!rest[0].empty() && rest[0][0] != '-' && isAbsolutePath(rest[0])) {
        const bool isDir = isExistingDir(rest[0]);
        std::string base;
        if (isDir) {
            base = rest[0];
        } else if (isExistingFile(rest[0])) {
            base = parentDirOf(rest[0]);
        }
        if (!base.empty() && setCurrentDir(base)) {
            std::printf("工作目录：%s%s\n\n", base.c_str(),
                        isDir ? "" : "（拖进来的文件所在目录）");
            if (isDir) {
                if (rest.size() > 1) {
                    rest.erase(rest.begin());  // 文件夹只用来定基准
                } else {
                    return runInteractive();  // 只拖了一个文件夹 → 就在这个目录里进提示符
                }
            }
        }
    }

    // 场景文件：拖到 exe 上、或者直接写在第一个参数里，都当 --scene-file 用。
    // （后面的参数照常解析，所以 `MorphFrame.exe s.mfscene --theme paper -o a.png` 也能跑。）
    if (!rest[0].empty() && rest[0][0] != '-' && isScenePath(rest[0])) {
        Options opt;
        opt.sceneFile = rest[0];
        std::string error;
        const std::vector<std::string> tail(rest.begin() + 1, rest.end());
        if (!parseArgs(tail, opt, error)) {
            std::printf("参数错误：%s\n\n", error.c_str());
            printHelp();
            return 2;
        }
        if (opt.wantHelp) {
            printVersion();
            std::printf("\n");
            printHelp();
            return 0;
        }
        if (opt.wantVersion) {
            printVersion();
            return 0;
        }
        return execute(opt);
    }

    // 后缀像场景却拼错了（`.mfsence`）：**不要**当命令脚本执行 —— 那会得到一串
    // "不认识的命令：global"，比直接说"后缀拼错了"难懂得多。
    if (!rest[0].empty() && rest[0][0] != '-' && looksLikeTypoedScene(rest[0])) {
        std::printf("打不开「%s」：场景文件的后缀是 .mfscene / .xmfscene（这个后缀看着像拼错了）。\n"
                    "要逐行执行命令请用 .txt 命令脚本。\n",
                    rest[0].c_str());
        return 2;
    }

    // 拖拽：第一个参数是已存在的文件 → 当命令脚本执行
    if (!rest[0].empty() && rest[0][0] != '-' && isExistingFile(rest[0])) {
        return runScriptFile(rest[0]);
    }

    Options opt;
    std::string error;
    if (!parseArgs(rest, opt, error)) {
        std::printf("参数错误：%s\n\n", error.c_str());
        printHelp();
        return 2;
    }
    if (opt.wantHelp) {
        printVersion();
        std::printf("\n");
        printHelp();
        return 0;
    }
    if (opt.wantVersion) {
        printVersion();
        return 0;
    }
    return execute(opt);
}

int runInteractive() {
    printVersion();
    std::printf("交互模式：一行一条命令。\n");
    std::printf("  写的就是命令行里 MorphFrame.exe 后面那串参数，例如 --frame 12 -o a.png\n");
    std::printf("  也可以第一个词直接给场景文件：scenes\\hello.mfscene --play\n");
    std::printf("  help 看全部选项，exit 退出。\n\n");

    std::string line;
    for (;;) {
        std::printf("morphframe> ");
        std::fflush(stdout);
        if (!std::getline(std::cin, line)) {
            std::printf("\n");
            break;
        }

        stripUtf8Bom(line);  // 从别处粘进来的行可能带 BOM
        const std::string t = trim(line);
        if (t.empty() || t[0] == '#') continue;  // 空行和 # 注释，和命令文件同一套规矩

        const int rc = dispatchLine(splitCommandLine(t));
        if (rc < 0) break;
        std::printf("\n");
    }

    std::printf("再见。\n");
    return 0;
}

int runScriptFile(const std::string& pathUtf8) {
    const std::wstring wpath = toWide(pathUtf8);
    std::ifstream in{std::filesystem::path(wpath)};
    if (!in) {
        std::printf("打不开命令文件：%s\n", pathUtf8.c_str());
        pauseIfConsole();
        return 1;
    }

    printVersion();
    std::printf("命令文件：%s\n\n", pathUtf8.c_str());

    int failures = 0;
    int index = 0;
    std::string line;
    while (std::getline(in, line)) {
        ++index;
        stripUtf8Bom(line);
        const std::string t = trim(line);
        if (t.empty() || t[0] == '#') continue;

        const std::vector<std::string> tokens = splitCommandLine(t);
        if (tokens.empty()) continue;

        std::printf("[%d] %s\n", index, t.c_str());
        const int rc = dispatchLine(tokens);
        if (rc < 0) break;
        if (rc != 0) ++failures;
        std::printf("\n");
    }

    if (failures == 0) {
        std::printf("全部完成。\n");
    } else {
        std::printf("有 %d 条命令失败。\n", failures);
    }
    pauseIfConsole();
    return failures == 0 ? 0 : 1;
}

// ===========================================================================
// --selftest-cli：命令行层回归
// ===========================================================================
// 只测「参数怎么理解」和「输出路由」，不读场景、不渲染。正因为便宜，可以把
// `--still abc`、`--size 640y360`、`-o a.jpg` 这些从前会静默通过的坑钉死。
int runCliSelfTest() {
    int checks = 0;
    int failures = 0;
    const auto check = [&](const char* name, bool ok) {
        ++checks;
        if (!ok) {
            std::printf("  FAIL %s\n", name);
            ++failures;
        }
    };
    const auto parse = [](std::initializer_list<const char*> list, Options& opt) {
        std::vector<std::string> args(list.begin(), list.end());
        std::string error;
        return parseArgs(args, opt, error);
    };
    const auto rejects = [&](std::initializer_list<const char*> list) {
        Options opt;
        return !parse(list, opt);
    };

    // ---- 正常路径 ----
    {
        Options opt;
        check("基本参数：--still / --frame / -o",
              parse({"--still", "1.25", "--frame", "3", "-o", "a.png"}, opt) && opt.haveStill &&
                  opt.still == 1.25 && opt.haveFrame && opt.frame == 3 && opt.out == "a.png" &&
                  !opt.sizeGiven);
    }
    {
        Options opt;
        check("--size 解析 + 标记 sizeGiven",
              parse({"--size", "1280x720"}, opt) && opt.width == 1280 && opt.height == 720 &&
                  opt.sizeGiven);
    }
    {
        Options opt;
        check("--size 大写 X / 边界 16x16",
              parse({"--size", "640X360"}, opt) && opt.width == 640 && opt.height == 360 &&
                  parse({"--size", "16x16"}, opt));
    }
    {
        Options opt;
        check("--grain -1 是「用主题默认」的哨兵，不算越界",
              parse({"--grain", "-1"}, opt) && opt.grain == -1.0f);
    }
    {
        // 没有场景文件时 --set-key 会被「要配合 --scene-file」拦下，但值必须先解析出来：
        // 这里断言拦的是场景文件、不是数字，同时确认序号 / 时间已经真读进去了。
        Options opt;
        std::string error;
        std::vector<std::string> args{"--set-key", "card.stack.alpha", "1", "1.5"};
        const bool ok = parseArgs(args, opt, error);
        check("--set-key 的三个值都能解析（只因缺场景文件被拦）",
              !ok && error.find("--scene-file") != std::string::npos && opt.setKey == "card.stack.alpha" &&
                  opt.setKeyIndex == 1 && opt.setKeyTime == 1.5);
    }

    // ---- 该拒绝的 ----
    check("拒绝 --still abc", rejects({"--still", "abc"}));
    check("拒绝 --still 1.2x", rejects({"--still", "1.2x"}));
    check("拒绝 --frame 3x", rejects({"--frame", "3x"}));
    check("拒绝 --frame -3", rejects({"--frame", "-3"}));
    check("拒绝 --frames 2x", rejects({"--frames", "2x"}));
    check("拒绝 --size 640y360", rejects({"--size", "640y360"}));
    check("拒绝 --size 640x360x2", rejects({"--size", "640x360x2"}));
    check("拒绝 --size 0x100", rejects({"--size", "0x100"}));
    check("拒绝 --size 15x100（低于下限）", rejects({"--size", "15x100"}));
    check("拒绝 --fps 0", rejects({"--fps", "0"}));
    check("拒绝 --fps abc", rejects({"--fps", "abc"}));
    check("拒绝 --ssaa 5", rejects({"--ssaa", "5"}));
    check("拒绝 --repeat 0", rejects({"--repeat", "0"}));
    check("拒绝 --filmstrip 0", rejects({"--filmstrip", "0"}));
    check("拒绝 --scrub-check 0", rejects({"--scrub-check", "0"}));
    check("拒绝 --grain 2（超过 1）", rejects({"--grain", "2"}));
    check("拒绝 --grain -0.5（既非默认也非 0..1）", rejects({"--grain", "-0.5"}));
    check("拒绝 --theme nope", rejects({"--theme", "nope"}));
    check("拒绝不认识的参数", rejects({"--nope"}));
    check("拒绝缺值的 --still", rejects({"--still"}));
    check("拒绝 --editor-tab 3", rejects({"--editor-tab", "3"}));
    {
        Options opt;
        std::string error;
        std::vector<std::string> args{"--set-key", "a.b", "x", "1.0"};
        parseArgs(args, opt, error);
        check("--set-key 的序号不是整数时报的是数字错（不是场景文件错）",
              error.find("不是合法整数") != std::string::npos);
    }
    check("拒绝 --check 不带场景文件", rejects({"--check"}));
    check("拒绝 --play 不带场景文件", rejects({"--play"}));

    // ---- 输出路由：扩展名必须和编码一致 ----
    check("a.png 走 PNG", pngOutputPath("a.png"));
    check("a.PNG 也走 PNG（大小写不敏感）", pngOutputPath("a.PNG"));
    check("a.jpg 被拒绝", !pngOutputPath("a.jpg"));
    check("a.jpeg 被拒绝", !pngOutputPath("a.jpeg"));
    check("没有扩展名仍按 PNG 写（老行为）", pngOutputPath("shot"));
    check("目录里的点不算扩展名：shots.v2/a", pngOutputPath("shots.v2/a"));
    check("a. 末尾的点不算扩展名", pngOutputPath("a."));

    // ---- 场景后缀拼错：拖拽 / 交互模式都要给一条能自查的提示 ----
    check("a.mfsence 认成「后缀像拼错的场景」", looksLikeTypoedScene("a.mfsence"));
    check("a.xmfscen 也认", looksLikeTypoedScene("a.xmfscen"));
    check("a.MFSENCE 大小写不敏感", looksLikeTypoedScene("a.MFSENCE"));
    check("a.mfscene 不算（正常场景）", !looksLikeTypoedScene("a.mfscene"));
    check("a.xmfscene 不算", !looksLikeTypoedScene("a.xmfscene"));
    check("notes.txt 不算", !looksLikeTypoedScene("notes.txt"));
    check("没有后缀不算", !looksLikeTypoedScene("scene"));

    std::printf("\n%s：%d 个检查，%d 个失败\n", failures == 0 ? "PASS" : "FAIL", checks,
                failures);
    return failures == 0 ? 0 : 1;
}

}  // namespace mf
