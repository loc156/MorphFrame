# MorphFrame 场景语言教程（全量·纯文字）

这本教程的目标只有一个：**从零读完，你会写 MorphFrame 的场景语言，并且知道它没有
哪些东西**。清单式的速查（属性、枚举、函数、内置量、命令行开关）都在
[REFERENCE.md](REFERENCE.md) 里，正文只讲"怎么想、怎么写、哪里会错"。

- 适用版本：1.0（`.mfscene` / `.xmfscene` / `.mfdecl`）
- 需要：Windows 10/11 x64；解压即用，不需要装 .NET / Python / ffmpeg
- 所有示例都是**纯文字**，可以复制进文件直接跑
- 覆盖审计：[COVERAGE.md](COVERAGE.md)（语言表面 8 类型 / 50 属性 / 25 函数 … 逐项对应到课）

目录：

0. 十分钟跑起来
1. 一个矩形，三种动画
2. 颜色与主题角色
3. 坐标与变换
4. 形状与描边
5. `path`：点表与点函数
6. 渐变
7. 分组、层与效果
8. 文字
9. 公式 `math`
10. 表达式、函数与内置量
11. 校验、出图与出片
12. x 层（一）：`let` / `fn` / `repeat`
13. x 层（二）：`template` / `inherit` / `use`
14. 边界、错误与"没有的东西"

---

## 0. 十分钟跑起来

解压发布包，在解压目录打开 PowerShell：

```powershell
$exe = ".\MorphFrame.exe"
& $exe --version
& $exe scenes\hello.mfscene --still 1.2 -o hello.png
```

三种入口：

1. **命令行**：`MorphFrame.exe 场景.mfscene [开关]`；
2. **交互模式**：不带参数启动，一行一条命令（`help` 看全部，`exit` 退出）；
3. **拖拽**：见下。

### 拖拽的三种情况

Windows 会把拖进来的东西当成**第一个参数**，所以规则只有一条：

> **第一个参数是绝对路径时，先把工作目录切到它（文件夹本身，或文件所在目录），
> 之后所有相对路径都以它为基准。**

| 拖什么 | 发生什么 |
|---|---|
| 场景文件（`.mfscene` / `.xmfscene`） | 工作目录 = 它所在目录；以它为首个参数；默认出第 0 帧、写同目录 `out.png`；不会自动开播放器/编辑器（要 `--play` / `--edit`） |
| **文件夹** | 工作目录 = 该文件夹；**没有其他参数时直接进交互模式**，提示符里就在这个目录下执行命令 |
| 普通文本文件（`.txt`） | 工作目录 = 它所在目录；把它当**命令脚本**逐行执行（一行 = exe 后面那串参数） |

拖文件夹就是"**重定向相对路径**"：拖进来的东西没法同时附带 `--still` / `--frames`，
但进了交互模式之后，相对路径的基准已经是那个文件夹了：

```powershell
# 把 scenes 文件夹拖到 MorphFrame.exe 上，然后在提示符里：
morphframe> hello.mfscene --still 1.2 -o shots\hello.png
```

命令行里也吃同一条规则（写脚本时好用）：第一个参数给绝对路径就先切工作目录；
如果给的是文件夹、后面还有参数，就只把它当基准：

```powershell
# 相对路径都在 D:\work 下解析
& $exe D:\work scenes\a.mfscene --still 1 -o shots\a.png
```

最小的场景文件长这样：

```text
global {
  .canvas = (1280, 720)
  .duration = 2
}

rect box {
  .place.size = (240, 120)
  .paint.color = accent
}
```

把它存成 `first.mfscene`，然后：

```powershell
& $exe first.mfscene --check    # 只检查，不出图
& $exe first.mfscene --still 0 -o first.png
```

`--check` 会打印链接报告和画布信息；**有没有错看退出码和诊断**：

- 退出码 0 = 通过；
- 有错时一行一条，格式是 `文件:行:列：错误：文案`，下面用 `^` 指到列；
- "未实现"是另一类：词认识、但这版没做（例如 `particles`），不是拼写错误。

出视频和序列帧：

```powershell
& $exe first.mfscene --frames 60 -o clip.mp4      # 时长由 .duration 定
& $exe first.mfscene --frames 6 --png-seq frames\
```

> 记住一条总规则：**场景是纯函数**。同一帧（同一个 `t` / 帧号）永远画出同一张图，
> 和播放顺序、帧率、机器无关。所以 `--scrub-check` 敢打乱顺序验证、`--frames` 敢多线程地渲。

**练习 0**：把上面的 `first.mfscene` 跑出 PNG；再把 `.paint.color` 改成 `blurple`，看
`--check` 报什么（那是个"不认识的名字"错误）。

---

## 1. 一个矩形，三种动画

这一课只用一个节点 `rect`，把"帧表"讲清楚——它是这门语言里唯一的时间轴。

```text
global {
  .canvas = (1280, 720)
  .duration = 10
}

rect box {
  .place.at = { @3 (760, 220); @5 (900, 380); }
  .place.size = (240, 120)
  .paint.color = accent
  .place.rot = { @6 0; @8 0.35 easeOut; }
  .stack.alpha = { @8 1; @9 0.55; }
}
```

- `global` 只有一个，定 `.canvas`（设计画布，默认 1920×1080）和 `.duration`（秒，默认 2）。
  它自己**不画东西**，只提供坐标系和时长。
- `rect` 至少要 `.place.size` 和一种"墨"（`paint.color` 填充，或 `paint.stroke` 描边）。
  少一样链接期就报错——不会给你一个"看不见的盒子"。
- **盒子默认以 `.place.at` 为中心**：`pivot` 默认取盒子中心。想按左上角摆，写
  `.place.pivot = (0, 0)`；这是新手最常踩的一个坑。
- 帧表 `{ @时间 值; ... }`：两个键之间线性插值；`easeOut` 之类写在**起点键**上。
- 键时间必须递增；同一个时刻写多个键表示瞬间切换（后写的生效）。
- 单键表 `{ @6 on; }` 是错的——只有一个键就等于常量，直接写那个值。
- 键值必须是常量：不能出现 `t` / `frame` / `fps`。时间是数字或 `@(表达式)`。

帧表也能给颜色、向量、数字之外的东西：**枚举是阶跃的**（不会"插值"出一个中间词）。

```text
text label {
  .text = "现在看得见"
  .place.at = (60, 60)
  .paint.color = fg
  .stack.visible = { @0 on; @2 off; @4 on; }
}
```

**练习 1**：

1. 把移动那行改成 `{ @3 (760, 220); @5 (900, 380) easeInOut; }`，比较和默认线性的差别。
2. 让盒子在移动完"弹"一下（提示：叠一张 `.place.scale` 的表）。
3. 把 `.duration` 改成 4，观察 `@6` / `@8` / `@9` 的键是否还在画面上（不在，但场景合法）。

---

## 2. 颜色与主题角色

颜色有两种写法：**角色名**和**算出来的颜色**。

```text
rect panel {
  .place.size = (600, 300)
  .paint.color = bgAlt
  .paint.stroke = fgDim
  .paint.width = 2
}

ellipse dot {
  .place.size = (40, 40)
  .paint.color = rgba(255, 200, 0, 0.8)
}

rect glow {
  .place.size = (200, 200)
  .paint.color = fade(accent, 0.25)
}
```

- 六个角色：`bg`（底）、`bgAlt`（面）、`fg`（主墨）、`fgDim`（次墨）、`accent`、`accent2`。
  它们由**主题**给，场景只写名字：`--theme deep|paper|misreg|void`。
- `rgba(r, g, b, a)`：`r/g/b` 是 0..255（超界夹取），`a` 是 0..1。
- `mix(甲, 乙, u)`：按 u 线性混合两个颜色；`fade(颜色, a)`：把 alpha 乘 a。
- 颜色可以参与 `==` / `!=`（RGBA 精确相等），也可以取分量 `.r` / `.g` / `.b` / `.a`
  （0..1 的数字，例如 `.stack.alpha = accent.r`）；但**不能**加减、不能比大小
  ——那些是语法层直接判定的错，不是"慢慢约定"。
- alpha 是**沿树逐元素相乘**的：组的 `.stack.alpha = 0.5`、节点再 0.5，结果 0.25。

**练习 2**：用 `mix(bg, accent, t / 4)` 做一个 4 秒内从底色渐变到强调色的底板；
再用 `if(t < 2, accent, fgDim)` 让一个小圆点在两秒后"变灰"。

---

## 3. 坐标与变换

一个节点摆在哪里，由 `place.*` 决定。规则可以一句话说完：
**先把盒绕 pivot 缩放、再绕 pivot 旋转、最后把 pivot 挪到 `at` 上。**

```text
rect card {
  .place.at = (640, 360)
  .place.size = (400, 240)
  .place.pivot = (200, 120)      # 盒心（默认就是它）
  .place.rot = { @0 0; @2 0.5; } # 弧度
  .paint.color = accent
}
```

| 属性 | 收什么 | 说明 |
|---|---|---|
| `place.at` | 向量 | 落点；盒的 **pivot 点**落在这里 |
| `place.size` | 向量 | 盒尺寸（`line` 没有它） |
| `place.pivot` | 向量 | 支点，局部坐标；`rect`/`ellipse`/`text` 默认盒心，`group`/`path` 默认 `(0,0)` |
| `place.rot` | 数字 | **弧度**，不是角度 |
| `place.scale` | 数字或向量 | 等比 / 非均匀（负数会翻转） |
| `place.from` / `place.to` | 向量 | 只有 `line` |

- 默认 pivot 在盒心 ⇒ `.place.at` 是**中心**。要按左上角摆，写 `.place.pivot = (0, 0)`。
- `group` 没有 size，所以它的原点就是 `at`：组里的子节点坐标相对于组原点。
- 文字另有一个 `type.anchor`（归一化），它管"盒的哪个点落在 `at` 上"，和 `pivot` 分工不同
  （`anchor` 管**放置**，`pivot` 管**变换支点**）。

```text
group stage {
  .place.at = (640, 360)

  rect body {
    .place.size = (240, 120)     # 组内局部坐标
    .place.pivot = (0, 0)        # 左上角在组原点上
    .radius = 16
    .paint.color = accent
  }
}
```

**练习 3**：让一个 200×120 的矩形绕**左上角**转 30°（提示：`pivot = (0,0)` + `rot`）；
再改成绕右下角转（`pivot = (200, 120)`）。

---

## 4. 形状与描边

### 4.1 三种面形

```text
rect a {
  .place.size = (240, 160)
  .radius = 24                    # 圆角，夹到 min(w,h)/2
  .paint.color = bgAlt
  .paint.stroke = accent
  .paint.width = 4
}

ellipse b {
  .place.size = (160, 160)        # 两分量相等 = 正圆
  .place.at = (400, 200)
  .paint.color = accent
}

line c {
  .place.from = (0, 400)
  .place.to = (640, 400)
  .paint.color = fgDim
  .paint.width = 2
}
```

- `rect` 有 `.radius`（顶层属性，不是 `place.*`）；`ellipse` 没有 `radius`
  （正圆就是 `size` 两分量相等）。
- `line` 只有 `from` / `to`，**只有纯色墨**：它没有填充，所以没有渐变、没有 `color2`。
- 面形（`rect` / `ellipse` / `path`）可以同时有填充和描边，渲染时**先填后描**。

### 4.2 描边的细节

```text
line dashed {
  .place.from = (0, 100)
  .place.to = (600, 100)
  .paint.color = accent
  .paint.width = 6
  .paint.cap = round              # butt / round / square
  .paint.join = round             # miter / round / bevel
  .paint.dash = [18, 12]          # 画 18、空 12，交替
  .paint.dashOffset = 6           # 相位
}
```

- `dash` 也能写成向量 `(18, 12)`；列表必须是**偶数个正数**（画/空交替）。
- 虚线图案是**常量图案**，不能写帧表；想让虚线"流动"就动 `dashOffset`。
- `arrow` / `arrowSize` 只给 `line` 和**开放**的 `path`：`none` / `start` / `end` / `both`；
  `arrowSize` 是倍数（默认 4）。
- `progress`（0..1）让线只画出一段：`line` 从起点长出来，`path` 沿弧长生长。

**练习 4**：画一条 8px、圆头、虚线 `[24, 10]` 的线，让 `dashOffset` 从 0 走到 34
（两秒），做出"虚线在跑"的效果；再给它加一个 `arrow = end`。

---

## 5. `path`：点表与点函数

路径有两种来源，**二选一**：你给点（`points`），或者你给规则（`count` + `point`）。

```text
path wave {
  .points = [ (0, 0), (120, -70), (240, 60), (360, -40) ]
  .smooth = on
  .tension = 0.5
  .closed = off
  .paint.stroke = accent
  .paint.width = 3
}

path ring {
  .count = 48
  .point = (120 * cos(tau * u), 120 * sin(tau * u))
  .closed = on
  .paint.color = fgDim
}
```

- `points` 是**向量列表**；`count` + `point` 是点函数，`u` = `i / (count-1)`，
  `i` 是 0..count-1 的序号。两者同时写会报错，只写一个也报错。
- `count` 要 ≥ 2 的整数。
- `closed`：闭合（闭合后可以用填充，箭头只给开放路径）；`smooth`：平滑（Catmull-Rom）；
  `tension`：平滑张力，默认 0.5。
- `path` 的点是**局部坐标**，所以它没有 `place.size`；`.place.at` 是它的原点。
- `paint.progress` 沿弧长长出路径；在 `path` / `line` 的 `paint.*` 值里还能用两个
  作用域内建值：`len`（总弧长）和 `head`（= len × progress）。于是"虚线跟着生长前端走"
  就是 `.paint.dashOffset = head`。

```text
path circle {
  .count = 64
  .point = (100 * cos(tau * u), 100 * sin(tau * u))
  .closed = on
  .paint.stroke = accent
  .paint.width = 4
  .paint.progress = { @0 0; @2 1; }
  .paint.dash = [10, 8]
  .paint.dashOffset = head
}
```

**练习 5**：用点函数画一个"心跳"（`sin` 叠加），让 `closed = on` 并填充；
再把它改成点表版本，比较两种写法。

---

## 6. 渐变

渐变**只作用于填充**，描边永远是纯色。

```text
rect sky {
  .place.size = (800, 400)
  .paint.gradient = linear
  .paint.gradientFrom = (0, 0)
  .paint.gradientTo = (0, 400)
  .paint.color = accent
  .paint.color2 = bg
}

ellipse light {
  .place.size = (600, 600)
  .paint.gradient = radial
  .paint.gradientCenter = (300, 300)
  .paint.gradientRadius = 300
  .paint.color = accent
  .paint.color2 = bgAlt
}
```

- `paint.gradient` 取值：`none`（默认）/ `linear` / `radial`。写了模式就必须给它需要的几何：
  - `linear`：`gradientFrom` + `gradientTo`；
  - `radial`：`gradientCenter` + `gradientRadius`。
- `paint.color` 是起点色，`paint.color2` 是终点色；没写 `gradient` 却写 `color2` 会报错。
- `gradientUnits`：`object`（默认，单位空间映射到盒子里，非方盒会把圆拉成椭圆）
  或 `user`（直接用局部坐标）。
- 渐变没有 `spreadMethod`（pad/repeat/reflect 不做）；`conic` 是留词，写了报"未实现"。
- 渐变是 sRGB 逐分量插值：红→绿的中点会经过橄榄色，这是已知观感，不是 bug。

**练习 6**：做一个"日落"：上半部分线性渐变、下半部分径向光晕，让光晕中心跟着 `t` 缓慢移动。

---

## 7. 分组、层与效果

`group` 是容器：它没有 `size`（要盒子就放个 `rect`）、没有 `clip` / `blur`
（没有形状，当不了裁剪/模糊的载体）。

```text
group stage {
  .place.at = (640, 360)
  .stack.alpha = { @0 0; @1 1 easeOut; }

  rect plate {
    .place.size = (520, 300)
    .place.pivot = (260, 150)
    .radius = 20
    .paint.color = bgAlt
  }

  text label {
    .text = "一起淡入"
    .place.pivot = (0, 0)
    .place.at = (40, 40)
    .paint.color = fg
  }
}
```

- 子节点共享组的变换和 `stack.alpha`；`stack.visible = off` 会跳过整棵子树。
- **`stack.layer`**：`back` / `main`（默认）/ `front`；**`stack.z`**：同层内的顺序，
  小的先画。排序是全局的（跨组），按 `(layer, z)` 稳定排序。
- **`stack.clip = on`**：把子节点裁到**这个节点自己的形状**里（含圆角，不含描边）。
  载体是"有形状的节点"：`rect` / `ellipse` / `line` / `path`——所以 `group` / `text` / `math`
  没有 `clip`。
- **`stack.blur`**：节点级高斯模糊，单位是**输出像素**，半径越大越糊；用到它的场景会走
  设备上下文后端（`--check` 会提示"含 blur"）。模糊是**先裁后糊**。
- 没有组级离屏合成、没有混合模式（`mask` 也不做）：一个节点要"发光"就画两份，
  一份模糊、一份清晰的叠上去。

```text
rect glow {
  .place.size = (240, 120)
  .place.pivot = (0, 0)
  .paint.color = fade(accent, 0.6)
  .stack.blur = 16
}

rect crisp {
  .place.size = (240, 120)
  .place.pivot = (0, 0)
  .paint.color = accent
  .stack.z = 1
}
```

**练习 7**：做一个 3×3 的网格（9 个 rect），用 `layer` / `z` 让其中一格盖在别的格上；
再给一个 `rect` 加 `clip = on`，让它的子节点只露在圆角内。

---

## 8. 文字

`text` 的内容有两种写法，**二选一**：

- `.text = "字面量"`；
- `.format = "模板"`（配 `.value` 使用）。

```text
text title {
  .text = "Hello\n第二行"
  .place.at = (60, 80)
  .type.fontSize = 36
  .type.align = center
  .paint.color = fg
}
```

- 字符串不能跨行；转义只有 `\"`、`\\`、`\n` 三种。**换行只能写 `\n`**（没有自动折行）。
- `text` / `math` 没有默认色：**必须给 `paint.color`**（文字只有墨，没有描边、没有渐变）。
- `.type.fontSize` 默认 32；`.type.lineHeight` 默认 1.4，行进距恒为 `字号 × lineHeight`
  （第 k 行的 y 可以手算）。
- `.type.align`：`left` / `center` / `right`；`.type.valign`：`top` / `middle` / `bottom`
  （`valign` **必须配 `place.size`**，否则没有作用对象，链接期报错）。
- `.type.anchor`：归一化向量，决定"盒的哪个点落在 `at` 上"（默认 `(0,0)` 左上）。

### 8.1 盒子：给不给 `place.size`

- 给了 `size`：它就是排版盒。文字在盒内按 `align` / `valign` 摆；超出盒子会**裁掉**
  （`--check` 会报"文字盒溢出（第 0 帧实测）"，渲染时不报）。
- 不给 `size`：自动量宽——宽 = 最宽行，高 = 行数 × 行距；并且**不能给 `valign`**。

### 8.2 动态文字

```text
text readout {
  .format = "t = {t:.2f}s  帧 {frame}"
  .place.at = (60, 200)
  .type.fontSize = 24
  .paint.color = accent
}

text scoreBoard {
  .format = "分数 {score}"
  .value.score = 42
  .place.at = (60, 260)
  .type.fontSize = 24
  .paint.color = fg
}
```

- 槽的写法：`{v}` = `.value`；`{名字}` = `.value.名字`；内置的 `{t}` `{frame}` `{fps}` 优先，
  所以 `.value.t` 会和内置冲突（报错）。
- 格式后缀：`{名字:.2f}`、`{分数:d}` 这种 printf 简化版（`f` / `d` / 带宽度）。
- `{{` / `}}` 是字面花括号；落单的 `{` 或 `}` 报错。
- 模板是**常量**：行数不随 `t` 变，所以 `.type.lines` 的上限是静态的。

### 8.3 `type.lines`

只画前 N 行，但**块高按全部行算**——所以逐行出现时下面的行不跳、`anchor` 不抖。
`lines = 0` 一行都不画；越界会被夹取。

```text
text reveal {
  .text = "第一行\n第二行\n第三行"
  .type.lines = { @0 1; @1 2; @2 3; }
  .place.size = (300, 120)
  .paint.color = fg
}
```

**练习 8**：写一个"逐字报告"：用 `format` 显示 `t`、`frame` 和一个小数（两位），
让它的颜色在 2 秒时从 `fg` 变成 `accent`；再把 `type.lines` 做成 1→3 的动画。

---

## 9. 公式 `math`

`math` 是**一行公式**排版器，不是完整 LaTeX。必填 `formula` 和 `paint.color`。

```text
math formula {
  .place.at = (60, 80)
  .formula = "frac(1, 2) + sqrt(x) + x^2"
  .paint.color = fg
  .type.fontSize = 32
}
```

### 9.1 能写什么

| 形状 | 写法 |
|---|---|
| 分数 | `frac(a, b)` 或 `\frac{a}{b}` |
| 上下标 | `x^2`、`x_1`、`x^{2}`、`x_{i+1}`（可以叠在分数、根号、巨算符上） |
| 根号 | `sqrt(x)` 或 `\sqrt{x}`（画出来是三笔 + 上划线，不依赖字体字形） |
| 积分 | `∫_0^1 f(x) dx` 或 `\int_0^1 …`（上下限在右侧） |
| 求和 / 连乘 | `∑_{i=1}^n i`、`∏_{k=1}^n k`（上下限在上下方） |
| 希腊字母 | `\alpha`、`\beta`、`\pi`、`\theta` 等 |
| 函数名 | `sin` `cos` `tan` `log` `ln` `exp` `max` `min` 按正体排；单字母变量按斜体排 |

### 9.2 反斜杠要转义

场景字符串的转义只有 `\"` `\\` `\n`，所以写 `\frac` 要写成 `"\\frac{1}{2}"`；
更省事的做法是用函数形式 `"frac(1, 2)"`。

### 9.3 边界

- 不支持 `place.size`、描边、渐变、子节点；字号 / 锚点 / 位置 / `stack.*` 可用。
- 不做多行公式、伸缩括号 `\left` `\right`、矩阵、完整 LaTeX、`\text` 复杂排版。
- 字体固定 Cambria Math；缺字由系统回退。
- `stack.blur` 会**逐条指令**模糊，不是整块公式合成一次——这是已知限制。

**练习 9**：排一个带上下限的求和 `∑_{i=1}^{n} i^2`，再把它改成积分；观察分数和根号的
基线对齐。

---

## 10. 表达式、函数与内置量

属性值里凡是要数字/向量/颜色的地方，都可以写表达式。表达式是**闭函数**：
只有内置量，没有变量绑定、没有循环、没有递归、没有函数值（那些是 x 层的事）。

### 10.1 值类型与运算符

| 类型 | 写法 |
|---|---|
| 数字 | `42`、`-1.5`、`1E-6`（指数必须大写 `E`，不能 `.5` 开头） |
| 向量 | `(x, y)`；取分量 `.x` / `.y` |
| 颜色 | 角色名、`rgba(...)`、`mix(...)`、`fade(...)`；可取分量 `.r` / `.g` / `.b` / `.a`（0..1） |
| 字符串 | 只在文字属性里；不能运算 |
| 布尔 | 只存在于表达式内部（比较、`and`/`or`/`not`），不能写进属性值 |

- 算术：`+ - * / % ^`；`^` 右结合；幂的优先级高于一元负号（`-2 ^ 2` = `4`）。
- 比较：`< <= > >= == !=`，**不能连写**（`a < b < c` 报错）；颜色只能 `==` / `!=`。
- 逻辑：`and` / `or` 短路，`not`；没有 `&&` / `||` 这类别名。
- `if(条件, 甲, 乙)` 是**惰性**的：只算被选中的分支——所以 `if(t == 0, 10, 1 / t)` 安全。

### 10.2 内置量

| 名字 | 含义 |
|---|---|
| `t` | 当前时刻（秒） |
| `frame` | 当前帧号（`t × fps`） |
| `fps` | 帧率（宿主参数，默认 60） |
| `pi` / `tau` / `e` | 常量 |
| `i` / `u` | 只在 `.point` 的点函数里：序号 0..count-1、归一化序号 |
| `len` / `head` | 只在 `path` / `line` 的 `paint.*` 值里：总弧长、已画长度 |

在别处写 `i` / `u` / `len` / `head` 不是"未定义"，而是会被当成枚举词/不认识的名字报错——
这是刻意的（作用域是语法的一部分）。

### 10.3 函数（25 个）

| 组 | 函数 |
|---|---|
| 数学 | `abs` `sign` `floor` `ceil` `round` `frac` `sqrt` `pow` `exp` `log` `sin` `cos` `tan` `atan2` `hypot` |
| 插值 | `clamp(x, a, b)` `lerp(a, b, u)` `smoothstep(a, b, x)` |
| 颜色 | `rgba(r, g, b, a)` `mix(甲, 乙, u)` `fade(颜色, a)` |
| 其他 | `hash(…)`（确定性伪随机）、`if(条件, 甲, 乙)` |

细节与坑：

- `sqrt(-1)`、`1 / 0` 这类**定义域错误**不会中断渲染：结果是 NaN，同时报一条诊断
  （画面里那一处画不出来，其余照画）。
- `round(2.5) = 3`；`frac(-0.25) = 0.75`（取小数部分，符号跟随）。
- `hash` 是确定性的：同一个输入永远同一个输出，不是"每次不一样"的随机数。
- 函数表是闭的：写了表外的名字（`sincc`）直接报"不认识的函数"。

**练习 10**：写一个"心跳"：`0.5 + 0.5 * sin(tau * t)` 驱动一个圆的半径；
再用 `hash(frame)` 让 10 个点的透明度看起来随机但可复现。

---

## 11. 校验、出图与出片

### 11.1 检查

| 命令 | 做什么 |
|---|---|
| `--check` | 解析 + 链接 + 第 0 帧求值（运行期错误、文字盒溢出），不出图 |
| `--link` | 只查类型 / 属性 / 结构规则，打印报告 |
| `--ast` | 打印节点树（解析层，不链接） |
| `--check-frames N` | 沿时间轴均匀取 N 帧求值，只报运行期错误 |
| `--scrub-check N` | 抖动校验：打乱顺序渲 vs 升序渲，比指令表哈希（验证"纯函数"） |
| `--desugar` / `--fmt` | x → m 展开 / 规范化打印 |

`--check` 是日常最常用的：链接报告 + 画布 + 第 0 帧的诊断。**先把它跑绿再出图**。

### 11.2 出图与出片

```powershell
& $exe scene.mfscene --still 1.2 -o shot.png        # 某一时刻
& $exe scene.mfscene --frame 72 -o shot.png         # 某一帧
& $exe scene.mfscene --frames 120 -o clip.mp4       # 视频（H.264）
& $exe scene.mfscene --frames 6 --png-seq frames\   # PNG 序列
& $exe scene.mfscene --filmstrip 8 -o sheet.png     # 联系表：一屏看节奏
```

- 输出分辨率：默认跟随场景 `global.canvas`；写了 `--size 1280x720` 就按它出，
  整幅画面**等比缩放居中**（多出来的边是主题底色）。视频要求宽高都是偶数。
- `--ssaa 2`：先按 2 倍渲染再缩回，边缘更干净；`--software` 走 WARP 软件光栅
  （更慢，但换机器更可复现）。
- `--bitrate` 不给就按分辨率自动估。
- 扩展名决定输出：`.png` 单图、`.mp4` 视频；**别的扩展名直接报错**（不会偷偷写成 PNG）。

### 11.3 改文件里的一个值

```powershell
& $exe scene.mfscene --set-value card.paint.color accent
& $exe scene.mfscene --set-key card.stack.alpha 1 1.5
```

两条都是"文本手术"：只动源码里对应的那一段，改完仍要**解析 + 链接通过才写盘**，
失败时一个字节都不动。

### 11.4 编辑器

`--edit` 打开编辑器：左边是源码、右边是预览/节点树/数据面板，底部命令栏（`:` 开头）。
双击数据面板里的值可以改值、拖动关键帧可以改时间、`Ctrl+S` 保存。
完整命令见 `docs\editor.md`（发布包里）。

编辑器与出图、播放器用**同一个主题**：不写 `--theme` 时都是 `deep`，所以预览里的颜色
就是导出时的颜色（`accent` 在深色主题是橙、在纸面主题是深红——这是"对比度对"的职责，
不是翻转 bug）。想要浅色工具窗口就 `--edit --theme paper`，这时导出也是 paper。

**练习 11**：给第 1 课的场景跑 `--check`、`--scrub-check 8`、`--check-frames 24`，
比较三者分别能抓到什么问题；再用 `--filmstrip 8` 看节奏。

---

## 12. x 层（一）：`let` / `fn` / `repeat`

x 层（`.xmfscene`）是**加载期糖**：写完会被展开成普通 `.mfscene`，运行时只有 v1。
它的价值是"少写重复"，不是"新运行时"。用 `--desugar` 可以随时看展开结果。

### 12.1 `let`

```text
let gap = 24
let palette = { @0 accent; @2 accent2; }

rect card {
  .place.size = (300 - 2 * gap, 120)
  .paint.color = palette
}
```

- `let` 的名字后面是 `=`；值可以是表达式、帧表、列表。
- 引用时**深拷贝**：帧表 let 被用两次就是两份独立的表，改一份不影响另一份。
- `let` 必须**先定义后使用**（没有前向引用）；名字不能遮蔽内置名。
- 列表 let 的项**只收数字**（这一版），而且不能当普通属性值用——它只给 `repeat` 遍历。
  列表形式的属性值（比如 `.points = [ (0,0), … ]`）是另一回事，直接写在属性上，不能来自 `let`。

### 12.2 `fn`

```text
fn inset(w, d) = w - 2 * d
fn wave(x) = 40 * sin(x * tau)

rect band {
  .place.size = (inset(600, 20), wave(t))
  .paint.color = accent
}
```

- `fn` 是**表达式函数**（宏展开）：只能返回一个值，**不能产生节点**。
- 参数个数必须对上；**`fn` 的参数没有默认值**（默认值只有 `template` 有）；不能递归。
- 想在 x 里复用"一段画面"，用下一课的 `template`，不是 `fn`。

### 12.3 `repeat`

```text
repeat 5 as i {
  rect cell$i {
    .place.at = (i * 120, 0)
    .place.size = (100, 100)
    .place.pivot = (50, 50)
    .paint.color = if(i % 2 == 0, accent, bgAlt)
  }
}

let widths = [40, 80, 120]

repeat widths as w, i {
  rect bar$i {
    .place.at = (i * 60, 0)
    .place.size = (40, w)
    .place.pivot = (20, 0)
    .paint.color = accent
  }
}
```

- 三种形态：`repeat N as i`（计数）、`repeat [..] as v, i`（字面量列表）、
  `repeat 列表let as v, i`（遍历一个数字列表 `let`）。
- **节点名里必须含 `$i`**（展开时替换成下标），否则报错。
- 只能一层（不能嵌套）；`repeat` 体开头可以写局部 `let`，普通节点块里不行。
- 局部 `let` 只能是表达式（不能绑帧表/列表）。

### 12.4 常量上下文

`@` 后面（帧表的时间）和 `over` 后面必须是**常量**：不能出现 `t` / `frame` / `fps`，
也不能引用含它们的 `let` / `fn`。帧表的**值**不受这条限制（可以含 `t`）。

**练习 12**：用 `let` 定一组颜色、用 `fn` 写 `gridX(y)` / `gridY(x)` 两个坐标函数、
用 `repeat` 画 5×5 的网格；最后跑 `--desugar` 看看展开成了什么。

---

## 13. x 层（二）：`template` / `inherit` / `use`

### 13.1 结构模板

```text
template card rect (w = 420, h = 220, c = bgAlt, title = "标题") {
  .place.size = (w, h)
  .radius = 18
  .paint.color = c

  text heading {
    .place.at = (24, 24)
    .place.size = (w - 48, 40)
    .type.fontSize = 28
    .text = title
    .paint.color = fg
  }
}

inherit card back {
  .place.at = (80, 80)
}
```

- `template 名字 基类型 (参数 = 默认值, …) { … }`：模板体 = **属性 + 普通子节点**。
- 模板体里的子节点必须**有名字**；实例化时名字加「实例名_」前缀（`back_heading`）。
- 模板体里不能写 `let` / `fn` / `repeat` / `inherit` / `template`，也不能是 `global`。
- 模板是顶层声明，必须**先定义后 inherit**；模板名不能和 `let` / `fn` 重名。
- 参数是裸名字，在模板体的属性值和子节点表达式里都可见；默认值可以引用前面的参数。

### 13.2 实例化与覆盖

```text
inherit card second (420, 220, bgAlt, "第二个") {
  .place.at = (540, 80)

  # 按模板里的「原名」覆盖子节点属性（实际生成名是 second_heading）
  text heading {
    .text = "按名覆盖"
  }
}
```

- 实参按位置给；`inherit` 的实例名必须写。
- 实例根属性先放，`inherit` 体里的同名属性**替换**（不追加），新属性追加。
- 覆盖子节点：写 `text 原名 { .属性 = … }`；覆盖体只能改属性，**不能新增子节点**，
  也不能改类型（模板里是 `text`，覆盖也得是 `text`）。
- 作用域：模板体看**定义处**的 `let` / `fn` 快照 + 参数；`inherit` 的覆盖属性和子节点
  看**调用处**的 `let` / `fn`，看不到模板参数。

### 13.3 库文件 `use`

把公共的 `let` / `fn` / `template` 放进 `.mfdecl` 文件，入口场景 `use` 它：

```text
# library\code.mfdecl（只能写 let / fn / template）
template codeBlock group(code = "int c = 0;", w = 560, h = 150) {
  .place.pivot = (0, 0)
  rect bg {
    .place.size = (w, h)
    .place.pivot = (0, 0)
    .paint.color = bgAlt
    .radius = 10
  }
  text body {
    .text = code
    .place.at = (20, 16)
    .place.size = (w - 40, h - 32)
    .type.font = mono
    .type.fontSize = 18
    .paint.color = fg
  }
}
```

```text
# 入口场景
use "code.mfdecl"

global { .canvas = (1280, 420) .duration = 1 }
inherit codeBlock demo ("if (c == 0) {\n  return 1;\n}") { .place.at = (40, 40) }
```

- 库文件只能写 `let` / `fn` / `template`；出现节点、`global`、`repeat`、`inherit` 一律报错。
- 路径相对**当前文件**；只收 `.mfdecl`；可以嵌套 `use`，循环会报错。
- 语义是**声明合并**：库里的声明插回 `use` 那一行（依赖在前），所以 `use` 的位置就是
  "这些声明放在哪"。
- 库里的错误报在 `use` 行，消息里写清「库文件「x.mfdecl」第 N 行：…」——
  caret 只能画一份源，这是第一版的取舍。
- `--desugar` 输出的是**合并后**的场景；实例数量、节点前缀都能在展开里看到。

**练习 13**：把练习 12 的网格抽成一个 `template grid(rows, cols, cell)` 放进
`library\`；再写两个入口场景 `use` 它，一个用默认参数、一个按位置传参。

---

## 14. 边界、错误与"没有的东西"

### 14.1 明确不做（写了会报错，不是"没实现"）

- 表达式里：变量绑定 / 赋值 / 循环 / 递归 / 函数值 / 列表；字符串运算；
  颜色算术与比较大小、取颜色分量；`true` / `false` 字面量；`mod()`。
- 文字：自动折行、缩放到盒里（`fit`）、文字描边、文字渐变。
- 分组：组没有 `size`、没有组级离屏合成、没有混合模式、`mask` 不做。
- 描边：不能 inside/outside（只做居中），没有 `miterLimit` 旋钮。
- 渐变：没有 `spreadMethod`（pad/repeat/reflect）。
- 场景级：不读外部文件、不读系统时间、不做交互/事件、不做音频、只支持 Windows x64。

### 14.2 留词 vs 死词

- **留词**（认识但未实现）：`particles`、`gradient = conic`、`arrow = triangle`。
  写了会得到"认识但未实现"的提示，不是拼写错误。
- **死词**（不认识）：`roundrect`、`curve`、`plot`、`grid`、`ticks`、`dim`、`angle`、
  `brace`、`glow`。写了报"不认识的节点类型"，并且会附一句"该用什么替代"。

### 14.3 错误分三层

| 层 | 例子 | 行为 |
|---|---|---|
| 解析 | 少 `}`、字符串跨行、`.5` 开头 | 报 `文件:行:列`，不出图 |
| 链接 | 不认识的属性、缺必需属性、类型不符 | 报文案，不出图 |
| 求值 | 除零、`sqrt(-1)`、NaN | 报诊断，**继续求值**（那一处画不出来，别处照画） |

`--check` 覆盖前两层 + 第 0 帧求值；`--check-frames N` 再沿时间轴扫求值期错误。

### 14.4 十一个最常见的坑

1. **后缀必须是 `.mfscene` / `.xmfscene`**。写成 `.mfsence` 这种不会"尽量打开"：
   交互模式报"不认识的命令"，拖到 exe 上会被当成命令脚本——现在这两种情况都会提示
   "后缀看着像拼错了"。
2. `rect` 默认以 `at` 为中心（`pivot` 默认在盒心），不是左上角。
3. 单键帧表 `{ @6 on; }` 是错的——直接写常量。
4. 文字没有默认色，`text` / `math` 必须给 `paint.color`。
5. `math` 必须给 `formula`。
6. `path` 的 `points` 与 `count + point` 互斥，两个都不给也报错。
7. `line` 只有纯色墨：没有渐变、没有 `color2`。
8. `repeat` 的节点名必须含 `$i`；`repeat` 不能嵌套。
9. `template` 里的子节点必须命名；`inherit` 覆盖不能新增子节点。
10. 库文件（`.mfdecl`）只能写声明；路径相对当前文件。
11. `--size` 是**输出分辨率**，场景布局仍由 `global.canvas` 决定；改了它画面是等比缩放，
    不是重排。

### 14.5 接着去哪

- 查表：[REFERENCE.md](REFERENCE.md)（属性 / 枚举 / 函数 / 内置量 / 命令行）；
- 语法细节：`design\mfscene-v1.md`（规格，面向实现）、`design\x-layer-v1.md`；
- 可运行样例：`scenes\`、`examples\`、`library\demo.xmfscene`、`tutorial\lesson-01.xmfscene`；
- 编辑器和命令：`docs\editor.md`。

**练习 14**：随手写一个错场景（缺颜色、单键表、`points` + `count` 都给、`text` 用
`paint.stroke`），跑 `--check`，把每条诊断翻译成"它违反了哪条规则"。
