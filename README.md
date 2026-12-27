# MySs

Personal noncommercial macOS screenshot, annotation, long-screenshot, pin, OCR, and translation tool rewritten in the Blood programming language (`anomalyco/blood` v0.0.25), based on [xy-tuoren/MSnip](https://github.com/xy-tuoren/MSnip).

## Architecture

Pure Blood-owned workspace (`workspace.blood`) with three packages and zero Swift dependencies:

- `core/` (`myss_core`, `caps: []`, zero FFI):
  - `types.blood`, `geometry.blood`: logical/physical Retina math, 8-handle resize, magnetic snapping, Display P3 to sRGB 3x3 matrix, pixel buffer crop/rotate/flip.
  - `annotation.blood`, `document.blood`: all 12 annotation tools, segmented stroke eraser, 100-step undo/redo stack, 12-`f64` command serializer.
  - `policy.blood`: `AutoSnapPolicy` + `AutoSnapStickyTrail`, `AutomaticCopyPolicy`, `ScrollInputActivity`, 60Hz `ScrollAutoPilot`, `OCRDefaultPresentation`, `HotKeyConflict`, `UpdateCheck`.
  - `scroll_digest.blood`, `scroll_stitcher.blood`: 16-band SIMD (`std.simd.i16x16`) row digests, static header/footer/scrollbar masking, bidirectional origin-0 page canvas with strip undo and 2px `ScrollPageBreak` separation.
  - `media_codec.blood`: `SparseGIF` 255-color palette table and changed-rect differ, `MediaClipEditPlan`, `CaptureHistoryRing`.
  - `protocol.blood`: MSnip-compatible `'MSVW'`/`'MSVR'` `VisionWorkerProtocol` binary codec, `OCRStripPlanner`, `OCRTextFormatter`, PII detector, `LiveTextLayout`, multi-protocol LLM SSE chunk parser, `AppConfig` JSON, localization.
- `mac/` (`myss_mac`, ARC Objective-C `.m` shims compiled directly by `blood build` via `c_sources`):
  - `mac_app.m`: `NSStatusItem` accessory menu bar, Carbon global hotkeys, thread-safe event inbox, `ToastHUD`, `NSSavePanel`, TCC CDHash check.
  - `mac_capture.m`: `ScreenCaptureKit` capture, `CGWindowList` snap rects, `ImageIO` Display P3/sRGB + `@2x` DPI PNG/JPEG, `NSPasteboard`, `CGContext` + `Accelerate/vImage` Gaussian blur and 12-tool renderer.
  - `mac_overlay.m`: fullscreen `CGShieldingWindowLevel` freeze overlay with 11x11 magnifier and live annotations, plus always-on-top Pin `NSPanel`.
  - `mac_vision_net.m`: ObjC `Vision` OCR + barcode detection, ephemeral `NSURLSession` HTTPS (never links Blood's unaudited `pkg/tls`), `CommonCrypto` SHA-256/HMAC-SHA256, `Security` Keychain, `DCSCopyTextDefinition`, `AXUIElement`.
- `app/` (`myss`, entry `myss.main`):
  - Connects `myss_core` and `myss_mac` into the native macOS menu-bar app, `--vision-worker`, `--ocr-file`, and `--self-test`.

## Build, Test, and Bundle

```sh
export PATH="$HOME/.blood/bin:$PATH"
blood check
blood test
bash scripts/bundle.sh
open dist/MySs.app
```

## License

PolyForm Noncommercial License 1.0.0. Required Notice: Copyright (c) 2026 xy-tuoren (https://github.com/xy-tuoren/MSnip).
