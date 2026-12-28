#!/bin/bash
# Build a portable x64 binary with MinGW on Windows or macOS.
set -euo pipefail
cd "$(dirname "$0")/.."
prefix=x86_64-w64-mingw32-
if [[ $OSTYPE == msys* ]]; then prefix=; fi
[[ $("${prefix}g++" -dumpmachine) == x86_64-w64-mingw32 ]] || exit 2
work=$(mktemp -d "${TMPDIR:-/tmp}/bloodsnap-win.XXXXXX")
trap 'rm -rf "$work"' EXIT
name=BloodSnap-0.1.4-windows-x64-preview
mkdir -p dist "$work/$name"
if [[ $OSTYPE == msys* ]]; then
    python3 - "$work" <<'PY'
from PIL import Image
from pathlib import Path
import sys
icon = Image.open('Resources/Icon.png').convert('RGBA')
# Windows adds no margin of its own. Trim the macOS one, as generate-icon.sh does.
edge = round(icon.width * (1 - 1/1.2) / 2)
icon = icon.crop((edge, edge, icon.width-edge, icon.height-edge))
for n in (16, 24, 32, 48, 64, 128, 256):
    icon.resize((n,n), Image.Resampling.LANCZOS).save(Path(sys.argv[1])/f'{n}.png')
PY
else
    bash scripts/generate-icon.sh --windows "$work"
fi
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
(work/'BloodSnap.ico').write_bytes(header+body)
PY
cp win/BloodSnap.{rc,manifest} "$work/"
(cd "$work" && "${prefix}windres" BloodSnap.rc -O coff -o resource.o)
bash scripts/build-ink.sh windows-x64 "$work"
bash scripts/build-stitch.sh "$work"
exe="$work/$name/BloodSnap.exe"
"${prefix}g++" -std=c++17 -D_WIN32_WINNT=0x0A00 -DUNICODE -D_UNICODE -Wall -Wextra -Werror -Os -static -municode -mwindows -s \
    -Wl,--dynamicbase,--nxcompat,--high-entropy-va,--no-insert-timestamp \
    win/main.cpp win/live.cpp win/editor.cpp win/ocr.cpp win/capture.cpp win/longshot.cpp win/recording.cpp win/history.cpp win/workspace.cpp win/collage.cpp win/settings.cpp win/translation.cpp win/service.cpp win/updater.cpp "$work/resource.o" "$work"/ink-*.o "$work/stitch.o" \
    -limm32 -lwtsapi32 -lwinhttp -lbcrypt -ladvapi32 -lgdiplus -lruntimeobject -ldwmapi -lgdi32 -lmsimg32 -lcomdlg32 -lcomctl32 -lole32 -loleacc -loleaut32 -luuid -lwinmm -lmfplat -lmfreadwrite -lmfuuid -lsynchronization -o "$exe"
"${prefix}objdump" -p "$exe" > "$work/pe.txt"
python3 - "$work" "$name" <<'PY'
import pathlib,re,sys,zipfile,hashlib
work=pathlib.Path(sys.argv[1]); name=sys.argv[2]; folder=work/name
pe=(work/'pe.txt').read_text()
assert 'pei-x86-64' in pe and '(Windows GUI)' in pe
libs=set(re.findall(r'DLL Name: (\S+)',pe.lower(),re.I))
assert {'user32.dll','gdiplus.dll','gdi32.dll','shell32.dll'}<=libs
for lib in libs:
    if not lib.startswith('api-ms-win-') and lib not in {'imm32.dll','wtsapi32.dll','winhttp.dll','bcrypt.dll','advapi32.dll','comdlg32.dll','comctl32.dll','dwmapi.dll','gdi32.dll','gdiplus.dll','kernel32.dll','msimg32.dll','shell32.dll','user32.dll','ole32.dll','oleacc.dll','oleaut32.dll','mfplat.dll','mfreadwrite.dll','mf.dll','mfplat.dll','mfreadwrite.dll','msvcrt.dll','ucrtbase.dll'}:
        raise SystemExit('Unexpected dependency '+lib)
exe=(folder/'BloodSnap.exe').read_bytes()
manifest=pathlib.Path('win/BloodSnap.manifest').read_bytes()
assert b'PerMonitorV2' in manifest and b'level="asInvoker"' in manifest
assert manifest in exe
for icon in work.glob('*.png'):
    assert icon.read_bytes() in exe
for src,dest in [('win/README.txt','README.txt'),('CHECKS-WINDOWS.md','CHECKS-WINDOWS.txt'),('LICENSE','LICENSE.txt')]:
    (folder/dest).write_bytes(pathlib.Path(src).read_text(encoding='utf-8').replace('\n','\r\n').encode('utf-8-sig'))
archive=work/(name+'.zip')
with zipfile.ZipFile(archive,'w',zipfile.ZIP_DEFLATED) as z:
    for f in sorted(folder.iterdir()):
        z.writestr(f.name,f.read_bytes())
with zipfile.ZipFile(archive) as z:
    assert z.testzip() is None and z.read('BloodSnap.exe')==exe
    assert sorted(z.namelist())==['BloodSnap.exe','CHECKS-WINDOWS.txt','LICENSE.txt','README.txt']
assert b'Windows OCR' in exe or b'Windows' in exe
print('PASS GUI x64, manifest, icons, system DLLs and ZIP contents')
print('EXE SHA256',hashlib.sha256(exe).hexdigest())
PY
mkdir -p "dist/$name"
cp "$work/$name/"* "dist/$name/"
mv "$work/$name.zip" dist/
cd dist
if command -v sha256sum >/dev/null; then hash=(sha256sum); else hash=(shasum -a 256); fi
"${hash[@]}" "$name.zip" > "$name.zip.sha256"
"${hash[@]}" -c "$name.zip.sha256"
