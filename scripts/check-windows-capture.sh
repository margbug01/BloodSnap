#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
if [[ $OSTYPE == msys* ]]; then : "${CXX:=g++}"; else : "${CXX:=x86_64-w64-mingw32-g++}"; fi
work=$(mktemp -d "${TMPDIR:-/tmp}/bloodsnap-media.XXXXXX")
trap 'rm -rf "$work"' EXIT
bash scripts/build-stitch.sh "$work"
"$CXX" -std=c++17 -D_WIN32_WINNT=0x0A00 -DUNICODE -D_UNICODE -Wall -Wextra -Werror -Os -static -Iwin \
  scripts/test-windows-media.cpp win/capture.cpp win/longshot.cpp win/recording.cpp "$work/stitch.o" \
  -lgdiplus -lgdi32 -lole32 -lmfplat -lmfreadwrite -lmfuuid -lsynchronization -o "$work/test.exe"
if [[ $OSTYPE == msys* ]]; then
    cd "$work"
    ./test.exe
    if command -v ffmpeg >/dev/null; then
        python3 - <<'PY'
import subprocess
for path in ['test.gif','test.mp4']:
    pixels=subprocess.check_output(['ffmpeg','-loglevel','error','-i',path,'-fps_mode','passthrough','-pix_fmt','rgb24','-f','rawvideo','-'])
    stride=320*192*3
    assert len(pixels)==10*stride, (path,len(pixels)/stride)
    assert pixels[0]>200 and pixels[stride-1]>200, (path,pixels[:3],pixels[stride-3:stride])
    assert pixels[9*stride+1]>120
    print('PASS',path,'10 frames, upright, changing colors')
from array import array
pcm=array('h',subprocess.check_output(['ffmpeg','-loglevel','error','-i','test.mp4','-map','0:a','-f','s16le','-']))
assert 90000<len(pcm)<108000 and max(pcm)>2000 and min(pcm)<-2000
print('PASS AAC stereo synthetic audio',len(pcm)//2,'frames')
PY
    fi
else
    echo 'PASS Windows media test compiled (runtime requires Windows)'
fi
