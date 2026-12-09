# x 层案例 01：方波的傅里叶合成（`let` / `fn` / `repeat`）

> 第一轮只做一件事：写一个案例，不动 v1 求值行为、不动 `scenes\*.xmfscene`。
> 基线：HEAD `71fd51e`；Release + Debug 都构建过；`--selftest-v1` 185、
> `--check-fixtures` 46、`--editor-selftest` 64、`--editor-shot` 全绿。

---

## 1. 为什么选它

`scenes\` 下那批旧 `.xmfscene` 是 v0.2 方言（见硬伤 1），不能直接当新 x 层的验收样本。
这个案例是**新写的一份**：10 秒数学短片，内容是真的，不是语法测试；只用 v1 已经实现的
节点 / 属性，脱糖后能链接、能出图、能过 `--scrub-check`。

它故意把三种糖都用满：

| 糖 | 案例里的用法 | 在验什么 |
|---|---|---|
| `let` | 布局常量 `x0` / `mid` / `amp`；含 `t` 的 `prog` / `ang` / `scanX`；帧表 `appear`（§13.3 悬挂） | 内联、顺序依赖、表-let 的副本语义 |
| `fn` | 标量 `px` / `py` / `sq` / `term` / `p1…p9`；组合 `psum`；返回向量的 `xy`；进 `@` 键的 `tAt` / `tickAt` | 参数代入、函数嵌套、返回类型、常量上下文 |
| `repeat` | 9 根竖网格、5 根横网格、5 组刻度+标签、5 条部分和、5 根系数条 | 计数 / 值列表、`$i` 名字模板、`i` 进表达式与 `@` 键、块内 repeat |

判定标准不是“语法能过”，是**这条片子离开糖以后仍然成立**：脱糖产物是普通 `.mfscene`，
走同一个 v1 求值器；`--scrub-check` 的跳帧契约不受影响。

---

## 2. 文件

| 文件 | 是什么 |
|---|---|
| `case-fourier-square.xmfscene` | 案例本体（提案语法；`[已定]` / `[悬挂]` 逐段标注） |
| `case-fourier-square.desugared.mfscene` | 由下面的脚本展开出的 v1 侧，**参考用，不是 canonical** |
| `expand-case.py` | 一次性展开器（**不是 x 层实现**；只够跑这份案例） |

展开器只做三件事：`let` 文本内联、`fn` 参数代入、`repeat` 按 index 展开。它没有错误定位、
类型检查、名字捕获处理、canonical printer、源映射，也没有 `.mfscene` 扩展名闸门。
它的存在只为证明：**这个案例的 v1 侧真的能跑**；不能拿它当 x 层的起点。

```powershell
# 从 projects\MorphFrame 下跑
python design\x-layer\expand-case.py
.\MorphFrame\out\x64\Release\MorphFrame.exe design\x-layer\case-fourier-square.desugared.mfscene --check
.\MorphFrame\out\x64\Release\MorphFrame.exe design\x-layer\case-fourier-square.desugared.mfscene --still 7.5 --theme paper -o out\fourier-75.png
```

> 展开器用文件头的 `let` / `fn` 行做定义；正文里出现同名调用就代入。它按行处理，
> 所以注释里出现 `xy()` 也会被当成调用（第一版就踩了）。这正好说明：x 层不能靠
> 正则/文本替换实现，得走词法 + AST。

---

## 3. 提案的 x 语法（只为这份案例，不是拍板）

```text
let NAME = <值源>          # 值源 = 表达式 | 帧表 | 列表；一行一条
fn NAME(a, b) = <表达式>   # 一行一条；参数按值代入
repeat N as i { … }        # N 是常量表达式
repeat [a, b, …] as v, i { … }
```

规则假设：

1. `let` / `fn` 到**行尾**结束（旧 x 样本也是这样）。
2. `let` 只能引用前面定义的 `let` / `fn`；不能自引用；不 shadow（重名报错）。
3. `repeat` 只能出现在顶层或节点块里；**不能嵌套**（沿旧 §12.3）；体内每个有名节点
   必须带 `$下标`（`$i` / `$k` / `$j`），展开成 `n0 / n1 …`。
4. 内置名不许被遮蔽：`t` `frame` `fps` `pi` `tau` `e`，以及 `path` 里的 `u`、`repeat` 的
   下标名。所以案例里没有 `let u` / `let i`。
5. `fn` 可以返回数字、向量、颜色；`xy` 返回向量是本案例的**[悬挂]**用法。
6. `let` 可以绑帧表（`appear`）是 §13.3 的**[悬挂]**；若不做，这一行要展开成 4 份。

---

## 4. 脱糖规则（案例实际用到的）

| x | 脱糖成 | 备注 |
|---|---|---|
| `let x0 = 150`，用在 `.place.at = (x0, …)` | 把 `150` 深拷贝到使用处 | 表达式树内联；运行时没有变量 |
| `let prog = clamp((t-1)/9, 0, 1)` | 每个使用处一份 `clamp(…)` | 含 `t` 也可以，只要不在 `@` / `over` 里 |
| `let appear = { @0 0; @0.8 1 easeOut; }` | 每个使用处一份**独立**表 | §13.3 的副本语义；改一份不影响别的 |
| `fn px(x) = x0 + plotW * x / tau` | 调用处代入参数，再递归展开 | 必须括号化，防优先级被改 |
| `fn xy(x, v) = (px(x), py(v))` | `(px(…), py(…))` → `(…, …)` 向量字面量 | 向量返回值；核心只看到向量 |
| `@(tickAt(k))` | `@(0.4 + 0.12 * k)` → `@(0.4 + 0.12 * 3)` | 糖必须下潜到帧表**键**里 |
| `repeat [1,3,5,7,9] as n, i { path sum$i … }` | `sum0 … sum4`，`n` / `i` 换成字面量 | 值是列表项，`i` 是下标 |
| `repeat gridCols as i { line gridV$i … }` | `gridV0 … gridV8` | 计数可以是常量 `let` |
| `repeat` 在 `group coefficients { … }` 里 | 展开成 group 的子节点 | 作用域 = 节点块 |

案例里有一处**故意没消掉的重复**：系数条的高 `h = 120·4/(πn)` 在
`.place.at`（`case-fourier-square.xmfscene:255`）、`.place.size`（`:256`）、
标签的 `.value`（`:268`）各写一遍。`let` 在顶层，绑不了带 `i` / `n` 的表达式；
`repeat` 体内没有局部 `let`。这是硬伤 3 的现场。

---

## 5. 验证

对 `case-fourier-square.desugared.mfscene`（57 节点 / 317 属性 / 30 张帧表）：

```text
--check                 错误 0、未实现 0；画布 1920x1080、时长 10.00s
--scrub-check 16        通过：打乱顺序与升序的指令表哈希一致（§2）
--check-frames 20       20 帧、182 条指令；没有运行期问题
--still 3.5 / 7.5 / 9.5 出图正常（Out\ 下，未入库）
```

`--check` 的节点分布：`global、rect 6、text 18、line 23、path 7、ellipse、group`。
这说明案例没有偷偷用 v1 之外的节点；`math` / `particles` / `glow` / `curve` 一个都没有。

**案例里踩到的一处 v1 语义**（不是 x 层的问题，但值得记）：第一版“N = …”读数用数值帧表
`{ @0 1; @1.2 1 over 0; … }`，想用 `over 0` 做台阶；结果 `sampleTable()` 的 `over` 是
**左键到下一键**的时长，`over 0` 一过左键就取下一个值，t=3.5 显示成 N=7。改成文本帧表
（字符串不可插值，区间内保持本键值）后正确。以后写“状态读数”一律优先文本表。

---

## 6. 硬伤

### 6.1 旧 `.xmfscene` 靶子不是新 x 层的靶子

`scenes\tangent.xmfscene` / `integral-x4.xmfscene --check` 现在都停在文件头的
`.duration:`（`:37:10` / `:21:10`，“不认识的字符 ':'”），不是停在某个糖构造上。
因为它们是 **v0.2 方言**：头部属性 `.duration:` / `.canvas:`、行内属性、`grid` /
`ticks` / `curve` / `dim` / `math` / `glow` / `particles`。v1 把这些词标成死词或留词
（`v1_link.cpp:43-64`）：`math` / `particles` 是“认识但未实现”，`grid` / `ticks` /
`curve` / `dim` / `glow` 是“已删，用 X 手拼”。

粗略计数（含注释；`scenes\*.xmfscene` + `probes\*` + `fx\*`）：`math` 9 处、`glow` 32 处、
`particles` 7 处、`curve` 7 处、`grid` 6 处、`ticks` 12 处、`dim` 9 处、`repeat` 14 处、
`let` 15 处。也就是说：**旧靶子里真正属于 x 层糖的只有 `let` / `repeat` 那一小块，
其余是已经删掉的 v0.2 节点。**

结论：§1 的 x 层（m + 糖）**永远不会**让这些文件跑起来——它们不是 m。要让它们跑，
只有两条路：① 另写一个 v0.2 兼容前端（复活死节点，和 §14 冲突）；② 把它们的内容
重写成 v1 + 糖（`math` 仍然做不了，§13.18 说 math 的后继是重做渲染，不是 x 层）。
**这是本轮最大的硬伤：先把“靶子”的定位说清楚，否则 x 层的验收对象是错的。**

### 6.2 `let` / `fn` 的行终止 vs §3「换行 = 空白」

v1 词法里 `\n` 只是空白（`v1_lexer.cpp:118`）。旧 x 样本和本案例的 `let` / `fn` 都以
行尾结束。token 解析器可以用“结束 token 的行号必须等于起始行号”来强制一行，
但这等于给 x 文件引入一条**只属于糖层的行规则**：格式器、编辑器、`--desugar`
都得知道它；而 §3 的“换行自由”是核心原则。

三个选项：① 行尾（贴近旧样本，但引入行敏感）；② 强制 `;`（换行无关，但旧样本/手感不同）；
③ 花括号形式（`let K { = … }`，最不“少写”）。**这是写第一行 x 代码之前必须拍板的。**

### 6.3 `repeat` 体内没有局部 `let`

案例的系数条：`h` 在 `at`、`size`、标签 `value` 三处重复（`:255` / `:256` / `:268`）。
顶层的 `let` 绑不了带 `i` / `n` 的表达式；`repeat` 是唯一的循环；于是“少写”在最常见的
“按数据算几何”处失效。旧 `p4-area` 的注释也记着同一件事（“高度还是得写两遍”）。

选项：① 允许 `let` 在 `repeat` 体内（每轮一份，脱糖成代入后的表达式）；② 允许
`fn` 定义在体内；③ 接受重复，把 `repeat` 定位成“只省节点行数”。如果不选 ①/②，
x 层对“参数化几何”的帮助会很有限。

顺带：`repeat` 不能嵌套（旧 §12.3）。二维网格/矩阵要靠 `i / cols, i % cols` 的扁平算术，
本案例的 9×5 网格是用两条一维 repeat 绕开的；真正的表格会很难写。

### 6.4 `fn` 的返回类型 / 常量上下文 / 调用规则没定义

案例用了三种未定义的用法：

- `fn xy(x, v) = (px(x), py(v))` 返回**向量**（`:71`），直接塞进 `.point`；
- `fn psum` 里嵌套调用 `p1 … p9`（`:66`）；
- `@(tickAt(k))` 把 `fn` 调用放进帧表**键**（`:151` / `:162`）。

v1 的函数表是闭的，表达式有类型（数字/向量/颜色/枚举），但用户 `fn` 没有规格：
参数/返回类型要不要标？能不能返回向量/颜色？能不能递归/前向引用？能不能读 `t` / `u` / `i`？
`@` / `over` 里调用 `fn` 时，x 层必须证明它是常量（含 `t` 要报 x 层错，不能等核心
在展开后的行上报“时间必须是常量”）。如果 `fn` 只许返回数字，`xy` 这种写法就得拆成
`px` / `py` 两个函数，案例要改。

### 6.5 `repeat` 兑现不了 §13.20 的 `particles` 承诺

§13.20 / §D5 说 `particles` 是留词，“等 x 层 `repeat`”（`mfscene-v1.md:422`、`:757-758`）。
但旧 `fx02-particles.xmfscene` 的 `particles` 节点有 `.count` / `.x` / `.y` / `.dot-size` /
`.fade` / `.shape=dot|glow` / `.trail` / `.trail-dt` / `.trail-fade`。`repeat` 能展开出
“N 个 ellipse + 表达式”，但：

- `trail` 是节点内建的“同一批表达式在 `t - m*dt` 上再算一遍”；用 repeat 要自己乘 3 倍
  节点数（1600 颗 × 3 = 4800 个节点 / 指令），且要手写时间偏移；
- `shape=glow` 已经死了（D3），只能用 blur/多层近似；
- 每颗粒子的 `dot-size` / `fade` 能靠 `hash(i)` 写，但 `particles` 的“一份节点画 N 颗”
  这个语义没有了。

所以“`particles` 等 `repeat`”只对了一半：`repeat` 是**配方**，不是 `particles` 原语。
要么把 §13.20 改写成“用 repeat 手拼，不再做 particles 节点”，要么承认还需要一个
真正的 `particles` 节点。**这是规格内部的矛盾，不是实现工作量的问题。**

### 6.6 所有入口都直接 `parseScene`：x 不是只在 `--check` 里生效

`v1::parseScene` 的调用点：`commands.cpp:221`（夹具）、`:279`（runV1Source）、
`player.cpp:150`、`editor_scene.cpp:403`、`v1_link.cpp:819`、`v1_surgery.cpp:207 / 289 / 356`、
`v1_dump.cpp:296`，外加自检。`--check-fixtures` 只扫 `scenes\errors\*.mfscene`
（`commands.cpp:189`）。

如果 x 层只包在 `runV1` 里，那么 `--play`、`--edit`、`--editor-shot`、`--set-value` /
`--set-key`、`--link` 会各走各的：有的读不了 x，有的读到的是脱糖后的行列号，有的把
x 源当 m 解析。**x 层需要一个统一的“读场景”入口**（按扩展名分派），并且要明确编辑器
策略：x 文件只读？显示脱糖视图？还是让编辑器直接编辑 x（需要源映射）？
这是除解析器之外最大的一块工程量。

### 6.7 `--desugar` 的 canonical / 精度 / 源映射

§11（`mfscene-v1.md:378-383`）要求：`--desugar` 输出固定规范格式、**不保留注释**、
颜色分量保精度（最短往返十进制），同一份打印器将来做 `--fmt`。现在 v1 只有
`v1_dump` 的 AST 树打印，没有“AST → 源码”的打印器；`--desugar` 要从零写一个。

一次性展开器的 538 行输出已经能跑，但它：保留注释、满是 `((…))`、行号对不上 x 源、
不是 canonical。真正要交的是：x → m 的 golden 对（可逐字比）、m → m 的幂等
（`--desugar` 两次结果相同）、以及核心错误能映射回 x 行 + repeat 第几轮。
**没有源映射，x 层的报错会退化成“在生成文件的第 300 行有个错”，用户看不懂。**

### 6.8 名字遮蔽 / 捕获

§7.5（`mfscene-v1.md:254`）只说“内置名不许被 x 层遮蔽”。但下面这些没定：

- `let` / `fn` / `repeat` 下标 / 函数参数之间的重名；
- `fn` 参数能不能叫 `t` / `u` / `i`（案例避开了，用户不会）；
- `let u` 与 `path` 的 `.point` 内建 `u`：谁遮蔽谁？
- `fn` 参数与顶层 `let` 同名时，内联时会不会捕获？

文本替换实现（本案例的展开器）在这些地方一定会错：`fn f(a) = a + b` 里自由名 `b`
遇到外层的参数 `b` 就会被捕获。**要做对，得在 AST 上带作用域/alpha 重命名，或者
明文规定“不许重名”并在 x 层报错。** 这条和 6.2 / 6.4 是同一组“语法/作用域”决定。

### 6.9 扩展名闸门 & 旧文件报错

CLI 现在完全不看扩展名：`.xmfscene` 如果只写 m 语法，会被当 m 解析；`.mfscene` 里写
`let`，会得到核心解析错误（“节点 let 后面要跟 {”），而不是“这是 x 语法，请改名”。
`tangent.xmfscene --check` 报的是 `.duration:` 的词法错，看起来像“语法 bug”，
而不是“这是旧 v0.2 方言，x 层不支持”。

需要：① `.mfscene` 里遇到 x 糖 → 明确的“只在 .xmfscene 里能用”；② `.xmfscene` 走 x
前端（而不是先当 m 解析）；③ 对旧靶子给“v0.2 方言，不是新 x 层”的说明；④ `--desugar`
的 CLI 与输出约定（stdout 还是文件、和 `--check` 怎么组合）。这也是夹具/自检要扩的地方：
`--check-fixtures` 只认 `.mfscene`，x 的宏错误夹具需要另一条命令或目录。

### 6.10 `let` 绑帧表（§13.3）还没定

案例的 `appear`（`:54`）在 2 个节点里用（标题、副标题）。
§13.3 说“副本语义：脱糖后是 N 份独立副本，改一份不影响别的”，但没定：

- `let` 能不能绑帧表？（旧 `let` 只绑表达式/向量。）
- 表-let 能不能用在 `@` / `over` 里？（不能，类型不对；要在 x 层报错。）
- 表-let 和列表-let 的语法怎么和 `let K = 1` 区分？（看 `=` 后面的值源形状。）

如果不做表-let，案例只是多抄 4 行；如果做，x 的 `let` 语法就从“表达式”扩成“值源”，
影响 6.2 的行解析。**建议早定，别等实现到一半再改。**

---

## 7. 下一轮建议的顺序（不写全）

1. **先拍板语法/作用域**（6.2 / 6.3 / 6.4 / 6.8 / 6.10），用本案例做“能不能写出来”的验收；
   不写 C++，先把决定写进 `mfscene-v1.md` 的 §13.2。
2. **定前端边界**（6.6 / 6.9）：文本预处理还是 AST 扩展；统一入口；编辑器策略。
   这一步决定后面 80% 的工程量。
3. **`--desugar` + canonical printer + golden 对**（6.7）：先支持本案例的子集，再加诊断；
   `--desugar` 两次幂等、m 侧 `--check` 通过。
4. **再决定 repeat 局部 let / particles**（6.3 / 6.5）：这两条会改语言，不适合边写边定。
5. **旧靶子**（6.1）：保留为历史证据，另写新的 x 样本；不承诺兼容。

---

## 8. 账

- 未改 `src\` 下任何代码；未改 `scenes\*.xmfscene`；新增文件只在 `design\x-layer\`。
- 未修：6.1–6.10 全部是待决/待做；本案例只证明 v1 侧可跑，x 侧还没有实现。
- 下一轮如果继续，建议先只做“语法决定 + 一份 x→m golden”，不要直接写全前端。
