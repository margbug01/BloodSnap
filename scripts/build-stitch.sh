#!/bin/bash
# Build the Blood scrolling-capture stitcher as one MinGW object: scripts/build-stitch.sh OUT_DIR
set -euo pipefail
cd "$(dirname "$0")/.."
export PATH="$HOME/.blood/bin:$PATH"
work=$(cd "$1" && pwd)
prefix=x86_64-w64-mingw32-
if [[ $OSTYPE == msys* ]]; then prefix=; fi
rm -rf "$work/stitch"
mkdir -p "$work/stitch"
# Blood defaults to x86-64-v3. Keep the portable build usable without AVX.
(cd stitch && BLOOD_CPU=x86-64 blood build bloodsnap_stitch.check --release --target windows-x64 --emit ir -o "$work/stitch/ir")
for ir in "$work"/stitch/ir/*.ll; do
    # ld cannot place LLVM's address-significance section and would write a broken EXE.
    clang -x ir -target x86_64-w64-windows-gnu -Wno-override-module -fno-addrsig -O2 \
        -ffunction-sections -fdata-sections -c "$ir" -o "${ir%.ll}.o"
done
# The runtime names its default exit hooks with an MSVC linker directive, which ld ignores.
hook=blood_restore_abnormal_exit
"${prefix}ld" -r --defsym $hook=__blood_default_$hook --defsym ${hook}_async=__blood_default_${hook}_async \
    "$work"/stitch/ir/*.o -o "$work/stitch/all.o"
# Hide the runtime and its unused main() from the C++ program.
"${prefix}objcopy" --wildcard --keep-global-symbol='bs_stitch_*' -R .drectve "$work/stitch/all.o" "$work/stitch.o"
exports() { grep -oE 'bs_stitch_[a-z_]+' | sort -u; }
diff <(exports < stitch/session.h) <("${prefix}nm" -g --defined-only "$work/stitch.o" | exports)
rm -rf "$work/stitch"
echo 'PASS Blood stitcher exports'
