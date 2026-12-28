#pragma once
#include <CoreGraphics/CoreGraphics.h>

// Top-down splash. The two longer streaks extend into the open corners.
static inline void bloodsnap_splash_path(CGContextRef c, bool small) {
    CGContextMoveToPoint(c, -115, 55);
    if (small) {
        // Keep the gaps between the arms open at menu bar and tray sizes.
        CGContextAddCurveToPoint(c, -215, 172, -128, 193, -76, 146);
        CGContextAddCurveToPoint(c, -12, 87, 5, 115, 47, 193);
        CGContextAddCurveToPoint(c, 83, 249, 121, 220, 105, 171);
        CGContextAddCurveToPoint(c, 84, 103, 135, 102, 199, 139);
        CGContextAddCurveToPoint(c, 269, 178, 287, 106, 220, 77);
        CGContextAddCurveToPoint(c, 121, 36, 121, 11, 151, -55);
        CGContextAddCurveToPoint(c, 188, -130, 144, -157, 92, -127);
        CGContextAddCurveToPoint(c, 29, -92, -4, -119, -36, -181);
        CGContextAddCurveToPoint(c, -75, -250, -126, -224, -102, -158);
        CGContextAddCurveToPoint(c, -76, -89, -142, -102, -201, -137);
        CGContextAddCurveToPoint(c, -264, -172, -290, -104, -226, -77);
        CGContextAddCurveToPoint(c, -168, -52, -73, -9, -115, 55);
    } else {
        CGContextAddCurveToPoint(c, -131, 84, -183, 123, -154, 147);
        CGContextAddCurveToPoint(c, -124, 171, -108, 107, -67, 107);
        CGContextAddCurveToPoint(c, -16, 107, -61, 169, -26, 172);
        CGContextAddCurveToPoint(c, 1, 174, -17, 105, 20, 114);
        CGContextAddCurveToPoint(c, 59, 124, 78, 243, 115, 215);
        CGContextAddCurveToPoint(c, 149, 190, 75, 137, 92, 110);
        CGContextAddCurveToPoint(c, 113, 77, 188, 154, 215, 155);
        CGContextAddCurveToPoint(c, 250, 156, 251, 118, 215, 109);
        CGContextAddCurveToPoint(c, 135, 89, 101, 50, 139, 40);
        CGContextAddCurveToPoint(c, 164, 33, 187, 51, 193, 30);
        CGContextAddCurveToPoint(c, 201, 2, 122, 20, 122, -17);
        CGContextAddCurveToPoint(c, 122, -53, 186, -76, 160, -100);
        CGContextAddCurveToPoint(c, 137, -122, 113, -70, 84, -85);
        CGContextAddCurveToPoint(c, 52, -102, 112, -165, 72, -172);
        CGContextAddCurveToPoint(c, 37, -178, 49, -118, 3, -118);
        CGContextAddCurveToPoint(c, -60, -118, -52, -243, -95, -226);
        CGContextAddCurveToPoint(c, -126, -214, -72, -151, -92, -121);
        CGContextAddCurveToPoint(c, -115, -87, -171, -158, -190, -132);
        CGContextAddCurveToPoint(c, -213, -100, -126, -96, -136, -65);
        CGContextAddCurveToPoint(c, -144, -40, -242, -79, -247, -42);
        CGContextAddCurveToPoint(c, -253, 1, -72, -39, -115, 55);
        CGContextAddEllipseInRect(c, CGRectMake(117, 244, 33, 33));
        CGContextAddEllipseInRect(c, CGRectMake(253, 154, 45, 45));
        CGContextAddEllipseInRect(c, CGRectMake(-261, -191, 45, 45));
        CGContextAddEllipseInRect(c, CGRectMake(-152, -262, 27, 27));
    }
    CGContextClosePath(c);
}

// Shared by the app icon and the monochrome menu bar template. The origin is
// the center of the mark, with positive y pointing up.
static inline void bloodsnap_draw_capture_mark(CGContextRef c, bool monochrome, bool small) {
    CGContextSaveGState(c);
    if (monochrome) CGContextSetGrayStrokeColor(c, 0, 1);
    else CGContextSetRGBStrokeColor(c, .105, .115, .155, 1);
    CGContextSetLineCap(c, kCGLineCapRound);
    CGContextSetLineWidth(c, small ? 78 : 66);
    for (int i = 0; i < 2; ++i) {
        CGContextMoveToPoint(c, -250, 60);
        CGContextAddLineToPoint(c, -250, 146);
        CGContextAddCurveToPoint(c, -250, 215, -215, 250, -146, 250);
        CGContextAddLineToPoint(c, -60, 250);
        CGContextStrokePath(c);
        CGContextScaleCTM(c, -1, -1);
    }

    bloodsnap_splash_path(c, small);
    if (monochrome) {
        CGContextSetGrayFillColor(c, 0, 1);
        CGContextFillPath(c);
    } else {
        CGContextClip(c);
        const CGFloat colors[] = {1, .32, .22, 1,  .98, .035, .17, 1,  .62, .005, .12, 1};
        CGColorSpaceRef rgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGGradientRef ruby = CGGradientCreateWithColorComponents(rgb, colors, NULL, 3);
        CGContextDrawLinearGradient(c, ruby, CGPointMake(-115, 135), CGPointMake(85, -168),
            kCGGradientDrawsBeforeStartLocation | kCGGradientDrawsAfterEndLocation);
        CGGradientRelease(ruby);
        CGColorSpaceRelease(rgb);
    }
    CGContextRestoreGState(c);
}
