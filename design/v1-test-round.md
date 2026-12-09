# v1 `.mfscene` 测试轮（求值层：几何 / 文字 / 画法）

> 范围：v1 样例 + 46 个夹具 + 自建探针，专找「能写、能链接、但算错 / 画错」的地方。
> **x 层（`scenes\*.xmfscene`）完全没动。**
> 基线（HEAD `50f2ec7`）：Release + Debug、`--selftest-v1` 165、`--check-fixtures` 46、
> `--editor-selftest` 64、`--editor-shot` 全绿。

本轮结束后：`--selftest-v1` **173**（新增 13b/13c/13d/13e/14b/14c，共 8 项，
合并计 173），46 夹具 / 64 编辑器自检 / `--editor-shot` 全绿。

记账规则：**先复现、再记账、验收后才改**。下面「已修」每一条都有
可复现的输入与修后证据；「未修」是已经复现、但需要先定语义或会改面子的账。

---

## 一、已修（有探针 / 自检守门）

| # | 现象 | 依据 | 守门人 |
|---|---|---|---|
| F1 | 闭合 `path` 的 `progress` 丢掉「最后一圈回到起点」那一段：正方形 `progress = 0.9` 只画 3 条边（75%），`(0.75, 1)` 区间内都停在最后一个顶点 | §9.2 `progress` 沿弧长裁剪；README「progress 沿弧长裁剪」 | `--selftest-v1`「闭合 path progress」 |
| F2 | `path` 当裁剪载体时只认 `.points`；`count + point` 的 path **静默不裁**子节点（link 接受、无诊断） | §10：载体是 path 自己的轮廓；§9.3 两种点来源等价 | `--selftest-v1`「clip 认 count+point」 |
| F3 | 带 `paint.color` 的 path 一写 `paint.dash` 就**整块填充消失**（虚线分支只发描边段）；fill-only 的 path 更是什么都不画 | A4：虚线作用于**描边**；A2：填充与描边是两件事 | `--selftest-v1`「dash 不吞 fill」 |
| F4 | `type.lines` 画前 N 行是**先把文字串截短**再排版；`valign = middle / bottom` 时 DWrite 把截短后的块重新居中 / 贴底，可见行从块顶跳到盒底（`lines=1` 三行） | §B2·8：块高按全部行算，逐行出现时下面的行不跳 | `--selftest-v1`「text lines + valign」；像素：修前 `lines=1` 在 y=222，修后在 y=54 |
| F5 | `format` 的格式串直接拼进 `snprintf`：`{t:n}` 把 `double` 当 `int*` 写，**进程 fastfail**（0xC0000409）；`{t:s}` 输出 `(null)` | §B3「printf 简化版」；任何场景文本都不该打崩进程 | `--selftest-v1`「模板格式白名单」 |
| F6 | `paint.width` 负数被 D2D 当正数画出来（A3 明确说负数报错） | A3 | `--selftest-v1`「负线宽」 |
| F7 | `type.fontSize = 0` 让渲染端 `CreateTextFormat` 失败并报**「字体名可能不存在」**（误导且整帧 exit 1）；`type.lineHeight = 0` 把文字块高度算成 0，静默什么都不画 | §5.2 只要求数字；A3「0 合法 = 不画」是线宽，不是字号 | `--selftest-v1`「字号 0」 |
| F8 | 箭头（V 线）固定 `cap = butt`，不继承 `paint.cap` | A5：颜色 / 粗细 / 端头全继承 `color` / `width` / `cap` | 像素：`cap=round` 与 `butt` 差 275 像素；`--selftest-v1` 既有箭头项 |
| F9 | path 裁剪几何用 D2D 默认 **alternate**，自交路径的裁剪区与它自己 `fill` 的 nonzero 区不一致 | §9.4：闭合路径填充用 nonzero；§10：裁剪用自身轮廓 | 无单独自检；与 fill 同一条 winding |
| F10 | `--scrub-check` 的 `hashDrawList` 只混了 kind/xform/box/颜色/宽度/文字，**漏了 points / closed / 渐变 / clipIds / cap/join** 等；progress / dash 的跨帧差异对它是隐形的 | README：scrub-check 是「进度条能随便拖」的守门人 | 扩哈希；现有 `--scrub-check` 全过 |
| F11 | `line` 上的 `stack.clip` link 放行、求值层静默不裁子节点（没有面积） | §10：载体是 rect / ellipse / path；group 已有同款错误 | link 新诊断；`--check` 对复现场景 exit 1 |
| F12 | `text` 的 `.value.t` / `.value.frame` / `.value.fps` 不报错，内置槽静默优先 | 附录 B·B3：「内置 `{t}` `{frame}` `{fps}` 优先，`.value.t` 报错」 | link 新诊断；`--check` 对复现场景 exit 1 |
| F13 | `.point` 没登记 `§5.2` 的值类型，`.point = 5` 只到求值期才报 | §9.3：`.point` 的值是向量（i / u 在求值期绑定） | `v1_types` 补 `point → Vector`；`--check` 现在报「属性 .point 要向量」 |

### 复现片段（修前）

```mfscene
// F1
path p { .closed = on .points = [ (50,50), (250,50), (250,250), (50,250) ]
         .paint.stroke = fg .paint.width = 8 .paint.progress = 0.9 }
// 修前：只画三条边（300/400 = 75%）；修后：左边再向上 120px 到 y=130

// F2
path mask { .count = 4 .point = (150 + 100*cos(u*tau), 150 + 100*sin(u*tau))
            .closed = on .paint.color = rgba(0,0,0,0) .stack.clip = on
            rect child { ... } }
// 修前：clips=0，子节点完全没裁；修后：子节点 clipIds 非空

// F3
path p { .closed = on .points = [ (50,50), (150,50), (150,150), (50,150) ]
         .paint.color = accent .paint.stroke = fg .paint.width = 4
         .paint.dash = (10,5) }
// 修前：27 条全是指令里的虚线描边，没有 fill；修后：第 1 条是整块填充，再 27 段描边

// F4
text t { .place.at=(20,20) .place.size=(300,280) .type.fontSize=60
         .type.lineHeight=1.4 .type.valign=bottom .type.lines=1
         .text="M\nM\nM" .paint.color=fg }
// 修前：M 的墨在 y=222..263（盒底）；修后：y=54..95（块顶）
```

### 改法（只记关键）

- F1 `v1_path.cpp trimByProgress`：闭合路径的段数改成 `n`，最后一圈走
  `pts[n-1] → pts[0]`；`pathLength` 一直就是这么算的，原来两边不一致。
- F2 `v1_scene.cpp` 抽出 `collectPathPoints()`，`evalPath` 与 `pathGeomForClip`
  共用同一份「点表 / 点函数」规则。
- F3 `drawStroked`：`hasStroke` 时才走虚线；先 `emitGeom(visible, fill-only)`，
  再把每段虚线 `emitGeom(d, stroke-only)`。
- F4 `Cmd` 新增 `hasTextClip / textClip`：`text` 保留**全文**（排版位置按全文算），
  由求值层算一个局部坐标的「只留前 N 行」矩形；渲染端用现有 layer 蒙版机制裁掉后面的行。
- F5 `validFormatSpec()` 白名单（flags / width / precision + `fFeEgGaAdiouxX`，不接受
  `*` / 长度修饰符 / `n` / `s`），非法格式报可解释的错误并退回 `%g`。
- F7 `type.fontSize <= 0` / `type.lineHeight <= 0` 在求值层直接报错并跳过该节点。
- F8 箭头 `Cmd` 带上 `cap/join`；`CmdKind::Line` 也走 `strokeStyleFor()`。
- F10 `hashDrawList` 补齐所有会进画面的字段。

---

## 二、已验证、未修（需要先定语义或会改面子）

### O1（高）非均匀 `place.scale` + `place.rot` 的合成顺序会产生剪切

`local = R(pivot) * S(pivot) * T(at-pivot)`（行向量，「先左后右」）的实际效果是
**先旋转、再沿世界轴缩放**。`rect 100×100、rot=45°、scale=(2,1)` 得到的是菱形
（局部 x/y 轴不再垂直），不是「旋转后的 200×100 矩形」。

- v1 §10 原句是 `rotate → scale → translate`，按字面读与代码一致；
- 但旧文档 `docs/language-syntax.md` 明确写「先缩放 → 再旋转 → 最后平移到 at」，
  旧 `scene_eval.cpp` 的注释也说「顺序是缩放 → 旋转 → 平移」（代码实际也反了）；
- A2 的「非均匀 scale 拉椭圆」和一般作者直觉都更像**局部缩放**（先 scale 后 rotate）。

**结论**：语言层需要拍板。若定「局部缩放」，改
`local = S(pivot) * R(pivot) * T(...)` 并同步 §10 的措辞；若定「世界轴缩放」，
在 §10 写清楚「非均匀 scale 会把旋转后的形状剪切成平行四边形」。
目前**没有改**，避免悄悄改变已有一切 `rot + scale` 内容的画面。

### O2（中高）rect / ellipse 的 `paint.dash` / `dashOffset` / `cap` / `join` 是「链接接受、求值层未实现」

- §9.2 的 rect / ellipse 行包含这四个词；A4 说 dash 作用于**所有描边**；
- link 的 `strokeCore` 也把它们收给了 rect / ellipse；
- 求值层 `isHandledAttr(rect/ellipse)` 没有这四个词 → 渲染时打印
  「提示：属性 .paint.dash 在求值层还没实现」，然后**按实线画**；
- 实测 `rect` 的 `dash=(20,10)` 与不写 dash 像素完全相同；`join=round` 与
  `miter` 也逐字节相同（`DrawRectangle` 不接 stroke style）。

这不是「静默」，但支持表（`scenes\README.md`）和 A4 都说已支持。
**要么实现**（按 A4 的起点约定：rect 左上顺时针、ellipse 最右点顺时针；
求值层拆段最稳），**要么把支持表改回「未实现」**。本轮没动，避免在测试轮补功能。

### O3（中）`type.fontSize` 的小数被取整

`FormatKey::size` 是 `int`（刻意为了格式缓存不爆炸）。实测
`fontSize = 20` 与 `20.4` 渲染**逐字节相同**；字号动画只有跨过 `.5` 才动。
`lineHeight` 也走同一个 int 缓存（`key.lineSpacing`），所以
`字号 × lineHeight` 的精确值永远到不了 DWrite。

建议：量化到 0.25 / 0.5 px + 缓存上限，或接受「字号取整」并写进 §B（目前
`type.fontSize` 在 §5.2 只写「数字」，没有整数限制）。本轮没改。

### O4（中）`type.lineHeight` 小于字体自然行高时，没有执行 B2·3 的 `max()`

B2·3 是 `行进距 = max(行内容高, 字号 × lineHeight)`，并假设宿主自然行高 < 1.4em。
实测 `fontSize=40, lineHeight=0.7` 三行 `Ag` 的墨完全连成一片（y=14..93），
因为 pitch 被算成 28（而自然行高约 1.33em ≈ 53）。默认 1.4 不受影响。

需要宿主提供「自然行高」才能正确实现（`TextMetrics` 现在只有 `width`）；
本轮没扩接口，记在这里。

### O5（中）`len` / `head` 只在 `drawStroked` 里可见，不是「path / line 的所有属性值」

§7.1 / §13.11 写的是「`len` / `head` 在 `path` / `line` **的属性值**里可见」。
实现只在 `drawStroked`（paint / dash / arrow 那一段）压 `PathScope`；
`.stack.alpha = len / 400`、`.place.at = (len, 0)` 等会走到
`evalIdent` 的兜底分支，把 `len` 当**枚举值**，报「不能对 枚举 和 数字 做 /」，
节点随后因 NaN 不画。

复现：
```mfscene
path p { .points = [ (0,0), (100,0), (100,100) ]
         .stack.alpha = len / 400 .paint.stroke = fg .paint.width = 3 }
```

两种收口方式：把 `PathScope` 提前到 `evalNode` 的 alpha / transform 之前
（需要先建几何，且 `.count` / `.points` 本身不能引用 `len`，要明确禁止）；
或者把 §7.1 收窄成「paint.* 属性值里可见」，在 link 给明确诊断。本轮没动。

### O6（低-中）裁剪载体 `path` 忽略 `progress`

`pushClipFor → pathGeomForClip` 用完整轮廓（注释也写了「不含 progress」）。
所以 `.paint.progress=0.5 .stack.clip=on` 的 path 把子节点裁到**整条**轮廓，
而不是「已经画出来的那一半」。§10 只说「载体是 path 自己的轮廓」，没提 progress；
这可能是期望行为，也可能是「逐段显现」用法的一个坑。**先记账，不改。**

### O7（低）`gradientUnits = object` 的 path 包围盒用「progress 裁剪后的可见几何」

`emitGeom(visible, ...)` 里 `geomBounds(visible)`。`progress` 动画（不是顶点动画）
会让渐变映射跟着变；A2 只警告「path 的顶点一动画整块渐变会抖」。
是否算预期，取决于「progress 是几何还是画法」；先记账。

### O8（中）link 放过一批「渲染期才报」的缺属性

以下都能通过 `--check`（link 也过），到 `--still` 才报错；而 `--still` 的退出码
仍然是 0（见 O9）。这些都是**静态可判**的缺属性：

| 场景 | 现状 |
|---|---|
| `text t { .text="x" }` | link 过；求值报「text 没有 paint.color」 |
| `line l { ... }`（无 `paint.color`） | link 过；求值报「line 没有 paint.color 就没有墨」 |
| `text t { }`（无 text / format） | link 过；求值报「既没有 .text 也没有 .format」 |
| `rect a { .paint.color=fg }`（无 size） | link 过；求值报「没有 place.size」 |
| `path p { .paint.color=fg }`（无 points / count） | link 过；求值报「既没有 .points 也没有 ...」 |

加 link 检查会动到 `--selftest-v1` 里大量「最小片段」的自检用例（它们本来就
只写被测属性、不写 size/color），所以本轮**没有**加；要加的话得同批给那些用例
补成合法场景，否则精确诊断计数会全红。

### O9（中，工具）`--check` 不跑第 0 帧求值；`--still` / 出片对求值 fatal 返回 0

- 项目 README 写「`--check` 会跑完解析 + 链接 + 第 0 帧求值」，`commands.cpp`
  在 `checkOnly` 分支直接 `return 0`，**没有 evaluateFrame**；
- `--still` / `--frames` 调 `evaluateFrame` 但不看返回值，求值 fatal 只打印，命令仍返回 0。

复现：`gradient = linear` 但没有 `paint.color2`：
`--check` 输出「错误 0、未实现 0」并 exit 0；`--still` 打印
「选了渐变却没给 paint.color2」后仍 exit 0、照常写图。

`--check` 不跑 eval 的一个现实原因：没有 `TextMetrics`，省略 `place.size` 的文字
会必然报错（B4·3 说 `--check` 只有估算）。要么改 README 措辞，要么让 `--check`
带一个「文字量宽失败不算错」的宽松模式。本轮只记账。

### O12（低）`text` / `line` 的多数属性在 `len` / `head` 之外还有「文档与实现分层」问题

见 O5；另外 `--check` 不跑 eval（O9）让 O8 / O11 这类问题在「第一道闸」漏过去。
这两条一起看：**link 的静态检查面**和**支持表**需要一次对账。

### O13（待定）`text` 有 `place.size` 时 `pivot` 默认仍是 (0,0)

B2·7 只对「省略 `size`」写了「没有可用支点（默认 (0,0)）」，暗示有 `size` 时
默认可能是盒心（同 §10 的 rect）。实现里 text 永远走 `hasBox = false`，
`pivot` 默认 (0,0)；所以 `size + rot` 绕的是锚点 / 盒左上（取决于 `anchor`），
不是盒心。现有 `slice-text` 的 `multi` 没有 rot，不受影响；但语义需要拍板。
先记账。

### O14（样例）`hello.mfscene` 的 squiggle 同时写了 `paint.color` + `paint.stroke` + `dash`

F3 修好后，按 A2/A4 这个 path 会**填充**（open path 隐式闭合），样例会多一块灰色
填充；修前它只显示虚线描边。**这不是回归**：`paint.color` 在 path 上就是填充色。
若样例本意是「只要虚线描边」，应删掉 `.paint.color`（场景文件本轮没动）。

### O15（低）`dash` 的零间隔退化成 `1e-9` 段

A4 说「间隔 = 0 合法（退化成实线）」。实现把 0 间隔改成 `1e-9` 继续切段：
`dash=(5,0)` 在 180px 上得到 36 条指令（视觉是实线），指令数从 1 变 36。
可优化成「gap==0 时直接不切段」，但不算画错；先记账。

### O16（低）DWrite 行距取整 / baseline 固定 0.8em

`FormatKey::lineSpacing` 是 int，`baseline = key.size * 0.8f`；所以
「第 k 行的 y = k × 字号 × lineHeight」在像素上会差 ≤0.5×k。默认 1.4 下
通常在半个像素内，先记账（与 O3 同源）。

### O17（低）退化渐变的语义没定

`gradientRadius = 0 / 负数`、`linear` 的 `from == to`、`gradientUnits=object`
但 path 包围盒某一维为 0：D2D 目前都不报错（画出什么都不保证）。
A2 没有定义域条款；要补的话应在求值层报 `§7.4` 的定义域错误，而不是让后端自己处理。

### O18（低）范围诊断缺口

`paint.progress` 超出 0..1、`arrowSize` 负数、`type.lines` 为 NaN、`stack.alpha`
超出 0..1 —— 目前都没有定义域诊断（有的被 clamp，有的不画）。`§5.2` 说范围走
`§7.4` 那条路，但这几项没接上。先记账。

---

## 三、没有发现问题的部分（实测覆盖）

- 46 个夹具、`--editor-selftest` 64 项、`--editor-shot` 均未受影响；
- `--scrub-check` 在 `hello` / `slice-arc` / `slice-path` / `slice-text` /
  `slice-clip` / `slice-gradient` / `slice-shapes` 上全过（扩哈希后）；
- 纹理 / 渐变像素：linear object 在 100×100 盒上 0/50/100% 处颜色分别≈
  (249,0,6)/(126,0,129)/(6,0,249)，与 sRGB 直插一致；
- 文字：valign top/middle/bottom 的整块位置、anchor=(1,1)+right/bottom、
  旋转 + lines、WARP（`--software`）下的 lines 蒙版都实测正确；
- 闭合/开放 path、smooth、dash、arrow、clip 的常规路径都过 selftest 与探针。

---

## 四、下一轮建议顺序

1. **O1**（变换顺序）先拍板——这是唯一一处会整体改变 `scale+rot` 画面的语义账。
2. **O2**（rect/ellipse dash/join）决定「实现」还是「支持表降级」。
3. **O9/O8**（`--check` 求值 + `--still` 退出码 + 缺属性 link 检查）是测试工具链的
   守门人，修完后 O8 / O11 / 模板槽缺失才可能在第一道闸被拦住。
4. **O3/O4**（字号小数 / 行距 max）需要动 `TextMetrics` 与格式缓存，建议合在一起做。
5. **O5/O12** 是零散的语义/诊断收口，适合和上面的 link 检查同批。
