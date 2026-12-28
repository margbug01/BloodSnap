<p align="center">
  <img src="Resources/Banner.png" width="100%" alt="BloodSnap · 截图、识字与录屏。右侧是 macOS 菜单栏的快捷操作面板。">
</p>

<p align="center">
  <a href="#快速开始"><b>快速开始</b></a>　·　
  <a href="#常用快捷键">常用快捷键</a>
</p>

**BloodSnap** 是一款截图、识字和录屏工具。macOS 版使用 [Blood](https://github.com/anomalyco/blood)，Windows 版使用原生 Win32。按 <kbd>⌥</kbd> <kbd>A</kbd> 框选屏幕，标出重点、打码或把选区贴在屏幕上。遇到复制不了的文字，用 <kbd>⌥</kbd> <kbd>E</kbd> 在原图旁校对、翻译。

## 快速开始

| 平台 | 系统要求 |
| --- | --- |
| **macOS** | macOS 14.4 起，已在 Apple Silicon 上测试 |
| **Windows 预览版** | Windows 10 22H2 或 Windows 11，x64 |

Windows 版解压后启动 `BloodSnap.exe`，关闭主窗口会保留托盘图标。已运行旧版时，请先从旧版托盘菜单退出，再打开新版。退出会清空临时贴图和暂存架。

首次打开 macOS 版后，点击菜单栏的取景框图标，选择 **权限引导**，按提示允许屏幕录制并重启应用。自动滚动和划词操作还需要辅助功能权限。

## 常用快捷键

macOS 上从菜单栏打开 **快捷操作**，也可以在 **设置 → 快捷键** 中修改以下组合键。

| 操作 | 默认快捷键 | 适合用来 |
| --- | --- | --- |
| 区域截图 | <kbd>⌥</kbd> <kbd>A</kbd> | 用箭头和文字标注界面，模糊敏感区域 |
| 全屏截图 | <kbd>⌥</kbd> <kbd>⇧</kbd> <kbd>A</kbd> | 截取当前屏幕，保留窗口布局 |
| 滚动长截图 | <kbd>⌥</kbd> <kbd>F</kbd> | 拼接长网页或横向表格，必要时手动接管滚动 |
| 剪贴板贴图 | <kbd>⌥</kbd> <kbd>P</kbd> | 将参考图置顶，边看边操作其他窗口 |
| 截图识字 | <kbd>⌥</kbd> <kbd>E</kbd> | 提取图片中的文字，校对代码或表格 |
| 截图翻译 | <kbd>⌥</kbd> <kbd>D</kbd> | 在原图上看译文，按住查看原文 |
| 录制 MP4 | <kbd>⌥</kbd> <kbd>R</kbd> | 录制操作过程，裁剪片段、调整速度或导出 GIF |
| 暂存架 | <kbd>⌥</kbd> <kbd>Q</kbd> | 点击复制，或按住 ⌘ 多选后加入拼图 |

### Windows 快捷操作

在 [Windows 预览版](win/README.txt)中，按 `Alt+A` 截图，`Alt+Shift+A` 全屏标注，`Alt+W` 延时截图，`Alt+P` 贴图，`Alt+Q` 打开暂存架。

- `Alt+F` 框选长图，选择向下或向右拼接。手动滚动或点击自动滚动，再按一次快捷键保存 PNG。
- `Alt+R` 框选录制 MP4，选定路径后开始，再按一次结束。GIF 可从主窗口或托盘启动。MP4 的麦克风和系统声音在设置中分别开启，默认关闭。
- `Alt+E` 通过 Windows OCR 本地识字。`Alt+D` 将本地识字结果带到翻译窗口。翻译需要配置 OpenAI 兼容服务，确认后才会向该地址发送文字。

Windows 功能范围和实测结果见 [Windows 验收记录](CHECKS-WINDOWS.md)。以下工作区说明对应 macOS 版。

## 对照原图，校对和翻译

按 <kbd>⌥</kbd> <kbd>E</kbd> 框选一段文字。左侧可以放大原图，右侧可以直接修正识别结果。选好目标语言后按 <kbd>⌘</kbd> <kbd>↩</kbd> 开始翻译。想比较两种译法时，选择 **双引擎对照**，分别复制或朗读译文。

<p align="center">
  <a href="Resources/Workspace.png"><img src="Resources/Workspace.png" width="760" alt="识字与翻译窗口。左侧显示选中的原图文字，右侧上方可编辑识别结果，下方并排显示 Apple 和模型的译文。"></a><br>
  <sub>macOS 识字与翻译工作区 · 合成示例，点击查看原图</sub>
</p>

### 哪些内容会离开本机？

- **识字与翻译**　macOS 使用 Vision 在本机识字。默认的 Apple 翻译需要 macOS 15 或更高版本，首次使用可能需要下载语言包。
- **自定义服务**　选择自定义服务或双引擎后，待译文字会发到你配置的地址。需要将选区图片发送给模型时，应用会先请求确认。
- **历史与声音**　截图历史默认不写入磁盘。开启后，历史文件保存在本机，未加密。录屏默认关闭麦克风和系统声音，两者可单独开启。
