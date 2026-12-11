# MorphFrame 1.0.0

MorphFrame 是一个用文本场景写动画的 Windows x64 桌面工具：场景是「帧号 → DrawList」的
纯函数，支持单帧 PNG、MP4、PNG 序列、实时预览和文本编辑器。

- v1 场景语言：`.mfscene`，节点、属性、帧表、表达式、分组、文字、路径、公式；
- x 层：`.xmfscene`，`let` / `fn` / `repeat` / `template` / `inherit`，加载期脱糖；
- 窄范围 `math`：分数、上下标、根号、`∫` / `∑` / `∏`；
- 运行包解压即用；源码包可构建。

## 运行

发布包在 GitHub Releases；解压后直接运行：

```powershell
$exe = ".\MorphFrame.exe"
& $exe --version
& $exe scenes\hello.mfscene --still 1.2 --theme paper -o hello.png
& $exe examples\fourier-square.xmfscene --play
```

运行包内的 `README.md` / `QUICKSTART.md` / `docs\` 是给使用者的；
本文件是源码仓库入口。

把 `.mfscene` / `.xmfscene` 拖到 `MorphFrame.exe` 上也能直接跑：等价于以该文件为第一个参数，
默认出第 0 帧并写同目录 `out.png`；播放 / 编辑仍用 `--play` / `--edit`。

## 从源码构建

用 VS 打开 `MorphFrame\MorphFrame.slnx`，选 `x64` + `Release`，F7 编译。
命令行：

```powershell
msbuild MorphFrame\MorphFrame.slnx /p:Configuration=Release /p:Platform=x64
```

产物在 `MorphFrame\out\x64\Release\MorphFrame.exe`。工程使用 `/std:c++20`、
`/utf-8`、`/W4`、`/MP`。

发布打包：

```powershell
powershell -ExecutionPolicy Bypass -File tools\package.ps1
```

脚本生成：

- `release\MorphFrame-1.0.0-win64.zip`：运行包；
- `release\MorphFrame-1.0.0-src.zip`：源码包（`git archive HEAD`，要求工作区干净）；
- `release\SHA256SUMS.txt`：两个包的校验和。

## 仓库结构

```text
MorphFrame\
  MorphFrame.slnx / MorphFrame.vcxproj
  src\
    scene\v1\        v1 词法 / 语法 / 链接 / 求值 / 自检
    scene\x\         x 层脱糖 / 打印 / 编辑器手术
    scene\v1\v1_math.cpp   math 排版
    editor*.cpp      编辑器
    player.cpp       播放器
    render\          Direct2D 渲染 / DrawList
  out\               构建产物（忽略）
scenes\              v1 场景与错误夹具
library\             标准库（.mfdecl 声明文件）+ use 样例
design\              设计记录 / x 样例（开发用）
packaging\           运行包专用的 README 与 docs
tools\package.ps1    发布打包脚本
```

## 文档

- 运行包使用说明：`packaging\README.md`、`packaging\docs\`（含编辑器命令）；
- 发布说明：`RELEASE-1.0.md`、`QUICKSTART.md`;
- 设计记录：`design\mfscene-v1.md`、`design\x-layer-v1.md`、`design\math-v1.md`。

## 测试

```powershell
$exe = ".\MorphFrame\out\x64\Release\MorphFrame.exe"
& $exe --selftest-v1
& $exe --check-fixtures
& $exe --check-fixtures-x
& $exe --selftest-x
& $exe --selftest-cli
& $exe scenes\hello.mfscene --editor-selftest
& $exe design\x-layer\template-card.xmfscene --editor-selftest
```

## 许可证

MIT，见 `LICENSE`。Copyright (c) 2026 MorphFrame contributors。
