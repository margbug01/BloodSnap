# BloodSnap Windows x64 移植验收

## 已完成

- Win32 菜单栏托盘、单实例、Per-Monitor V2 DPI
- 区域截图、全屏截图、延时截图、跨虚拟桌面选区
- 矩形、箭头、画笔、马赛克、撤销、PNG 保存、剪贴板复制
- 置顶贴图、拖动、滚轮缩放、右键复制与保存
- Windows.Media.Ocr 本地识字窗口，支持编辑和复制
- 翻译工作区、历史窗口、拼图工作室和三语设置窗口
- Win32 长截图状态机和 Media Foundation H.264 录制模块
- GIF 录制明确报告不支持，避免伪装成已完成
- 统一异常捕获、锁屏与窗口失活取消、DPI 清单和单实例互斥

## 已验证

在 macOS 上使用 Homebrew mingw-w64 交叉编译。

```text
x86_64-w64-mingw32-g++ C++17 -Wall -Wextra -Werror
PASS GUI x64, manifest, icons, system DLLs and ZIP contents
PASS source-sensitive-content checks
ZIP integrity PASS
```

Windows x64 可执行文件与 ZIP 已生成。当前环境没有 Windows 运行时，因此以下项目标为未验证。

- 屏幕捕获权限、锁屏恢复、托盘重启
- 混合 DPI 和多显示器坐标
- Windows OCR 语言包和 WinRT 异步结果
- Media Foundation H.264 编码器
- 真实拖放 PNG/JPEG、剪贴板格式和文件保存
- 长截图连续页面滚动与动态内容拼接

滚动长截图和录屏模块已编译进包，但主菜单连续采集流程仍需在 Windows 上完成接线验收。翻译工作区会在当前没有可用 Windows 翻译提供方时显示明确错误。
