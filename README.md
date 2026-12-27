# MySs

Personal noncommercial macOS screenshot, annotation, long-screenshot, screen recording, pin, OCR, translation, collage, and shelf tool rewritten completely in the Blood programming language (`anomalyco/blood` v0.0.25), based on [xy-tuoren/MSnip](https://github.com/xy-tuoren/MSnip).

## Architecture

Pure Blood-owned workspace (`workspace.blood`) with three packages, zero Swift code, and zero third-party dependencies:

- `core/` (`myss_core`, `caps: []`, zero FFI):
  - `types.blood`, `geometry.blood`: logical/physical Retina math, 8-handle resize, magnetic snapping, Display P3 to sRGB 3x3 matrix, pixel buffer crop/rotate/flip.
  - `annotation.blood`, `document.blood`: all 12 annotation tools, segmented stroke eraser, 100-step undo/redo stack, 12-`f64` command serializer.
  - `policy.blood`: `AutoSnapPolicy` + `AutoSnapStickyTrail`, `AutomaticCopyPolicy`, `ScrollInputActivity`, 60Hz `ScrollAutoPilot`, `OCRDefaultPresentation`, `HotKeyConflict`, `UpdateCheck`.
  - `scroll_digest.blood`, `scroll_stitcher.blood`, `scroll_advanced.blood`: 16-band SIMD (`std.simd.i16x16`) row digests, static margins/scrollbar masking, bidirectional origin-0 page canvas with strip undo and 2px `ScrollPageBreak` separation, 16-lane `ScrollLandmarks`, fixed sidebar exclusion, floating overlay & idle animated inset rejection, 3-line layout guide matching, `ScrollContextStitcher`, and `ScrollReplayJudge`.
  - `visual_detect.blood`: 4-edge closed contour `VisualDetector` / `VisualPanelDetector`, `BackdropBeautifier`, `ImageCollageStitcher` (Horizontal/Vertical/Grid/Masonry with 0.25-2x WYSIWYG scaling), watermark layout, and QR payload classifier.
  - `workspace_models.blood`: `SmartClipboardProjectionManager`, transactional `CredentialStorage` planner, `SettingsDirtyTracker` dirty-field merge, `TranslationPatchLayout`, `SelectionActionBarModels` + `InputReplacementCore`, `ShelfStore`, `VisionModelPrepRecord` (120s cold / 20s warm), cloud translate builders (DeepL / Tencent TC3 / Google / Baidu), OCR table Markdown formatter, and LaTeX HTML preview builder.
  - `media_codec.blood`: `SparseGIF` 255-color palette table and changed-rect differ, `MediaClipEditPlan`, `CaptureHistoryRing`.
  - `protocol.blood`: MSnip-compatible `'MSVW'`/`'MSVR'` `VisionWorkerProtocol` binary codec, `OCRStripPlanner`, `OCRTextFormatter`, PII detector, `LiveTextLayout`, multi-protocol LLM SSE chunk parser, `AppConfig` JSON, localization.
- `mac/` (`myss_mac`, 7 ARC Objective-C `.m` shims compiled directly by `blood build` via `c_sources`):
  - `mac_app.m`: `NSStatusItem` accessory menu bar, Carbon global hotkeys, thread-safe event inbox, `ToastHUD`, `NSSavePanel`, TCC CDHash check.
  - `mac_capture.m`: `ScreenCaptureKit` capture, `CGWindowList` snap rects, `ImageIO` Display P3/sRGB + `@2x` DPI PNG/JPEG, `NSPasteboard`, `CGContext` + `Accelerate/vImage` Gaussian blur and 12-tool renderer.
  - `mac_overlay.m`: fullscreen `CGShieldingWindowLevel` freeze overlay with 11x11 magnifier and live annotations, plus always-on-top Pin `NSPanel`.
  - `mac_vision_net.m`: ObjC `Vision` OCR + barcode detection, ephemeral `NSURLSession` HTTPS (zero linkage of Blood's unaudited `pkg/tls` or `std.crypto`), `CommonCrypto` SHA-256/HMAC-SHA256, `Security` Keychain, `DCSCopyTextDefinition`, `AXUIElement`.
  - `mac_longshot.m`: `SCStream` 4-frame BGRA region sampler, 60Hz tagged `CGEvent` synthetic scroll (`scrollCount`), HID idle clock, and floating LongShot preview `NSPanel`.
  - `mac_recording.m`: `SCStream` + `AVAssetWriter` H.264/AAC (`60_000` timescale) + `AVCaptureSession` mic recorder, LZ4 disk-spooled GIF + binary GIF89a `SparseGIF` patcher, `AVMutableComposition`/`AVAssetExportSession` lossless trim/crop/speed/MP4-to-GIF exporter, recording HUD, and `RecordingTrimWindow`.
  - `mac_windows.m`: Dual-pane OCR & custom aspect-fit `LiveTextImageView`, non-persistent LaTeX `WKWebView`, floating `TextTranslateWindow` + `NSURLSessionDataDelegate` streaming SSE, `AVSpeechSynthesizer` TTS + `NLLanguageRecognizer`, `SelectionBubbleController`, extended `AXUIElement` reader (60ms timeout + `AXSecureTextField` guard + `dlsym` `AXTextMarkerRange`), `InputReplacementService`, Collage Studio, Notch-aware Shelf `NSPanel`, 4-Tab Settings window with VoiceOver `NSAccessibility`, HistoryPreview, QuickAccess card, lazy `NSPasteboardItemDataProvider`, `SMAppService` login item, Carbon `CopySymbolicHotKeys` conflict scanner, `malloc_zone_pressure_relief`, and offscreen `--debug-render` UI auditor.
- `app/` (`myss`, entry `myss.main`):
  - `main.blood`, `vision_host.blood`, `replay.blood`: full GUI runtime, isolated `--vision-worker` host with strip splitting & prep-record caching, `--longshot-replay` oracle, `--debug-render` CLI, `--ocr-file`, and `--self-test`.

## CLI Modes

```sh
MySs                                           # Launch menu-bar app
MySs --version                                 # Print version, macOS build, ABI info
MySs --self-test                               # Run full end-to-end verification
MySs --vision-worker                           # Run isolated MSVW/MSVR stdin/stdout OCR worker
MySs --ocr-file <image.png>                    # Run isolated Vision OCR on an image file
MySs --longshot-replay [--self-test|--dir DIR] # Run offline LongShot stitching verifier
MySs --debug-render <dir> [--lang zh-Hans|zh-Hant|en] # Offscreen UI audit (0/2/3/4/6)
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

## License

PolyForm Noncommercial License 1.0.0. Required Notice: Copyright (c) 2026 xy-tuoren (https://github.com/xy-tuoren/MSnip).
