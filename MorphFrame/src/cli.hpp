#pragma once

// ===========================================================================
// cli.hpp —— 命令行参数、交互模式、命令脚本
// ===========================================================================
//
// 三种进入方式，走的是**同一套参数解析和同一个 execute()**：
//
//   1. 带参数：      MorphFrame.exe --frame 120 -o a.png
//   2. 双击启动：    没有参数 → 进交互模式，一行一条命令
//   3. 拖文件进来：  第一个参数是已存在的文件 → 当命令脚本，一行一条命令
//
// 交互模式和脚本文件里能敲的是同一套命令，语法和命令行参数完全一致
// （`--frame 120 -o a.png` 这一整行就是一条命令）。
// ===========================================================================

#include <string>
#include <vector>

namespace mf {

struct Options {
    bool wantHelp = false;
    bool wantVersion = false;

    bool haveFrame = false;
    long long frame = 0;
    bool haveStill = false;
    double still = 0.0;
    double fps = 60.0;

    // 输出分辨率。没写 `--size` 时输出跟场景 `global.canvas` 一样（sizeGiven = false），
    // 写了就按它出图 / 出片：整幅画面等比缩放居中，剩下的边是主题底色。
    int width = 1920;
    int height = 1080;
    bool sizeGiven = false;
    int ssaa = 1;
    int repeat = 1;
    bool software = false;

    // 帧节奏样张：走内置演示，不读场景文件。见 commands.cpp 的 renderPacingCard()。
    bool framePacing = false;

    // 视频 / 序列
    long long frames = -1;  // -1 = 默认 fps*2
    int bitrate = 0;        // 0 = 自动
    std::string pngSeqDir;  // 非空 = 写 PNG 序列到目录

    std::string out;  // 空 = 按模式取默认

    // 外观
    std::string theme = "deep";  // 见 theme.cpp 的三套预设
    // 命令行上到底写没写 --theme。编辑器没写时用自己的默认（paper 纸面底），
    // 和「导出一帧」的默认（deep 深场）是两回事 —— 那两个默认值都是对的。
    bool themeGiven = false;

    // 脚本场景：非空时忽略 --scene，改成「场景文件 → DrawList」这条路。
    std::string sceneFile;   // --scene-file <路径>
    bool checkOnly = false;  // --check：只解析 + 求值第 0 帧，不渲染

    // --ast：按 v1 语法解析场景文件，打印节点树。不链接、不求值、不渲染。
    // `--link` / `--check` 是同一棵树的下一层，三个开关各管一层（解析 / 链接 / 求值）。
    bool ast = false;

    // --link：v1 的链接层。查类型词 / 属性名 / 结构规则，区分"不认识"与"认识但未实现"（§11）。
    bool link = false;

    // --selftest-v1：v1 语法 + 链接 + §5.1 审计的自检（退出码非 0 就是挂了）。
    bool selftestV1 = false;

    // --selftest-x：x 前端（解析 / 脱糖 / 链接）的自检。
    bool selftestX = false;

    // --selftest-cli：命令行层自检（参数校验 / 输出路由），不读场景、不渲染。
    bool selftestCli = false;

    // --desugar：把 .xmfscene 展开成规范 .mfscene，打到 stdout；不链接、不渲染。
    bool desugar = false;

    // --fmt：把 .mfscene 打印成规范格式（x 上也接受，等价于 --desugar 到 m）。
    bool fmt = false;

    // --check-fixtures：跑 scenes\errors 下的夹具（每个文件头部写 `# expect: 文案片段`）。
    bool checkFixtures = false;

    // --check-fixtures-x：跑 scenes\errors-x 下的 x 夹具（同一套头部约定）。
    bool checkFixturesX = false;

    // --check-frames <n>：沿时间轴均匀求值 n 帧（只报错，不渲染）。
    // 补 --check 只看第 0 帧的洞：运行期错误（除零 / NaN）常常只在中间某帧才出现。
    int checkFrames = 0;

    // --play：开预览窗口（第 2 步的播放器）。
    bool play = false;

    // --edit：开编辑器窗口（第 3 步）。和 --play 一样，自己读场景、读失败也开窗。
    bool edit = false;

    // --editor-shot <png>：不开窗口，把编辑器界面离屏渲成一张图（没有 GUI 时验证排版用）。
    std::string editorShot;
    // --editor-selftest：编辑器自检（打字 / 撤销 / 补全 / 未闭合错误，改完文件恢复原样）
    bool editorSelfTest = false;
    std::string editorOpen;  // --editor-open <节点>.<属性>：编辑器截图时把改值框摆出来
    int editorTab = 0;  // --editor-tab <0|1|2>：右侧面板（0 轨道 / 1 节点表 / 2 体检）

    // ---- 编辑器截图/启动时的「摆姿势」参数 ----
    // 截图默认 1.0，开窗默认按 DPI（或上次 :zoom 存下的值）。给一个数就按这个来。
    float editorZoom = 0.0f;
    std::string editorView;      // text,preview,tree,inspector,console
    std::string editorCaret;     // <行>:<列>
    std::string editorSelect;    // <行>:<列>-<行>:<列>：把选区摆出来（验证选区绘制）
    std::string editorComplete;  // 把这段前缀打进文本并弹出补全（验证排版）
    std::string editorIme;       // 把输入法组合串摆成这段文字（验证自绘的组合串）
    std::string editorCmd;       // 截图前先跑一条 `:` 命令

    // --set-key <节点名>.<属性> <序号> <秒>：不改窗口，直接把一个关键帧的时间改掉（写回文件）。
    std::string setKey;
    int setKeyIndex = 0;
    double setKeyTime = 0.0;

    // --set-value <节点>.<属性>[@序号] <文本>：改一个值（常量或关键帧的值），写回文件。
    std::string setValueTarget;
    std::string setValueText;

    // --scrub-check <n>：抖动校验（scene-model §1.1 的那条底线）。
    // 挑 n 帧，先打乱顺序渲一遍、再升序渲一遍，逐帧比像素哈希 —— 有跨帧状态就挂。
    int scrubCheck = 0;
    unsigned int scrubSeed = 12345u;

    // --filmstrip <n>：把 n 帧等距拼成一张联系表（审节奏用，比一帧帧渲快）。
    int filmstrip = 0;

    // 材质强度覆盖：负数 = 用主题自带的，0 = 关掉。
    // 只影响这一次渲染，不改主题定义 —— 方便扫参数。
    float grain = -1.0f;
    float vignette = -1.0f;
    float glow = -1.0f;
};

void printVersion();
void printHelp();

// 解析一组已切分好的参数（不含程序名）。失败返回 false 并写 error。
bool parseArgs(const std::vector<std::string>& args, Options& opt, std::string& error);

// 总调度：带参数 / 拖文件 / 无参数进交互。
int run(const std::vector<std::string>& args);

// --selftest-cli 的实现：参数解析与输出路由的回归，纯文本、不碰文件。
int runCliSelfTest();

// 交互模式（双击启动）。
int runInteractive();

// 逐行执行一个命令文件（拖拽进来的 .txt）。
int runScriptFile(const std::string& pathUtf8);

}  // namespace mf
