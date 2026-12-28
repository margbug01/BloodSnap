#!/bin/bash
set -euo pipefail

# Installs dist/BloodSnap.app into /Applications/BloodSnap.app for personal use.
# Usage:
#   bash scripts/install.sh [--rebuild] [--dest /Applications/BloodSnap.app]
# Optional env:
#   Set BLOODSNAP_SIGN_IDENTITY with --rebuild to deliberately change the signing identity.

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
REBUILD=0
DEST="/Applications/BloodSnap.app"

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
            echo "Usage: bash scripts/install.sh [--rebuild] [--dest /Applications/BloodSnap.app]"
            exit 0
            ;;
        *)
            echo "Unknown option: $1" >&2
            exit 2
            ;;
    esac
done

SRC="$ROOT/dist/BloodSnap.app"
if [ "$REBUILD" -eq 1 ] || [ ! -d "$SRC" ]; then
    BLOODSNAP_INSTALLED_APP="$DEST" bash "$ROOT/scripts/bundle.sh"
fi

if [ ! -d "$SRC" ]; then
    echo "ERROR: $SRC not found" >&2
    exit 1
fi

echo "==> Installing $SRC -> $DEST"
DEST_PARENT="$(dirname "$DEST")"
mkdir -p "$DEST_PARENT"
STAGE="$DEST_PARENT/.BloodSnap.app.staging.$$"
rm -rf "$STAGE"
trap 'rm -rf "$STAGE"' EXIT
ditto "$SRC" "$STAGE"
codesign --verify --deep --strict "$STAGE"

if [ -e "$DEST" ]; then
    if [ "$REBUILD" -eq 1 ] && [ -n "${BLOODSNAP_SIGN_IDENTITY:-}" ]; then
        echo "WARNING: Explicit signing override may reset macOS privacy permissions." >&2
    else
        source "$ROOT/scripts/bundle.sh"
        CURRENT_ID=$(leaf_sha1 "$DEST")
        NEW_ID=$(leaf_sha1 "$STAGE")
        if [ "$CURRENT_ID" != "$NEW_ID" ]; then
            echo "ERROR: Signing certificate differs from $DEST. Run with --rebuild to reuse the installed identity." >&2
            exit 1
        fi
    fi
fi

rm -rf "$DEST"
mv "$STAGE" "$DEST"
codesign --verify --deep --strict "$DEST"

echo "==> Installed $DEST"
echo "    Bundle ID: local.myss.app (isolated from MSnip)"
