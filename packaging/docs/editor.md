# 编辑器命令参考

启动：

```powershell
MorphFrame.exe scene.mfscene --edit
MorphFrame.exe scene.xmfscene --edit
```

编辑器打开的是场景源码。保存后才会重新解析、脱糖、链接并刷新预览；
解析失败时只会保留内存里的错误，磁盘不动。

命令栏在窗口底部，命令以 `:` 或 `/` 开头，↑↓ 翻历史，Tab 补全。

## 文本与文件

| 命令 | 作用 |
|---|---|
| `:save` / `:w` | 保存（强制覆盖磁盘） |
| `:reload` / `:r` | 从磁盘重读 |
| `:copy` / `:cut` / `:paste` | 剪贴板 |
| `:selectall` | 全选 |
| `:find <文字>` | 打开查找栏 |
| `:findnext` | 下一个匹配 |
| `:findoff` | 关闭查找栏 |
| `:goto <帧>` 或 `:goto <秒>s` | 跳到指定帧 / 时间 |
| `:play` / `:pause` | 播放 / 暂停 |

## 布局与视图

| 命令 | 作用 |
|---|---|
| `:view <视图> on|off` | 开关视图：`text` / `preview` / `tree` / `inspector` / `console` |
| `:only <视图>` | 只保留一个视图 |
| `:layout text|edit|data|all` | 布局预设 |
| `:tab tracks|table|findings` | 选数据面板的三块 |
| `:dock <视图> <槽>` | 停靠：`left` / `right` / `top` / `bottom` / `console` |
| `:order <视图> <序号>` | 槽内排序（0 = 最上面） |
| `:weight <视图> <比例>` | 槽内比例 |
| `:fold <视图>` / `:unfold <视图>` | 折叠 / 展开 |
| `:size left|right|console|split <数值>` | 分隔条尺寸 |
| `:reset` | 尺寸 / 比例 / 折叠回默认 |
| `:rects` | 把当前布局几何打进控制台 |
| `:zoom <数值>` 或 `:zoom +0.1` / `:zoom -0.1` | 界面缩放（0.6–3.5） |
| `:theme <名>` / `:theme next` | 主题：`deep` / `paper` / `misreg` / `void`（界面和预览一起换） |

> 编辑器与出图、播放器用**同一个**主题：不写 `--theme` 时都是 `deep`，所以预览里看到的
> 颜色就是导出的颜色。想要浅色工具窗口就 `--edit --theme paper`（这时导出也是 paper）。

## 检查与导出

| 命令 | 作用 |
|---|---|
| `:check` | 显示节点 / 轨道 / 时长 / 本帧指令数 |
| `:export <路径>` | 把当前帧按画布尺寸导出 PNG |
| `:scrollx <像素>` | 横向滚动正文 |
| `:clear` | 清屏 |
| `:help` / `:?` | 命令列表 |

## 鼠标与快捷键

| 操作 | 作用 |
|---|---|
| 双击数据面板里的值 | 改值（只替换源码里的那一段） |
| 拖动关键帧 | 改时间（只给手写节点） |
| 双击生成属性 | 改源；标签带「生成源」 |
| `Ctrl+S` | 保存 |
| `Ctrl+Z` / `Ctrl+Y`（或 `Ctrl+Shift+Z`） | 撤销 / 重做 |
| `F3` | 查找下一个 |
| 拖分隔条 | 改栏宽 / 比例 |

## 生成属性的边界

`repeat` / `template` / `inherit` 生成的属性：

- 双击可改，标签带「生成源」；
- 改的是源模板 / repeat 体 / 实例覆盖，可能影响多个实例；
- 生成属性**不能拖关键帧**；
- 实例级 override 自动写入还没做。

## 批量编辑

同一套手术也能从命令行跑：

```powershell
MorphFrame.exe scene.mfscene --set-value card.paint.color accent
MorphFrame.exe scene.mfscene --set-key card.stack.alpha 1 1.5
```

改完仍要 `parse → link` 通过才会写盘；失败时一个字节都不动。
