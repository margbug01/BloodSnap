#!/bin/bash
# Build and inspect the Windows x64 artifact. No Windows runtime is assumed.
set -euo pipefail
cd "$(dirname "$0")/.."

fail() { printf 'ISSUES %s\n' "$*" >&2; exit 1; }
[ -f win/main.cpp ] || fail 'win/main.cpp missing'
[ -f win/BloodSnap.manifest ] || fail 'manifest missing'
[ -f win/BloodSnap.rc ] || fail 'resource script missing'
[ -f win/README.txt ] || fail 'Windows README missing'

grep -q 'processorArchitecture="amd64"' win/BloodSnap.manifest || fail 'manifest is not amd64'
grep -q 'PerMonitorV2' win/BloodSnap.manifest || fail 'PerMonitorV2 DPI declaration missing'
version=$(sed -n 's/^name=BloodSnap-\(.*\)-windows-x64-preview$/\1/p' scripts/bundle-windows.sh)
grep -qF "L\"$version\"" win/version.h || fail 'win/version.h does not match the package version'
grep -qF "\"FileVersion\", \"$version\"" win/BloodSnap.rc || fail 'resource version does not match the package version'
grep -q 'asInvoker' win/BloodSnap.manifest || fail 'requested execution level missing'
grep -RniE 'AKIA[0-9A-Z]{16}|BEGIN (RSA|OPENSSH|EC) PRIVATE KEY|sk-[A-Za-z0-9]{20,}|Authorization:[[:space:]]*Bearer' win scripts/bundle-windows.sh && fail 'possible credential material in Windows sources'

bash scripts/bundle-windows.sh
name=BloodSnap-0.1.5-windows-x64-preview
archive="dist/$name.zip"
[ -s "$archive" ] || fail 'ZIP was not created'
unzip -t "$archive" >/dev/null || fail 'ZIP integrity check failed'
dump=x86_64-w64-mingw32-objdump
if [[ $OSTYPE == msys* ]]; then dump=objdump; fi
pe=$("$dump" -p "dist/$name/BloodSnap.exe")
grep -q 'pei-x86-64' <<<"$pe" || fail 'PE is not x64'
grep -qi 'DLL Name: gdiplus.dll' <<<"$pe" || fail 'GDI+ dependency missing'
grep -qi 'DLL Name: user32.dll' <<<"$pe" || fail 'user32 dependency missing'

printf 'PASS build, x64 PE, manifest, system DLLs, ZIP, and source-sensitive-content checks\n'
if [[ $OSTYPE == msys* ]]; then
    "dist/$name/BloodSnap.exe" --self-test
    python3 scripts/check-windows-ui.py "dist/$name/BloodSnap.exe"
    bash scripts/check-windows-capture.sh
    work=$(mktemp -d "${TMPDIR:-/tmp}/bloodsnap-service.XXXXXX")
    trap 'rm -rf "$work"' EXIT
    g++ -std=c++17 -D_WIN32_WINNT=0x0A00 -DUNICODE -D_UNICODE -Wall -Wextra -Werror -Os -static -Iwin \
        scripts/test-windows-service.cpp win/service.cpp -lruntimeobject -lwinhttp -ladvapi32 -lole32 -o "$work/test.exe"
    python3 scripts/check-windows-service.py "$work/test.exe"
    g++ -std=c++17 -D_WIN32_WINNT=0x0A00 -DUNICODE -D_UNICODE -Wall -Wextra -Werror -Os -static -Iwin \
        scripts/test-windows-update.cpp win/updater.cpp -lwinhttp -lbcrypt -o "$work/test-update.exe"
    "$work/test-update.exe"
    bash scripts/build-ink.sh windows-x64 "$work"
    g++ -std=c++17 -Os -static scripts/test-ink.cpp "$work"/ink-*.o -o "$work/test-ink.exe"
    "$work/test-ink.exe"
    g++ -std=c++17 -D_WIN32_WINNT=0x0A00 -DUNICODE -D_UNICODE -Wall -Wextra -Werror -Os -static -Iwin \
        scripts/test-windows-ui.cpp "$work"/ink-*.o -lgdiplus -lgdi32 -o "$work/test-ui.exe"
    "$work/test-ui.exe"
    g++ -std=c++17 -D_WIN32_WINNT=0x0A00 -DUNICODE -D_UNICODE -Wall -Wextra -Werror -Os -static -Iwin \
        scripts/test-windows-clipboard.cpp -lgdiplus -lgdi32 -lole32 -o "$work/test-clipboard.exe"
    "$work/test-clipboard.exe"
    g++ -std=c++17 -D_WIN32_WINNT=0x0A00 -DUNICODE -D_UNICODE -Wall -Wextra -Werror -Os -static -Iwin \
        scripts/test-windows-shortcuts.cpp -limm32 -lgdiplus -lgdi32 -ldwmapi -o "$work/test-shortcuts.exe"
    "$work/test-shortcuts.exe"
    g++ -std=c++17 -D_WIN32_WINNT=0x0A00 -DUNICODE -D_UNICODE -Wall -Wextra -Werror -Os -static -Iwin \
        scripts/test-windows-editor.cpp "$work"/ink-*.o -lgdiplus -lgdi32 -lmsimg32 -lole32 -loleacc -loleaut32 -luuid -ldwmapi -lcomdlg32 -o "$work/test-editor.exe"
    "$work/test-editor.exe"
    bash scripts/build-stitch.sh "$work"
    g++ -std=c++17 -D_WIN32_WINNT=0x0A00 -DUNICODE -D_UNICODE -Wall -Wextra -Werror -Os -static -Iwin \
        scripts/test-windows-collage.cpp "$work/stitch.o" -lgdiplus -lgdi32 -lcomdlg32 -lole32 -ldwmapi -lsynchronization -o "$work/test-collage.exe"
    "$work/test-collage.exe"
    if [[ ${BLOODSNAP_BENCHMARK:-0} == 1 ]]; then
        "$work/test-editor.exe" --benchmark
    fi
else
    printf 'INCONCLUSIVE Windows runtime features require a Windows x64 host\n'
fi
