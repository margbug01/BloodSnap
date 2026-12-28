BloodSnap 0.1.1 · Windows x64 预览版

适用于 Windows 10 22H2 和 Windows 11 x64。解压后双击 BloodSnap.exe，无需安装。
程序没有 Windows 数字签名，系统可能提示发布者未知。请核对来源和 SHA-256。

快捷操作

  Alt + A          区域截图
  Alt + Shift + A  全屏标注
  Alt + P          贴出剪贴板里的图片

快捷键已被占用时，可以直接点窗口中的按钮。关闭主窗口会保留系统托盘图标。
左键单击托盘图标重新打开，右键选择退出。延时截图等待 3 秒，期间点托盘图标可取消。
托盘菜单还提供历史记录、翻译工作区和诊断信息。历史记录默认关闭。

截图编辑器

  鼠标拖出选区，R 矩形，A 箭头，B 画笔，M 马赛克。V 可重新框选，原标注会被清空。
  Ctrl + Z 撤销，Enter 或 Ctrl + C 复制，Ctrl + S 保存 PNG，P 贴图，O 本地识字。
  Esc 或右键取消截图。马赛克不保证隐私，分享前请核对敏感内容。
  贴图可拖动、滚轮缩放，右键复制、保存或关闭。最多同时保留 16 张，总计 6400 万像素。

识字通过 Windows 本机 OCR 处理。缺少语言时，请在系统设置的时间和语言中安装对应 OCR 组件。
翻译工作区已接入菜单，但当前 Windows 预览版会清晰提示本机翻译提供方不可用。
历史记录窗口已接入菜单，默认不落盘，也不会读取或上传截图。
拼图工作室和设置窗口已接入菜单。设置中的历史开关只影响本次运行，历史默认不落盘。滚动长截图和 MP4 录制模块已完成基础 Win32/Media Foundation 实现，但还没有在主菜单中接入连续采集流程。GIF 录制明确返回不支持。

自检

  在解压目录的 PowerShell 中执行以下命令。返回 0 表示合成位图的复制、PNG 写入和读回通过。
  (Start-Process .\BloodSnap.exe -ArgumentList '--self-test' -Wait -PassThru).ExitCode

开发机检查

  在 macOS 的 MinGW x64 环境执行 bash scripts/check-windows.sh。
  该检查验证 x64 PE、清单、系统 DLL 依赖、ZIP 完整性和源码敏感内容。
  Windows 实机上的托盘策略、混合 DPI、OCR 语言包和屏幕采集仍需实测。

本软件仅供非商业用途，详见 LICENSE.txt。
