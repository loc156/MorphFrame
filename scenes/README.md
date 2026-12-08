# `scenes\` —— v1 语法的样例与错误夹具

这些文件是 **v1 语法**（`design\mfscene-v1.md`），不是旧的 v0.2。
所以旧的 `--check` / 渲染入口**不认它们**（§16：旧语法整体作废）——现在只有两个入口：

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
& $exe scenes\slice-path.mfscene --check-frames 60             # 沿时间轴扫 60 帧，只报运行期错误
& $exe scenes\slice-path.mfscene --filmstrip 6 -o out\v1\strip.png       # 联系表（一屏看完）
# 注意：`--play` 预览窗还只认 v0.2 场景，v1 的预览没接。
```

`--ast` / `--link` 的判据是**进程退出码**：0 = 通过，1 = 有错（打印 `路径:行:列` + 以出错列为中心的源窗口）。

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

`slice-rect` / `slice-shapes` / `slice-text` / `slice-path` / `slice-path-fn` / `slice-arc` / `slice-gradient` / `slice-clip` / `slice-blur` 九个文件各只用一个子集，
是"v1 真的能出一帧图"的证据，也是 `--scrub-check` 的夹具。

**求值层支持**（其余一律报「提示：还没实现」，不静默少画）：

| 项 | 范围 |
|---|---|
| 节点类型 | `global`（canvas / duration）、`group`、`rect`、`ellipse`、`line`、`text`、`path` |
| `place.*` | `at` `pivot` `rot` `scale`；`size` 只给**有盒子**的类型（rect / ellipse / 可选 text）；`from` / `to` 只给 line |
| `paint.*` | `color` `stroke` `width` `cap` `join` `progress` `dash`（`(段, 间隔)` 或 `[6,2,1,2]` 点划线）`dashOffset` `arrow` `arrowSize`（哪些类型有，见 §9.2） |
| `stack.*` | `alpha` `visible` `layer` `z` `clip`（clip 只作用于**子节点**，载体是 `rect` / `ellipse` / `path` 自己的轮廓，圆角与旋转都算准，§10）、`blur`（节点级高斯模糊，半径按**屏幕像素**，§D·D2） |
| `rect` | `radius`（夹到 `min(w,h)/2`） |
| `text` | `type.font` `fontSize` `lineHeight` `align` `valign` `anchor` `lines`、`text` / `format`、`value` |
| `path` | `points`（列表）或 `count` + `point`（点函数，值里可引用 `i` 与 `u`）、`closed`、`smooth`（Catmull-Rom）、`tension`；属性值里可引用 `len`（总弧长）与 `head`（= len × progress） |
| 渐变 | `paint.gradient` = linear / radial（+ `color2` 两个色标）、`gradientFrom` / `gradientTo` / `gradientCenter` / `gradientRadius`、`gradientUnits` = object / user。**只作用于填充**，描边永远纯色（§A2）；radial 在非方盒里会拉成椭圆（期望行为） |
| 语义 | 变换 rotate→scale→translate（rect/ellipse pivot 默认盒心，其余 (0,0)）、alpha 沿树相乘、`visible=off` 跳子树、z/layer 全局排序、行距 = 字号 × lineHeight、`\n` 分行、`lines` 只画前 N 行但块高按全部、模板 `{{ }}` 与 `{v}{名字}{t}{frame}{fps}`、`progress` 沿弧长裁剪、`dash` 沿弧长拆段、箭头是 V 线并跟着可见末端 |
| 颜色 | 六个颜色角色 → 宿主主题（`bgAlt` 取主题的 `surface`）；**角色名在表达式里是真颜色**，可 `.r/.g/.b/.a` 取分量（0..1），可 `==` / `!=` 比较 |
| 字体 | `body` / `mono` 两个角色 → 主题里的族名 |

**`blur` 的后端**：场景里写过 `stack.blur`，出图 / 出片就整片走设备上下文后端
（`D3D11 → ID2D1DeviceContext`，D1 账单的前两条已付）。**预览没付第三条账单**：
`--play` 仍走老后端，所以 **blur 在预览窗里看不到**，出图和出片才有。

**还没做**：`math` / `particles`、`path` 的点函数 `.point(i)`（§13.9 仍悬挂）。

`line` 上**没有**渐变属性（G8 已收口：渐变只给填充，而 line 只有墨；要渐变就画一条 path）。

## `errors\` —— 16 条错误夹具（exit 1）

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
