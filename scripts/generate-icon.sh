#!/bin/bash
set -euo pipefail
out=${1:?Usage: generate-icon.sh output.icns [preview.png] | --windows png-directory}
work=$(mktemp -d "${TMPDIR:-/tmp}/bloodsnap-icon.XXXXXX")
trap 'rm -rf "$work"' EXIT
cat > "$work/icon.c" <<'EOF'
#include "capture_mark.h"
#include <ImageIO/ImageIO.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    if (argc!=3 && argc!=4) return 1;
    int n=atoi(argv[1]);
    double zoom=argc==4 ? atof(argv[3]) : 1;
    CGColorSpaceRef cs=CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef c=CGBitmapContextCreate(NULL,n,n,8,n*4,cs,kCGImageAlphaPremultipliedLast);
    if (!c) return 2;
    CGContextTranslateCTM(c,n/2.,n/2.);
    CGContextScaleCTM(c,zoom*n/1024.,zoom*n/1024.);
    CGContextTranslateCTM(c,-512,-512);
    CGPathRef tile=CGPathCreateWithRoundedRect(CGRectMake(100,100,824,824),190,190,NULL);
    CGContextSaveGState(c);
    CGContextSetShadow(c,CGSizeMake(0,-10*n/1024.),24*n/1024.);
    CGContextSetGrayFillColor(c,1,1);
    CGContextAddPath(c,tile); CGContextFillPath(c);
    CGContextRestoreGState(c);
    CGContextAddPath(c,tile); CGContextClip(c); CGPathRelease(tile);
    const CGFloat stops[]={1,1,1,1, .948,.952,.96,1};
    CGGradientRef paper=CGGradientCreateWithColorComponents(cs,stops,NULL,2);
    CGContextDrawLinearGradient(c,paper,CGPointMake(512,810),CGPointMake(512,100),kCGGradientDrawsBeforeStartLocation);
    CGGradientRelease(paper);
    CGContextTranslateCTM(c,512,512);
    bloodsnap_draw_capture_mark(c, false, n <= 32);
    CGImageRef image=CGBitmapContextCreateImage(c);
    CGContextRelease(c); CGColorSpaceRelease(cs);
    CFURLRef url=CFURLCreateFromFileSystemRepresentation(NULL,(const UInt8 *)argv[2],strlen(argv[2]),false);
    CGImageDestinationRef dest=CGImageDestinationCreateWithURL(url,CFSTR("public.png"),1,NULL);
    CFRelease(url);
    if (!dest || !image) return 3;
    CGImageDestinationAddImage(dest,image,NULL);
    bool ok=CGImageDestinationFinalize(dest);
    CFRelease(dest); CGImageRelease(image);
    return ok ? 0 : 4;
}
EOF
clang -I"$(dirname "$0")/../mac" -std=c17 -O2 -Wall -Wextra -Werror "$work/icon.c" -framework CoreGraphics -framework CoreFoundation -framework ImageIO -o "$work/icon"
if [[ "$out" == --windows ]]; then
    mkdir -p "${2:?Missing PNG output directory}"
    for size in 16 24 32 48 64 128 256; do
        # The macOS margin makes taskbar icons look small on Windows.
        "$work/icon" "$size" "$2/$size.png" 1.2
    done
    exit 0
fi
setdir="$work/AppIcon.iconset"
mkdir -p "$setdir" "$(dirname "$out")"
for size in 16 32 128 256 512; do
    "$work/icon" "$size" "$setdir/icon_${size}x${size}.png"
    "$work/icon" "$((size*2))" "$setdir/icon_${size}x${size}@2x.png"
done
iconutil -c icns "$setdir" -o "$out"
if [[ -n ${2:-} ]]; then cp "$setdir/icon_256x256.png" "$2"; fi
