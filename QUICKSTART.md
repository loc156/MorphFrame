# MorphFrame 1.0.0 —— Windows x64 快速上手

把整个目录解压到任意位置（路径里有中文也可以），然后在这个目录里打开 PowerShell：

```powershell
$exe = ".\MorphFrame.exe"

# 看帮助 / 版本
& $exe --help
& $exe --version

# 第一张图
& $exe scenes\hello.mfscene --still 1.2 --theme paper -o hello.png

# 公式（窄范围 math）
& $exe scenes\slice-math.mfscene --still 0.5 --theme paper -o math.png

# 2 秒视频 / PNG 序列
& $exe scenes\slice-path.mfscene --frames 120 -o clip.mp4
& $exe scenes\slice-path.mfscene --frames 6 --png-seq frames\

# x 层：脱糖、看片、播放、编辑
& $exe examples\fourier-square.xmfscene --desugar | Out-File -Encoding utf8 fourier.mfscene
& $exe examples\fourier-square.xmfscene --check
& $exe examples\fourier-square.xmfscene --play
& $exe examples\template-card.xmfscene --edit
```

## 拖到 exe 上（最快）

把 `.mfscene` / `.xmfscene` 直接拖到 `MorphFrame.exe` 上：

- 等价于以该文件为第一个参数；
- 工作目录切到文件所在目录；
- 默认出第 0 帧，写同目录的 `out.png`；
- 不自动开播放器 / 编辑器；要预览或编辑，用命令行加 `--play` / `--edit`。

拖拽不能附加 `--still` / `--frames` 等参数；要指定时间或视频还是用命令行。

另外两种拖法：

- **拖文件夹**：工作目录切到该文件夹并进入交互模式——这是给相对路径"重定向"的用法，
  提示符里可以写 `scenes\a.mfscene --still 1 -o shots\a.png`；
- **拖普通文本文件**：当命令脚本逐行执行（一行 = `MorphFrame.exe` 后面那串参数）。

## 常用开关

| 开关 | 作用 |
|---|---|
| `--still <秒>` | 出一帧 PNG |
| `--frame <帧>` | 按帧号出一帧 |
| `--frames <n>` | 出 MP4（时长由 `global.duration` 决定） |
| `--png-seq <目录>` | 出 PNG 序列 |
| `--check` | 解析 + 链接 + 第 0 帧求值（运行期错误 / 文字盒溢出），不出图 |
| `--link` / `--ast` | 链接报告 / 语法树 |
| `--check-frames <n>` | 沿时间轴扫运行期错误 |
| `--scrub-check <n>` | 抖动校验（同一帧换顺序渲染结果不变） |
| `--play` | 预览窗口（空格播放，←→ 逐帧，T 主题，R 重读） |
| `--edit` | 文本编辑器（文本即真理） |
| `--set-value` / `--set-key` | 改一个值 / 挪一个关键帧（只动源码那一段） |
| `--desugar` / `--fmt` | x→m / 规范化打印 |

## 场景文件

- `scenes\*.mfscene`：v1 语法样例（`hello` / `slice-*`）；
- `scenes\errors\`、`scenes\errors-x\`：错误夹具，给 `--check-fixtures` / `--check-fixtures-x` 用；
- `examples\*.xmfscene`：x 层样例（`fourier-square` / `template-card`）；
- `library\*.mfdecl`：标准库（只能写 `let` / `fn` / `template`，用 `use "…mfdecl"` 引入）；
  `library\demo.xmfscene` 是用法样例；
- `examples\fourier-square.mfscene`：上面的 x 样例对应的 m 参考。

## 已知限制（1.0）

- `math` 是窄范围：一行公式、分数、上下标、根号、`∫` / `∑` / `∏`；
  没有完整 LaTeX、没有多行、没有伸缩括号。
- x 生成属性改的是**源**（模板 / repeat 体 / 实例覆盖），改一个可能影响多个实例；
  实例级 override 自动写入还没有；生成属性不能拖关键帧。
- 节点宏 / 节点引用 / 模板继承模板 / `particles` / `conic` / 三角箭头等仍未实现。
- 只支持 Windows x64 + Direct2D；没有安装器，解压即用。

完整说明见 `RELEASE-1.0.md`、`README.md` 和 `docs\`（含 `docs\editor.md`）。
