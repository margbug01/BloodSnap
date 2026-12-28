#!/bin/bash
# Cross-compile and verify a portable Windows x64 build with Homebrew mingw-w64.
set -euo pipefail
cd "$(dirname "$0")/.."
command -v x86_64-w64-mingw32-g++ >/dev/null || { echo 'missing x86_64-w64-mingw32-g++' >&2; exit 2; }
command -v x86_64-w64-mingw32-windres >/dev/null || { echo 'missing x86_64-w64-mingw32-windres' >&2; exit 2; }
command -v sips >/dev/null || { echo 'missing sips for icon generation' >&2; exit 2; }
work=$(mktemp -d "${TMPDIR:-/tmp}/myss-win.XXXXXX")
trap 'rm -rf "$work"' EXIT
prefix=x86_64-w64-mingw32
name=MySs-0.1.0-windows-x64-preview
mkdir -p dist "$work/$name"
for n in 16 24 32 48 64 128 256; do
    sips -z "$n" "$n" Resources/Icon.png --out "$work/$n.png" >/dev/null
done
python3 - "$work" <<'PY'
import sys,struct,pathlib
work=pathlib.Path(sys.argv[1])
images=sorted(work.glob('*.png'),key=lambda p:int(p.stem))
header=bytearray(struct.pack('<HHH',0,1,len(images)))
body=bytearray()
for path in images:
    png=path.read_bytes()
    n=int(path.stem)
    assert png[:8]==b'\x89PNG\r\n\x1a\n' and struct.unpack('>II',png[16:24])==(n,n)
    header+=struct.pack('<BBBBHHII',n%256,n%256,0,0,1,32,len(png),6+16*len(images)+len(body))
    body+=png
(work/'MySs.ico').write_bytes(header+body)
PY
"$prefix-windres" -I win -I "$work" win/MySs.rc -O coff -o "$work/resource.o"
exe="$work/$name/MySs.exe"
"$prefix-g++" -std=c++17 -DUNICODE -D_UNICODE -Wall -Wextra -Werror -Os -static -municode -mwindows -s \
    -Wl,--dynamicbase,--nxcompat,--high-entropy-va,--no-insert-timestamp \
    win/main.cpp win/editor.cpp win/ocr.cpp win/capture.cpp win/longshot.cpp win/recording.cpp win/history.cpp win/workspace.cpp win/collage.cpp win/settings.cpp win/translation.cpp "$work/resource.o" \
    -lgdiplus -lruntimeobject -ldwmapi -lgdi32 -lmsimg32 -lcomdlg32 -lole32 -lwinmm -lmfplat -lmfreadwrite -lmfuuid -o "$exe"
"$prefix-objdump" -p "$exe" > "$work/pe.txt"
python3 - "$work" "$name" <<'PY'
import pathlib,re,sys,zipfile,hashlib
work=pathlib.Path(sys.argv[1]); name=sys.argv[2]; folder=work/name
pe=(work/'pe.txt').read_text()
assert 'pei-x86-64' in pe and '(Windows GUI)' in pe
libs=set(re.findall(r'DLL Name: (\S+)',pe.lower(),re.I))
assert {'user32.dll','gdiplus.dll','gdi32.dll','shell32.dll'}<=libs
for lib in libs:
    if not lib.startswith('api-ms-win-') and lib not in {'comdlg32.dll','dwmapi.dll','gdi32.dll','gdiplus.dll','kernel32.dll','msimg32.dll','shell32.dll','user32.dll','ole32.dll','mfplat.dll','mfreadwrite.dll','mf.dll','mfplat.dll','mfreadwrite.dll','msvcrt.dll','ucrtbase.dll'}:
        raise SystemExit('Unexpected dependency '+lib)
exe=(folder/'MySs.exe').read_bytes()
manifest=pathlib.Path('win/MySs.manifest').read_bytes()
assert b'PerMonitorV2' in manifest and b'level="asInvoker"' in manifest
assert manifest in exe
for icon in work.glob('*.png'):
    assert icon.read_bytes() in exe
for src,dest in [('win/README.txt','README.txt'),('CHECKS-WINDOWS.md','CHECKS-WINDOWS.txt'),('LICENSE','LICENSE.txt')]:
    (folder/dest).write_bytes(pathlib.Path(src).read_text().replace('\n','\r\n').encode('utf-8-sig'))
archive=work/(name+'.zip')
with zipfile.ZipFile(archive,'w',zipfile.ZIP_DEFLATED) as z:
    for f in sorted(folder.iterdir()):
        z.writestr(f.name,f.read_bytes())
with zipfile.ZipFile(archive) as z:
    assert z.testzip() is None and z.read('MySs.exe')==exe
    assert sorted(z.namelist())==['CHECKS-WINDOWS.txt','LICENSE.txt','MySs.exe','README.txt']
assert b'Windows OCR' in exe or b'Windows' in exe
print('PASS GUI x64, manifest, icons, system DLLs and ZIP contents')
print('EXE SHA256',hashlib.sha256(exe).hexdigest())
PY
mkdir -p "dist/$name"
cp "$work/$name/"* "dist/$name/"
mv "$work/$name.zip" dist/
cd dist
shasum -a 256 "$name.zip" > "$name.zip.sha256"
shasum -a 256 -c "$name.zip.sha256"
