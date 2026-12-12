# MorphFrame 1.0.0

MorphFrame 是一个用文本场景写动画的 Windows 桌面工具：场景文件描述「某一帧长什么样」，
渲染器只负责把这一帧画出来。支持单帧 PNG、MP4、PNG 序列、实时预览和文本编辑器。

场景是**纯函数**：同一帧无论按什么顺序渲染，结果都一样；没有跨帧状态，拖进度条不会改变结果。

## 包里有什么

```text
MorphFrame.exe        主程序
scenes\               v1 场景样例（hello / slice-*）
examples\             x 层样例（fourier-square / template-card）
docs\                 场景语言、x 层、math、编辑器命令
QUICKSTART.md         最短上手
RELEASE-1.0.md        1.0 发布说明与已知限制
LICENSE               MIT
```

`scenes\errors\` 和 `scenes\errors-x\` 是错误夹具，给 `--check-fixtures` /
`--check-fixtures-x` 用，不是教程。

## 运行要求

- Windows 10 / 11 x64；
- Direct2D / DirectWrite（系统自带）；
- 公式使用 Cambria Math（系统字体，缺失时由 DirectWrite 回退）；
- 解压即用，不需要安装器、.NET、Python 或 ffmpeg。

## 快速开始

在解压目录打开 PowerShell：

```powershell
$exe = ".\MorphFrame.exe"

& $exe --version
& $exe --help

# 单帧
& $exe scenes\hello.mfscene --still 1.2 --theme paper -o hello.png

# 视频：时长由场景的 .duration 决定
& $exe scenes\slice-path.mfscene --frames 120 -o clip.mp4

# PNG 序列
& $exe scenes\slice-path.mfscene --frames 6 --png-seq frames\

# x 层
& $exe examples\fourier-square.xmfscene --check
& $exe examples\fourier-square.xmfscene --play
& $exe examples\template-card.xmfscene --edit

# 公式
& $exe scenes\slice-math.mfscene --still 0.5 --theme paper -o math.png
```

## CLI 速查

| 命令 | 作用 |
|---|---|
| `--still <秒>` | 指定时刻出一帧 |
| `--frame <帧>` | 指定帧号出一帧 |
| `--frames <n>` | 写 MP4 |
| `--png-seq <目录>` | 写 PNG 序列 |
| `--size <WxH>` | 输出分辨率：整幅画面等比缩放居中，不写就跟随场景 `global.canvas`（视频要偶数） |
| `--fps <n>` | 帧率，默认 60 |
| `--ssaa <1-4>` | 超采样 |
| `--theme paper\|deep\|misreg\|void` | 主题 |
| `--check` | 解析 + 链接 + 第 0 帧诊断（运行期错误 / 文字盒溢出，不出图） |
| `--check-frames <n>` | 沿时间轴检查运行期错误 |
| `--scrub-check <n>` | 抖动校验（纯函数底线） |
| `--play` | 预览窗口 |
| `--edit` | 编辑器 |
| `--desugar` | 把 `.xmfscene` 展开成 `.mfscene` 打到 stdout |
| `--fmt` | 规范化打印 |
| `--set-value` | 改源码里的一个值 |
| `--set-key` | 挪一个关键帧的时间 |

第一个参数直接给场景文件也可以，拖到 exe 上也可以。

### 拖到 exe 上（最快）

把 `.mfscene` / `.xmfscene` 直接拖到 `MorphFrame.exe` 上：

- Windows 会把文件路径当作第一个参数，等价于 `MorphFrame.exe 场景文件`；
- 工作目录自动切到**场景文件所在目录**；
- 默认渲染第 0 帧，写出同目录的 `out.png`；
- 不会自动打开播放器 / 编辑器；要播放或编辑，仍需命令行加 `--play` / `--edit`。

拖拽一次只能拖一个东西，也不能附带 `--still` / `--frames` 这些开关。三种情况：

- **拖场景文件**：工作目录切到它所在目录，默认出第 0 帧、写同目录 `out.png`；
- **拖文件夹**：工作目录切到该文件夹，然后进交互模式——这是给相对路径定基准的用法，
  提示符里可以写 `scenes\a.mfscene --still 1 -o shots\a.png`；
- **拖普通文本文件**：当命令脚本逐行执行（一行 = `MorphFrame.exe` 后面那串参数）。

命令行里同一条规则：第一个参数是绝对路径就先切工作目录；给的是文件夹且后面还有参数，
就只把它当基准。

## 场景文件

下面是速览，不是完整规格；关键示例已在 1.0 构建上用 `--check` 验证，
完整规则见 `docs\scene-v1.md`。v1 所有属性统一用 `=`，不是 `:`。

### 基本形状

```text
global {
  .canvas = (960, 540)
  .duration = 2
}

group stage {
  .place.at = (480, 270)

  rect card {
    .place.size = (300, 180)
    .radius = 16
    .paint.color = bgAlt
    .paint.stroke = fgDim
    .paint.width = 1
  }

  text title {
    .place.at = (0, -40)
    .type.fontSize = 36
    .type.align = center
    .text = "Hello"
    .paint.color = fg
  }
}
```

`#` 到行尾是注释。节点名在同一个场景里必须唯一；`group` 可以嵌套。
`rect.radius` 是矩形特有的圆角半径，不是 `place.*` 的通用属性。

### 节点类型

| 类型 | 用途 |
|---|---|
| `global` | 画布尺寸与时长，必须是常量 |
| `group` | 变换、alpha、clip 的容器 |
| `rect` | 矩形 / 圆角矩形（`.radius`） |
| `ellipse` | 椭圆 / 圆 |
| `line` | 两点线段，支持箭头和进度裁剪 |
| `path` | 点表 / 点函数生成的折线、平滑曲线、闭合块 |
| `text` | 文字、动态模板 |
| `math` | 窄范围公式排版 |

### 常用属性

| 组 | 属性 |
|---|---|
| `place.*` | `at`、`size`、`pivot`、`rot`、`scale`；`line` 用 `from` / `to` |
| `paint.*` | `color`、`stroke`、`width`、`cap`、`join`、`dash`、`dashOffset`、`arrow`、`arrowSize`、`progress` |
| `paint.*` 渐变 | `gradient`、`gradientFrom`、`gradientTo`、`gradientCenter`、`gradientRadius`、`gradientUnits` |
| `stack.*` | `alpha`、`visible`、`layer`、`z`、`clip`、`blur` |
| `type.*` | `font`、`fontSize`、`lineHeight`、`align`、`valign`、`anchor`、`lines` |
| 节点特有 | `rect.radius`；`line` 的 `place.from` / `place.to`；`path` 的 `points` / `count` + `point` / `closed` / `smooth` / `tension`；`text` 的 `text` / `format` / `value.<名字>`；`math` 的 `formula` |

颜色可以用 `fg`、`fgDim`、`bg`、`bgAlt`、`accent`、`accent2`，也可以写
`rgba(r, g, b, a)` 或 `mix(a, b, u)`。`rot` 的单位是弧度。

### 动画：帧表

```text
rect box {
  .place.at = { @0 (0, 0); @1 (300, 0) easeOut; }
  .paint.color = { @0 fg; @2 accent; }
  .stack.alpha = { @0 0; @0.5 1; }
}
```

- 每个键是 `@时间 值`，表尾必须有分号；
- 时间必须是数字字面量，或 `@(表达式)`；
- 缓动可选：`linear`、`easeIn`、`easeOut`、`easeInOut`；
- 同一个属性只能有一条轨道；重复定义会报错。

### 表达式

表达式里可以读 `t`（秒）、`frame`、`fps`、`pi`、`tau`、`e`，例如：

```text
ellipse dot {
  .place.at = (200 + 60 * cos(tau * t / 4), 300)
  .place.size = (46, 46)
  .paint.color = if(t < 2, accent, fgDim)
}
```

颜色可以作为表达式结果：`if` 两个分支都是颜色，`mix` / `fade` 也返回颜色。
向量分量本身是表达式，直接写在括号里；只需要在整个属性前写一个 `=`，
不需要给每个分量再加 `=`。

常用函数：`sin`、`cos`、`tan`、`sqrt`、`abs`、`min`、`max`、`clamp`、`lerp`、
`smoothstep`、`mix`、`fade`、`if`。`if` 是惰性的，适合写除零守卫。

### 文字

```text
text readout {
  .place.at = (0, 200)
  .format = "t = {t:.2f}s，帧 {frame}"
  .type.fontSize = 24
  .paint.color = fg
}
```

- `.text` 是固定字符串；
- `.format` 配合 `.value.<名字>` 做动态模板；
- 字符串转义只有 `\"`、`\\`、`\n`；
- 字体别名：`body`、`mono` 由主题决定。

### 点表与点函数

```text
path wave {
  .points = [ (0, 0), (120, -70), (240, 60), (360, -40) ]
  .smooth = on
  .tension = 0.5
  .paint.stroke = accent
  .paint.width = 3
  .paint.arrow = end
}
```

`points` 和 `count` + `point` 互斥；点函数里可以用 `i` / `u`。

### 公式

```text
math formula {
  .place.at = (60, 80)
  .formula = "frac(1, 2) + sqrt(x) + x^2"
  .paint.color = fg
  .type.fontSize = 32
}
```

`math` 是窄范围排版：分数、上下标、根号、`∫` / `∑` / `∏`；详见
`docs\math-v1.md`。

## x 层

`.xmfscene` 是加载期糖：`let`、`fn`、`repeat`、`template` / `inherit`。
它最终会脱糖成 `.mfscene`，运行时没有额外状态。

```text
let cols = 6

repeat cols as i {
  rect bar$i {
    .place.at = (i * 70, 0)
    .place.size = (48, 200)
    .paint.color = accent
  }
}

template card rect (w = 320, c = bgAlt, title = "Card") {
  .place.size = (w, 120)
  .paint.color = c
  rect box { .place.size = (w - 20, 80) .place.at = (10, 20) .paint.color = bgAlt }
  text title { .text = title .paint.color = fg }
}

inherit card back(480) {
  .place.at = (480, 270)
}
```

常用命令：

```powershell
& $exe examples\template-card.xmfscene --check
& $exe examples\template-card.xmfscene --desugar
& $exe examples\template-card.xmfscene --play
& $exe examples\template-card.xmfscene --edit
```

在编辑器里，`repeat` / `template` / `inherit` 生成的属性会标「生成源」：
改的是源模板 / repeat 体 / 实例覆盖，可能影响多个实例。

上面的 x 片段都在 1.0 构建上跑过 `--check`。一行写多个属性是允许的；
模板参数名和子节点名可以相同（`template-card.xmfscene` 就是 `title` 参数 + `text title`）。

编辑器命令完整参考见 `docs\editor.md`。

## 播放器与编辑器

```powershell
& $exe scenes\hello.mfscene --play
& $exe scenes\hello.mfscene --edit
```

- 播放器：空格播放，←→ 逐帧，`T` 切主题，`R` 重读；
- 编辑器：文本即真理，预览按保存后的文本重新脱糖；`:save` / `:reload` 等命令在编辑器里可用；
- `--set-value` / `--set-key` 只改源码里的那一段，改完仍要解析 / 链接通过才写盘。

## 已知限制

- `math` 只做窄范围公式：没有完整 LaTeX、多行、伸缩括号；
- x 生成属性改的是源，不是实例级 override；生成属性不能拖关键帧；
- 节点宏 / 节点引用 / 模板继承模板 / `particles` / `conic` / 三角箭头等未实现；
- 只支持 Windows x64；没有安装器、自动更新；

## 更多文档

- `QUICKSTART.md`：一页命令速查；
- `RELEASE-1.0.md`：发布说明、源码包、验证与许可证；
- `docs\scene-v1.md`：场景语言参考（运行包内就叫这个名字）；
- `docs\x-layer-v1.md`：x 层参考；
- `docs\math-v1.md`：公式语法与排版限制；
- `docs\editor.md`：编辑器命令与快捷键。

## 许可证

MIT，见 `LICENSE`。Copyright (c) 2026 MorphFrame contributors。
