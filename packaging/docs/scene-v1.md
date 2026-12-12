# `.mfscene` v1 场景语言参考

这是 MorphFrame 1.0 的场景语言用户参考。只描述**能写什么、怎么写**，不记录设计过程。

## 1. 文件与词法

- 扩展名 `.mfscene`；
- `#` 到行尾是注释；
- 字符串用双引号，转义只有 `\"`、`\\`、`\n`，不能跨行；
- 数字可写整数、小数、负号；`pi`、`tau`、`e` 是内建常量；
- 一个文件里节点名必须唯一；`global` 是特殊节点。

## 2. `global`

```text
global {
  .canvas = (1920, 1080)
  .duration = 6
}
```

| 属性 | 类型 | 说明 |
|---|---|---|
| `canvas` | 向量 | 设计画布尺寸，必须常量 |
| `duration` | 数字 | 场景时长（秒），必须常量 |

`global` 可以省略；省略时使用默认画布和时长。`global` 只能有这两个属性。
属性赋值统一用 `=`；`:` 不是 v1 的语法。

## 3. 节点

节点写法：

```text
rect card {
  .place.at = (100, 80)
  .place.size = (300, 180)
  .paint.color = bgAlt
}
```

类型：

| 类型 | 作用 |
|---|---|
| `group` | 容器；子节点共享它的变换、alpha、clip |
| `rect` | 矩形 / 圆角矩形 |
| `ellipse` | 椭圆 / 圆 |
| `line` | 两点线段 |
| `path` | 点表 / 点函数生成的路径 |
| `text` | 文字 |
| `math` | 公式排版 |

`global` 不做绘制，只提供画布和时长。

## 4. 属性分组

属性路径可以多级，例如 `.place.at`。常用分组：

### `place.*`

| 属性 | 收什么 | 说明 |
|---|---|---|
| `at` | 向量 | 位置 |
| `size` | 向量 | 尺寸 |
| `pivot` | 向量 | 变换支点（局部坐标）；盒默认以 `at` 为中心，`pivot` 默认在盒心 |
| `rot` | 数字 | 弧度 |
| `scale` | 数字或向量 | 等比 / 非均匀 |
| `from` / `to` | 向量 | 只给 `line` |
| `radius` | 数字 | 只给 `rect`；圆角半径，夹到 `min(w,h)/2` |

`line` 用 `from` / `to` 代替 `at` / `size`；其余节点用 `at` / `size`。
`radius` 是 `rect` 的顶层属性（`.radius`），不属于 `place.*`。

### `paint.*`

| 属性 | 说明 |
|---|---|
| `color` | 填充色 / 线色 |
| `stroke` / `width` | 描边色 / 线宽 |
| `cap` / `join` | 端点 / 拐角样式 |
| `dash` / `dashOffset` | 虚线 |
| `arrow` / `arrowSize` | `line` / `path` 的箭头 |
| `progress` | 沿路径显示的比例 |
| `gradient*` | 渐变填充 |

常用颜色角色：`fg`、`fgDim`、`bg`、`bgAlt`、`accent`、`accent2`。
也可以写 `rgba(r, g, b, a)`、`mix(a, b, u)`、`fade(c, a)`。

### `stack.*`

| 属性 | 说明 |
|---|---|
| `alpha` | 整棵子树的不透明度 |
| `visible` | `on` / `off` |
| `layer` | 图层（`main` 等） |
| `z` | 同层绘制顺序 |
| `clip` | 子节点是否裁到本节点形状 |
| `blur` | 模糊半径 |

### `type.*`

只对 `text` / `math` 有意义：

| 属性 | 说明 |
|---|---|
| `font` | `body` / `mono` |
| `fontSize` | 字号（px） |
| `lineHeight` | 行高倍数 |
| `align` / `valign` | `left` / `center` / `right`，`top` / `middle` / `bottom` |
| `anchor` | 文本锚点 |
| `lines` | 画前 N 行；默认全部，块高按全部行算 |

## 5. 动画：帧表

```text
rect box {
  .place.at = { @0 (0, 0); @1.2 (300, 0) easeOut; }
  .paint.color = { @0 fg; @2 accent; }
  .stack.alpha = { @0 0; @0.5 1 easeInOut; }
}
```

- 键：`@时间 值 [ease...]`；表尾分号必填；
- 时间是数字字面量，或 `@(表达式)`；
- 键时间必须递增；同一时刻多个键表示瞬间切换；
- 缓动：`linear`、`easeIn`、`easeOut`、`easeInOut`；
- 缓动写在**起点键**上，描述从这一键到下一键的过程；
- 键值必须是常量表达式，不能含 `t` / `frame` / `fps`。

单键表会被当作常量报错。

## 6. 表达式

表达式用于 `at`、`size`、`color`、`alpha`、`progress` 等属性：

```text
ellipse dot {
  .place.at = (200 + 60 * cos(tau * t / 4), 300)
  .place.size = (46, 46)
  .paint.color = if(t < 2, accent, fgDim)
}
```

颜色可以作为表达式结果：`if` 的分支、`mix` / `fade` 的返回值都是颜色。
向量分量本身也是表达式，直接写在 `( … , … )` 里；整个属性前只写一个 `=`。

可用的时间 / 环境值：

| 名字 | 含义 |
|---|---|
| `t` | 秒 |
| `frame` | 帧号 |
| `fps` | 帧率 |
| `pi` / `tau` / `e` | 常量 |
| `i` / `u` | `point` 点函数里的序号 / 归一化序号 |
| `len` / `head` | `path` / `line` 的总长度 / 当前进度长度 |

运算：`+ - * / % ^`、比较、`and` / `or` / `not`、取分量 `p.x` / `p.y`。

函数：`sin`、`cos`、`tan`、`sqrt`、`abs`、`min`、`max`、`pow`、`hypot`、
`atan2`、`clamp`、`lerp`、`smoothstep`、`if`、`mix`、`fade`、`hash`。

`if(c, a, b)` 是惰性的，只算被选中的分支；布尔只在表达式内部使用，不设 bool 属性。

## 7. 文字

```text
text title {
  .place.at = (0, 40)
  .type.fontSize = 36
  .type.align = center
  .text = "Hello"
  .paint.color = fg
}
```

### 动态文字

```text
text readout {
  .format = "t = {t:.2f}s，帧 {frame}"
  .type.fontSize = 24
  .paint.color = fg
}
```

`.value.<名字>` 可以给模板提供值：

```text
text readout {
  .format = "score {score}"
  .value.score = 42
}
```

字符串模板的格式规则由文字模块处理；常用的 `{t:.2f}`、`{frame}` 可用。

## 8. 形状与路径

### `line`

```text
line underline {
  .place.from = (0, 200)
  .place.to = (400, 200)
  .paint.color = accent
  .paint.width = 3
  .paint.arrow = end
}
```

### `path` 点表

```text
path wave {
  .points = [ (0, 0), (120, -70), (240, 60), (360, -40) ]
  .smooth = on
  .tension = 0.5
  .closed = off
  .paint.stroke = accent
  .paint.width = 3
}
```

### `path` 点函数

```text
path ring {
  .count = 48
  .point = (120 * cos(tau * u), 120 * sin(tau * u))
  .closed = on
  .paint.color = accent
}
```

`points` 与 `count` + `point` 互斥；点函数里用 `i` / `u`。

## 9. 公式

```text
math formula {
  .place.at = (60, 80)
  .formula = "frac(1, 2) + sqrt(x) + x^2"
  .paint.color = fg
  .type.fontSize = 32
}
```

`math` 的必填属性是 `formula` 和 `paint.color`；不支持 `place.size`、描边、
渐变和子节点。完整语法见 `docs\math-v1.md`。

## 10. 主题

`--theme` 可选：

- `deep`：默认深色；
- `paper`：纸张浅色；
- `misreg`：高对比；
- `void`：纯黑，适合光效。

主题决定颜色角色、字体回退、纸纹 / 暗角等外观；场景只引用角色名。

## 11. 校验

```powershell
MorphFrame.exe scene.mfscene --check
MorphFrame.exe scene.mfscene --link
MorphFrame.exe scene.mfscene --ast
MorphFrame.exe scene.mfscene --check-frames 24
```

- `--check`：解析 + 链接 + 第 0 帧求值（报运行期错误与文字盒溢出），不出图；
- `--link`：类型 / 属性 / 结构规则报告；
- `--ast`：打印节点树；
- `--check-frames`：沿时间轴找运行期错误（除零 / NaN）。

## 12. 边界

- 表达式没有变量绑定、循环、递归、函数值；这些由 x 层负责；
- 列表只用于 `points`；
- 颜色不能加减、不能比大小；可以取 `.r/.g/.b/.a`、可以 `==` / `!=`；
- `rot` 是弧度；
- 场景不读取外部文件、不写文件、不依赖系统时间；渲染是纯函数。
