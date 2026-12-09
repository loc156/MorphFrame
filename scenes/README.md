# `scenes\` —— v1 语法的样例与错误夹具

这些文件是 **v1 语法**（`design\mfscene-v1.md`）。v0.2 前端已经全部删掉（编辑器迁移第 3 段）：
`--check` / `--play` / 出图 / 出片 / 编辑器现在**都走 v1**，没有方言开关可选。

> **注意**：本目录根上的 `*.xmfscene`（tangent / integral-x4 / probes / fx）是 **v0.2 方言的旧内容**，
> 不是 2026 新做的 x v1；它们的 `.duration:` / `grid` / `curve` / `math` 等都不能被新前端读。
> 新 x v1 的语法与样本见 `design\x-layer-v1.md` 和 `design\x-layer\`。旧文件只作“以前想写什么”的历史证据。

常用命令：

```powershell
$exe = ".\MorphFrame\out\x64\Release\MorphFrame.exe"
& $exe scenes\hello.mfscene --ast    # 解析 + 打印节点树，不链接、不求值、不渲染
& $exe scenes\hello.mfscene --link   # 链接：类型 / 属性 / 值类型 / 帧表折叠，区分不认识与未实现
& $exe --selftest-v1                    # v1 前端自检（语法 + 链接 + 类型 + 求值 + 帧表 + §5.1 审计）

# 出图 / 出片（支持范围见下面「求值层支持」）
& $exe scenes\slice-rect.mfscene --still 0.6 --theme deep -o out\v1\slice.png
& $exe scenes\slice-rect.mfscene --scrub-check 12     # §2：打乱顺序与升序的指令表哈希一致
& $exe scenes\slice-path.mfscene --frames 120 -o out\v1\path.mp4        # 出片（时长来自 global.duration）
& $exe scenes\slice-shapes.mfscene --frames 6 --png-seq out\v1\seq\     # PNG 序列
& $exe --check-fixtures                                        # 跑 errors\ 下的夹具（46 条诊断回归）
& $exe --check-fixtures-x                                      # 跑 errors-x\ 下的 x 夹具（18 条，解析/脱糖/链接/求值）
& $exe --selftest-x                                            # x 前端自检（59 项 + 验收 drawlist）
& $exe scenes\slice-path.mfscene --check-frames 60             # 沿时间轴扫 60 帧，只报运行期错误
& $exe scenes\slice-path.mfscene --filmstrip 6 -o out\v1\strip.png       # 联系表（一屏看完）
# 预览窗也是 v1；含 blur 的场景在窗里同样走设备上下文后端
& $exe scenes\slice-blur.mfscene --play
```

`--ast` / `--link` 的判据是**进程退出码**：0 = 通过，1 = 有错（打印 `路径:行:列` + 以出错列为中心的源窗口）。

`errors\` 是 v1 的 46 条错误夹具；`errors-x\` 是 x v1 的 18 条夹具（`.xmfscene`，
头部同样写 `# expect: 文案片段`，求值期夹具再加 `# at: 秒`）。

## `hello.mfscene`

目标不是"好看的场景"，是"**每条语法规则至少出现一次**"：

| 段落 | 在验什么 |
|---|---|
| `global { … }` | §4 属性只有 canvas / duration、位置任意、空块合法 |
| `group card` | §10 变换与 alpha、§5 的 N 级属性路径（`place.rot` / `stack.alpha`） |
| `.place.rot = { @0 -6; @(…表达式…) 0 easeOut; }` | §6 帧表：`@` 只收数字字面量、推导式要加括号、表尾分号必填、缓动是枚举 |
| `text title` 的 `.text` | §8 字符串转义（`\"` `\\` `\n`）、中文原样 |
| `text readout` 的 `.format` + `.value.duration` | 附录 B 的模板 / 命名槽在语法上长什么样 |
| `line underline` | §9.2 `line` 的 `from` / `to` / `progress` 都在 `place` / `paint` 组里 |
| `rect banner` 的 `.stack.visible = { @0 off; @1 on; }` | §6 不可插值类型的**枚举**轨道 |
| `ellipse dot` | §7 函数 / 惰性 `if` / 比较 / `and` / `not` / `%` |
| `rect probe` | §7.2 的 `^` **右结合**（`2 ^ 3 ^ 2` = 512）、postfix 取分量 `.x` / `.y` |
| `path squiggle` 的 `.points = [ … ]` | §9.3 点表：列表**只**出现在属性值里（§12：表达式里没有列表） |

## 求值层的样例分片

`slice-rect` / `slice-shapes` / `slice-text` / `slice-path` / `slice-path-fn` / `slice-arc` / `slice-gradient` / `slice-gradient-anim` / `slice-clip` / `slice-blur` / `slice-math` 十一个文件各只用一个子集，
是"v1 真的能出一帧图"的证据，也是 `--scrub-check` 的夹具。

**求值层支持**（其余一律报「提示：还没实现」，不静默少画）：

| 项 | 范围 |
|---|---|
| 节点类型 | `global`（canvas / duration）、`group`、`rect`、`ellipse`、`line`、`text`、`path`、`math` |
| `place.*` | `at` `pivot` `rot` `scale`；`size` 只给**有盒子**的类型（rect / ellipse / 可选 text）；`from` / `to` 只给 line |
| `paint.*` | `color` `stroke` `width` `cap` `join` `progress` `dash`（`(段, 间隔)` 或 `[6,2,1,2]` 点划线）`dashOffset` `arrow` `arrowSize`（哪些类型有，见 §9.2） |
| `stack.*` | `alpha` `visible` `layer` `z` `clip`（clip 只作用于**子节点**，载体是 `rect` / `ellipse` / `path` 自己的轮廓，圆角与旋转都算准，§10）、`blur`（节点级高斯模糊，半径按**屏幕像素**，§D·D2） |
| `rect` | `radius`（夹到 `min(w,h)/2`） |
| `text` | `type.font` `fontSize` `lineHeight` `align` `valign` `anchor` `lines`、`text` / `format`、`value` |
| `math` | `formula`（一行公式：`frac(a,b)` / `sqrt(x)` / `^` `_` / `∫` `∑` `∏`，详见 `design\math-v1.md`）、`type.fontSize`、`type.anchor`、`paint.color`；固定 Cambria Math，不伸缩括号、不换行 |
| `path` | `points`（列表）或 `count` + `point`（点函数，值里可引用 `i` 与 `u`）、`closed`、`smooth`（Catmull-Rom）、`tension`；**`paint.*` 属性值**里可引用 `len`（总弧长）与 `head`（= len × progress） |
| 渐变 | `paint.gradient` = linear / radial（+ `color2` 两个色标）、`gradientFrom` / `gradientTo` / `gradientCenter` / `gradientRadius`、`gradientUnits` = object / user。**只作用于填充**，描边永远纯色（§A2）；radial 在非方盒里会拉成椭圆（期望行为） |
| 语义 | 变换 rotate→scale→translate（rect/ellipse pivot 默认盒心，其余 (0,0)）、alpha 沿树相乘、`visible=off` 跳子树、z/layer 全局排序、行距 = 字号 × lineHeight、`\n` 分行、`lines` 只画前 N 行但块高按全部、模板 `{{ }}` 与 `{v}{名字}{t}{frame}{fps}`、`progress` 沿弧长裁剪、`dash` 沿弧长拆段、箭头是 V 线并跟着可见末端 |
| 颜色 | 六个颜色角色 → 宿主主题（`bgAlt` 取主题的 `surface`）；**角色名在表达式里是真颜色**，可 `.r/.g/.b/.a` 取分量（0..1），可 `==` / `!=` 比较 |
| 字体 | `body` / `mono` 两个角色 → 主题里的族名 |

**`blur` 的后端**：场景里写过 `stack.blur`，出图 / 出片**和预览**就整片走设备上下文后端
（`D3D11 → ID2D1DeviceContext`，D1 三条账单都已付）。预览窗里那张图因此多一次 CPU 往返
（D1 实测 2–8ms/帧），换来「窗口里看到的」和「导出那张」是同一张。

**还没做**：`particles`；`math` 目前只做窄范围一行公式（见 `design\math-v1.md`）。

`line` 上**没有**渐变属性（G8 已收口：渐变只给填充，而 line 只有墨；要渐变就画一条 path）。

## `errors\` —— 46 条夹具（exit 1）

每个文件头部一行 `# expect: 文案片段`，`--check-fixtures` 按**级联判定**跑
（解析 → 链接 → 求值，哪一层先拦下来就算哪一层通过）。三段各管一层：

| 文件 | 在验哪一条 |
|---|---|
| `e01-node-no-brace` | §3 `{}` 强制 |
| `e02-attr-at-top` | §3 所有属性写在块内（头部属性取消） |
| `e03-dot-number` | §8 `.5` 禁止 |
| `e04-lower-e` | §8 指数必须大写 E（小写 e 是欧拉常数） |
| `e05-dash-ident` | §8 标识符禁 `-`（`font-size`） |
| `e06-duplicate` | §5 一条属性只有一条轨道 |
| `e07-two-global` | §4 `global` 唯一 |
| `e08-global-child` | §4 `global` 块内只允许属性 |
| `e09-one-key` | §6 单键表 = 常量，报错 |
| `e10-empty-table` | §6 空表报错 |
| `e11-table-no-semi` | §6 表尾分号必填 |
| `e12-chained-cmp` | §7.2 比较不连写 |
| `e13-string-newline` | §8 字符串不跨行 |
| `e14-unclosed` | §3 节点块必须闭合 |
| `e15-vec3` | §7.1 向量只有两个分量 |
| `e16-junk-after-value` | 值的边界（漏运算符） |
| `l17-unknown-node` | §9.1 不认识的节点类型（附候选清单） |
| `l18-dead-word` | §D3 `glow` 是 v1 删掉的词：报「不认识」，但附一句「改用 stack.blur」 |
| `l19-math-no-formula` | `math` 必须有 `.formula`（和「不认识」分开报） |
| `l20-reserved-particles` | §11 `particles` 认识但未实现 |
| `l21-unknown-attr` | §9.2 不认识的属性（`paint.*`） |
| `l22-text-no-stroke` | §B1 `text` 没有 `paint.stroke` ——「不认识的属性（text 没有它）」+ 文字只有墨 |
| `l23-group-no-clip` | §10 `group` 没有 `stack.clip`（裁剪载体得是 `rect` / `path`） |
| `l24-type-vector` | §5.2 `place.size` 要向量，给了标量 |
| `l25-type-color` | §5.2 `paint.color` 要颜色角色，给了数字 |
| `l26-enum-word` | §5.2 枚举词不认识（`rounded`） |
| `l27-width-no-stroke` | §9.2 写了 `paint.width` 却没有 `paint.stroke` |
| `l28-no-paint` | §9.2 面形（`rect`）既没填充也没描边 |
| `l29-color2-no-mode` | §A2 给了 `paint.color2` 却没选渐变模式 |
| `l30-linear-no-geom` | §A3 linear 渐变缺几何（`gradientFrom` / `gradientTo`） |
| `l31-stray-geom` | §A3 没有渐变却给了渐变几何属性 |
| `l32-text-both` | §9.2 `text` 与 `format` 只能二选一 |
| `l33-valign-no-size` | §9.2 写了 `type.valign` 却没有盒子尺寸 |
| `l34-points-and-count` | §9.3 `points` 与 `count` 互斥 |
| `l35-point-no-count` | §9.3 `.point` 要配 `.count` |
| `l36-count-no-point` | §9.3 `.count` 要配 `.point` |
| `l37-i-scope` | §9.3 `i` 只在 `.point` 里有效 |
| `l38-len-scope` | §13.11 `len` 只在 `path` / `line` 的 `paint.*` 属性值里有效 |
| `l39-dash-odd` | §13.10 dash 图案要有偶数个长度 |
| `l40-dash-vector-item` | §13.10 dash 列表里每一项要是数 |
| `l41-conic` | §A3 `gradient = conic` 还没实现（认识但未实现） |
| `l42-arrow-triangle` | §A5 `arrow = triangle` 还没实现 |
| `v43-count-low` | 求值期 `.count` 要 ≥2 的整数 |
| `v44-sqrt-domain` | 求值期 `sqrt` 的参数不能是负数 |
| `v45-div-zero` | 求值期除零是硬错误 |
| `v46-point-non-vector` | 求值期 `.point` 的值要是向量 |

## 解析 / 链接 / 求值期发现的规格缺口

全部 7 处（2 处解析期、3 处链接期、2 处求值/类型期）连同依据和建议改法，收在
[`design\v1-spec-gaps.md`](../../design/v1-spec-gaps.md)，并且**已经折进 `mfscene-v1.md`**。
这里只留结论：

1. §8 的标点表缺 `[` `]`（§9.3 的点表在用）。
2. §3「换行 = 空白」让 `postfix` 的 `.` 和下一条属性的 `.` 同形 —— 实现里只有 `.x` / `.y` 算取分量。
3. §9.2 的 `path` 行漏了 `paint.arrow` / `paint.arrowSize`（附录 A·A5 说开放 path 也能有箭头）。
4. §9.2 的 `path` 行把 `progress` 写成平铺，§5.1 / A7 要求它进 `paint` 组。
5. §5.1 说「规则可机械检查」，但表和规则有 9 处对不上（`from`/`to` + 7 个 `type.*`）。
6. 缓动曲线与 `fade` / `hash` / `smoothstep` / `lerp` 的语义原文只给了名字 —— 实现定死并记进 §6 / §7.3。
7. **哪个属性收哪种值**原文完全没写（也没有枚举词表）—— 新增 **§5.2**，顺带定死 `rot` 是弧度、
   `scale` 数字/向量都收、`align`/`valign` 的词表。
