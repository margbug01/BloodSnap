#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/bloodsnap-overlay-check.XXXXXX")
trap 'rm -rf "$work"' EXIT
sources=(scripts/check-overlay.m)
if [[ ${1:-} == --memory ]]; then
  shift
  sources=(scripts/overlay-memory.m mac/mac_windows.m)
elif [[ ${1:-} == --demo ]]; then
  shift
  sources=(scripts/render-demo.m)
elif [[ ${1:-} == --edit ]]; then
  shift
  sources=(scripts/check-overlay-edit.m mac/mac_windows.m)
elif [[ ${1:-} == --pin-transfer ]]; then
  shift
  sources=(scripts/check-pin-transfer.m mac/mac_windows.m)
elif [[ ${1:-} == --library ]]; then
  shift
  sources=(scripts/check-library.m mac/mac_overlay.m)
fi
if [[ ${1:-} == --vision-memory ]]; then
  shift
  sources=(scripts/check-vision-memory.m mac/mac_overlay.m mac/mac_windows.m)
  export BLOODSNAP_VISION_WORKER_BIN="${BLOODSNAP_VISION_WORKER_BIN:-$PWD/dist/BloodSnap.app/Contents/MacOS/BloodSnap}"
elif [[ ${1:-} == --codes ]]; then
  shift
  sources=(scripts/check-codes.m mac/mac_overlay.m mac/mac_windows.m -framework CoreImage)
else
  sources+=(mac/mac_vision_net.m)
fi
bash scripts/build-ink.sh macos "$work"
clang -Os -fobjc-arc -std=c23 -Wall -Wextra -I mac "${sources[@]}" mac/mac_{app,capture,longshot,recording}.m \
  "$work/ink.a" -framework Accelerate -framework AppKit -framework ApplicationServices -framework AVFoundation \
  -framework Carbon -framework CoreGraphics -framework CoreMedia -framework CoreServices -framework CoreText \
  -framework CoreVideo -framework Foundation -framework ImageIO -framework NaturalLanguage -framework QuartzCore \
  -framework ScreenCaptureKit -framework Security -framework ServiceManagement -framework UniformTypeIdentifiers \
  -framework VideoToolbox -framework Vision -framework WebKit -o "$work/check-overlay"
if [[ ${sources[0]} == scripts/overlay-memory.m ]]; then
  BLOODSNAP_MEMORY_STROKES=1 "$work/check-overlay"
fi
BLOODSNAP_VISION_WORKER_BIN="${BLOODSNAP_VISION_WORKER_BIN:-$work/check-overlay}" "$work/check-overlay" "$@"
