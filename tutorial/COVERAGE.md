# 教程覆盖审计（语言全景清单）

> 目的：回答一个问题 —— **读者看完教程，是不是就掌握了这门语言的全部内容（语法、关键词、可用属性）？**
> 下面是按代码（`v1_link.cpp` 的允许属性表、`v1_types.cpp` 的枚举表、`v1_names.cpp`
> 的函数/内置值表）统计出来的数字，以及验收用的全景清单。
>
> 现状：**已补齐**。正文在 [README.md](README.md)（0–14 课），速查在
> [REFERENCE.md](REFERENCE.md)（属性 / 枚举 / 函数 / 内置量 / x 语句 / 命令行 / 诊断）。

## 1. 覆盖数字

| 表面 | 总数 | 全量教程（README + REFERENCE） | 用户手册（`packaging\docs`） | 设计规格（`design\mfscene-v1.md`） |
|---|---|---|---|---|
| 节点类型 | 8（+10 留词） | 8 | 8 | 8 |
| 属性路径 | 50（+`value.*`） | 50 | 27 | 49 |
| 表达式函数 | 25 | 25 | 11 | 24 |
| 枚举属性 | 13 | 13 | 多数只提了名字 | 13 |
| 内置量 | 10 | 10 | 部分 | 10 |
| x 语句 | 6（`let` `fn` `repeat` `template` `inherit` `use`） | 6 | 6 | 6 |

> 统计口径：在 `tutorial\README.md` + `tutorial\REFERENCE.md` 里按词出现计数。
> 教程正文的 17 个完整示例 + 4 个 x 合成场景都跑过 `--check`（0 失败）。

## 2. 语言全景（验收清单）

读者要能"用出来"的东西，按下面逐项验收。每项至少要在一个地方讲清楚（教程正文或附录），
并且**教程里出现的每个词都能在附录里查到**。

### 2.1 词法 / 语法骨架

- [x] 注释 `#`；空白与换行规则；`;` 只出现在帧表里
- [x] 数字：十进制、`1E-6` 这种大写指数、不能 `.5` 开头
- [x] 字符串：单行、`\"` `\\` `\n` 三种转义
- [x] 向量 `(x, y)`；取分量 `.x` / `.y`
- [x] 帧表 `{ @秒 值 [缓动]; … }`；键必须递增；同刻多键后者胜
- [x] 列表 `[ … ]`（只用于 `points` / `dash`）
- [x] 属性路径 N 级（`.a.b.c`）
- [x] 运算符：`+ - * / % ^`、比较（不能连写）、`and` / `or` / `not`、`if(cond, a, b)` 惰性
- [x] 内置量：`t` `frame` `fps` `pi` `tau` `e`，以及只在特定作用域的 `len` `head` `i` `u`
- [x] 保留字：`if` `and` `or` `not` `over`

### 2.2 节点类型（8）

- [x] `global`（`.canvas` `.duration`，只能一个）
- [x] `group`（没有 `size` / `clip` / `blur`，子节点才是内容）
- [x] `rect`（含 `radius`、可填充 + 描边）
- [x] `ellipse`（没有 `radius`）
- [x] `line`（`from`/`to`、只有纯色墨、箭头）
- [x] `path`（点表 / 点函数二选一、`closed` `smooth` `tension`、渐变、箭头）
- [x] `text`（`text`/`format` 二选一、字体角色、`lines`、`anchor`）
- [x] `math`（窄范围公式，固定 Cambria Math）
- [x] **留词**：`particles` / `conic` 渐变 / `triangle` 箭头 = "认识但未实现"；死词
      （`roundrect` `curve` `plot` `grid` `ticks` `dim` `angle` `brace` `glow`）= "不认识"

### 2.3 属性（50 条，按组）

- [x] `place.*`（7）：`at` `size` `pivot` `rot` `scale` `from` `to`
- [x] `paint.*`（17）：`color` `color2` `stroke` `width` `cap` `join` `dash`
      `dashOffset` `progress` `arrow` `arrowSize` `gradient` `gradientFrom`
      `gradientTo` `gradientCenter` `gradientRadius` `gradientUnits`
- [x] `stack.*`（6）：`alpha` `visible` `layer` `z` `clip` `blur`
- [x] `type.*`（7）：`font` `fontSize` `lineHeight` `align` `valign` `anchor` `lines`
- [x] 裸属性（13）：`canvas` `duration` `radius` `points` `count` `point` `closed`
      `smooth` `tension` `text` `format` `value` `formula`（另有通配 `value.*`）
- [x] 每个属性**属于哪些类型**（例如 `paint.stroke` 只有面形才有；`line` 没有渐变）

### 2.4 枚举（13 个枚举属性）

| 属性 | 词 |
|---|---|
| `closed` / `smooth` / `stack.clip` | `on` / `off` |
| `stack.visible` | `off` / `on` |
| `stack.layer` | `back` / `main` / `front` |
| `paint.cap` | `butt` / `round` / `square` |
| `paint.join` | `miter` / `round` / `bevel` |
| `paint.gradient` | `none` / `linear` / `radial` / `conic`（留词） |
| `paint.gradientUnits` | `object` / `user` |
| `paint.arrow` | `none` / `start` / `end` / `both` / `triangle`（留词） |
| `type.font` | `body` / `mono` |
| `type.align` | `left` / `center` / `right` |
| `type.valign` | `top` / `middle` / `bottom` |

- [x] 颜色角色 6 个：`bg` `bgAlt` `fg` `fgDim` `accent` `accent2`
- [x] 缓动 4 个：`linear` `easeIn` `easeOut` `easeInOut`

### 2.5 函数与表达式（25 个函数）

- [x] 数学：`abs` `sign` `floor` `ceil` `round` `frac` `sqrt` `pow` `exp` `log` `sin` `cos` `tan` `atan2` `hypot`
- [x] 插值：`clamp` `lerp` `smoothstep` `mix` `fade`
- [x] 颜色：`rgba` `mix` `fade`
- [x] 其他：`hash`（确定性随机）、`if`（惰性三目）
- [x] 每个函数**参数个数 / 定义域错误**（`sqrt(-1)`、除零 → NaN + 诊断）

### 2.6 x 层（6 种语句）

- [x] `let`（常量 / 帧表 / 列表；局部 `let` 只在 repeat 体里）
- [x] `fn`（表达式函数、宏展开、不能产生节点）
- [x] `repeat N as i` / `repeat [..] as v, i`（一层、名字要含 `$i`）
- [x] `template` + 默认参数 + 子节点
- [x] `inherit` + 按名覆盖子节点 + 位置实参
- [x] `use "x.mfdecl"`（库文件只许 `let`/`fn`/`template`；循环报错；诊断落到 `use` 行）
- [x] 常量上下文：`@` 时间和 `over` 里不许出现 `t`/`frame`/`fps`
- [x] 作用域：`let`/`fn` 先定义后用；模板体看定义处的快照

### 2.7 工具链与诊断

- [x] `--check`（解析 + 链接 + 第 0 帧求值；文字盒溢出）
- [x] `--link` / `--ast` / `--check-frames` / `--scrub-check` / `--desugar` / `--fmt`
- [x] 出图 / 出片 / 序列帧 / 联系表 / `--size` / `--ssaa` / `--fps`
- [x] 编辑器怎么用（`--edit`、`:命令`、双击改值、数据面板）
- [x] 怎么读诊断：文件名:行:列、caret、库文件行号改写

### 2.8 明确"不做"的（教程必须讲，否则读者会试）

- [x] 没有变量赋值 / 循环 / 递归 / 函数值（那是 x 层的事）
- [x] 颜色不能算术、不能比大小、不能取分量
- [x] 文字没有描边 / 渐变 / 自动折行（换行只认 `\n`）
- [x] 组没有 `size`、没有组级离屏合成、没有混合模式、`mask` 不做
- [x] 渐变没有 `spreadMethod`；描边不能 inside/outside；没有阴影
- [x] 只支持 Windows x64；没有安装器 / 自动更新
- [x] `particles` / `conic` / `triangle` 是留词：写了会报"未实现"

## 3. 建议课程序列（把上面钉满）

| 课 | 内容 | 覆盖的清单小节 |
|---|---|---|
| 0 | 装包、跑起来、`--check` 输出怎么读 | 2.7 |
| 1 | 一个矩形 + 帧表（现有样张） | 2.1（帧表）/ 2.2（rect）/ 2.3（place.size、paint.color） |
| 2 | 颜色：角色、`rgba` / `mix` / `fade`、alpha 相乘 | 2.3（paint.color/stack.alpha）/ 2.4（角色）/ 2.5（颜色函数） |
| 3 | 坐标与变换：`at` `size` `pivot` `rot` `scale`、`anchor` | 2.3（place.*）/ 2.5（三角、插值） |
| 4 | 形状与描边：`rect` `ellipse` `line`、圆角、虚线、箭头、cap/join | 2.2 / 2.3（paint.* 面形相关）/ 2.4 |
| 5 | `path`：点表、点函数、`closed` `smooth` `tension`、`progress`、`len` / `head` | 2.2 / 2.3 / 2.1（内置量） |
| 6 | 渐变：`linear` / `radial`、`gradientUnits`、`color2` | 2.3 / 2.4 |
| 7 | 分组与层：`group`、`stack.z` / `layer` / `visible` / `clip` / `blur` | 2.2 / 2.3 / 2.8 |
| 8 | 文字：`text` / `format` / `value`、字体角色、行距、对齐、`lines`、`anchor` | 2.2 / 2.3 / 2.4 |
| 9 | 公式 `math`：窄范围语法与限制 | 2.2 / 2.3 |
| 10 | 表达式全表：25 个函数、内置量、定义域错误、`hash` | 2.5 / 2.1 |
| 11 | 工具链：`--scrub-check` / `--check-frames` / `--desugar` / `--fmt` / 出片 | 2.7 |
| 12 | x 层（一）：`let` / `fn` / `repeat` | 2.6 |
| 13 | x 层（二）：`template` / `inherit` / `use` + 标准库 | 2.6 / 2.7 |
| 14 | 边界与踩坑合集 + 速查附录（属性 / 枚举 / 函数全表） | 2.8 + 附录 |

## 4. 验收方式

1. 每个小节的勾都要在某一课（或附录）里出现，并且有可运行示例；
2. 附录的表必须与引擎一致 —— 建议**从 `v1_names` 的 API 生成**（类型 / 属性 / 枚举 / 角色 /
   函数 / 内置值都有现成的导出函数），不要手抄，避免文档和实现对不上；
3. 抽查：拿附录里任意一个属性 / 函数，教程里都能找到"它长什么样、什么时候用"的段落。
