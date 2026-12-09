# `scenes\` —— v1 场景与错误夹具

本目录只放 MorphFrame 1.0 的 v1 场景：

- 根目录的 `*.mfscene`：可运行的例子（`hello` / `slice-*`）；
- `errors\`：46 条 v1 错误夹具；
- `errors-x\`：18 条 x 错误夹具（`.xmfscene`）。

## 常用命令

```powershell
$exe = ".\MorphFrame\out\x64\Release\MorphFrame.exe"

& $exe scenes\hello.mfscene --ast
& $exe scenes\hello.mfscene --link
& $exe scenes\hello.mfscene --still 1.2 --theme paper -o out\hello.png
& $exe scenes\slice-path.mfscene --frames 120 -o out\clip.mp4
& $exe scenes\slice-path.mfscene --check-frames 60
& $exe scenes\slice-blur.mfscene --play

& $exe --check-fixtures
& $exe --check-fixtures-x
& $exe --selftest-v1
& $exe --selftest-x
```

`--ast` / `--link` 用退出码判定：0 通过，1 有错，错误带 `路径:行:列` 和源窗口。

## 场景文件

| 文件 | 看点 |
|---|---|
| `hello.mfscene` | 基础语法总览：global / group / rect / text / line / 帧表 / 表达式 / 点表 |
| `slice-rect.mfscene` | 矩形、圆角、描边、变换 |
| `slice-shapes.mfscene` | 矩形、椭圆、线段、旋转 |
| `slice-text.mfscene` | 文字、字体角色、对齐、多行、动态模板 |
| `slice-path.mfscene` | 点表、平滑曲线、闭合、虚线、箭头、进度 |
| `slice-path-fn.mfscene` | `count` + `point` 点函数 |
| `slice-arc.mfscene` | 弧长 / 进度 / 路径上的运动 |
| `slice-gradient.mfscene` | 线性 / 径向渐变 |
| `slice-gradient-anim.mfscene` | 渐变几何动画 |
| `slice-clip.mfscene` | 圆角 / 旋转裁剪 |
| `slice-blur.mfscene` | 节点级模糊与锐利对照 |
| `slice-math.mfscene` | 窄范围公式：分数、根号、上下标、积分、求和 |

## 错误夹具

- `errors\e01..e46.mfscene`：覆盖解析、链接、求值三层；每个文件头部写
  `# expect: 文案片段`；
- `errors-x\x01..x18.xmfscene`：x 解析 / 脱糖 / 链接 / 求值错误，同样用 `# expect:`，
  求值夹具可加 `# at: 秒`。

夹具是测试资产，不是教程。语言规则见仓库 `design\mfscene-v1.md`、
`design\x-layer-v1.md`、`design\math-v1.md`。
