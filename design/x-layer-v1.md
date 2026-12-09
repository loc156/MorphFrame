# `.xmfscene` v1（最小糖层）决策记录

> **状态**：第一版已实现（2026-12）：解析 / 脱糖 / `--desugar` / `--fmt` / `--selftest-x` /
> `--check` / `--still` / `--scrub-check` / `--check-frames` 已通；验收样本 56 节点 /
> 315 属性 / 30 帧表，0/3.5/7.5/9.5 四帧与 m 参考逐像素相同；repeat 诊断带
> 「第 k 轮，i=…」。第二批的 **template / inherit（结构模板，带参数、子节点和按名覆盖）**
> 也已落地。**编辑器 / `--set-value` 第一版已接**：编辑器打开 x 源文本、预览走脱糖，
> 生成节点的数据面板只读；`--set-value` / `--set-key` 只改手写节点。
> `--editor-selftest` 对 x 跑 9 项（见 §13 的账）。
>
> 范围按 `design\m-case\FINDINGS.md` 的结论收窄：
> 只做 `let` / `fn`（表达式）/ `repeat` / `repeat` 体内的局部 `let` / 值列表，
> 以及结构级 `template` / `inherit`（带参数、默认值、模板体子节点、按原名覆盖）。
> **不做**模板继承模板 / 模板体里的 x 语句 / 节点宏 / 节点引用。
>
> 依据：`design\m-case\fourier-square.mfscene`（437 行当前 m 案例）和
> `design\m-case\FINDINGS.md`（痛点计数）。验收样本：
> `design\x-layer\fourier-square.xmfscene`（本文件同目录）→ 应脱糖成上面那份 m 的等价物。
>
> 取代：`docs\language-syntax.md` §12 的旧 x 描述（v0.2，已随前端删除，只作历史）。

---

## 1. 定位与硬约束

- `.xmfscene` = `.mfscene` 的**同语义写法** + 加载期糖；脱糖产物必须是合法 `.mfscene`。
- 糖只在加载期起作用：没有新运行时概念、没有帧间变量、没有求值顺序、没有新指令。
- 一条渲染路径：x 脱糖成 v1 的 `Scene` 后，和 m 走同一个 link / eval / render。
- 错误分两层报：**x 宏错误**（名字、参数、repeat、常量上下文）与**核心错误**（类型、属性、求值），不混。
- 核心不得依赖 x：删掉 x 前端，m 侧一行不用改。

## 2. 文件与词法

- 扩展名闸门：x 语法只在 `.xmfscene` 里合法；`.mfscene` 里出现 `let` / `fn` / `repeat`
  报「只在 .xmfscene 里能用」；`.xmfscene` 走 x 前端，不再先当 m 解析。
- 注释、字符串、数字、转义与 m 完全一致（复用同一个 lexer）。
- `let` / `fn` **一行一条，行尾结束**（trailing `#` 注释允许）。不跨行；表达式里不能靠
  换行续写。这是 x 独有的宏行规则；m 的「换行 = 空白」不变。
- `repeat` 用 `{ }`，可以跨行；体内是「局部 `let` 行 + 节点」。
- 名字：`[A-Za-z_][A-Za-z0-9_]*`。不 shadow：
  - 内置值：`t` `frame` `fps` `pi` `tau` `e`；
  - 上下文内建：`u`（path 的 `.point`）、`i` / `v`（repeat 下标 / 值）；
  - 已定义的顶层 `let` / `fn` 名字（重复定义也报错）；
  - `repeat` 的下标名和局部 `let` 名在同一个 repeat 体里也不能重名。
- `$` 只出现在 repeat 体里的**节点名**中，形式 `$<下标名>`（本文件假设下标变量叫 `i` / `k` / `j`）；
  其它地方出现 `$` 报错。名字里不能用值 `v`。

## 3. `let`

```text
let NAME = <值源>
```

- 值源三种：表达式 / 帧表 `{ @… …; }` / 列表 `[ … ]`。
- 只能引用**前面**定义的 `let` / `fn`；不能自引用；重名报错。
- 表达式 `let` 可以含 `t`（用在属性值里没问题）；帧表 `let` 的**键**必须是常量，
  值可以含 `t`（和 m 的帧表规则一致）；列表 `let` 的每一项必须是常量。
- 用法：
  - 表达式 `let`：可以出现在任何表达式位置（属性值、`@` / `over`、列表项、repeat 计数）。
  - 帧表 `let`：只能作为**属性值**使用；每个使用处深拷贝一份独立表（§13.3 的副本语义）。
  - 列表 `let`：只能作为 `repeat` 的列表源；不能进表达式、不能索引。
- 示例：

```mfscene
let x0 = 150
let prog = clamp((t - 1) / 9, 0, 1)
let appear = { @0 0; @0.8 1 easeOut; }
let harmonics = [1, 3, 5, 7, 9]
```

- 编译期内联：每个使用处深拷贝表达式树 / 值源；运行时零改动。
- 不能把 `let` 当节点名、不能把节点名当值；两个命名空间分开。

## 4. `fn`

```text
fn NAME(a, b) = <表达式>
```

- **只做表达式函数**：函数体是一个表达式，返回一个值；不写 `{ }`、没有语句、没有 `return`。
- 参数是名字，按值代入；实参是表达式。
- 只能引用**前面**定义的 `let` / `fn`；**不支持递归、前向引用、重载**。
- 返回类型不声明：内联后交给核心的 link / 类型检查；x 层只查「名字认不认识 / 参数个数」。
- 可以返回数字、向量、颜色、字符串、枚举（都是 m 表达式已有的值）；
  调用处能不能用由核心属性类型决定（x 层不抢这个检查）。
- 可以出现在任何表达式位置；放进 `@` / `over` 时，内联后的表达式必须是常量
  （不含 `t` / `frame` / `fps` / `u`），否则是 **x 层错误**。
- 参数名不能是内置 / 上下文内建 / 已定义的顶层名字（见 §2）：这样内联不会发生捕获，
  实现不需要 alpha 重命名。
- 示例：

```mfscene
fn px(s) = 150 + 1350 * s
fn s1(x) = sin(x)
fn s3(x) = s1(x) + sin(3 * x) / 3
fn psum(x, k) = 4 / pi * if(k == 1, s1(x), if(k == 3, s3(x), …))
fn t0(idx) = 1.2 + 0.9 * idx
```

- 内联规则：实参先代入函数体（加括号防优先级），再递归展开 `let` / `fn`；
  同一个 `fn` 被调用 N 次就展开 N 份（不共享、不缓存）。
- **不做**：节点集合 / 宏 / `fn` 体里写节点。节点复用交给 `repeat`（第二批再看模板/继承）。

## 5. `repeat`

```text
repeat <计数> as <i> { … }
repeat [<常量表达式>, …] as <v>, <i> { … }
repeat <列表let名> as <v>, <i> { … }
```

- 计数：常量表达式（可用 `let` / `fn`），求值成整数，范围 **1..4096**。
- 列表：`[ … ]` 字面量，或一个列表 `let` 的名字；长度 1..4096；每一项必须是常量。
  **第一版列表项只收数字**（够 `repeat` 用；向量 / 颜色 / 字符串以后再加）。
- 体：
  - 开头可以写 0..N 条**局部 `let`**（只允许表达式，不允许表和列表），
    作用域是本轮 repeat 体的剩余部分；可以引用外层 `let` / `fn`、`v`、`i` 和前面的局部 `let`；
  - 然后是节点（任意 m 节点，`global` 除外）。
  - **不能嵌套 `repeat`**；不能在 `fn` / `let` 里写 `repeat`；局部 `let` 里不能再定义 `let` / `fn`。
- `i` / `v` 是编译期常量：在表达式、`@` / `over` 键里都替换成字面量（`i` 是整数，`v` 是列表项）。
- 节点名模板：体内**每个有名节点**的名字必须含 `$<下标名>`；展开时把 `$i` 换成十进制下标。
  名字里不能用 `v`。生成后的名字必须全场景唯一（和作者手写的名字撞了要在 x 层报错）。
- 展开顺序：按源码顺序；每个节点克隆一份；局部 `let` 不产生节点；`z` / 声明顺序保持不变。
- 示例：

```mfscene
repeat harmonics as n, i {
  let c = 4 / pi / n
  let h = 120 * 4 / pi / n
  rect coef$i { .place.at = (1580 + 52 * i, 920 - h) .place.size = (36, h) … }
  text coefLabel$i { … .value = c … }
}
```

- 上限：单次 4096；展开后节点总数 <= 100000；展开后的表达式树大小设一个上限（实现定，
  超了报 x 层错误，不交给核心 OOM）。

## 6. 值列表

- 列表只出现在两个地方：`let` 的值、`repeat` 的列表源；**m 的表达式里仍然没有列表**（§12）。
- 列表项必须是常量表达式；**第一版元素只支持数字**（`repeat` 的计数/坐标够用）。
- 列表是只读的：没有 `list[i]`、没有 `map` / `filter` / 拼接；循环只由 `repeat` 提供。
- 第一版不要求列表能作为属性值（m 的 `.points` / `.dash` 列表是另一条语法，不受影响）。

## 6.5 `template` / `inherit`（第二批，结构模板）

```text
template <模板名> <基类型> [(p, q = 表达式, …)] {
  .attr = 表达式/值源
  子节点 = 普通 m 节点（可嵌套）
}
inherit <模板名> <实例名> [(实参, …)] {
  .覆盖属性 = …        # 按完整路径替换模板里的同名属性；新路径追加
  子节点 / repeat / inherit
}
```

- 模板体 = **属性 + 普通 m 子节点**（子节点可嵌套）。模板体里的子节点不能写
  `let` / `fn` / `repeat` / `inherit` / `template`，也不能是 `global`。
- 模板体里的每个子节点都必须**有名字**；实例化时名字加「实例名_」前缀：
  实例 `back` 的 `title` → `back_title`，再下一层 `sub` → `back_title_sub`。
  repeat 里实例名先展开 `$i`，所以前缀自带下标；生成后全场景唯一。
- 模板子节点先实例化，`inherit` 体的子节点追加在后面。
- 实例按**模板里的原名**覆盖模板子节点属性：`text title { .text = "…" }` 改的是
  生成后的 `back_title`；嵌套同理（`group box { text label { … } }` → `back_box_label`）。
  **实际生成名（`back_title`）不用于覆盖**。
- 覆盖必须类型一致（模板里是 `text`，覆盖也写 `text`）；覆盖体只能改属性、递归覆盖
  已有的模板子节点，**不能新增子节点**——新子节点写在外层 `inherit` 体里。要换内容优先用模板参数。
- 模板是顶层声明；必须在 `inherit` 之前定义。模板名和 let/fn 不混用（同名报错）。
- 参数是**裸名字**，在模板体的属性表达式和模板子节点表达式里都可见；
  不能遮蔽内置名 / 顶层的 let/fn/模板。
- `参数 = 默认值`：默认值可以引用前面的参数；没有默认值的参数必须在 `inherit` 里给。
  实参按位置传，多给报错、少给报错（除非有默认值）。
- `inherit` 的实例会展开成模板的**基类型**；实例名必须给，repeat 体内仍用 `$i`。
- 模板根属性先放，`inherit` 体的同名属性**替换**（不追加），新属性按书写顺序追加。
- 作用域：模板体（含子节点）看「定义处的 let/fn 快照 + 参数」；
  `inherit` 的覆盖属性 / 子节点看调用处的 let/fn，看不到模板参数。
- `inherit` 可以写在顶层、节点体里、repeat 体里，也可以嵌套在另一个 `inherit` 体里。
- 诊断：模板里节点/属性的错误带 `（inherit 模板名）`；在 repeat 里再叠一层
  `（repeat 第 k 轮，i=…；inherit 模板名）`。行号指向模板声明处。
- `--desugar` 只输出实例，不输出 `template` 声明。
- 示例：`design\x-layer\template-card.xmfscene`（卡片模板 + 标题/副标题子节点，
  实例按原名覆盖两个子节点的 `.text`）。

第一版没做：模板继承模板、模板体内的 `repeat` / `inherit`、命名实参、可变参数、
unused 模板的函数体/默认值校验。

## 7. 常量上下文

- `@` 和 `over` 后面的表达式必须是常量：只允许数字字面量、常量 `let`、常量 `fn`、
  `pi` / `tau` / `e`、已替换的 `i` / `v`。
- 不允许 `t` / `frame` / `fps` / `u`；不允许引用一个含这些的 `let` / `fn`。
- 检查放在 x 层（脱糖前/后都行），报错要指回 **x 行**，并说明是「时间位置」。
- 帧表的**值**不受这条限制（可以含 `t`）；只有键和 `over` 受限。

## 8. 脱糖规则（x → m）

| x | 脱糖后 |
|---|---|
| 表达式 `let` | 使用处深拷贝绑定的表达式树，加括号 |
| 帧表 `let` | 使用处深拷贝整张表（键 / 值 / 缓动 / `over`） |
| 列表 `let` | `repeat` 展开时取列表项；不产生 m 语法 |
| `fn` 调用 | 实参代入参数，函数体加括号，递归展开 |
| `repeat N as i` | N 份节点克隆；`i` 换整数；`$i` 换下标 |
| `repeat [..] as v, i` | 每项一份；`v` / `i` 换字面量 |
| 局部 `let` | 在该轮体内代换；不产生节点 |
| `@(t0(i))` | 先展开 `t0(i)`，再换 `i`，得到常量表达式（核心折叠） |

- 脱糖产物是 v1 的 `Scene` AST，不经过「生成文本再解析」——避免二次解析和位置漂移。
- `--desugar` 需要把 AST 打印回 m：固定格式、无注释、数字/颜色保精度（最短往返）、
  同一份打印器将来做 `--fmt`。
- 源映射：第一版把展开出来的节点 / 属性设成 **x 源的行列**，核心错误因此指回 x 文件；
  `repeat 第 k 轮` 的轮次标注还没做（§13 的账）。

## 9. 错误与诊断

x 层错误（示例）：

- `let` / `fn` 未定义、在前、重名、遮蔽内置名；
- `fn` 参数个数不对、递归 / 前向引用；
- `repeat` 计数不是常量 / 越界、列表为空 / 非常量、嵌套 repeat；
- repeat 体内有名节点缺 `$i`、名字撞车、局部 `let` 不是表达式；
- `@` / `over` 里出现 `t` / `u` 或含 `t` 的 `let` / `fn`；
- 展开节点 / 表达式超上限。

核心错误（示例）：属性不存在、值类型不对、求值除零。两类都带 `路径:行:列`；
x 错误额外带「x 层」标记；repeat / inherit 展开出来的错误带
`（repeat 第 k 轮，i=…；inherit 模板名）` 来源注记。

## 10. CLI / 工具链

- 统一入口：按扩展名分派（`.mfscene` → v1；`.xmfscene` → x→m），
  link / eval / render 只有一条路。现有 10 个 `parseScene` 调用点收进这个入口。
- `--desugar`：只对 `.xmfscene` 有效；成功时把规范 m 打到 stdout，
  失败时打 x 诊断到 stdout（和其他诊断一致）、退出 1；不链接、不渲染。
  PowerShell 5.1 的 `>` 会写 UTF-16，落盘用 `| Out-File -Encoding utf8`（`cmd /c` 的 `>` 也行）。
- `--fmt`：`.mfscene` → 规范 `.mfscene`（同一打印器，幂等）；`.xmfscene` 上等价于
  `--desugar`（先脱糖再打印）。不链接、不渲染。
- `--check`：x 解析 + 脱糖 + 链接；先报 x 错误，再报核心错误。
- `--still` / `--scrub-check` / `--check-frames` / `--link` / `--ast`：
  对 x 走同一条脱糖后的管线；`--ast` / `--link` 打印脱糖后的 m 结构。
- `--play`：播放器直接读 `.xmfscene`，在内部 `parseX → desugar → link → prepare`；
  按 `R` 重读的仍是 x 源，错误面板显示 x 诊断。
- `--edit` / `--editor-shot`：编辑器打开 x 源文本，词法按 `$` 放开；预览 / 节点树 /
  数据面板走脱糖后的 v1 场景。`repeat` / `template` / `inherit` 生成的节点和属性
  `generated`，数据面板只读（双击改值 / 拖关键帧会给明确提示）；手写节点仍可改。
  编辑器保存时 `parseX → desugar → link` 全过才写盘。
- `--set-value`：只改**手写节点**的属性（`x::setValueInFile`）；生成节点直接拒绝。
  支持常量和 `@序号` 帧表值。
- `--set-key`：只改**手写节点**帧表的关键帧时间（`x::moveKeyframeInFile`）；生成节点拒绝。
- `--editor-selftest`：对 x 跑 9 项：x 解析 / 脱糖、注释写盘与撤销、x 语法错误不写盘、
  手写属性改值与撤销、生成属性只读。m 的 64 项仍是原来那套。
- 生成节点的数据面板编辑（源映射）仍未做；生成属性只能改源码。
- `--check-fixtures-x`：跑 `scenes\errors-x\` 的 18 条 x 夹具；头部同一套
  `# expect: 文案片段`，可选 `# at: 秒` 给求值夹具。
- 夹具：`--selftest-x` 用内存用例 + 验收样本；`--check-fixtures` 的 46 条、
  `--selftest-v1` 的 189 条**不动**。

## 11. 验收（第一版结果）

1. `design\x-layer\fourier-square.xmfscene`（267 行）脱糖后，和
   `design\m-case\fourier-square.mfscene`（437 行）**节点 / 属性 / 帧表一一对应**：
   56 节点 / 315 属性 / 30 帧表；0 / 3.5 / 7.5 / 9.5 四帧 PNG **逐像素相同**（max diff 0）。
2. 两份文件各自 `--check` 0 错、`--scrub-check 16` 通过、`--check-frames 20` 无运行期问题。
3. `--desugar` 输出能重新 parse + link；`--fmt` 对 m 幂等（打印两次逐字节相同），
   x 上 `--fmt` 等价于 `--desugar`。
4. `--selftest-x` 59 项：let 三种、fn 组合 / 常量上下文 / 参数个数 / 返回向量、repeat 计数 / 值列表 /
   列表 let / 局部 let / 名字模板 / 嵌套、`let` 不能跨行、m 仍拒绝 `$`、
   repeat 的链接/求值轮次注记、`--fmt` 幂等、template 默认值 / 传参 / 默认引用前参 /
   缺参 / 多参 / 前向 / 重名 / 遮蔽、inherit 覆盖 / 子节点 / 嵌套 / repeat、
   结构模板的前缀 / 重复实例 / 嵌套 / 缺名 / x 语句 / global / 撞名，
   模板子节点按名覆盖 / 嵌套覆盖 / 新子节点 / repeat 覆盖 / 类型不符 / 覆盖体新增，
   验收 drawlist 四帧 hash，`--set-value` / `--set-key` 手写节点 / 生成节点拒绝。
5. 模板样例 `design\x-layer\template-card.xmfscene`（结构版）的 `--check` 0 错、
   `--still` 出图；实例子节点名 `back_title` / `back_sub`，并按原名覆盖 `.text`；
6. `--check-fixtures-x` 18 条：解析 / 脱糖 / 链接 / 求值四层各有夹具，全部命中；
7. `--play` 对 x 冒烟：`design\x-layer\template-card.xmfscene` 能读出 4 节点 / 2.00s
   并画出首帧；错误 x 源在窗口里显示 x 诊断，按 R 重读；
8. `--edit` / `--editor-shot` 对 x 冒烟：`template-card.xmfscene` 能打开、显示 x 源文本、
   预览 4 节点；`--set-value` / `--set-key` 对手写节点能改，生成节点明确拒绝；
9. `--editor-selftest` 对 x 9 项：x 解析 / 脱糖、注释写盘与撤销、x 语法错误不写盘、
   手写属性改值与撤销、生成属性只读；
10. 基线：Release + Debug、189 / 46 / 64 / editor-shot 全绿。

## 12. 明确不做（本批）

- 模板继承模板、模板体内的 `repeat` / `inherit`、命名实参 / 可变参数；
- 节点宏 / `fn` 返回节点；节点引用 / 轨道引用（`A.at`）；
- 嵌套 `repeat`；`let` / `fn` 写在节点块里（顶层 + repeat 体局部 let 之外）；
- 运行时变量、跨帧状态、语句级 `if`、别名（`&&` / `||`）、`include` / 多文件；
- 把 `math` / `particles` / `glow` / `grid` / `curve` 复活成 x 糖（它们是核心或死词）；
- x 生成节点的数据面板编辑（`repeat` / `template` / `inherit` 的源映射）、
  x 编辑器自检、`--set-key` 对 x。

## 13. 实现顺序与账

已做：

1. x 词法 / 语法（复用 m lexer；`$` 只在 x 打开；let / fn / repeat / 局部 let / 列表）；
2. 作用域与常量检查（let/fn 前向引用、重名、遮蔽、fn 参数个数、`@`/`over` 用 v1 求值判常量）；
3. 脱糖（内联 / 展开 / `$i` 名字 / 局部 let / 列表 let）；
4. `--desugar` + AST → m 打印器（优先级、帧表键括号、数字保源码文本）；`--fmt` 对 m 幂等；
5. 统一入口 + 扩展名闸门（`.mfscene` 里写 let/fn/repeat 给「改扩展名」提示）；
6. repeat 轮次诊断：展开节点的 `origin` 进 link / eval / prepare 的诊断文案；
7. 第二批：template / inherit（结构模板 + 位置参数 + 默认值），模板体可带普通子节点，
   实例化时加「实例名_」前缀；实例可按模板原名覆盖子节点属性（可嵌套）；
8. `--selftest-x` 59 项（含验收 drawlist / set-value / set-key）+ `--check-fixtures-x` 18 条 + 验收样本；
   `--check` / `--play` / `--still` / `--scrub-check` / `--check-frames` / `--link` / `--ast` 对 x 生效；
9. x 编辑器第一版：`--edit` / `--editor-shot` 打开 x 源文本、预览走脱糖；
   生成节点数据只读；`--set-value` / `--set-key` 支持手写节点；`--editor-selftest` 9 项。

还没做（下一批）：

- 模板继承模板、模板体内的 `repeat` / `inherit`、命名实参 / 可变参数；
- x 生成节点的数据面板编辑（源映射）；
- 列表项的类型（现在只收数字）、unused fn / 模板默认值的检查；
- 节点宏 / 节点引用 / 轨道引用。
