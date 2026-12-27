#!/bin/bash
set -euo pipefail
out=${1:?Usage: generate-icon.sh output.icns [preview.png]}
work=$(mktemp -d "${TMPDIR:-/tmp}/myss-icon.XXXXXX")
trap 'rm -rf "$work"' EXIT
setdir="$work/AppIcon.iconset"
mkdir -p "$setdir" "$(dirname "$out")"
cat > "$work/icon.c" <<'EOF'
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    if (argc!=3) return 1;
    int n=atoi(argv[1]);
    CGColorSpaceRef cs=CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef c=CGBitmapContextCreate(NULL,n,n,8,n*4,cs,kCGImageAlphaPremultipliedLast);
    if (!c) return 2;
    CGContextScaleCTM(c,n/1024.,n/1024.);
    CGPathRef tile=CGPathCreateWithRoundedRect(CGRectMake(100,100,824,824),190,190,NULL);
    CGContextSaveGState(c);
    CGContextSetShadow(c,CGSizeMake(0,-10),24);
    CGContextSetGrayFillColor(c,1,1);
    CGContextAddPath(c,tile); CGContextFillPath(c);
    CGContextRestoreGState(c);
    CGContextAddPath(c,tile); CGContextClip(c); CGPathRelease(tile);
    const CGFloat stops[]={1,1,1,1, .948,.952,.96,1};
    CGGradientRef paper=CGGradientCreateWithColorComponents(cs,stops,NULL,2);
    CGContextDrawLinearGradient(c,paper,CGPointMake(512,810),CGPointMake(512,100),kCGGradientDrawsBeforeStartLocation);
    CGGradientRelease(paper);
    CGContextTranslateCTM(c,512,512);
    CGContextSetRGBStrokeColor(c,.135,.15,.18,1);
    CGContextSetLineCap(c,kCGLineCapRound);
    CGContextSetLineWidth(c,n<=32 ? 76 : 62);
    for (int i=0;i<2;i++) {
        CGContextMoveToPoint(c,-212,34);
        CGContextAddLineToPoint(c,-212,111);
        CGContextAddCurveToPoint(c,-212,183,-183,212,-111,212);
        CGContextAddLineToPoint(c,-34,212);
        CGContextStrokePath(c);
        CGContextScaleCTM(c,-1,-1);
    }
    CGContextSetRGBFillColor(c,.135,.15,.18,1);
    CGContextFillEllipseInRect(c,CGRectMake(-76,-76,152,152));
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
clang -std=c17 -O2 -Wall -Wextra -Werror "$work/icon.c" -framework CoreGraphics -framework CoreFoundation -framework ImageIO -o "$work/icon"
for size in 16 32 128 256 512; do
    "$work/icon" "$size" "$setdir/icon_${size}x${size}.png"
    "$work/icon" "$((size*2))" "$setdir/icon_${size}x${size}@2x.png"
done
iconutil -c icns "$setdir" -o "$out"
if [[ -n ${2:-} ]]; then cp "$setdir/icon_256x256.png" "$2"; fi
