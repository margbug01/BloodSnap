# BloodSnap

用 Blood 编写的 macOS 截图、识字与录屏工具。另有 [Windows x64 预览版](win/README.txt)。

<img src="Resources/Icon.png" width="104" alt="BloodSnap">

[下载与版本记录](https://github.com/margbug01/BloodSnap/releases) · [64 项验收记录](CHECKS.md) · [功能说明](ALIGNMENT.md)

从菜单栏打开「快捷操作」，或按 ⌥A 截图、⌥F 滚动截屏、⌥E 识字。识字后可在同一窗口校对、翻译、交换语言，或按 ⌘↩ 开始翻译。默认使用 Apple 本机翻译，首次使用可能需要在系统界面确认下载语言包。选择自定义服务或双引擎会把待译文字发至你配置的地址。

<img src="Resources/QuickActions.png" width="510" alt="菜单栏快捷操作">

<details><summary>识字与翻译工作区（合成示例）</summary>

![双引擎工作区](Resources/Workspace.png)

</details>

历史落盘、麦克风、系统声音均默认关闭。选择保存历史后，本机文件不加密。偏好管理导出常用设置与快捷键，不包含密钥、服务地址、路径、图像或权限。检查更新会打开 GitHub 发布页，私有仓库需在浏览器登录授权账号。也可在设置中指定 HTTPS JSON 源。

Personal noncommercial macOS screenshot, annotation, long-screenshot, screen recording, pin, OCR, translation, collage, and shelf tool built with Blood (`anomalyco/blood` v0.0.25), based on [xy-tuoren/MSnip](https://github.com/xy-tuoren/MSnip).

## Architecture

The Blood workspace contains three packages. The app bundle also includes a small Swift helper for Apple Translation. It requires the macOS 26 SDK at build time and macOS 15 or later for system translation. Language packs may need to be downloaded on first use. The helper exits after each batch. See [feature and memory checks](ALIGNMENT.md) for the verified scope.

- `core/` (`bloodsnap_core`, `caps: []`, zero FFI):
  - `types.blood`, `geometry.blood`: logical/physical Retina math, 8-handle resize, magnetic snapping, Display P3 to sRGB 3x3 matrix, pixel buffer crop/rotate/flip.
  - `annotation.blood`, `document.blood`: all 12 annotation tools, segmented stroke eraser, 100-step undo/redo stack, 12-`f64` command serializer.
  - `policy.blood`: `AutoSnapPolicy` + `AutoSnapStickyTrail`, `AutomaticCopyPolicy`, `ScrollInputActivity`, 60Hz `ScrollAutoPilot`, `OCRDefaultPresentation`, `HotKeyConflict`, `UpdateCheck`.
  - `scroll_digest.blood`, `scroll_stitcher.blood`, `scroll_advanced.blood`: 16-band SIMD (`std.simd.i16x16`) row digests, static margins/scrollbar masking, bidirectional origin-0 page canvas with strip undo and 2px `ScrollPageBreak` separation, 16-lane `ScrollLandmarks`, fixed sidebar exclusion, floating overlay & idle animated inset rejection, 3-line layout guide matching, `ScrollContextStitcher`, and `ScrollReplayJudge`.
  - `visual_detect.blood`: 4-edge closed contour `VisualDetector` / `VisualPanelDetector`, `BackdropBeautifier`, `ImageCollageStitcher` (Horizontal/Vertical/Grid/Masonry with 0.25-2x WYSIWYG scaling), watermark layout, and QR payload classifier.
  - `workspace_models.blood`: `SmartClipboardProjectionManager`, transactional `CredentialStorage` planner, `SettingsDirtyTracker` dirty-field merge, `TranslationPatchLayout`, `SelectionActionBarModels` + `InputReplacementCore`, `ShelfStore`, `VisionModelPrepRecord` (120s cold / 20s warm), cloud translate builders (DeepL / Tencent TC3 / Google / Baidu), OCR table Markdown formatter, and LaTeX HTML preview builder.
  - `media_codec.blood`: `SparseGIF` 255-color palette table and changed-rect differ, `MediaClipEditPlan`, `CaptureHistoryRing`.
  - `protocol.blood`: MSnip-compatible `'MSVW'`/`'MSVR'` `VisionWorkerProtocol` binary codec, `OCRStripPlanner`, `OCRTextFormatter`, PII detector, `LiveTextLayout`, multi-protocol LLM SSE chunk parser, `AppConfig` JSON, localization.
- `mac/` (`bloodsnap_mac`, 7 ARC Objective-C `.m` shims compiled directly by `blood build` via `c_sources`):
  - `mac_app.m`: `NSStatusItem` accessory menu bar, Carbon global hotkeys, thread-safe event inbox, `ToastHUD`, `NSSavePanel`, TCC CDHash check.
  - `mac_capture.m`: `ScreenCaptureKit` capture, `CGWindowList` snap rects, `ImageIO` Display P3/sRGB + `@2x` DPI PNG/JPEG, `NSPasteboard`, `CGContext` + `Accelerate/vImage` Gaussian blur and 12-tool renderer.
  - `mac_overlay.m`: fullscreen `CGShieldingWindowLevel` freeze overlay with 11x11 magnifier and live annotations, plus always-on-top Pin `NSPanel`.
  - `mac_vision_net.m`: ObjC `Vision` OCR + barcode detection, ephemeral `NSURLSession` HTTPS (zero linkage of Blood's unaudited `pkg/tls` or `std.crypto`), `CommonCrypto` SHA-256/HMAC-SHA256, `Security` Keychain, `DCSCopyTextDefinition`, `AXUIElement`.
  - Each scrolling selection starts a short-lived `--longshot-worker` from the signed app executable. [The worker](mac/longshot_process.h) owns the ScreenCaptureKit stream, floating preview, automatic scrolling and encoding. [The strip store](mac/longshot_store.h) uses anonymous files for image strips and undo frames. It reads bounded windows with `mmap` and writes PNG rows incrementally. The menu process receives a read-only mapping of the encoded PNG and a small thumbnail. The worker exits after stop, copy or save and watches for parent exit.
  - `mac_recording.m`: `SCStream` + `AVAssetWriter` H.264/AAC (`60_000` timescale) + `AVCaptureSession` mic recorder, silent MP4 source for editable GIF recordings, `AVMutableComposition`/`AVAssetExportSession` trim/crop/speed and frame-by-frame MP4-to-GIF export, recording HUD, and `RecordingTrimWindow`.
  - `mac_windows.m`: Dual-pane OCR & custom aspect-fit `LiveTextImageView`, non-persistent LaTeX `WKWebView`, floating `TextTranslateWindow` + `NSURLSessionDataDelegate` streaming SSE, `AVSpeechSynthesizer` TTS + `NLLanguageRecognizer`, `SelectionBubbleController`, extended `AXUIElement` reader (60ms timeout + `AXSecureTextField` guard + `dlsym` `AXTextMarkerRange`), `InputReplacementService`, Collage Studio, Notch-aware Shelf `NSPanel`, six-page Settings window with VoiceOver `NSAccessibility`, HistoryPreview, QuickAccess card, lazy `NSPasteboardItemDataProvider`, `SMAppService` login item, Carbon `CopySymbolicHotKeys` conflict scanner, `malloc_zone_pressure_relief`, and offscreen `--debug-render` UI auditor.
- `app/` (`bloodsnap`, entry `bloodsnap.main`):
  - `main.blood`, `vision_host.blood`, `replay.blood`: full GUI runtime, isolated `--vision-worker` host with strip splitting & prep-record caching, `--longshot-replay` oracle, `--debug-render` CLI, `--ocr-file`, and `--self-test`.

## CLI Modes

```sh
BloodSnap                                           # Launch menu-bar app
BloodSnap --version                                 # Print version, macOS build, ABI info
BloodSnap --self-test                               # Run full end-to-end verification
BloodSnap --vision-worker                           # Run isolated MSVW/MSVR stdin/stdout OCR worker
BloodSnap --ocr-file <image.png>                    # Run isolated Vision OCR on an image file
BloodSnap --longshot-replay [--self-test|--dir DIR] # Run offline LongShot stitching verifier
BloodSnap --debug-render <dir> [--lang zh-Hans|zh-Hant|en] # Offscreen UI audit (0/2/3/4/6)
```

## Build, Test, Bundle, and Install

```sh
export PATH="$HOME/.blood/bin:$PATH"
blood check
blood lint
blood test
blood test --release
bash scripts/bundle.sh
bash scripts/install.sh
```

安装包位于 `dist/BloodSnap.app`。从 MySs 升级前先退出旧版。为兼容已有的 macOS 授权和钥匙串，BloodSnap 沿用 `local.myss.app` 和原有的钥匙串服务名。旧版配置和历史仍可读取。

### Quick Actions layout

[BloodUI](https://github.com/Mail-0/BloodUI/tree/7b578a79d1c0926f07a855bf2676998989ed68c4) computes the Quick Actions flex layout at design time. AppKit draws the tiles and handles accessibility, keyboard input and the existing menu actions. The generated [geometry](mac/launcher_layout.h) is checked in, so normal builds need no BloodUI checkout. To modify it, edit [the layout](scripts/launcher.blood) and run `bash scripts/layout.sh`. Use `bash scripts/layout.sh --check` to verify reproducibility. `BLOODUI_DIR` may point to a local checkout containing the pinned revision.

## License

PolyForm Noncommercial License 1.0.0. Required Notice: Copyright (c) 2026 xy-tuoren (https://github.com/xy-tuoren/MSnip).
