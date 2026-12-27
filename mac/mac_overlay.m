/* macOS Fullscreen GPU Layer-Backed Screenshot Overlay & Single-CGImage Pin Window
 * for MySs (ARC only).
 *
 * Overlay (120/144 FPS zero-lag GPU architecture):
 * - Opaque borderless fullscreen NSPanel at CGShieldingWindowLevel with colorSpace
 *   matched to the backdrop CGImageRef (zero per-commit ColorSync conversion) and
 *   latency-critical NSProcessInfo activity token.
 * - Zero full-screen -drawRect: — MyssOverlayView is a pure CALayer container:
 *     * _backdropLayer: opaque CALayer bound directly to CGImageRef once on open
 *       (no full-screen RGBA copy retained in RAM)
 *     * 4 solid GPU dim veil CALayers framing selection or hovered auto-snap in O(1)
 *     * _annotationsView: lazy transparent NSView invalidated only via
 *       setNeedsDisplayInRect: on annotation edits (never on mouseMoved:)
 *     * _snapBorderLayer / _selectionBorderLayer (CAShapeLayer) + 8 handle CALayers
 *     * _dimHudView: lightweight pill moved via frame only, text updated on size change
 *     * _magnifierView: 124x162pt GPU loupe (11x11 CGImageCreateWithImageInRect +
 *       pre-baked grid CAShapeLayer + crosshair + 2 CATextLayers + O(1) 1x1 pixel sampler)
 *     * _toolbarView: MSnip-aligned Carbon Dark Porcelain bottom toolbar with crisp
 *       SF Symbols, blue Copy CTA ("复制"/"複製"/"Copy"), and floating dark translucent
 *       hover tooltip pill (zh-Hans / zh-Hant / en).
 * - Crops only _selectionRect via CGImageCreateWithImageInRect on confirm, preserves
 *   real Display P3 / sRGB color_space tag, and immediately releases all media + calls
 *   myss_mac_reclaim_memory().
 *
 * Pin (single-CGImageRef, 50% lower RAM):
 * - Always-on-top non-activating NSPanel retaining ONLY a single CGImageRef on
 *   MyssPinView (no duplicate rgbaData). Right-click Copy/Save/OCR extracts RGBA on
 *   demand and frees the temporary buffer immediately.
 */
#include "bridge.h"

#import <Accelerate/Accelerate.h>
#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreText/CoreText.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <QuartzCore/QuartzCore.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <math.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>

#if !__has_feature(objc_arc)
#error "mac_overlay.m must be compiled with -fobjc-arc"
#endif

/* ---- Exported C Entrypoints (declared here to avoid touching shared headers) ---- */

extern void myss_mac_reclaim_memory(void);

int32_t myss_mac_overlay_begin_cgimage(
    void *cgimage_ptr,
    double scale,
    int32_t color_space,
    const double *snap_rects_f64,
    uint64_t snap_f64_len,
    const uint8_t *lang_tag,
    uint64_t lang_len
);

int32_t myss_mac_overlay_debug_render_toolbar(
    const uint8_t *out_png_path,
    uint64_t path_len,
    const uint8_t *lang_tag,
    uint64_t lang_len
);

/* ---- Language & ColorSpace Helpers ---- */

typedef NS_ENUM(NSInteger, MyssOverlayLang) {
    MyssLangZhHans = 0,
    MyssLangZhHant = 1,
    MyssLangEn     = 2,
};

static NSString *myss_overlay_copy_utf8(const uint8_t *bytes, uint64_t len) {
    if (bytes == NULL || len == 0u || len > MYSS_MAC_MAX_TEXT_BYTES) return @"";
    NSString *s = [[NSString alloc] initWithBytes:bytes length:(NSUInteger)len encoding:NSUTF8StringEncoding];
    return s ?: @"";
}

static MyssOverlayLang myss_overlay_parse_lang(const uint8_t *lang_tag, uint64_t lang_len) {
    NSString *tag = [myss_overlay_copy_utf8(lang_tag, lang_len) lowercaseString];
    if (tag.length == 0) return MyssLangZhHans;
    if ([tag containsString:@"hant"] ||
        [tag containsString:@"-tw"] || [tag containsString:@"_tw"] ||
        [tag containsString:@"-hk"] || [tag containsString:@"_hk"] ||
        [tag containsString:@"-mo"] || [tag containsString:@"_mo"]) {
        return MyssLangZhHant;
    }
    if ([tag hasPrefix:@"en"]) {
        return MyssLangEn;
    }
    return MyssLangZhHans;
}

static int32_t myss_overlay_detect_colorspace_tag(CGColorSpaceRef cs) {
    if (cs == NULL) return MYSS_CS_SRGB;
    CFStringRef name = CGColorSpaceGetName(cs);
    if (name != NULL) {
        if (CFEqual(name, kCGColorSpaceDisplayP3)) return MYSS_CS_DISPLAY_P3;
        if (CFEqual(name, kCGColorSpaceSRGB)) return MYSS_CS_SRGB;
        NSString *ns = (__bridge NSString *)name;
        if ([ns rangeOfString:@"Display P3" options:NSCaseInsensitiveSearch].location != NSNotFound ||
            [ns rangeOfString:@"DisplayP3" options:NSCaseInsensitiveSearch].location != NSNotFound) {
            return MYSS_CS_DISPLAY_P3;
        }
        if ([ns rangeOfString:@"sRGB" options:NSCaseInsensitiveSearch].location != NSNotFound) {
            return MYSS_CS_SRGB;
        }
    }
    CGColorSpaceRef p3 = CGColorSpaceCreateWithName(kCGColorSpaceDisplayP3);
    if (p3 != NULL) {
        BOOL eq = CFEqual(cs, p3);
        CFRelease(p3);
        if (eq) return MYSS_CS_DISPLAY_P3;
    }
    return MYSS_CS_SRGB;
}

static CGColorRef myss_srgb_cgcolor(CGFloat r, CGFloat g, CGFloat b, CGFloat a) {
    /* Use DeviceRGB for UI chrome so CoreGraphics avoids caching 272 KB ColorSync LUTs per display ICC. */
    return [NSColor colorWithDeviceRed:r green:g blue:b alpha:a].CGColor;
}

static CGColorRef myss_hex_cgcolor(uint32_t rgbHex, CGFloat a) {
    CGFloat r = (CGFloat)((rgbHex >> 16) & 0xFFu) / 255.0;
    CGFloat g = (CGFloat)((rgbHex >> 8) & 0xFFu) / 255.0;
    CGFloat b = (CGFloat)(rgbHex & 0xFFu) / 255.0;
    return myss_srgb_cgcolor(r, g, b, a);
}

static NSColor *myss_hex_nscolor(uint32_t rgbHex, CGFloat a) {
    CGFloat r = (CGFloat)((rgbHex >> 16) & 0xFFu) / 255.0;
    CGFloat g = (CGFloat)((rgbHex >> 8) & 0xFFu) / 255.0;
    CGFloat b = (CGFloat)(rgbHex & 0xFFu) / 255.0;
    return [NSColor colorWithDeviceRed:r green:g blue:b alpha:a];
}

static void myss_draw_crisp_text(
    CGContextRef ctx,
    NSAttributedString *attr,
    CGFloat x,
    CGFloat y,
    CGFloat scale
) {
    if (ctx == NULL || attr == nil || attr.length == 0) return;
    CGFloat s = (scale >= 1.0) ? scale : 1.0;
    CGFloat sx = floor(x * s) / s;
    CGFloat sy = floor(y * s) / s;
    CGContextSaveGState(ctx);
    CGContextSetShouldAntialias(ctx, true);
    CGContextSetAllowsFontSmoothing(ctx, true);
    CGContextSetShouldSmoothFonts(ctx, true);
    CGContextSetAllowsFontSubpixelPositioning(ctx, s >= 2.0);
    CGContextSetShouldSubpixelPositionFonts(ctx, s >= 2.0);
    CGContextSetAllowsFontSubpixelQuantization(ctx, true);
    CGContextSetShouldSubpixelQuantizeFonts(ctx, true);
    [attr drawAtPoint:NSMakePoint(sx, sy)];
    CGContextRestoreGState(ctx);
}

/* ---- Local mmap-Backed RGBA <-> CGImage Helpers (zero xzone Malloc Large retention) ---- */

#define MYSS_OV_MMAP_THRESHOLD ((size_t)262144u)

typedef struct {
    uint8_t *ptr;
    size_t len;
    bool is_mmap;
} myss_ov_buf_t;

static bool myss_ov_buf_alloc(size_t n, myss_ov_buf_t *out) {
    out->ptr = NULL;
    out->len = 0;
    out->is_mmap = false;
    if (n == 0) return false;
    if (n >= MYSS_OV_MMAP_THRESHOLD) {
        void *p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (p != MAP_FAILED) {
            out->ptr = (uint8_t *)p;
            out->len = n;
            out->is_mmap = true;
            return true;
        }
    }
    uint8_t *m = (uint8_t *)malloc(n);
    if (m == NULL) return false;
    out->ptr = m;
    out->len = n;
    out->is_mmap = false;
    return true;
}

static void myss_ov_buf_free(myss_ov_buf_t *b) {
    if (b == NULL || b->ptr == NULL) return;
    if (b->is_mmap) {
        (void)munmap(b->ptr, b->len);
    } else {
        free(b->ptr);
    }
    b->ptr = NULL;
    b->len = 0;
    b->is_mmap = false;
}

static void myss_ov_munmap_release(void *info, const void *data, size_t size) {
    (void)info;
    if (data != NULL && size > 0) {
        (void)munmap((void *)(uintptr_t)data, size);
    }
}

static void myss_ov_free_release(void *info, const void *data, size_t size) {
    (void)info;
    (void)size;
    free((void *)(uintptr_t)data);
}

static CGImageRef myss_overlay_cgimage_from_rgba_cs(
    const uint8_t *rgba,
    uint32_t w,
    uint32_t h,
    bool opaque_backdrop,
    CGColorSpaceRef colorSpace
) {
    if (rgba == NULL || w == 0u || h == 0u) return NULL;
    size_t bpr = (size_t)w * 4u;
    size_t total = bpr * (size_t)h;
    myss_ov_buf_t copy = {0};
    if (!myss_ov_buf_alloc(total, &copy)) return NULL;
    memcpy(copy.ptr, rgba, total);
    CGDataProviderRef prov = CGDataProviderCreateWithData(
        NULL,
        copy.ptr,
        total,
        copy.is_mmap ? myss_ov_munmap_release : myss_ov_free_release
    );
    if (prov == NULL) {
        myss_ov_buf_free(&copy);
        return NULL;
    }
    CGColorSpaceRef cs = NULL;
    if (colorSpace != NULL && CGColorSpaceGetModel(colorSpace) == kCGColorSpaceModelRGB) {
        cs = CGColorSpaceRetain(colorSpace);
    } else {
        cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        if (cs == NULL) cs = CGColorSpaceCreateDeviceRGB();
    }
    CGBitmapInfo bi = opaque_backdrop
        ? ((CGBitmapInfo)kCGImageAlphaNoneSkipLast | kCGBitmapByteOrder32Big)
        : ((CGBitmapInfo)kCGImageAlphaLast | kCGBitmapByteOrder32Big);
    CGImageRef img = CGImageCreate(w, h, 8, 32, bpr, cs, bi, prov, NULL, false, kCGRenderingIntentDefault);
    CGDataProviderRelease(prov);
    CGColorSpaceRelease(cs);
    return img;
}

static CGImageRef myss_overlay_cgimage_from_rgba(
    const uint8_t *rgba,
    uint32_t w,
    uint32_t h,
    bool opaque_backdrop
) {
    return myss_overlay_cgimage_from_rgba_cs(rgba, w, h, opaque_backdrop, NULL);
}

static bool myss_overlay_cgimage_to_straight_rgba(
    CGImageRef img,
    myss_ov_buf_t *out_buf
) {
    if (img == NULL || out_buf == NULL) return false;
    out_buf->ptr = NULL;
    out_buf->len = 0;
    out_buf->is_mmap = false;

    size_t w = CGImageGetWidth(img);
    size_t h = CGImageGetHeight(img);
    if (w == 0 || h == 0 || w > 32768u || h > 32768u) return false;
    uint64_t total64 = (uint64_t)w * (uint64_t)h * 4u;
    if (total64 > MYSS_MAC_MAX_BUF_BYTES || total64 > (uint64_t)SIZE_MAX) return false;
    size_t total = (size_t)total64;

    myss_ov_buf_t buf = {0};
    if (!myss_ov_buf_alloc(total, &buf)) return false;

    CGColorSpaceRef srcCS = CGImageGetColorSpace(img);
    CGColorSpaceRef drawCS = NULL;
    if (srcCS != NULL && CGColorSpaceGetModel(srcCS) == kCGColorSpaceModelRGB) {
        drawCS = CGColorSpaceRetain(srcCS);
    } else {
        drawCS = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        if (drawCS == NULL) drawCS = CGColorSpaceCreateDeviceRGB();
    }
    if (drawCS == NULL) {
        myss_ov_buf_free(&buf);
        return false;
    }

    CGBitmapInfo bi = (CGBitmapInfo)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big;
    CGContextRef ctx = CGBitmapContextCreate(buf.ptr, w, h, 8, w * 4u, drawCS, bi);
    CGColorSpaceRelease(drawCS);
    if (ctx == NULL) {
        myss_ov_buf_free(&buf);
        return false;
    }
    CGContextSetBlendMode(ctx, kCGBlendModeCopy);
    CGContextDrawImage(ctx, CGRectMake(0.0, 0.0, (CGFloat)w, (CGFloat)h), img);
    CGContextRelease(ctx);

    CGImageAlphaInfo srcAlpha = (CGImageAlphaInfo)(CGImageGetBitmapInfo(img) & kCGBitmapAlphaInfoMask);
    bool knownOpaque = (srcAlpha == kCGImageAlphaNone ||
                        srcAlpha == kCGImageAlphaNoneSkipLast ||
                        srcAlpha == kCGImageAlphaNoneSkipFirst);
    if (!knownOpaque) {
        size_t pxCount = w * h;
        uint8_t *p = buf.ptr;
        for (size_t i = 0; i < pxCount; i++) {
            size_t o = i * 4u;
            uint32_t a = p[o + 3u];
            if (a == 255u || a == 0u) continue;
            uint32_t r = ((uint32_t)p[o] * 255u + (a / 2u)) / a;
            uint32_t g = ((uint32_t)p[o + 1u] * 255u + (a / 2u)) / a;
            uint32_t b = ((uint32_t)p[o + 2u] * 255u + (a / 2u)) / a;
            p[o] = (uint8_t)(r > 255u ? 255u : r);
            p[o + 1u] = (uint8_t)(g > 255u ? 255u : g);
            p[o + 2u] = (uint8_t)(b > 255u ? 255u : b);
        }
    }

    *out_buf = buf;
    return true;
}

/* Cached vector SF Symbol NSImage lookup (zero repeated CoreSVG / CGBitmapContext churn). */
static NSImage *myss_cached_sf_symbol(
    NSString *symbolName,
    CGFloat pointSize,
    NSFontWeight weight,
    NSColor *tintColor
) {
    if (symbolName.length == 0) return nil;
    static NSMutableDictionary<NSString *, NSImage *> *sCache = nil;
    if (sCache == nil) {
        sCache = [NSMutableDictionary dictionaryWithCapacity:48];
    }
    CGFloat r = 1.0, g = 1.0, b = 1.0, a = 1.0;
    NSColor *dev = [tintColor colorUsingColorSpace:[NSColorSpace deviceRGBColorSpace]];
    if (dev != nil) {
        [dev getRed:&r green:&g blue:&b alpha:&a];
    }
    NSString *key = [NSString stringWithFormat:@"%@|%.1f|%.2f|%02X%02X%02X%02X",
                     symbolName, (double)pointSize, (double)weight,
                     (unsigned)llround(r * 255.0), (unsigned)llround(g * 255.0),
                     (unsigned)llround(b * 255.0), (unsigned)llround(a * 255.0)];
    NSImage *cached = sCache[key];
    if (cached != nil) return cached;

    NSImage *base = [NSImage imageWithSystemSymbolName:symbolName accessibilityDescription:nil];
    if (base == nil) return nil;
    NSImageSymbolConfiguration *sizeCfg = [NSImageSymbolConfiguration configurationWithPointSize:pointSize weight:weight];
    NSImageSymbolConfiguration *colCfg = [NSImageSymbolConfiguration configurationWithHierarchicalColor:(tintColor ?: [NSColor whiteColor])];
    NSImageSymbolConfiguration *combined = [sizeCfg configurationByApplyingConfiguration:colCfg];
    NSImage *configured = [base imageWithSymbolConfiguration:combined] ?: base;
    if (sCache.count > 96) {
        [sCache removeAllObjects];
    }
    sCache[key] = configured;
    return configured;
}

static NSAttributedString *myss_make_attr_str(NSString *text, NSFont *font, NSColor *color) {
    return [[NSAttributedString alloc] initWithString:(text ?: @"")
                                           attributes:@{
                                               NSFontAttributeName: font,
                                               NSForegroundColorAttributeName: color,
                                           }];
}

static NSDictionary<NSString *, id<CAAction>> *myss_no_actions_dict(void) {
    static NSDictionary<NSString *, id<CAAction>> *sDict = nil;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        id nullAct = [NSNull null];
        sDict = @{
            @"bounds": nullAct,
            @"position": nullAct,
            @"frame": nullAct,
            @"contents": nullAct,
            @"hidden": nullAct,
            @"opacity": nullAct,
            @"backgroundColor": nullAct,
            @"borderColor": nullAct,
            @"borderWidth": nullAct,
            @"path": nullAct,
            @"colors": nullAct,
            @"shadowPath": nullAct,
            @"string": nullAct,
        };
    });
    return sDict;
}

/* ---- Overlay Types & Action IDs ---- */

typedef NS_ENUM(NSInteger, MyssOverlayTool) {
    MyssOverlayToolSelect  = 0,
    MyssOverlayToolRect    = 1,
    MyssOverlayToolEllipse = 2,
    MyssOverlayToolArrow   = 3,
    MyssOverlayToolLine    = 4,
    MyssOverlayToolPen     = 5,
    MyssOverlayToolMosaic  = 6,
    MyssOverlayToolBlur    = 7,
    MyssOverlayToolCounter = 8,
};

typedef NS_ENUM(NSInteger, MyssOverlayHandle) {
    MyssHandleNone        = 0,
    MyssHandleBody        = 1,
    MyssHandleTopLeft     = 2,
    MyssHandleTop         = 3,
    MyssHandleTopRight    = 4,
    MyssHandleRight       = 5,
    MyssHandleBottomRight = 6,
    MyssHandleBottom      = 7,
    MyssHandleBottomLeft  = 8,
    MyssHandleLeft        = 9,
};

enum {
    MYSS_BAR_NONE         = 0,
    MYSS_BAR_TOOL_RECT    = 1,
    MYSS_BAR_TOOL_ELLIPSE = 2,
    MYSS_BAR_TOOL_ARROW   = 3,
    MYSS_BAR_TOOL_LINE    = 4,
    MYSS_BAR_TOOL_PEN     = 5,
    MYSS_BAR_TOOL_MOSAIC  = 6,
    MYSS_BAR_TOOL_BLUR    = 7,
    MYSS_BAR_TOOL_COUNTER = 8,
    MYSS_BAR_UNDO         = 100,
    MYSS_BAR_PIN          = 101,
    MYSS_BAR_OCR          = 102,
    MYSS_BAR_SAVE         = 103,
    MYSS_BAR_COPY         = 104,
    MYSS_BAR_CANCEL       = 105,
};

static NSRect myss_norm_rect(NSPoint a, NSPoint b) {
    CGFloat x = (a.x < b.x) ? a.x : b.x;
    CGFloat y = (a.y < b.y) ? a.y : b.y;
    return NSMakeRect(x, y, fabs(b.x - a.x), fabs(b.y - a.y));
}

/* ---- Overlay Annotation Entry ---- */

@interface MyssOverlayAnnotation : NSObject
@property (nonatomic, assign) MyssOverlayTool tool;
@property (nonatomic, assign) NSPoint startPt;
@property (nonatomic, assign) NSPoint endPt;
@property (nonatomic, strong) NSMutableArray<NSValue *> *points;
@property (nonatomic, assign) NSInteger counterIndex;
@property (nonatomic, assign) CGFloat strokeWidth;
@property (nonatomic, assign) CGFloat r;
@property (nonatomic, assign) CGFloat g;
@property (nonatomic, assign) CGFloat b;
@property (nonatomic, assign) CGFloat a;
- (NSRect)boundingRect;
@end

@implementation MyssOverlayAnnotation
- (instancetype)init {
    self = [super init];
    if (self != nil) {
        _points = [NSMutableArray array];
        _strokeWidth = 2.5;
        _r = 0.94;
        _g = 0.27;
        _b = 0.27;
        _a = 1.0;
    }
    return self;
}

- (NSRect)boundingRect {
    if (_tool == MyssOverlayToolCounter) {
        return NSMakeRect(_startPt.x - 16.0, _startPt.y - 16.0, 32.0, 32.0);
    }
    if (_tool == MyssOverlayToolPen && _points.count > 0) {
        NSPoint p0 = _points[0].pointValue;
        CGFloat minX = p0.x, minY = p0.y, maxX = p0.x, maxY = p0.y;
        for (NSUInteger i = 1; i < _points.count; i++) {
            NSPoint pi = _points[i].pointValue;
            if (pi.x < minX) minX = pi.x;
            if (pi.y < minY) minY = pi.y;
            if (pi.x > maxX) maxX = pi.x;
            if (pi.y > maxY) maxY = pi.y;
        }
        CGFloat pad = _strokeWidth + 4.0;
        return NSMakeRect(minX - pad, minY - pad, (maxX - minX) + pad * 2.0, (maxY - minY) + pad * 2.0);
    }
    NSRect r = myss_norm_rect(_startPt, _endPt);
    CGFloat pad = (_tool == MyssOverlayToolArrow) ? fmax(18.0, _strokeWidth * 6.0) : (_strokeWidth + 4.0);
    return NSInsetRect(r, -pad, -pad);
}
@end

/* ---- Dedicated Lazy Annotations Subview (never invalidated on mouseMoved:) ---- */

@interface MyssOverlayAnnotationsView : NSView
@property (nonatomic, weak) NSArray<MyssOverlayAnnotation *> *annotationsRef;
@property (nonatomic, weak) MyssOverlayAnnotation *draftAnnotationRef;
@end

@implementation MyssOverlayAnnotationsView

- (instancetype)initWithFrame:(NSRect)frame {
    self = [super initWithFrame:frame];
    if (self != nil) {
        self.wantsLayer = YES;
        self.layer.opaque = NO;
        self.layer.backgroundColor = nil;
        self.layer.actions = myss_no_actions_dict();
        self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawOnSetNeedsDisplay;
    }
    return self;
}

- (BOOL)isFlipped { return YES; }
- (NSView *)hitTest:(__unused NSPoint)point { return nil; }

- (void)drawAnnotation:(MyssOverlayAnnotation *)ann inContext:(CGContextRef)ctx {
    CGContextSaveGState(ctx);
    CGContextSetRGBStrokeColor(ctx, ann.r, ann.g, ann.b, ann.a);
    CGContextSetRGBFillColor(ctx, ann.r, ann.g, ann.b, ann.a);
    CGContextSetLineWidth(ctx, ann.strokeWidth);
    CGContextSetLineCap(ctx, kCGLineCapRound);
    CGContextSetLineJoin(ctx, kCGLineJoinRound);

    NSRect r = myss_norm_rect(ann.startPt, ann.endPt);
    switch (ann.tool) {
        case MyssOverlayToolRect:
            CGContextStrokeRect(ctx, r);
            break;
        case MyssOverlayToolEllipse:
            CGContextStrokeEllipseInRect(ctx, r);
            break;
        case MyssOverlayToolLine:
            CGContextBeginPath(ctx);
            CGContextMoveToPoint(ctx, ann.startPt.x, ann.startPt.y);
            CGContextAddLineToPoint(ctx, ann.endPt.x, ann.endPt.y);
            CGContextStrokePath(ctx);
            break;
        case MyssOverlayToolArrow: {
            CGFloat dx = ann.endPt.x - ann.startPt.x;
            CGFloat dy = ann.endPt.y - ann.startPt.y;
            CGFloat dist = hypot(dx, dy);
            if (dist > 1.0) {
                CGFloat angle = atan2(dy, dx);
                CGFloat headLen = fmin(dist * 0.75, fmax(12.0, ann.strokeWidth * 4.5));
                CGFloat sx = ann.endPt.x - cos(angle) * (headLen * 0.72);
                CGFloat sy = ann.endPt.y - sin(angle) * (headLen * 0.72);
                CGContextBeginPath(ctx);
                CGContextMoveToPoint(ctx, ann.startPt.x, ann.startPt.y);
                CGContextAddLineToPoint(ctx, sx, sy);
                CGContextStrokePath(ctx);

                CGFloat spread = 0.48;
                CGContextBeginPath(ctx);
                CGContextMoveToPoint(ctx, ann.endPt.x, ann.endPt.y);
                CGContextAddLineToPoint(ctx, ann.endPt.x - cos(angle - spread) * headLen, ann.endPt.y - sin(angle - spread) * headLen);
                CGContextAddLineToPoint(ctx, ann.endPt.x - cos(angle + spread) * headLen, ann.endPt.y - sin(angle + spread) * headLen);
                CGContextClosePath(ctx);
                CGContextFillPath(ctx);
            }
            break;
        }
        case MyssOverlayToolPen:
            if (ann.points.count >= 2) {
                CGContextBeginPath(ctx);
                NSPoint p0 = ann.points[0].pointValue;
                CGContextMoveToPoint(ctx, p0.x, p0.y);
                for (NSUInteger i = 1; i < ann.points.count; i++) {
                    NSPoint pi = ann.points[i].pointValue;
                    CGContextAddLineToPoint(ctx, pi.x, pi.y);
                }
                CGContextStrokePath(ctx);
            }
            break;
        case MyssOverlayToolMosaic:
        case MyssOverlayToolBlur:
            /* Rendered in real time on GPU via _mosaicPreviewLayer / _blurPreviewLayer (0 CPU redraw). */
            break;
        case MyssOverlayToolCounter: {
            CGFloat rad = 12.0;
            NSRect c = NSMakeRect(ann.startPt.x - rad, ann.startPt.y - rad, rad * 2.0, rad * 2.0);
            CGContextFillEllipseInRect(ctx, c);
            CGContextSetRGBStrokeColor(ctx, 1.0, 1.0, 1.0, 1.0);
            CGContextSetLineWidth(ctx, 1.5);
            CGContextStrokeEllipseInRect(ctx, c);
            NSString *numStr = [NSString stringWithFormat:@"%ld", (long)ann.counterIndex];
            NSDictionary *attrs = @{
                NSFontAttributeName: [NSFont boldSystemFontOfSize:12.0],
                NSForegroundColorAttributeName: [NSColor whiteColor],
            };
            NSSize sz = [numStr sizeWithAttributes:attrs];
            [numStr drawAtPoint:NSMakePoint(ann.startPt.x - sz.width * 0.5, ann.startPt.y - sz.height * 0.5)
                 withAttributes:attrs];
            break;
        }
        case MyssOverlayToolSelect:
            break;
    }
    CGContextRestoreGState(ctx);
}

- (void)drawRect:(NSRect)dirtyRect {
    NSArray<MyssOverlayAnnotation *> *anns = self.annotationsRef;
    MyssOverlayAnnotation *draft = self.draftAnnotationRef;
    if (anns.count == 0 && draft == nil) return;

    CGContextRef ctx = [[NSGraphicsContext currentContext] CGContext];
    if (ctx == NULL) return;

    NSPoint org = self.frame.origin;
    NSRect dirtyInOverlay = NSOffsetRect(dirtyRect, org.x, org.y);
    CGContextSaveGState(ctx);
    CGContextTranslateCTM(ctx, -org.x, -org.y);
    for (MyssOverlayAnnotation *ann in anns) {
        if (NSIntersectsRect([ann boundingRect], dirtyInOverlay)) {
            [self drawAnnotation:ann inContext:ctx];
        }
    }
    if (draft != nil && NSIntersectsRect([draft boundingRect], dirtyInOverlay)) {
        [self drawAnnotation:draft inContext:ctx];
    }
    CGContextRestoreGState(ctx);
}

@end

/* ---- Dimensions HUD Pill (crisp integer-pixel native draw, zero CATextLayer blur) ---- */

@interface MyssOverlayDimHudView : NSView {
    NSFont *_font;
    NSAttributedString *_attrText;
    NSSize _textSize;
    CGFloat _scale;
    long _lastW;
    long _lastH;
}
- (instancetype)initWithScale:(CGFloat)scale;
- (void)updateWidthPx:(long)pw heightPx:(long)ph forSelection:(NSRect)selRect inBounds:(NSRect)bounds;
@end

@implementation MyssOverlayDimHudView

- (instancetype)initWithScale:(CGFloat)scale {
    self = [super initWithFrame:NSMakeRect(0, 0, 72, 22)];
    if (self != nil) {
        _scale = (scale >= 1.0) ? scale : 1.0;
        _lastW = -1;
        _lastH = -1;
        _font = [NSFont monospacedSystemFontOfSize:11.5 weight:NSFontWeightMedium];

        self.wantsLayer = YES;
        self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawOnSetNeedsDisplay;
        self.layer.actions = myss_no_actions_dict();
        self.layer.opaque = NO;
        self.layer.backgroundColor = nil;
        self.layer.contentsScale = _scale;
    }
    return self;
}

- (BOOL)isFlipped { return YES; }
- (NSView *)hitTest:(__unused NSPoint)point { return nil; }

- (void)drawRect:(__unused NSRect)dirtyRect {
    CGContextRef ctx = [[NSGraphicsContext currentContext] CGContext];
    if (ctx == NULL) return;
    NSRect b = self.bounds;
    NSBezierPath *bg = [NSBezierPath bezierPathWithRoundedRect:b xRadius:6.0 yRadius:6.0];
    [myss_hex_nscolor(0x14171Cu, 0.90) setFill];
    [bg fill];
    CGFloat inset = 0.5 / _scale;
    NSBezierPath *bd = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(b, inset, inset) xRadius:5.5 yRadius:5.5];
    bd.lineWidth = 1.0 / _scale;
    [myss_hex_nscolor(0xFFFFFFu, 0.16) setStroke];
    [bd stroke];

    if (_attrText != nil) {
        CGFloat tx = (b.size.width - _textSize.width) * 0.5;
        CGFloat ty = (b.size.height - _textSize.height) * 0.5;
        myss_draw_crisp_text(ctx, _attrText, tx, ty, _scale);
    }
}

- (void)updateWidthPx:(long)pw heightPx:(long)ph forSelection:(NSRect)selRect inBounds:(NSRect)bounds {
    CGFloat hudW = self.frame.size.width;
    CGFloat hudH = self.frame.size.height;
    BOOL textChanged = NO;
    if (pw != _lastW || ph != _lastH) {
        _lastW = pw;
        _lastH = ph;
        NSString *txt = [NSString stringWithFormat:@"%ld × %ld", pw, ph];
        _attrText = myss_make_attr_str(txt, _font, [NSColor whiteColor]);
        _textSize = [_attrText size];
        hudW = ceil(_textSize.width) + 14.0;
        hudH = ceil(_textSize.height) + 6.0;
        if (hudH < 22.0) hudH = 22.0;
        textChanged = YES;
    }
    CGFloat hx = NSMinX(selRect);
    CGFloat hy = NSMinY(selRect) - hudH - 6.0;
    if (hy < 6.0) hy = NSMinY(selRect) + 6.0;
    if (hx + hudW > bounds.size.width - 6.0) hx = bounds.size.width - hudW - 6.0;
    if (hx < 6.0) hx = 6.0;
    self.frame = NSMakeRect(floor(hx), floor(hy), hudW, hudH);
    if (textChanged) {
        [self setNeedsDisplay:YES];
    }
}

@end

/* ---- Crisp Integer-Pixel Magnifier Readout Subview ---- */

@interface MyssOverlayMagReadoutView : NSView {
    NSFont *_hexFont;
    NSFont *_rgbFont;
    NSAttributedString *_line1;
    NSAttributedString *_line2;
    CGFloat _scale;
}
- (instancetype)initWithFrame:(NSRect)frame scale:(CGFloat)scale;
- (void)setHexText:(NSString *)hex rgbText:(NSString *)rgb;
@end

@implementation MyssOverlayMagReadoutView

- (instancetype)initWithFrame:(NSRect)frame scale:(CGFloat)scale {
    self = [super initWithFrame:frame];
    if (self != nil) {
        _scale = (scale >= 1.0) ? scale : 1.0;
        _hexFont = [NSFont monospacedSystemFontOfSize:10.0 weight:NSFontWeightSemibold];
        _rgbFont = [NSFont monospacedSystemFontOfSize:9.5 weight:NSFontWeightRegular];
        self.wantsLayer = YES;
        self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawOnSetNeedsDisplay;
        self.layer.actions = myss_no_actions_dict();
        self.layer.opaque = NO;
        self.layer.backgroundColor = nil;
        self.layer.contentsScale = _scale;
    }
    return self;
}

- (BOOL)isFlipped { return YES; }
- (NSView *)hitTest:(__unused NSPoint)point { return nil; }

- (void)setHexText:(NSString *)hex rgbText:(NSString *)rgb {
    _line1 = myss_make_attr_str(hex, _hexFont, [NSColor whiteColor]);
    _line2 = myss_make_attr_str(rgb, _rgbFont, myss_hex_nscolor(0xFFFFFFu, 0.78));
    [self setNeedsDisplay:YES];
}

- (void)drawRect:(__unused NSRect)dirtyRect {
    CGContextRef ctx = [[NSGraphicsContext currentContext] CGContext];
    if (ctx == NULL) return;
    if (_line1 != nil) {
        myss_draw_crisp_text(ctx, _line1, 7.0, 4.0, _scale);
    }
    if (_line2 != nil) {
        myss_draw_crisp_text(ctx, _line2, 7.0, 21.0, _scale);
    }
}

@end

/* ---- GPU 11x11 Pixel Magnifier Loupe (124x162pt, async IOSurface warmup -> 0ms first-slide stall) ---- */

@interface MyssOverlayMagnifierView : NSView {
    CALayer *_zoomContainerLayer;
    CALayer *_zoomImageLayer;
    CAShapeLayer *_gridLayer;
    CALayer *_crosshairLayer;
    MyssOverlayMagReadoutView *_readoutView;
    CGFloat _scale;

    CGContextRef _sampleCtx;
    uint8_t _samplePixel[4];
    atomic_bool _sampleReady;
    int _lastPx;
    int _lastPy;
}
- (instancetype)initWithScale:(CGFloat)scale colorSpace:(CGColorSpaceRef)cs;
- (void)preheatSampleForBackdrop:(CGImageRef)backdrop;
- (void)updateWithBackdrop:(CGImageRef)backdrop
                     imgW:(uint32_t)imgW
                     imgH:(uint32_t)imgH
                  mousePt:(NSPoint)mousePt
                 inBounds:(NSRect)bounds;
- (void)releaseResources;
@end

@implementation MyssOverlayMagnifierView

- (instancetype)initWithScale:(CGFloat)scale colorSpace:(CGColorSpaceRef)cs {
    self = [super initWithFrame:NSMakeRect(0, 0, 124.0, 162.0)];
    if (self != nil) {
        _scale = (scale >= 1.0) ? scale : 1.0;
        _lastPx = -1;
        _lastPy = -1;
        atomic_init(&_sampleReady, false);

        self.wantsLayer = YES;
        self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawNever;
        self.layer.actions = myss_no_actions_dict();
        self.layer.cornerRadius = 10.0;
        self.layer.backgroundColor = myss_srgb_cgcolor(0.08, 0.09, 0.11, 0.93);
        self.layer.borderColor = myss_srgb_cgcolor(1.0, 1.0, 1.0, 0.22);
        self.layer.borderWidth = 1.0;
        self.layer.contentsScale = _scale;
        self.layer.shadowColor = myss_srgb_cgcolor(0.0, 0.0, 0.0, 1.0);
        self.layer.shadowOpacity = 0.42f;
        self.layer.shadowRadius = 8.0;
        self.layer.shadowOffset = CGSizeMake(0.0, 3.0);
        CGPathRef sp = CGPathCreateWithRoundedRect(CGRectMake(0, 0, 124.0, 162.0), 10.0, 10.0, NULL);
        self.layer.shadowPath = sp;
        CGPathRelease(sp);

        _zoomContainerLayer = [CALayer layer];
        _zoomContainerLayer.actions = myss_no_actions_dict();
        _zoomContainerLayer.frame = CGRectMake(7.0, 7.0, 110.0, 110.0);
        _zoomContainerLayer.backgroundColor = myss_srgb_cgcolor(0.05, 0.06, 0.08, 1.0);
        _zoomContainerLayer.cornerRadius = 4.0;
        _zoomContainerLayer.masksToBounds = YES;
        _zoomContainerLayer.contentsScale = _scale;
        [self.layer addSublayer:_zoomContainerLayer];

        _zoomImageLayer = [CALayer layer];
        _zoomImageLayer.actions = myss_no_actions_dict();
        _zoomImageLayer.frame = CGRectMake(0.0, 0.0, 110.0, 110.0);
        _zoomImageLayer.magnificationFilter = kCAFilterNearest;
        _zoomImageLayer.minificationFilter = kCAFilterNearest;
        _zoomImageLayer.contentsGravity = kCAGravityResize;
        _zoomImageLayer.contentsScale = _scale;
        [_zoomContainerLayer addSublayer:_zoomImageLayer];

        _gridLayer = [CAShapeLayer layer];
        _gridLayer.actions = myss_no_actions_dict();
        _gridLayer.frame = CGRectMake(0.0, 0.0, 110.0, 110.0);
        _gridLayer.strokeColor = myss_srgb_cgcolor(0.5, 0.5, 0.5, 0.28);
        _gridLayer.fillColor = NULL;
        _gridLayer.lineWidth = 0.5;
        _gridLayer.contentsScale = _scale;
        CGMutablePathRef gp = CGPathCreateMutable();
        for (int i = 0; i <= 11; i++) {
            CGFloat off = (CGFloat)i * 10.0;
            CGPathMoveToPoint(gp, NULL, off, 0.0);
            CGPathAddLineToPoint(gp, NULL, off, 110.0);
            CGPathMoveToPoint(gp, NULL, 0.0, off);
            CGPathAddLineToPoint(gp, NULL, 110.0, off);
        }
        _gridLayer.path = gp;
        CGPathRelease(gp);
        [_zoomContainerLayer addSublayer:_gridLayer];

        _crosshairLayer = [CALayer layer];
        _crosshairLayer.actions = myss_no_actions_dict();
        _crosshairLayer.frame = CGRectMake(50.0, 50.0, 10.0, 10.0);
        _crosshairLayer.backgroundColor = NULL;
        _crosshairLayer.borderColor = myss_srgb_cgcolor(0.25, 0.65, 1.0, 1.0);
        _crosshairLayer.borderWidth = 1.5;
        _crosshairLayer.contentsScale = _scale;
        [_zoomContainerLayer addSublayer:_crosshairLayer];

        _readoutView = [[MyssOverlayMagReadoutView alloc] initWithFrame:NSMakeRect(0.0, 120.0, 124.0, 40.0) scale:_scale];
        [self addSubview:_readoutView];

        /* Match backdrop CGColorSpace exactly so 1x1 sample creates ZERO ColorSync LUT */
        CGColorSpaceRef sampleCS = NULL;
        if (cs != NULL && CGColorSpaceGetModel(cs) == kCGColorSpaceModelRGB) {
            sampleCS = CGColorSpaceRetain(cs);
        } else {
            sampleCS = CGColorSpaceCreateDeviceRGB();
        }
        if (sampleCS != NULL) {
            CGBitmapInfo bi = (CGBitmapInfo)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big;
            _sampleCtx = CGBitmapContextCreate(_samplePixel, 1, 1, 8, 4, sampleCS, bi);
            if (_sampleCtx != NULL) {
                CGContextSetBlendMode(_sampleCtx, kCGBlendModeCopy);
            }
            CGColorSpaceRelease(sampleCS);
        }
    }
    return self;
}

- (void)preheatSampleForBackdrop:(CGImageRef)backdrop {
    if (backdrop == NULL) return;
    CGImageRef retained = CGImageRetain(backdrop);
    __weak MyssOverlayMagnifierView *weakSelf = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
        @autoreleasepool {
            uint8_t px[4] = {0, 0, 0, 255};
            CGColorSpaceRef cs = CGImageGetColorSpace(retained);
            CGColorSpaceRef localCS = (cs != NULL && CGColorSpaceGetModel(cs) == kCGColorSpaceModelRGB)
                ? CGColorSpaceRetain(cs)
                : CGColorSpaceCreateDeviceRGB();
            if (localCS != NULL) {
                CGBitmapInfo bi = (CGBitmapInfo)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big;
                CGContextRef ctx = CGBitmapContextCreate(px, 1, 1, 8, 4, localCS, bi);
                CGColorSpaceRelease(localCS);
                if (ctx != NULL) {
                    CGImageRef one = CGImageCreateWithImageInRect(retained, CGRectMake(0.0, 0.0, 1.0, 1.0));
                    if (one != NULL) {
                        CGContextDrawImage(ctx, CGRectMake(0.0, 0.0, 1.0, 1.0), one);
                        CGImageRelease(one);
                    }
                    CGContextRelease(ctx);
                }
            }
            CGImageRelease(retained);
            MyssOverlayMagnifierView *strongSelf = weakSelf;
            if (strongSelf != nil) {
                atomic_store(&strongSelf->_sampleReady, true);
            }
        }
    });
}

- (void)dealloc {
    [self releaseResources];
}

- (void)releaseResources {
    _zoomImageLayer.contents = nil;
    if (_sampleCtx != NULL) {
        CGContextRelease(_sampleCtx);
        _sampleCtx = NULL;
    }
}

- (BOOL)isFlipped { return YES; }
- (NSView *)hitTest:(__unused NSPoint)point { return nil; }

- (void)updateWithBackdrop:(CGImageRef)backdrop
                     imgW:(uint32_t)imgW
                     imgH:(uint32_t)imgH
                  mousePt:(NSPoint)mousePt
                 inBounds:(NSRect)bounds {
    if (backdrop == NULL || imgW == 0u || imgH == 0u) return;

    const CGFloat boxW = 124.0;
    const CGFloat boxH = 162.0;
    CGFloat lx = mousePt.x + 22.0;
    CGFloat ly = mousePt.y + 22.0;
    if (lx + boxW > bounds.size.width - 8.0) lx = mousePt.x - boxW - 22.0;
    if (ly + boxH > bounds.size.height - 8.0) ly = mousePt.y - boxH - 22.0;
    if (lx < 8.0) lx = 8.0;
    if (ly < 8.0) ly = 8.0;
    self.frame = NSMakeRect(floor(lx), floor(ly), boxW, boxH);

    double sx = (bounds.size.width > 0.0) ? ((double)imgW / (double)bounds.size.width) : (double)_scale;
    double sy = (bounds.size.height > 0.0) ? ((double)imgH / (double)bounds.size.height) : (double)_scale;
    int cx = (int)llround((double)mousePt.x * sx);
    int cy = (int)llround((double)mousePt.y * sy);
    if (cx < 0) cx = 0;
    if (cy < 0) cy = 0;
    if (cx >= (int)imgW) cx = (int)imgW - 1;
    if (cy >= (int)imgH) cy = (int)imgH - 1;

    if (cx == _lastPx && cy == _lastPy) return;
    _lastPx = cx;
    _lastPy = cy;

    int rx0 = cx - 5;
    int ry0 = cy - 5;
    int rx1 = cx + 6;
    int ry1 = cy + 6;
    if (rx0 < 0) rx0 = 0;
    if (ry0 < 0) ry0 = 0;
    if (rx1 > (int)imgW) rx1 = (int)imgW;
    if (ry1 > (int)imgH) ry1 = (int)imgH;
    int rw = rx1 - rx0;
    int rh = ry1 - ry0;
    if (rw > 0 && rh > 0) {
        CGImageRef patch = CGImageCreateWithImageInRect(
            backdrop,
            CGRectMake((CGFloat)rx0, (CGFloat)ry0, (CGFloat)rw, (CGFloat)rh)
        );
        if (patch != NULL) {
            _zoomImageLayer.frame = CGRectMake(
                (CGFloat)(rx0 - (cx - 5)) * 10.0,
                (CGFloat)(ry0 - (cy - 5)) * 10.0,
                (CGFloat)rw * 10.0,
                (CGFloat)rh * 10.0
            );
            _zoomImageLayer.contents = (__bridge id)patch;
            CGImageRelease(patch);
        }
    }

    if (atomic_load(&_sampleReady) && _sampleCtx != NULL) {
        uint8_t cr = 0u, cg = 0u, cb = 0u;
        CGImageRef pxImg = CGImageCreateWithImageInRect(backdrop, CGRectMake((CGFloat)cx, (CGFloat)cy, 1.0, 1.0));
        if (pxImg != NULL) {
            _samplePixel[0] = 0u; _samplePixel[1] = 0u; _samplePixel[2] = 0u; _samplePixel[3] = 255u;
            CGContextDrawImage(_sampleCtx, CGRectMake(0.0, 0.0, 1.0, 1.0), pxImg);
            CGImageRelease(pxImg);
            uint32_t a = _samplePixel[3];
            if (a > 0u && a < 255u) {
                uint32_t r = ((uint32_t)_samplePixel[0] * 255u + (a / 2u)) / a;
                uint32_t g = ((uint32_t)_samplePixel[1] * 255u + (a / 2u)) / a;
                uint32_t b = ((uint32_t)_samplePixel[2] * 255u + (a / 2u)) / a;
                cr = (uint8_t)(r > 255u ? 255u : r);
                cg = (uint8_t)(g > 255u ? 255u : g);
                cb = (uint8_t)(b > 255u ? 255u : b);
            } else {
                cr = _samplePixel[0];
                cg = _samplePixel[1];
                cb = _samplePixel[2];
            }
        }
        NSString *line1 = [NSString stringWithFormat:@"#%02X%02X%02X (%d,%d)", cr, cg, cb, cx, cy];
        NSString *line2 = [NSString stringWithFormat:@"RGB %u,%u,%u", cr, cg, cb];
        [_readoutView setHexText:line1 rgbText:line2];
    } else {
        NSString *line1 = [NSString stringWithFormat:@"(%d, %d)", cx, cy];
        [_readoutView setHexText:line1 rgbText:@""];
    }
}

@end

/* ---- Crisp Floating Dark Translucent Hover Tooltip Pill (zero CATextLayer blur) ---- */

@interface MyssOverlayTooltipView : NSView {
    NSFont *_font;
    CGFloat _scale;
    NSString *_currentText;
    NSAttributedString *_attrText;
    NSSize _textSize;
}
- (instancetype)initWithScale:(CGFloat)scale;
- (void)showText:(NSString *)text
   forButtonRect:(NSRect)btnRectInOverlay
     toolbarRect:(NSRect)toolbarRectInOverlay
        inBounds:(NSRect)bounds;
- (void)hideTooltip;
@end

@implementation MyssOverlayTooltipView

- (instancetype)initWithScale:(CGFloat)scale {
    self = [super initWithFrame:NSMakeRect(0, 0, 120.0, 26.0)];
    if (self != nil) {
        _scale = (scale >= 1.0) ? scale : 1.0;
        _font = [NSFont systemFontOfSize:11.5 weight:NSFontWeightMedium];
        _currentText = nil;

        self.wantsLayer = YES;
        self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawOnSetNeedsDisplay;
        self.layer.actions = myss_no_actions_dict();
        self.layer.opaque = NO;
        self.layer.backgroundColor = nil;
        self.layer.masksToBounds = NO;
        self.layer.contentsScale = _scale;
        self.layer.shadowColor = myss_srgb_cgcolor(0.0, 0.0, 0.0, 1.0);
        self.layer.shadowOpacity = 0.38f;
        self.layer.shadowRadius = 7.0;
        self.layer.shadowOffset = CGSizeMake(0.0, 2.5);

        self.hidden = YES;
    }
    return self;
}

- (BOOL)isFlipped { return YES; }
- (NSView *)hitTest:(__unused NSPoint)point { return nil; }

- (void)drawRect:(__unused NSRect)dirtyRect {
    CGContextRef ctx = [[NSGraphicsContext currentContext] CGContext];
    if (ctx == NULL) return;
    NSRect b = self.bounds;
    NSBezierPath *bg = [NSBezierPath bezierPathWithRoundedRect:b xRadius:7.5 yRadius:7.5];
    [myss_hex_nscolor(0x1A1F29u, (CGFloat)0xF2 / 255.0) setFill];
    [bg fill];

    CGFloat inset = 0.5 / _scale;
    NSBezierPath *bd = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(b, inset, inset) xRadius:7.0 yRadius:7.0];
    bd.lineWidth = 1.0 / _scale;
    [myss_hex_nscolor(0xFFFFFFu, (CGFloat)0x29 / 255.0) setStroke];
    [bd stroke];

    if (_attrText != nil) {
        CGFloat tx = (b.size.width - _textSize.width) * 0.5;
        CGFloat ty = (b.size.height - _textSize.height) * 0.5;
        myss_draw_crisp_text(ctx, _attrText, tx, ty, _scale);
    }
}

- (void)showText:(NSString *)text
   forButtonRect:(NSRect)btnRectInOverlay
     toolbarRect:(NSRect)toolbarRectInOverlay
        inBounds:(NSRect)bounds {
    if (text.length == 0) {
        [self hideTooltip];
        return;
    }

    const CGFloat tipH = 26.0;
    const CGFloat padX = 10.0;
    BOOL changed = NO;

    if (![_currentText isEqualToString:text]) {
        _currentText = [text copy];
        _attrText = myss_make_attr_str(text, _font, myss_hex_nscolor(0xF5F7FCu, 1.0));
        _textSize = [_attrText size];
        CGFloat tipW = ceil(_textSize.width) + padX * 2.0 + 2.0;

        CGPathRef sp = CGPathCreateWithRoundedRect(CGRectMake(0.0, 0.0, tipW, tipH), 7.5, 7.5, NULL);
        self.layer.shadowPath = sp;
        CGPathRelease(sp);

        CGRect f = self.frame;
        f.size = CGSizeMake(tipW, tipH);
        self.frame = f;
        changed = YES;
    }

    CGFloat tipW = self.frame.size.width;
    CGFloat tx = NSMidX(btnRectInOverlay) - tipW * 0.5;
    if (tx + tipW > bounds.size.width - 8.0) tx = bounds.size.width - tipW - 8.0;
    if (tx < 8.0) tx = 8.0;

    CGFloat ty = NSMinY(toolbarRectInOverlay) - 6.0 - tipH;
    if (ty < 8.0) {
        ty = NSMaxY(toolbarRectInOverlay) + 6.0;
    }
    self.frame = NSMakeRect(floor(tx), floor(ty), tipW, tipH);
    self.hidden = NO;
    if (changed) {
        [self setNeedsDisplay:YES];
    }
}

- (void)hideTooltip {
    self.hidden = YES;
}

@end

/* ---- MSnip-Aligned Carbon Dark Porcelain Screenshot Bottom Toolbar (Crisp @1x & @2x Vector Draw) ---- */

typedef struct {
    int action_id;
    BOOL divider_after;
    const char *symbol_name;
    const char *tip_zh_hans;
    const char *tip_zh_hant;
    const char *tip_en;
} myss_toolbar_spec_t;

static const myss_toolbar_spec_t kMyssToolbarSpecs[] = {
    { MYSS_BAR_UNDO,         YES, "arrow.uturn.backward",   "撤销 (⌘Z)",                      "還原 (⌘Z)",                       "Undo (⌘Z)" },
    { MYSS_BAR_TOOL_RECT,    NO,  "rectangle",              "矩形 (1 / R)",                   "矩形 (1 / R)",                    "Rectangle (1 / R)" },
    { MYSS_BAR_TOOL_ELLIPSE, NO,  "circle",                 "椭圆 (2)",                       "橢圓 (2)",                        "Ellipse (2)" },
    { MYSS_BAR_TOOL_ARROW,   NO,  "arrow.up.right",         "箭头指示 (3 / A)",               "箭頭指示 (3 / A)",                "Arrow (3 / A)" },
    { MYSS_BAR_TOOL_LINE,    NO,  "line.diagonal",          "直线 (4)",                       "直線 (4)",                        "Line (4)" },
    { MYSS_BAR_TOOL_PEN,     NO,  "pencil",                 "画笔 (5 / D)",                   "畫筆 (5 / D)",                    "Pen (5 / D)" },
    { MYSS_BAR_TOOL_MOSAIC,  NO,  "checkerboard.rectangle", "马赛克 (6 / M)",                 "馬賽克 (6 / M)",                  "Mosaic (6 / M)" },
    { MYSS_BAR_TOOL_BLUR,    NO,  "drop.circle",            "高斯毛玻璃 (7)",                 "高斯毛玻璃 (7)",                  "Gaussian Blur (7)" },
    { MYSS_BAR_TOOL_COUNTER, YES, "1.circle",               "步骤序号 ①②③ (8 / N)",          "步驟序號 ①②③ (8 / N)",           "Step numbers (8 / N)" },
    { MYSS_BAR_OCR,          NO,  "text.viewfinder",        "提取文字 (O)",                   "擷取文字 (O)",                    "Extract text (O)" },
    { MYSS_BAR_PIN,          NO,  "pin",                    "贴到桌面 (P)",                   "貼到桌面 (P)",                    "Pin to desktop (P)" },
    { MYSS_BAR_SAVE,         YES, "square.and.arrow.down",  "保存截图 (⌘S)",                  "儲存截圖 (⌘S)",                   "Save screenshot (⌘S)" },
    { MYSS_BAR_CANCEL,       NO,  "xmark",                  "直接退出截图 (Esc / Q)",         "直接退出截圖 (Esc / Q)",          "Exit capture (Esc / Q)" },
    { MYSS_BAR_COPY,         NO,  "checkmark",              "复制到剪贴板 (↩ / ⌘C / 双击选区)", "複製到剪貼簿 (↩ / ⌘C / 按兩下選區)", "Copy to clipboard (↩ / ⌘C / double-click)" },
};

enum { MYSS_TOOLBAR_ITEM_COUNT = (int)(sizeof(kMyssToolbarSpecs) / sizeof(kMyssToolbarSpecs[0])) };

typedef struct {
    int action_id;
    NSRect frame;
} myss_toolbar_slot_t;

@interface MyssOverlayToolbarView : NSView {
    MyssOverlayLang _lang;
    CGFloat _scale;
    MyssOverlayTool _activeTool;
    int _hoveredAction;
    BOOL _canUndo;
    NSInteger _counterBadge;
    NSAttributedString *_copyAttr;
    NSSize _copyTextSz;
    myss_toolbar_slot_t _slots[MYSS_TOOLBAR_ITEM_COUNT];
}
- (instancetype)initWithLang:(MyssOverlayLang)lang scale:(CGFloat)scale;
- (void)releaseIconResources;
- (void)setActiveTool:(MyssOverlayTool)tool;
- (void)setHoveredAction:(int)actionId;
- (void)setCanUndo:(BOOL)canUndo;
- (void)setCounterNumber:(NSInteger)nextCounter;
- (int)hitTestActionAtLocalPoint:(NSPoint)localPt outButtonRect:(NSRect *)outRect;
- (NSRect)buttonRectForAction:(int)actionId;
- (NSString *)tooltipForAction:(int)actionId;
- (void)positionForSelection:(NSRect)selRect inBounds:(NSRect)bounds;
@end

@implementation MyssOverlayToolbarView

- (NSString *)copyButtonLabel {
    switch (_lang) {
        case MyssLangZhHant: return @"複製";
        case MyssLangEn:     return @"Copy";
        case MyssLangZhHans:
        default:             return @"复制";
    }
}

- (NSString *)tooltipForAction:(int)actionId {
    for (int i = 0; i < MYSS_TOOLBAR_ITEM_COUNT; i++) {
        if (kMyssToolbarSpecs[i].action_id == actionId) {
            const char *s = NULL;
            switch (_lang) {
                case MyssLangZhHant: s = kMyssToolbarSpecs[i].tip_zh_hant; break;
                case MyssLangEn:     s = kMyssToolbarSpecs[i].tip_en; break;
                case MyssLangZhHans:
                default:             s = kMyssToolbarSpecs[i].tip_zh_hans; break;
            }
            return (s != NULL) ? [NSString stringWithUTF8String:s] : @"";
        }
    }
    return @"";
}

- (instancetype)initWithLang:(MyssOverlayLang)lang scale:(CGFloat)scale {
    self = [super initWithFrame:NSMakeRect(0, 0, 520.0, 36.0)];
    if (self != nil) {
        _lang = lang;
        _scale = (scale >= 1.0) ? scale : 1.0;
        _activeTool = MyssOverlayToolSelect;
        _hoveredAction = MYSS_BAR_NONE;
        _canUndo = NO;
        _counterBadge = 1;
        memset(_slots, 0, sizeof(_slots));

        const CGFloat barH = 36.0;
        const CGFloat btnH = 26.0;
        const CGFloat iconBtnW = 28.0;
        const CGFloat padX = 5.0;
        const CGFloat padY = (barH - btnH) * 0.5;
        const CGFloat gap = 2.0;
        const CGFloat divAdvance = 7.0;

        NSFont *copyFont = [NSFont systemFontOfSize:12.0 weight:NSFontWeightMedium];
        _copyAttr = myss_make_attr_str([self copyButtonLabel], copyFont, [NSColor whiteColor]);
        _copyTextSz = [_copyAttr size];
        NSImage *chk = myss_cached_sf_symbol(@"checkmark", 10.5, NSFontWeightSemibold, [NSColor whiteColor]);
        CGFloat checkW = (chk != nil && chk.size.width > 1.0) ? fmin(13.0, ceil(chk.size.width)) : 11.0;
        CGFloat copyContentW = checkW + 4.0 + ceil(_copyTextSz.width);
        CGFloat copyBtnW = fmax(64.0, copyContentW + 20.0);

        CGFloat x = padX;
        for (int i = 0; i < MYSS_TOOLBAR_ITEM_COUNT; i++) {
            BOOL isCopy = (kMyssToolbarSpecs[i].action_id == MYSS_BAR_COPY);
            CGFloat w = isCopy ? copyBtnW : iconBtnW;
            _slots[i].action_id = kMyssToolbarSpecs[i].action_id;
            _slots[i].frame = NSMakeRect(floor(x), floor(padY), floor(w), btnH);
            x += w;
            if (i + 1 < MYSS_TOOLBAR_ITEM_COUNT) {
                x += kMyssToolbarSpecs[i].divider_after ? divAdvance : gap;
            }
        }
        CGFloat totalW = ceil(x + padX);
        self.frame = NSMakeRect(0.0, 0.0, totalW, barH);

        self.wantsLayer = YES;
        self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawOnSetNeedsDisplay;
        self.layer.actions = myss_no_actions_dict();
        self.layer.opaque = NO;
        self.layer.backgroundColor = nil;
        self.layer.masksToBounds = NO;
        self.layer.contentsScale = _scale;
        self.layer.shadowColor = myss_srgb_cgcolor(0.0, 0.0, 0.0, 1.0);
        self.layer.shadowOpacity = 0.46f;
        self.layer.shadowRadius = 11.0;
        self.layer.shadowOffset = CGSizeMake(0.0, 4.0);
        CGPathRef barShadowPath = CGPathCreateWithRoundedRect(CGRectMake(0.0, 0.0, totalW, barH), 8.5, 8.5, NULL);
        self.layer.shadowPath = barShadowPath;
        CGPathRelease(barShadowPath);
    }
    return self;
}

- (void)releaseIconResources {
    /* Shared vector SF Symbols live in lightweight template cache; nothing per-instance to leak. */
}

- (BOOL)isFlipped { return YES; }
- (NSView *)hitTest:(__unused NSPoint)point { return nil; }

- (void)drawSymbol:(NSImage *)sym inRect:(NSRect)btnRect maxW:(CGFloat)maxW maxH:(CGFloat)maxH alpha:(CGFloat)alpha {
    if (sym == nil) return;
    NSSize nat = sym.size;
    if (nat.width < 1.0 || nat.height < 1.0) return;
    CGFloat fit = 1.0;
    if (maxW > 0.0 && nat.width > maxW) fit = fmin(fit, maxW / nat.width);
    if (maxH > 0.0 && nat.height > maxH) fit = fmin(fit, maxH / nat.height);
    CGFloat dw = round(nat.width * fit * _scale) / _scale;
    CGFloat dh = round(nat.height * fit * _scale) / _scale;
    CGFloat dx = floor((btnRect.origin.x + (btnRect.size.width - dw) * 0.5) * _scale) / _scale;
    CGFloat dy = floor((btnRect.origin.y + (btnRect.size.height - dh) * 0.5) * _scale) / _scale;
    [sym drawInRect:NSMakeRect(dx, dy, dw, dh)
           fromRect:NSZeroRect
          operation:NSCompositingOperationSourceOver
           fraction:alpha
     respectFlipped:YES
              hints:@{NSImageHintInterpolation: @(NSImageInterpolationHigh)}];
}

- (void)drawRect:(__unused NSRect)dirtyRect {
    CGContextRef ctx = [[NSGraphicsContext currentContext] CGContext];
    if (ctx == NULL) return;
    NSRect b = self.bounds;
    CGFloat onePx = 1.0 / _scale;

    /* 1. Carbon Dark Porcelain bar background gradient (#252932 -> #1A1D25) */
    NSBezierPath *barPath = [NSBezierPath bezierPathWithRoundedRect:b xRadius:8.5 yRadius:8.5];
    NSGradient *bgGrad = [[NSGradient alloc] initWithStartingColor:myss_hex_nscolor(0x252932u, 0.98)
                                                       endingColor:myss_hex_nscolor(0x1A1D25u, 0.98)];
    [bgGrad drawInBezierPath:barPath angle:90.0];

    /* 1px top specular highlight (#FFFFFF1A) */
    [myss_hex_nscolor(0xFFFFFFu, (CGFloat)0x1A / 255.0) setFill];
    NSRectFillUsingOperation(NSMakeRect(8.0, onePx, b.size.width - 16.0, onePx), NSCompositingOperationSourceOver);

    /* 1px pixel-aligned outer border (#FFFFFF29) */
    CGFloat halfPx = 0.5 / _scale;
    NSBezierPath *borderPath = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(b, halfPx, halfPx) xRadius:8.0 yRadius:8.0];
    borderPath.lineWidth = onePx;
    [myss_hex_nscolor(0xFFFFFFu, (CGFloat)0x29 / 255.0) setStroke];
    [borderPath stroke];

    NSColor *iconNormalColor = myss_hex_nscolor(0xE8ECF4u, 0.94);
    NSColor *iconHoverColor  = [NSColor whiteColor];
    NSColor *iconActiveColor = myss_hex_nscolor(0x4A96FFu, 1.0);

    for (int i = 0; i < MYSS_TOOLBAR_ITEM_COUNT; i++) {
        int aid = _slots[i].action_id;
        NSRect bf = _slots[i].frame;
        BOOL isHovered = (_hoveredAction == aid);

        if (aid == MYSS_BAR_COPY) {
            NSBezierPath *ctaPath = [NSBezierPath bezierPathWithRoundedRect:bf xRadius:6.0 yRadius:6.0];
            NSGradient *ctaGrad = isHovered
                ? [[NSGradient alloc] initWithStartingColor:myss_hex_nscolor(0x4688FFu, 1.0)
                                                endingColor:myss_hex_nscolor(0x3170E8u, 1.0)]
                : [[NSGradient alloc] initWithStartingColor:myss_hex_nscolor(0x367AF1u, 1.0)
                                                endingColor:myss_hex_nscolor(0x2664DAu, 1.0)];
            [ctaGrad drawInBezierPath:ctaPath angle:90.0];

            [myss_hex_nscolor(0xFFFFFFu, 0.24) setFill];
            NSRectFillUsingOperation(NSMakeRect(bf.origin.x + 4.0, bf.origin.y + onePx, bf.size.width - 8.0, onePx), NSCompositingOperationSourceOver);

            NSImage *chk = myss_cached_sf_symbol(@"checkmark", 10.5, NSFontWeightSemibold, [NSColor whiteColor]);
            CGFloat cw = (chk != nil && chk.size.width > 1.0) ? fmin(13.0, round(chk.size.width * _scale) / _scale) : 11.0;
            CGFloat ch = (chk != nil && chk.size.height > 1.0) ? fmin(13.0, round(chk.size.height * _scale) / _scale) : 11.0;
            CGFloat contentW = cw + 4.0 + ceil(_copyTextSz.width);
            CGFloat startX = floor((bf.origin.x + (bf.size.width - contentW) * 0.5) * _scale) / _scale;
            if (chk != nil) {
                CGFloat cy = floor((bf.origin.y + (bf.size.height - ch) * 0.5) * _scale) / _scale;
                [chk drawInRect:NSMakeRect(startX, cy, cw, ch)
                       fromRect:NSZeroRect
                      operation:NSCompositingOperationSourceOver
                       fraction:1.0
                 respectFlipped:YES
                          hints:@{NSImageHintInterpolation: @(NSImageInterpolationHigh)}];
            }
            CGFloat ty = bf.origin.y + (bf.size.height - _copyTextSz.height) * 0.5;
            myss_draw_crisp_text(ctx, _copyAttr, startX + cw + 4.0, ty, _scale);
        } else {
            BOOL isActive = (aid >= 1 && aid <= 8 && (NSInteger)_activeTool == aid);
            BOOL isUndo = (aid == MYSS_BAR_UNDO);
            BOOL showHover = isHovered && (!isUndo || _canUndo);
            CGFloat alpha = (isUndo && !_canUndo) ? 0.30 : 1.0;

            if (isActive) {
                NSBezierPath *ap = [NSBezierPath bezierPathWithRoundedRect:bf xRadius:5.5 yRadius:5.5];
                [myss_hex_nscolor(0x4790FFu, (CGFloat)0x33 / 255.0) setFill];
                [ap fill];
                NSBezierPath *ab = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(bf, halfPx, halfPx) xRadius:5.0 yRadius:5.0];
                ab.lineWidth = onePx;
                [myss_hex_nscolor(0x4A96FFu, (CGFloat)0x59 / 255.0) setStroke];
                [ab stroke];
            } else if (showHover) {
                NSBezierPath *hp = [NSBezierPath bezierPathWithRoundedRect:bf xRadius:5.5 yRadius:5.5];
                [myss_hex_nscolor(0xFFFFFFu, (CGFloat)0x17 / 255.0) setFill];
                [hp fill];
            }

            NSString *symName = [NSString stringWithUTF8String:kMyssToolbarSpecs[i].symbol_name];
            if (aid == MYSS_BAR_TOOL_COUNTER) {
                NSString *dyn = [NSString stringWithFormat:@"%ld.circle", (long)_counterBadge];
                if ([NSImage imageWithSystemSymbolName:dyn accessibilityDescription:nil] != nil) {
                    symName = dyn;
                }
            }
            CGFloat pt = (aid == MYSS_BAR_CANCEL || aid == MYSS_BAR_UNDO) ? 13.0 : 14.0;
            NSColor *col = isActive ? iconActiveColor : (showHover ? iconHoverColor : iconNormalColor);
            NSImage *sym = myss_cached_sf_symbol(symName, pt, NSFontWeightMedium, col);
            [self drawSymbol:sym inRect:bf maxW:18.0 maxH:17.0 alpha:alpha];
        }

        if (kMyssToolbarSpecs[i].divider_after && i + 1 < MYSS_TOOLBAR_ITEM_COUNT) {
            CGFloat dx = floor((NSMaxX(bf) + 3.0) * _scale) / _scale;
            [myss_hex_nscolor(0xFFFFFFu, (CGFloat)0x22 / 255.0) setFill];
            NSRectFillUsingOperation(NSMakeRect(dx, floor((b.size.height - 20.0) * 0.5), onePx, 20.0), NSCompositingOperationSourceOver);
        }
    }
}

- (void)setActiveTool:(MyssOverlayTool)tool {
    if (_activeTool == tool) return;
    _activeTool = tool;
    [self setNeedsDisplay:YES];
}

- (void)setHoveredAction:(int)actionId {
    if (_hoveredAction == actionId) return;
    _hoveredAction = actionId;
    [self setNeedsDisplay:YES];
}

- (void)setCanUndo:(BOOL)canUndo {
    if (_canUndo == canUndo) return;
    _canUndo = canUndo;
    [self setNeedsDisplay:YES];
}

- (void)setCounterNumber:(NSInteger)nextCounter {
    NSInteger clamped = (nextCounter >= 1 && nextCounter <= 50) ? nextCounter : 1;
    if (_counterBadge == clamped) return;
    _counterBadge = clamped;
    [self setNeedsDisplay:YES];
}

- (int)hitTestActionAtLocalPoint:(NSPoint)localPt outButtonRect:(NSRect *)outRect {
    for (int i = 0; i < MYSS_TOOLBAR_ITEM_COUNT; i++) {
        if (NSPointInRect(localPt, _slots[i].frame)) {
            if (outRect != NULL) *outRect = _slots[i].frame;
            return _slots[i].action_id;
        }
    }
    return MYSS_BAR_NONE;
}

- (NSRect)buttonRectForAction:(int)actionId {
    for (int i = 0; i < MYSS_TOOLBAR_ITEM_COUNT; i++) {
        if (_slots[i].action_id == actionId) return _slots[i].frame;
    }
    return NSZeroRect;
}

- (void)positionForSelection:(NSRect)selRect inBounds:(NSRect)bounds {
    CGFloat barW = self.frame.size.width;
    CGFloat barH = self.frame.size.height;
    CGFloat barX = NSMaxX(selRect) - barW;
    if (barX < 8.0) barX = 8.0;
    if (barX + barW > bounds.size.width - 8.0) {
        barX = bounds.size.width - barW - 8.0;
    }
    if (barX < 8.0) barX = 8.0;

    CGFloat barY = NSMaxY(selRect) + 8.0;
    if (barY + barH > bounds.size.height - 8.0) {
        barY = NSMinY(selRect) - barH - 8.0;
        if (barY < 8.0) {
            barY = bounds.size.height - barH - 8.0;
        }
    }
    self.frame = NSMakeRect(floor(barX), floor(barY), barW, barH);
}

@end

/* ---- Overlay Panel ---- */

@interface MyssOverlayPanel : NSPanel
@end

@implementation MyssOverlayPanel
- (BOOL)canBecomeKeyWindow { return YES; }
- (BOOL)canBecomeMainWindow { return YES; }
@end

/* ---- Pure GPU Layer-Backed Overlay View (ZERO full-screen -drawRect:) ---- */

@interface MyssOverlayView : NSView {
    CGImageRef _backdropImage;
    uint32_t _imgW;
    uint32_t _imgH;
    double _scale;
    int32_t _colorSpaceTag;
    MyssOverlayLang _lang;
    NSArray<NSValue *> *_snapRects;

    /* GPU layers */
    CALayer *_backdropLayer;
    CALayer *_mosaicPreviewLayer;
    CAShapeLayer *_mosaicMaskLayer;
    CGImageRef _mosaicPreviewImage;
    CALayer *_blurPreviewLayer;
    CAShapeLayer *_blurMaskLayer;
    CGImageRef _blurPreviewImage;
    CAShapeLayer *_effectDraftBorderLayer;
    CALayer *_veilTop;
    CALayer *_veilBottom;
    CALayer *_veilLeft;
    CALayer *_veilRight;
    CAShapeLayer *_snapBorderLayer;
    CAShapeLayer *_selectionBorderLayer;
    CALayer *_handleLayers[8];

    /* Dedicated subviews */
    MyssOverlayAnnotationsView *_annotationsView;
    MyssOverlayDimHudView *_dimHudView;
    MyssOverlayMagnifierView *_magnifierView;
    MyssOverlayToolbarView *_toolbarView;
    MyssOverlayTooltipView *_tooltipView;

    /* Interactive state */
    BOOL _hasSelection;
    NSRect _selectionRect;
    NSRect _hoveredSnapRect;
    BOOL _hasHoveredSnap;
    NSRect _animatedSnapRect;
    BOOL _hasAnimatedSnap;
    CADisplayLink *_snapDisplayLink;
    CFTimeInterval _lastSnapTickTime;
    NSRect _lastVeilCutout;
    BOOL _lastVeilHasCutout;
    NSRect _lastSnapBorderRect;
    BOOL _lastSnapBorderVisible;

    BOOL _isDraggingSelection;
    NSPoint _dragOrigin;
    NSRect _dragStartRect;
    MyssOverlayHandle _activeHandle;

    NSPoint _mousePt;
    BOOL _hasMouse;
    int _hoveredBarAction;
    NSTrackingArea *_trackingArea;

    MyssOverlayTool _activeTool;
    NSMutableArray<MyssOverlayAnnotation *> *_annotations;
    MyssOverlayAnnotation *_draftAnnotation;
    NSRect _draftPrevDirtyRect;
    NSInteger _nextCounter;
}
- (instancetype)initWithFrame:(NSRect)frame
                      cgImage:(CGImageRef)img
                        scale:(double)scale
                   colorSpace:(int32_t)csTag
                         lang:(MyssOverlayLang)lang
                    snapRects:(NSArray<NSValue *> *)snapRects;
- (void)releaseMediaResources;
@end

static MyssOverlayPanel *g_overlay_panel = nil;
static MyssOverlayView *g_overlay_view = nil;
static id<NSObject> g_overlay_activity = nil;

static void myss_close_overlay_on_main(void) {
    if (g_overlay_view != nil) {
        [g_overlay_view releaseMediaResources];
        g_overlay_view = nil;
    }
    if (g_overlay_panel != nil) {
        MyssOverlayPanel *p = g_overlay_panel;
        g_overlay_panel = nil;
        [p orderOut:nil];
        p.contentView = nil;
    }
    if (g_overlay_activity != nil) {
        [[NSProcessInfo processInfo] endActivity:g_overlay_activity];
        g_overlay_activity = nil;
    }
    myss_mac_reclaim_memory();
}

@implementation MyssOverlayView

- (instancetype)initWithFrame:(NSRect)frame
                      cgImage:(CGImageRef)img
                        scale:(double)scale
                   colorSpace:(int32_t)csTag
                         lang:(MyssOverlayLang)lang
                    snapRects:(NSArray<NSValue *> *)snapRects {
    self = [super initWithFrame:frame];
    if (self != nil) {
        _backdropImage = (img != NULL) ? CGImageRetain(img) : NULL;
        _imgW = (_backdropImage != NULL) ? (uint32_t)CGImageGetWidth(_backdropImage) : 0u;
        _imgH = (_backdropImage != NULL) ? (uint32_t)CGImageGetHeight(_backdropImage) : 0u;
        _scale = (scale > 0.0 && isfinite(scale)) ? scale : 2.0;
        _colorSpaceTag = (csTag == MYSS_CS_DISPLAY_P3 || csTag == MYSS_CS_SRGB)
            ? csTag
            : myss_overlay_detect_colorspace_tag(_backdropImage != NULL ? CGImageGetColorSpace(_backdropImage) : NULL);
        _lang = lang;
        _snapRects = snapRects ?: @[];
        _activeTool = MyssOverlayToolSelect;
        _annotations = [NSMutableArray array];
        _nextCounter = 1;
        _hoveredBarAction = MYSS_BAR_NONE;
        _animatedSnapRect = NSZeroRect;
        _hasAnimatedSnap = NO;
        _snapDisplayLink = nil;
        _lastSnapTickTime = 0.0;
        _lastVeilCutout = NSZeroRect;
        _lastVeilHasCutout = NO;
        _lastSnapBorderRect = NSZeroRect;
        _lastSnapBorderVisible = NO;

        /* Pure GPU container layer: NEVER allocate a full-screen backing bitmap */
        self.wantsLayer = YES;
        self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawNever;
        self.layer.actions = myss_no_actions_dict();
        self.layer.opaque = YES;
        self.layer.backgroundColor = myss_srgb_cgcolor(0.0, 0.0, 0.0, 1.0);

        CGFloat s = (CGFloat)_scale;
        NSDictionary *noAct = myss_no_actions_dict();

        /* 1. Opaque GPU backdrop layer (bound once to CGImageRef) */
        _backdropLayer = [CALayer layer];
        _backdropLayer.actions = noAct;
        _backdropLayer.opaque = YES;
        _backdropLayer.frame = self.bounds;
        _backdropLayer.contentsGravity = kCAGravityResize;
        _backdropLayer.magnificationFilter = kCAFilterNearest;
        _backdropLayer.minificationFilter = kCAFilterNearest;
        _backdropLayer.contentsScale = s;
        _backdropLayer.zPosition = 0.0;
        if (_backdropImage != NULL) {
            _backdropLayer.contents = (__bridge id)_backdropImage;
        }
        [self.layer addSublayer:_backdropLayer];

        /* 1b. Lazy real-time GPU Mosaic & Gaussian Blur preview layers (0 CPU redraw at 144Hz) */
        _mosaicPreviewLayer = [CALayer layer];
        _mosaicPreviewLayer.actions = noAct;
        _mosaicPreviewLayer.opaque = YES;
        _mosaicPreviewLayer.frame = self.bounds;
        _mosaicPreviewLayer.contentsGravity = kCAGravityResize;
        _mosaicPreviewLayer.magnificationFilter = kCAFilterNearest;
        _mosaicPreviewLayer.minificationFilter = kCAFilterNearest;
        _mosaicPreviewLayer.contentsScale = s;
        _mosaicPreviewLayer.hidden = YES;
        _mosaicPreviewLayer.zPosition = 2.0;
        _mosaicMaskLayer = [CAShapeLayer layer];
        _mosaicMaskLayer.actions = noAct;
        _mosaicMaskLayer.frame = _mosaicPreviewLayer.bounds;
        _mosaicMaskLayer.fillColor = myss_srgb_cgcolor(1.0, 1.0, 1.0, 1.0);
        _mosaicMaskLayer.fillRule = kCAFillRuleNonZero;
        _mosaicPreviewLayer.mask = _mosaicMaskLayer;
        [self.layer addSublayer:_mosaicPreviewLayer];

        _blurPreviewLayer = [CALayer layer];
        _blurPreviewLayer.actions = noAct;
        _blurPreviewLayer.opaque = YES;
        _blurPreviewLayer.frame = self.bounds;
        _blurPreviewLayer.contentsGravity = kCAGravityResize;
        _blurPreviewLayer.magnificationFilter = kCAFilterLinear;
        _blurPreviewLayer.minificationFilter = kCAFilterLinear;
        _blurPreviewLayer.contentsScale = s;
        _blurPreviewLayer.hidden = YES;
        _blurPreviewLayer.zPosition = 3.0;
        _blurMaskLayer = [CAShapeLayer layer];
        _blurMaskLayer.actions = noAct;
        _blurMaskLayer.frame = _blurPreviewLayer.bounds;
        _blurMaskLayer.fillColor = myss_srgb_cgcolor(1.0, 1.0, 1.0, 1.0);
        _blurMaskLayer.fillRule = kCAFillRuleNonZero;
        _blurPreviewLayer.mask = _blurMaskLayer;
        [self.layer addSublayer:_blurPreviewLayer];

        _effectDraftBorderLayer = [CAShapeLayer layer];
        _effectDraftBorderLayer.actions = noAct;
        _effectDraftBorderLayer.frame = self.bounds;
        _effectDraftBorderLayer.fillColor = NULL;
        _effectDraftBorderLayer.strokeColor = myss_srgb_cgcolor(1.0, 1.0, 1.0, 0.72);
        _effectDraftBorderLayer.lineWidth = 1.0;
        _effectDraftBorderLayer.lineDashPattern = @[@4.0, @3.0];
        _effectDraftBorderLayer.contentsScale = s;
        _effectDraftBorderLayer.hidden = YES;
        _effectDraftBorderLayer.zPosition = 21.0;
        [self.layer addSublayer:_effectDraftBorderLayer];

        /* 2. Four solid GPU dim veil layers (rgba(0,0,0,0.44)) */
        CGColorRef veilColor = myss_srgb_cgcolor(0.0, 0.0, 0.0, 0.44);
        CALayer *veils[4];
        for (int i = 0; i < 4; i++) {
            CALayer *vl = [CALayer layer];
            vl.actions = noAct;
            vl.opaque = NO;
            vl.backgroundColor = veilColor;
            vl.zPosition = 10.0;
            [self.layer addSublayer:vl];
            veils[i] = vl;
        }
        _veilTop    = veils[0];
        _veilBottom = veils[1];
        _veilLeft   = veils[2];
        _veilRight  = veils[3];
        _veilTop.frame = self.bounds;
        _veilTop.hidden = NO;
        _veilBottom.hidden = YES;
        _veilLeft.hidden = YES;
        _veilRight.hidden = YES;

        /* 3. Dedicated lazy annotations subview (0-byte footprint while empty) */
        _annotationsView = [[MyssOverlayAnnotationsView alloc] initWithFrame:NSZeroRect];
        _annotationsView.annotationsRef = _annotations;
        _annotationsView.hidden = YES;
        _annotationsView.layer.zPosition = 20.0;
        [self addSubview:_annotationsView];

        /* 4. Auto-snap smooth cyan border layer (solid 2pt border avoids dash shimmer during 144Hz glide) */
        _snapBorderLayer = [CAShapeLayer layer];
        _snapBorderLayer.actions = noAct;
        _snapBorderLayer.frame = self.bounds;
        _snapBorderLayer.fillColor = myss_hex_cgcolor(0x38B6FFu, 0.06);
        _snapBorderLayer.strokeColor = myss_hex_cgcolor(0x38B6FFu, 0.96);
        _snapBorderLayer.lineWidth = 2.0;
        _snapBorderLayer.contentsScale = s;
        _snapBorderLayer.hidden = YES;
        _snapBorderLayer.zPosition = 30.0;
        [self.layer addSublayer:_snapBorderLayer];

        /* 5. Selection border (#338FFAFF 1.5pt) + 8 handle CALayers */
        CGColorRef selBlue = myss_hex_cgcolor(0x338FFAu, 1.0);
        _selectionBorderLayer = [CAShapeLayer layer];
        _selectionBorderLayer.actions = noAct;
        _selectionBorderLayer.frame = self.bounds;
        _selectionBorderLayer.fillColor = NULL;
        _selectionBorderLayer.strokeColor = selBlue;
        _selectionBorderLayer.lineWidth = 1.5;
        _selectionBorderLayer.contentsScale = s;
        _selectionBorderLayer.hidden = YES;
        _selectionBorderLayer.zPosition = 31.0;
        [self.layer addSublayer:_selectionBorderLayer];

        CGColorRef whiteCol = myss_srgb_cgcolor(1.0, 1.0, 1.0, 1.0);
        for (int i = 0; i < 8; i++) {
            CALayer *hl = [CALayer layer];
            hl.actions = noAct;
            hl.bounds = CGRectMake(0.0, 0.0, 8.0, 8.0);
            hl.cornerRadius = 4.0;
            hl.backgroundColor = whiteCol;
            hl.borderColor = selBlue;
            hl.borderWidth = 1.5;
            hl.contentsScale = s;
            hl.hidden = YES;
            hl.zPosition = 32.0;
            [self.layer addSublayer:hl];
            _handleLayers[i] = hl;
        }

        /* 6. Dimensions HUD pill */
        _dimHudView = [[MyssOverlayDimHudView alloc] initWithScale:s];
        _dimHudView.hidden = YES;
        _dimHudView.layer.zPosition = 40.0;
        [self addSubview:_dimHudView];

        /* 7. Carbon Dark Porcelain bottom toolbar */
        _toolbarView = [[MyssOverlayToolbarView alloc] initWithLang:_lang scale:s];
        _toolbarView.hidden = YES;
        _toolbarView.layer.zPosition = 50.0;
        [self addSubview:_toolbarView];

        /* 8. Floating dark translucent hover tooltip pill */
        _tooltipView = [[MyssOverlayTooltipView alloc] initWithScale:s];
        _tooltipView.hidden = YES;
        _tooltipView.layer.zPosition = 60.0;
        [self addSubview:_tooltipView];

        /* 9. 124x162pt GPU magnifier loupe */
        CGColorSpaceRef imgCS = (_backdropImage != NULL) ? CGImageGetColorSpace(_backdropImage) : NULL;
        _magnifierView = [[MyssOverlayMagnifierView alloc] initWithScale:s colorSpace:imgCS];
        _magnifierView.hidden = YES;
        _magnifierView.layer.zPosition = 70.0;
        [self addSubview:_magnifierView];
    }
    return self;
}

- (void)dealloc {
    [self releaseMediaResources];
}

- (void)releaseMediaResources {
    if (_snapDisplayLink != nil) {
        [_snapDisplayLink invalidate];
        _snapDisplayLink = nil;
    }
    _lastSnapTickTime = 0.0;
    if (_trackingArea != nil) {
        [self removeTrackingArea:_trackingArea];
        _trackingArea = nil;
    }
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    if (_backdropLayer != nil) {
        _backdropLayer.contents = nil;
    }
    if (_mosaicPreviewLayer != nil) {
        _mosaicPreviewLayer.contents = nil;
        _mosaicPreviewLayer.hidden = YES;
    }
    if (_blurPreviewLayer != nil) {
        _blurPreviewLayer.contents = nil;
        _blurPreviewLayer.hidden = YES;
    }
    [_tooltipView hideTooltip];
    [_magnifierView releaseResources];
    [_toolbarView releaseIconResources];
    [CATransaction commit];

    if (_mosaicPreviewImage != NULL) {
        CGImageRelease(_mosaicPreviewImage);
        _mosaicPreviewImage = NULL;
    }
    if (_blurPreviewImage != NULL) {
        CGImageRelease(_blurPreviewImage);
        _blurPreviewImage = NULL;
    }
    if (_backdropImage != NULL) {
        CGImageRelease(_backdropImage);
        _backdropImage = NULL;
    }
    _annotationsView.annotationsRef = nil;
    _annotationsView.draftAnnotationRef = nil;
    _annotations = nil;
    _draftAnnotation = nil;
    _snapRects = nil;
}

static int32_t myss_pin_show_cgimage_on_main(
    CGImageRef cgImg,
    double scale,
    double x,
    double y,
    uint32_t *out_pin_id
);

static NSString *myss_overlay_temp_clip_path(void) {
    static uint64_t sSeq = 1u;
    NSString *home = NSHomeDirectory() ?: @"/tmp";
    NSString *dir = [home stringByAppendingPathComponent:@".cache/myss/clipboard"];
    [[NSFileManager defaultManager] createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];
    unsigned long long ts = (unsigned long long)time(NULL);
    unsigned long long seq = (unsigned long long)(sSeq++);
    return [dir stringByAppendingPathComponent:[NSString stringWithFormat:@"myss-clip-%llu-%llu.png", ts, seq]];
}

static bool myss_overlay_write_cgimage_file(CGImageRef img, double scale, NSURL *url, bool isJpeg) {
    if (img == NULL || url == nil) return false;
    CFStringRef uti = isJpeg ? (__bridge CFStringRef)UTTypeJPEG.identifier : (__bridge CFStringRef)UTTypePNG.identifier;
    CGImageDestinationRef dst = CGImageDestinationCreateWithURL((__bridge CFURLRef)url, uti, 1, NULL);
    if (dst == NULL) return false;
    double s = (scale > 0.0 && isfinite(scale)) ? scale : 1.0;
    double dpi = 72.0 * s;
    NSMutableDictionary *props = [NSMutableDictionary dictionaryWithObjectsAndKeys:
        @(dpi), (__bridge NSString *)kCGImagePropertyDPIWidth,
        @(dpi), (__bridge NSString *)kCGImagePropertyDPIHeight,
        nil];
    if (isJpeg) {
        props[(__bridge NSString *)kCGImageDestinationLossyCompressionQuality] = @(0.92);
    }
    CGImageDestinationAddImage(dst, img, (__bridge CFDictionaryRef)props);
    bool ok = CGImageDestinationFinalize(dst);
    CFRelease(dst);
    return ok;
}

static NSData *myss_overlay_encode_png_data(CGImageRef img, double scale) {
    if (img == NULL) return nil;
    NSMutableData *out = [NSMutableData data];
    CGImageDestinationRef dst = CGImageDestinationCreateWithData(
        (__bridge CFMutableDataRef)out,
        (__bridge CFStringRef)UTTypePNG.identifier,
        1,
        NULL
    );
    if (dst == NULL) return nil;
    double s = (scale > 0.0 && isfinite(scale)) ? scale : 1.0;
    double dpi = 72.0 * s;
    NSDictionary *props = @{
        (__bridge NSString *)kCGImagePropertyDPIWidth: @(dpi),
        (__bridge NSString *)kCGImagePropertyDPIHeight: @(dpi),
    };
    CGImageDestinationAddImage(dst, img, (__bridge CFDictionaryRef)props);
    bool ok = CGImageDestinationFinalize(dst);
    CFRelease(dst);
    return (ok && out.length > 0) ? out : nil;
}

- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)acceptsFirstMouse:(__unused NSEvent *)event { return YES; }

- (void)syncInitialCursorAtPoint:(NSPoint)pt {
    _mousePt = pt;
    _hasMouse = YES;
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    [self updateHoveredSnapAt:_mousePt];
    _hasAnimatedSnap = _hasHoveredSnap;
    _animatedSnapRect = _hoveredSnapRect;
    [self syncVeilLayers];
    [self syncSnapBorderLayer];
    [self syncMagnifier];
    [CATransaction commit];
    [_magnifierView preheatSampleForBackdrop:_backdropImage];
}

/* ---- 144Hz CADisplayLink Auto-Window Snap Glide ---- */

- (void)pauseSnapAnimation {
    if (_snapDisplayLink != nil) {
        _snapDisplayLink.paused = YES;
    }
    _lastSnapTickTime = 0.0;
}

- (void)ensureSnapAnimationRunning {
    if (@available(macOS 14.0, *)) {
        if (_snapDisplayLink == nil) {
            _snapDisplayLink = [self displayLinkWithTarget:self selector:@selector(onSnapDisplayLink:)];
            [_snapDisplayLink addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
        }
        if (_snapDisplayLink.paused) {
            _lastSnapTickTime = 0.0;
            _snapDisplayLink.paused = NO;
        }
    } else {
        _animatedSnapRect = _hoveredSnapRect;
        _hasAnimatedSnap = _hasHoveredSnap;
    }
}

- (void)onSnapDisplayLink:(CADisplayLink *)link {
    if (_hasSelection || _isDraggingSelection || !_hasHoveredSnap || !_hasAnimatedSnap) {
        [self pauseSnapAnimation];
        return;
    }
    CFTimeInterval now = link.timestamp;
    if (now <= 0.0) now = CACurrentMediaTime();
    double dt = (_lastSnapTickTime > 0.0) ? (now - _lastSnapTickTime) : (1.0 / 120.0);
    if (dt < 0.001) dt = 0.001;
    if (dt > 0.05) dt = 0.05;
    _lastSnapTickTime = now;

    /* Critically-damped exponential glide (~110ms settle at 60/120/144Hz, zero overshoot) */
    double alpha = 1.0 - exp(-28.0 * dt);
    CGFloat curMinX = NSMinX(_animatedSnapRect);
    CGFloat curMinY = NSMinY(_animatedSnapRect);
    CGFloat curMaxX = NSMaxX(_animatedSnapRect);
    CGFloat curMaxY = NSMaxY(_animatedSnapRect);

    CGFloat tgtMinX = NSMinX(_hoveredSnapRect);
    CGFloat tgtMinY = NSMinY(_hoveredSnapRect);
    CGFloat tgtMaxX = NSMaxX(_hoveredSnapRect);
    CGFloat tgtMaxY = NSMaxY(_hoveredSnapRect);

    CGFloat nxtMinX = curMinX + (tgtMinX - curMinX) * (CGFloat)alpha;
    CGFloat nxtMinY = curMinY + (tgtMinY - curMinY) * (CGFloat)alpha;
    CGFloat nxtMaxX = curMaxX + (tgtMaxX - curMaxX) * (CGFloat)alpha;
    CGFloat nxtMaxY = curMaxY + (tgtMaxY - curMaxY) * (CGFloat)alpha;

    CGFloat maxDelta = fmax(fmax(fabs(tgtMinX - nxtMinX), fabs(tgtMinY - nxtMinY)),
                            fmax(fabs(tgtMaxX - nxtMaxX), fabs(tgtMaxY - nxtMaxY)));
    if (maxDelta < 0.5) {
        _animatedSnapRect = _hoveredSnapRect;
        [self pauseSnapAnimation];
    } else {
        _animatedSnapRect = NSMakeRect(nxtMinX, nxtMinY, fmax(1.0, nxtMaxX - nxtMinX), fmax(1.0, nxtMaxY - nxtMinY));
    }

    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    [self syncVeilLayers];
    [self syncSnapBorderLayer];
    [CATransaction commit];
}

/* ---- Lazy Real-Time GPU Mosaic & Gaussian Blur Preview ---- */

- (void)ensureMosaicPreviewReady {
    if (_mosaicPreviewImage != NULL || _backdropImage == NULL) return;
    CGFloat bw = self.bounds.size.width;
    CGFloat bh = self.bounds.size.height;
    if (bw < 1.0 || bh < 1.0) return;

    size_t mw = (size_t)fmax(1.0, round(bw / 10.0));
    size_t mh = (size_t)fmax(1.0, round(bh / 10.0));
    CGColorSpaceRef srcCS = CGImageGetColorSpace(_backdropImage);
    CGColorSpaceRef cs = (srcCS != NULL && CGColorSpaceGetModel(srcCS) == kCGColorSpaceModelRGB)
        ? CGColorSpaceRetain(srcCS)
        : CGColorSpaceCreateDeviceRGB();
    if (cs == NULL) return;
    CGBitmapInfo bi = (CGBitmapInfo)kCGImageAlphaNoneSkipLast | kCGBitmapByteOrder32Big;
    CGContextRef ctx = CGBitmapContextCreate(NULL, mw, mh, 8, mw * 4u, cs, bi);
    CGColorSpaceRelease(cs);
    if (ctx == NULL) return;
    CGContextSetInterpolationQuality(ctx, kCGInterpolationLow);
    CGContextDrawImage(ctx, CGRectMake(0.0, 0.0, (CGFloat)mw, (CGFloat)mh), _backdropImage);
    _mosaicPreviewImage = CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    if (_mosaicPreviewImage != NULL) {
        _mosaicPreviewLayer.contents = (__bridge id)_mosaicPreviewImage;
    }
}

- (void)ensureBlurPreviewReady {
    if (_blurPreviewImage != NULL || _backdropImage == NULL) return;
    CGFloat bw = self.bounds.size.width;
    CGFloat bh = self.bounds.size.height;
    if (bw < 1.0 || bh < 1.0) return;

    size_t dw = (size_t)fmax(4.0, round(bw / 6.0));
    size_t dh = (size_t)fmax(4.0, round(bh / 6.0));
    size_t bpr = dw * 4u;
    size_t total = bpr * dh;
    myss_ov_buf_t bufA = {0};
    myss_ov_buf_t bufB = {0};
    if (!myss_ov_buf_alloc(total, &bufA) || !myss_ov_buf_alloc(total, &bufB)) {
        myss_ov_buf_free(&bufA);
        myss_ov_buf_free(&bufB);
        return;
    }
    CGColorSpaceRef srcCS = CGImageGetColorSpace(_backdropImage);
    CGColorSpaceRef cs = (srcCS != NULL && CGColorSpaceGetModel(srcCS) == kCGColorSpaceModelRGB)
        ? CGColorSpaceRetain(srcCS)
        : CGColorSpaceCreateDeviceRGB();
    if (cs == NULL) {
        myss_ov_buf_free(&bufA);
        myss_ov_buf_free(&bufB);
        return;
    }
    CGBitmapInfo bi = (CGBitmapInfo)kCGImageAlphaNoneSkipLast | kCGBitmapByteOrder32Big;
    CGContextRef ctx = CGBitmapContextCreate(bufA.ptr, dw, dh, 8, bpr, cs, bi);
    if (ctx != NULL) {
        CGContextSetInterpolationQuality(ctx, kCGInterpolationLow);
        CGContextDrawImage(ctx, CGRectMake(0.0, 0.0, (CGFloat)dw, (CGFloat)dh), _backdropImage);
        CGContextRelease(ctx);

        vImage_Buffer vA = { .data = bufA.ptr, .height = (vImagePixelCount)dh, .width = (vImagePixelCount)dw, .rowBytes = bpr };
        vImage_Buffer vB = { .data = bufB.ptr, .height = (vImagePixelCount)dh, .width = (vImagePixelCount)dw, .rowBytes = bpr };
        vImage_Error e1 = vImageTentConvolve_ARGB8888(&vA, &vB, NULL, 0, 0, 7u, 7u, NULL, kvImageEdgeExtend);
        if (e1 == kvImageNoError) {
            vImage_Error e2 = vImageTentConvolve_ARGB8888(&vB, &vA, NULL, 0, 0, 7u, 7u, NULL, kvImageEdgeExtend);
            const uint8_t *finalPx = (e2 == kvImageNoError) ? bufA.ptr : bufB.ptr;
            _blurPreviewImage = myss_overlay_cgimage_from_rgba_cs(finalPx, (uint32_t)dw, (uint32_t)dh, true, cs);
        }
    }
    CGColorSpaceRelease(cs);
    myss_ov_buf_free(&bufA);
    myss_ov_buf_free(&bufB);
    if (_blurPreviewImage != NULL) {
        _blurPreviewLayer.contents = (__bridge id)_blurPreviewImage;
    }
}

- (void)syncEffectPreviewLayers {
    CGMutablePathRef mosaicPath = NULL;
    CGMutablePathRef blurPath = NULL;
    for (MyssOverlayAnnotation *ann in _annotations) {
        if (ann.tool == MyssOverlayToolMosaic) {
            NSRect r = myss_norm_rect(ann.startPt, ann.endPt);
            if (r.size.width >= 1.0 && r.size.height >= 1.0) {
                if (mosaicPath == NULL) mosaicPath = CGPathCreateMutable();
                CGPathAddRect(mosaicPath, NULL, r);
            }
        } else if (ann.tool == MyssOverlayToolBlur) {
            NSRect r = myss_norm_rect(ann.startPt, ann.endPt);
            if (r.size.width >= 1.0 && r.size.height >= 1.0) {
                if (blurPath == NULL) blurPath = CGPathCreateMutable();
                CGPathAddRect(blurPath, NULL, r);
            }
        }
    }
    if (_draftAnnotation != nil) {
        NSRect dr = myss_norm_rect(_draftAnnotation.startPt, _draftAnnotation.endPt);
        if (_draftAnnotation.tool == MyssOverlayToolMosaic && dr.size.width >= 1.0 && dr.size.height >= 1.0) {
            if (mosaicPath == NULL) mosaicPath = CGPathCreateMutable();
            CGPathAddRect(mosaicPath, NULL, dr);
        } else if (_draftAnnotation.tool == MyssOverlayToolBlur && dr.size.width >= 1.0 && dr.size.height >= 1.0) {
            if (blurPath == NULL) blurPath = CGPathCreateMutable();
            CGPathAddRect(blurPath, NULL, dr);
        }
    }

    if (mosaicPath != NULL) {
        [self ensureMosaicPreviewReady];
        _mosaicMaskLayer.path = mosaicPath;
        _mosaicPreviewLayer.hidden = (_mosaicPreviewImage == NULL);
        CGPathRelease(mosaicPath);
    } else {
        _mosaicMaskLayer.path = NULL;
        _mosaicPreviewLayer.hidden = YES;
    }

    if (blurPath != NULL) {
        [self ensureBlurPreviewReady];
        _blurMaskLayer.path = blurPath;
        _blurPreviewLayer.hidden = (_blurPreviewImage == NULL);
        CGPathRelease(blurPath);
    } else {
        _blurMaskLayer.path = NULL;
        _blurPreviewLayer.hidden = YES;
    }

    if (_draftAnnotation != nil &&
        (_draftAnnotation.tool == MyssOverlayToolMosaic || _draftAnnotation.tool == MyssOverlayToolBlur)) {
        NSRect dr = myss_norm_rect(_draftAnnotation.startPt, _draftAnnotation.endPt);
        if (dr.size.width >= 1.0 && dr.size.height >= 1.0) {
            CGPathRef bp = CGPathCreateWithRect(dr, NULL);
            _effectDraftBorderLayer.path = bp;
            CGPathRelease(bp);
            _effectDraftBorderLayer.hidden = NO;
        } else {
            _effectDraftBorderLayer.hidden = YES;
        }
    } else {
        _effectDraftBorderLayer.hidden = YES;
    }
}

- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (_trackingArea != nil) {
        [self removeTrackingArea:_trackingArea];
    }
    NSTrackingAreaOptions opts = (NSTrackingMouseMoved |
                                  NSTrackingActiveAlways |
                                  NSTrackingInVisibleRect);
    _trackingArea = [[NSTrackingArea alloc] initWithRect:self.bounds
                                                 options:opts
                                                   owner:self
                                                userInfo:nil];
    [self addTrackingArea:_trackingArea];
}

- (NSRect)clampRectToBounds:(NSRect)r {
    NSRect b = self.bounds;
    if (r.origin.x < 0.0) r.origin.x = 0.0;
    if (r.origin.y < 0.0) r.origin.y = 0.0;
    if (NSMaxX(r) > b.size.width) r.size.width = b.size.width - r.origin.x;
    if (NSMaxY(r) > b.size.height) r.size.height = b.size.height - r.origin.y;
    if (r.size.width < 1.0) r.size.width = 1.0;
    if (r.size.height < 1.0) r.size.height = 1.0;
    return r;
}

- (NSPoint)handlePoint:(MyssOverlayHandle)h forRect:(NSRect)r {
    switch (h) {
        case MyssHandleTopLeft:     return NSMakePoint(NSMinX(r), NSMinY(r));
        case MyssHandleTop:         return NSMakePoint(NSMidX(r), NSMinY(r));
        case MyssHandleTopRight:    return NSMakePoint(NSMaxX(r), NSMinY(r));
        case MyssHandleRight:       return NSMakePoint(NSMaxX(r), NSMidY(r));
        case MyssHandleBottomRight: return NSMakePoint(NSMaxX(r), NSMaxY(r));
        case MyssHandleBottom:      return NSMakePoint(NSMidX(r), NSMaxY(r));
        case MyssHandleBottomLeft:  return NSMakePoint(NSMinX(r), NSMaxY(r));
        case MyssHandleLeft:        return NSMakePoint(NSMinX(r), NSMidY(r));
        default:                    return r.origin;
    }
}

- (MyssOverlayHandle)hitTestHandles:(NSPoint)pt {
    if (!_hasSelection) return MyssHandleNone;
    const CGFloat rad = 8.0;
    MyssOverlayHandle handles[8] = {
        MyssHandleTopLeft, MyssHandleTop, MyssHandleTopRight, MyssHandleRight,
        MyssHandleBottomRight, MyssHandleBottom, MyssHandleBottomLeft, MyssHandleLeft
    };
    for (int i = 0; i < 8; i++) {
        NSPoint hp = [self handlePoint:handles[i] forRect:_selectionRect];
        if (hypot(pt.x - hp.x, pt.y - hp.y) <= rad) {
            return handles[i];
        }
    }
    if (NSPointInRect(pt, _selectionRect)) {
        return MyssHandleBody;
    }
    return MyssHandleNone;
}

/* ---- O(1) GPU Layer Updaters ---- */

- (void)syncVeilLayers {
    BOOL hasCutout = NO;
    NSRect cutout = NSZeroRect;
    if (_hasSelection) {
        hasCutout = YES;
        cutout = _selectionRect;
    } else if (_hasHoveredSnap) {
        hasCutout = YES;
        cutout = _hasAnimatedSnap ? _animatedSnapRect : _hoveredSnapRect;
    }

    if (hasCutout == _lastVeilHasCutout && (!hasCutout || NSEqualRects(cutout, _lastVeilCutout))) {
        return;
    }
    _lastVeilHasCutout = hasCutout;
    _lastVeilCutout = cutout;

    CGFloat W = self.bounds.size.width;
    CGFloat H = self.bounds.size.height;
    if (!hasCutout) {
        _veilTop.frame = CGRectMake(0.0, 0.0, W, H);
        _veilTop.hidden = NO;
        _veilBottom.hidden = YES;
        _veilLeft.hidden = YES;
        _veilRight.hidden = YES;
        return;
    }

    CGFloat s = (CGFloat)_scale;
    CGFloat x0 = floor(fmax(0.0, NSMinX(cutout)) * s) / s;
    CGFloat y0 = floor(fmax(0.0, NSMinY(cutout)) * s) / s;
    CGFloat x1 = ceil(fmin(W, NSMaxX(cutout)) * s) / s;
    CGFloat y1 = ceil(fmin(H, NSMaxY(cutout)) * s) / s;
    if (x1 <= x0 || y1 <= y0) {
        _veilTop.frame = CGRectMake(0.0, 0.0, W, H);
        _veilTop.hidden = NO;
        _veilBottom.hidden = YES;
        _veilLeft.hidden = YES;
        _veilRight.hidden = YES;
        return;
    }

    _veilTop.hidden = (y0 <= 0.0);
    if (!_veilTop.hidden) _veilTop.frame = CGRectMake(0.0, 0.0, W, y0);

    CGFloat botH = H - y1;
    _veilBottom.hidden = (botH <= 0.0);
    if (!_veilBottom.hidden) _veilBottom.frame = CGRectMake(0.0, y1, W, botH);

    CGFloat midH = y1 - y0;
    _veilLeft.hidden = (x0 <= 0.0 || midH <= 0.0);
    if (!_veilLeft.hidden) _veilLeft.frame = CGRectMake(0.0, y0, x0, midH);

    CGFloat rightW = W - x1;
    _veilRight.hidden = (rightW <= 0.0 || midH <= 0.0);
    if (!_veilRight.hidden) _veilRight.frame = CGRectMake(x1, y0, rightW, midH);
}

- (void)syncSnapBorderLayer {
    BOOL show = (!_hasSelection && _hasHoveredSnap);
    NSRect snapDraw = _hasAnimatedSnap ? _animatedSnapRect : _hoveredSnapRect;
    if (show == _lastSnapBorderVisible && (!show || NSEqualRects(snapDraw, _lastSnapBorderRect))) {
        return;
    }
    _lastSnapBorderVisible = show;
    _lastSnapBorderRect = snapDraw;
    _snapBorderLayer.hidden = !show;
    if (show) {
        CGPathRef p = CGPathCreateWithRect(snapDraw, NULL);
        _snapBorderLayer.path = p;
        CGPathRelease(p);
    }
}

- (void)syncSelectionChrome {
    BOOL show = _hasSelection;
    _selectionBorderLayer.hidden = !show;
    for (int i = 0; i < 8; i++) {
        _handleLayers[i].hidden = !show;
    }
    _dimHudView.hidden = !show;

    if (show) {
        CGPathRef p = CGPathCreateWithRect(_selectionRect, NULL);
        _selectionBorderLayer.path = p;
        CGPathRelease(p);

        MyssOverlayHandle handles[8] = {
            MyssHandleTopLeft, MyssHandleTop, MyssHandleTopRight, MyssHandleRight,
            MyssHandleBottomRight, MyssHandleBottom, MyssHandleBottomLeft, MyssHandleLeft
        };
        for (int i = 0; i < 8; i++) {
            NSPoint hp = [self handlePoint:handles[i] forRect:_selectionRect];
            _handleLayers[i].position = CGPointMake(hp.x, hp.y);
        }

        double sx = (self.bounds.size.width > 0.0) ? ((double)_imgW / (double)self.bounds.size.width) : _scale;
        double sy = (self.bounds.size.height > 0.0) ? ((double)_imgH / (double)self.bounds.size.height) : _scale;
        long pw = llround((double)_selectionRect.size.width * sx);
        long ph = llround((double)_selectionRect.size.height * sy);
        [_dimHudView updateWidthPx:pw heightPx:ph forSelection:_selectionRect inBounds:self.bounds];
    }

    /* Hide toolbar & tooltip while dragging selection for locked 120/144 FPS smoothness */
    BOOL showToolbar = (_hasSelection && !_isDraggingSelection &&
                        _selectionRect.size.width >= 4.0 && _selectionRect.size.height >= 4.0);
    _toolbarView.hidden = !showToolbar;
    if (showToolbar) {
        [_toolbarView positionForSelection:_selectionRect inBounds:self.bounds];
    } else {
        _hoveredBarAction = MYSS_BAR_NONE;
        [_toolbarView setHoveredAction:MYSS_BAR_NONE];
        [_tooltipView hideTooltip];
    }
}

- (void)syncAnnotationsViewFrame {
    BOOL hasVector = NO;
    NSRect u = _hasSelection ? NSInsetRect(_selectionRect, -24.0, -24.0) : NSZeroRect;
    for (MyssOverlayAnnotation *ann in _annotations) {
        if (ann.tool == MyssOverlayToolMosaic || ann.tool == MyssOverlayToolBlur) continue;
        hasVector = YES;
        NSRect ar = [ann boundingRect];
        u = NSIsEmptyRect(u) ? ar : NSUnionRect(u, ar);
    }
    if (_draftAnnotation != nil &&
        _draftAnnotation.tool != MyssOverlayToolMosaic &&
        _draftAnnotation.tool != MyssOverlayToolBlur) {
        hasVector = YES;
        NSRect dr = [_draftAnnotation boundingRect];
        u = NSIsEmptyRect(u) ? dr : NSUnionRect(u, dr);
    }
    if (!hasVector) {
        _annotationsView.hidden = YES;
        _annotationsView.frame = NSZeroRect;
        return;
    }
    if (!_annotationsView.hidden && !NSIsEmptyRect(_annotationsView.frame)) {
        u = NSUnionRect(u, _annotationsView.frame);
    }
    NSRect clamped = NSIntersectionRect(NSIntegralRect(u), self.bounds);
    if (clamped.size.width < 1.0 || clamped.size.height < 1.0) {
        _annotationsView.hidden = YES;
        return;
    }
    BOOL frameChanged = !NSEqualRects(_annotationsView.frame, clamped);
    _annotationsView.frame = clamped;
    _annotationsView.hidden = NO;
    if (frameChanged) {
        [_annotationsView setNeedsDisplay:YES];
    }
}

- (void)invalidateAnnotationsInOverlayRect:(NSRect)overlayRect {
    [self syncAnnotationsViewFrame];
    if (_annotationsView.hidden) return;
    NSRect local = NSOffsetRect(overlayRect, -_annotationsView.frame.origin.x, -_annotationsView.frame.origin.y);
    local = NSIntersectionRect(local, _annotationsView.bounds);
    if (local.size.width > 0.0 && local.size.height > 0.0) {
        [_annotationsView setNeedsDisplayInRect:local];
    }
}

- (void)syncMagnifier {
    BOOL overToolbar = (!_toolbarView.hidden && _hasMouse && NSPointInRect(_mousePt, _toolbarView.frame));
    BOOL hideForTool = (_hasSelection && !_isDraggingSelection && _activeTool != MyssOverlayToolSelect);
    if (!_hasMouse || _backdropImage == NULL || hideForTool || overToolbar) {
        _magnifierView.hidden = YES;
        return;
    }
    _magnifierView.hidden = NO;
    [_magnifierView updateWithBackdrop:_backdropImage
                                  imgW:_imgW
                                  imgH:_imgH
                               mousePt:_mousePt
                              inBounds:self.bounds];
}

- (void)syncToolbarHoverAt:(NSPoint)pt {
    if (_toolbarView.hidden) {
        if (_hoveredBarAction != MYSS_BAR_NONE) {
            _hoveredBarAction = MYSS_BAR_NONE;
            [_toolbarView setHoveredAction:MYSS_BAR_NONE];
            [_tooltipView hideTooltip];
        }
        return;
    }
    if (NSPointInRect(pt, _toolbarView.frame)) {
        NSPoint localPt = NSMakePoint(pt.x - _toolbarView.frame.origin.x, pt.y - _toolbarView.frame.origin.y);
        NSRect btnLocal = NSZeroRect;
        int aid = [_toolbarView hitTestActionAtLocalPoint:localPt outButtonRect:&btnLocal];
        if (aid != _hoveredBarAction) {
            _hoveredBarAction = aid;
            [_toolbarView setHoveredAction:aid];
            if (aid != MYSS_BAR_NONE) {
                NSRect btnInOverlay = NSOffsetRect(btnLocal, _toolbarView.frame.origin.x, _toolbarView.frame.origin.y);
                NSString *tip = [_toolbarView tooltipForAction:aid];
                [_tooltipView showText:tip
                         forButtonRect:btnInOverlay
                           toolbarRect:_toolbarView.frame
                              inBounds:self.bounds];
                if (aid == MYSS_BAR_OCR) {
                    /* Head-start persistent Vision worker while pointer hovers OCR icon */
                    myss_mac_vision_worker_prewarm();
                }
            } else {
                [_tooltipView hideTooltip];
            }
        }
    } else if (_hoveredBarAction != MYSS_BAR_NONE) {
        _hoveredBarAction = MYSS_BAR_NONE;
        [_toolbarView setHoveredAction:MYSS_BAR_NONE];
        [_tooltipView hideTooltip];
    }
}

- (void)recomputeCounterNumber {
    NSInteger maxIdx = 0;
    for (MyssOverlayAnnotation *ann in _annotations) {
        if (ann.tool == MyssOverlayToolCounter && ann.counterIndex > maxIdx) {
            maxIdx = ann.counterIndex;
        }
    }
    _nextCounter = maxIdx + 1;
    [_toolbarView setCounterNumber:_nextCounter];
}

- (void)setActiveToolAndSync:(MyssOverlayTool)tool {
    _activeTool = tool;
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    if (_activeTool == MyssOverlayToolMosaic) {
        [self ensureMosaicPreviewReady];
    } else if (_activeTool == MyssOverlayToolBlur) {
        [self ensureBlurPreviewReady];
    }
    [_toolbarView setActiveTool:_activeTool];
    [self syncMagnifier];
    [CATransaction commit];
}

- (void)performUndo {
    if (_annotations.count == 0) return;
    MyssOverlayAnnotation *removed = _annotations.lastObject;
    NSRect dirty = [removed boundingRect];
    [_annotations removeLastObject];
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    [_toolbarView setCanUndo:(_annotations.count > 0)];
    if (removed.tool == MyssOverlayToolCounter) {
        [self recomputeCounterNumber];
    }
    if (removed.tool == MyssOverlayToolMosaic || removed.tool == MyssOverlayToolBlur) {
        [self syncEffectPreviewLayers];
    } else {
        [self invalidateAnnotationsInOverlayRect:dirty];
    }
    [CATransaction commit];
}

- (void)updateHoveredSnapAt:(NSPoint)pt {
    _hasHoveredSnap = NO;
    if (_hasSelection || _snapRects.count == 0) return;
    double bestArea = 1e30;
    NSRect best = NSZeroRect;
    for (NSValue *v in _snapRects) {
        NSRect r = v.rectValue;
        if (NSPointInRect(pt, r)) {
            double area = (double)r.size.width * (double)r.size.height;
            if (area > 0.0 && area < bestArea) {
                bestArea = area;
                best = r;
                _hasHoveredSnap = YES;
            }
        }
    }
    if (_hasHoveredSnap) {
        _hoveredSnapRect = [self clampRectToBounds:best];
    }
}

/* ---- Crop, Render Annotations & Confirm ---- */

- (CGImageRef)copyCroppedAnnotatedCGImage:(uint32_t *)outW height:(uint32_t *)outH {
    if (!_hasSelection || _backdropImage == NULL) return NULL;
    double sx = (self.bounds.size.width > 0.0) ? ((double)_imgW / (double)self.bounds.size.width) : _scale;
    double sy = (self.bounds.size.height > 0.0) ? ((double)_imgH / (double)self.bounds.size.height) : _scale;
    int px0 = (int)floor((double)NSMinX(_selectionRect) * sx);
    int py0 = (int)floor((double)NSMinY(_selectionRect) * sy);
    int px1 = (int)ceil((double)NSMaxX(_selectionRect) * sx);
    int py1 = (int)ceil((double)NSMaxY(_selectionRect) * sy);
    if (px0 < 0) px0 = 0;
    if (py0 < 0) py0 = 0;
    if (px1 > (int)_imgW) px1 = (int)_imgW;
    if (py1 > (int)_imgH) py1 = (int)_imgH;
    if (px1 <= px0 || py1 <= py0) return NULL;

    uint32_t cw = (uint32_t)(px1 - px0);
    uint32_t ch = (uint32_t)(py1 - py0);
    if (outW != NULL) *outW = cw;
    if (outH != NULL) *outH = ch;

    CGRect cropPxRect = CGRectMake((CGFloat)px0, (CGFloat)py0, (CGFloat)cw, (CGFloat)ch);
    CGImageRef croppedImg = CGImageCreateWithImageInRect(_backdropImage, cropPxRect);
    if (croppedImg == NULL) return NULL;
    if (_annotations.count == 0) {
        return croppedImg;
    }

    myss_ov_buf_t cropped = {0};
    bool ok = myss_overlay_cgimage_to_straight_rgba(croppedImg, &cropped);
    CGColorSpaceRef origCS = CGImageGetColorSpace(croppedImg);
    if (origCS != NULL) CGColorSpaceRetain(origCS);
    CGImageRelease(croppedImg);
    if (!ok || cropped.ptr == NULL) {
        if (origCS != NULL) CGColorSpaceRelease(origCS);
        return NULL;
    }

    NSMutableData *cmdData = [NSMutableData data];
    double ox = (double)NSMinX(_selectionRect);
    double oy = (double)NSMinY(_selectionRect);
    for (MyssOverlayAnnotation *ann in _annotations) {
        if (ann.tool == MyssOverlayToolPen) {
            for (NSUInteger i = 1; i < ann.points.count; i++) {
                NSPoint p0 = ann.points[i - 1].pointValue;
                NSPoint p1 = ann.points[i].pointValue;
                double rec[12] = {
                    (double)MYSS_CMD_PEN,
                    p0.x - ox, p0.y - oy, p1.x - ox, p1.y - oy,
                    ann.r, ann.g, ann.b, ann.a, ann.strokeWidth, 0.0, 0.0
                };
                [cmdData appendBytes:rec length:sizeof(rec)];
            }
            continue;
        }
        int ck = 0;
        double ex1 = 0.0;
        switch (ann.tool) {
            case MyssOverlayToolRect:    ck = MYSS_CMD_RECT; break;
            case MyssOverlayToolEllipse: ck = MYSS_CMD_ELLIPSE; break;
            case MyssOverlayToolArrow:   ck = MYSS_CMD_ARROW; break;
            case MyssOverlayToolLine:    ck = MYSS_CMD_LINE; break;
            case MyssOverlayToolMosaic:  ck = MYSS_CMD_MOSAIC; ex1 = 10.0; break;
            case MyssOverlayToolBlur:    ck = MYSS_CMD_BLUR; ex1 = 8.0; break;
            case MyssOverlayToolCounter: ck = MYSS_CMD_COUNTER; ex1 = (double)ann.counterIndex; break;
            default: break;
        }
        if (ck != 0) {
            double rec[12] = {
                (double)ck,
                ann.startPt.x - ox, ann.startPt.y - oy,
                ann.endPt.x - ox, ann.endPt.y - oy,
                ann.r, ann.g, ann.b, ann.a, ann.strokeWidth, ex1, 0.0
            };
            [cmdData appendBytes:rec length:sizeof(rec)];
        }
    }

    CGImageRef finalImg = NULL;
    if (cmdData.length > 0) {
        uint64_t tok = 0u, outLen = 0u;
        uint64_t f64_len = (uint64_t)(cmdData.length / sizeof(double));
        int32_t rc = myss_mac_render_annotations_rgba(
            cropped.ptr, (uint64_t)cropped.len, cw, ch, _scale,
            (const double *)cmdData.bytes, f64_len,
            &tok, &outLen
        );
        myss_ov_buf_free(&cropped);
        if (rc == MYSS_MAC_OK && outLen >= (uint64_t)cw * (uint64_t)ch * 4u) {
            myss_ov_buf_t baked = {0};
            if (myss_ov_buf_alloc((size_t)outLen, &baked)) {
                if (myss_mac_buf_copy(tok, baked.ptr, outLen) == outLen) {
                    finalImg = myss_overlay_cgimage_from_rgba_cs(baked.ptr, cw, ch, true, origCS);
                }
                myss_ov_buf_free(&baked);
            }
            myss_mac_buf_free(tok);
        }
    } else {
        finalImg = myss_overlay_cgimage_from_rgba_cs(cropped.ptr, cw, ch, true, origCS);
        myss_ov_buf_free(&cropped);
    }
    if (origCS != NULL) CGColorSpaceRelease(origCS);
    return finalImg;
}

- (void)finishWithEventKind:(uint32_t)eventKind {
    if (eventKind == MYSS_EVENT_OVERLAY_CANCEL || !_hasSelection || _backdropImage == NULL) {
        myss_close_overlay_on_main();
        (void)myss_mac_event_push(MYSS_EVENT_OVERLAY_CANCEL, 0, 0, 0, 0, 0u, 0u);
        return;
    }

    uint32_t cw = 0u, ch = 0u;
    CGImageRef finalImg = [self copyCroppedAnnotatedCGImage:&cw height:&ch];
    if (finalImg == NULL || cw == 0u || ch == 0u) {
        if (finalImg != NULL) CGImageRelease(finalImg);
        myss_close_overlay_on_main();
        (void)myss_mac_event_push(MYSS_EVENT_OVERLAY_CANCEL, 0, 0, 0, 0, 0u, 0u);
        return;
    }

    double savedScale = _scale;
    int64_t scale_x100 = (int64_t)llround(savedScale * 100.0);
    int32_t csTag = _colorSpaceTag;

    /* Fast native zero-Blood-malloc paths for Pin, Copy, and Save */
    if (eventKind == MYSS_EVENT_OVERLAY_PIN) {
        myss_close_overlay_on_main();
        uint32_t pinId = 0u;
        (void)myss_pin_show_cgimage_on_main(finalImg, savedScale, NAN, NAN, &pinId);
        CGImageRelease(finalImg);
        myss_mac_reclaim_memory();
        return;
    }

    if (eventKind == MYSS_EVENT_OVERLAY_COPY) {
        NSString *clipPath = myss_overlay_temp_clip_path();
        NSData *pngData = myss_overlay_encode_png_data(finalImg, savedScale);
        BOOL copied = NO;
        if (pngData != nil && pngData.length > 0) {
            NSData *pathUtf8 = [clipPath dataUsingEncoding:NSUTF8StringEncoding];
            /* Mode 3 (LazyImagePromise) writes PNG to disk and streams on paste with 0 PNG RAM retained */
            int32_t crc = myss_mac_clipboard_write_smart(
                (const uint8_t *)pngData.bytes,
                (uint64_t)pngData.length,
                (const uint8_t *)pathUtf8.bytes,
                (uint64_t)pathUtf8.length,
                3
            );
            copied = (crc == MYSS_MAC_OK);
        }
        myss_close_overlay_on_main();
        if (copied) {
            NSString *qaTitle = [NSString stringWithFormat:@"MySs %ux%u", cw, ch];
            NSData *qaUtf8 = [qaTitle dataUsingEncoding:NSUTF8StringEncoding];
            (void)myss_mac_quick_access_show_cgimage((void *)finalImg, (const uint8_t *)qaUtf8.bytes, (uint64_t)qaUtf8.length);
            NSData *pathUtf8 = [clipPath dataUsingEncoding:NSUTF8StringEncoding];
            (void)myss_mac_event_push_bytes(
                MYSS_EVENT_OVERLAY_COPIED_META,
                (int64_t)cw, (int64_t)ch, scale_x100, (int64_t)csTag,
                (const uint8_t *)pathUtf8.bytes, (uint64_t)pathUtf8.length
            );
        }
        CGImageRelease(finalImg);
        myss_mac_reclaim_memory();
        return;
    }

    if (eventKind == MYSS_EVENT_OVERLAY_SAVE) {
        myss_close_overlay_on_main();
        NSSavePanel *panel = [NSSavePanel savePanel];
        panel.canCreateDirectories = YES;
        panel.nameFieldStringValue = [NSString stringWithFormat:@"MySs-%ux%u.png", cw, ch];
        panel.allowedContentTypes = @[UTTypePNG, UTTypeJPEG];
        if (@available(macOS 14.0, *)) {
            [NSApp activate];
        } else {
            [NSApp activateIgnoringOtherApps:YES];
        }
        if ([panel runModal] == NSModalResponseOK && panel.URL != nil && panel.URL.isFileURL) {
            NSString *ext = panel.URL.pathExtension.lowercaseString;
            bool isJpeg = ([ext isEqualToString:@"jpg"] || [ext isEqualToString:@"jpeg"]);
            if (myss_overlay_write_cgimage_file(finalImg, savedScale, panel.URL, isJpeg)) {
                NSData *pathUtf8 = [panel.URL.path dataUsingEncoding:NSUTF8StringEncoding];
                (void)myss_mac_event_push_bytes(
                    MYSS_EVENT_OVERLAY_SAVED_META,
                    (int64_t)cw, (int64_t)ch, scale_x100, (int64_t)csTag,
                    (const uint8_t *)pathUtf8.bytes, (uint64_t)pathUtf8.length
                );
            }
        }
        CGImageRelease(finalImg);
        myss_mac_reclaim_memory();
        return;
    }

    /* MYSS_EVENT_OVERLAY_OCR: close overlay immediately (0 ms) and run async warm Vision worker */
    MyssOverlayLang savedLang = _lang;
    myss_close_overlay_on_main();
    const char *ocrToastBody = (savedLang == MyssLangEn)
        ? "Recognizing text..."
        : ((savedLang == MyssLangZhHant) ? "正在辨識文字..." : "正在识字...");
    (void)myss_mac_show_toast(
        (const uint8_t *)"MySs OCR", 8u,
        (const uint8_t *)ocrToastBody, (uint64_t)strlen(ocrToastBody),
        1200u
    );
    int32_t arc = myss_mac_vision_ocr_async_cgimage((void *)finalImg, savedScale, 1);
    CGImageRelease(finalImg);
    if (arc != MYSS_MAC_OK) {
        (void)myss_mac_event_push(MYSS_EVENT_OVERLAY_CANCEL, 0, 0, 0, 0, 0u, 0u);
    }
}

- (void)handleActionBarClick:(int)aid {
    if (aid >= 1 && aid <= 8) {
        MyssOverlayTool chosen = (MyssOverlayTool)aid;
        MyssOverlayTool next = (_activeTool == chosen) ? MyssOverlayToolSelect : chosen;
        [self setActiveToolAndSync:next];
        return;
    }
    if (aid == MYSS_BAR_UNDO)   { [self performUndo]; return; }
    if (aid == MYSS_BAR_PIN)    { [self finishWithEventKind:MYSS_EVENT_OVERLAY_PIN]; return; }
    if (aid == MYSS_BAR_OCR)    { [self finishWithEventKind:MYSS_EVENT_OVERLAY_OCR]; return; }
    if (aid == MYSS_BAR_SAVE)   { [self finishWithEventKind:MYSS_EVENT_OVERLAY_SAVE]; return; }
    if (aid == MYSS_BAR_COPY)   { [self finishWithEventKind:MYSS_EVENT_OVERLAY_COPY]; return; }
    if (aid == MYSS_BAR_CANCEL) { [self finishWithEventKind:MYSS_EVENT_OVERLAY_CANCEL]; return; }
}

/* ---- Input Handling (ZERO full-screen invalidation!) ---- */

- (void)mouseMoved:(NSEvent *)event {
    _mousePt = [self convertPoint:event.locationInWindow fromView:nil];
    _hasMouse = YES;

    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    if (!_hasSelection) {
        BOOL prevHas = _hasHoveredSnap;
        NSRect prevTarget = _hoveredSnapRect;
        [self updateHoveredSnapAt:_mousePt];
        if (_hasHoveredSnap) {
            if (!_hasAnimatedSnap || !prevHas) {
                _animatedSnapRect = _hoveredSnapRect;
                _hasAnimatedSnap = YES;
                [self pauseSnapAnimation];
            } else if (!NSEqualRects(_hoveredSnapRect, prevTarget)) {
                [self ensureSnapAnimationRunning];
            }
        } else {
            _hasAnimatedSnap = NO;
            [self pauseSnapAnimation];
        }
        [self syncVeilLayers];
        [self syncSnapBorderLayer];
    }
    [self syncToolbarHoverAt:_mousePt];
    [self syncMagnifier];
    [CATransaction commit];
}

- (void)mouseDown:(NSEvent *)event {
    NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
    _mousePt = pt;
    _hasMouse = YES;

    /* 1. Action bar click first */
    if (!_toolbarView.hidden && NSPointInRect(pt, _toolbarView.frame)) {
        NSPoint localPt = NSMakePoint(pt.x - _toolbarView.frame.origin.x, pt.y - _toolbarView.frame.origin.y);
        int aid = [_toolbarView hitTestActionAtLocalPoint:localPt outButtonRect:NULL];
        if (aid != MYSS_BAR_NONE) {
            [self handleActionBarClick:aid];
        }
        return;
    }

    /* 2. Double-click inside selection copies immediately */
    if (event.clickCount == 2 && _hasSelection && _activeTool == MyssOverlayToolSelect && NSPointInRect(pt, _selectionRect)) {
        [self finishWithEventKind:MYSS_EVENT_OVERLAY_COPY];
        return;
    }

    /* 3. Start initial selection (ensure snap under cursor is known even on a zero-move first click) */
    if (!_hasSelection) {
        [self pauseSnapAnimation];
        if (!_hasHoveredSnap) {
            [self updateHoveredSnapAt:pt];
        }
        _isDraggingSelection = YES;
        _dragOrigin = pt;
        _activeHandle = MyssHandleNone;
        _selectionRect = NSMakeRect(pt.x, pt.y, 1.0, 1.0);
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        [self syncVeilLayers];
        [self syncSnapBorderLayer];
        [self syncSelectionChrome];
        [self syncMagnifier];
        [CATransaction commit];
        return;
    }

    /* 4. Interactive annotation drawing when a tool is active */
    if (_activeTool != MyssOverlayToolSelect && NSPointInRect(pt, _selectionRect)) {
        MyssOverlayAnnotation *ann = [[MyssOverlayAnnotation alloc] init];
        ann.tool = _activeTool;
        ann.startPt = pt;
        ann.endPt = pt;
        if (_activeTool == MyssOverlayToolPen) {
            [ann.points addObject:[NSValue valueWithPoint:pt]];
        } else if (_activeTool == MyssOverlayToolCounter) {
            ann.counterIndex = _nextCounter++;
            [_annotations addObject:ann];
            [CATransaction begin];
            [CATransaction setDisableActions:YES];
            [_toolbarView setCanUndo:YES];
            [_toolbarView setCounterNumber:_nextCounter];
            [self invalidateAnnotationsInOverlayRect:[ann boundingRect]];
            [CATransaction commit];
            return;
        }
        _draftAnnotation = ann;
        BOOL isGpuEffect = (_activeTool == MyssOverlayToolMosaic || _activeTool == MyssOverlayToolBlur);
        _annotationsView.draftAnnotationRef = isGpuEffect ? nil : _draftAnnotation;
        _draftPrevDirtyRect = [ann boundingRect];
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        if (isGpuEffect) {
            [self syncEffectPreviewLayers];
        } else {
            [self invalidateAnnotationsInOverlayRect:_draftPrevDirtyRect];
        }
        [CATransaction commit];
        return;
    }

    /* 5. Selection resize/move or start a fresh selection outside */
    MyssOverlayHandle h = [self hitTestHandles:pt];
    if (h != MyssHandleNone) {
        _isDraggingSelection = YES;
        _activeHandle = h;
        _dragOrigin = pt;
        _dragStartRect = _selectionRect;
    } else {
        [self pauseSnapAnimation];
        _hasSelection = NO;
        [_annotations removeAllObjects];
        _draftAnnotation = nil;
        _annotationsView.draftAnnotationRef = nil;
        _nextCounter = 1;
        _activeTool = MyssOverlayToolSelect;
        _isDraggingSelection = YES;
        _activeHandle = MyssHandleNone;
        _dragOrigin = pt;
        _selectionRect = NSMakeRect(pt.x, pt.y, 1.0, 1.0);
    }
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    [_toolbarView setActiveTool:_activeTool];
    [_toolbarView setCanUndo:(_annotations.count > 0)];
    [_toolbarView setCounterNumber:_nextCounter];
    [self syncEffectPreviewLayers];
    [self syncAnnotationsViewFrame];
    [self syncVeilLayers];
    [self syncSnapBorderLayer];
    [self syncSelectionChrome];
    [self syncMagnifier];
    [CATransaction commit];
}

- (void)mouseDragged:(NSEvent *)event {
    NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
    _mousePt = pt;
    _hasMouse = YES;

    if (_draftAnnotation != nil) {
        _draftAnnotation.endPt = pt;
        if (_draftAnnotation.tool == MyssOverlayToolMosaic || _draftAnnotation.tool == MyssOverlayToolBlur) {
            [CATransaction begin];
            [CATransaction setDisableActions:YES];
            [self syncEffectPreviewLayers];
            [CATransaction commit];
            return;
        }
        if (_draftAnnotation.tool == MyssOverlayToolPen) {
            [_draftAnnotation.points addObject:[NSValue valueWithPoint:pt]];
        }
        NSRect nowRect = [_draftAnnotation boundingRect];
        NSRect dirty = NSUnionRect(_draftPrevDirtyRect, nowRect);
        _draftPrevDirtyRect = nowRect;
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        [self invalidateAnnotationsInOverlayRect:dirty];
        [CATransaction commit];
        return;
    }

    if (!_isDraggingSelection) return;

    if (_activeHandle == MyssHandleNone) {
        NSRect r = myss_norm_rect(_dragOrigin, pt);
        if (r.size.width >= 3.0 || r.size.height >= 3.0) {
            _hasSelection = YES;
            _selectionRect = [self clampRectToBounds:r];
        }
    } else if (_activeHandle == MyssHandleBody) {
        CGFloat dx = pt.x - _dragOrigin.x;
        CGFloat dy = pt.y - _dragOrigin.y;
        NSRect r = _dragStartRect;
        r.origin.x += dx;
        r.origin.y += dy;
        if (r.origin.x < 0.0) r.origin.x = 0.0;
        if (r.origin.y < 0.0) r.origin.y = 0.0;
        if (NSMaxX(r) > self.bounds.size.width) r.origin.x = self.bounds.size.width - r.size.width;
        if (NSMaxY(r) > self.bounds.size.height) r.origin.y = self.bounds.size.height - r.size.height;
        _selectionRect = r;
    } else {
        CGFloat minX = NSMinX(_dragStartRect);
        CGFloat minY = NSMinY(_dragStartRect);
        CGFloat maxX = NSMaxX(_dragStartRect);
        CGFloat maxY = NSMaxY(_dragStartRect);
        CGFloat dx = pt.x - _dragOrigin.x;
        CGFloat dy = pt.y - _dragOrigin.y;
        const CGFloat minSz = 8.0;

        if (_activeHandle == MyssHandleTopLeft || _activeHandle == MyssHandleLeft || _activeHandle == MyssHandleBottomLeft) {
            minX = fmin(maxX - minSz, fmax(0.0, minX + dx));
        }
        if (_activeHandle == MyssHandleTopRight || _activeHandle == MyssHandleRight || _activeHandle == MyssHandleBottomRight) {
            maxX = fmax(minX + minSz, fmin(self.bounds.size.width, maxX + dx));
        }
        if (_activeHandle == MyssHandleTopLeft || _activeHandle == MyssHandleTop || _activeHandle == MyssHandleTopRight) {
            minY = fmin(maxY - minSz, fmax(0.0, minY + dy));
        }
        if (_activeHandle == MyssHandleBottomLeft || _activeHandle == MyssHandleBottom || _activeHandle == MyssHandleBottomRight) {
            maxY = fmax(minY + minSz, fmin(self.bounds.size.height, maxY + dy));
        }
        _selectionRect = NSMakeRect(minX, minY, maxX - minX, maxY - minY);
    }

    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    [self syncVeilLayers];
    [self syncSnapBorderLayer];
    [self syncSelectionChrome];
    if (_annotations.count > 0) {
        [self syncAnnotationsViewFrame];
    }
    [self syncMagnifier];
    [CATransaction commit];
}

- (void)mouseUp:(NSEvent *)event {
    _mousePt = [self convertPoint:event.locationInWindow fromView:nil];
    _hasMouse = YES;

    if (_draftAnnotation != nil) {
        MyssOverlayAnnotation *done = _draftAnnotation;
        _draftAnnotation = nil;
        _annotationsView.draftAnnotationRef = nil;
        [_annotations addObject:done];
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        [_toolbarView setCanUndo:YES];
        if (done.tool == MyssOverlayToolMosaic || done.tool == MyssOverlayToolBlur) {
            [self syncEffectPreviewLayers];
        } else {
            [self invalidateAnnotationsInOverlayRect:NSUnionRect(_draftPrevDirtyRect, [done boundingRect])];
        }
        [CATransaction commit];
        return;
    }

    if (_isDraggingSelection) {
        _isDraggingSelection = NO;
        [self pauseSnapAnimation];
        if (!_hasSelection && _hasHoveredSnap) {
            /* Single click adopts hovered auto-snap window rect */
            _hasSelection = YES;
            _selectionRect = _hoveredSnapRect;
        }
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        [self syncVeilLayers];
        [self syncSnapBorderLayer];
        [self syncSelectionChrome];
        [self syncToolbarHoverAt:_mousePt];
        [self syncMagnifier];
        [CATransaction commit];
    }
}

- (void)rightMouseDown:(NSEvent *)event {
    (void)event;
    [self finishWithEventKind:MYSS_EVENT_OVERLAY_CANCEL];
}

- (void)keyDown:(NSEvent *)event {
    unsigned short keyCode = event.keyCode;
    NSEventModifierFlags mods = event.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
    BOOL cmd = (mods & NSEventModifierFlagCommand) != 0;
    BOOL ctrlOrOpt = (mods & (NSEventModifierFlagControl | NSEventModifierFlagOption)) != 0;
    NSString *chars = event.charactersIgnoringModifiers.lowercaseString ?: @"";

    if (keyCode == 53) { /* Escape */
        [self finishWithEventKind:MYSS_EVENT_OVERLAY_CANCEL];
        return;
    }
    if (keyCode == 36 || keyCode == 76) { /* Return / Keypad Enter */
        [self finishWithEventKind:MYSS_EVENT_OVERLAY_COPY];
        return;
    }
    if (cmd && [chars isEqualToString:@"c"]) {
        [self finishWithEventKind:MYSS_EVENT_OVERLAY_COPY];
        return;
    }
    if (cmd && [chars isEqualToString:@"s"]) {
        [self finishWithEventKind:MYSS_EVENT_OVERLAY_SAVE];
        return;
    }
    if (cmd && [chars isEqualToString:@"z"]) {
        [self performUndo];
        return;
    }
    if (!cmd && !ctrlOrOpt) {
        /* Confirm / Export / Exit shortcuts */
        if ([chars isEqualToString:@"p"]) { [self finishWithEventKind:MYSS_EVENT_OVERLAY_PIN]; return; }
        if ([chars isEqualToString:@"o"]) { [self finishWithEventKind:MYSS_EVENT_OVERLAY_OCR]; return; }
        if ([chars isEqualToString:@"c"]) { [self finishWithEventKind:MYSS_EVENT_OVERLAY_COPY]; return; }
        if ([chars isEqualToString:@"s"]) { [self finishWithEventKind:MYSS_EVENT_OVERLAY_SAVE]; return; }
        if ([chars isEqualToString:@"q"]) { [self finishWithEventKind:MYSS_EVENT_OVERLAY_CANCEL]; return; }

        /* Numeric + MSnip letter tool shortcuts */
        if ([chars isEqualToString:@"0"]) { [self setActiveToolAndSync:MyssOverlayToolSelect];  return; }
        if ([chars isEqualToString:@"1"] || [chars isEqualToString:@"r"]) { [self setActiveToolAndSync:MyssOverlayToolRect];    return; }
        if ([chars isEqualToString:@"2"]) { [self setActiveToolAndSync:MyssOverlayToolEllipse]; return; }
        if ([chars isEqualToString:@"3"] || [chars isEqualToString:@"a"]) { [self setActiveToolAndSync:MyssOverlayToolArrow];   return; }
        if ([chars isEqualToString:@"4"]) { [self setActiveToolAndSync:MyssOverlayToolLine];    return; }
        if ([chars isEqualToString:@"5"] || [chars isEqualToString:@"d"]) { [self setActiveToolAndSync:MyssOverlayToolPen];     return; }
        if ([chars isEqualToString:@"6"] || [chars isEqualToString:@"m"]) { [self setActiveToolAndSync:MyssOverlayToolMosaic];  return; }
        if ([chars isEqualToString:@"7"]) { [self setActiveToolAndSync:MyssOverlayToolBlur];    return; }
        if ([chars isEqualToString:@"8"] || [chars isEqualToString:@"n"]) { [self setActiveToolAndSync:MyssOverlayToolCounter]; return; }
    }
}

@end

/* ---- C Overlay Entrypoints ---- */

int32_t myss_mac_overlay_begin_cgimage(
    void *cgimage_ptr,
    double scale,
    int32_t color_space,
    const double *snap_rects_f64,
    uint64_t snap_f64_len,
    const uint8_t *lang_tag,
    uint64_t lang_len
) {
    if (cgimage_ptr == NULL || (snap_f64_len % 4u) != 0u ||
        (snap_f64_len > 0u && snap_rects_f64 == NULL)) {
        return MYSS_MAC_ERR_INVALID_ARG;
    }
    CGImageRef rawImg = (CGImageRef)cgimage_ptr;
    size_t w = CGImageGetWidth(rawImg);
    size_t h = CGImageGetHeight(rawImg);
    if (w == 0 || h == 0 || w > 32768u || h > 32768u) {
        return MYSS_MAC_ERR_INVALID_ARG;
    }

    @autoreleasepool {
        if (NSApp == nil) {
            return MYSS_MAC_ERR_NO_APP;
        }
        CGImageRef img = CGImageRetain(rawImg);
        MyssOverlayLang lang = myss_overlay_parse_lang(lang_tag, lang_len);

        NSMutableArray<NSValue *> *snaps = [NSMutableArray arrayWithCapacity:(NSUInteger)(snap_f64_len / 4u)];
        uint64_t n_snaps = snap_f64_len / 4u;
        for (uint64_t i = 0u; i < n_snaps; i++) {
            const double *q = snap_rects_f64 + (i * 4u);
            NSRect sr = NSMakeRect((CGFloat)q[0], (CGFloat)q[1], (CGFloat)q[2], (CGFloat)q[3]);
            [snaps addObject:[NSValue valueWithRect:sr]];
        }

        __block int32_t rc = MYSS_MAC_OK;
        dispatch_block_t blk = ^{
            @autoreleasepool {
                myss_close_overlay_on_main();
                NSScreen *screen = [NSScreen mainScreen] ?: [NSScreen screens].firstObject;
                if (screen == nil) {
                    rc = MYSS_MAC_ERR_FAILED;
                    return;
                }
                NSRect frame = screen.frame;
                MyssOverlayPanel *panel = [[MyssOverlayPanel alloc]
                    initWithContentRect:frame
                              styleMask:(NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel)
                                backing:NSBackingStoreBuffered
                                  defer:NO];
                if (panel == nil) {
                    rc = MYSS_MAC_ERR_FAILED;
                    return;
                }
                [panel setFrame:frame display:NO];
                NSInteger shieldLv = (NSInteger)CGShieldingWindowLevel();
                NSInteger ssLv = (NSInteger)NSScreenSaverWindowLevel;
                panel.level = (NSWindowLevel)((shieldLv > ssLv) ? shieldLv : ssLv);
                panel.floatingPanel = YES;
                panel.becomesKeyOnlyIfNeeded = NO;
                panel.hidesOnDeactivate = NO;
                panel.opaque = YES;
                panel.backgroundColor = [NSColor blackColor];
                panel.hasShadow = NO;
                panel.releasedWhenClosed = NO;
                panel.acceptsMouseMovedEvents = YES;
                panel.animationBehavior = NSWindowAnimationBehaviorNone;
                panel.collectionBehavior = (NSWindowCollectionBehaviorCanJoinAllSpaces |
                                            NSWindowCollectionBehaviorFullScreenAuxiliary |
                                            NSWindowCollectionBehaviorStationary);

                /* Match panel ColorSpace to backdrop CGImage (zero per-commit ColorSync conversion) */
                CGColorSpaceRef imgCS = CGImageGetColorSpace(img);
                if (imgCS != NULL && CGColorSpaceGetModel(imgCS) == kCGColorSpaceModelRGB) {
                    NSColorSpace *nsCS = [[NSColorSpace alloc] initWithCGColorSpace:imgCS];
                    if (nsCS != nil) {
                        panel.colorSpace = nsCS;
                    }
                }

                /* Latency-critical activity token for locked 120/144 FPS interaction */
                if (g_overlay_activity == nil) {
                    g_overlay_activity = [[NSProcessInfo processInfo]
                        beginActivityWithOptions:(NSActivityUserInitiatedAllowingIdleSystemSleep | NSActivityLatencyCritical)
                                          reason:@"MySs interactive high-refresh screenshot overlay"];
                }

                NSNumber *dispNum = screen.deviceDescription[@"NSScreenNumber"];
                CGRect dispBounds = (dispNum != nil)
                    ? CGDisplayBounds((CGDirectDisplayID)dispNum.unsignedIntValue)
                    : CGRectZero;
                NSMutableArray<NSValue *> *localSnaps = [NSMutableArray arrayWithCapacity:snaps.count];
                for (NSValue *v in snaps) {
                    NSRect r = v.rectValue;
                    r.origin.x -= dispBounds.origin.x;
                    r.origin.y -= dispBounds.origin.y;
                    [localSnaps addObject:[NSValue valueWithRect:r]];
                }

                double effScale = (scale > 0.0 && isfinite(scale)) ? scale : (double)screen.backingScaleFactor;
                MyssOverlayView *view = [[MyssOverlayView alloc]
                    initWithFrame:NSMakeRect(0.0, 0.0, frame.size.width, frame.size.height)
                          cgImage:img
                            scale:effScale
                       colorSpace:color_space
                             lang:lang
                        snapRects:localSnaps];
                panel.contentView = view;
                g_overlay_panel = panel;
                g_overlay_view = view;

                /* Non-activating panel grabs key & first-mouse immediately with zero activation swallow */
                [panel orderFrontRegardless];
                [panel makeKeyAndOrderFront:nil];
                [panel makeFirstResponder:view];

                /* Sync initial cursor & window auto-snap on frame 0 + warm up 1x1 sampler off-thread */
                NSPoint screenPt = [NSEvent mouseLocation];
                NSPoint winPt = [panel convertPointFromScreen:screenPt];
                NSPoint viewPt = [view convertPoint:winPt fromView:nil];
                if (NSPointInRect(viewPt, view.bounds)) {
                    [view syncInitialCursorAtPoint:viewPt];
                }
            }
        };

        if ([NSThread isMainThread]) {
            blk();
        } else {
            dispatch_sync(dispatch_get_main_queue(), blk);
        }
        CGImageRelease(img);
        return rc;
    }
}

int32_t myss_mac_overlay_begin(
    const uint8_t *rgba,
    uint64_t len,
    uint32_t w,
    uint32_t h,
    double scale,
    const double *snap_rects_f64,
    uint64_t snap_f64_len
) {
    if (rgba == NULL || w == 0u || h == 0u || (snap_f64_len % 4u) != 0u ||
        (snap_f64_len > 0u && snap_rects_f64 == NULL)) {
        return MYSS_MAC_ERR_INVALID_ARG;
    }
    uint64_t expected = (uint64_t)w * (uint64_t)h * 4u;
    if (expected > MYSS_MAC_MAX_BUF_BYTES || len < expected) {
        return MYSS_MAC_ERR_INVALID_ARG;
    }
    @autoreleasepool {
        if (NSApp == nil) {
            return MYSS_MAC_ERR_NO_APP;
        }
        CGImageRef img = myss_overlay_cgimage_from_rgba(rgba, w, h, true);
        if (img == NULL) {
            return MYSS_MAC_ERR_FAILED;
        }
        int32_t rc = myss_mac_overlay_begin_cgimage(
            (void *)img,
            scale,
            MYSS_CS_SRGB,
            snap_rects_f64,
            snap_f64_len,
            (const uint8_t *)"zh-Hans",
            7u
        );
        CGImageRelease(img);
        return rc;
    }
}

void myss_mac_overlay_close(void) {
    @autoreleasepool {
        if ([NSThread isMainThread]) {
            myss_close_overlay_on_main();
        } else if (NSApp != nil) {
            dispatch_sync(dispatch_get_main_queue(), ^{
                @autoreleasepool {
                    myss_close_overlay_on_main();
                }
            });
        }
    }
}

/* ---- Offscreen Debug Snapshot of Toolbar + Hover Tooltip Pill ---- */

@interface MyssOverlayPreviewCanvasView : NSView
@end
@implementation MyssOverlayPreviewCanvasView
- (BOOL)isFlipped { return YES; }
@end

static int32_t myss_render_toolbar_snapshot_at_scale(NSString *outPath, MyssOverlayLang lang, CGFloat scale) {
    MyssOverlayToolbarView *toolbar = [[MyssOverlayToolbarView alloc] initWithLang:lang scale:scale];
    MyssOverlayTooltipView *tooltip = [[MyssOverlayTooltipView alloc] initWithScale:scale];

    CGFloat barW = toolbar.frame.size.width;
    CGFloat barH = toolbar.frame.size.height;
    CGFloat canvasW = fmax(580.0, barW + 64.0);
    CGFloat canvasH = 148.0;

    MyssOverlayPreviewCanvasView *canvas = [[MyssOverlayPreviewCanvasView alloc]
        initWithFrame:NSMakeRect(0.0, 0.0, canvasW, canvasH)];
    canvas.wantsLayer = YES;
    canvas.layer.backgroundColor = myss_hex_cgcolor(0x11141Bu, 1.0);
    canvas.layer.contentsScale = scale;

    NSWindow *offscreenWin = [[NSWindow alloc]
        initWithContentRect:NSMakeRect(-10000.0, -10000.0, canvasW, canvasH)
                  styleMask:NSWindowStyleMaskBorderless
                    backing:NSBackingStoreBuffered
                      defer:NO];
    offscreenWin.releasedWhenClosed = NO;
    offscreenWin.contentView = canvas;

    CALayer *card = [CALayer layer];
    card.frame = CGRectMake(16.0, 14.0, canvasW - 32.0, canvasH - 28.0);
    card.cornerRadius = 12.0;
    card.backgroundColor = myss_hex_cgcolor(0x181C26u, 1.0);
    card.borderColor = myss_hex_cgcolor(0xFFFFFFu, 0.10);
    card.borderWidth = 1.0;
    card.zPosition = 0.0;
    [canvas.layer addSublayer:card];

    CALayer *selHint = [CALayer layer];
    selHint.frame = CGRectMake(28.0, 24.0, canvasW - 56.0, 44.0);
    selHint.backgroundColor = myss_hex_cgcolor(0x232B3Cu, 0.55);
    selHint.borderColor = myss_hex_cgcolor(0x338FFAu, 0.85);
    selHint.borderWidth = 1.5;
    selHint.zPosition = 1.0;
    [canvas.layer addSublayer:selHint];

    CGFloat barX = floor((canvasW - barW) * 0.5);
    CGFloat barY = 76.0;
    toolbar.frame = NSMakeRect(barX, barY, barW, barH);
    toolbar.layer.zPosition = 10.0;
    tooltip.layer.zPosition = 20.0;
    [canvas addSubview:toolbar];
    [canvas addSubview:tooltip];

    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    [toolbar setCanUndo:NO];
    [toolbar setActiveTool:MyssOverlayToolArrow];
    [toolbar setHoveredAction:MYSS_BAR_TOOL_MOSAIC];
    NSRect btnLocal = [toolbar buttonRectForAction:MYSS_BAR_TOOL_MOSAIC];
    NSRect btnInCanvas = NSOffsetRect(btnLocal, toolbar.frame.origin.x, toolbar.frame.origin.y);
    [tooltip showText:[toolbar tooltipForAction:MYSS_BAR_TOOL_MOSAIC]
        forButtonRect:btnInCanvas
          toolbarRect:toolbar.frame
             inBounds:canvas.bounds];
    [CATransaction commit];

    [offscreenWin layoutIfNeeded];
    [canvas layoutSubtreeIfNeeded];
    [toolbar displayIfNeeded];
    [tooltip displayIfNeeded];
    [CATransaction flush];

    int32_t rc = MYSS_MAC_ERR_FAILED;
    size_t pxW = (size_t)llround(canvasW * scale);
    size_t pxH = (size_t)llround(canvasH * scale);
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGBitmapInfo bi = (CGBitmapInfo)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big;
    CGContextRef ctx = CGBitmapContextCreate(NULL, pxW, pxH, 8, pxW * 4u, cs, bi);
    if (ctx != NULL) {
        CGContextScaleCTM(ctx, scale, scale);
        CGContextTranslateCTM(ctx, 0.0, canvasH);
        CGContextScaleCTM(ctx, 1.0, -1.0);
        [canvas.layer renderInContext:ctx];

        /* Draw flipped NSView subviews directly into exact device-pixel context for faithful 1x/2x check */
        NSGraphicsContext *nsCtx = [NSGraphicsContext graphicsContextWithCGContext:ctx flipped:YES];
        [NSGraphicsContext saveGraphicsState];
        [NSGraphicsContext setCurrentContext:nsCtx];
        CGContextSaveGState(ctx);
        CGContextTranslateCTM(ctx, toolbar.frame.origin.x, toolbar.frame.origin.y);
        [toolbar drawRect:toolbar.bounds];
        CGContextRestoreGState(ctx);
        CGContextSaveGState(ctx);
        CGContextTranslateCTM(ctx, tooltip.frame.origin.x, tooltip.frame.origin.y);
        [tooltip drawRect:tooltip.bounds];
        CGContextRestoreGState(ctx);
        [NSGraphicsContext restoreGraphicsState];

        CGImageRef snapshot = CGBitmapContextCreateImage(ctx);
        CGContextRelease(ctx);
        if (snapshot != NULL) {
            NSString *parentDir = [outPath stringByDeletingLastPathComponent];
            if (parentDir.length > 0) {
                [[NSFileManager defaultManager] createDirectoryAtPath:parentDir
                                          withIntermediateDirectories:YES
                                                           attributes:nil
                                                                error:nil];
            }
            NSURL *url = [NSURL fileURLWithPath:outPath];
            CFStringRef pngType = (__bridge CFStringRef)UTTypePNG.identifier;
            CGImageDestinationRef dest = CGImageDestinationCreateWithURL((__bridge CFURLRef)url, pngType, 1, NULL);
            if (dest != NULL) {
                CGImageDestinationAddImage(dest, snapshot, NULL);
                if (CGImageDestinationFinalize(dest)) {
                    rc = MYSS_MAC_OK;
                }
                CFRelease(dest);
            }
            CGImageRelease(snapshot);
        }
    }
    if (cs != NULL) CGColorSpaceRelease(cs);

    [toolbar releaseIconResources];
    offscreenWin.contentView = nil;
    [offscreenWin close];
    return rc;
}

int32_t myss_mac_overlay_debug_render_toolbar(
    const uint8_t *out_png_path,
    uint64_t path_len,
    const uint8_t *lang_tag,
    uint64_t lang_len
) {
    if (out_png_path == NULL || path_len == 0u) {
        return MYSS_MAC_ERR_INVALID_ARG;
    }
    @autoreleasepool {
        NSString *outPath = myss_overlay_copy_utf8(out_png_path, path_len);
        if (outPath.length == 0) return MYSS_MAC_ERR_INVALID_ARG;
        MyssOverlayLang lang = myss_overlay_parse_lang(lang_tag, lang_len);

        __block int32_t rc = MYSS_MAC_ERR_FAILED;
        dispatch_block_t blk = ^{
            @autoreleasepool {
                NSApplication *app = [NSApplication sharedApplication];
                [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
                rc = myss_render_toolbar_snapshot_at_scale(outPath, lang, 2.0);
                if (rc == MYSS_MAC_OK && [outPath containsString:@"overlay-toolbar-"]) {
                    NSString *p1x = [outPath stringByReplacingOccurrencesOfString:@"overlay-toolbar-"
                                                                       withString:@"overlay-toolbar-1x-"];
                    (void)myss_render_toolbar_snapshot_at_scale(p1x, lang, 1.0);
                }
            }
        };

        if ([NSThread isMainThread]) {
            blk();
        } else {
            dispatch_sync(dispatch_get_main_queue(), blk);
        }
        return rc;
    }
}

/* ---- Floating Pin Window (Single-CGImageRef, 50% Pin RAM Reduction) ---- */

@class MyssPinPanel;

@interface MyssPinView : NSView {
    CGImageRef _image;
}
@property (nonatomic, weak) MyssPinPanel *pinPanel;
- (instancetype)initWithFrame:(NSRect)frame image:(CGImageRef)image;
- (void)releaseImage;
@end

@interface MyssPinPanel : NSPanel
@property (nonatomic, assign) uint32_t pinId;
@property (nonatomic, assign) uint32_t imgW;
@property (nonatomic, assign) uint32_t imgH;
@property (nonatomic, assign) double imgScale;
@property (nonatomic, assign) NSSize baseSize;
@property (nonatomic, assign) double zoomFactor;
@property (nonatomic, assign) BOOL isDraggingWindow;
@property (nonatomic, assign) BOOL isClickThrough;
@property (nonatomic, strong) MyssPinView *pinView;
- (void)closePinAndNotify;
- (void)applyZoom:(double)newZoom;
- (void)toggleClickThrough;
@end

static NSMutableDictionary<NSNumber *, MyssPinPanel *> *g_pins = nil;
static uint32_t g_next_pin_id = 1u;

@implementation MyssPinView {
    NSPoint _dragMouseStart;
    NSPoint _dragOriginStart;
}

- (instancetype)initWithFrame:(NSRect)frame image:(CGImageRef)image {
    self = [super initWithFrame:frame];
    if (self != nil) {
        self.wantsLayer = YES;
        self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawNever;
        self.layer.actions = myss_no_actions_dict();
        self.layer.contentsGravity = kCAGravityResize;
        self.layer.borderColor = myss_srgb_cgcolor(0.25, 0.58, 0.98, 0.75);
        self.layer.borderWidth = 1.5;
        if (image != NULL) {
            _image = CGImageRetain(image);
            self.layer.contents = (__bridge id)_image;
        }
    }
    return self;
}

- (void)dealloc {
    [self releaseImage];
}

- (void)releaseImage {
    if (self.layer != nil) {
        self.layer.contents = nil;
    }
    if (_image != NULL) {
        CGImageRelease(_image);
        _image = NULL;
    }
}

- (BOOL)acceptsFirstResponder { return YES; }

- (void)mouseDown:(NSEvent *)event {
    MyssPinPanel *p = self.pinPanel;
    if (p == nil) return;
    if (event.clickCount == 2) {
        [p closePinAndNotify];
        return;
    }
    [p makeKeyAndOrderFront:nil];
    p.isDraggingWindow = YES;
    _dragMouseStart = [NSEvent mouseLocation];
    _dragOriginStart = p.frame.origin;
}

- (void)mouseDragged:(NSEvent *)event {
    (void)event;
    MyssPinPanel *p = self.pinPanel;
    if (p == nil || !p.isDraggingWindow) return;
    NSPoint now = [NSEvent mouseLocation];
    NSRect f = p.frame;
    f.origin.x = _dragOriginStart.x + (now.x - _dragMouseStart.x);
    f.origin.y = _dragOriginStart.y + (now.y - _dragMouseStart.y);
    [p setFrame:f display:YES];
}

- (void)mouseUp:(NSEvent *)event {
    (void)event;
    MyssPinPanel *p = self.pinPanel;
    if (p == nil) return;
    p.isDraggingWindow = NO;
    NSRect settled = [p constrainFrameRect:p.frame toScreen:p.screen];
    if (!NSEqualRects(settled, p.frame)) {
        [p setFrame:settled display:YES];
    }
}

- (void)scrollWheel:(NSEvent *)event {
    MyssPinPanel *p = self.pinPanel;
    if (p == nil) return;
    double delta = (double)event.scrollingDeltaY;
    if (fabs(delta) < 0.01) return;
    double factor = (delta > 0.0) ? 1.06 : (1.0 / 1.06);
    [p applyZoom:(p.zoomFactor * factor)];
}

- (void)keyDown:(NSEvent *)event {
    MyssPinPanel *p = self.pinPanel;
    if (p == nil) return;
    if (event.keyCode == 53) { /* Esc */
        [p closePinAndNotify];
        return;
    }
    NSString *chars = event.charactersIgnoringModifiers.lowercaseString ?: @"";
    if ([chars isEqualToString:@"t"]) {
        [p toggleClickThrough];
    }
}

- (void)pushPinEventWithKind:(uint32_t)kind {
    MyssPinPanel *p = self.pinPanel;
    if (p == nil || _image == NULL) return;
    myss_ov_buf_t rgba = {0};
    if (!myss_overlay_cgimage_to_straight_rgba(_image, &rgba) || rgba.ptr == NULL) {
        return;
    }
    uint64_t tok = 0u, outLen = 0u;
    int32_t rc = myss_mac_buf_store_bytes(rgba.ptr, (uint64_t)rgba.len, &tok, &outLen);
    myss_ov_buf_free(&rgba);
    if (rc == MYSS_MAC_OK) {
        (void)myss_mac_event_push(kind, (int64_t)p.pinId, (int64_t)p.imgW,
                                  (int64_t)p.imgH, (int64_t)llround(p.imgScale * 100.0), tok, outLen);
    }
}

- (void)onMenuCopy:(__unused id)sender {
    [self pushPinEventWithKind:MYSS_EVENT_PIN_COPY];
}

- (void)onMenuSave:(__unused id)sender {
    [self pushPinEventWithKind:MYSS_EVENT_PIN_SAVE];
}

- (void)onMenuOcr:(__unused id)sender {
    MyssPinPanel *p = self.pinPanel;
    if (p == nil || _image == NULL) return;
    (void)myss_mac_show_toast((const uint8_t *)"MySs OCR", 8u, (const uint8_t *)"正在识字...", 15u, 1200u);
    (void)myss_mac_vision_ocr_async_cgimage((void *)_image, p.imgScale, 1);
}

- (void)onMenuToggleClickThrough:(__unused id)sender {
    [self.pinPanel toggleClickThrough];
}

- (void)onMenuResetZoom:(__unused id)sender {
    [self.pinPanel applyZoom:1.0];
}

- (void)onMenuClose:(__unused id)sender {
    [self.pinPanel closePinAndNotify];
}

- (NSMenu *)menuForEvent:(__unused NSEvent *)event {
    NSMenu *menu = [[NSMenu alloc] initWithTitle:@"Pin"];
    NSMenuItem *iCopy = [[NSMenuItem alloc] initWithTitle:@"复制图像" action:@selector(onMenuCopy:) keyEquivalent:@""];
    iCopy.target = self;
    [menu addItem:iCopy];

    NSMenuItem *iSave = [[NSMenuItem alloc] initWithTitle:@"保存图像" action:@selector(onMenuSave:) keyEquivalent:@""];
    iSave.target = self;
    [menu addItem:iSave];

    NSMenuItem *iOcr = [[NSMenuItem alloc] initWithTitle:@"截图识字" action:@selector(onMenuOcr:) keyEquivalent:@""];
    iOcr.target = self;
    [menu addItem:iOcr];

    [menu addItem:[NSMenuItem separatorItem]];

    NSMenuItem *iZoom = [[NSMenuItem alloc] initWithTitle:@"重置缩放 (100%)" action:@selector(onMenuResetZoom:) keyEquivalent:@""];
    iZoom.target = self;
    [menu addItem:iZoom];

    NSMenuItem *iGhost = [[NSMenuItem alloc] initWithTitle:@"鼠标穿透" action:@selector(onMenuToggleClickThrough:) keyEquivalent:@""];
    iGhost.target = self;
    iGhost.state = (self.pinPanel != nil && self.pinPanel.isClickThrough) ? NSControlStateValueOn : NSControlStateValueOff;
    [menu addItem:iGhost];

    [menu addItem:[NSMenuItem separatorItem]];

    NSMenuItem *iClose = [[NSMenuItem alloc] initWithTitle:@"关闭贴图" action:@selector(onMenuClose:) keyEquivalent:@""];
    iClose.target = self;
    [menu addItem:iClose];

    return menu;
}

@end

@implementation MyssPinPanel

- (BOOL)canBecomeKeyWindow { return YES; }
- (BOOL)canBecomeMainWindow { return NO; }

/* Unrestricted multi-display dragging (exact MSnip pattern). */
- (NSRect)constrainFrameRect:(NSRect)frameRect toScreen:(NSScreen *)screen {
    if (self.isDraggingWindow) {
        return frameRect;
    }
    return [super constrainFrameRect:frameRect toScreen:screen];
}

- (void)applyZoom:(double)newZoom {
    if (newZoom < 0.25) newZoom = 0.25;
    if (newZoom > 5.0) newZoom = 5.0;
    self.zoomFactor = newZoom;
    NSRect oldFrame = self.frame;
    CGFloat newW = fmax(32.0, self.baseSize.width * (CGFloat)newZoom);
    CGFloat newH = fmax(32.0, self.baseSize.height * (CGFloat)newZoom);
    CGFloat cx = NSMidX(oldFrame);
    CGFloat cy = NSMidY(oldFrame);
    NSRect nextFrame = NSMakeRect(cx - newW * 0.5, cy - newH * 0.5, newW, newH);
    [self setFrame:nextFrame display:YES];
    self.pinView.frame = NSMakeRect(0.0, 0.0, newW, newH);
}

- (void)toggleClickThrough {
    self.isClickThrough = !self.isClickThrough;
    self.ignoresMouseEvents = self.isClickThrough;
    self.alphaValue = self.isClickThrough ? 0.65 : 1.0;
}

- (void)closePinAndNotify {
    uint32_t pid = self.pinId;
    [self.pinView releaseImage];
    self.pinView = nil;
    [self orderOut:nil];
    self.contentView = nil;
    if (g_pins != nil) {
        [g_pins removeObjectForKey:@(pid)];
    }
    (void)myss_mac_event_push(MYSS_EVENT_PIN_CLOSED, (int64_t)pid, 0, 0, 0, 0u, 0u);
    myss_mac_reclaim_memory();
}

@end

static int32_t myss_pin_show_cgimage_on_main(
    CGImageRef cgImg,
    double scale,
    double x,
    double y,
    uint32_t *out_pin_id
) {
    if (cgImg == NULL) return MYSS_MAC_ERR_INVALID_ARG;
    uint32_t w = (uint32_t)CGImageGetWidth(cgImg);
    uint32_t h = (uint32_t)CGImageGetHeight(cgImg);
    if (w == 0u || h == 0u) return MYSS_MAC_ERR_INVALID_ARG;

    double s = (scale > 0.0 && isfinite(scale)) ? scale : 2.0;
    CGFloat bw = fmax(16.0, (CGFloat)w / (CGFloat)s);
    CGFloat bh = fmax(16.0, (CGFloat)h / (CGFloat)s);

    NSScreen *screen = [NSScreen mainScreen] ?: [NSScreen screens].firstObject;
    NSRect vis = (screen != nil) ? screen.visibleFrame : NSMakeRect(0.0, 0.0, 1280.0, 800.0);
    BOOL autoCenter = (isnan(x) || isnan(y));
    CGFloat wx = (!autoCenter && isfinite(x)) ? (CGFloat)x : (vis.origin.x + floor((vis.size.width - bw) * 0.5));
    CGFloat wy = (!autoCenter && isfinite(y)) ? (CGFloat)y : (vis.origin.y + floor((vis.size.height - bh) * 0.5));
    NSRect frame = NSMakeRect(wx, wy, bw, bh);

    MyssPinPanel *panel = [[MyssPinPanel alloc]
        initWithContentRect:frame
                  styleMask:(NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    if (panel == nil) return MYSS_MAC_ERR_FAILED;
    [panel setFrame:frame display:NO];
    panel.level = NSFloatingWindowLevel;
    panel.floatingPanel = YES;
    panel.hidesOnDeactivate = NO;
    panel.becomesKeyOnlyIfNeeded = NO;
    panel.opaque = YES;
    panel.backgroundColor = [NSColor blackColor];
    panel.hasShadow = YES;
    panel.releasedWhenClosed = NO;
    panel.animationBehavior = NSWindowAnimationBehaviorNone;
    panel.collectionBehavior = (NSWindowCollectionBehaviorCanJoinAllSpaces |
                                NSWindowCollectionBehaviorFullScreenAuxiliary);

    CGColorSpaceRef imgCS = CGImageGetColorSpace(cgImg);
    if (imgCS != NULL && CGColorSpaceGetModel(imgCS) == kCGColorSpaceModelRGB) {
        NSColorSpace *nsCS = [[NSColorSpace alloc] initWithCGColorSpace:imgCS];
        if (nsCS != nil) panel.colorSpace = nsCS;
    }

    uint32_t pid = g_next_pin_id++;
    if (g_next_pin_id == 0u) g_next_pin_id = 1u;
    panel.pinId = pid;
    panel.imgW = w;
    panel.imgH = h;
    panel.imgScale = s;
    panel.baseSize = NSMakeSize(bw, bh);
    panel.zoomFactor = 1.0;

    MyssPinView *pv = [[MyssPinView alloc] initWithFrame:NSMakeRect(0.0, 0.0, bw, bh) image:cgImg];
    pv.pinPanel = panel;
    panel.pinView = pv;
    panel.contentView = pv;

    if (g_pins == nil) {
        g_pins = [NSMutableDictionary dictionary];
    }
    g_pins[@(pid)] = panel;
    [panel orderFrontRegardless];
    if (out_pin_id != NULL) *out_pin_id = pid;
    return MYSS_MAC_OK;
}

int32_t myss_mac_pin_show(
    const uint8_t *rgba,
    uint64_t len,
    uint32_t w,
    uint32_t h,
    double scale,
    double x,
    double y,
    uint32_t *out_pin_id
) {
    if (rgba == NULL || w == 0u || h == 0u || out_pin_id == NULL) {
        return MYSS_MAC_ERR_INVALID_ARG;
    }
    *out_pin_id = 0u;
    uint64_t expected = (uint64_t)w * (uint64_t)h * 4u;
    if (expected > MYSS_MAC_MAX_BUF_BYTES || len < expected) {
        return MYSS_MAC_ERR_INVALID_ARG;
    }
    @autoreleasepool {
        if (NSApp == nil) {
            return MYSS_MAC_ERR_NO_APP;
        }
        CGImageRef cgImg = myss_overlay_cgimage_from_rgba(rgba, w, h, false);
        if (cgImg == NULL) {
            return MYSS_MAC_ERR_FAILED;
        }

        __block int32_t rc = MYSS_MAC_OK;
        __block uint32_t pid = 0u;

        dispatch_block_t blk = ^{
            @autoreleasepool {
                rc = myss_pin_show_cgimage_on_main(cgImg, scale, x, y, &pid);
            }
        };

        if ([NSThread isMainThread]) {
            blk();
        } else {
            dispatch_sync(dispatch_get_main_queue(), blk);
        }
        CGImageRelease(cgImg);
        *out_pin_id = pid;
        return rc;
    }
}

int32_t myss_mac_pin_close(uint32_t pin_id) {
    @autoreleasepool {
        if (pin_id == 0u) return MYSS_MAC_ERR_INVALID_ARG;
        __block int32_t rc = MYSS_MAC_ERR_NOT_FOUND;
        dispatch_block_t blk = ^{
            MyssPinPanel *p = g_pins[@(pin_id)];
            if (p != nil) {
                [p closePinAndNotify];
                rc = MYSS_MAC_OK;
            }
        };
        if ([NSThread isMainThread]) {
            blk();
        } else if (NSApp != nil) {
            dispatch_sync(dispatch_get_main_queue(), blk);
        }
        return rc;
    }
}

void myss_mac_pin_close_all(void) {
    @autoreleasepool {
        dispatch_block_t blk = ^{
            NSArray<MyssPinPanel *> *all = g_pins.allValues;
            for (MyssPinPanel *p in all) {
                [p closePinAndNotify];
            }
            [g_pins removeAllObjects];
        };
        if ([NSThread isMainThread]) {
            blk();
        } else if (NSApp != nil) {
            dispatch_sync(dispatch_get_main_queue(), blk);
        }
    }
}
