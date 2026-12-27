#!/bin/bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
export PATH="$HOME/.blood/bin:$PATH"

ARCH="${1:-$(uname -m)}"
OPT_LEVEL="${MYSS_OPT:-s}"
LTO_MODE="${MYSS_LTO:-thin}"
VERSION="0.1.0"
APP_NAME="MySs"
APP_DIR="$ROOT/dist/$APP_NAME.app"
BIN_PATH="$APP_DIR/Contents/MacOS/$APP_NAME"
PLIST_PATH="$APP_DIR/Contents/Info.plist"
ENTITLEMENTS="$ROOT/Resources/MySs.entitlements"
SIZE_LIMIT_KB=3686

if [ "$ARCH" = "x86_64" ]; then
    TARGET="macos-x64"
    SIZE_LIMIT_KB=5120
else
    TARGET="macos-arm64"
fi

echo "==> Building $APP_NAME ($TARGET, --release --opt $OPT_LEVEL --lto $LTO_MODE)"
rm -rf "$APP_DIR"
mkdir -p "$APP_DIR/Contents/MacOS" "$APP_DIR/Contents/Resources"

cd "$ROOT"
MACOSX_DEPLOYMENT_TARGET="${MACOSX_DEPLOYMENT_TARGET:-14.4}" \
    blood build myss.main --release --opt "$OPT_LEVEL" --lto "$LTO_MODE" --target "$TARGET" -o "$BIN_PATH"

strip -x "$BIN_PATH" || true
chmod +x "$BIN_PATH"

cp "$ROOT/LICENSE" "$APP_DIR/Contents/Resources/LICENSE"

cat > "$PLIST_PATH" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleDevelopmentRegion</key>
    <string>zh_CN</string>
    <key>CFBundleExecutable</key>
    <string>$APP_NAME</string>
    <key>CFBundleIdentifier</key>
    <string>local.myss.app</string>
    <key>CFBundleInfoDictionaryVersion</key>
    <string>6.0</string>
    <key>CFBundleName</key>
    <string>$APP_NAME</string>
    <key>CFBundlePackageType</key>
    <string>APPL</string>
    <key>CFBundleShortVersionString</key>
    <string>$VERSION</string>
    <key>CFBundleVersion</key>
    <string>1</string>
    <key>LSMinimumSystemVersion</key>
    <string>14.4</string>
    <key>LSUIElement</key>
    <true/>
    <key>NSHighResolutionCapable</key>
    <true/>
    <key>NSScreenCaptureUsageDescription</key>
    <string>MySs needs screen recording permission to capture screenshots, long screenshots, and OCR regions.</string>
    <key>NSMicrophoneUsageDescription</key>
    <string>MySs needs microphone permission to record audio during screen recording.</string>
</dict>
</plist>
EOF

echo "==> Security symbol audit (forbid Blood unaudited pkg/tls & std.crypto)"
if nm -u "$BIN_PATH" 2>/dev/null | grep -E 'blood_.*(pkg_tls|std_crypto)' >/dev/null 2>&1; then
    echo "ERROR: unaudited Blood TLS/crypto symbol linked into binary!" >&2
    exit 1
fi
if nm "$BIN_PATH" 2>/dev/null | grep -E '(__tls_|std__crypto__)' >/dev/null 2>&1; then
    echo "ERROR: unaudited Blood TLS/crypto symbol found in binary!" >&2
    exit 1
fi
echo "    OK: 0 unaudited Blood TLS/crypto symbols"

echo "==> Signing $APP_DIR (Hardened Runtime)"
SIGN_ID="${MYSS_SIGN_IDENTITY:--}"
codesign --force --deep --options runtime --entitlements "$ENTITLEMENTS" --sign "$SIGN_ID" "$APP_DIR"
codesign --verify --deep --strict "$APP_DIR"

SIZE_KB=$(du -sk "$APP_DIR" | awk '{print $1}')
BIN_BYTES=$(stat -f '%z' "$BIN_PATH")
echo "==> Bundle size: ${SIZE_KB} KB (binary ${BIN_BYTES} bytes, gate <= ${SIZE_LIMIT_KB} KB)"
if [ "$SIZE_KB" -gt "$SIZE_LIMIT_KB" ]; then
    echo "ERROR: $APP_DIR (${SIZE_KB} KB) exceeds size limit (${SIZE_LIMIT_KB} KB)" >&2
    exit 1
fi

echo "==> Smoke testing bundled executable"
"$BIN_PATH" --version
"$BIN_PATH" --self-test
echo "==> Bundle ready: $APP_DIR"
