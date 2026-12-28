#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
: "${CXX:=x86_64-w64-mingw32-g++}"
if ! command -v "$CXX" >/dev/null 2>&1; then echo "BLOCKED: $CXX is not installed" >&2; exit 2; fi
work=$(mktemp -d "${TMPDIR:-/tmp}/bloodsnap-win-capture.XXXXXX")
trap 'rm -rf "$work"' EXIT
for source in win/capture.cpp win/longshot.cpp win/recording.cpp; do
  object="$work/$(basename "$source" .cpp).o"
  "$CXX" -std=c++17 -DUNICODE -D_UNICODE -Wall -Wextra -Werror -Os -c "$source" -Iwin -o "$object"
done
if command -v x86_64-w64-mingw32-windres >/dev/null 2>&1; then
  python3 - "$work/BloodSnap.ico" <<'PY'
import struct,sys
png=open('Resources/Icon.png','rb').read()
open(sys.argv[1],'wb').write(struct.pack('<HHH',0,1,1)+struct.pack('<BBBBHHII',0,0,0,0,1,32,len(png),22)+png)
PY
  x86_64-w64-mingw32-windres -Iwin -I"$work" win/BloodSnap.rc -O coff -o "$work/resource.o"
  "$CXX" -std=c++17 -DUNICODE -D_UNICODE -Wall -Wextra -Werror -Os -municode -mwindows \
    win/main.cpp win/editor.cpp win/ocr.cpp win/capture.cpp win/longshot.cpp win/recording.cpp \
    "$work/resource.o" -lgdiplus -lruntimeobject -ldwmapi -lgdi32 -lmsimg32 -lcomdlg32 \
    -lole32 -lshlwapi -lmfplat -lmfreadwrite -lmfuuid -o "$work/BloodSnap.exe"
fi
echo "PASS: Windows capture, longshot, and Media Foundation modules compile"
