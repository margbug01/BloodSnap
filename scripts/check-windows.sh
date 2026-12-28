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
grep -q 'asInvoker' win/BloodSnap.manifest || fail 'requested execution level missing'
grep -RniE 'AKIA[0-9A-Z]{16}|BEGIN (RSA|OPENSSH|EC) PRIVATE KEY|sk-[A-Za-z0-9]{20,}|Authorization:[[:space:]]*Bearer' win scripts/bundle-windows.sh && fail 'possible credential material in Windows sources'

bash scripts/bundle-windows.sh
name=BloodSnap-0.1.1-windows-x64-preview
archive="dist/$name.zip"
[ -s "$archive" ] || fail 'ZIP was not created'
unzip -t "$archive" >/dev/null || fail 'ZIP integrity check failed'
x86_64-w64-mingw32-objdump -p "dist/$name/BloodSnap.exe" > /tmp/bloodsnap-windows-pe.txt
 grep -q 'pei-x86-64' /tmp/bloodsnap-windows-pe.txt || fail 'PE is not x64'
grep -qi 'DLL Name: gdiplus.dll' /tmp/bloodsnap-windows-pe.txt || fail 'GDI+ dependency missing'
grep -qi 'DLL Name: user32.dll' /tmp/bloodsnap-windows-pe.txt || fail 'user32 dependency missing'

printf 'PASS build, x64 PE, manifest, system DLLs, ZIP, and source-sensitive-content checks\n'
printf 'INCONCLUSIVE Windows runtime features require a Windows x64 host\n'
