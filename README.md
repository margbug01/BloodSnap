<p align="center">
  <img src="Resources/Banner.png" width="100%" alt="BloodSnap · 截图、识字与录屏。右侧是 macOS 菜单栏的快捷操作面板。">
</p>

<p align="center">
  <a href="#安装与升级"><b>安装与升级</b></a>　·　
  <a href="#常用快捷键">常用快捷键</a>　·　
  <a href="#从源码构建">从源码构建</a>　·　
  <a href="https://github.com/margbug01/BloodSnap/releases">版本记录</a>
</p>

**BloodSnap** 是用 [Blood](https://github.com/anomalyco/blood) 编写的 macOS 菜单栏截图工具。按 <kbd>⌥</kbd> <kbd>A</kbd> 框选屏幕，标出重点、打码或把选区贴在屏幕上。遇到复制不了的文字，用 <kbd>⌥</kbd> <kbd>E</kbd> 在原图旁校对、翻译。

## 安装与升级

| 平台 | 系统要求 | 获取方式 |
| --- | --- | --- |
| **macOS** | macOS 14.4 起，已在 Apple Silicon 上测试 | [下载已发布版本](https://github.com/margbug01/BloodSnap/releases/latest) · [构建当前源码](#从源码构建) |
| **Windows 预览版** | Windows 10 22H2 或 Windows 11，x64 | [使用说明](win/README.txt) · [功能进度](CHECKS-WINDOWS.md) |

> **关于旧版下载**　`v0.1.0` 发布时项目名为 **MySs**，所以该版本的压缩包和应用仍用旧名。要体验 BloodSnap 的新名称和图标，请先从源码构建。旧版 macOS 安装包使用开发证书签名，未经公证。

首次打开后，点击菜单栏的取景框图标，选择 **权限引导**，按提示允许屏幕录制并重新启动应用。自动滚动和划词操作还需要辅助功能权限。已有 MySs 的用户请先退出旧版，BloodSnap 会读取原有设置和历史记录。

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

在 Windows 预览版中，用 <kbd>Alt</kbd> <kbd>A</kbd> 截图，<kbd>Alt</kbd> <kbd>P</kbd> 贴图。长截图和 MP4 录制尚未接入主菜单的连续采集流程，暂不支持 GIF 录制。当前已通过交叉编译和打包检查，仍需 Windows 实机验证。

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

## 从源码构建

在 macOS 上准备 Blood `0.0.25` 和包含 macOS 26 SDK 的 Xcode。在仓库根目录运行以下命令。

```sh
export PATH="$HOME/.blood/bin:$PATH"
blood check
bash scripts/bundle.sh
open dist/BloodSnap.app
```

构建脚本会生成图标、签名并运行自检。确认能启动后，退出应用，运行 `bash scripts/install.sh` 安装到 `/Applications/BloodSnap.app`。升级时尽量沿用原签名证书，避免 macOS 要求重新授权。

<details>
<summary><b>测试、命令行工具与 Windows 交叉编译</b></summary>

```sh
blood lint
blood test
blood test --release

APP=dist/BloodSnap.app/Contents/MacOS/BloodSnap
"$APP" --version
"$APP" --self-test
"$APP" --ocr-file Resources/QuickActions.png
"$APP" --longshot-replay --self-test
"$APP" --debug-render dist/preview --lang zh-Hans
```

`--debug-render` 支持 `zh-Hans`、`zh-Hant` 和 `en`。`--longshot-replay --dir DIR` 可回放指定目录的截图帧。`--vision-worker` 是应用内部通过标准输入输出通信的识字子进程。

在 macOS 上安装 Homebrew 的 `mingw-w64` 后，可交叉编译独立的 Win32 预览版。脚本会检查可执行文件、图标、系统依赖和 ZIP 完整性，产物位于 `dist/`。

```sh
bash scripts/check-windows.sh
```

</details>

[源码架构与 BloodUI 布局](docs/architecture.md) · [macOS 验收记录](CHECKS.md) · [Windows 验收记录](CHECKS-WINDOWS.md) · [早期功能核对](ALIGNMENT.md)

## 致谢与许可

BloodSnap 基于 [xy-tuoren/MSnip](https://github.com/xy-tuoren/MSnip) 重写，采用 [PolyForm Noncommercial License 1.0.0](LICENSE)，仅供非商业用途。

Required Notice: Copyright (c) 2026 xy-tuoren (https://github.com/xy-tuoren/MSnip)
