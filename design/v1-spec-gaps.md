# v1 实现中发现的规格缺口（**已全部折进 `mfscene-v1.md`**）

> **状态（2026）**：5 处已全部按下面的"建议"写进 `mfscene-v1.md`，本文件从此只作**依据与实测过程**留档，
> 不再是待决清单。逐条落点：
>
> | 编号 | 落在哪 |
> |---|---|
> | G1 方括号 | §8 标点 |
> | G2 `.` 的两种读法 | §7.2（文法块下面那一条） |
> | G3 `path` 漏箭头 | §9.2 的 `path` 行 |
> | G4 `progress` 前缀 | §9.2 的 `path` 行 + §5.1 |
> | G5 分组规则的 9 处例外 | §5.1 末「已记账的例外」 |
> | G6 缓动与内置函数的语义 | §6（缓动曲线 / 缓动写在起点键）+ §7.3「实现定义」表 |
> | G7 属性值的类型没写 | §5.2（新增一节：属性和类型的对应 + 枚举词表 + 颜色角色） |
> | G8 `line` 有渐变属性但渐变只给填充 | §9.2 的 `line` 行删掉 `paint.color2` / `paint.gradient*`（选了方案 1） |
> | D1 成本（未记录） | 附录 D·D1（实测数字与三条账单） |
>
> 这一份只记**写代码时被真实文件逼出来的**不一致：文档里两句话不能同时成立，
> 或者文档写了一条规则、表里却违反了它。
> 每条的「当初怎么实现」都是按文档里更具体的那一句办的，不是随便选的；理由都写在代码注释里。

---

## M1 · 迁移：`.mfscene` 只走 v1（**已执行**）

**决定**：v1 定稿后成为唯一前端，v0.2 扔掉的顺序是"先内容、后代码"。

**这一轮做了**：

- CLI：`.mfscene` **默认**走 v1（`--v1` 退化成兼容开关）；播放器的场景也走 v1；
  编辑器（`--edit` / `--editor-shot` / `--editor-selftest`）**暂留老路**，因为它的改文本 API
  是基于 v0.2 语法的。（**过期了**：第 2 段之后编辑器也走 v1 —— 见下面第 2 条 ②。）
- 内容：删掉 v0.2 的 8 个场景（poster / wave / freefall / tangent.mfscene / book / selfcheck /
  test / hello）和 39 个错误夹具；v1 的样例与 16 个夹具从 `scenes\v1\` 搬到 `scenes\`。
- 文档：`scenes\README.md` 改成 v1 的支持表；项目 README 顶部加迁移说明，v0.2 的教程章节
  标为"只作历史记录"。

**按顺序做（三条全 ✅，M1 到此收口）**：

1. ✅ 已做：夹具从 16 补到 **46**，覆盖解析 / 链接 / 求值三层；每个夹具头部写
   `# expect: 文案片段`，用 `--check-fixtures` 跑（级联判定：解析 → 链接 → 求值）。
2. 编辑器迁移，分两段：
   - ① ✅ 已做：`--set-value` / `--set-key` 改走 `v1_surgery.cpp`（认多级属性路径 `paint.color`、
     帧表键值、列表值、`@(表达式)` 的时间；只替换源码那一段，改完解析+链接过了才落盘）。
   - ② ✅ 已做（2026-12，五个提交）：编辑器窗口里的视图也搭在 v1 上了。
     - **适配层**：新增 `src/editor_scene.{hpp,cpp}` —— `v1::Scene` → `scene::SceneDecl`。
       属性 key 用完整路径（`paint.color`）；值源三种分别映射（字面量 → `isConstant` +
       `Value{…, line, col, endCol}`；表达式 → `isExpr`，`expr` 留空；列表 → `isExpr`；
       帧表 → `Keyframe{time, over, ease, value}`）。`endCol` 复用 `v1_surgery.cpp` 里那个
       值结尾扫描器（新增 `v1::valueSpanInSource`，只有一份扫描规则）。
     - `editor.cpp` 的 7 处 `scene::parseSceneText` 全部换成「v1 解析 + 链接 + 转换」，
       诊断文案与行列都是 v1 的；预览求值 2 处换成 `v1::prepareScene` + `v1::evaluateFrame`
       （和播放器 / 导出同一个入口、同一个宿主角色映射、真字宽）；着色 / 补全的词法换成
       v1 lexer（`ed::tokenizeForEditor` 做 `TokKind` 映射）。
     - 补全与着色的词表改读 `v1_names`：类型词 / 某类型的属性路径 / 属性枚举词 / 颜色角色 /
       函数名 / 内建值名 / 保留字 / 缓动名。`--selftest-v1` 多了 3 项「名字表对账」
       （160 → **163**），防止那张手写的函数表悄悄和求值层走散。
     - **留下的账**（第 ③ 段 / 后面再算）：
       · 节点表的逐节点归因没接 —— v1 的 `EvalStats` 只给总指令数，`perNode` 空着；
         节点表按「没有归因」显示（标题写明、每行 `—`），不假装每个节点都是 0 条；
       · `.xmfscene` 的 x 层（`let` / `repeat` / `fn`）不能进编辑器了：它不在 v1 里；
       · `editor.cpp` 里两个 `*Impl`（命令行版文本手术）已被 `v1_surgery` 取代，
         留着只因为视图模型还在用 `scene::` 那几个 struct，第 ③ 段连 `scene_*` 一起删。
          **✅ 第 3 段已删**（`8071df5`）。
     - **下面这段是 2026-12 的摸底与推荐做法**（已按它做完，留着当依据，别再从零估）：
       - 耦合面一共约 **130 处**（`scene::NodeDecl` 20 / `TokKind` 13 / `PropDecl` 11 /
         `SceneDecl` 11 / `Value` 8 / `parseSceneText` 7 / `Keyframe` 5 / 补全名字表 9 …），
         不是"重写 7000 行"。
       - **关键发现**：视图只把 `track.isExpr` 当**布尔**用（`editor.cpp` 124/497/564），
         全项目没有"把表达式格式化成文本"的函数 —— 所以**不需要**把 v1 的 `Expr` AST
         翻译成 v0.2 的 `Expr`。适配层让 `isExpr = true` 且 `expr` 留空即可。
       - 做法（推荐，已执行）：**写 v1 → 编辑器视图模型的转换器**（约 300 行），
         编辑器 UI 代码基本不动：
         1. `v1::Scene` → `scene::SceneDecl`：type/name/line/col/children；
            attr 的 key 用 `pathText()`（`paint.color`）；值源三种分别映射
            （表达式 → `isExpr`；帧表 → `Keyframe{time, over, ease, value}`；列表 → `isExpr`）；
            纯字面量 → `isConstant` + `Value{kind, number/vec/color/text, line, col, endCol}`。
            `Value.endCol` 复用 `v1_surgery.cpp` 里那个扫描器（找值的结尾）。
         2. 7 处 `scene::parseSceneText` 换成「v1 解析 + 转换」，诊断用 v1 的文案与行列。
         3. 预览求值 2 处换成 `prepareScene` + `evaluateFrame`（和播放器同一条路）。
         4. 高亮/错误定位：把编辑器的 `scene::tokenize` 换成 v1 的 lexer（TokKind 映射）。
         5. 补全：v1 暴露只读名字表（类型词 / 某类型的属性路径 / 属性枚举词 / 颜色角色 /
            函数名 / 内建值名）。
       - 做完 ③ 才有可能：删 `scene_*` 的解析器与求值器（视图模型那几个 struct 会被编辑器
         继续用，所以它们要**改名搬进编辑器自己的头**，不算"留着 v0.2"）。
3. ✅ 已做（2026-12，三个提交）：删掉 v0.2 前端代码（`scene_*`：词法 / 解析 / 求值 / 场景模型）。
   - ① `94ccd88` 视图模型挑出来、改名 `scene::` → `ed::`、搬进 `src\editor_model.hpp`
     （NodeDecl / PropDecl / Track / Keyframe / Value / ValueKind / Ease / WidthRole / ColorRole /
     SceneDecl / EvalStats / Token / TokKind / Diag）；编辑器从此不 include 任何 `scene_*`，
     只剩 `scene\v1\*`。没搬的（FontRole、采样、文字模板、诊断排版、角色解析）和几个在编辑器里
     恒为空的字段，逐条记在那个文件的头注释里。
   - ② `fb074b9` 播放器删掉 v0.2 分支：`loadScene` / `evaluateFrame` 只剩 v1 一条路，
     `useV1` 与 `--v1` 兼容开关一起退休。
   - ③ `8071df5` 删 `scene_lexer / scene_parser / scene_expr / scene_formula / scene_eval`
     与 `scene_types.hpp`（6160 行），vcxproj 同步；`editor.cpp` 里那两个 `*Impl` 同批删掉。
   - **这三件事做完，才算真正"扔掉 v0.2"** —— 现在 `src\scene\` 下只剩 `v1\`。
     `--selftest`（v0.2 前端自检）早就随它的场景一起删了；现在的守门人是
     `--selftest-v1`（185 项）+ `--check-fixtures`（46）+ `--editor-selftest`（64）。
     测试轮又给求值层 / link 补了 20 项，另见 `design\v1-test-round.md`。

**收口之后又修的一笔（`06b4424`）**：改值只替换「这个值在源码里占的那一段」，而那一段有两处
是错的 —— 都出在 `v1_surgery.cpp`，第 3 段验收时撞出来的（第二处是新加的值区间自检当场抓到的）。

- **帧表键的值把缓动名一起圈了进去。** `@2 1 easeInOut;` 的值只是 `1`，扫描器却按
  「属性的整个值」的规则一路扫到 `;`。于是 `--set-value …@1 0.8` 落盘成 `@2 0.8;`：
  缓动没了、曲线跟着变 —— 而 `@2 0.8;` 是合法的 v1，解析、链接、落盘三道闸门都不拦。
- **`valueSpanInSource` 的 `endCol` 实际是开区间**，编辑器和它对接的那几处
  （`applySpanText`、改值框预填、拖关键帧的 `drag.len`）却按闭区间在用，正好多圈一格：
  双击那个键，框里圈的是 `1 easeInOut;`，一提交把 `;` 吃掉，改完解析失败。
  同一个错在两条路上症状相反 —— 命令行**不出声**地改坏，窗口里**大声**拒绝。
- 修法：`SpanMode`（`Value` / `KeyValue` / `Word`）替掉原来那个 `bool stopAtSpace`；
  `KeyValue` 再摘掉尾巴上的缓动词，但**键值本身就叫 `linear` 的不摘**（`{ @0 linear; }`
  是枚举键值）。`endCol` 改成闭区间，和编辑器那一侧对齐。
- 顺手补的一处：`commit()` 写回时补上原文件的 BOM。读的时候 `loadSceneSource` 把 BOM
  剥了，写回去不补就等于「改一个值顺手删了 BOM」，带 BOM 的场景上「改完再改回去逐字节
  相同」这条验收静默失效。
- 守门人：`--selftest-v1` 多一项「源码值区间」（164 → **165**，8 个片段：常量 / 键值 /
  键值里是表达式 / 键值就是缓动名 / 时间词 / 括号带空格）；`--editor-selftest` 多三项
  （61 → **64**：改值框只圈住值 / 缓动还在 / 改回逐字节还原，走真文件来回改一次）。

**注意**：`scenes\*.xmfscene`（x 层方言：tangent / integral-x4 / probes / fx）没动 ——
它们不是 `.mfscene`，v1 也读不了；x 层**等 `.mfscene` 这轮测试做完再议**，现在不在范围内。

---
## G1 · §8 的标点表没有 `[` `]`（解析期）

**现象**：§8 列的标点是 `{ } ( ) , ; @ . = + - * / % ^ < <= > >= == !=`，**没有方括号**。
但 §9.3 的点表写的是 `.points = [ (x,y), (x,y), … ]`，§13.10 的多段虚线写的是 `dash = [6,2,1,2]`。

**现在的实现**：词法收 `[` `]` 两个 token，但**只有属性值的最外层**能用 —— `parseExpr` 里没有 `[`
分支，所以 §12「表达式里仍然没有列表」没有被破坏，`[` 也不可能是别的意思。

**建议**：§8 的标点表补上 `[ ]`，加一句"方括号只出现在属性值里（§9.3），表达式里没有列表（§12）"。

---

## G2 · §3「换行 = 空白」让 `.` 有两种读法（解析期）

**现象**：

```
stack group {
  .place.at = (960, 540)
  .place.pivot = (0, 0)
}
```

`.place.at` 的值 `(960, 540)` 后面紧跟的 `.` 到底是 **§7.2 的 postfix 取分量**，
还是 **下一条属性的开头**？两句都合法，光看 token 分不出来。

**现在的实现**：按 §7.2 的字面写法 `postfix := primary ("." ("x"|"y"))*` 收窄 ——
**只有 `.x` / `.y` 算取分量**，其余的点一律是"下一条属性"。
两种写法都验过：`(0, 1).y` 是取分量；`(1920, 1080)` 换行后 `.duration` 是新属性。

**代价**（已知、目前无害）：值的后面紧跟一条**名字就叫 `x` 或 `y`** 的属性时会被吃掉。
v1 的属性表里没有这种顶层名字 —— `.value.x` 走的是属性路径循环，不经过表达式。

**建议**：在 §7.2 或 §3 补一句"在值的位置上，`.` 后面只有 `x` / `y` 是取分量，其余的点都是下一条属性"。

---

## G3 · §9.2 的 `path` 那行漏了 `paint.arrow` / `paint.arrowSize`（链接期）

**现象**：§9.2 的 `path` 属性表里没有 `arrow` / `arrowSize`；但附录 A·A5 明说
「只给 `line` 与**开放** `path`」。

**交叉证据**：§5.1 的分组规则要求"出现在两个以上类型里的属性进组"，而 `arrow` / `arrowSize`
已经在 `paint` 组里了 —— 规则本身就说明它们本该出现在 ≥2 个类型。补上 `path` 之后规则才自洽
（`--selftest-v1` 的 §5.1 审计会把这件事钉住）。

**现在的实现**：`path` 收下 `paint.arrow` / `paint.arrowSize`。

**建议**：§9.2 的 `path` 行补 `paint.arrow paint.arrowSize`。

---

## G4 · §9.2 的 `path` 行把 `progress` 写成了平铺（链接期）

**现象**：§9.2 的 `path` 行是 `closed smooth tension progress`（平铺），而 §5.1 与附录 A·A7 明说
「`progress` 因为同时出现在 `line` 与 `path` 而进组，**暂归 `paint`**」。同一份文档里两种写法。

**现在的实现**：`path` 用 **`paint.progress`**（规则 + A7 的说明 > §9.2 行末一个裸词）。
写 `.progress` 会报"path 的 progress 也在 paint 组里"，带提示。

**建议**：§9.2 的 `path` 行改成 `paint.progress`。

---

## G5 · §5.1 说「规则可机械检查」，但表和规则有 9 处对不上（链接期）

§5.1 的规则：**出现在两个以上类型里的属性进组，只在一个类型里出现的平铺**；
原话是"规则可机械检查，不用逐条判"。

把 §9.2 / §B1 / §4 / §10 的表逐条抄下来之后，机器检查出 **9 处不一致**：

| 属性 | 实际出现 | 现状 | 按规则应 |
|---|---|---|---|
| `from` / `to` | 只有 `line` | `place.from` / `place.to` | 平铺 `.from` / `.to` |
| `font` `fontSize` `lineHeight` `align` `valign` `anchor` `lines` | 只有 `text` | `type.*` | 平铺 |

后 7 个 §5.1 自己说明了（"今天只有 `text` 用它，按本规则够不着"），所以是**已知例外**；
**前 2 个（`from` / `to`）文档没有提**，是新发现的。

**现在的实现**：表按 §9.2 抄（表是权威），9 处偏差**写死在 `--selftest-v1` 里**，改表会立刻报警。

**建议**：§5.1 补一个"例外的说法"，二选一：

1. **承认命名归属优先**（改动小）：加一句"`place.from` / `place.to` 与 `type.*` 属于**命名归属**，
   不按出现次数推导；规则只用于新增属性"。这样 `A7` 的"前缀只给会撞的词"也不受影响。
2. **严格按规则**（改动大）：`from` / `to` 改成平铺，`type.*` 整组推迟开组。
   代价是 `line` 的写法变成 `.from` / `.to`，且 §A7 那句"`from`/`to` 撞 `place`"要重写。

---

## G6 · 缓动与内置函数只给了名字，没给语义（求值期）

**现象**：§6 说缓动是 `linear` / `easeIn` / `easeOut` / `easeInOut`，但没给曲线；
§7.3 列了 21 个函数，但 `fade(c,a)` 是"叠乘 alpha"还是"把 alpha 设成 a"、`smoothstep`
要几个参数、`hash(x)` 输出什么区间、`lerp` 夹不夹取 —— 都没写。

**这类不是"两句话打架"，是"留白"**：不写也能实现，但换个人实现就会出不同的画面，
而动画引擎最怕的就是这个。所以第一步实现时把它们**定死并记账**。

**落点**：§6 的缓动（二次曲线 + "缓动写在起点键上"）；§7.3 的「实现定义」表
（参数个数 / `smoothstep` / `lerp` / `fade` / `mix` / `hash` / `and`·`or` 短路 / `%` 的符号）。

---

## G7 · "哪个属性收哪种值"原文没写（类型期）

**现象**：§7.1 定了五种值，§9.2 / §B1 列了每个属性叫什么，但**两者之间没有桥**：
`place.at` 收向量、`place.rot` 收数字、`stack.visible` 收 `on` / `off` ——
这层对应关系原文一处也没写，枚举词表（`left` / `center` / `right` 之类）同样没有。

**为什么必须补**：不补就没法静态查错。`paint.color = on` 要到渲染那一帧才会炸，
而场景是"任意帧直接求值"的（§2）——等渲染才炸等于没有守门人。

**落点**：新增 **§5.2 属性值的类型**。顺带定死三件原文没说的：

- `place.rot` 是**弧度**（不是角度）；
- `place.scale` **数字和向量都收**（等比 / 非均匀，A2 的椭圆靠后者）；
- `type.align` / `type.valign` 的词表（原文只给了属性名）。

---

## G8 · `line` 的属性表里有渐变，但 A2 说渐变只给填充（**未决**）

**现象**：§9.2 的 `line` 行写了 `paint.color2` / `paint.gradient*`，
但附录 A·A2 明说「渐变**只给主色**，`stroke` 永远纯色」；而 §A7 说「`line` 的 `color` 就是它自己的墨」——
墨是描边而不是填充。两条一起读，`line` 上的渐变无处安放：
拿来当填充没有面可填，拿来当描边又违反 A2。

**结论（已定）**：采取方案 1 —— §9.2 的 `line` 行删掉 `paint.color2` / `paint.gradient*`，
A2 的「渐变只给主色」保持全局成立。`line` 上写这两个词现在是**硬错**（"不认识的属性"），
并附一句提示"渐变只给填充；要渐变就画一条 path"。其余类型（rect / ellipse / path）的渐变
完整实现（linear / radial × object / user）。

**建议**：二选一 ——

1. **承认 §9.2 的 `line` 那行是抄多了**：删掉 `paint.color2` / `paint.gradient*`，
   A2 的「渐变只给主色」保持全局成立；
2. **扩展 A2**：允许 `line` 的渐变作用在**墨**上（渐变描边），那就要回答
   「`gradientUnits = object` 对一条线意味着什么」——`|to−from|` 有一维是 0（水平线高度为 0），
   映射会塌掉，得另立规则。

实现倾向于 1（改动小、语义自洽），但那会动 §9.2 的表，所以要人来定。

---

## 附：D1 的实测数字

`附录 D·D1` 的「成本（未记录）」已有实测数字，见 `probe-d1-blur.md`
（不换 API ≈ 141–181 ms/帧；换 DeviceContext + GaussianBlur ≈ 1–2 ms/节点），已折进 D1。
