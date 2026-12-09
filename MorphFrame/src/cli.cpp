// ===========================================================================
// cli.cpp —— 参数解析 / 交互模式 / 命令脚本
// ===========================================================================

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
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
            std::printf("不认识的命令：%s（一行写的是 MorphFrame.exe 后面那串参数，help 看用法）\n",
                        tokens[0].c_str());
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
        "  所以 -o shots\\a.png 这类相对路径有确定的基准。\n"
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
        "  --frames <n>      视频帧数，默认 fps*2（2 秒）\n"
        "  --bitrate <bps>   视频码率，默认按分辨率自动估\n"
        "  --png-seq <目录>  写 PNG 序列（f00000.png ...），给 ffmpeg 之类用\n"
        "  --size <WxH>      输出尺寸，默认 1920x1080（视频必须偶数）\n"
        "  --fps <n>         帧率，默认 60\n"
        "  --ssaa <n>        超采样 1-4，默认 1（2 = 渲 2 倍再缩回）\n"
        "\n"
        "外观\n"
        "  --scene <名>      testcard（测试卡，默认）/ poster（示例版式，判断风格用）\n"
        "  --scene-file <文件>  用 .mfscene / .xmfscene 场景文件（和 --scene 二选一）\n"
        "  --check           只解析场景文件 + 链接，不渲染（查语法用）\n"
        "  --ast             按 v1 语法解析场景文件并打印节点树（不链接、不求值、不渲染）\n"
        "  --link            按 v1 语法链接：查类型 / 属性 / 结构规则，区分不认识与未实现\n"
        "  --selftest-v1     v1 语法 + 链接 + §5.1 审计的自检（退出码非 0 就是挂了）\n"
        "  --check-fixtures  跑 scenes\\errors 下的夹具（头部写 `# expect: 文案片段`，缺了就报）\n"
        "  --check-fixtures-x 跑 scenes\\errors-x 下的 x 夹具（同一套 `# expect:` 约定）\n"
        "  --selftest-x      x 前端自检（验收样本：design\\x-layer\\fourier-square.xmfscene）\n"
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
        "场景文件：.mfscene 见 design\\mfscene-v1.md；.xmfscene 见 design\\x-layer-v1.md。\n"
        "示例在 scenes\\hello.mfscene 和 design\\x-layer\\fourier-square.xmfscene。\n");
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
            opt.still = std::strtod(args[++i].c_str(), nullptr);
            if (opt.still < 0.0) {
                error = "--still 不能是负数";
                return false;
            }
        } else if (a == "--frame") {
            if (!needValue(i, args, "--frame", error)) return false;
            opt.haveFrame = true;
            opt.frame = std::strtoll(args[++i].c_str(), nullptr, 10);
            if (opt.frame < 0) {
                error = "--frame 不能是负数";
                return false;
            }
        } else if (a == "--out" || a == "-o") {
            if (!needValue(i, args, "--out", error)) return false;
            opt.out = args[++i];
        } else if (a == "--frames") {
            if (!needValue(i, args, "--frames", error)) return false;
            opt.frames = std::strtoll(args[++i].c_str(), nullptr, 10);
        } else if (a == "--bitrate") {
            if (!needValue(i, args, "--bitrate", error)) return false;
            opt.bitrate = static_cast<int>(std::strtol(args[++i].c_str(), nullptr, 10));
        } else if (a == "--png-seq") {
            if (!needValue(i, args, "--png-seq", error)) return false;
            opt.pngSeqDir = args[++i];
        } else if (a == "--fps") {
            if (!needValue(i, args, "--fps", error)) return false;
            opt.fps = std::strtod(args[++i].c_str(), nullptr);
            if (!(opt.fps > 0.0) || opt.fps > 1000.0) {
                error = "--fps 要在 (0, 1000] 之间";
                return false;
            }
        } else if (a == "--frame-pacing") {
            // 帧节奏样张：见 commands.cpp 的 renderPacingCard()。
            opt.framePacing = true;
        } else if (a == "--size") {
            if (!needValue(i, args, "--size", error)) return false;
            int w = 0;
            int h = 0;
            if (::sscanf_s(args[++i].c_str(), "%dx%d", &w, &h) != 2) {
                error = "--size 的格式是 WxH，例如 1920x1080";
                return false;
            }
            opt.width = w;
            opt.height = h;
        } else if (a == "--ssaa") {
            if (!needValue(i, args, "--ssaa", error)) return false;
            opt.ssaa = static_cast<int>(std::strtol(args[++i].c_str(), nullptr, 10));
        } else if (a == "--repeat") {
            if (!needValue(i, args, "--repeat", error)) return false;
            opt.repeat = static_cast<int>(std::strtol(args[++i].c_str(), nullptr, 10));
        } else if (a == "--software") {
            opt.software = true;
        } else if (a == "--scene") {
            if (!needValue(i, args, "--scene", error)) return false;
            opt.scene = args[++i];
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
        } else if (a == "--selftest-x") {
            opt.selftestX = true;
        } else if (a == "--desugar") {
            opt.desugar = true;
        } else if (a == "--fmt") {
            opt.fmt = true;
        } else if (a == "--check-frames") {
            if (!needValue(i, args, "--check-frames", error)) return false;
            opt.checkFrames = static_cast<int>(std::strtol(args[++i].c_str(), nullptr, 10));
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
            opt.setKeyIndex = static_cast<int>(std::strtol(args[++i].c_str(), nullptr, 10));
            if (!needValue(i, args, "--set-key", error)) return false;
            opt.setKeyTime = std::strtod(args[++i].c_str(), nullptr);
        } else if (a == "--editor-tab") {
            if (!needValue(i, args, "--editor-tab", error)) return false;
            opt.editorTab = static_cast<int>(std::strtol(args[++i].c_str(), nullptr, 10));
        } else if (a == "--editor-selftest") {
            opt.editorSelfTest = true;
        } else if (a == "--editor-zoom") {
            if (!needValue(i, args, "--editor-zoom", error)) return false;
            opt.editorZoom = static_cast<float>(std::strtod(args[++i].c_str(), nullptr));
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
            opt.filmstrip = static_cast<int>(std::strtol(args[++i].c_str(), nullptr, 10));
        } else if (a == "--scrub-check") {
            if (!needValue(i, args, "--scrub-check", error)) return false;
            opt.scrubCheck = static_cast<int>(std::strtol(args[++i].c_str(), nullptr, 10));
        } else if (a == "--seed") {
            if (!needValue(i, args, "--seed", error)) return false;
            opt.scrubSeed = static_cast<unsigned int>(std::strtoul(args[++i].c_str(), nullptr, 10));
        } else if (a == "--theme") {
            if (!needValue(i, args, "--theme", error)) return false;
            opt.theme = args[++i];
            opt.themeGiven = true;
        } else if (a == "--grain") {
            if (!needValue(i, args, "--grain", error)) return false;
            opt.grain = static_cast<float>(std::strtod(args[++i].c_str(), nullptr));
        } else if (a == "--vignette") {
            if (!needValue(i, args, "--vignette", error)) return false;
            opt.vignette = static_cast<float>(std::strtod(args[++i].c_str(), nullptr));
        } else if (a == "--glow") {
            if (!needValue(i, args, "--glow", error)) return false;
            opt.glow = static_cast<float>(std::strtod(args[++i].c_str(), nullptr));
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
    if (opt.scene != "testcard" && opt.scene != "poster") {
        error = "--scene 只能是 testcard 或 poster";
        return false;
    }
    if (findTheme(opt.theme) == nullptr) {
        error = "--theme 不认识「" + opt.theme + "」，可选：" + themeNameList();
        return false;
    }
    const auto badRange = [](float v) { return v > 1.0f; };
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
    std::printf("  也可以第一个词直接给场景文件：scenes\\wave.mfscene --play\n");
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

}  // namespace mf
