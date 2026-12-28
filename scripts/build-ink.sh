#!/bin/bash
# Build the same Blood package for standalone AppKit checks and MinGW hosts.
set -euo pipefail
cd "$(dirname "$0")/.."
export PATH="$HOME/.blood/bin:$PATH"
work=$(cd "$2" && pwd)
case $1 in
  macos)
    blood build bloodsnap_ink --release --emit staticlib -o "$work/ink.a"
    ;;
  windows-x64)
    # Blood 0.0.25 emits Windows IR but cannot yet archive COFF directly.
    # Keep the exported, allocation-free drawing code separate from app startup.
    (cd ink && blood build bloodsnap_ink.check_geometry --release --target windows-x64 --emit ir -o "$work/ir")
    prefix=x86_64-w64-mingw32-
    if [[ $OSTYPE == msys* ]]; then prefix=; fi
    python3 -I - "$work" "${prefix}nm" <<'PY'
from pathlib import Path
import re, subprocess, sys
work = Path(sys.argv[1])
expected = set(re.findall(r'\b(bs_annotation_\w+)\(', Path('ui/annotation_geometry.h').read_text()))
found = set()
for path in sorted((work/'ir').glob('*.ll')):
    ir = path.read_text()
    names = set(re.findall(r'^define [^\n]*?@(bs_annotation_\w+)\(', ir, re.M))
    if not names:
        continue
    found.update(names)
    # Blood defaults to x86-64-v3. Keep the portable build usable without AVX.
    ir = ir.replace('"target-cpu"="x86-64-v3"', '"target-cpu"="x86-64"')
    if re.search(r'"target-cpu"="(?!x86-64")|"target-features"=', ir):
        raise SystemExit('Review Blood target CPU before shipping this build')
    obj = work / ('ink-' + path.stem + '.o')
    subprocess.run(['clang', '-x', 'ir', '-target', 'x86_64-w64-windows-gnu',
                    '-Wno-override-module', '-Os', '-c', '-', '-o', obj], input=ir.encode(), check=True)
    undefined = subprocess.check_output([sys.argv[2], '-u', obj], text=True)
    for line in undefined.splitlines():
        if line.strip() and line.split()[-1] not in {'ceil', 'trunc', 'round', 'sqrt', 'fabs'}:
            raise SystemExit('Unexpected Blood object import ' + line)
if not expected or found != expected:
    raise SystemExit('Blood export mismatch ' + str(found ^ expected))
print('PASS Blood ink exports', len(found))
PY
    ;;
  *) exit 2 ;;
esac
