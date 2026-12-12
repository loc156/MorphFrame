# MorphFrame 语言速查表

配套 [README.md](README.md) 的正文使用。这里只有"能写什么、写在哪、默认值是多少"，
不解释设计理由。数字与引擎一致（属性表来自 `v1_link.cpp`，枚举来自 `v1_types.cpp`，
函数 / 内置值来自 `v1_names.cpp`）。

> 计数口径：**50 条具名属性 + `value.*` 通配**、8 个节点类型、13 个枚举属性、
> 25 个函数、10 个内置量、6 个颜色角色、4 个缓动、6 种 x 语句。

按需求查：

| 我想… | 看 |
|---|---|
| 知道某个属性收什么、能用在哪 | [§4 属性全表](#4-属性全表) |
| 知道某个枚举属性有哪些词 | [§5 枚举](#5-枚举) |
| 查函数签名 / 定义域 | [§7 函数](#7-函数25-个) |
| 查 `t` / `i` / `len` 这些哪能用 | [§8 内置量](#8-内置量与作用域) |
| 查命令行开关 | [§11 命令行](#11-命令行速查) |
| 看懂一条错误 | [§12 诊断](#12-诊断速查) |

---

## 1. 词法速查

| 构件 | 写法 | 备注 |
|---|---|---|
| 注释 | `# 到行尾` | 整行或行尾都行 |
| 属性赋值 | `.路径 = 值` | 一律 `=`；`:` 不是 v1 语法 |
| 属性路径 | `.place.at`、`.value.score` | 允许 N 级 |
| 数字 | `42`、`-1.5`、`1E-6` | 指数必须大写 `E`；不能 `.5` 开头 |
| 字符串 | `"文字"` | 转义只有 `\"` `\\` `\n`；不能跨行 |
| 向量 | `(x, y)` | 两个分量都是表达式；取分量 `.x` / `.y` |
| 颜色 | 角色名、`rgba` / `mix` / `fade` | 取分量 `.r` / `.g` / `.b` / `.a`（0..1）；不能加减、不能比大小 |
| 列表 | `[ a, b, c ]` | 只能用在 `points` / `dash` 这类列表属性 |
| 帧表 | `{ @秒 值 [缓动]; … }` | 至少两个键；键必须递增；表尾 `;` |
| 布尔 | `if(c, a, b)`、`and` / `or` / `not` | 只在表达式内部；没有 `true`/`false` 字面量 |
| 块 | `类型 名字 { … }` | 节点必须带块；`{}` 空块合法 |

## 2. 节点类型（8 + 留词）

| 类型 | 画什么 | 必须给 | 不能给 |
|---|---|---|---|
| `global` | 不画；定画布和时长 | — | 子节点、其他属性 |
| `group` | 容器（子节点共享变换 / alpha） | — | `place.size`、`radius`、`clip`、`blur` |
| `rect` | 矩形 / 圆角矩形 | `place.size` + 一种墨 | — |
| `ellipse` | 椭圆 / 圆 | `place.size` + 一种墨 | `radius` |
| `line` | 两点线段 | `place.from` + `place.to` + `paint.color` | `place.size`、`paint.stroke`、渐变 |
| `path` | 折线 / 多边形 | `points` 或 `count`+`point` + 一种墨 | `place.size` |
| `text` | 文字 | `paint.color` +（`text` 或 `format`） | 描边、渐变、`stack.clip` |
| `math` | 一行公式 | `paint.color` + `formula` | `place.size`、描边、渐变、子节点 |

留词（认识但未实现）：`particles`；`gradient = conic`；`arrow = triangle`。
死词（不认识）：`roundrect` `curve` `plot` `grid` `ticks` `dim` `angle` `brace` `glow`。

## 3. 类型 → 允许的属性

> "所有可画节点" = `rect` `ellipse` `line` `path` `text` `math`（`group` 只共享前四项 stack）。

| 类型 | 允许的属性 |
|---|---|
| `global` | `canvas` `duration` |
| `group` | `place.at` `place.pivot` `place.rot` `place.scale`；`stack.alpha` `stack.visible` `stack.layer` `stack.z` |
| `rect` | `place.at` `place.size` `place.pivot` `place.rot` `place.scale`；`radius`；`paint.color` `paint.color2` `paint.gradient` `paint.gradientFrom` `paint.gradientTo` `paint.gradientCenter` `paint.gradientRadius` `paint.gradientUnits` `paint.stroke` `paint.width` `paint.cap` `paint.join` `paint.dash` `paint.dashOffset`；`stack.alpha` `stack.visible` `stack.layer` `stack.z` `stack.clip` `stack.blur` |
| `ellipse` | 同 `rect`，但**没有** `radius` |
| `line` | `place.at` `place.pivot` `place.rot` `place.scale` `place.from` `place.to`；`paint.progress` `paint.color` `paint.width` `paint.cap` `paint.join` `paint.dash` `paint.dashOffset` `paint.arrow` `paint.arrowSize`；`stack.alpha` `stack.visible` `stack.layer` `stack.z` `stack.clip` `stack.blur` |
| `path` | `place.at` `place.pivot` `place.rot` `place.scale`；`points` `count` `point` `closed` `smooth` `tension`；`paint.progress` `paint.color` `paint.color2` `paint.gradient*` `paint.stroke` `paint.width` `paint.cap` `paint.join` `paint.dash` `paint.dashOffset` `paint.arrow` `paint.arrowSize`；`stack.alpha` `stack.visible` `stack.layer` `stack.z` `stack.clip` `stack.blur` |
| `text` | `place.at` `place.size` `place.pivot` `place.rot` `place.scale`；`type.font` `type.fontSize` `type.lineHeight` `type.align` `type.valign` `type.anchor` `type.lines`；`text` `format` `value` `value.*`；`paint.color`；`stack.alpha` `stack.visible` `stack.layer` `stack.z` `stack.blur` |
| `math` | `place.at` `place.pivot` `place.rot` `place.scale`；`type.fontSize` `type.anchor`；`formula`；`paint.color`；`stack.alpha` `stack.visible` `stack.layer` `stack.z` `stack.blur` |

## 4. 属性全表

> "收"是值类型：数字 / 向量 / 颜色 / 字符串 / 枚举 / 列表 / 数字或向量。
> "出现在"是允许写它的节点类型（省略默认为"所有可画节点"时另有说明）。

### 4.1 `global`

| 属性 | 收 | 默认 | 说明 |
|---|---|---|---|
| `canvas` | 向量 | `(1920, 1080)` | 设计画布尺寸；必须是常量 |
| `duration` | 数字 | `2` | 场景时长（秒）；必须是常量 |

### 4.2 `place.*`

| 属性 | 收 | 默认 | 出现在 | 说明 |
|---|---|---|---|---|
| `place.at` | 向量 | `(0,0)` | 除 `global` 外全部 | 落点：盒的 pivot 点落在这里 |
| `place.size` | 向量 | — | `rect` `ellipse` `text` | 盒尺寸（`rect`/`ellipse` 必填） |
| `place.pivot` | 向量 | 盒心；`group`/`path`/`line` 为 `(0,0)` | 所有可画节点 | 变换支点（局部坐标） |
| `place.rot` | 数字 | `0` | 所有可画节点 | **弧度** |
| `place.scale` | 数字或向量 | `1` | 所有可画节点 | 等比 / 非均匀；负数翻转 |
| `place.from` | 向量 | — | `line` | 起点 |
| `place.to` | 向量 | — | `line` | 终点 |

### 4.3 `paint.*`

| 属性 | 收 | 默认 | 出现在 | 说明 |
|---|---|---|---|---|
| `paint.color` | 颜色 | —（`text`/`math` 必填） | `rect` `ellipse` `line` `path` `text` `math` | 填充色 / 线色 / 墨 |
| `paint.color2` | 颜色 | — | `rect` `ellipse` `path` | 渐变终点色（没有渐变时写它报错） |
| `paint.stroke` | 颜色 | — | `rect` `ellipse` `path` | 描边色 |
| `paint.width` | 数字 | `1` | `rect` `ellipse` `line` `path` | 描边宽度；有 width 没 stroke 报错 |
| `paint.cap` | 枚举 | `butt` | `rect` `ellipse` `line` `path` | 端点样式 |
| `paint.join` | 枚举 | `miter` | `rect` `ellipse` `line` `path` | 拐角样式 |
| `paint.dash` | 向量或列表 | — | `rect` `ellipse` `line` `path` | 虚线：`(段, 间隔)` 或偶数个长度的列表 |
| `paint.dashOffset` | 数字 | `0` | `rect` `ellipse` `line` `path` | 虚线相位 |
| `paint.progress` | 数字 | `1` | `line` `path` | 只画 0..1 这一段 |
| `paint.arrow` | 枚举 | `none` | `line`、**开放** `path` | 箭头位置；闭合 path 报错 |
| `paint.arrowSize` | 数字 | `4` | `line`、开放 `path` | 箭头尺寸倍数 |
| `paint.gradient` | 枚举 | `none` | `rect` `ellipse` `path` | 渐变模式（只作用于填充） |
| `paint.gradientFrom` | 向量 | — | 同上 | `linear` 起点 |
| `paint.gradientTo` | 向量 | — | 同上 | `linear` 终点 |
| `paint.gradientCenter` | 向量 | — | 同上 | `radial` 圆心 |
| `paint.gradientRadius` | 数字 | `0.5` | 同上 | `radial` 半径 |
| `paint.gradientUnits` | 枚举 | `object` | 同上 | `object` = 单位空间映射到盒子；`user` = 局部坐标 |

### 4.4 `stack.*`

| 属性 | 收 | 默认 | 出现在 | 说明 |
|---|---|---|---|---|
| `stack.alpha` | 数字 | `1` | 所有可画节点 + `group` | 沿树逐元素相乘 |
| `stack.visible` | 枚举 | `on` | 所有可画节点 + `group` | `off` 跳过整棵子树 |
| `stack.layer` | 枚举 | `main` | 所有可画节点 + `group` | 全局排序键之一 |
| `stack.z` | 数字 | `0` | 所有可画节点 + `group` | 同层内顺序（小的先画） |
| `stack.clip` | 枚举 | `off` | `rect` `ellipse` `line` `path` | 把子节点裁到本节点形状（含圆角，不含描边） |
| `stack.blur` | 数字 | `0` | `rect` `ellipse` `line` `path` `text` `math` | 高斯模糊半径（输出像素），先裁后糊 |

### 4.5 `type.*` 与文字

| 属性 | 收 | 默认 | 出现在 | 说明 |
|---|---|---|---|---|
| `type.font` | 枚举 | `body` | `text` | 字体角色 |
| `type.fontSize` | 数字 | `32` | `text` `math` | 字号（px） |
| `type.lineHeight` | 数字 | `1.4` | `text` | 行进距 = 字号 × 它 |
| `type.align` | 枚举 | `left` | `text` | 盒内水平对齐 |
| `type.valign` | 枚举 | `top` | `text` | 盒内垂直对齐（**必须配** `place.size`） |
| `type.anchor` | 向量 | `(0,0)` | `text` `math` | 归一化锚点：盒的哪个点落在 `at` 上 |
| `type.lines` | 数字 | 全部 | `text` | 只画前 N 行；块高仍按全部行算 |
| `text` | 字符串 | — | `text` | 与 `format` 二选一 |
| `format` | 字符串 | — | `text` | 模板串，槽见 §6 |
| `value` | 数字/向量/颜色/帧表 | — | `text` | 模板里 `{v}` 的值 |
| `value.*` | 同上 | — | `text` | 命名槽 `{名字}`；内置名（`t`/`frame`/`fps`）优先 |
| `formula` | 字符串 | — | `math` | 公式字符串（必填） |

### 4.6 `path` 的几何

| 属性 | 收 | 默认 | 说明 |
|---|---|---|---|
| `points` | 向量列表 | — | 与 `count`+`point` 互斥 |
| `count` | 数字 | — | ≥2 的整数；与 `points` 互斥 |
| `point` | 向量 | — | 点函数；`i` / `u` 在这里可见 |
| `closed` | 枚举 | `off` | 闭合后可用填充；箭头只给开放路径 |
| `smooth` | 枚举 | `off` | Catmull-Rom 平滑 |
| `tension` | 数字 | `0.5` | 平滑张力 |

### 4.7 `rect` 的圆角

| 属性 | 收 | 默认 | 说明 |
|---|---|---|---|
| `radius` | 数字 | `0` | 圆角半径，自动夹到 `min(w, h) / 2` |

---

## 5. 枚举

| 属性 | 词 |
|---|---|
| `closed` | `on` / `off` |
| `smooth` | `on` / `off` |
| `stack.clip` | `on` / `off` |
| `stack.visible` | `off` / `on` |
| `stack.layer` | `back` / `main` / `front` |
| `paint.cap` | `butt` / `round` / `square` |
| `paint.join` | `miter` / `round` / `bevel` |
| `paint.gradient` | `none` / `linear` / `radial` / `conic`（留词，报未实现） |
| `paint.gradientUnits` | `object` / `user` |
| `paint.arrow` | `none` / `start` / `end` / `both` / `triangle`（留词） |
| `type.font` | `body` / `mono` |
| `type.align` | `left` / `center` / `right` |
| `type.valign` | `top` / `middle` / `bottom` |

枚举**不插值**：帧表里的枚举是阶跃（到键就换，没有中间态）。

## 6. 文字模板槽

| 槽 | 含义 |
|---|---|
| `{v}` | `.value` |
| `{名字}` | `.value.名字` |
| `{t}` `{frame}` `{fps}` | 内置值（优先于同名 `.value`） |
| `{名字:.2f}` / `{名字:d}` | printf 简化格式 |
| `{{` / `}}` | 字面花括号 |

- `text` 与 `format` 二选一；模板是常量，行数不随 `t` 变。
- 落单的 `{` / `}` 报错；`.value.t` 与内置 `t` 冲突报错。

## 7. 函数（25 个）

### 数学

| 函数 | 说明 |
|---|---|
| `abs(x)` | 绝对值 |
| `sign(x)` | -1 / 0 / 1 |
| `floor(x)` / `ceil(x)` | 向下 / 向上取整 |
| `round(x)` | 四舍五入（`round(2.5) = 3`） |
| `frac(x)` | 小数部分（`frac(-0.25) = 0.75`） |
| `sqrt(x)` | 平方根；`x < 0` 是定义域错误 |
| `pow(a, b)` | a 的 b 次方；也可写 `a ^ b` |
| `exp(x)` | e 的 x 次方 |
| `log(x)` | 自然对数；`x <= 0` 是定义域错误 |
| `sin(x)` / `cos(x)` / `tan(x)` | 三角函数（弧度） |
| `atan2(y, x)` | 方位角（注意参数顺序是 y, x） |
| `hypot(a, b)` | `sqrt(a² + b²)` |

### 插值与颜色

| 函数 | 说明 |
|---|---|
| `clamp(x, lo, hi)` | 夹到区间 |
| `lerp(a, b, u)` | `a + (b - a) * u`（不夹 u） |
| `smoothstep(a, b, x)` | 平滑插值 |
| `rgba(r, g, b, a)` | 0..255 的颜色分量 + 0..1 的 alpha（越界夹取） |
| `mix(甲, 乙, u)` | 两个颜色按 u 混合 |
| `fade(颜色, a)` | 把 alpha 乘 a |

### 其他

| 函数 | 说明 |
|---|---|
| `if(c, 甲, 乙)` | 惰性三目：只算被选中的分支 |
| `hash(x)` | 确定性伪随机：同一输入永远同一输出 |

- 函数表是闭的：表外的名字报"不认识的函数"。
- 定义域错误不中断：结果是 NaN + 一条诊断，画面里那一处画不出来。

## 8. 内置量与作用域

| 名字 | 类型 | 在哪里可见 |
|---|---|---|
| `t` | 数字 | 所有属性值（帧表的键/键值除外） |
| `frame` | 数字 | 同上（`t × fps` 取整） |
| `fps` | 数字 | 同上 |
| `pi` / `tau` / `e` | 数字 | 所有属性值 |
| `i` | 数字 | 只在 `.point` 的值里 |
| `u` | 数字 | 只在 `.point` 的值里（`i / (count-1)`） |
| `len` | 数字 | 只在 `path` / `line` 的 `paint.*` 值里 |
| `head` | 数字 | 同上（= `len × progress`） |

常量上下文：帧表的 `@时间` 与 `over` 里**不能**出现 `t` / `frame` / `fps`，
也不能引用含它们的 `let` / `fn`。

## 9. 关键字与缓动

- 关键字：`if` `and` `or` `not` `over`（不是节点类型，只是保留字）。
- 缓动：`linear`（默认）/ `easeIn` / `easeOut` / `easeInOut`；写在**起点键**上。
- 颜色角色：`bg` `bgAlt` `fg` `fgDim` `accent` `accent2`。
- 字体角色：`body` / `mono`（由主题给具体字体）。

## 10. x 语句速查（`.xmfscene`）

| 语句 | 形态 | 要点 |
|---|---|---|
| `let` | `let 名字 = 值` | 先定义后用；值可以是表达式 / 帧表 / 列表；引用时深拷贝 |
| `fn` | `fn 名字(参数 = 默认) = 表达式` | 宏展开；不能产生节点；不能递归 |
| `repeat` | `repeat N as i { … }`、`repeat 列表 as v, i { … }` | 节点名必须含 `$i`；只能一层；体开头可写局部 `let` |
| `template` | `template 名字 基类型 (参数 = 默认, …) { 属性 + 子节点 }` | 子节点必须命名；体里不能有 x 语句；先定义后用 |
| `inherit` | `inherit 模板 实例名 (实参, …) { 覆盖 }` | 位置实参；子节点按原名覆盖；不能新增子节点 / 改类型 |
| `use` | `use "x.mfdecl"` | 只写在顶层；库文件只能写 `let` / `fn` / `template` |

作用域：

- `let` / `fn` 先定义后用，不能遮蔽内置名；
- 模板体看**定义处**的 `let` / `fn` 快照 + 参数；
- `inherit` 的覆盖属性和子节点看**调用处**的 `let` / `fn`（看不到模板参数）；
- 库文件里的声明插回 `use` 那一行，之后同一条管线。

库文件（`.mfdecl`）规则：

- 只允许 `let` / `fn` / `template`（节点、`global`、`repeat`、`inherit` 报错）；
- 路径相对**当前文件**；只收 `.mfdecl`；可以嵌套；循环 `use` 报错；
- 库里的错误报在 `use` 行，消息里写「库文件「x」第 N 行：…」；
- `--desugar` 输出合并后的场景。

## 11. 命令行速查

### 选择输出

| 开关 | 作用 |
|---|---|
| `--still <秒>` | 某一时刻出一帧 |
| `--frame <帧>` | 某一帧出一帧 |
| `--frames <n>` | 出 MP4 的帧数（默认 `时长 × fps`） |
| `--png-seq <目录>` | 出 PNG 序列（`f00000.png`…） |
| `--filmstrip <n>` | n 帧等距拼成联系表（只写 PNG） |
| `-o, --out <路径>` | 扩展名决定类型：`.png` / `.mp4`；其他扩展名报错 |
| `--size <WxH>` | 输出分辨率（等比缩放居中；不写就跟随 `global.canvas`） |
| `--fps <n>` | 帧率，默认 60 |
| `--ssaa <1-4>` | 超采样倍数 |
| `--bitrate <bps>` | 视频码率（0 = 自动） |

### 检查与调试

| 开关 | 作用 |
|---|---|
| `--check` | 解析 + 链接 + 第 0 帧求值（运行期错误 / 文字盒溢出） |
| `--link` | 只查类型 / 属性 / 结构规则 |
| `--ast` | 打印节点树 |
| `--check-frames <n>` | 沿时间轴取 n 帧求值，报运行期错误 |
| `--scrub-check <n> [--seed n]` | 抖动校验（打乱 vs 升序的指令表哈希） |
| `--desugar` / `--fmt` | x → m / 规范化打印 |
| `--selftest-v1` / `--selftest-x` / `--selftest-cli` | 自检（开发用） |
| `--check-fixtures` / `--check-fixtures-x` | 跑错误夹具（开发用） |
| `--software` | 走 WARP 软件光栅 |
| `--repeat <n>` | 同一帧渲 n 次（只写最后一张，量性能） |

### 外观与交互

| 开关 | 作用 |
|---|---|
| `--theme deep\|paper\|misreg\|void` | 主题 |
| `--grain` / `--vignette` / `--glow <0..1>` | 材质强度覆盖（只影响本次渲染） |
| `--play` | 预览窗口（空格播放、←→ 逐帧、T 主题、R 重读） |
| `--edit` | 编辑器窗口 |
| `--set-value <节点.属性> <文本>` | 改源码里的一个值 |
| `--set-key <节点.属性> <序号> <秒>` | 挪一个关键帧的时间 |

退出码：`0` 成功；`1` 执行失败（场景/文件/渲染）；`2` 用法错误（参数不认识）。

## 12. 诊断速查

格式：`文件:行:列：错误：文案`，下面 `^` 指到列；提示类以"提示："开头。

| 文案片段 | 含义 |
|---|---|
| 不认识的节点类型 | 类型词不在 8 个里（或是死词，会附替代建议） |
| 认识但未实现 | 留词：`particles` / `conic` / `triangle` |
| 不认识的属性 | 该类型没有这个属性（检查属性分组 / 类型） |
| 属性 X 要 Y | 值类型不对（数字/向量/颜色/枚举/字符串） |
| 既没有 … 也没有 … | 面形缺墨（`paint.color` / `paint.stroke`）、文字缺内容、path 缺来源 |
| 有 X 却没有 Y | 成对属性缺一半（`width` 没 `stroke`、`color2` 没 `gradient`、`valign` 没 `size`） |
| 键时间必须递增 | 帧表键乱序 |
| 只有一个关键帧的表等于常量 | 单键表改成常量 |
| 不能对 … 做 … | 类型错误（颜色算术、字符串运算等） |
| 定义域错误 | 除零 / `sqrt(-1)` / `log(0)`：NaN + 诊断，不中断 |
| 文字盒溢出 | 文字内容超出 `place.size`（`--check` 第 0 帧实测，渲染时裁掉） |
| 库文件「…」第 N 行：… | 错误来自 `use` 的库文件，caret 指向 `use` 行 |
