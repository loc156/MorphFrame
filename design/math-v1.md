# math v1 —— 窄范围公式排版

> **状态**：第一版已落地（2026-12）。`math` 节点从“认识但未实现”变成可画；
> 只做**一行公式**，不是完整 LaTeX。目标是让 `integral-x4` 那类经典内容重新可写，
> 同时不把 `text` 长出半套公式能力。
>
> 相关：`design\mfscene-v1.md` §13.18（原来的留词决定）、`scenes\README.md` 支持表。

## 1. 语法

`.formula` 是一个字符串，解析器只认下面这些：

```mfscene
math formula {
  .place.at = (80, 80)
  .type.fontSize = 32
  .formula = "frac(1, 1 + x^4) = ∫_0^1 x^2 dx"
  .paint.color = fg
}
```

- **分数**：`frac(a, b)`（老内容写法）或 `\frac{a}{b}`。
- 根号：三笔斜线 + 上划线（不依赖 `√` 字形的 advance width，避免根号和横线分离）；
  `sqrt(x)` / `\sqrt{x}`；Unicode `√` 也可当根号前缀。
- **上下标**：`x^2`、`x_1`、`x^{2}`、`x_{i+1}`。
- **巨算符**：`∫` / `\int`、`∑` / `\sum`、`∏` / `\prod`；上下限直接跟 `_` / `^`。
  - `∫` 的上下限排在右边；`∑` / `∏` 排在上/下。
- **符号**：Unicode 原样（`π` `θ` `≤` `≥` `≠` `∞` `·` `×` `→`）；
  也认少量反斜杠别名：`\pi` `\alpha` `\theta` `\cdot` `\times` `\le` `\ge` `\neq` `\infty`。
- **文本/数字/运算符**：其余字符按原样排；单字母变量自动斜体，函数名
  （`sin` / `cos` / `ln` / `arctan` …）正体。
- **括号**：普通 `()` / `[]` 是文本，**不会随内容伸缩**。

### 字符串里的反斜杠

m 的字符串转义只认 `\"` / `\\` / `\n`。所以场景里写 `\frac` 必须写成 `\\frac`：

```mfscene
.formula = "\\frac{1}{2} + \\sqrt{x}"
```

不想写双反斜杠就用老写法 `frac(1, 2)` / `sqrt(x)`。

## 2. 属性

`math` 是**没有 size 的盒**：宽高由排版算出来。

| 属性 | 说明 |
|---|---|
| `place.at` / `place.pivot` / `place.rot` / `place.scale` | 和别的节点一样；默认 pivot (0,0) |
| `formula` | **必填**，公式字符串 |
| `type.fontSize` | 默认 32；分数/上下标自动缩小 |
| `type.anchor` | 归一化锚点，默认 (0,0)=公式左上；`(0.5,0)` 可居中放 |
| `paint.color` | **必填**；公式只用这一种墨（没有渐变/描边） |
| `stack.alpha` / `stack.visible` / `stack.layer` / `stack.z` / `stack.blur` | 常规 stack |

不支持：`place.size`、`paint.stroke`、`paint.width`、渐变、`stack.clip`（没有形状）、子节点。

## 3. 排版范围

已做：

- 分数：分子/分母缩小、居中、分数线；
- 上下标：缩小、上抬/下沉；
- 根号：三笔斜线 + 上划线（笔画，不是 `√` 字形）；
- 巨算符：放大的 `∫` / `∑` / `∏`，上下限；
- 一元/二元运算符的空格、逗号、函数名正体、单字母斜体。

明确不做（第一版）：

- 完整 LaTeX（`\left` / `\right` 的伸缩括号、矩阵、多行对齐、`\text` 内的复杂排版）；
- 多行公式；
- 每个原子不同颜色；
- 公式内可点击 / 可选中的渲染层对象（公式是一串 DrawList 指令）；
- 自动把 Unicode 文本拆成数学变量（作者自己写公式字符串）。

## 4. 字体与度量

- 公式固定用 **Cambria Math**（Windows 自带；DirectWrite 会按系统回退）。
- 需要宿主提供 `TextMetrics`；没有度量时 `math` 报错，不静默画错。
- 公式的每条文本 run 是一条 DrawList Text 指令；分数线是 Rect 指令，根号三笔是 Line 指令。
  因此 `stack.blur` 会按指令逐条模糊，不是整个公式合成一次 —— 第一版的已知限制。

## 5. 验收

- `scenes\slice-math.mfscene`：分数 / 上下标 / 根号 / 积分 / 求和各至少出现一次；
- `--check` 0 错，`--still` 能出图；
- `--selftest-v1` 里加 math 的链接/排版检查；
- `--fmt` / `--desugar` 对 math 场景仍然可用（math 是普通 m 节点）。

## 6. 后续

- 多行公式 / 伸缩括号 / `\left` `\right` 真正拉伸；
- 公式源码的编辑器高亮与错误定位（现在错误只报“公式排版失败：…”）；
- `math` 的 x 语法糖（例如 `let` 生成公式字符串）—— 不需要，字符串已经能用 x 的 `let` / `fn`。
