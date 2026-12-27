#!/bin/bash
set -euo pipefail

# Installs dist/MySs.app into /Applications/MySs.app for personal use.
# Usage:
#   bash scripts/install.sh [--rebuild] [--dest /Applications/MySs.app]
# Optional env:
#   MYSS_SIGN_IDENTITY="Apple Development: ..." to preserve stable macOS TCC permissions across rebuilds.

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
REBUILD=0
DEST="/Applications/MySs.app"

while [ $# -gt 0 ]; do
    case "$1" in
        --rebuild)
            REBUILD=1
            shift
            ;;
        --dest)
            DEST="${2:?--dest requires a path}"
            shift 2
            ;;
        -h|--help)
            echo "Usage: bash scripts/install.sh [--rebuild] [--dest /Applications/MySs.app]"
            exit 0
            ;;
        *)
            echo "Unknown option: $1" >&2
            exit 2
            ;;
    esac
done

SRC="$ROOT/dist/MySs.app"
if [ "$REBUILD" -eq 1 ] || [ ! -d "$SRC" ]; then
    bash "$ROOT/scripts/bundle.sh"
fi

if [ ! -d "$SRC" ]; then
    echo "ERROR: $SRC not found" >&2
    exit 1
fi

echo "==> Installing $SRC -> $DEST"
DEST_PARENT="$(dirname "$DEST")"
mkdir -p "$DEST_PARENT"
STAGE="$DEST_PARENT/.MySs.app.staging.$$"
rm -rf "$STAGE"
ditto "$SRC" "$STAGE"
codesign --verify --deep --strict "$STAGE"

rm -rf "$DEST"
mv "$STAGE" "$DEST"
codesign --verify --deep --strict "$DEST"

echo "==> Installed $DEST"
echo "    Bundle ID: local.myss.app (isolated from MSnip)"
echo "    Tip: set MYSS_SIGN_IDENTITY to a local codesigning certificate to keep macOS TCC grants across rebuilds."
