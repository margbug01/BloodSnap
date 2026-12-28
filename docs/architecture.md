# BloodSnap · macOS architecture

The Blood workspace contains three packages. The app bundle also includes a small Swift helper for Apple Translation. It requires the macOS 26 SDK at build time and macOS 15 or later for system translation. Language packs may need to be downloaded on first use. The helper exits after each batch. See [feature and memory checks](../ALIGNMENT.md) for the verified scope.

## [core](../core) (`bloodsnap_core`, `caps: []`, zero FFI)

- `types.blood`, `geometry.blood`: logical/physical Retina math, 8-handle resize, magnetic snapping, Display P3 to sRGB 3x3 matrix, pixel buffer crop/rotate/flip.
- `annotation.blood`, `document.blood`: all 12 annotation tools, segmented stroke eraser, 100-step undo/redo stack, 12-`f64` command serializer.
- `policy.blood`: `AutoSnapPolicy` + `AutoSnapStickyTrail`, `AutomaticCopyPolicy`, `ScrollInputActivity`, 60Hz `ScrollAutoPilot`, `OCRDefaultPresentation`, `HotKeyConflict`, `UpdateCheck`.
- `scroll_digest.blood`, `scroll_stitcher.blood`, `scroll_advanced.blood`: 16-band SIMD (`std.simd.i16x16`) row digests, static margins/scrollbar masking, bidirectional origin-0 page canvas with strip undo and 2px `ScrollPageBreak` separation, 16-lane `ScrollLandmarks`, fixed sidebar exclusion, floating overlay & idle animated inset rejection, 3-line layout guide matching, `ScrollContextStitcher`, and `ScrollReplayJudge`.
- `visual_detect.blood`: 4-edge closed contour `VisualDetector` / `VisualPanelDetector`, `BackdropBeautifier`, `ImageCollageStitcher` (Horizontal/Vertical/Grid/Masonry with 0.25-2x WYSIWYG scaling), watermark layout, and QR payload classifier.
- `workspace_models.blood`: `SmartClipboardProjectionManager`, transactional `CredentialStorage` planner, `SettingsDirtyTracker` dirty-field merge, `TranslationPatchLayout`, `SelectionActionBarModels` + `InputReplacementCore`, `ShelfStore`, `VisionModelPrepRecord` (120s cold / 20s warm), cloud translate builders (DeepL / Tencent TC3 / Google / Baidu), OCR table Markdown formatter, and LaTeX HTML preview builder.
- `media_codec.blood`: `SparseGIF` 255-color palette table and changed-rect differ, `MediaClipEditPlan`, `CaptureHistoryRing`.
- `protocol.blood`: MSnip-compatible `'MSVW'`/`'MSVR'` `VisionWorkerProtocol` binary codec, `OCRStripPlanner`, `OCRTextFormatter`, PII detector, `LiveTextLayout`, multi-protocol LLM SSE chunk parser, `AppConfig` JSON, localization.

## [mac](../mac) (`bloodsnap_mac`, 7 ARC Objective-C `.m` shims compiled directly by `blood build` via `c_sources`)

- `mac_app.m`: `NSStatusItem` accessory menu bar, Carbon global hotkeys, thread-safe event inbox, `ToastHUD`, `NSSavePanel`, TCC CDHash check.
- `mac_capture.m`: `ScreenCaptureKit` capture, `CGWindowList` snap rects, `ImageIO` Display P3/sRGB + `@2x` DPI PNG/JPEG, `NSPasteboard`, `CGContext` + `Accelerate/vImage` Gaussian blur and 12-tool renderer.
- `mac_overlay.m`: fullscreen `CGShieldingWindowLevel` freeze overlay with 11x11 magnifier and live annotations, plus always-on-top Pin `NSPanel`.
- `mac_vision_net.m`: ObjC `Vision` OCR + barcode detection, ephemeral `NSURLSession` HTTPS (zero linkage of Blood's unaudited `pkg/tls` or `std.crypto`), `CommonCrypto` SHA-256/HMAC-SHA256, `Security` Keychain, `DCSCopyTextDefinition`, `AXUIElement`.
- Each scrolling selection starts a short-lived `--longshot-worker` from the signed app executable. [The worker](../mac/longshot_process.h) owns the ScreenCaptureKit stream, floating preview, automatic scrolling and encoding. [The strip store](../mac/longshot_store.h) uses anonymous files for image strips and undo frames. It reads bounded windows with `mmap` and writes PNG rows incrementally. The menu process receives a read-only mapping of the encoded PNG and a small thumbnail. The worker exits after stop, copy or save and watches for parent exit.
- `mac_recording.m`: `SCStream` + `AVAssetWriter` H.264/AAC (`60_000` timescale) + `AVCaptureSession` mic recorder, silent MP4 source for editable GIF recordings, `AVMutableComposition`/`AVAssetExportSession` trim/crop/speed and frame-by-frame MP4-to-GIF export, recording HUD, and `RecordingTrimWindow`.
- `mac_windows.m`: Dual-pane OCR & custom aspect-fit `LiveTextImageView`, non-persistent LaTeX `WKWebView`, floating `TextTranslateWindow` + `NSURLSessionDataDelegate` streaming SSE, `AVSpeechSynthesizer` TTS + `NLLanguageRecognizer`, `SelectionBubbleController`, extended `AXUIElement` reader (60ms timeout + `AXSecureTextField` guard + `dlsym` `AXTextMarkerRange`), `InputReplacementService`, Collage Studio, Notch-aware Shelf `NSPanel`, six-page Settings window with VoiceOver `NSAccessibility`, HistoryPreview, QuickAccess card, lazy `NSPasteboardItemDataProvider`, `SMAppService` login item, Carbon `CopySymbolicHotKeys` conflict scanner, `malloc_zone_pressure_relief`, and offscreen `--debug-render` UI auditor.

## [app](../app) (`bloodsnap`, entry `bloodsnap.main`)

- `main.blood`, `vision_host.blood`, `replay.blood`: full GUI runtime, isolated `--vision-worker` host with strip splitting & prep-record caching, `--longshot-replay` oracle, `--debug-render` CLI, `--ocr-file`, and `--self-test`.

## Shared screenshot annotations

[BloodSnap Ink](../ink/annotation.blood) owns the screenshot editors’ common tool keys, palette, label contrast, stroke sampling, shape constraints, commit rules, step radius and arrow geometry. Both native painters call its [C ABI](../ui/annotation_geometry.h). The Windows renderer stores the drawing scale with each mark so preview and export use the same logical width. Each host still handles input methods, undo storage, drawing, redaction and OS integration. The recording overlay has a separate drawing path.

The Mac app links the `bloodsnap_ink` workspace dependency. Standalone AppKit checks use a static archive. Blood 0.0.25 cannot emit a Windows static archive directly. [The build helper](../scripts/build-ink.sh) emits Windows LLVM IR, selects the shards containing the exported functions, targets baseline x64 and checks imports before linking the COFF objects into the portable application. New exports must be reachable from `check_geometry` and declared in the ABI header. [The native ABI test](../scripts/test-ink.cpp) checks the returned structs on both targets.

## BloodUI layouts

[BloodUI](https://github.com/Mail-0/BloodUI/tree/7b578a79d1c0926f07a855bf2676998989ed68c4) computes flex layouts ahead of time. Both launchers consume the same tree. [AppKit geometry](../mac/launcher_layout.h) uses a bottom-left origin, while [Windows geometry](../ui/bloodui_layout.h) uses a top-left origin. Windows omits the inset occupied by its native caption. The Windows editor, recording bar, text workspace, settings, history, shelf and collage also consume generated slots. Win32 adapts the slots to DPI, available space and input, and GDI+ paints the components. Neither app starts a second event loop or requires BloodUI at runtime.

Edit [the layout](../scripts/launcher.blood) and run `bash scripts/layout.sh`. Check in both generated headers. Use `bash scripts/layout.sh --check` to verify reproducibility. `BLOODUI_DIR` may point to a local checkout containing the pinned revision.
