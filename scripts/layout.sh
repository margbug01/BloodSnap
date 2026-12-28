#!/bin/bash
# Regenerate the native layout without adding a second event loop to the menu app.
set -euo pipefail
export PATH="$HOME/.blood/bin:$PATH"
root=$(cd "$(dirname "$0")/.." && pwd)
revision=7b578a79d1c0926f07a855bf2676998989ed68c4
work=$(mktemp -d "${TMPDIR:-/tmp}/bloodsnap-layout.XXXXXX")
trap 'rm -rf "$work"' EXIT
cd "$work"
if [[ -n ${BLOODUI_DIR:-} ]]; then
    git -C "$BLOODUI_DIR" archive "$revision" | tar -x
else
    git init -q
    git fetch -q --depth=1 https://github.com/Mail-0/BloodUI.git "$revision"
    git archive "$revision" | tar -x
fi
cp "$root/scripts/launcher.blood" .
blood pkg fetch
blood build bloodui.main -o "$work/layout"
"$work/layout" > layouts.txt
python3 -I - <<'PY'
from pathlib import Path
mac, windows = Path('layouts.txt').read_bytes().split(b'\n---\n')
Path('launcher_layout.h').write_bytes(mac + b'\n')
Path('bloodui_layout.h').write_bytes(windows)
PY
if [[ ${1:-} == --check ]]; then
    cmp launcher_layout.h "$root/mac/launcher_layout.h"
    cmp bloodui_layout.h "$root/ui/bloodui_layout.h"
else
    mkdir -p "$root/ui"
    cp launcher_layout.h "$root/mac/launcher_layout.h"
    cp bloodui_layout.h "$root/ui/bloodui_layout.h"
fi
