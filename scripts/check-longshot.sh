#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/bloodsnap-longshot-check.XXXXXX")
trap 'rm -f "$work/check" "$work/ink.a"; rmdir "$work"' EXIT
bash scripts/build-ink.sh macos "$work"
clang -Os -fobjc-arc -std=c23 -Wall -Wextra -I mac scripts/check-longshot.m mac/mac_{overlay,vision_net,app,capture,longshot,recording}.m \
  "$work/ink.a" -framework Accelerate -framework AppKit -framework ApplicationServices -framework AVFoundation \
  -framework Carbon -framework CoreGraphics -framework CoreMedia -framework CoreServices -framework CoreText \
  -framework CoreVideo -framework Foundation -framework ImageIO -framework NaturalLanguage -framework QuartzCore \
  -framework ScreenCaptureKit -framework Security -framework ServiceManagement -framework UniformTypeIdentifiers \
  -framework VideoToolbox -framework Vision -framework WebKit -o "$work/check"
"$work/check"
if [[ ${1:-} == --memory ]]; then
  for run in {1..5}; do
    for mode in legacy mapped; do
      /usr/bin/time -l "$work/check" "$mode" 2>&1 | grep -E 'verified|peak memory footprint|maximum resident set'
    done
  done
fi
