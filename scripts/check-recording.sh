#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d "${TMPDIR:-/tmp}/bloodsnap-recording.XXXXXX")
trap 'rm -f "$tmp/check"; rmdir "$tmp"' EXIT
clang -std=c23 -fobjc-arc -Wall -Wextra scripts/check-recording.m \
    -framework AppKit -framework AVFoundation -framework CoreGraphics -framework CoreMedia \
    -framework CoreVideo -framework ImageIO -framework QuartzCore -framework ScreenCaptureKit \
    -framework UniformTypeIdentifiers -o "$tmp/check"
"$tmp/check"
