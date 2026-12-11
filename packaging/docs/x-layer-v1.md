# `.xmfscene` x 层参考

`.xmfscene` 是 MorphFrame 的加载期糖层。它不改变运行时模型：解析后展开成 `.mfscene`，
再走同一条链接、求值、渲染管线。

## 1. 什么时候用

适合：

- 一份数值在多个节点里复用；
- 用 `repeat` 写排布、刻度、粒子式重复；
- 用 `template` / `inherit` 把一张卡片的结构写一次，再实例化多次；
- 让场景源码比展开后的 m 更短、更好改。

运行命令：

```powershell
MorphFrame.exe scene.xmfscene --check
MorphFrame.exe scene.xmfscene --desugar > scene.mfscene
MorphFrame.exe scene.xmfscene --fmt
MorphFrame.exe scene.xmfscene --play
MorphFrame.exe scene.xmfscene --edit
```

`--desugar` 只展开、不链接；`--fmt` 在 x 上等价于展开后的规范化打印。

## 2. `let`

```text
let cols = 6
let gap = 12
let accentColor = accent

rect bar {
  .place.size = (cols * gap, 12)
  .paint.color = accentColor
}
```

`let` 的值可以是：

- 数字 / 向量 / 颜色 / 字符串 / 枚举；
- 帧表；
- 值列表。

```text
let fade = { @0 0; @0.5 1 easeOut; }
let widths = [40, 60, 80]

text a { .stack.alpha = fade }
text b { .stack.alpha = fade }
```

规则：

- 只能引用**定义之前**的名字；
- 不能和内置名（`t`、`frame`、`fps`、`pi`、`tau`、`e`）重名；
- 列表可以作为 `repeat` 的计数 / 值来源，但不能直接当标量属性值；
- 定义只在文件顶层，或 `repeat` 体内部（局部 `let`）。

局部 `let`：

```text
repeat 4 as i {
  let w = 24 + i * 8
  rect bar$i {
    .place.size = (w, 12)
  }
}
```

## 3. `fn`

`fn` 只收表达式，不收语句：

```text
fn wave(x) = sin(x * tau) * 40

path line {
  .points = [ (0, wave(0)), (100, wave(0.25)), (200, wave(0.5)) ]
}
```

- 参数个数必须匹配；
- 不允许递归 / 函数值 / 循环；
- 可以返回标量、向量、颜色；
- 在常量上下文（例如帧表键值）里不能引用 `t`。

## 4. `repeat`

```text
repeat 6 as i {
  rect bar$i {
    .place.at = (i * 70, 0)
    .place.size = (48, 200)
    .paint.color = accent
  }
}
```

- `$i` 是名字占位：节点名写成 `bar$i`，展开成 `bar0`、`bar1`…；
- `repeat` 体里只能写节点，不能写 `let` / `fn` / `template` / `inherit`；
- `i` 是 0..n-1 的序号；
- `repeat` 可以嵌套吗？**第一版不支持嵌套 `repeat`**；
- 也可以按值列表重复：

```text
repeat [12, 24, 36, 48] as v, i {
  rect tick$i {
    .place.at = (v, 0)
    .place.size = (8, 24)
  }
}
```

这里的 `v` 是列表项的值，`i` 是序号（`0..3`）。

## 5. `template` / `inherit`

```text
template card rect (w = 320, c = bgAlt) {
  .place.size = (w, 120)
  .paint.color = c
  rect box {
    .place.size = (w - 20, 80)
    .place.at = (10, 20)
    .paint.color = bgAlt
  }
  text title {
    .place.at = (20, 24)
    .text = "Title"
    .paint.color = fg
  }
}

inherit card back(480) {
  .place.at = (480, 270)
}
```

- `template` 定义结构，名字唯一；模板名后面必须跟基类型（`rect` / `group` 等）；
- `inherit` 创建实例；实例的根节点名是 `back`；
- 位置参数写在实例名后的括号里；
- 实例可以覆盖模板根的属性：`.place.at = (...)`；
- 模板默认值、位置参数、嵌套模板见下。

### 默认参数

```text
template card rect (w = 320, c = bgAlt) {
  .place.size = (w, 120)
  .paint.color = c
  rect box { .place.size = (w - 20, 80) .place.at = (10, 20) .paint.color = bgAlt }
}

inherit card a { }
inherit card b(480) { }
```

### 子节点覆盖

```text
inherit card back(480) {
  text title {
    .text = "覆盖后的标题"
    .paint.color = accent
  }
}
```

- 按**子节点名**覆盖，不按位置；
- 只能覆盖已有子节点，不能新增子节点（第一版）；
- 覆盖体的节点名和类型必须匹配；
- 生成后的名字带实例前缀：`back_title`、`back_box`。

### 生成节点的数据编辑

编辑器里 `repeat` / `template` / `inherit` 生成的属性会标「生成源」。
改它改的是源模板 / repeat 体 / 实例覆盖那一段，可能影响多个实例。

`--set-value` / `--set-key` 对生成节点也走同一规则：

```powershell
MorphFrame.exe scene.xmfscene --set-value back_box.paint.color accent
```

## 6. 常量上下文

帧表的键值、`repeat` 的计数、模板参数默认值等位置不能引用 `t` / `frame` / `fps`。
这些位置需要常量；动态值放在普通表达式属性里。

## 7. 错误与诊断

x 错误会尽量指回 `.xmfscene` 的行列，例如：

- `let` 前向引用；
- 重复定义 / 遮蔽内置名；
- `repeat` 名字缺 `$` 或没有节点；
- `template` 缺参数 / 多参数 / 前向引用；
- `inherit` 找不到模板 / 子节点覆盖类型不符；
- 跨行的 `let` / `fn`。

```powershell
MorphFrame.exe scene.xmfscene --check
```

## 7.5 复用：`use` 一个库文件

把公共的东西（`let` / `fn` / `template`）放进 `.mfdecl` 库文件，入口场景第一行 `use` 它：

```text
# library\code.mfdecl（只能写 let / fn / template）
template codeBlock group(code = "int c = 0;", w = 560, h = 150) {
  .place.pivot = (0, 0)
  rect bg { .place.size = (w, h) .place.pivot = (0, 0) .paint.color = bgAlt .radius = 10 }
  text body {
    .text = code
    .place.at = (20, 16)
    .place.size = (w - 40, h - 32)
    .type.font = mono
    .type.fontSize = 18
    .paint.color = fg
  }
}
```

```text
# 入口场景
use "code.mfdecl"

global { .canvas = (1280, 420) .duration = 1 }
inherit codeBlock demo ("if (c == 0) {\n  return 1;\n}") { .place.at = (40, 40) }
```

- 路径相对**当前文件**；只收 `.mfdecl`；可以嵌套，循环 `use` 会报错；
- 库文件里出现节点或 `global` 会直接报错（"库文件只能写 let / fn / template"）；
- 库里的错误会报在 `use` 那一行，消息里写明「库文件 X 第 N 行」；
- 运行包自带 `library\code.mfdecl` 和 `library\demo.xmfscene` 可以直接抄。

## 8. 命令速查

| 命令 | 作用 |
|---|---|
| `--check` | x 解析 + 脱糖 + 链接 + 第 0 帧求值（运行期错误 / 文字盒溢出） |
| `--desugar` | 展开成 m 打到 stdout |
| `--fmt` | 规范化打印（x 等价于展开） |
| `--play` | 播放，R 重读 x 源 |
| `--edit` | 编辑 x 源，预览走脱糖 |
| `--set-value` | 改源码里的一个值（手写或生成源） |
| `--set-key` | 挪一个关键帧时间 |

## 9. 边界

第一版不做：

- 模板继承模板、模板体里的 `repeat` / `inherit`；
- 节点宏 / `fn` 返回节点；
- 节点引用 / 轨道引用；
- 嵌套 `repeat`；
- 运行时变量、跨帧状态、语句级 `if`、多文件；
- 实例级 override 自动写入（现在改生成属性就是改源）。

这些限制不影响已经能写的 `.mfscene`，只影响 x 的写法。
