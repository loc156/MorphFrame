# MorphFrame 1.0.0 发布说明

> 发布物：Windows x64 解压即用包（`MorphFrame-1.0.0-win64.zip`）。
> 版本号同时写在 `VERSION` 和 `MorphFrame.exe --version`。

## 1. 这个版本是什么

MorphFrame 是一个用文本场景写动画的桌面工具：场景是「帧号 → DrawList」的纯函数，
支持单帧 PNG、MP4、PNG 序列、实时预览和文本编辑器。

1.0 的范围：

- **v1 场景语言**：`global` / `group` / `rect` / `ellipse` / `line` / `text` /
  `path` / `math`；变换、alpha、clip、blur、渐变、帧表、表达式、点表 / 点函数；
- **x 层**：`let` / 表达式 `fn` / `repeat` / `template` / `inherit` /
  `--desugar` / `--fmt` / `--play` / `--edit` / `--set-value` / `--set-key`；
- **math（窄范围）**：一行公式、分数、上下标、根号、`∫` / `∑` / `∏`，固定 Cambria Math；
- **编辑器**：x 源文本可编辑，预览走脱糖；手写属性可改，生成属性改源。

## 2. 系统要求

- Windows 10 / 11 x64；
- Direct2D / DirectWrite（系统自带）；
- 数学公式需要 Cambria Math（Windows 自带；缺失时由 DirectWrite 回退）；
- 不需要安装器、.NET、Python 或 ffmpeg；MP4 由内置编码路径输出。

## 3. 包内容

```text
MorphFrame-1.0.0-win64\
  MorphFrame.exe
  README.md
  RELEASE-1.0.md
  QUICKSTART.md
  VERSION
  LICENSE
  scenes\
    hello.mfscene
    slice-*.mfscene
    errors\        （v1 错误夹具）
    errors-x\      （x 错误夹具）
  examples\
    fourier-square.xmfscene
    template-card.xmfscene
    fourier-square.mfscene
  docs\
    scene-v1.md
    x-layer-v1.md
    math-v1.md
    editor.md
```

`README.md` 是运行包的使用说明；`docs\` 是四份用户参考；设计过程、源码、
测试夹具的生成脚本不在运行包内。

另外发布 `MorphFrame-1.0.0-src.zip`（`git archive HEAD`）：完整源码、工程文件、
场景、设计文档、`LICENSE`；解压后按第 6 节构建。二进制包和源码包的 SHA256 都在
`SHA256SUMS.txt`。

## 4. 发布验证

发布前已完成：

- v1 自检 189 项、v1 夹具 46 条；
- x 夹具 18 条、x 前端自检 59 项；
- m 编辑器自检 64 项、x 编辑器自检 10 项；
- math 样例、x 样例、傅里叶 x↔m 像素对照；
- Release ↔ Debug 像素对照；
- 干净目录解压冒烟：`--version`、`--help`、单帧、视频、x `--check`、
  两套夹具、`--editor-shot`、`--play`。

运行包内可自己复验：

```powershell
$exe = ".\MorphFrame.exe"
& $exe --version
& $exe scenes\hello.mfscene --still 1.2 -o hello.png
& $exe examples\fourier-square.xmfscene --check
& $exe --check-fixtures
& $exe --check-fixtures-x
```

## 5. 已知限制

- `math` 不是完整 LaTeX：没有多行、伸缩括号、矩阵、`\text` 复杂排版；
- x 生成属性改的是源模板 / repeat 体 / 实例覆盖，可能影响多个实例；
  实例级 override 自动写入、生成属性拖关键帧还没做；
- 节点宏 / 节点引用 / 模板继承模板 / 命名实参 / `particles` / `conic` /
  三角箭头 / 带洞路径仍未实现；
- 只支持 Windows x64；没有安装器、自动更新、崩溃上报。

## 6. 从源码构建

源码包解压后，用 VS 打开 `MorphFrame\MorphFrame.slnx`，选 x64 + Release；
或：

```powershell
msbuild MorphFrame\MorphFrame.slnx /p:Configuration=Release /p:Platform=x64
```

产物在 `MorphFrame\out\x64\Release\MorphFrame.exe`。打包脚本：

```powershell
powershell -ExecutionPolicy Bypass -File tools\package.ps1
```

脚本会同时生成二进制包和 `-src.zip`；源码包要求工作区干净，确保对应一个提交。

## 7. 许可证

MIT License，见根目录 `LICENSE`（Copyright (c) 2026 MorphFrame contributors）。
分发时保留 `LICENSE` 和版权声明即可。

## 8. 第三方组件

发布物没有随包分发第三方源码、库或字体。Direct2D / DirectWrite / Media Foundation
和 Windows SDK 是 Windows 系统组件；`math` 的 Cambria Math 也来自系统字体。
如果以后引入第三方代码，需要单独补 `THIRD_PARTY_NOTICES` 并保留其许可证。
