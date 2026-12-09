# MorphFrame 场景语言教程

> **v0.2 历史档（2026）**：这份教程讲的是**已经删掉的 v0.2 前端** —— 里面的语法、
> 参数和示例场景都不再生效（`src\scene\scene_*` 的解析器 / 求值器、那批 v0.2 `.mfscene`
> 都随「扔掉 v0.2」一起删了）。留着是因为「从空画布做到一张会动的图」这个过程仍然成立。
> 现行规则：**[`design/mfscene-v1.md`](../design/mfscene-v1.md)**；
> 能写什么、怎么跑：**[`scenes/README.md`](../scenes/README.md)**。

> **这份是教程**：从一张空画布开始，一路做出会动、有标注、有数据的图。
> 规则细节查 [`language-syntax.md`](language-syntax.md)（那是参考手册，不用先读）；
> 语义和「为什么这样设计」查 [`scene-model.md`](scene-model.md)。
>
> 读法：每节都有能直接跑的命令。**跟着敲一遍比读十遍有用。**
> 所有例子按 1920×1080 设计空间写，`--theme paper` 出图。

---

## 0. 三十秒上手

新建 `scenes\my-first.mfscene`：

```
.canvas: (1920, 1080)

text title at (160, 120) text "第一张图" font-size 64 color ink
```

跑：

```powershell
$exe = ".\MorphFrame\out\x64\Release\MorphFrame.exe"
& $exe scenes\my-first.mfscene --theme paper -o out\my-first.png
```

**两个约定先记住：**

1. **坐标系是画布坐标**（左上角是 0,0，y 向下）。`--size 1280x720` 不会改变坐标，
   内容会等比缩放居中 —— 所以场景里永远按 1920×1080 写。
2. **一行一条语句**：节点以类型关键字开头（`text` `rect` `line` …），属性行以 `.` 开头。

`.mfscene` 和 `.xmfscene` 的区别只有一个：**要写 `let` 或 `repeat` 就得用 `.xmfscene`**
（它们是「加载期展开」的语法糖，见 §6、§7）。

---

## 1. 一张图的基本形状

```
.canvas: (1920, 1080)
.duration: 6                     # 秒；不写就取所有关键帧的最晚结束时间

text title   at (160, 120) text "抛物线" font-size 64 color ink
text subtitle at (160, 200) text "y = x²/4" font-size 28 color inkDim font mono

line rule    from (160, 240) to (1760, 240) width hair color inkDim
rect panel   at (1400, 400) size (380, 200) fill surface
roundrect tag at (1400, 400) size (380, 200) radius 16 fill surface
ellipse dot  at (900, 500) size (24, 24) fill accent2
```

**颜色用角色，不写色值**：`bg` / `ink`（主墨色）/ `inkDim`（次要）/ `accent`（强调）/
`accent2`（第二强调）/ `surface`（面板底）。换 `--theme deep` 时它们会各自变成另一套，
场景一行都不用改。要精确色值可以写 `#C0392B`，但那样换主题时它不会跟着变。

**线宽三档**：`hair` / `body` / `heavy`；**字体两种**：`body` / `mono`（数字用 mono 更整齐）。

**一条设计原则**（三套主题共用）：任何一帧最多一个元素用 `accent` —— 颜色只编码「焦点」，
不编码类别。铺满画面都是红的，等于没有焦点。

描边和填色分开：`fill` 是填、`stroke` 是描边（`rect` / `ellipse` 至少要有一个，
否则它什么也不画）；对 `line` 来说颜色叫 `color`。

---

## 2. 让它动：三条路

一切会动的东西都是**某条属性轨道**，没有「动画对象」这一层。属性有三种来源：

| 来源 | 写法 | 适合 |
|---|---|---|
| 常量 | `.alpha: 0.8` | 不动的 |
| 关键帧 | `.alpha: 0 -> 1 @0.5 over 0.8` | 「先讲 A 再讲 B」的节奏 |
| 表达式 | `.alpha: = 0.5 + 0.5 * sin(tau * t)` | 有公式的东西 |

### 关键帧

```
text caption at (160, 800) text "先出现，再淡一点" font-size 32 color ink {
  .alpha {
    0   @0                    # 0 秒起：全透明（第一个关键帧写不写 @0 都行）
    1   @0.6 over 0.8         # 0.6 秒起，用 0.8 秒到 1，然后保持
    0.4 @3                   # 3 秒时淡淡地一跳
  }
}
```

- `over` 是「从这一帧到下一帧走多久」；**瞬间切换写 `over 0`**。
- 一行写完的形态是 `起值 -> 终值 @起始 over 时长`，**`over` 必须写**。
- 缓动：`linear` / `ease-in` / `ease-out` / `ease-in-out`，写在关键帧后面：
  `0 -> 1 @0 over 0.6 ease-out`。
- 轨道范围外是 **clamp**（停在首/尾值），不循环。

### 表达式

表达式**必须以 `=` 开头**（不加 `=` 的话 `200 * cos(t)` 会被当成名字）：

```
ellipse marker at = (960 + 400 * cos(tau * frac(t / 6)), 540 - 300 * sin(tau * frac(t / 6))) size (20, 20) fill accent
text readout at (160, 900) size (600, 60) format "{v:.2f} m" font-size 40 font mono {
  .value: = 6.4 * frac(t / 6)
}
```

变量只有 `t`（秒）/ `frame` / `fps` / `pi` / `tau` / `e`（外加 `curve` 里的 `u`）；
函数 21 个：`sin cos tan abs sign sqrt pow exp log floor ceil round frac clamp min max mod lerp hypot atan2 pick`。

表达式是**纯函数**：没有语句、赋值、循环、自定义函数。除零、`sqrt` 负数、NaN 全部硬错误
（不静默变成 0 —— 那种 bug 在画面上表现成「元素不见了」，比一行报错难查十倍）。

**表达式不参与自动时长**（它一直在变，没有结束时间），所以纯表达式驱动的场景要写
`.duration: 6`。

### 选哪条？

有公式（正弦、抛物线、循环、闪烁）→ 表达式；「先讲 A 再讲 B」→ 关键帧。
不知道选哪个就先写关键帧，时间是显式的，一眼看得出节奏。

---

## 3. 画数学：曲线、坐标、刻度

### `curve`：任意函数曲线

`x` / `y` 是**曲线参数 `u`（0..1）** 的表达式，这两个属性**只能是表达式**：

```
curve para at (0, 0) {
  .x:        = 520 + 600 * u          # 屏幕 x：u 从 0 扫到 1
  .y:        = 840 - 300 * u * u      # 屏幕 y（向下为正）：所以是减
  .samples:  240
  .color:    ink
  .progress: = clamp((t - 0.4) / 1.4, 0, 1)   # 「长」出来
  .cursor:   = clamp((t - 0.4) / 1.4, 0, 1)   # 笔尖就是当前点
}
```

想让曲线整体动，把 `t` 也写进公式：`.x: = 100 * cos(tau * u + t)`。

### `ticks`：刻度 + 数字，一条语句

刻度是等距的短线段，**数字它自己会画**（后端口自动量宽，不用给盒子）：

```
ticks ruler at (240, 560) axis x count 9 step 170 length 20 width body color ink {
  .tick-labels: on
  .tick-gap:   -12            # 负数 = 数字放在尺子**上方**
  .tick-size:  26
  .tick-color: ink
}

# 坐标轴：标签要「真值」而不是序号
ticks y-axis at (360, 420) axis y count 5 step 40 length 8 {
  .tick-labels: on
  .tick-start:  0
  .tick-step:   0.5
  .tick-format: "{v:.1f}"
}
```

`tick-format` 和 `text` 的 `format` 是同一套写法（`{v}` 是这根刻度的值）。
**注意 `ticks` 是沿 +x（或 +y）正方向排的**：y 轴刻度要从上端点开始放，否则会排到画面外。

### 其他封闭节点

- `grid`：规则网格（纸纹、坐标格子），`.step` 是间隔，`alpha` 一般给 0.03~0.10。
- `plot`：内建 `sin` / `cos` 曲线 + 当前点，适合「扫正弦」那种图。
- `math`：公式排版（下一节）。

---

## 4. 标注：贴点、尺寸线、角、公式

### 文字贴点：省掉 `size` + `anchor`

标签最容易出的事是「猜宽度，猜错就压字」。省略 `size`，后端按实测文字宽高画，
再用 `anchor` 说「盒子的哪个点落在 `at` 上」：

```
ellipse dot at (591, 771) size (18, 18) fill accent2      # 圆心在 (600, 780)
text name at (616, 780) text "A(2, 1)" font-size 22 font mono color ink anchor left-middle
text h    at (580, 780) text "h" font-size 22 font mono color ink anchor right-middle
```

`anchor` 九个取值：`left|center|right` × `top|middle|bottom`，写成一个词（`right-middle`）。

### `dim` / `angle`：尺寸线与角弧

```
dim hdim from (600, 780) to (860, 780) label "h" label-gap 16 color inkDim
dim vdim from (760, 200) to (760, 460) gap 34 style arrow label "Δy"
angle right at (760, 460) from (1, 0) to (0, -1) radius 70 label "90°"
```

`gap` 是尺寸线往法线方向偏多少（0 = 就画在两点连线上）；标签自动量宽。
`angle` 的顶点就是节点的 `at`，`from` / `to` 是两条边的**方向向量**，弧取短的那一段。

### `math`：公式

```
math eq at (1180, 108) formula "f(x) = frac(x^2, 4)" font-size 32 color ink
math lim at (60, 580)  formula "lim(h -> 0, frac(f(2 + h) - f(2), h))" font-size 26 color inkDim
```

`frac(a, b)` 真分数、`sqrt(x)` 根号、`x^2` / `a_0` 上下标、`h -> 0` 印成 `h → 0`。
变量排斜体、函数名（`sin` `lim`…）正体、运算符两侧自动留空。
**公式在加载期就解析**，写错了 `--check` 就报，不用等渲染。

---

## 5. 阈值与条件：时间点可以算出来

「h 小于 0.3 的时候整块变红、文案也换掉」是科普片里最常见的叙事。三件事要说清。

### 5.1 换色和换文案本来就是原生的

颜色能做轨道，**文字也能做阶梯轨道**，`over 0` 是真正的瞬间切换：

```
line th from (360, 800) to (1720, 800) width hair dash (8, 8) {
  .color: inkDim -> accent @5.415 over 0        # 越过阈值就亮起来（这个数怎么来的见 5.2）
}

text status at (360, 900) size (1360, 60) font-size 30 color ink {
  .text {
    "h 还很大：割线和切线一眼就能分开" @0
    "h < 0.30：肉眼已经很难分开" @5.415
  }
}
```

不用「把两份画出来再叠 alpha」—— 那是老思路。

### 5.2 `@` 后面可以写常量表达式（推导留在文件里）

阈值时刻通常是**解出来的数**。现在时间位置收**不含 `t` 的常量表达式**，加载期折叠成一个数：

```
let t1 = 1 + 7 * (1 - sqrt(0.3 / 2.2))     # 解 2.2(1-u)² = 0.3 得到的那一刻 ≈ 5.415
.color: ink -> accent @t1 over 0
.alpha: 0 -> 1 @0.9 + 0.12 over 0.3
```

改系数（2.2、7）时 `t1` 自己跟着变 —— 不用再手抄魔法数，也不会「改了系数忘了改时间」。
含 `t` 的写法会报错：时间必须在加载期定下来。

### 5.3 只跟「值」有关的条件用 `pick`

比较运算符 `< <= > >= == !=` 产出**数字 0/1**；`pick(条件, 真值, 假值)` 拿它选值：

```
.alpha: = pick(frac(t / 1) < 0.5, 1, 0)          # 1 秒闪一次（方波）
.alpha: = pick(h < 1, 0, 1)                      # 太小的东西干脆不画
.alpha: = pick(t > 3, 1, 0.3)                    # 3 秒后从不透明跳到 0.3
```

`pick` 只决定**值**，不决定节点在不在 —— 所以它不是语句级 `if`，也不会让
「这一帧有哪些节点」依赖时间。**颜色不能这么写**（颜色不进表达式）：要按数据换色，
仍然得用颜色轨道 + 算好的时间点，或者把两种状态画两遍。

---

## 6. 重复与数据：`repeat`（`.xmfscene`）

7 根柱子、9 个刻度数字、20 根积分条 —— 这类东西以前只能一行行抄。
`.xmfscene` 里的 `repeat` 在**加载期展开**成普通节点：

```
let g = clamp((t - 1.2) / 1.4, 0, 1)          # 生长系数：1.2s 起，1.4s 长到满

repeat [3, 5, 2, 7, 4, 6, 4] as v, i {
  rect b$i at = (420 + 140 * i, 820 - v * 60 * g) size = (90, v * 60 * g) fill inkDim
  text v$i at = (465 + 140 * i, 806 - v * 60 * g) format "{v:.0f}" font-size 22 font mono color ink anchor center-bottom {
    .value: = v
  }
}
```

三种形态：

| 写法 | 含义 |
|---|---|
| `repeat 9 as i { … }` | `i = 0 … 8` |
| `repeat 20 as i { … }` | 同上，次数可以是常量表达式 |
| `repeat [3, 5, 2] as v, i { … }` | 第 k 轮 `v = 列表[k]`、`i = k` |

**四条规则：**

1. **`i` / `v` 是编译期常量**：进表达式时直接换成数字字面量，不是运行时变量。
2. **节点名必须带 `$i`**：`b$i` → `b0`、`b1`…（节点名要全场景唯一；不带会直接报错）。
   生成的名字就是普通名字，将来 `ref b3.at` 指得到。
3. **不能嵌套**，体内也不能写 `.属性` 行（属性写到具体节点上）。
4. 可以写在 `group { … }` 里 —— 想让一整组共享 alpha 时就这么办：

```
group area at (0, 0) {
  .alpha: 0 -> 0.16 @1.8 over 1.0
  repeat 20 as i {
    rect c$i at = (520 + 30 * i, 840 - 300 * pow((2 * i + 1) / 40, 2)) size = (30, 300 * pow((2 * i + 1) / 40, 2)) fill accent
  }
}
```

**展开后的场景和手抄完全一样** —— 所以跳帧、`--scrub-check`、播放器全都不受影响。

---

## 7. 组织：`let`、`group`、图层

### `let`：给公式起名字（`.xmfscene`）

```
let K  = clamp((t - 8) / 6.5, 0, 1)
let xb = 864 - 249.6 * K
let yb = 900 - 30 * pow(4.2 - 2.08 * K, 2)

group point-b at = (xb, yb) { … }
```

- 只能引用**前面**定义的 `let`（结构上排除循环），重名是错误；
- 用的时候要写 `=`：`.alpha: = K`；
- 加载期展开（运行时不认识这些名字），所以它买的是**可维护性**，不是性能。

### `group`

组只有两个作用：**共同变换**和**共同 alpha**。子节点坐标是组的局部坐标：

```
group point {
  .at: = (600 + 40 * sin(t), 780)          # 组动，子节点跟着走（局部坐标）
  ellipse dot  at (-9, -9) size (18, 18) fill accent
  ellipse hole at (-4, -4) size (8, 8) fill bg
  text name    at (14, -18) text "B" font-size 22 font mono color ink anchor left-middle
}
```

`alpha` 是**逐元素相乘**往下传的（父 0.5 × 子 0.5 = 0.25），不是「先合成再乘」。

### 图层与顺序

排序键：**图层 → `z` → 声明顺序**。图层是 `back` / `main` / `front`：

```
grid paper at (120, 60) size (1680, 890) step 48 color inkDim alpha 0.03 layer back
```

同一属性的第二条轨道是**链接期错误** —— 要叠加（基础位移 + 自己的摆动）就套一层 group。

---

## 8. 出图与出片

```powershell
$exe = ".\MorphFrame\out\x64\Release\MorphFrame.exe"

& $exe scenes\my-first.mfscene --check                     # 只查语法 + 求值第 0 帧，最快
& $exe scenes\my-first.mfscene --check-frames 12           # 沿时间轴均匀求值 12 帧
& $exe scenes\my-first.mfscene --theme paper --frame 300 -o out\f300.png
& $exe scenes\my-first.mfscene --theme paper --frames 360 -o out\clip.mp4   # 6 秒 60fps
& $exe scenes\my-first.mfscene --filmstrip 6 -o out\strip.png               # 联系表，审节奏
& $exe scenes\my-first.mfscene --play                      # 开窗看（空格播放 / ←→ 逐帧 / T 换主题 / R 重读）
```

**`--scrub-check 8` 是「进度条能随便拖」的守门人**：挑 8 帧，先打乱顺序渲一遍、再升序渲一遍，
逐帧比像素哈希。任何跨帧状态（缓存、累积、有状态随机数）都会让某一帧对不上。
以后加特性先过它。

> 为什么这条这么重要：场景是**帧号 → 绘制指令表的纯函数**。所以拖到第 1000 帧和第 0 帧
> 同代价、倒放免费、帧与帧可以并行渲。任何「记住上一帧」的写法都会破坏它，别写。

---

## 9. 十个最常见的坑

| 坑 | 症状 / 解法 |
|---|---|
| 表达式漏了 `=` | `.size: (200 * cos(t), 40)` 不会被认成算式 → 写 `.size: = (200 * cos(t), 40)`。报错里会直接提醒 |
| 在 `.mfscene` 里写 `let` / `repeat` | 报「只在 .xmfscene 里能用」→ 改扩展名 |
| 同一个属性写了两条轨道 | 报「重复定义」→ 要叠加就套一层 `group`（父管位移，子管摆动） |
| `{` 后面还有内容 | `{` 必须是**一行最后一个字符**；`}` 独占一行 |
| 文本对齐对不上 | `align` 只在给了 `size` 时有意义；标签贴点用**省略 size + `anchor`** |
| 想按数据换颜色 | 颜色不进表达式 → 颜色轨道 + 算好的时间点，或把两种状态画两遍 |
| 时间写成 `@t / 2` | 时间必须是常量（可以 `@1 + 7 * (1 - sqrt(0.3 / 2.2))`），含 `t` 报错 |
| `repeat` 里的节点名没带 `$i` | 会撞名 → 写成 `b$i` |
| 曲线 `x`/`y` 写成常量或关键帧 | 只能是表达式（`u` 的函数）；要让曲线动就把 `t` 也写进公式 |
| 全角标点 | `，：（）` 不能当语法用；报错会指出是哪个全角符号 |

另外两个非错误、但经常困惑的：

- **`curve` 每帧从零算点集，没有缓存** —— 这正是「拖进度条」成立的原因，嫌慢就减 `.samples`。
- **改了场景看不到变化**：`--play` 里按 `R` 重读文件，不用关窗口。

---

## 10. 从现成样例学

`scenes\` 下每个文件都只讲一件事，改一行重渲一帧就能看出差别：

| 文件 | 看什么 |
|---|---|
| `hello.mfscene` | 最小骨架：分组继承 / 两种轨道形态 / 缓动 / 图层 |
| `poster.mfscene` | 版式：标题 / 公式 / 图表 / 读数面板 / 页脚，判断视觉风格用 |
| `wave.mfscene` | 表达式：圆上的点绕圈 → 右边扫出正弦，投影线 + 实时读数 |
| `freefall.mfscene` | `curve`：参数曲线 + `.progress` 生长 + 速度箭头 |
| `tangent.mfscene` | 第一支成片（20 秒）：割线 → 切线，`dim` / `angle` / 自动量宽标签 |
| `tangent.xmfscene` | 同一支片子用 `let` 重写，和 `.mfscene` 版**逐字节相同** |
| `scenes\probes\p1-ruler.xmfscene` | 刻度尺：`ticks` 的标签、`dim` 量区间 |
| `scenes\probes\p2-follow.xmfscene` | 跟随：group 管点带标签，固定卡片的引线要抄轨道 |
| `scenes\probes\p3-threshold.xmfscene` | 阈值：常量时间 + 颜色轨道 + 文字阶梯 |
| `scenes\probes\p4-area.xmfscene` | 曲线下面积：`repeat` 20 根积分条 + `pick` 关掉太细的 |
| `scenes\probes\p6-bars.xmfscene` | 条形图：`repeat` 值列表驱动 7 根柱子 |

规则细节回到 [`language-syntax.md`](language-syntax.md)：
§3 语句与时间、§4 表达式（含比较与 `pick`）、§5 节点属性表、§7 报错文案、§12 `.xmfscene`。
