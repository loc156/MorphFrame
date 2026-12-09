# `math` v1：窄范围公式

MorphFrame 1.0 的 `math` 是**一行公式**排版器，不是完整 LaTeX。
目标是把常见的分数、上下标、根号、积分/求和写出来，不追求数学排版的全套细节。

## 1. 基本写法

```text
math formula {
  .place.at = (60, 80)
  .formula = "frac(1, 2) + sqrt(x) + x^2"
  .paint.color = fg
  .type.fontSize = 32
}
```

必填：

| 属性 | 说明 |
|---|---|
| `formula` | 公式字符串 |
| `paint.color` | 颜色；文字/公式没有默认色 |

可选：

| 属性 | 说明 |
|---|---|
| `type.fontSize` | 字号，默认 32 |
| `type.anchor` | 对齐锚点 |
| `place.at` / `pivot` / `rot` / `scale` | 位置与变换 |
| `stack.*` | alpha / visible / layer / z / blur |

`math` 不支持 `place.size`、描边、渐变、子节点。

## 2. 语法

### 分数

```text
frac(a, b)
\frac{a}{b}
```

### 上下标

```text
x^2
x_1
x^{2}
x_{i+1}
```

上下标可以叠在分数、根号、巨算符上。

### 根号

```text
sqrt(x)
\sqrt{x}
√x
```

根号是画出来的三笔 + 上划线，不依赖字体的 `√` 字形。

### 巨算符

```text
∫_0^1 f(x) dx
∑_{i=1}^n i
∏_{k=1}^n k
\int_0^1 f(x) dx
\sum_{i=1}^n i
\prod_{k=1}^n k
```

`∫` 的上下限在右侧；`∑` / `∏` 的上下限在上下方。

### 其他

- 希腊字母：`\alpha`、`\beta`、`\pi`、`\theta` 等；
- 函数名：`sin`、`cos`、`tan`、`log`、`ln`、`exp`、`max`、`min` 等按正体排；
- 单字母变量按斜体排；
- 运算符和括号直接写。

## 3. 字符串里的反斜杠

`.mfscene` 的字符串转义只有 `\"`、`\\`、`\n`，所以：

```text
.formula = "\\frac{1}{2}"
```

也可以避开反斜杠，用函数形式：

```text
.formula = "frac(1, 2)"
```

## 4. 字体

- 固定使用 **Cambria Math**（Windows 系统字体）；
- 缺字时由 DirectWrite 回退；
- `math` 需要文字度量；没有度量会报错，不会静默画错。

## 5. 边界

第一版不做：

- 多行公式 / 公式内换行；
- 伸缩括号 `\left` / `\right`；
- 矩阵、数组、对齐环境；
- 完整 LaTeX；
- 每个原子单独颜色；
- `\text` 复杂排版。

`stack.blur` 会按 DrawList 指令逐条模糊，不是整块公式合成一次。

## 6. 校验

```powershell
MorphFrame.exe scene.mfscene --check
MorphFrame.exe scene.mfscene --still 0.5 -o math.png
```

`--check` 会校验 `formula` 的语法；更复杂的排版错误在出图时报告。
