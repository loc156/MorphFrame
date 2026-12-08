// ===========================================================================
// main.cpp —— 进程入口（只做三件事：设编码、转参数、初始化 COM）
// ===========================================================================
//
// 所有真正的逻辑在 cli.cpp（怎么理解输入）和 commands.cpp（怎么干活）里。
// main 保持这么薄是有意的：以后接上播放窗口（第 2 步）时，这个文件的
// 窗口消息循环会和命令行互不干扰。
//
// 用 wmain 而不是 main：Windows 上 main 的 argv 是系统代码页（中文机器是 GBK），
// 而程序内部一律 UTF-8。用宽字符接参数，路径里带中文才不会变乱码。
// ===========================================================================

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <objbase.h>

#include <cstdio>
#include <string>
#include <vector>

#include "cli.hpp"
#include "text_util.hpp"

namespace {

void setUpConsole() {
    ::SetConsoleOutputCP(CP_UTF8);
    ::SetConsoleCP(CP_UTF8);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    setUpConsole();

    std::vector<std::string> args;
    if (argc > 1) args.reserve(static_cast<std::size_t>(argc - 1));
    for (int i = 1; i < argc; ++i) args.push_back(mf::toUtf8(argv[i]));

    // STA：WIC 文档推荐，D2D 也不挑。整个进程只初始化一次。
    const HRESULT hr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(hr)) {
        std::printf("错误：COM 初始化失败（HRESULT 0x%08lX）\n", static_cast<unsigned long>(hr));
        return 1;
    }

    const int code = mf::run(args);

    ::CoUninitialize();
    return code;
}
