#!/bin/bash
set -euo pipefail

# Pure-C / CoreGraphics procedural AppIcon.icns generator for MySs (zero Swift).
# Produces a compact macOS squircle icon with viewfinder brackets and shutter lens.

OUT_ICNS="${1:?Usage: generate-icon.sh <output/AppIcon.icns>}"
WORK_DIR="$(mktemp -d "${TMPDIR:-/tmp}/myss-icon.XXXXXX")"
trap 'rm -rf "$WORK_DIR"' EXIT

ICONSET="$WORK_DIR/AppIcon.iconset"
mkdir -p "$ICONSET"

cat > "$WORK_DIR/gen_icon.c" <<'EOF'
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#include <CoreServices/CoreServices.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static void add_rounded_rect(CGContextRef ctx, CGRect r, CGFloat radius) {
    CGFloat minx = CGRectGetMinX(r), midx = CGRectGetMidX(r), maxx = CGRectGetMaxX(r);
    CGFloat miny = CGRectGetMinY(r), midy = CGRectGetMidY(r), maxy = CGRectGetMaxY(r);
    CGContextMoveToPoint(ctx, minx, midy);
    CGContextAddArcToPoint(ctx, minx, miny, midx, miny, radius);
    CGContextAddArcToPoint(ctx, maxx, miny, maxx, midy, radius);
    CGContextAddArcToPoint(ctx, maxx, maxy, midx, maxy, radius);
    CGContextAddArcToPoint(ctx, minx, maxy, minx, midy, radius);
    CGContextClosePath(ctx);
}

static int render_icon(int px, const char *path) {
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = CGBitmapContextCreate(
        NULL, (size_t)px, (size_t)px, 8, (size_t)px * 4u, cs,
        (CGBitmapInfo)(kCGBitmapByteOrder32Big | kCGImageAlphaPremultipliedLast)
    );
    if (!ctx) {
        CGColorSpaceRelease(cs);
        return 1;
    }

    CGFloat s = (CGFloat)px;
    CGFloat inset = s * 0.08;
    CGRect tile = CGRectMake(inset, inset, s - inset * 2.0, s - inset * 2.0);
    CGFloat radius = tile.size.width * 0.225;

    /* Clipped squircle background with deep slate-indigo gradient */
    CGContextSaveGState(ctx);
    add_rounded_rect(ctx, tile, radius);
    CGContextClip(ctx);

    CGFloat comps[12] = {
        0.07, 0.12, 0.24, 1.0,
        0.13, 0.30, 0.58, 1.0,
        0.18, 0.62, 0.86, 1.0
    };
    CGFloat locs[3] = { 0.0, 0.55, 1.0 };
    CGGradientRef grad = CGGradientCreateWithColorComponents(cs, comps, locs, 3);
    CGContextDrawLinearGradient(
        ctx, grad,
        CGPointMake(tile.origin.x, tile.origin.y),
        CGPointMake(CGRectGetMaxX(tile), CGRectGetMaxY(tile)),
        0
    );
    CGGradientRelease(grad);

    /* Subtle radial highlight in upper-right */
    CGFloat hlComps[8] = {
        0.65, 0.92, 1.0, 0.32,
        0.65, 0.92, 1.0, 0.0
    };
    CGFloat hlLocs[2] = { 0.0, 1.0 };
    CGGradientRef hl = CGGradientCreateWithColorComponents(cs, hlComps, hlLocs, 2);
    CGPoint hc = CGPointMake(s * 0.72, s * 0.74);
    CGContextDrawRadialGradient(ctx, hl, hc, 0.0, hc, s * 0.42, 0);
    CGGradientRelease(hl);
    CGContextRestoreGState(ctx);

    /* Crisp glass rim */
    add_rounded_rect(ctx, CGRectInset(tile, s * 0.008, s * 0.008), radius * 0.97);
    CGContextSetRGBStrokeColor(ctx, 1.0, 1.0, 1.0, 0.28);
    CGContextSetLineWidth(ctx, fmax(1.0, s * 0.016));
    CGContextStrokePath(ctx);

    /* Precision screenshot viewfinder corner brackets */
    CGFloat m = s * 0.255;
    CGFloat arm = s * 0.145;
    CGFloat bw = fmax(1.5, s * 0.052);
    CGContextSetRGBStrokeColor(ctx, 1.0, 1.0, 1.0, 0.96);
    CGContextSetLineWidth(ctx, bw);
    CGContextSetLineCap(ctx, kCGLineCapRound);
    CGContextSetLineJoin(ctx, kCGLineJoinRound);

    /* Bottom-left */
    CGContextMoveToPoint(ctx, m, m + arm);
    CGContextAddLineToPoint(ctx, m, m);
    CGContextAddLineToPoint(ctx, m + arm, m);
    /* Bottom-right */
    CGContextMoveToPoint(ctx, s - m - arm, m);
    CGContextAddLineToPoint(ctx, s - m, m);
    CGContextAddLineToPoint(ctx, s - m, m + arm);
    /* Top-right */
    CGContextMoveToPoint(ctx, s - m, s - m - arm);
    CGContextAddLineToPoint(ctx, s - m, s - m);
    CGContextAddLineToPoint(ctx, s - m - arm, s - m);
    /* Top-left */
    CGContextMoveToPoint(ctx, m + arm, s - m);
    CGContextAddLineToPoint(ctx, m, s - m);
    CGContextAddLineToPoint(ctx, m, s - m - arm);
    CGContextStrokePath(ctx);

    /* Center focus reticle circle */
    CGFloat r = s * 0.125;
    CGRect lens = CGRectMake(s * 0.5 - r, s * 0.5 - r, r * 2.0, r * 2.0);
    CGContextSetRGBFillColor(ctx, 0.24, 0.88, 0.98, 0.24);
    CGContextFillEllipseInRect(ctx, lens);
    CGContextSetRGBStrokeColor(ctx, 0.55, 0.95, 1.0, 0.96);
    CGContextSetLineWidth(ctx, fmax(1.2, s * 0.036));
    CGContextStrokeEllipseInRect(ctx, lens);

    /* Inner precision dot */
    CGFloat dr = s * 0.042;
    CGRect dot = CGRectMake(s * 0.5 - dr, s * 0.5 - dr, dr * 2.0, dr * 2.0);
    CGContextSetRGBFillColor(ctx, 1.0, 1.0, 1.0, 0.98);
    CGContextFillEllipseInRect(ctx, dot);

    CGImageRef img = CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    CGColorSpaceRelease(cs);
    if (!img) return 2;

    CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, (CFIndex)strlen(path), false);
    CGImageDestinationRef dst = CGImageDestinationCreateWithURL(url, CFSTR("public.png"), 1, NULL);
    CFRelease(url);
    if (!dst) {
        CGImageRelease(img);
        return 3;
    }
    CGImageDestinationAddImage(dst, img, NULL);
    bool ok = CGImageDestinationFinalize(dst);
    CFRelease(dst);
    CGImageRelease(img);
    return ok ? 0 : 4;
}

int main(int argc, char **argv) {
    if (argc != 3) return 1;
    int px = atoi(argv[1]);
    if (px <= 0) return 1;
    return render_icon(px, argv[2]);
}
EOF

clang -std=c17 -O2 -Wall -Wextra -Werror \
    "$WORK_DIR/gen_icon.c" \
    -framework CoreGraphics -framework ImageIO -framework CoreFoundation \
    -o "$WORK_DIR/gen_icon"

"$WORK_DIR/gen_icon" 16  "$ICONSET/icon_16x16.png"
"$WORK_DIR/gen_icon" 32  "$ICONSET/icon_16x16@2x.png"
"$WORK_DIR/gen_icon" 32  "$ICONSET/icon_32x32.png"
"$WORK_DIR/gen_icon" 64  "$ICONSET/icon_32x32@2x.png"
"$WORK_DIR/gen_icon" 128 "$ICONSET/icon_128x128.png"
"$WORK_DIR/gen_icon" 256 "$ICONSET/icon_128x128@2x.png"
"$WORK_DIR/gen_icon" 256 "$ICONSET/icon_256x256.png"
"$WORK_DIR/gen_icon" 512 "$ICONSET/icon_256x256@2x.png"

mkdir -p "$(dirname "$OUT_ICNS")"
iconutil -c icns "$ICONSET" -o "$OUT_ICNS"
echo "    Generated $OUT_ICNS ($(stat -f '%z' "$OUT_ICNS") bytes)"
