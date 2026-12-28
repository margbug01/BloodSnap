/* macOS Fullscreen GPU Layer-Backed Screenshot Overlay & Single-CGImage Pin Window
 * for BloodSnap (ARC only).
 *
 * Overlay (120/144 FPS zero-lag GPU architecture):
 * - Opaque borderless fullscreen NSPanel at CGShieldingWindowLevel with colorSpace
 *   matched to the backdrop CGImageRef (zero per-commit ColorSync conversion) and
 *   latency-critical NSProcessInfo activity token.
 * - Zero full-screen -drawRect: — BloodSnapOverlayView is a pure CALayer container:
 *     * _backdropLayer: opaque CALayer bound directly to CGImageRef once on open
 *       (no full-screen RGBA copy retained in RAM)
 *     * 4 solid GPU dim veil CALayers framing selection or hovered auto-snap in O(1)
 *     * _annotationsView: lazy transparent NSView invalidated only via
 *       setNeedsDisplayInRect: on annotation edits (never on mouseMoved:)
 *     * _snapBorderLayer / _selectionBorderLayer (CAShapeLayer) + 8 handle CALayers
 *     * _dimHudView: lightweight pill moved via frame only, text updated on size change
 *     * _magnifierView: 150x156pt GPU loupe (15x7 CGImageCreateWithImageInRect +
 *       pre-baked grid CAShapeLayer + crosshair + 2 CATextLayers + O(1) 1x1 pixel sampler)
 *     * _toolbarView: MSnip-aligned Carbon Dark Porcelain bottom toolbar with crisp
 *       SF Symbols, blue Copy CTA ("复制"/"複製"/"Copy"), and floating dark translucent
 *       hover tooltip pill (zh-Hans / zh-Hant / en).
 * - Crops only _selectionRect via CGImageCreateWithImageInRect on confirm, preserves
 *   real Display P3 / sRGB color_space tag, and immediately releases all media + calls
 *   bloodsnap_mac_reclaim_memory().
 *
 * Pin (single-CGImageRef, 50% lower RAM):
 * - Always-on-top non-activating NSPanel retaining ONLY a single CGImageRef on
 *   BloodSnapPinView (no duplicate rgbaData). Right-click Copy/Save/OCR extracts RGBA on
 *   demand and frees the temporary buffer immediately.
 */
#include "bridge.h"
#import "overlay_pills.h"
#import "overlay_confirm.h"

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

#import "capture_session.h"
#import "capture_snap.h"
#import "capture_caliper.h"
#import "capture_window.h"
#import "capture_lines.h"
#import "ui_language.h"
extern void bloodsnap_mac_reclaim_memory(void);

int32_t bloodsnap_mac_overlay_begin_cgimage(
    void *cgimage_ptr,
    double scale,
    int32_t color_space,
    const double *snap_rects_f64,
    uint64_t snap_f64_len,
    const uint8_t *lang_tag,
    uint64_t lang_len
);

int32_t bloodsnap_mac_overlay_debug_render_toolbar(
    const uint8_t *out_png_path,
    uint64_t path_len,
    const uint8_t *lang_tag,
    uint64_t lang_len
);

/* ---- Language & ColorSpace Helpers ---- */

typedef NS_ENUM(NSInteger, BloodSnapOverlayLang) {
    BloodSnapLangZhHans = 0,
    BloodSnapLangZhHant = 1,
    BloodSnapLangEn     = 2,
};

static NSString *bloodsnap_overlay_copy_utf8(const uint8_t *bytes, uint64_t len) {
    if (bytes == NULL || len == 0u || len > BLOODSNAP_MAC_MAX_TEXT_BYTES) return @"";
    NSString *s = [[NSString alloc] initWithBytes:bytes length:(NSUInteger)len encoding:NSUTF8StringEncoding];
    return s ?: @"";
}

static BloodSnapOverlayLang bloodsnap_overlay_parse_lang(const uint8_t *lang_tag, uint64_t lang_len) {
    NSString *tag = [bloodsnap_overlay_copy_utf8(lang_tag, lang_len) lowercaseString];
    if (tag.length == 0) return BloodSnapLangZhHans;
    if ([tag containsString:@"hant"] ||
        [tag containsString:@"-tw"] || [tag containsString:@"_tw"] ||
        [tag containsString:@"-hk"] || [tag containsString:@"_hk"] ||
        [tag containsString:@"-mo"] || [tag containsString:@"_mo"]) {
        return BloodSnapLangZhHant;
    }
    if ([tag hasPrefix:@"en"]) {
        return BloodSnapLangEn;
    }
    return BloodSnapLangZhHans;
}

static int32_t bloodsnap_overlay_detect_colorspace_tag(CGColorSpaceRef cs) {
    if (cs == NULL) return BLOODSNAP_CS_SRGB;
    CFStringRef name = CGColorSpaceGetName(cs);
    if (name != NULL) {
        if (CFEqual(name, kCGColorSpaceDisplayP3)) return BLOODSNAP_CS_DISPLAY_P3;
        if (CFEqual(name, kCGColorSpaceSRGB)) return BLOODSNAP_CS_SRGB;
        NSString *ns = (__bridge NSString *)name;
        if ([ns rangeOfString:@"Display P3" options:NSCaseInsensitiveSearch].location != NSNotFound ||
            [ns rangeOfString:@"DisplayP3" options:NSCaseInsensitiveSearch].location != NSNotFound) {
            return BLOODSNAP_CS_DISPLAY_P3;
        }
        if ([ns rangeOfString:@"sRGB" options:NSCaseInsensitiveSearch].location != NSNotFound) {
            return BLOODSNAP_CS_SRGB;
        }
    }
    CGColorSpaceRef p3 = CGColorSpaceCreateWithName(kCGColorSpaceDisplayP3);
    if (p3 != NULL) {
        BOOL eq = CFEqual(cs, p3);
        CFRelease(p3);
        if (eq) return BLOODSNAP_CS_DISPLAY_P3;
    }
    return BLOODSNAP_CS_SRGB;
}

static CGColorRef bloodsnap_srgb_cgcolor(CGFloat r, CGFloat g, CGFloat b, CGFloat a) {
    /* Use DeviceRGB for UI chrome so CoreGraphics avoids caching 272 KB ColorSync LUTs per display ICC. */
    return [NSColor colorWithDeviceRed:r green:g blue:b alpha:a].CGColor;
}

static CGColorRef bloodsnap_hex_cgcolor(uint32_t rgbHex, CGFloat a) {
    CGFloat r = (CGFloat)((rgbHex >> 16) & 0xFFu) / 255.0;
    CGFloat g = (CGFloat)((rgbHex >> 8) & 0xFFu) / 255.0;
    CGFloat b = (CGFloat)(rgbHex & 0xFFu) / 255.0;
    return bloodsnap_srgb_cgcolor(r, g, b, a);
}

static NSColor *bloodsnap_hex_nscolor(uint32_t rgbHex, CGFloat a) {
    CGFloat r = (CGFloat)((rgbHex >> 16) & 0xFFu) / 255.0;
    CGFloat g = (CGFloat)((rgbHex >> 8) & 0xFFu) / 255.0;
    CGFloat b = (CGFloat)(rgbHex & 0xFFu) / 255.0;
    return [NSColor colorWithDeviceRed:r green:g blue:b alpha:a];
}

static void bloodsnap_draw_crisp_text(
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

#define BLOODSNAP_OV_MMAP_THRESHOLD ((size_t)262144u)

typedef struct {
    uint8_t *ptr;
    size_t len;
    bool is_mmap;
} bloodsnap_ov_buf_t;

static bool bloodsnap_ov_buf_alloc(size_t n, bloodsnap_ov_buf_t *out) {
    out->ptr = NULL;
    out->len = 0;
    out->is_mmap = false;
    if (n == 0) return false;
    if (n >= BLOODSNAP_OV_MMAP_THRESHOLD) {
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

static void bloodsnap_ov_buf_free(bloodsnap_ov_buf_t *b) {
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

static void bloodsnap_ov_munmap_release(void *info, const void *data, size_t size) {
    (void)info;
    if (data != NULL && size > 0) {
        (void)munmap((void *)(uintptr_t)data, size);
    }
}

static void bloodsnap_ov_free_release(void *info, const void *data, size_t size) {
    (void)info;
    (void)size;
    free((void *)(uintptr_t)data);
}

static CGImageRef bloodsnap_overlay_cgimage_from_rgba_cs(
    const uint8_t *rgba,
    uint32_t w,
    uint32_t h,
    bool opaque_backdrop,
    CGColorSpaceRef colorSpace
) {
    if (rgba == NULL || w == 0u || h == 0u) return NULL;
    size_t bpr = (size_t)w * 4u;
    size_t total = bpr * (size_t)h;
    bloodsnap_ov_buf_t copy = {0};
    if (!bloodsnap_ov_buf_alloc(total, &copy)) return NULL;
    memcpy(copy.ptr, rgba, total);
    CGDataProviderRef prov = CGDataProviderCreateWithData(
        NULL,
        copy.ptr,
        total,
        copy.is_mmap ? bloodsnap_ov_munmap_release : bloodsnap_ov_free_release
    );
    if (prov == NULL) {
        bloodsnap_ov_buf_free(&copy);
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

static CGImageRef bloodsnap_overlay_cgimage_from_rgba(
    const uint8_t *rgba,
    uint32_t w,
    uint32_t h,
    bool opaque_backdrop
) {
    return bloodsnap_overlay_cgimage_from_rgba_cs(rgba, w, h, opaque_backdrop, NULL);
}

static bool bloodsnap_overlay_cgimage_to_straight_rgba(
    CGImageRef img,
    bloodsnap_ov_buf_t *out_buf
) {
    if (img == NULL || out_buf == NULL) return false;
    out_buf->ptr = NULL;
    out_buf->len = 0;
    out_buf->is_mmap = false;

    size_t w = CGImageGetWidth(img);
    size_t h = CGImageGetHeight(img);
    if (w == 0 || h == 0 || w > 32768u || h > 32768u) return false;
    uint64_t total64 = (uint64_t)w * (uint64_t)h * 4u;
    if (total64 > BLOODSNAP_MAC_MAX_BUF_BYTES || total64 > (uint64_t)SIZE_MAX) return false;
    size_t total = (size_t)total64;

    bloodsnap_ov_buf_t buf = {0};
    if (!bloodsnap_ov_buf_alloc(total, &buf)) return false;

    CGColorSpaceRef srcCS = CGImageGetColorSpace(img);
    CGColorSpaceRef drawCS = NULL;
    if (srcCS != NULL && CGColorSpaceGetModel(srcCS) == kCGColorSpaceModelRGB) {
        drawCS = CGColorSpaceRetain(srcCS);
    } else {
        drawCS = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        if (drawCS == NULL) drawCS = CGColorSpaceCreateDeviceRGB();
    }
    if (drawCS == NULL) {
        bloodsnap_ov_buf_free(&buf);
        return false;
    }

    CGBitmapInfo bi = (CGBitmapInfo)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big;
    CGContextRef ctx = CGBitmapContextCreate(buf.ptr, w, h, 8, w * 4u, drawCS, bi);
    CGColorSpaceRelease(drawCS);
    if (ctx == NULL) {
        bloodsnap_ov_buf_free(&buf);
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
static NSImage *bloodsnap_cached_sf_symbol(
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

static NSAttributedString *bloodsnap_make_attr_str(NSString *text, NSFont *font, NSColor *color) {
    return [[NSAttributedString alloc] initWithString:(text ?: @"")
                                           attributes:@{
                                               NSFontAttributeName: font,
                                               NSForegroundColorAttributeName: color,
                                           }];
}

static NSDictionary<NSString *, id<CAAction>> *bloodsnap_no_actions_dict(void) {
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

typedef NS_ENUM(NSInteger, BloodSnapOverlayTool) {
    BloodSnapOverlayToolSelect  = 0,
    BloodSnapOverlayToolRect    = 1,
    BloodSnapOverlayToolEllipse = 2,
    BloodSnapOverlayToolArrow   = 3,
    BloodSnapOverlayToolLine    = 4,
    BloodSnapOverlayToolPen     = 5,
    BloodSnapOverlayToolMosaic  = 6,
    BloodSnapOverlayToolBlur    = 7,
    BloodSnapOverlayToolCounter = 8,
    BloodSnapOverlayToolText, BloodSnapOverlayToolHighlight, BloodSnapOverlayToolSpotlight, BloodSnapOverlayToolEraser,
};

typedef NS_ENUM(NSInteger, BloodSnapOverlayHandle) {
    BloodSnapHandleNone        = 0,
    BloodSnapHandleBody        = 1,
    BloodSnapHandleTopLeft     = 2,
    BloodSnapHandleTop         = 3,
    BloodSnapHandleTopRight    = 4,
    BloodSnapHandleRight       = 5,
    BloodSnapHandleBottomRight = 6,
    BloodSnapHandleBottom      = 7,
    BloodSnapHandleBottomLeft  = 8,
    BloodSnapHandleLeft        = 9,
};

enum {
    BLOODSNAP_BAR_NONE         = 0,
    BLOODSNAP_BAR_TOOL_RECT    = 1,
    BLOODSNAP_BAR_TOOL_ELLIPSE = 2,
    BLOODSNAP_BAR_TOOL_ARROW   = 3,
    BLOODSNAP_BAR_TOOL_LINE    = 4,
    BLOODSNAP_BAR_TOOL_PEN     = 5,
    BLOODSNAP_BAR_TOOL_MOSAIC  = 6,
    BLOODSNAP_BAR_TOOL_BLUR    = 7,
    BLOODSNAP_BAR_TOOL_COUNTER = 8,
    BLOODSNAP_BAR_REDO = 90,
    BLOODSNAP_BAR_REDACT, BLOODSNAP_BAR_WATERMARK, BLOODSNAP_BAR_CORNER, BLOODSNAP_BAR_BACKDROP,
    BLOODSNAP_BAR_UNDO         = 100,
    BLOODSNAP_BAR_PIN          = 101,
    BLOODSNAP_BAR_OCR          = 102,
    BLOODSNAP_BAR_SAVE         = 103,
    BLOODSNAP_BAR_COPY         = 104,
    BLOODSNAP_BAR_CANCEL       = 105,
    BLOODSNAP_BAR_LONGSHOT, BLOODSNAP_BAR_RECORD, BLOODSNAP_BAR_FORMULA, BLOODSNAP_BAR_TRANSLATE, BLOODSNAP_BAR_SAVE_AS,
};

static NSRect bloodsnap_norm_rect(NSPoint a, NSPoint b) {
    CGFloat x = (a.x < b.x) ? a.x : b.x;
    CGFloat y = (a.y < b.y) ? a.y : b.y;
    return NSMakeRect(x, y, fabs(b.x - a.x), fabs(b.y - a.y));
}

/* ---- Overlay Annotation Entry ---- */

typedef NS_ENUM(NSInteger, BloodSnapStrokeStyle) { BloodSnapSolid, BloodSnapDashed, BloodSnapFilled };
typedef NS_ENUM(NSInteger, BloodSnapArrowStyle) { BloodSnapClassic, BloodSnapTapered, BloodSnapOpen, BloodSnapDouble };

@interface BloodSnapOverlayAnnotation : NSObject <NSCopying>
@property (nonatomic, copy) NSString *text;
@property (nonatomic) BOOL capsule;
@property (nonatomic) CGFloat textWidth;
@property (nonatomic) BloodSnapStrokeStyle style;
@property (nonatomic) BloodSnapArrowStyle arrow;
@property (nonatomic) NSPoint bend;
@property (nonatomic, readonly) CGFloat fontSize, brushWidth, badgeRadius;
@property (nonatomic, readonly) NSRect geometry;
@property (nonatomic, readonly) NSArray<NSValue *> *handles;
- (BOOL)contains:(NSPoint)p tolerance:(CGFloat)t;
@property (nonatomic, assign) BloodSnapOverlayTool tool;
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

@implementation BloodSnapOverlayAnnotation
- (instancetype)init {
    self = [super init];
    if (self != nil) {
        _points = [NSMutableArray array];
        _strokeWidth = 3;
        _text = @"";
        _r = 1;
        _g = 59./255;
        _b = 48./255;
        _a = 1.0;
    }
    return self;
}

- (instancetype)copyWithZone:(NSZone *)zone {
    BloodSnapOverlayAnnotation *a = [[BloodSnapOverlayAnnotation allocWithZone:zone] init];
    a.tool = _tool; a.startPt = _startPt; a.endPt = _endPt; a.bend = _bend;
    a.points = [_points mutableCopy]; a.counterIndex = _counterIndex;
    a.r = _r; a.g = _g; a.b = _b; a.a = _a;
    a.strokeWidth = _strokeWidth; a.text = _text; a.capsule = _capsule; a.textWidth = _textWidth;
    a.style = _style; a.arrow = _arrow;
    return a;
}

- (CGFloat)fontSize { return fmin(64, fmax(12, round(10 + _strokeWidth * 3))); }
- (CGFloat)badgeRadius { return 9 + _strokeWidth * 1.4; }
- (CGFloat)brushWidth { return _tool == BloodSnapOverlayToolHighlight ? _strokeWidth * 4.2 + 1.4 : _strokeWidth; }
- (NSPoint)midpoint {
    return NSMakePoint((_startPt.x + _endPt.x)/2 + _bend.x, (_startPt.y + _endPt.y)/2 + _bend.y);
}
- (NSPoint)control {
    return NSMakePoint(self.midpoint.x + _bend.x, self.midpoint.y + _bend.y);
}
- (NSRect)geometry {
    if (_tool == BloodSnapOverlayToolText) {
        NSSize s = [_text boundingRectWithSize:NSMakeSize(_textWidth ?: CGFLOAT_MAX,CGFLOAT_MAX)
                                      options:NSStringDrawingUsesLineFragmentOrigin
                                   attributes:@{NSFontAttributeName:[NSFont boldSystemFontOfSize:self.fontSize]}].size;
        return NSMakeRect(_endPt.x, _endPt.y, ceil(s.width) + 16, ceil(s.height) + 8);
    }
    if (_points.count > 0) {
        NSPoint p0 = _points[0].pointValue;
        CGFloat minX = p0.x, minY = p0.y, maxX = p0.x, maxY = p0.y;
        for (NSUInteger i = 1; i < _points.count; i++) {
            NSPoint pi = _points[i].pointValue;
            if (pi.x < minX) minX = pi.x;
            if (pi.y < minY) minY = pi.y;
            if (pi.x > maxX) maxX = pi.x;
            if (pi.y > maxY) maxY = pi.y;
        }
        return NSMakeRect(minX, minY, fmax(1,maxX-minX), fmax(1,maxY-minY));
    }
    return bloodsnap_norm_rect(_startPt, _endPt);
}

- (NSRect)boundingRect {
    CGFloat pad = self.brushWidth + 6;
    NSRect box = self.geometry;
    if (_tool == BloodSnapOverlayToolText) box = NSUnionRect(box, NSMakeRect(_startPt.x,_startPt.y,1,1));
    if (_tool == BloodSnapOverlayToolCounter) pad = self.badgeRadius + 6;
    if (_tool == BloodSnapOverlayToolLine || _tool == BloodSnapOverlayToolArrow) {
        box = NSUnionRect(NSInsetRect(box,-1,-1), NSMakeRect(self.control.x,self.control.y,1,1));
        pad = fmax(18,_strokeWidth * 6);
    }
    return NSInsetRect(box,-pad,-pad);
}

- (NSArray<NSValue *> *)handles {
    if (_tool == BloodSnapOverlayToolLine || _tool == BloodSnapOverlayToolArrow)
        return @[[NSValue valueWithPoint:_startPt],[NSValue valueWithPoint:_endPt],[NSValue valueWithPoint:self.midpoint]];
    if (_tool == BloodSnapOverlayToolCounter) {
        NSPoint tail = NSEqualPoints(_startPt,_endPt) ? NSMakePoint(_startPt.x+self.badgeRadius,_startPt.y) : _endPt;
        return @[[NSValue valueWithPoint:tail]];
    }
    NSRect r = self.geometry;
    return @[[NSValue valueWithPoint:r.origin],[NSValue valueWithPoint:NSMakePoint(NSMaxX(r),NSMinY(r))],
             [NSValue valueWithPoint:NSMakePoint(NSMaxX(r),NSMaxY(r))],[NSValue valueWithPoint:NSMakePoint(NSMinX(r),NSMaxY(r))]];
}

- (CGPathRef)newStrokePath CF_RETURNS_RETAINED {
    CGMutablePathRef path = CGPathCreateMutable();
    CGPathMoveToPoint(path,NULL,_startPt.x,_startPt.y);
    if (_points.count) {
        for (NSValue *v in _points) CGPathAddLineToPoint(path,NULL,v.pointValue.x,v.pointValue.y);
    } else CGPathAddQuadCurveToPoint(path,NULL,self.control.x,self.control.y,_endPt.x,_endPt.y);
    return path;
}

- (BOOL)contains:(NSPoint)p tolerance:(CGFloat)t {
    t += self.brushWidth / 2;
    NSRect r = self.geometry;
    if (!NSPointInRect(p,NSInsetRect(self.boundingRect,-t,-t))) return NO;
    if (_tool == BloodSnapOverlayToolCounter && hypot(p.x-_startPt.x,p.y-_startPt.y)<=self.badgeRadius+t) return YES;
    if (_points.count || _tool == BloodSnapOverlayToolLine || _tool == BloodSnapOverlayToolArrow || _tool == BloodSnapOverlayToolCounter) {
        CGPathRef path = [self newStrokePath];
        CGPathRef stroke = CGPathCreateCopyByStrokingPath(path,NULL,2*t,kCGLineCapRound,kCGLineJoinRound,0);
        BOOL hit = CGPathContainsPoint(stroke,NULL,p,false);
        CGPathRelease(stroke); CGPathRelease(path);
        return hit;
    }
    if (_tool == BloodSnapOverlayToolEllipse) {
        CGFloat d = hypot((p.x-NSMidX(r))*2/fmax(1,r.size.width),(p.y-NSMidY(r))*2/fmax(1,r.size.height));
        return (_style == BloodSnapFilled && d<=1) || fabs(d-1)*fmin(r.size.width,r.size.height)/2<=t;
    }
    if (!NSPointInRect(p,NSInsetRect(r,-t,-t))) return NO;
    return !((_tool == BloodSnapOverlayToolRect && _style!=BloodSnapFilled) || _tool == BloodSnapOverlayToolSpotlight) || !NSPointInRect(p,NSInsetRect(r,t,t));
}
@end

/* ---- Dedicated Lazy Annotations Subview (never invalidated on mouseMoved:) ---- */

@interface BloodSnapOverlayAnnotationsView : NSView
@property (nonatomic, weak) NSArray<BloodSnapOverlayAnnotation *> *annotationsRef;
@property (nonatomic, weak) BloodSnapOverlayAnnotation *draftAnnotationRef;
@property (nonatomic, weak) BloodSnapOverlayAnnotation *selected;
@property (nonatomic) NSRect crop;
@end

@implementation BloodSnapOverlayAnnotationsView

- (instancetype)initWithFrame:(NSRect)frame {
    self = [super initWithFrame:frame];
    if (self != nil) {
        self.wantsLayer = YES;
        self.layer.opaque = NO;
        self.layer.backgroundColor = nil;
        self.layer.actions = bloodsnap_no_actions_dict();
        self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawOnSetNeedsDisplay;
    }
    return self;
}

- (BOOL)isFlipped { return YES; }
- (NSView *)hitTest:(__unused NSPoint)point { return nil; }

- (void)drawAnnotation:(BloodSnapOverlayAnnotation *)ann inContext:(CGContextRef)ctx {
    CGContextSaveGState(ctx);
    CGContextSetRGBStrokeColor(ctx, ann.r, ann.g, ann.b, ann.a);
    CGContextSetRGBFillColor(ctx, ann.r, ann.g, ann.b, ann.a);
    CGContextSetLineWidth(ctx, ann.brushWidth);
    if (ann.style == BloodSnapDashed) {
        CGFloat pattern[] = {ann.strokeWidth*3,ann.strokeWidth*2};
        CGContextSetLineDash(ctx,0,pattern,2);
    }
    CGContextSetLineCap(ctx, kCGLineCapRound);
    CGContextSetLineJoin(ctx, kCGLineJoinRound);

    NSRect r = bloodsnap_norm_rect(ann.startPt, ann.endPt);
    switch (ann.tool) {
        case BloodSnapOverlayToolText: {
            NSRect box = ann.geometry;
            NSColor *ink = [NSColor colorWithSRGBRed:ann.r green:ann.g blue:ann.b alpha:1];
            if (hypot(ann.startPt.x-ann.endPt.x,ann.startPt.y-ann.endPt.y)>10) {
                CGContextMoveToPoint(ctx,ann.startPt.x,ann.startPt.y);
                CGContextAddLineToPoint(ctx,fmax(NSMinX(box),fmin(ann.startPt.x,NSMaxX(box))),fmax(NSMinY(box),fmin(ann.startPt.y,NSMaxY(box))));
                CGContextStrokePath(ctx);
                CGContextFillEllipseInRect(ctx,NSMakeRect(ann.startPt.x-3,ann.startPt.y-3,6,6));
            }
            if (ann.capsule) {
                [ink setFill];
                [[NSBezierPath bezierPathWithRoundedRect:box xRadius:12 yRadius:12] fill];
                ink = ann.r*.3+ann.g*.6+ann.b*.1>.7 ? NSColor.blackColor : NSColor.whiteColor;
            }
            [ann.text drawWithRect:NSInsetRect(box,8,4) options:NSStringDrawingUsesLineFragmentOrigin attributes:@{NSFontAttributeName:[NSFont boldSystemFontOfSize:ann.fontSize],NSForegroundColorAttributeName:ink}];
            break;
        }
        case BloodSnapOverlayToolSpotlight: {
            [NSColor.whiteColor setStroke];
            NSBezierPath *edge = [NSBezierPath bezierPathWithRoundedRect:r xRadius:6 yRadius:6];
            edge.lineWidth = ann.strokeWidth * .5;
            [edge stroke];
            break;
        }
        case BloodSnapOverlayToolRect:
            if (ann.style == BloodSnapFilled) {
                CGContextSetRGBFillColor(ctx,ann.r,ann.g,ann.b,.2);
                CGContextFillRect(ctx,r);
            }
            CGContextStrokeRect(ctx, r);
            break;
        case BloodSnapOverlayToolEllipse:
            if (ann.style == BloodSnapFilled) {
                CGContextSetRGBFillColor(ctx,ann.r,ann.g,ann.b,.2);
                CGContextFillEllipseInRect(ctx,r);
            }
            CGContextStrokeEllipseInRect(ctx, r);
            break;
        case BloodSnapOverlayToolLine:
        case BloodSnapOverlayToolArrow:
        case BloodSnapOverlayToolHighlight:
        case BloodSnapOverlayToolPen: {
            if (ann.tool == BloodSnapOverlayToolHighlight) CGContextSetAlpha(ctx,.4);
            CGPathRef path = [ann newStrokePath];
            CGContextAddPath(ctx,path);
            CGContextStrokePath(ctx);
            CGPathRelease(path);
            if (ann.tool != BloodSnapOverlayToolArrow) break;
            CGContextSetLineDash(ctx,0,NULL,0);
            for (int i=0; i<(ann.arrow==BloodSnapDouble ? 2 : 1); ++i) {
                NSPoint tip = i ? ann.startPt : ann.endPt;
                CGFloat dx=tip.x-ann.control.x, dy=tip.y-ann.control.y;
                CGFloat len=fmin(hypot(dx,dy)*1.5,fmax(12,ann.strokeWidth*4.5));
                CGContextSaveGState(ctx);
                CGContextTranslateCTM(ctx,tip.x,tip.y);
                CGContextRotateCTM(ctx,atan2(dy,dx));
                CGContextMoveToPoint(ctx,-len,-len*.45);
                CGContextAddLineToPoint(ctx,0,0);
                CGContextAddLineToPoint(ctx,-len,len*.45);
                if (ann.arrow==BloodSnapTapered) CGContextAddLineToPoint(ctx,-len*.65,0);
                if (ann.arrow==BloodSnapOpen) CGContextStrokePath(ctx); else CGContextFillPath(ctx);
                CGContextRestoreGState(ctx);
            }
            break;
        }
        case BloodSnapOverlayToolMosaic:
        case BloodSnapOverlayToolBlur:
            /* Redaction layers are composited separately below the vector annotations. */
            break;
        case BloodSnapOverlayToolCounter: {
            CGFloat rad = ann.badgeRadius;
            if (hypot(ann.endPt.x-ann.startPt.x,ann.endPt.y-ann.startPt.y)>rad) {
                BloodSnapOverlayAnnotation *tail = [ann copy];
                tail.tool = BloodSnapOverlayToolArrow;
                [self drawAnnotation:tail inContext:ctx];
            }
            NSRect c = NSMakeRect(ann.startPt.x - rad, ann.startPt.y - rad, rad * 2.0, rad * 2.0);
            CGContextFillEllipseInRect(ctx, c);
            CGContextSetRGBStrokeColor(ctx, 1.0, 1.0, 1.0, 1.0);
            CGContextSetLineWidth(ctx, 1.5);
            CGContextStrokeEllipseInRect(ctx, c);
            NSString *numStr = [NSString stringWithFormat:@"%ld", (long)ann.counterIndex];
            NSDictionary *attrs = @{
                NSFontAttributeName: [NSFont boldSystemFontOfSize:rad],
                NSForegroundColorAttributeName: [NSColor whiteColor],
            };
            NSSize sz = [numStr sizeWithAttributes:attrs];
            [numStr drawAtPoint:NSMakePoint(ann.startPt.x - sz.width * 0.5, ann.startPt.y - sz.height * 0.5)
                 withAttributes:attrs];
            break;
        }
        case BloodSnapOverlayToolEraser:
        case BloodSnapOverlayToolSelect:
            break;
    }
    CGContextRestoreGState(ctx);
}

- (void)drawRect:(NSRect)dirtyRect {
    NSArray<BloodSnapOverlayAnnotation *> *anns = self.annotationsRef;
    BloodSnapOverlayAnnotation *draft = self.draftAnnotationRef;
    if (anns.count == 0 && draft == nil) return;

    CGContextRef ctx = [[NSGraphicsContext currentContext] CGContext];
    if (ctx == NULL) return;

    NSPoint org = self.frame.origin;
    NSRect dirtyInOverlay = NSOffsetRect(dirtyRect, org.x, org.y);
    CGContextSaveGState(ctx);
    CGContextTranslateCTM(ctx, -org.x, -org.y);
    [self drawObjects:anns draft:draft context:ctx dirty:dirtyInOverlay];
    BloodSnapOverlayAnnotation *selected = self.selected;
    if (selected) {
        [NSColor.systemBlueColor setStroke];
        if (selected.handles.count==4) CGContextStrokeRect(ctx,selected.geometry);
        for (NSValue *v in selected.handles) {
            NSPoint p = v.pointValue;
            NSRect dot = NSMakeRect(p.x-4,p.y-4,8,8);
            CGContextSetRGBFillColor(ctx,1,1,1,1);
            CGContextFillEllipseInRect(ctx,dot);
            CGContextStrokeEllipseInRect(ctx,dot);
        }
    }
    CGContextRestoreGState(ctx);
}

- (void)drawObjects:(NSArray<BloodSnapOverlayAnnotation *> *)anns draft:(BloodSnapOverlayAnnotation *)draft context:(CGContextRef)ctx dirty:(NSRect)dirtyInOverlay {
    CGContextSaveGState(ctx);
    CGContextClipToRect(ctx,self.crop);
    CGContextSaveGState(ctx);
    BOOL dim = NO;
    for (BloodSnapOverlayAnnotation *ann in (draft ? [anns arrayByAddingObject:draft] : anns)) {
        if (ann.tool != BloodSnapOverlayToolSpotlight) continue;
        NSRect r = ann.geometry;
        if (r.size.width<3 || r.size.height<3) continue;
        CGFloat radius=fmin(6,fmin(r.size.width,r.size.height)*.2);
        CGPathRef hole=CGPathCreateWithRoundedRect(r,radius,radius,NULL);
        CGContextAddRect(ctx,NSInsetRect(self.crop,-2,-2));
        CGContextAddPath(ctx,hole);
        CGContextEOClip(ctx);
        CGPathRelease(hole);
        dim=YES;
    }
    if (dim) {
        CGContextSetRGBFillColor(ctx,0,0,0,.48);
        CGContextFillRect(ctx,self.crop);
    }
    CGContextRestoreGState(ctx);
    for (BloodSnapOverlayAnnotation *ann in anns) {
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

@interface BloodSnapOverlayDimHudView : NSView {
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

@implementation BloodSnapOverlayDimHudView

- (instancetype)initWithScale:(CGFloat)scale {
    self = [super initWithFrame:NSMakeRect(0, 0, 72, 22)];
    if (self != nil) {
        _scale = (scale >= 1.0) ? scale : 1.0;
        _lastW = -1;
        _lastH = -1;
        _font = [NSFont monospacedSystemFontOfSize:11.5 weight:NSFontWeightMedium];

        self.wantsLayer = YES;
        self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawOnSetNeedsDisplay;
        self.layer.actions = bloodsnap_no_actions_dict();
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
    [bloodsnap_hex_nscolor(0x14171Cu, 0.90) setFill];
    [bg fill];
    CGFloat inset = 0.5 / _scale;
    NSBezierPath *bd = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(b, inset, inset) xRadius:5.5 yRadius:5.5];
    bd.lineWidth = 1.0 / _scale;
    [bloodsnap_hex_nscolor(0xFFFFFFu, 0.16) setStroke];
    [bd stroke];

    if (_attrText != nil) {
        CGFloat tx = (b.size.width - _textSize.width) * 0.5;
        CGFloat ty = (b.size.height - _textSize.height) * 0.5;
        bloodsnap_draw_crisp_text(ctx, _attrText, tx, ty, _scale);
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
        _attrText = bloodsnap_make_attr_str(txt, _font, [NSColor whiteColor]);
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

#import "capture_color.h"
@interface BloodSnapOverlayMagReadoutView : NSView {
    NSFont *_hexFont;
    NSFont *_rgbFont;
    NSAttributedString *_line1;
    NSAttributedString *_line2;
    CGFloat _scale;
}
- (instancetype)initWithFrame:(NSRect)frame scale:(CGFloat)scale;
@property (strong) NSColor *swatch;
@property BOOL relative;
@property BOOL pick;
@property BloodSnapOverlayLang lang;
- (void)setCoordinates:(NSString *)coordinates color:(NSString *)color;
@end

@implementation BloodSnapOverlayMagReadoutView

- (instancetype)initWithFrame:(NSRect)frame scale:(CGFloat)scale {
    self = [super initWithFrame:frame];
    if (self != nil) {
        _scale = (scale >= 1.0) ? scale : 1.0;
        _hexFont = [NSFont monospacedDigitSystemFontOfSize:10.5 weight:NSFontWeightSemibold];
        _rgbFont = [NSFont monospacedDigitSystemFontOfSize:10.5 weight:NSFontWeightBold];
        self.wantsLayer = YES;
        self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawOnSetNeedsDisplay;
        self.layer.actions = bloodsnap_no_actions_dict();
        self.layer.opaque = NO;
        self.layer.backgroundColor = nil;
        self.layer.contentsScale = _scale;
    }
    return self;
}

- (BOOL)isFlipped { return YES; }
- (NSView *)hitTest:(__unused NSPoint)point { return nil; }

- (void)setCoordinates:(NSString *)coordinates color:(NSString *)color {
    _line1 = bloodsnap_make_attr_str(coordinates, _relative ? _rgbFont : _hexFont, _relative ? NSColor.systemBlueColor : NSColor.secondaryLabelColor);
    _line2 = bloodsnap_make_attr_str(color, _rgbFont, NSColor.labelColor);
    [self setNeedsDisplay:YES];
}

- (void)drawRect:(__unused NSRect)dirtyRect {
    CGContextRef ctx = [[NSGraphicsContext currentContext] CGContext];
    if (ctx == NULL) return;
    bloodsnap_draw_crisp_text(ctx, _line1, round((150-_line1.size.width)/2), 3, _scale);
    CGFloat x = round((135-_line2.size.width)/2);
    [_swatch setFill];
    NSRectFill(NSMakeRect(x,19.5,10,10));
    bloodsnap_draw_crisp_text(ctx, _line2, x+15, 18, _scale);
    [NSColor.separatorColor setFill];
    NSRectFillUsingOperation(NSMakeRect(10,35,130,1),NSCompositingOperationSourceOver);
    NSArray *keys = @[_pick ? (_lang == BloodSnapLangEn ? @"Click" : _lang==BloodSnapLangZhHant ? @"左鍵" : @"左键") : @"C", @"Tab", @"I", @"X", @"G", @"O"];
    NSArray *labels = _lang == BloodSnapLangEn ? @[@"Color",@"Format",@"Pick",@"Coord",_relative ? @"Abs" : @"Rel",@"Show"] : _lang==BloodSnapLangZhHant ? @[_pick ? @"吸色" : @"色值",@"格式",@"吸色",@"座標",_relative ? @"絕對" : @"相對",@"顯隱"] : @[_pick ? @"吸色" : @"色值",@"格式",@"吸色",@"坐标",_relative ? @"绝对" : @"相对",@"显隐"];
    for (int i = 0; i < 6; i++) {
        NSAttributedString *key = bloodsnap_make_attr_str(keys[i],[NSFont systemFontOfSize:9.5 weight:NSFontWeightBold],NSColor.labelColor);
        NSAttributedString *label = bloodsnap_make_attr_str(labels[i],[NSFont systemFontOfSize:10 weight:NSFontWeightSemibold],NSColor.secondaryLabelColor);
        NSRect cap = NSMakeRect(i%2 ? 80 : 14,39+15*(i/2),MAX(16,ceil(key.size.width+6)),13.5);
        NSBezierPath *path = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(cap,0.5,0.5) xRadius:3 yRadius:3];
        [NSColor.controlBackgroundColor setFill];
        [NSColor.separatorColor setStroke];
        path.lineWidth = 0.8;
        [path fill]; [path stroke];
        bloodsnap_draw_crisp_text(ctx,key,round(NSMidX(cap)-key.size.width/2),round(NSMidY(cap)-key.size.height/2),_scale);
        bloodsnap_draw_crisp_text(ctx,label,round(NSMaxX(cap)+3.5),round(NSMidY(cap)-label.size.height/2),_scale);
    }
}

@end

/* ---- GPU 15x7 Pixel Magnifier Loupe (150x156pt) ---- */

@interface BloodSnapOverlayMagnifierView : NSView {
    CALayer *_zoomContainerLayer;
    CALayer *_zoomImageLayer;
    CAShapeLayer *_gridLayer;
    CALayer *_crosshairLayer;
    BloodSnapOverlayMagReadoutView *_readoutView;
    CGFloat _scale;

    CGContextRef _sampleCtx;
    uint8_t _samplePixel[4];
    BloodSnapColorFormat _format;
    int _lastPx;
    int _lastPy;
}
- (instancetype)initWithScale:(CGFloat)scale colorSpace:(CGColorSpaceRef)cs;
@property (copy) NSString *colorText;
@property (copy) NSString *coordinateText;
@property (readonly) BloodSnapOverlayMagReadoutView *readoutView;
@property NSPoint reference;
- (void)cycleFormat;
- (void)updateWithBackdrop:(CGImageRef)backdrop
                     imgW:(uint32_t)imgW
                     imgH:(uint32_t)imgH
                  mousePt:(NSPoint)mousePt
                 inBounds:(NSRect)bounds;
- (void)releaseResources;
@end

@implementation BloodSnapOverlayMagnifierView

- (instancetype)initWithScale:(CGFloat)scale colorSpace:(CGColorSpaceRef)cs {
    self = [super initWithFrame:NSMakeRect(0, 0, 150.0, 156.0)];
    if (self != nil) {
        _scale = (scale >= 1.0) ? scale : 1.0;
        _lastPx = -1;
        _lastPy = -1;
        _format = [NSUserDefaults.standardUserDefaults integerForKey:@"BloodSnapColorFormat"] & 3;

        self.wantsLayer = YES;
        self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawNever;
        self.layer.actions = bloodsnap_no_actions_dict();
        self.layer.cornerRadius = 8.0;
        BOOL dark = [[NSApp.effectiveAppearance bestMatchFromAppearancesWithNames:@[NSAppearanceNameDarkAqua,NSAppearanceNameAqua]] isEqual:NSAppearanceNameDarkAqua];
        self.layer.backgroundColor = dark ? bloodsnap_hex_cgcolor(0x1B1F26,245.0/255) : bloodsnap_hex_cgcolor(0xFDFDFF,247.0/255);
        self.layer.borderColor = bloodsnap_hex_cgcolor(dark ? 0xFFFFFF : 0x141F38,41.0/255);
        self.layer.borderWidth = 1.0;
        self.layer.contentsScale = _scale;
        self.layer.shadowColor = bloodsnap_srgb_cgcolor(0.0, 0.0, 0.0, 1.0);
        self.layer.shadowOpacity = 0.22f;
        self.layer.shadowRadius = 8.0;
        self.layer.shadowOffset = CGSizeMake(0.0, 3.0);
        CGPathRef sp = CGPathCreateWithRoundedRect(self.bounds, 8, 8, NULL);
        self.layer.shadowPath = sp;
        CGPathRelease(sp);

        _zoomContainerLayer = [CALayer layer];
        _zoomContainerLayer.actions = bloodsnap_no_actions_dict();
        _zoomContainerLayer.frame = CGRectMake(0, 0, 150, 70);
        _zoomContainerLayer.backgroundColor = bloodsnap_srgb_cgcolor(0.05, 0.06, 0.08, 1.0);
        _zoomContainerLayer.cornerRadius = 8;
        _zoomContainerLayer.maskedCorners = kCALayerMinXMinYCorner | kCALayerMaxXMinYCorner;
        _zoomContainerLayer.masksToBounds = YES;
        _zoomContainerLayer.contentsScale = _scale;
        [self.layer addSublayer:_zoomContainerLayer];

        _zoomImageLayer = [CALayer layer];
        _zoomImageLayer.actions = bloodsnap_no_actions_dict();
        _zoomImageLayer.frame = _zoomContainerLayer.bounds;
        _zoomImageLayer.magnificationFilter = kCAFilterNearest;
        _zoomImageLayer.minificationFilter = kCAFilterNearest;
        _zoomImageLayer.contentsGravity = kCAGravityResize;
        _zoomImageLayer.contentsScale = _scale;
        [_zoomContainerLayer addSublayer:_zoomImageLayer];

        _gridLayer = [CAShapeLayer layer];
        _gridLayer.actions = bloodsnap_no_actions_dict();
        _gridLayer.frame = _zoomContainerLayer.bounds;
        _gridLayer.strokeColor = bloodsnap_srgb_cgcolor(0.5, 0.5, 0.5, 0.28);
        _gridLayer.fillColor = NULL;
        _gridLayer.lineWidth = 0.5;
        _gridLayer.contentsScale = _scale;
        CGMutablePathRef gp = CGPathCreateMutable();
        for (int i = 1; i < 15; i++) {
            CGFloat off = (CGFloat)i * 10.0;
            CGPathMoveToPoint(gp, NULL, off, 0.0);
            CGPathAddLineToPoint(gp, NULL, off, 70.0);
            if (i >= 7) continue;
            CGPathMoveToPoint(gp, NULL, 0.0, off);
            CGPathAddLineToPoint(gp, NULL, 150.0, off);
        }
        CGRect bands[] = {{{70,0},{10,30}},{{70,40},{10,30}},{{0,30},{70,10}},{{80,30},{70,10}}};
        for (int i = 0; i < 4; i++) {
            CALayer *band = [CALayer layer];
            band.frame = bands[i];
            band.backgroundColor = bloodsnap_hex_cgcolor(0x388FFA,0.32);
            [_zoomContainerLayer addSublayer:band];
        }
        _gridLayer.path = gp;
        CGPathRelease(gp);
        [_zoomContainerLayer addSublayer:_gridLayer];

        _crosshairLayer = [CALayer layer];
        _crosshairLayer.actions = bloodsnap_no_actions_dict();
        _crosshairLayer.frame = CGRectMake(70,30,10,10);
        _crosshairLayer.backgroundColor = NULL;
        _crosshairLayer.borderColor = NSColor.whiteColor.CGColor;
        _crosshairLayer.borderWidth = 1;
        CALayer *outline = [CALayer layer];
        outline.frame = CGRectInset(_crosshairLayer.frame,-1.5,-1.5);
        outline.borderColor = bloodsnap_hex_cgcolor(0,0.92);
        outline.borderWidth = 1.5;
        [_zoomContainerLayer addSublayer:outline];
        _crosshairLayer.contentsScale = _scale;
        [_zoomContainerLayer addSublayer:_crosshairLayer];

        _readoutView = [[BloodSnapOverlayMagReadoutView alloc] initWithFrame:NSMakeRect(0, 70, 150, 86) scale:_scale];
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

- (void)cycleFormat {
    _format = (_format + 1) % 4;
    [NSUserDefaults.standardUserDefaults setInteger:_format forKey:@"BloodSnapColorFormat"];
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

    const CGFloat boxW = 150, boxH = 156;
    CGFloat lx = round(mousePt.x + 16);
    CGFloat ly = round(mousePt.y + 18);
    if (lx + boxW > bounds.size.width - 8) lx = round(mousePt.x - boxW - 16);
    if (ly + boxH > bounds.size.height - 8) ly = round(mousePt.y - boxH - 16);
    if (lx < 8.0) lx = 8.0;
    if (ly < 8.0) ly = 8.0;
    self.frame = NSMakeRect(floor(lx), floor(ly), boxW, boxH);

    double sx = (bounds.size.width > 0.0) ? ((double)imgW / (double)bounds.size.width) : (double)_scale;
    double sy = (bounds.size.height > 0.0) ? ((double)imgH / (double)bounds.size.height) : (double)_scale;
    int cx = (int)floor((double)mousePt.x * sx);
    int cy = (int)floor((double)mousePt.y * sy);
    if (cx < 0) cx = 0;
    if (cy < 0) cy = 0;
    if (cx >= (int)imgW) cx = (int)imgW - 1;
    if (cy >= (int)imgH) cy = (int)imgH - 1;

    if (cx != _lastPx || cy != _lastPy) {
        _lastPx = cx;
        _lastPy = cy;

        CGRect region = CGRectIntersection(CGRectMake(cx-7, cy-3, 15, 7), CGRectMake(0,0,imgW,imgH));
        CGImageRef patch = CGImageCreateWithImageInRect(backdrop, region);
        if (patch) {
            _zoomImageLayer.frame = CGRectMake((region.origin.x-cx+7)*10, (region.origin.y-cy+3)*10,
                                               region.size.width*10, region.size.height*10);
            _zoomImageLayer.contents = (__bridge id)patch;
            CGImageRelease(patch);
        }

    }
    if (_sampleCtx != NULL) {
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
        self.colorText = bloodsnap_format_sample(_format, cr,cg,cb);
        _readoutView.swatch = [NSColor colorWithSRGBRed:cr/255.0 green:cg/255.0 blue:cb/255.0 alpha:1];
        BOOL relative = _readoutView.relative;
        if (relative) { cx -= lround(_reference.x*sx); cy -= lround(_reference.y*sy); }
        self.coordinateText = [NSString stringWithFormat:@"%d, %d",cx,cy];
        NSString *prefix = _readoutView.lang == BloodSnapLangEn ? (relative ? @"Rel" : @"Abs") : _readoutView.lang==BloodSnapLangZhHant ? (relative ? @"相對" : @"絕對") : (relative ? @"相对" : @"绝对");
        [_readoutView setCoordinates:[NSString stringWithFormat:@"%@ (%@)",prefix,self.coordinateText] color:self.colorText];
    }
}

@end

/* ---- Crisp Floating Dark Translucent Hover Tooltip Pill (zero CATextLayer blur) ---- */

@interface BloodSnapOverlayTooltipView : NSView {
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

@implementation BloodSnapOverlayTooltipView

- (instancetype)initWithScale:(CGFloat)scale {
    self = [super initWithFrame:NSMakeRect(0, 0, 120.0, 26.0)];
    if (self != nil) {
        _scale = (scale >= 1.0) ? scale : 1.0;
        _font = [NSFont systemFontOfSize:11.5 weight:NSFontWeightMedium];
        _currentText = nil;

        self.wantsLayer = YES;
        self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawOnSetNeedsDisplay;
        self.layer.actions = bloodsnap_no_actions_dict();
        self.layer.opaque = NO;
        self.layer.backgroundColor = nil;
        self.layer.masksToBounds = NO;
        self.layer.contentsScale = _scale;
        self.layer.shadowColor = bloodsnap_srgb_cgcolor(0.0, 0.0, 0.0, 1.0);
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
    [bloodsnap_hex_nscolor(0x1A1F29u, (CGFloat)0xF2 / 255.0) setFill];
    [bg fill];

    CGFloat inset = 0.5 / _scale;
    NSBezierPath *bd = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(b, inset, inset) xRadius:7.0 yRadius:7.0];
    bd.lineWidth = 1.0 / _scale;
    [bloodsnap_hex_nscolor(0xFFFFFFu, (CGFloat)0x29 / 255.0) setStroke];
    [bd stroke];

    if (_attrText != nil) {
        CGFloat tx = (b.size.width - _textSize.width) * 0.5;
        CGFloat ty = (b.size.height - _textSize.height) * 0.5;
        bloodsnap_draw_crisp_text(ctx, _attrText, tx, ty, _scale);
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
        _attrText = bloodsnap_make_attr_str(text, _font, bloodsnap_hex_nscolor(0xF5F7FCu, 1.0));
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
} bloodsnap_toolbar_spec_t;

static const bloodsnap_toolbar_spec_t kBloodSnapToolbarSpecs[] = {
    { BLOODSNAP_BAR_UNDO,         NO, "arrow.uturn.backward",   "撤销 (⌘Z)",                      "還原 (⌘Z)",                       "Undo (⌘Z)" },
    { BLOODSNAP_BAR_REDO, YES, "arrow.uturn.forward", "重做 (⌘⇧Z)", "重做 (⌘⇧Z)", "Redo (⌘⇧Z)" },
    { BLOODSNAP_BAR_TOOL_RECT, NO, "rectangle", "矩形 (R) / 椭圆 (⇧R) / 聚光灯", "矩形 (R) / 橢圓 (⇧R) / 聚光燈", "Rectangle (R) / Ellipse (⇧R) / Spotlight" },
    { BLOODSNAP_BAR_TOOL_PEN, NO, "pencil", "画笔 (D) / 荧光笔 (⇧D) / 直线 (4)", "畫筆 (D) / 螢光筆 (⇧D) / 直線 (4)", "Pen (D) / Highlighter (⇧D) / Line (4)" },
    { BLOODSNAP_BAR_TOOL_ARROW,   NO,  "arrow.up.right",         "箭头指示 (3 / A)",               "箭頭指示 (3 / A)",                "Arrow (3 / A)" },
    { BloodSnapOverlayToolText, NO, "character", "文字 (W) · Shift+回车换行 · 拖出引导线 · 胶囊底 (K)", "文字 (W) · Shift+回車換行 · 拖出引導線 · 膠囊底 (K)", "Text (W) · Shift+Return for newline · Drag for callout · Capsule (K)" },
    { BLOODSNAP_BAR_TOOL_COUNTER, NO, "1.circle", "步骤序号 (7 / N) · 拖出箭头", "步驟序號 (7 / N) · 拖出箭頭", "Steps (7 / N) · Drag for arrow" },
    { BLOODSNAP_BAR_TOOL_MOSAIC, NO, "checkerboard.rectangle", "马赛克 (M) / 毛玻璃 (⇧M)", "馬賽克 (M) / 毛玻璃 (⇧M)", "Mosaic (M) / Blur (⇧M)" },
    { BloodSnapOverlayToolEraser, YES, "eraser", "橡皮擦 (E)", "橡皮擦 (E)", "Eraser (E)" },
    { BLOODSNAP_BAR_LONGSHOT, NO, "bloodsnap.longshot", "滚动长截图", "捲動長截圖", "Scrolling capture" },
    { BLOODSNAP_BAR_RECORD, NO, "video", "选区录屏（⌥ 点击录制 GIF）", "選區錄影（⌥ 點擊錄製 GIF）", "Record selection (⌥ click for GIF)" },
    { BLOODSNAP_BAR_OCR, NO, "text.viewfinder", "提取文字 (T)", "擷取文字 (T)", "Extract text (T)" },
    { BLOODSNAP_BAR_FORMULA, NO, "function", "识别公式文本 (⇧T)", "辨識公式文字 (⇧T)", "Read formula text (⇧T)" },
    { BLOODSNAP_BAR_TRANSLATE, YES, "character.bubble", "原位翻译 (Y) · 双栏 (⌥Y)", "原位翻譯 (Y) · 雙欄 (⌥Y)", "Translate in place (Y) · Compare (⌥Y)" },
    { BLOODSNAP_BAR_PIN,          NO,  "pin",                    "贴到桌面 (P)",                   "貼到桌面 (P)",                    "Pin to desktop (P)" },
    { BLOODSNAP_BAR_SAVE, NO, "square.and.arrow.down", "保存到默认目录 (S)", "儲存至預設目錄 (S)", "Save to default folder (S)" },
    { BLOODSNAP_BAR_SAVE_AS, NO, "chevron.down", "选择目录或另存为… (⌘S)", "選擇目錄或另存為… (⌘S)", "Choose folder or save as… (⌘S)" },
    { BLOODSNAP_BAR_CANCEL,       NO,  "xmark",                  "直接退出截图 (Esc / Q)",         "直接退出截圖 (Esc / Q)",          "Exit capture (Esc / Q)" },
    { BLOODSNAP_BAR_COPY,         NO,  "checkmark",              "复制到剪贴板 (↩ / ⌘C / 双击选区)", "複製到剪貼簿 (↩ / ⌘C / 按兩下選區)", "Copy to clipboard (↩ / ⌘C / double-click)" },
};

enum { BLOODSNAP_TOOLBAR_ITEM_COUNT = (int)(sizeof(kBloodSnapToolbarSpecs) / sizeof(kBloodSnapToolbarSpecs[0])) };

typedef struct {
    int action_id;
    NSRect frame;
} bloodsnap_toolbar_slot_t;

static BloodSnapOverlayTool bloodsnap_group(BloodSnapOverlayTool tool) {
    switch (tool) {
        case BloodSnapOverlayToolSpotlight: case BloodSnapOverlayToolEllipse: return BloodSnapOverlayToolRect;
        case BloodSnapOverlayToolHighlight: case BloodSnapOverlayToolLine: return BloodSnapOverlayToolPen;
        case BloodSnapOverlayToolBlur: return BloodSnapOverlayToolMosaic;
        default: return tool;
    }
}

static BOOL bloodsnap_grouped(int aid) {
    return aid==BLOODSNAP_BAR_TOOL_RECT || aid==BLOODSNAP_BAR_TOOL_PEN || aid==BLOODSNAP_BAR_TOOL_ARROW || aid==BloodSnapOverlayToolText || aid==BLOODSNAP_BAR_TOOL_MOSAIC;
}

@interface BloodSnapOverlayBarSurface : NSView
@property (readonly) BOOL darkSurface;
@end

@implementation BloodSnapOverlayBarSurface
- (BOOL)darkSurface {
    return [[self.effectiveAppearance bestMatchFromAppearancesWithNames:@[NSAppearanceNameAqua,NSAppearanceNameDarkAqua]] isEqual:NSAppearanceNameDarkAqua];
}
- (BOOL)isFlipped { return YES; }
- (void)drawRect:(NSRect)dirtyRect {
    CGContextRef ctx=NSGraphicsContext.currentContext.CGContext;
    bloodsnap_fx_bar_radius(ctx,self.bounds,self.darkSurface,self.bounds.size.height==32 ? 8 : 8.5);
}
@end

@interface BloodSnapOverlayToolbarView : BloodSnapOverlayBarSurface {
    BloodSnapOverlayLang _lang;
    CGFloat _scale;
    BloodSnapOverlayTool _activeTool;
    int _hoveredAction;
    BOOL _canUndo;
    NSInteger _counterBadge;
    BOOL _editingPin;
    NSAttributedString *_copyAttr;
    NSSize _copyTextSz;
    bloodsnap_toolbar_slot_t _slots[BLOODSNAP_TOOLBAR_ITEM_COUNT];
}
- (instancetype)initWithLang:(BloodSnapOverlayLang)lang scale:(CGFloat)scale;
- (void)releaseIconResources;
- (void)setActiveTool:(BloodSnapOverlayTool)tool;
- (void)setHoveredAction:(int)actionId;
@property(nonatomic) BOOL canRedo;
- (void)setCanUndo:(BOOL)canUndo;
- (void)setCounterNumber:(NSInteger)nextCounter;
- (int)hitTestActionAtLocalPoint:(NSPoint)localPt outButtonRect:(NSRect *)outRect;
- (NSRect)buttonRectForAction:(int)actionId;
- (NSString *)tooltipForAction:(int)actionId;
- (void)positionForSelection:(NSRect)selRect inBounds:(NSRect)bounds;
@end

@implementation BloodSnapOverlayToolbarView

- (NSString *)copyButtonLabel {
    switch (_lang) {
        case BloodSnapLangZhHant: return @"複製";
        case BloodSnapLangEn:     return @"Copy";
        case BloodSnapLangZhHans:
        default:             return @"复制";
    }
}

- (void)configureForPin {
    _editingPin=YES;
    _copyAttr=bloodsnap_make_attr_str(_lang==BloodSnapLangEn?@"Done":@"完成",[NSFont systemFontOfSize:12 weight:NSFontWeightMedium],NSColor.whiteColor);
    CGFloat shift=NSMinX([self buttonRectForAction:BLOODSNAP_BAR_CANCEL])-NSMinX([self buttonRectForAction:BLOODSNAP_BAR_LONGSHOT]);
    for (int i=0;i<BLOODSNAP_TOOLBAR_ITEM_COUNT;i++) {
        int action=_slots[i].action_id;
        if (action==BLOODSNAP_BAR_CANCEL || action==BLOODSNAP_BAR_COPY) _slots[i].frame.origin.x-=shift;
        else if (action==BLOODSNAP_BAR_LONGSHOT || action==BLOODSNAP_BAR_RECORD || action==BLOODSNAP_BAR_OCR || action==BLOODSNAP_BAR_FORMULA || action==BLOODSNAP_BAR_TRANSLATE || action==BLOODSNAP_BAR_PIN || action==BLOODSNAP_BAR_SAVE || action==BLOODSNAP_BAR_SAVE_AS) _slots[i].frame=NSZeroRect;
    }
    [self setFrameSize:NSMakeSize(NSWidth(self.frame)-shift,NSHeight(self.frame))];
    [self updateHistoryButtons];
}

- (NSString *)tooltipForAction:(int)actionId {
    if (_editingPin && actionId==BLOODSNAP_BAR_COPY) return bloodsnap_ui(@"更新贴图 (↩)",@"更新貼圖 (↩)",@"Update pin (↩)");
    for (int i = 0; i < BLOODSNAP_TOOLBAR_ITEM_COUNT; i++) {
        if (kBloodSnapToolbarSpecs[i].action_id == actionId) {
            const char *s = NULL;
            switch (_lang) {
                case BloodSnapLangZhHant: s = kBloodSnapToolbarSpecs[i].tip_zh_hant; break;
                case BloodSnapLangEn:     s = kBloodSnapToolbarSpecs[i].tip_en; break;
                case BloodSnapLangZhHans:
                default:             s = kBloodSnapToolbarSpecs[i].tip_zh_hans; break;
            }
            return (s != NULL) ? [NSString stringWithUTF8String:s] : @"";
        }
    }
    return @"";
}

- (instancetype)initWithLang:(BloodSnapOverlayLang)lang scale:(CGFloat)scale {
    self = [super initWithFrame:NSMakeRect(0, 0, 520.0, 36.0)];
    if (self != nil) {
        _lang = lang;
        _scale = (scale >= 1.0) ? scale : 1.0;
        _activeTool = BloodSnapOverlayToolSelect;
        _hoveredAction = BLOODSNAP_BAR_NONE;
        _canUndo = NO;
        _counterBadge = 1;
        memset(_slots, 0, sizeof(_slots));

        const CGFloat barH = 34.0;
        const CGFloat btnH = 26.0;
        const CGFloat iconBtnW = 27.0;
        const CGFloat padX = 4.0;
        const CGFloat padY = (barH - btnH) * 0.5;
        const CGFloat gap = 2.0;
        const CGFloat divAdvance = 9.0;

        NSFont *copyFont = [NSFont systemFontOfSize:12.0 weight:NSFontWeightMedium];
        _copyAttr = bloodsnap_make_attr_str([self copyButtonLabel], copyFont, [NSColor whiteColor]);
        _copyTextSz = [_copyAttr size];
        NSImage *chk = bloodsnap_cached_sf_symbol(@"checkmark", 10.5, NSFontWeightSemibold, [NSColor whiteColor]);
        CGFloat checkW = (chk != nil && chk.size.width > 1.0) ? fmin(13.0, ceil(chk.size.width)) : 11.0;
        CGFloat copyContentW = checkW + 4.0 + ceil(_copyTextSz.width);
        CGFloat copyBtnW = _lang == BloodSnapLangEn ? fmax(62.0, copyContentW + 20.0) : 62;

        CGFloat x = 16;
        for (int i = 0; i < BLOODSNAP_TOOLBAR_ITEM_COUNT; i++) {
            BOOL isCopy = (kBloodSnapToolbarSpecs[i].action_id == BLOODSNAP_BAR_COPY);
            CGFloat w = isCopy ? copyBtnW : bloodsnap_grouped(kBloodSnapToolbarSpecs[i].action_id) ? 36 : iconBtnW;
            _slots[i].action_id = kBloodSnapToolbarSpecs[i].action_id;
            if (_slots[i].action_id==BLOODSNAP_BAR_SAVE) w=24;
            if (_slots[i].action_id==BLOODSNAP_BAR_SAVE_AS) w=13;
            if (isCopy) x+=2;
            _slots[i].frame = NSMakeRect(x,padY+(isCopy?.5:0),w,btnH-(isCopy?1:0));
            x += w;
            if (i + 1 < BLOODSNAP_TOOLBAR_ITEM_COUNT && _slots[i].action_id!=BLOODSNAP_BAR_SAVE) {
                x += kBloodSnapToolbarSpecs[i].divider_after ? divAdvance : gap;
            }
        }
        CGFloat totalW = ceil(x + padX);
        self.frame = NSMakeRect(0.0, 0.0, totalW, barH);

        self.wantsLayer = YES;
        self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawOnSetNeedsDisplay;
        self.layer.actions = bloodsnap_no_actions_dict();
        self.layer.opaque = NO;
        self.layer.backgroundColor = nil;
        self.layer.masksToBounds = NO;
        self.layer.contentsScale = _scale;
        self.layer.shadowColor = bloodsnap_srgb_cgcolor(0.0, 0.0, 0.0, 1.0);
        self.layer.shadowOpacity = 0.46f;
        self.layer.shadowRadius = 11.0;
        self.layer.shadowOffset = CGSizeMake(0.0, 4.0);
        [self updateHistoryButtons];
    }
    return self;
}

- (void)releaseIconResources {
    /* Shared vector SF Symbols live in lightweight template cache; nothing per-instance to leak. */
}

- (BOOL)isFlipped { return YES; }
- (NSView *)hitTest:(__unused NSPoint)point { return nil; }

- (void)drawRect:(__unused NSRect)dirtyRect {
    CGContextRef ctx = [[NSGraphicsContext currentContext] CGContext];
    if (ctx == NULL) return;
    NSRect b = self.bounds;
    [super drawRect:dirtyRect];

    BOOL dark=self.darkSurface;
    CGContextSetFillColorWithColor(ctx,[bloodsnap_fx_color(dark?0x7a8699:0x798395) colorWithAlphaComponent:.55].CGColor);
    for (int x=8;x<=13;x+=5) for (int y=13;y<=22;y+=(y==13?4:5)) CGContextFillEllipseInRect(ctx,CGRectMake(x-1,y-1,2,2));
    NSColor *iconNormalColor = bloodsnap_fx_color(dark?0xf2f5fa:0x141923);
    NSColor *secondary = bloodsnap_fx_color(dark?0xa3afc2:0x515b6d);
    NSColor *iconActiveColor = bloodsnap_fx_color(dark?0x4a96ff:0x0c6ef3);

    for (int i = 0; i < BLOODSNAP_TOOLBAR_ITEM_COUNT; i++) {
        if (i<2 && !_canUndo && !_canRedo) continue;
        int aid = _slots[i].action_id;
        NSRect bf = _slots[i].frame;
        if (NSIsEmptyRect(bf)) continue;
        BOOL isHovered = (_hoveredAction == aid);

        if (aid == BLOODSNAP_BAR_COPY) {
            bloodsnap_draw_copy_button(ctx,bf,dark,isHovered,_copyAttr,_scale);
        } else {
            BOOL isActive = bloodsnap_group(_activeTool)==aid;
            BOOL disabled = (aid==BLOODSNAP_BAR_UNDO && !_canUndo) || (aid==BLOODSNAP_BAR_REDO && !_canRedo);
            BOOL showHover = isHovered && !disabled;
            CGFloat alpha = disabled ? .3 : .96;

            if (isActive) {
                bloodsnap_fx_round(ctx,bf,5.5,[bloodsnap_fx_color(dark?0x4790ff:0x0c6ef3) colorWithAlphaComponent:(dark?51:33)/255.],0);
                bloodsnap_fx_round(ctx,NSInsetRect(bf,.5,.5),5,[iconActiveColor colorWithAlphaComponent:.35],1);
            } else if (showHover) {
                bloodsnap_fx_round(ctx,bf,5.5,[bloodsnap_fx_color(dark?0xffffff:0x0f1c38) colorWithAlphaComponent:(dark?23:17)/255.],0);
            }

            NSString *symName = [NSString stringWithUTF8String:kBloodSnapToolbarSpecs[i].symbol_name];
            if (aid == BLOODSNAP_BAR_TOOL_COUNTER) {
                NSString *dyn = [NSString stringWithFormat:@"%ld.circle", (long)_counterBadge];
                if ([NSImage imageWithSystemSymbolName:dyn accessibilityDescription:nil] != nil) {
                    symName = dyn;
                }
            }
            NSColor *col = isActive ? iconActiveColor : (aid==BLOODSNAP_BAR_CANCEL ? secondary : iconNormalColor);
            if (_editingPin && aid==BLOODSNAP_BAR_CANCEL) col=bloodsnap_fx_color(dark?0xf65d61:0xdc2626);
            if (bloodsnap_grouped(aid) || aid==BLOODSNAP_BAR_SAVE_AS) {
                if (isActive) {
                    if (_activeTool==BloodSnapOverlayToolEllipse) symName=@"circle";
                    if (_activeTool==BloodSnapOverlayToolSpotlight) symName=@"light.max";
                    if (_activeTool==BloodSnapOverlayToolBlur) symName=@"drop.circle";
                    if (_activeTool==BloodSnapOverlayToolHighlight) symName=@"highlighter";
                    if (_activeTool==BloodSnapOverlayToolLine) symName=@"line.diagonal";
                }
                CGFloat cx=aid==BLOODSNAP_BAR_SAVE_AS ? NSMidX(bf)-1 : NSMaxX(bf)-8, cy=NSMidY(bf)+.5;
                CGContextSaveGState(ctx);
                CGContextSetStrokeColorWithColor(ctx,[(isActive?iconActiveColor:secondary) colorWithAlphaComponent:isActive?.85:.65].CGColor);
                CGContextSetLineWidth(ctx,1.2);
                CGContextSetLineCap(ctx,kCGLineCapRound);
                CGContextSetLineJoin(ctx,kCGLineJoinRound);
                CGContextMoveToPoint(ctx,cx-2,cy-.9);
                CGContextAddLineToPoint(ctx,cx,cy+1.2);
                CGContextAddLineToPoint(ctx,cx+2,cy-.9);
                CGContextStrokePath(ctx);
                CGContextRestoreGState(ctx);
                if (aid==BLOODSNAP_BAR_SAVE_AS) continue;
                bf.size.width-=9;
            }
            CGFloat pt=14;
            NSFontWeight weight=NSFontWeightMedium;
            if ([symName isEqual:@"pencil"]) { pt=15; weight=NSFontWeightSemibold; }
            else if (aid==BLOODSNAP_BAR_TOOL_ARROW) weight=NSFontWeightSemibold;
            else if (aid==BloodSnapOverlayToolText) { pt=14.5; weight=NSFontWeightSemibold; }
            else if (aid==BLOODSNAP_BAR_CANCEL) { pt=13.5; weight=NSFontWeightSemibold; }
            else if (aid==BLOODSNAP_BAR_OCR || aid==BLOODSNAP_BAR_TOOL_COUNTER || [symName isEqual:@"function"] || [symName isEqual:@"character.bubble"]) pt=15;
            else if (aid==BLOODSNAP_BAR_TOOL_MOSAIC || aid==BloodSnapOverlayToolEraser || aid==BLOODSNAP_BAR_PIN || aid==BLOODSNAP_BAR_SAVE) pt=14.5;
            bloodsnap_draw_ink(ctx,symName,pt,weight,NSMakePoint(NSMidX(bf),NSMidY(bf)),[col colorWithAlphaComponent:alpha]);
        }

        if (kBloodSnapToolbarSpecs[i].divider_after && i + 1 < BLOODSNAP_TOOLBAR_ITEM_COUNT) {
            CGFloat dx = NSMaxX(bf)+4;
            [[bloodsnap_fx_color(dark?0xffffff:0x141f33) colorWithAlphaComponent:(dark?26:28)/255.] setFill];
            NSRectFillUsingOperation(NSMakeRect(dx, floor((b.size.height - 20.0) * 0.5), 1, 20.0), NSCompositingOperationSourceOver);
        }
    }
}

- (void)setActiveTool:(BloodSnapOverlayTool)tool {
    if (_activeTool == tool) return;
    _activeTool = tool;
    [self setNeedsDisplay:YES];
}

- (void)setHoveredAction:(int)actionId {
    if (_hoveredAction == actionId) return;
    _hoveredAction = actionId;
    [self setNeedsDisplay:YES];
}

- (void)updateHistoryButtons {
    BOOL visible = _canUndo || _canRedo;
    CGFloat delta = (visible ? 81 : 16) - _slots[2].frame.origin.x;
    if (delta != 0) {
        NSRect bar = self.frame;
        bar.origin.x = fmax(4,bar.origin.x-delta);
        bar.size.width += delta;
        self.frame = bar;
        for (int i=2;i<BLOODSNAP_TOOLBAR_ITEM_COUNT;i++) _slots[i].frame.origin.x += delta;
    }
    CGPathRef shadow = CGPathCreateWithRoundedRect(self.bounds,8.5,8.5,NULL);
    self.layer.shadowPath = shadow;
    CGPathRelease(shadow);
    [self setNeedsDisplay:YES];
}

- (void)setCanUndo:(BOOL)canUndo {
    if (_canUndo == canUndo) return;
    _canUndo = canUndo;
    [self updateHistoryButtons];
}

- (void)setCanRedo:(BOOL)canRedo {
    if (_canRedo == canRedo) return;
    _canRedo = canRedo;
    [self updateHistoryButtons];
}

- (void)setCounterNumber:(NSInteger)nextCounter {
    NSInteger clamped = (nextCounter >= 1 && nextCounter <= 50) ? nextCounter : 1;
    if (_counterBadge == clamped) return;
    _counterBadge = clamped;
    [self setNeedsDisplay:YES];
}

- (int)hitTestActionAtLocalPoint:(NSPoint)localPt outButtonRect:(NSRect *)outRect {
    for (int i = 0; i < BLOODSNAP_TOOLBAR_ITEM_COUNT; i++) {
        if (i<2 && !_canUndo && !_canRedo) continue;
        if (NSPointInRect(localPt, _slots[i].frame)) {
            if (outRect != NULL) *outRect = _slots[i].frame;
            return _slots[i].action_id;
        }
    }
    return BLOODSNAP_BAR_NONE;
}

- (NSRect)buttonRectForAction:(int)actionId {
    for (int i = 0; i < BLOODSNAP_TOOLBAR_ITEM_COUNT; i++) {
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

@interface BloodSnapOverlayPanel : NSPanel
@end

@implementation BloodSnapOverlayPanel
- (NSRect)constrainFrameRect:(NSRect)frame toScreen:(__unused NSScreen *)screen { return frame; }
- (BOOL)canBecomeKeyWindow { return YES; }
- (BOOL)canBecomeMainWindow { return YES; }
@end

/* ---- Pure GPU Layer-Backed Overlay View (ZERO full-screen -drawRect:) ---- */

static const uint32_t bloodsnap_palette[] = {0xff3b30,0xff9500,0xffcc00,0x34c759,0x007aff,0xffffff};
enum { BloodSnapStyleShape=200, BloodSnapStyleArrow=210, BloodSnapStyleDash=220, BloodSnapStyleCapsule, BloodSnapStyleClear, BloodSnapStylePicker, BloodSnapStyleColor=230, BloodSnapStyleSize=250 };
#import "overlay_style_bar.h"

@interface BloodSnapOverlayView : NSView <NSTextFieldDelegate> {
    BloodSnapOverlayEffects *_effects;
    BloodSnapSidePills *_pills;
    CALayer *_effectsPreview;
    BOOL _redactionRunning;
    NSInteger _recognitionMode;
    void (^_pinCompletion)(CGImageRef);
    BOOL _quickSave, _windowPending, _detachCrop;
    NSURL *_saveFolder;
    id _isolatedImage;
    CGImageRef _backdropImage;
    uint32_t _imgW;
    uint32_t _imgH;
    double _scale;
    int32_t _colorSpaceTag;
    BloodSnapOverlayLang _lang;
    NSArray<NSValue *> *_snapRects;
    CGPoint _quartzOrigin;
    CGDirectDisplayID _displayID;
    BloodSnapCaliper *_caliper;
    NSRect _measured, _indexedWindow;
    NSMutableOrderedSet<NSValue *> *_snapIndex;
    NSArray<NSValue *> *_snapStack;
    NSValue *_manualTier;
    CGFloat _tierDelta;
    BOOL _queryPending;
    BOOL _eyedropper;
    BOOL _optionHeld;
    NSNumber *_loupeVisible;

    /* GPU layers */
    CALayer *_backdropLayer;
    NSMutableArray<CALayer *> *_redactionLayers;
    NSDictionary<NSNumber *,id> *_redactionTextures;
    CAShapeLayer *_effectDraftBorderLayer;
    CALayer *_veilTop;
    CALayer *_veilBottom;
    CALayer *_veilLeft;
    CALayer *_veilRight;
    CAShapeLayer *_snapBorderLayer;
    CAShapeLayer *_selectionBorderLayer;
    CALayer *_handleLayers[8];

    /* Dedicated subviews */
    BloodSnapOverlayAnnotationsView *_annotationsView;
    BloodSnapOverlayDimHudView *_dimHudView;
    BloodSnapOverlayMagnifierView *_magnifierView;
    BloodSnapOverlayToolbarView *_toolbarView;
    BloodSnapOverlayTooltipView *_tooltipView;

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
    BloodSnapOverlayHandle _activeHandle;

    NSPoint _mousePt;
    BOOL _hasMouse;
    int _hoveredBarAction;
    NSTrackingArea *_trackingArea;

    BloodSnapOverlayTool _activeTool;
    NSMutableArray<BloodSnapOverlayAnnotation *> *_annotations;
    BloodSnapOverlayAnnotation *_draftAnnotation;
    NSRect _draftPrevDirtyRect;
    NSInteger _nextCounter;
    NSMutableArray<NSArray<BloodSnapOverlayAnnotation *> *> *_undoSteps, *_redoSteps;
    BloodSnapOverlayAnnotation *_styles[BloodSnapOverlayToolEraser+1];
    BloodSnapOverlayTool _variants[BloodSnapOverlayToolEraser+1];
    BloodSnapOverlayAnnotation *_dragOriginal, *_textDraft;
    __weak BloodSnapOverlayAnnotation *_scrollTarget;
    NSTimeInterval _lastScrollTime;
    CGFloat _scrollRemainder;
    BOOL _scrollCheckpointed;
    NSInteger _editHandle;
    BOOL _edited, _erasing, _draggingBar;
    NSPoint _barOffset;
    BloodSnapStyleBar *_subbar;
    NSTextField *_textInput;
}
- (void)bloodsnapShowCorner;
- (void)bloodsnapShowBackdrop;
- (void)bloodsnapShowEffects;
- (void)bloodsnapAutoRedact;

- (instancetype)initWithFrame:(NSRect)frame
                      cgImage:(CGImageRef)img
                        scale:(double)scale
                   colorSpace:(int32_t)csTag
                         lang:(BloodSnapOverlayLang)lang
                    snapRects:(NSArray<NSValue *> *)snapRects;
- (void)releaseMediaResources;
- (void)refreshEffectsPreview;
- (void)checkpointAnnotations;
- (void)refreshAnnotations;
@end

@interface BloodSnapCaptureSession : NSObject
@property (strong) NSMutableArray<BloodSnapOverlayPanel *> *panels;
@property (weak) BloodSnapOverlayView *active;
@property BOOL snapDisabled;
@property uint32_t action;
@property (strong) id activity;
@property (strong) id observer;
@property (copy) NSDictionary<NSValue *, NSNumber *> *owners;
@end
@implementation BloodSnapCaptureSession
@end
static BloodSnapCaptureSession *captureSession;
void bloodsnap_set_capture_action(uint32_t action) { captureSession.action = action; }
static CGDirectDisplayID lastDisplay;
static NSRect lastSelection;

static void bloodsnap_close_overlay_on_main(void) {
    BloodSnapCaptureSession *session = captureSession;
    if (!session) return;
    captureSession = nil;
    if (session.observer) [NSNotificationCenter.defaultCenter removeObserver:session.observer];
    for (BloodSnapOverlayPanel *p in session.panels) {
        [(BloodSnapOverlayView *)p.contentView releaseMediaResources];
        [p orderOut:nil];
        p.contentView = nil;
    }
    if (session.activity) [NSProcessInfo.processInfo endActivity:session.activity];
    bloodsnap_mac_reclaim_memory();
}

@implementation BloodSnapOverlayView

- (instancetype)initWithFrame:(NSRect)frame
                      cgImage:(CGImageRef)img
                        scale:(double)scale
                   colorSpace:(int32_t)csTag
                         lang:(BloodSnapOverlayLang)lang
                    snapRects:(NSArray<NSValue *> *)snapRects {
    self = [super initWithFrame:frame];
    if (self != nil) {
        _backdropImage = (img != NULL) ? CGImageRetain(img) : NULL;
        _imgW = (_backdropImage != NULL) ? (uint32_t)CGImageGetWidth(_backdropImage) : 0u;
        _imgH = (_backdropImage != NULL) ? (uint32_t)CGImageGetHeight(_backdropImage) : 0u;
        _scale = (scale > 0.0 && isfinite(scale)) ? scale : 2.0;
        _colorSpaceTag = (csTag == BLOODSNAP_CS_DISPLAY_P3 || csTag == BLOODSNAP_CS_SRGB)
            ? csTag
            : bloodsnap_overlay_detect_colorspace_tag(_backdropImage != NULL ? CGImageGetColorSpace(_backdropImage) : NULL);
        _lang = lang;
        _snapRects = snapRects ?: @[];
        _activeTool = BloodSnapOverlayToolSelect;
        _annotations = [NSMutableArray array];
        _effects = [BloodSnapOverlayEffects new];
        _effects.english = _lang == BloodSnapLangEn;
        _effects.traditional = _lang == BloodSnapLangZhHant;
        __weak BloodSnapOverlayView *weakOverlay = self;
        _effects.changed = ^{ [weakOverlay refreshEffectsPreview]; };
        _undoSteps = [NSMutableArray array];
        _redoSteps = [NSMutableArray array];
        for (int i=0;i<=BloodSnapOverlayToolEraser;i++) {
            _styles[i]=[BloodSnapOverlayAnnotation new];
            _styles[i].tool=i;
            _variants[i]=i;
        }
        _styles[BloodSnapOverlayToolHighlight].g=.8;
        _styles[BloodSnapOverlayToolHighlight].b=0;
        _nextCounter = 1;
        _hoveredBarAction = BLOODSNAP_BAR_NONE;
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
        self.layer.actions = bloodsnap_no_actions_dict();
        self.layer.opaque = YES;
        self.layer.backgroundColor = bloodsnap_srgb_cgcolor(0.0, 0.0, 0.0, 1.0);

        CGFloat s = (CGFloat)_scale;
        NSDictionary *noAct = bloodsnap_no_actions_dict();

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

        _redactionLayers = [NSMutableArray array];

        _effectDraftBorderLayer = [CAShapeLayer layer];
        _effectDraftBorderLayer.actions = noAct;
        _effectDraftBorderLayer.frame = self.bounds;
        _effectDraftBorderLayer.fillColor = NULL;
        _effectDraftBorderLayer.strokeColor = bloodsnap_srgb_cgcolor(1.0, 1.0, 1.0, 0.72);
        _effectDraftBorderLayer.lineWidth = 1.0;
        _effectDraftBorderLayer.lineDashPattern = @[@4.0, @3.0];
        _effectDraftBorderLayer.contentsScale = s;
        _effectDraftBorderLayer.hidden = YES;
        _effectDraftBorderLayer.zPosition = 21.0;
        [self.layer addSublayer:_effectDraftBorderLayer];

        /* 2. Four solid dim veil layers */
        CGColorRef veilColor = bloodsnap_srgb_cgcolor(0, 0, 0, 117.0/255);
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
        _annotationsView = [[BloodSnapOverlayAnnotationsView alloc] initWithFrame:NSZeroRect];
        _annotationsView.annotationsRef = _annotations;
        _annotationsView.hidden = YES;
        _annotationsView.layer.zPosition = 20.0;
        [self addSubview:_annotationsView];

        /* 4. Auto-snap smooth cyan border layer (solid 2pt border avoids dash shimmer during 144Hz glide) */
        _snapBorderLayer = [CAShapeLayer layer];
        _snapBorderLayer.actions = noAct;
        _snapBorderLayer.frame = self.bounds;
        _snapBorderLayer.fillColor = nil;
        BOOL darkSnap = [[NSApp.effectiveAppearance bestMatchFromAppearancesWithNames:@[NSAppearanceNameDarkAqua,NSAppearanceNameAqua]] isEqual:NSAppearanceNameDarkAqua];
        _snapBorderLayer.strokeColor = bloodsnap_hex_cgcolor(darkSnap ? 0x4A96FF : 0x0C6EF3, 0.95);
        _snapBorderLayer.lineWidth = 2.0;
        _snapBorderLayer.contentsScale = s;
        _snapBorderLayer.hidden = YES;
        _snapBorderLayer.zPosition = 30.0;
        [self.layer addSublayer:_snapBorderLayer];

        /* 5. Selection border (#338FFAFF 1.5pt) + 8 handle CALayers */
        CGColorRef selBlue = bloodsnap_hex_cgcolor(0x338FFAu, 1.0);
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

        CGColorRef whiteCol = bloodsnap_srgb_cgcolor(1.0, 1.0, 1.0, 1.0);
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
        _dimHudView = [[BloodSnapOverlayDimHudView alloc] initWithScale:s];
        _dimHudView.hidden = YES;
        _dimHudView.layer.zPosition = 40.0;
        [self addSubview:_dimHudView];

        /* 7. Carbon Dark Porcelain bottom toolbar */
        _toolbarView = [[BloodSnapOverlayToolbarView alloc] initWithLang:_lang scale:s];
        _toolbarView.hidden = YES;
        _toolbarView.layer.zPosition = 50.0;
        _pills = [[BloodSnapSidePills alloc] initWithEnglish:_effects.english traditional:_effects.traditional];
        _pills.hidden = YES;
        _pills.performSlot = ^(NSInteger slot, CGFloat delta, NSEventModifierFlags mods) {
            [weakOverlay usePill:slot delta:delta modifiers:mods];
        };
        [self addSubview:_pills];
        [self addSubview:_toolbarView];
        _subbar = [BloodSnapStyleBar new];
        _subbar.wantsLayer=YES;
        _subbar.layer.zPosition=51;
        _subbar.hidden=YES;
        [self addSubview:_subbar];

        /* 8. Floating dark translucent hover tooltip pill */
        _tooltipView = [[BloodSnapOverlayTooltipView alloc] initWithScale:s];
        _tooltipView.hidden = YES;
        _tooltipView.layer.zPosition = 60.0;
        [self addSubview:_tooltipView];

        /* 9. 150x156pt GPU magnifier loupe */
        CGColorSpaceRef imgCS = (_backdropImage != NULL) ? CGImageGetColorSpace(_backdropImage) : NULL;
        _magnifierView = [[BloodSnapOverlayMagnifierView alloc] initWithScale:s colorSpace:imgCS];
        _magnifierView.readoutView.lang = lang;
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
    if (_pinCompletion) { _pinCompletion(NULL); _pinCompletion=nil; }
    _effects.changed = nil;
    [_effects dismiss];
    [_effectsPreview removeFromSuperlayer];
    _effectsPreview = nil;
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
    for (CALayer *layer in _redactionLayers) {
        layer.contents = nil;
        [layer removeFromSuperlayer];
    }
    _redactionLayers = nil;
    _redactionTextures = nil;
    [_tooltipView hideTooltip];
    [_magnifierView releaseResources];
    [_toolbarView releaseIconResources];
    [CATransaction commit];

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

static int32_t bloodsnap_pin_show_cgimage_on_main(
    CGImageRef cgImg,
    double scale,
    double x,
    double y,
    uint32_t *out_pin_id
);

static bool bloodsnap_overlay_write_cgimage_file(CGImageRef img, double scale, NSURL *url, bool isJpeg) {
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
        props[(__bridge NSString *)kCGImageDestinationLossyCompressionQuality] = @(bloodsnap_mac_jpeg_quality());
    }
    CGImageDestinationAddImage(dst, img, (__bridge CFDictionaryRef)props);
    bool ok = CGImageDestinationFinalize(dst);
    CFRelease(dst);
    return ok;
}

static NSData *bloodsnap_overlay_encode_png_data(CGImageRef img, double scale) {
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

- (void)configureDisplay:(CGDirectDisplayID)number {
    _displayID = number;
    _quartzOrigin = CGDisplayBounds(number).origin;
}

- (void)activateDisplay {
    BloodSnapOverlayView *old = captureSession.active;
    if (old == self) return;
    if (old) {
        old->_hasMouse = NO;
        old->_hasHoveredSnap = NO;
        old->_hasAnimatedSnap = NO;
        [old pauseSnapAnimation];
        [old syncVeilLayers];
        [old syncSnapBorderLayer];
        [old syncMagnifier];
    }
    captureSession.active = self;
    [self.window makeKeyWindow];
    [self.window makeFirstResponder:self];
}

- (void)editPinInRect:(NSRect)rect completion:(void (^)(CGImageRef))completion {
    _pinCompletion=[completion copy];
    _scale=_imgW/NSWidth(rect);
    _selectionRect=rect;
    _hasSelection=YES;
    self.layer.opaque=NO;
    self.layer.backgroundColor=NSColor.clearColor.CGColor;
    [self syncVeilLayers];
    _backdropLayer.frame=rect;
    _backdropLayer.opaque=NO;
    [_toolbarView configureForPin];
    [_pills removeAllToolTips];
    [_pills addToolTipRect:NSMakeRect(2,3,24,24) owner:bloodsnap_ui(@"圆角 (B)",@"圓角 (B)",@"Corners (B)") userData:NULL];
    [_pills addToolTipRect:NSMakeRect(2,29,24,24) owner:bloodsnap_ui(@"水印 (J)",@"浮水印 (J)",@"Watermark (J)") userData:NULL];
    [_pills addToolTipRect:NSMakeRect(2,55,24,24) owner:bloodsnap_ui(@"背景美化 (G)",@"背景美化 (G)",@"Backdrop (G)") userData:NULL];
    [self syncSelectionChrome];
    [self setActiveToolAndSync:BloodSnapOverlayToolPen];
}

- (void)repeatSelection:(NSRect)rect {
    _selectionRect = NSIntersectionRect(rect, self.bounds);
    _hasSelection = !NSIsEmptyRect(_selectionRect);
    [self finishWithEventKind:BLOODSNAP_EVENT_OVERLAY_COPY];
}

- (void)syncInitialCursorAtPoint:(NSPoint)pt {
    [self activateDisplay];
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
    double dt = (_lastSnapTickTime > 0.0) ? (now - _lastSnapTickTime) : link.targetTimestamp - link.timestamp;
    if (!(dt>0)) dt=1.0/120.0;
    if (dt < 0.001) dt = 0.001;
    if (dt > 0.05) dt = 0.05;
    _lastSnapTickTime = now;

    /* Exponential glide uses elapsed time so refresh rate does not change its speed. */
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

- (id)previewTextureForStrength:(CGFloat)strength blur:(BOOL)blur {
    if (!_backdropImage) return nil;
    CGFloat step = blur ? MAX(3,strength/2) : strength;
    size_t mw = (size_t)fmax(1.0, round(NSWidth(self.bounds) / step));
    size_t mh = (size_t)fmax(1.0, round(NSHeight(self.bounds) / step));
    CGColorSpaceRef srcCS = CGImageGetColorSpace(_backdropImage);
    CGColorSpaceRef cs = (srcCS != NULL && CGColorSpaceGetModel(srcCS) == kCGColorSpaceModelRGB)
        ? CGColorSpaceRetain(srcCS)
        : CGColorSpaceCreateDeviceRGB();
    if (cs == NULL) return nil;
    CGBitmapInfo bi = (CGBitmapInfo)kCGImageAlphaNoneSkipLast | kCGBitmapByteOrder32Big;
    CGContextRef ctx = CGBitmapContextCreate(NULL, mw, mh, 8, mw * 4u, cs, bi);
    CGColorSpaceRelease(cs);
    if (ctx == NULL) return nil;
    CGContextSetInterpolationQuality(ctx, kCGInterpolationLow);
    CGContextDrawImage(ctx, CGRectMake(0.0, 0.0, (CGFloat)mw, (CGFloat)mh), _backdropImage);
    BOOL ok = !blur || bloodsnap_apply_rgba_effect(ctx,BLOODSNAP_CMD_BLUR,CGRectMake(0,0,mw,mh),1,strength/step);
    id texture = ok ? CFBridgingRelease(CGBitmapContextCreateImage(ctx)) : nil;
    CGContextRelease(ctx);
    return texture;
}

- (void)syncEffectPreviewLayers {
    // Crop shared low-resolution textures in the compositor. Only retain strengths still in use.
    NSMutableDictionary *used = [NSMutableDictionary dictionary];
    NSUInteger count = 0;
    NSRect imageFrame=_backdropLayer.frame;
    CGFloat w = NSWidth(imageFrame), h = NSHeight(imageFrame);
    for (NSUInteger i=0; i<_annotations.count+(_draftAnnotation!=nil); i++) {
        BloodSnapOverlayAnnotation *ann = i<_annotations.count ? _annotations[i] : _draftAnnotation;
        BOOL blur = ann.tool == BloodSnapOverlayToolBlur;
        if (!blur && ann.tool != BloodSnapOverlayToolMosaic) continue;
        NSRect r = NSIntersectionRect(bloodsnap_norm_rect(ann.startPt,ann.endPt),self.bounds);
        if (NSIsEmptyRect(r)) continue;
        CGFloat strength = MAX(6,round(4+ann.strokeWidth*1.8));
        NSNumber *key = @(blur ? -strength : strength);
        id image = used[key] ?: _redactionTextures[key] ?: [self previewTextureForStrength:strength blur:blur];
        if (image) used[key] = image;
        if (count == _redactionLayers.count) {
            CALayer *layer = [CALayer layer];
            layer.actions = bloodsnap_no_actions_dict();
            layer.zPosition = 2;
            layer.backgroundColor = NSColor.blackColor.CGColor;
            [self.layer addSublayer:layer];
            [_redactionLayers addObject:layer];
        }
        CALayer *layer = _redactionLayers[count++];
        layer.magnificationFilter = blur ? kCAFilterLinear : kCAFilterNearest;
        layer.frame = r;
        layer.contentsRect = CGRectMake((NSMinX(r)-NSMinX(imageFrame))/w,(NSMinY(r)-NSMinY(imageFrame))/h,NSWidth(r)/w,NSHeight(r)/h);
        layer.contents = image;
    }
    while (_redactionLayers.count>count) {
        [_redactionLayers.lastObject removeFromSuperlayer];
        [_redactionLayers removeLastObject];
    }
    _redactionTextures = used;

    if (_draftAnnotation != nil &&
        (_draftAnnotation.tool == BloodSnapOverlayToolMosaic || _draftAnnotation.tool == BloodSnapOverlayToolBlur)) {
        NSRect dr = bloodsnap_norm_rect(_draftAnnotation.startPt, _draftAnnotation.endPt);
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

- (NSPoint)handlePoint:(BloodSnapOverlayHandle)h forRect:(NSRect)r {
    switch (h) {
        case BloodSnapHandleTopLeft:     return NSMakePoint(NSMinX(r), NSMinY(r));
        case BloodSnapHandleTop:         return NSMakePoint(NSMidX(r), NSMinY(r));
        case BloodSnapHandleTopRight:    return NSMakePoint(NSMaxX(r), NSMinY(r));
        case BloodSnapHandleRight:       return NSMakePoint(NSMaxX(r), NSMidY(r));
        case BloodSnapHandleBottomRight: return NSMakePoint(NSMaxX(r), NSMaxY(r));
        case BloodSnapHandleBottom:      return NSMakePoint(NSMidX(r), NSMaxY(r));
        case BloodSnapHandleBottomLeft:  return NSMakePoint(NSMinX(r), NSMaxY(r));
        case BloodSnapHandleLeft:        return NSMakePoint(NSMinX(r), NSMidY(r));
        default:                    return r.origin;
    }
}

- (BloodSnapOverlayHandle)hitTestHandles:(NSPoint)pt {
    if (!_hasSelection) return BloodSnapHandleNone;
    const CGFloat rad = 8.0;
    BloodSnapOverlayHandle handles[8] = {
        BloodSnapHandleTopLeft, BloodSnapHandleTop, BloodSnapHandleTopRight, BloodSnapHandleRight,
        BloodSnapHandleBottomRight, BloodSnapHandleBottom, BloodSnapHandleBottomLeft, BloodSnapHandleLeft
    };
    for (int i = 0; i < 8; i++) {
        NSPoint hp = [self handlePoint:handles[i] forRect:_selectionRect];
        if (hypot(pt.x - hp.x, pt.y - hp.y) <= rad) {
            return handles[i];
        }
    }
    if (NSPointInRect(pt, _selectionRect)) {
        return BloodSnapHandleBody;
    }
    return BloodSnapHandleNone;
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
    _selectionBorderLayer.hidden = !show || _pinCompletion;
    for (int i = 0; i < 8; i++) {
        _handleLayers[i].hidden = !show || _pinCompletion;
    }
    _dimHudView.hidden = !show || _pinCompletion;

    if (show) {
        CGPathRef p = CGPathCreateWithRect(_selectionRect, NULL);
        _selectionBorderLayer.path = p;
        CGPathRelease(p);

        BloodSnapOverlayHandle handles[8] = {
            BloodSnapHandleTopLeft, BloodSnapHandleTop, BloodSnapHandleTopRight, BloodSnapHandleRight,
            BloodSnapHandleBottomRight, BloodSnapHandleBottom, BloodSnapHandleBottomLeft, BloodSnapHandleLeft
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
    _subbar.hidden = !showToolbar || !_activeTool;
    _pills.hidden = !showToolbar;
    if (showToolbar) {
        [_toolbarView positionForSelection:_selectionRect inBounds:self.bounds];
        [self positionStyles];
        [self positionPills];
    } else {
        _hoveredBarAction = BLOODSNAP_BAR_NONE;
        [_toolbarView setHoveredAction:BLOODSNAP_BAR_NONE];
        [_tooltipView hideTooltip];
    }
}

- (void)syncAnnotationsViewFrame {
    _annotationsView.crop = _selectionRect;
    // A small arrow should not require a transparent backing store the size of the display.
    NSRect u = _annotationsView.selected ? _annotationsView.selected.boundingRect : NSZeroRect;
    BOOL spotlight = _draftAnnotation.tool == BloodSnapOverlayToolSpotlight;
    for (BloodSnapOverlayAnnotation *ann in _annotations) {
        if (ann.tool == BloodSnapOverlayToolMosaic || ann.tool == BloodSnapOverlayToolBlur) continue;
        if (ann.tool == BloodSnapOverlayToolSpotlight) spotlight = YES;
        NSRect ar = [ann boundingRect];
        u = NSIsEmptyRect(u) ? ar : NSUnionRect(u, ar);
    }
    if (_draftAnnotation != nil &&
        _draftAnnotation.tool != BloodSnapOverlayToolMosaic &&
        _draftAnnotation.tool != BloodSnapOverlayToolBlur) {
        NSRect dr = [_draftAnnotation boundingRect];
        u = NSIsEmptyRect(u) ? dr : NSUnionRect(u, dr);
    }
    if (spotlight) u = NSUnionRect(u, _selectionRect);
    if (NSIsEmptyRect(u)) {
        _annotationsView.hidden = YES;
        _annotationsView.frame = NSZeroRect;
        return;
    }
    // Grow in tiles during a drag, then trim to actual ink bounds on mouse-up.
    if (_draftAnnotation || _dragOriginal) {
        if (!_annotationsView.hidden) u = NSUnionRect(u, _annotationsView.frame);
        CGFloat x = floor(NSMinX(u)/128)*128, y = floor(NSMinY(u)/128)*128;
        u = NSMakeRect(x,y,ceil(NSMaxX(u)/128)*128-x,ceil(NSMaxY(u)/128)*128-y);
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
    if (_pinCompletion) return;
    BOOL overToolbar = (!_toolbarView.hidden && _hasMouse && NSPointInRect(_mousePt, _toolbarView.frame));
    if (_caliper) {
        _caliper.hidden=!_hasMouse || !_backdropImage || overToolbar || _isDraggingSelection;
        if (!_caliper.hidden) _measured=[_caliper measure:_backdropImage point:_mousePt bounds:self.bounds];
    }
    BOOL automatic = !_hasSelection || (_isDraggingSelection && _activeHandle != BloodSnapHandleBody);
    BOOL hideForTool = !_optionHeld && !_eyedropper && !(_loupeVisible ? _loupeVisible.boolValue : automatic);
    if (!_hasMouse || _backdropImage == NULL || hideForTool || overToolbar) {
        _magnifierView.hidden = YES;
        return;
    }
    _magnifierView.hidden = NO;
    [self sampleCursor];
}

- (void)sampleCursor {
    _magnifierView.readoutView.pick = _eyedropper || (_hasSelection && _optionHeld);
    _magnifierView.reference = _hasSelection ? _selectionRect.origin : (_hasHoveredSnap ? _hoveredSnapRect.origin : NSZeroPoint);
    [_magnifierView updateWithBackdrop:_backdropImage
                                  imgW:_imgW
                                  imgH:_imgH
                               mousePt:_mousePt
                              inBounds:self.bounds];
}

- (void)syncToolbarHoverAt:(NSPoint)pt {
    if (_toolbarView.hidden) {
        if (_hoveredBarAction != BLOODSNAP_BAR_NONE) {
            _hoveredBarAction = BLOODSNAP_BAR_NONE;
            [_toolbarView setHoveredAction:BLOODSNAP_BAR_NONE];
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
            if (aid != BLOODSNAP_BAR_NONE) {
                NSRect btnInOverlay = NSOffsetRect(btnLocal, _toolbarView.frame.origin.x, _toolbarView.frame.origin.y);
                NSString *tip = [_toolbarView tooltipForAction:aid];
                [_tooltipView showText:tip
                         forButtonRect:btnInOverlay
                           toolbarRect:_toolbarView.frame
                              inBounds:self.bounds];
                if (aid == BLOODSNAP_BAR_OCR) {
                    /* Head-start persistent Vision worker while pointer hovers OCR icon */
                    bloodsnap_mac_vision_worker_prewarm();
                }
            } else {
                [_tooltipView hideTooltip];
            }
        }
    } else if (_hoveredBarAction != BLOODSNAP_BAR_NONE) {
        _hoveredBarAction = BLOODSNAP_BAR_NONE;
        [_toolbarView setHoveredAction:BLOODSNAP_BAR_NONE];
        [_tooltipView hideTooltip];
    }
}

- (void)recomputeCounterNumber {
    NSInteger maxIdx = 0;
    for (BloodSnapOverlayAnnotation *ann in _annotations) {
        if (ann.tool == BloodSnapOverlayToolCounter && ann.counterIndex > maxIdx) {
            maxIdx = ann.counterIndex;
        }
    }
    _nextCounter = maxIdx + 1;
    [_toolbarView setCounterNumber:_nextCounter];
}

- (void)positionStyles {
    NSRect bar = _toolbarView.frame;
    NSRect button = [_toolbarView buttonRectForAction:(int)bloodsnap_group(_activeTool)];
    CGFloat w = _subbar.frame.size.width;
    CGFloat x = NSMinX(bar)+NSMidX(button)-w/2;
    CGFloat y = NSMaxY(bar)+5;
    if (y+36>NSMaxY(self.bounds) || (NSMaxY(bar)<NSMinY(_selectionRect) && NSMinY(bar)>=41)) y=NSMinY(bar)-37;
    [_subbar setFrameOrigin:NSMakePoint(round(fmax(4,fmin(self.bounds.size.width-w-4,x))),fmax(4,y))];
}

- (void)buildStyles {
    _subbar.hidden = !_activeTool || _toolbarView.hidden;
    if (!_activeTool) return;
    _subbar.subviews=@[];
    _subbar.pickedColor=nil;
    BloodSnapOverlayAnnotation *a = _annotationsView.selected ?: _styles[_activeTool];
    __block CGFloat x=4;
    void (^separator)(void) = ^{
        NSView *line=[[NSView alloc] initWithFrame:NSMakeRect(x+2,7,1,18)];
        [self->_subbar addSubview:line]; x+=7;
    };
    void (^item)(NSInteger,NSString *,CGFloat,BOOL) = ^(NSInteger tag,NSString *symbol,CGFloat w,BOOL on) {
        NSButton *b=[NSButton buttonWithTitle:symbol target:self action:@selector(changeStyle:)];
        b.tag=tag;
        b.transparent=YES;
        b.state=on?NSControlStateValueOn:NSControlStateValueOff;
        BOOL contiguous=tag>=BloodSnapStyleColor || tag==BloodSnapStylePicker || tag==BloodSnapStyleClear || tag==BLOODSNAP_BAR_REDACT;
        b.frame=NSMakeRect(x,4,w+(contiguous?1:0),24);
        [self->_subbar addSubview:b];
        x+=w+1;
    };
    BloodSnapOverlayTool group=bloodsnap_group(_activeTool);
    if (group==BloodSnapOverlayToolRect) {
        item(BloodSnapOverlayToolRect,@"rectangle",25,a.tool==BloodSnapOverlayToolRect);
        item(BloodSnapOverlayToolEllipse,@"circle",25,a.tool==BloodSnapOverlayToolEllipse);
        item(BloodSnapOverlayToolSpotlight,@"light.max",25,a.tool==BloodSnapOverlayToolSpotlight);
        if (a.tool!=BloodSnapOverlayToolSpotlight) {
            separator();
            NSArray *icons=a.tool==BloodSnapOverlayToolRect ? @[@"rectangle",@"rectangle.dashed",@"rectangle.fill"] : @[@"circle",@"circle.dashed",@"circle.fill"];
            for (int i=0;i<3;i++) item(BloodSnapStyleShape+i,icons[i],23,a.style==i);
        }
    } else if (group==BloodSnapOverlayToolPen) {
        item(BloodSnapOverlayToolPen,@"pencil",25,a.tool==BloodSnapOverlayToolPen);
        item(BloodSnapOverlayToolHighlight,@"highlighter",25,a.tool==BloodSnapOverlayToolHighlight);
        item(BloodSnapOverlayToolLine,@"line.diagonal",25,a.tool==BloodSnapOverlayToolLine);
    } else if (group==BloodSnapOverlayToolArrow) {
        NSArray *icons=@[@"arrow.right",@"➤",@"chevron.right",@"arrow.left.and.right"];
        for (int i=0;i<4;i++) item(BloodSnapStyleArrow+i,icons[i],24,a.arrow==i);
    } else if (group==BloodSnapOverlayToolText) {
        item(BloodSnapStyleCapsule,_lang==BloodSnapLangEn ? @"Capsule" : _lang==BloodSnapLangZhHant ? @"膠囊底" : @"胶囊底",54,a.capsule);
        x+=1;
    } else if (group==BloodSnapOverlayToolMosaic) {
        item(BloodSnapOverlayToolMosaic,@"checkerboard.rectangle",25,a.tool==BloodSnapOverlayToolMosaic);
        item(BloodSnapOverlayToolBlur,@"drop.circle",25,a.tool==BloodSnapOverlayToolBlur);
    }
    if (_activeTool==BloodSnapOverlayToolLine || _activeTool==BloodSnapOverlayToolArrow) item(BloodSnapStyleDash,@"┄",22,a.style==BloodSnapDashed);
    if (x>4) separator();
    for (NSNumber *size in @[@2,@5,@10]) item(BloodSnapStyleSize+size.integerValue,@"circle.fill",17,a.strokeWidth==size.integerValue);
    x+=2;
    BloodSnapStyleSlider *slider=[[BloodSnapStyleSlider alloc] initWithFrame:NSMakeRect(x,2,86,28)];
    slider.tool=a.tool;
    slider.minValue=1; slider.maxValue=18; slider.doubleValue=a.strokeWidth;
    slider.target=self; slider.action=@selector(changeStyle:); slider.controlSize=NSControlSizeSmall;
    slider.continuous=NO; slider.tag=BloodSnapStyleSize;
    [_subbar addSubview:slider];
    x+=86;
    if (a.tool!=BloodSnapOverlayToolSpotlight) separator();
    if (group==BloodSnapOverlayToolMosaic) item(BLOODSNAP_BAR_REDACT,_lang==BloodSnapLangEn ? @"Auto redact" : _lang==BloodSnapLangZhHant ? @"一鍵隱碼" : @"一键隐码",_lang==BloodSnapLangEn ? 98 : 82,NO);
    else if (group==BloodSnapOverlayToolEraser) item(BloodSnapStyleClear,_lang==BloodSnapLangEn ? @"Clear" : @"清空",63,NO);
    else if (a.tool!=BloodSnapOverlayToolSpotlight) {
        uint32_t rgb=(lround(a.r*255)<<16)|(lround(a.g*255)<<8)|lround(a.b*255);
        BOOL preset=NO;
        for (int i=0;i<6;i++) {
            item(BloodSnapStyleColor+i,@"",18,rgb==bloodsnap_palette[i]);
            if (rgb==bloodsnap_palette[i]) preset=YES;
        }
        if (!preset) _subbar.pickedColor=bloodsnap_fx_color(rgb);
        x+=2;
        item(BloodSnapStylePicker,@"eyedropper",26,NO);
    }
    [_subbar setFrameSize:NSMakeSize(x+4,32)];
    _subbar.needsDisplay=YES;
    [self positionStyles];
    [self positionPills];
}

- (void)setActiveToolAndSync:(BloodSnapOverlayTool)tool {
    [self finishText:YES];
    _scrollTarget=nil;
    if (_draftAnnotation && _draftAnnotation.tool!=tool) {
        _draftAnnotation=nil;
        _annotationsView.draftAnnotationRef=nil;
        [self syncEffectPreviewLayers];
    }
    if (_annotationsView.selected.tool != tool) _annotationsView.selected=nil;
    _erasing=NO;
    _dragOriginal=nil;
    _activeTool = tool;
    [_effects dismiss];
    _variants[bloodsnap_group(tool)]=tool;
    [self syncAnnotationsViewFrame];
    [self buildStyles];
    [_annotationsView setNeedsDisplay:YES];
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    [_toolbarView setActiveTool:_activeTool];
    [self syncMagnifier];
    [CATransaction commit];
}

- (void)checkpointAnnotations {
    _scrollTarget=nil;
    [_undoSteps addObject:[[NSArray alloc] initWithArray:_annotations copyItems:YES]];
    if (_undoSteps.count>100) [_undoSteps removeObjectAtIndex:0];
    [_redoSteps removeAllObjects];
}

- (void)refreshAnnotations {
    [self refreshAnnotationsRebuildingStyles:YES];
}

- (void)refreshAnnotationsRebuildingStyles:(BOOL)rebuild {
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    [_toolbarView setCanUndo:_undoSteps.count>0];
    _toolbarView.canRedo=_redoSteps.count>0;
    [_toolbarView setNeedsDisplay:YES];
    [self recomputeCounterNumber];
    [self syncEffectPreviewLayers];
    [self syncAnnotationsViewFrame];
    [_annotationsView setNeedsDisplay:YES];
    if (rebuild) [self buildStyles];
    [CATransaction commit];
    [self refreshEffectsPreview];
}

- (void)restoreAnnotations:(BOOL)redo {
    NSMutableArray *source = redo ? _redoSteps : _undoSteps;
    if (!source.count) return;
    [(redo ? _undoSteps : _redoSteps) addObject:[_annotations copy]];
    [_annotations setArray:source.lastObject];
    [source removeLastObject];
    _scrollTarget=nil;
    _annotationsView.selected=nil;
    _dragOriginal=nil;
    [self refreshAnnotations];
}

- (void)stepSnap:(NSInteger)delta {
    if (_hasSelection || !_hasHoveredSnap || _isDraggingSelection || _snapStack.count<2) return;
    NSUInteger current=[_snapStack indexOfObject:[NSValue valueWithRect:_hoveredSnapRect]];
    if (current==NSNotFound) return;
    NSInteger next=MAX(0,MIN((NSInteger)_snapStack.count-1,(NSInteger)current+delta));
    _manualTier=_snapStack[next];
    _hoveredSnapRect=_manualTier.rectValue;
    [self ensureSnapAnimationRunning];
    [self syncVeilLayers];
    [self syncSnapBorderLayer];
}

- (void)scrollWheel:(NSEvent *)event {
    if (!_hasSelection && _hasHoveredSnap && !_isDraggingSelection && !event.momentumPhase && _snapStack.count>1) {
        if (event.phase & NSEventPhaseBegan) _tierDelta=0;
        _tierDelta+=event.scrollingDeltaY;
        if (fabs(_tierDelta)<(event.hasPreciseScrollingDeltas?16:.01)) return;
        [self stepSnap:_tierDelta>0?1:-1];
        _tierDelta=0;
        return;
    }
    if (!_hasSelection || !_activeTool || _textDraft || _draftAnnotation || _dragOriginal ||
        _erasing || _draggingBar || _isDraggingSelection || _eyedropper || event.momentumPhase ||
        (event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl | NSEventModifierFlagOption))) return;
    NSPoint pt=[self convertPoint:event.locationInWindow fromView:nil];
    if (!_subbar.hidden && NSPointInRect(pt,_subbar.frame)) {
        NSView *slider=[_subbar viewWithTag:BloodSnapStyleSize];
        if (!NSPointInRect([_subbar convertPoint:pt fromView:self],slider.frame)) return;
    } else if (!NSPointInRect(pt,_selectionRect) || (!_toolbarView.hidden && NSPointInRect(pt,_toolbarView.frame)) ||
               (!_pills.hidden && NSPointInRect(pt,_pills.frame)) || (_effects.panel && NSPointInRect(pt,_effects.panel.frame))) return;

    BloodSnapOverlayAnnotation *a=_annotationsView.selected ?: _styles[_activeTool];
    if (_scrollTarget!=a || event.timestamp-_lastScrollTime>.4 || (event.phase & NSEventPhaseBegan)) {
        _scrollTarget=a;
        _scrollRemainder=0;
        _scrollCheckpointed=NO;
    }
    _lastScrollTime=event.timestamp;
    CGFloat dy=event.scrollingDeltaY;
    if (!dy || fabs(event.scrollingDeltaX)>fabs(dy)) return;
    CGFloat steps=copysign(1,dy);
    if (event.hasPreciseScrollingDeltas) {
        _scrollRemainder+=dy/12;
        steps=trunc(_scrollRemainder);
        _scrollRemainder-=steps;
        if (!steps) return;
    }
    CGFloat size=fmin(18,fmax(1,round(a.strokeWidth)+steps));
    if (size==a.strokeWidth) return;
    if (_annotationsView.selected && !_scrollCheckpointed) {
        [self checkpointAnnotations];
        _scrollTarget=a;
        _scrollCheckpointed=YES;
    }
    [self applyAnnotationSize:size to:a];
}

- (void)applyAnnotationSize:(CGFloat)size to:(BloodSnapOverlayAnnotation *)a {
    a.strokeWidth=size;
    _styles[_activeTool].strokeWidth=size;
    // Keep the slider in the responder chain for the whole gesture.
    [(NSSlider *)[_subbar viewWithTag:BloodSnapStyleSize] setDoubleValue:size];
    for (NSNumber *preset in @[@2,@5,@10]) {
        NSButton *button=(NSButton *)[_subbar viewWithTag:BloodSnapStyleSize+preset.integerValue];
        button.state=size==preset.integerValue ? NSControlStateValueOn : NSControlStateValueOff;
    }
    if (_annotationsView.selected) [self refreshAnnotationsRebuildingStyles:NO];
}

- (void)changeStyle:(NSControl *)sender {
    [self finishText:YES];
    NSInteger tag=sender.tag;
    if (tag==BLOODSNAP_BAR_REDACT) { [self bloodsnapAutoRedact]; return; }
    if (tag==BloodSnapStylePicker) {
        __weak BloodSnapOverlayView *weakSelf=self;
        [[NSColorSampler new] showSamplerWithSelectionHandler:^(NSColor *sample) {
            BloodSnapOverlayView *view=weakSelf;
            NSColor *color=[sample colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
            if (!view || !color || !view->_backdropImage) return;
            BloodSnapOverlayAnnotation *a=view->_annotationsView.selected ?: view->_styles[view->_activeTool];
            if (view->_annotationsView.selected) [view checkpointAnnotations];
            BloodSnapOverlayAnnotation *style=view->_styles[a.tool];
            style.r=a.r=color.redComponent; style.g=a.g=color.greenComponent; style.b=a.b=color.blueComponent;
            [view refreshAnnotations];
        }];
        return;
    }
    if (tag<BloodSnapStyleShape) { _annotationsView.selected=nil; [self setActiveToolAndSync:tag]; return; }
    if (tag==BloodSnapStyleClear) {
        if (!_annotations.count) return;
        [self checkpointAnnotations];
        [_annotations removeAllObjects];
        _annotationsView.selected=nil;
    } else {
        BloodSnapOverlayAnnotation *a = _annotationsView.selected ?: _styles[_activeTool];
        if (tag>=BloodSnapStyleSize) {
            BOOL slider=tag==BloodSnapStyleSize;
            CGFloat size=slider ? round(sender.doubleValue) : tag-BloodSnapStyleSize;
            if (_annotationsView.selected && (!slider || ![(BloodSnapStyleSlider *)sender continuingDrag])) [self checkpointAnnotations];
            [self applyAnnotationSize:size to:a];
            return;
        }
        if (_annotationsView.selected) [self checkpointAnnotations];
        BloodSnapOverlayAnnotation *style=_styles[_activeTool];
        if (tag>=BloodSnapStyleColor) {
            uint32_t color=bloodsnap_palette[tag-BloodSnapStyleColor];
            style.r=a.r=(color>>16)/255.; style.g=a.g=((color>>8)&255)/255.; style.b=a.b=(color&255)/255.;
        } else if (tag==BloodSnapStyleCapsule) style.capsule=a.capsule=!a.capsule;
        else if (tag==BloodSnapStyleDash) style.style=a.style=a.style==BloodSnapDashed ? BloodSnapSolid : BloodSnapDashed;
        else if (tag>=BloodSnapStyleArrow) style.arrow=a.arrow=tag-BloodSnapStyleArrow;
        else style.style=a.style=tag-BloodSnapStyleShape;
    }
    [self refreshAnnotations];
}

- (void)beginText:(BloodSnapOverlayAnnotation *)a {
    _textDraft=a;
    _textInput=[NSTextField textFieldWithString:a.text];
    _textInput.delegate=self;
    _textInput.font=[NSFont boldSystemFontOfSize:a.fontSize];
    _textInput.textColor=[NSColor colorWithSRGBRed:a.r green:a.g blue:a.b alpha:1];
    _textInput.usesSingleLineMode=NO;
    _textInput.lineBreakMode=NSLineBreakByWordWrapping;
    _textInput.maximumNumberOfLines=0;
    _textInput.cell.scrollable=NO;
    _textInput.cell.wraps=YES;
    [self layoutTextInput];
    _textInput.wantsLayer=YES; _textInput.layer.zPosition=52;
    [self addSubview:_textInput];
    [self.window makeFirstResponder:_textInput];
}

- (void)layoutTextInput {
    BloodSnapOverlayAnnotation *a=_textDraft;
    CGFloat limit=fmin(NSWidth(self.bounds),fmax(120,NSWidth(_selectionRect)-8));
    NSString *value=_textInput.currentEditor.string ?: _textInput.stringValue;
    if ([value hasSuffix:@"\n"]) value=[value stringByAppendingString:@" "];
    NSSize size=[value boundingRectWithSize:NSMakeSize(limit-8,CGFLOAT_MAX)
                                    options:NSStringDrawingUsesLineFragmentOrigin
                                 attributes:@{NSFontAttributeName:_textInput.font}].size;
    CGFloat width=fmin(limit,fmax(210,ceil(size.width)+12));
    CGFloat height=fmin(NSHeight(self.bounds),fmax(a.fontSize+16,ceil(size.height)+12));
    CGFloat x=fmax(0,fmin(a.endPt.x,fmin(NSMaxX(_selectionRect)-width,NSWidth(self.bounds)-width)));
    CGFloat y=fmax(0,fmin(a.endPt.y,fmin(NSMaxY(_selectionRect)-height,NSHeight(self.bounds)-height)));
    _textInput.frame=NSMakeRect(x,y,width,height);
}

- (void)controlTextDidChange:(NSNotification *)note {
    if (note.object==_textInput) [self layoutTextInput];
}

- (void)finishText:(BOOL)commit {
    if (!_textDraft) return;
    BloodSnapOverlayAnnotation *a=_textDraft;
    _textDraft=nil;
    NSString *text=[_textInput.currentEditor.string copy] ?: _textInput.stringValue;
    _textInput.delegate=nil;
    [self.window makeFirstResponder:self];
    [_textInput removeFromSuperview]; _textInput=nil;
    if (commit && text.length && ![text isEqualToString:a.text]) {
        [self checkpointAnnotations];
        a.text=text;
        a.textWidth=fmax(a.fontSize, floor(NSWidth(_selectionRect)-16));
        NSRect box=a.geometry;
        BOOL callout=hypot(a.startPt.x-a.endPt.x,a.startPt.y-a.endPt.y)>10;
        a.endPt=NSMakePoint(fmax(NSMinX(_selectionRect),fmin(a.endPt.x,NSMaxX(_selectionRect)-NSWidth(box))),
                            fmax(NSMinY(_selectionRect),fmin(a.endPt.y,NSMaxY(_selectionRect)-NSHeight(box))));
        if (!callout) a.startPt=a.endPt;
        if (![_annotations containsObject:a]) [_annotations addObject:a];
        _annotationsView.selected=a;
        [self refreshAnnotations];
    }
}

- (BOOL)control:(NSControl *)control textView:(NSTextView *)view doCommandBySelector:(SEL)command {
    if (view.hasMarkedText) return command==@selector(insertNewline:) || command==@selector(cancelOperation:);
    if (command==@selector(insertLineBreak:) || command==@selector(insertNewlineIgnoringFieldEditor:) ||
        (command==@selector(insertNewline:) && (NSApp.currentEvent.modifierFlags & NSEventModifierFlagShift))) {
        [view insertText:@"\n" replacementRange:view.selectedRange];
        return YES;
    }
    if (command==@selector(cancelOperation:) || command==@selector(insertNewline:)) {
        [self finishText:command==@selector(insertNewline:)];
        return YES;
    }
    return NO;
}

- (void)controlTextDidEndEditing:(NSNotification *)note { [self finishText:YES]; }

- (void)eraseAt:(NSPoint)p {
    CGFloat radius=fmax(6,4+_styles[BloodSnapOverlayToolEraser].strokeWidth*1.8);
    BOOL changed=NO;
    for (NSInteger i=(NSInteger)_annotations.count-1;i>=0;i--) {
        BloodSnapOverlayAnnotation *a=_annotations[i];
        if (![a contains:p tolerance:radius]) continue;
        if (!_edited) { [self checkpointAnnotations]; _edited=YES; }
        [_annotations removeObjectAtIndex:i];
        changed=YES;
        if (!a.points.count) continue;
        BloodSnapOverlayAnnotation *part=nil;
        for (NSValue *v in a.points) {
            NSPoint q=v.pointValue;
            if (hypot(p.x-q.x,p.y-q.y)<=radius+a.brushWidth/2) { part=nil; continue; }
            if (!part) {
                part=[a copy]; [part.points removeAllObjects]; part.startPt=q;
                [_annotations insertObject:part atIndex:i];
            }
            [part.points addObject:v]; part.endPt=q;
        }
    }
    if (changed) [self refreshAnnotations];
}

- (void)editTo:(NSPoint)p {
    BloodSnapOverlayAnnotation *a=_annotationsView.selected, *old=_dragOriginal;
    if (!a) return;
    if (!_edited) { [self checkpointAnnotations]; _edited=YES; }
    CGFloat dx=p.x-_dragOrigin.x, dy=p.y-_dragOrigin.y;
    CGAffineTransform transform=CGAffineTransformMakeTranslation(dx,dy);
    if (_editHandle>=0 && old.handles.count==4) {
        NSPoint pivot=old.handles[(_editHandle+2)%4].pointValue;
        NSPoint corner=old.handles[_editHandle].pointValue;
        CGFloat sx=fmax(.05,(p.x-pivot.x)/(corner.x-pivot.x));
        CGFloat sy=fmax(.05,(p.y-pivot.y)/(corner.y-pivot.y));
        transform=CGAffineTransformMake(sx,0,0,sy,pivot.x*(1-sx),pivot.y*(1-sy));
        if (a.tool==BloodSnapOverlayToolText) a.strokeWidth=fmin(18,fmax(1,(old.fontSize*sy-10)/3));
    }
    if (_editHandle<0 || old.handles.count==4) {
        a.startPt=CGPointApplyAffineTransform(old.startPt,transform);
        a.endPt=CGPointApplyAffineTransform(old.endPt,transform);
        [a.points removeAllObjects];
        for (NSValue *v in old.points) [a.points addObject:[NSValue valueWithPoint:CGPointApplyAffineTransform(v.pointValue,transform)]];
    } else if (_editHandle==2) a.bend=NSMakePoint(old.bend.x+dx,old.bend.y+dy);
    else if (_editHandle==1 || a.tool==BloodSnapOverlayToolCounter) a.endPt=p;
    else a.startPt=p;
    [self syncAnnotationsViewFrame];
    [self syncEffectPreviewLayers];
    [_annotationsView setNeedsDisplay:YES];
}

- (void)updateHoveredSnapAt:(NSPoint)pt {
    _hasHoveredSnap = NO;
    if (_hasSelection || captureSession.snapDisabled || !NSPointInRect(pt, self.bounds)) return;
    NSRect window = self.bounds;
    pid_t pid = 0;
    CGPoint origin = _quartzOrigin;
    for (NSValue *v in _snapRects) {
        NSRect r = v.rectValue;
        if (!NSPointInRect(pt, r)) continue;
        window = NSIntersectionRect(r, self.bounds);
        NSValue *global = [NSValue valueWithRect:NSOffsetRect(r, origin.x, origin.y)];
        pid = captureSession.owners[global].intValue;
        break;
    }
    _hasHoveredSnap = YES;
    if (!NSEqualRects(_indexedWindow,window)) {
        _indexedWindow=window;
        _snapIndex=[NSMutableOrderedSet orderedSet];
        _manualTier=nil;
    }
    _snapStack=bloodsnap_snap_stack(_snapIndex.array,pt,window);
    if (_manualTier && ![_snapStack containsObject:_manualTier]) _manualTier=nil;
    _hoveredSnapRect=(_manualTier ?: _snapStack.firstObject).rectValue;
    if (!NSPointInRect(pt, NSInsetRect(window, 5, 5))) return;
    if (_queryPending || !_backdropImage || _isDraggingSelection) return;
    _queryPending = YES;
    CGImageRef image = CGImageRetain(_backdropImage);
    CGFloat scale = _scale;
    __weak BloodSnapOverlayView *weakSelf = self;
    BOOL prefetch = !_snapIndex.count;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0), ^{
        NSArray *index = bloodsnap_ax_index(pid, pt, origin, window, prefetch);
        CGRect target = bloodsnap_snap_stack(index,pt,window).firstObject.rectValue;
        if (CGRectIsEmpty(target) || target.size.width * target.size.height > window.size.width * window.size.height * 0.15) {
            CGRect visual = bloodsnap_visual_target(image, scale, pt, CGRectIsEmpty(target) ? window : target);
            if (!CGRectIsEmpty(visual)) target = visual;
        }
        CGImageRelease(image);
        dispatch_async(dispatch_get_main_queue(), ^{
            BloodSnapOverlayView *view = weakSelf;
            if (!view) return;
            view->_queryPending = NO;
            if (captureSession.active != view || captureSession.snapDisabled || view->_hasSelection || view->_isDraggingSelection) return;
            if (NSEqualRects(window,view->_indexedWindow)) {
                [view->_snapIndex addObjectsFromArray:index];
                while (view->_snapIndex.count>256) [view->_snapIndex removeObjectAtIndex:0];
            }
            if (!NSEqualPoints(pt, view->_mousePt)) {
                [view updateHoveredSnapAt:view->_mousePt];
                return;
            }
            NSMutableOrderedSet *options = [view->_snapIndex mutableCopy];
            if (!NSEqualRects(target,window)) [options addObject:[NSValue valueWithRect:target]];
            view->_snapStack=bloodsnap_snap_stack(options.array,pt,window);
            view->_hoveredSnapRect=(view->_manualTier ?: view->_snapStack.firstObject).rectValue;
            [view ensureSnapAnimationRunning];
            [view syncVeilLayers];
            [view syncSnapBorderLayer];
        });
    });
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
    if (_pinCompletion) {
        sx=_imgW/NSWidth(_selectionRect);
        sy=_imgH/NSHeight(_selectionRect);
        px0=py0=0;
        px1=_imgW; py1=_imgH;
    }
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
    if (_annotations.count == 0 && (!_detachCrop || (_imgW==cw && _imgH==ch))) {
        return croppedImg;
    }

    CGBitmapInfo format = (CGBitmapInfo)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big;
    CGContextRef ctx = CGBitmapContextCreate(NULL, cw, ch, 8, (size_t)cw * 4u, CGImageGetColorSpace(croppedImg), format);
    if (!ctx) { CGImageRelease(croppedImg); return NULL; }
    CGContextDrawImage(ctx, CGRectMake(0, 0, cw, ch), croppedImg);
    CGImageRelease(croppedImg);

    for (BloodSnapOverlayAnnotation *ann in _annotations) {
        int kind = ann.tool == BloodSnapOverlayToolMosaic ? BLOODSNAP_CMD_MOSAIC : ann.tool == BloodSnapOverlayToolBlur ? BLOODSNAP_CMD_BLUR : 0;
        if (!kind) continue;
        NSRect rect = NSOffsetRect(bloodsnap_norm_rect(ann.startPt, ann.endPt), -NSMinX(_selectionRect), -NSMinY(_selectionRect));
        double strength = fmax(6, round(4 + ann.strokeWidth * 1.8));
        if (!bloodsnap_apply_rgba_effect(ctx, kind, rect, _scale, strength)) {
            CGContextRelease(ctx);
            return NULL;
        }
    }
    if (_pinCompletion) CGContextTranslateCTM(ctx,-NSMinX(_selectionRect)*sx,ch+NSMinY(_selectionRect)*sy);
    else CGContextTranslateCTM(ctx,-px0,ch+(CGFloat)py0);
    CGContextScaleCTM(ctx,sx,-sy);
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithCGContext:ctx flipped:YES];
    [_annotationsView drawObjects:_annotations draft:nil context:ctx dirty:_selectionRect];
    [NSGraphicsContext restoreGraphicsState];
    CGImageRef result = CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    return result;
}

#include "overlay_effect_actions.h"
#include "overlay_save.h"

- (void)finishWithEventKind:(uint32_t)eventKind {
    if (_pinCompletion) {
        BOOL cancel=eventKind==BLOODSNAP_EVENT_OVERLAY_CANCEL;
        if (!cancel && _redactionRunning) { NSBeep(); return; }
        [self finishText:!cancel];
        CGImageRef output=cancel ? NULL : [self newFinishedImage];
        if (!cancel && !output) { NSBeep(); return; }
        _pinCompletion(output);
        _pinCompletion=nil;
        if (output) CGImageRelease(output);
        bloodsnap_close_overlay_on_main();
        return;
    }
    if (eventKind == BLOODSNAP_EVENT_OVERLAY_CANCEL || !_hasSelection || _backdropImage == NULL) {
        bloodsnap_close_overlay_on_main();
        (void)bloodsnap_mac_event_push(BLOODSNAP_EVENT_OVERLAY_CANCEL, 0, 0, 0, 0, 0u, 0u);
        return;
    }

    uint32_t cw = 0u, ch = 0u;
    if (_redactionRunning) {
        [self showRedactionStatus:bloodsnap_ui(@"正在识别敏感信息，请稍候",@"正在辨識敏感資訊，請稍候",@"Wait for redaction to finish")];
        return;
    }
    // A subimage can retain the full display bitmap for the lifetime of a pin.
    _detachCrop=eventKind==BLOODSNAP_EVENT_OVERLAY_PIN && !_effects.active;
    CGImageRef finalImg = eventKind == BLOODSNAP_EVENT_OVERLAY_OCR ? [self copyCroppedAnnotatedCGImage:NULL height:NULL] : [self newFinishedImage];
    _detachCrop=NO;
    if (finalImg) {
        cw = (uint32_t)CGImageGetWidth(finalImg);
        ch = (uint32_t)CGImageGetHeight(finalImg);
    }
    if (finalImg == NULL || cw == 0u || ch == 0u) {
        if (finalImg != NULL) CGImageRelease(finalImg);
        bloodsnap_close_overlay_on_main();
        (void)bloodsnap_mac_event_push(BLOODSNAP_EVENT_OVERLAY_CANCEL, 0, 0, 0, 0, 0u, 0u);
        return;
    }

    if (_displayID) { lastDisplay = _displayID; lastSelection = _selectionRect; }
    double savedScale = _scale;
    int64_t scale_x100 = (int64_t)llround(savedScale * 100.0);
    int32_t csTag = _colorSpaceTag;

    /* Fast native zero-Blood-malloc paths for Pin, Copy, and Save */
    if (eventKind == BLOODSNAP_EVENT_OVERLAY_PIN) {
        bloodsnap_close_overlay_on_main();
        uint32_t pinId = 0u;
        (void)bloodsnap_pin_show_cgimage_on_main(finalImg, savedScale, NAN, NAN, &pinId);
        CGImageRelease(finalImg);
        bloodsnap_mac_reclaim_memory();
        return;
    }

    if (eventKind == BLOODSNAP_EVENT_OVERLAY_COPY) {
        NSData *pngData = bloodsnap_overlay_encode_png_data(finalImg, savedScale);
        BOOL copied = NO;
        if (pngData != nil && pngData.length > 0) {
            int32_t crc = bloodsnap_mac_clipboard_write_smart(pngData.bytes, pngData.length, NULL, 0, 3);
            copied = (crc == BLOODSNAP_MAC_OK);
        }
        bloodsnap_close_overlay_on_main();
        if (copied) {
            NSString *qaTitle = [NSString stringWithFormat:@"BloodSnap %ux%u", cw, ch];
            NSData *qaUtf8 = [qaTitle dataUsingEncoding:NSUTF8StringEncoding];
            if (bloodsnap_mac_show_thumbnail()) {
                (void)bloodsnap_mac_quick_access_show_cgimage((void *)finalImg, (const uint8_t *)qaUtf8.bytes, (uint64_t)qaUtf8.length);
            }
            bloodsnap_mac_history_add(pngData.bytes, pngData.length);
            bloodsnap_mac_event_push(BLOODSNAP_EVENT_OVERLAY_COPIED_META, cw, ch, scale_x100, csTag, 0, 0);
        }
        CGImageRelease(finalImg);
        bloodsnap_mac_reclaim_memory();
        return;
    }

    if (eventKind == BLOODSNAP_EVENT_OVERLAY_SAVE) {
        bloodsnap_close_overlay_on_main();
        BOOL jpeg = bloodsnap_mac_save_as_jpeg();
        NSURL *folder=_saveFolder ?: bloodsnap_save_directory();
        NSURL *destination=nil;
        if (_quickSave && [NSFileManager.defaultManager isWritableFileAtPath:folder.path] && [folder hasDirectoryPath]) {
            NSString *name=[NSString stringWithFormat:@"BloodSnap-%@.%@", NSUUID.UUID.UUIDString, jpeg?@"jpg":@"png"];
            destination=[folder URLByAppendingPathComponent:name];
        } else {
            NSSavePanel *panel = [NSSavePanel savePanel];
            panel.canCreateDirectories = YES;
            panel.directoryURL=folder;
            panel.allowedContentTypes = jpeg ? @[UTTypeJPEG, UTTypePNG] : @[UTTypePNG, UTTypeJPEG];
            panel.nameFieldStringValue = [NSString stringWithFormat:@"BloodSnap-%ux%u.%@", cw, ch, jpeg ? @"jpg" : @"png"];
            if (@available(macOS 14.0, *)) [NSApp activate];
            else [NSApp activateIgnoringOtherApps:YES];
            if ([panel runModal] == NSModalResponseOK) destination=panel.URL;
        }
        if (destination.isFileURL) {
            NSString *ext = destination.pathExtension.lowercaseString;
            bool isJpeg = ([ext isEqualToString:@"jpg"] || [ext isEqualToString:@"jpeg"]);
            if (bloodsnap_overlay_write_cgimage_file(finalImg, savedScale, destination, isJpeg)) {
                NSData *saved = [NSData dataWithContentsOfURL:destination options:NSDataReadingMappedIfSafe error:nil];
                bloodsnap_mac_history_add(saved.bytes, saved.length);
                if (bloodsnap_mac_copy_after_save()) {
                    NSData *png = isJpeg ? bloodsnap_overlay_encode_png_data(finalImg, savedScale) : saved;
                    if (png.length) bloodsnap_mac_clipboard_write_smart(png.bytes, png.length, NULL, 0, 3);
                }
                NSData *pathUtf8 = [destination.path dataUsingEncoding:NSUTF8StringEncoding];
                (void)bloodsnap_mac_event_push_bytes(
                    BLOODSNAP_EVENT_OVERLAY_SAVED_META,
                    (int64_t)cw, (int64_t)ch, scale_x100, (int64_t)csTag,
                    (const uint8_t *)pathUtf8.bytes, (uint64_t)pathUtf8.length
                );
            } else [self showRedactionStatus:bloodsnap_ui(@"截图保存失败",@"截圖儲存失敗",@"Could not save screenshot")];
        }
        CGImageRelease(finalImg);
        bloodsnap_mac_reclaim_memory();
        return;
    }

    /* BLOODSNAP_EVENT_OVERLAY_OCR: close overlay immediately (0 ms) and run async warm Vision worker */
    BloodSnapOverlayLang savedLang = _lang;
    NSRect anchor=[self.window convertRectToScreen:[self convertRect:_selectionRect toView:nil]];
    NSInteger recognition=_recognitionMode;
    bloodsnap_close_overlay_on_main();
    if (recognition==2 || recognition==3 || recognition==4) {
        bloodsnap_language_image(finalImg,savedScale,(int)recognition,anchor);
        CGImageRelease(finalImg);
        return;
    }
    const char *ocrToastBody = (savedLang == BloodSnapLangEn)
        ? "Recognizing text..."
        : ((savedLang == BloodSnapLangZhHant) ? "正在辨識文字..." : "正在识字...");
    (void)bloodsnap_mac_show_toast(
        BLOODSNAP_TOAST_TITLE(" OCR"),
        (const uint8_t *)ocrToastBody, (uint64_t)strlen(ocrToastBody),
        1200u
    );
    int32_t arc = bloodsnap_mac_vision_ocr_async_cgimage((void *)finalImg, savedScale, 1, 1, anchor);
    CGImageRelease(finalImg);
    if (arc != BLOODSNAP_MAC_OK) {
        (void)bloodsnap_mac_event_push(BLOODSNAP_EVENT_OVERLAY_CANCEL, 0, 0, 0, 0, 0u, 0u);
    }
}

- (void)startLiveSelection:(uint32_t)action {
    if (!_hasSelection || !_displayID || NSWidth(_selectionRect)<32 || NSHeight(_selectionRect)<32) {
        [self showRedactionStatus:bloodsnap_ui(@"请框选至少 32 × 32 点的区域",@"請框選至少 32 × 32 點的區域",@"Select at least 32 × 32 points")];
        return;
    }
    NSPoint origin=CGDisplayBounds(_displayID).origin;
    NSRect region=NSOffsetRect(_selectionRect,origin.x,origin.y);
    uint32_t number=_displayID;
    bloodsnap_close_overlay_on_main();
    [CATransaction flush];
    if (action==BLOODSNAP_EVENT_MENU_LONG_SHOT) {
        bloodsnap_mac_reclaim_memory();
        bloodsnap_mac_longshot_launch(number,region);
        return;
    }
    NSData *display=[@(number).stringValue dataUsingEncoding:NSUTF8StringEncoding];
    bloodsnap_mac_event_push_bytes(action,llround(NSMinX(region)),llround(NSMinY(region)),llround(NSWidth(region)),llround(NSHeight(region)),display.bytes,display.length);
}

- (void)handleActionBarClick:(int)aid {
    [self finishText:YES];
    if (aid == BLOODSNAP_BAR_LONGSHOT) { [self startLiveSelection:BLOODSNAP_EVENT_MENU_LONG_SHOT]; return; }
    if (aid == BLOODSNAP_BAR_RECORD) {
        [self startLiveSelection:(NSEvent.modifierFlags & NSEventModifierFlagOption) ? BLOODSNAP_EVENT_MENU_RECORD_GIF : BLOODSNAP_EVENT_MENU_RECORD_MP4];
        return;
    }
    if (aid == BLOODSNAP_BAR_FORMULA || aid == BLOODSNAP_BAR_TRANSLATE) {
        _recognitionMode = aid == BLOODSNAP_BAR_FORMULA ? 2 : 3;
        [self finishWithEventKind:BLOODSNAP_EVENT_OVERLAY_OCR];
        _recognitionMode = 0;
        return;
    }
    if (aid==BLOODSNAP_BAR_SAVE_AS) {
        NSRect button=[_toolbarView buttonRectForAction:aid];
        [[self saveMenu] popUpMenuPositioningItem:nil atLocation:NSMakePoint(NSMinX(button),NSMaxY(button)) inView:_toolbarView];
        return;
    }
    _quickSave = aid==BLOODSNAP_BAR_SAVE;
    if (aid >= 1 && aid <= BloodSnapOverlayToolEraser) {
        BloodSnapOverlayTool chosen = _variants[aid];
        BloodSnapOverlayTool next = (_activeTool == chosen) ? BloodSnapOverlayToolSelect : chosen;
        [self setActiveToolAndSync:next];
        return;
    }
    if (aid==BLOODSNAP_BAR_UNDO || aid==BLOODSNAP_BAR_REDO) { [self restoreAnnotations:aid==BLOODSNAP_BAR_REDO]; return; }
    if (aid==BLOODSNAP_BAR_WATERMARK) { [self bloodsnapShowEffects]; return; }
    if (aid==BLOODSNAP_BAR_CORNER) { [self bloodsnapShowCorner]; return; }
    if (aid==BLOODSNAP_BAR_BACKDROP) { [self bloodsnapShowBackdrop]; return; }
    if (aid == BLOODSNAP_BAR_PIN)    { [self finishWithEventKind:BLOODSNAP_EVENT_OVERLAY_PIN]; return; }
    if (aid == BLOODSNAP_BAR_OCR)    { [self finishWithEventKind:BLOODSNAP_EVENT_OVERLAY_OCR]; return; }
    if (aid == BLOODSNAP_BAR_SAVE)   { [self finishWithEventKind:BLOODSNAP_EVENT_OVERLAY_SAVE]; return; }
    if (aid == BLOODSNAP_BAR_COPY)   { [self finishWithEventKind:BLOODSNAP_EVENT_OVERLAY_COPY]; return; }
    if (aid == BLOODSNAP_BAR_CANCEL) { [self finishWithEventKind:BLOODSNAP_EVENT_OVERLAY_CANCEL]; return; }
}

/* ---- Input Handling (ZERO full-screen invalidation!) ---- */

- (void)mouseMoved:(NSEvent *)event {
    [self activateDisplay];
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
    [self activateDisplay];
    NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
    _mousePt = pt;
    _hasMouse = YES;

    [self finishText:YES];
    if (_windowPending) return;
    /* 1. Action bar click first */
    if (!_toolbarView.hidden && NSPointInRect(pt, _toolbarView.frame)) {
        NSPoint localPt = NSMakePoint(pt.x - _toolbarView.frame.origin.x, pt.y - _toolbarView.frame.origin.y);
        if (localPt.x < 16) { _draggingBar=YES; _barOffset=localPt; return; }
        int aid = [_toolbarView hitTestActionAtLocalPoint:localPt outButtonRect:NULL];
        if (aid != BLOODSNAP_BAR_NONE) {
            [self handleActionBarClick:aid];
        }
        return;
    }

    if (!_hasSelection && !_eyedropper && (event.modifierFlags & NSEventModifierFlagOption)) {
        [self captureWindowAt:pt pin:NO];
        return;
    }
    if (!_pinCompletion && (_eyedropper || (_hasSelection && (event.modifierFlags & NSEventModifierFlagOption)))) {
        [self copyCursorValue:NO];
        return;
    }
    [_effects dismiss];
    if (_hasSelection && NSPointInRect(pt,_selectionRect)) {
        _edited=NO;
        if (_activeTool==BloodSnapOverlayToolEraser) {
            _erasing=YES; _dragOrigin=pt; [self eraseAt:pt]; return;
        }
        _editHandle=-1;
        BloodSnapOverlayAnnotation *hit=nil;
        NSArray<NSValue *> *handles=_annotationsView.selected.handles;
        for (NSUInteger i=0;i<handles.count;i++) {
            NSPoint q=handles[i].pointValue;
            if (hypot(pt.x-q.x,pt.y-q.y)<=6) { hit=_annotationsView.selected; _editHandle=i; break; }
        }
        if (!hit && !(event.modifierFlags & NSEventModifierFlagOption)) {
            for (BloodSnapOverlayAnnotation *a in _annotations.reverseObjectEnumerator) {
                if ([a contains:pt tolerance:4]) { hit=a; break; }
            }
        }
        if (hit) {
            _annotationsView.selected=hit;
            [self setActiveToolAndSync:hit.tool];
            [self syncAnnotationsViewFrame];
            if (hit.tool==BloodSnapOverlayToolText && event.clickCount==2) [self beginText:hit];
            else { _dragOriginal=[hit copy]; _dragOrigin=pt; }
            return;
        }
        if (_annotationsView.selected) {
            _annotationsView.selected=nil;
            [self buildStyles]; [_annotationsView setNeedsDisplay:YES];
        }
    }
    /* 2. Double-click inside selection copies immediately */
    if (event.clickCount == 2 && _hasSelection && _activeTool == BloodSnapOverlayToolSelect && NSPointInRect(pt, _selectionRect)) {
        [self finishWithEventKind:BLOODSNAP_EVENT_OVERLAY_COPY];
        return;
    }

    /* 3. Start initial selection (ensure snap under cursor is known even on a zero-move first click) */
    if (!_hasSelection) {
        [self pauseSnapAnimation];
        if (!_hasHoveredSnap) {
            [self updateHoveredSnapAt:pt];
        }
        if (_caliper && _backdropImage) {
            _measured=[_caliper measure:_backdropImage point:pt bounds:self.bounds];
            if (NSWidth(_measured)>=8 && NSHeight(_measured)>=8) {
                _hoveredSnapRect=_measured;
                _hasHoveredSnap=YES;
            }
            [_caliper removeFromSuperlayer];
            _caliper=nil;
        }
        _isDraggingSelection = YES;
        _dragOrigin = pt;
        _activeHandle = BloodSnapHandleNone;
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
    if (_activeTool != BloodSnapOverlayToolSelect && NSPointInRect(pt, _selectionRect)) {
        BloodSnapOverlayAnnotation *ann = [_styles[_activeTool] copy];
        ann.startPt = pt;
        ann.endPt = pt;
        if (_activeTool == BloodSnapOverlayToolPen || _activeTool==BloodSnapOverlayToolHighlight) {
            [ann.points addObject:[NSValue valueWithPoint:pt]];
        } else if (_activeTool == BloodSnapOverlayToolCounter) ann.counterIndex = _nextCounter;
        _draftAnnotation = ann;
        BOOL isGpuEffect = (_activeTool == BloodSnapOverlayToolMosaic || _activeTool == BloodSnapOverlayToolBlur);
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

    if (_pinCompletion) return;
    /* 5. Selection resize/move or start a fresh selection outside */
    BloodSnapOverlayHandle h = [self hitTestHandles:pt];
    if (h != BloodSnapHandleNone) {
        _isDraggingSelection = YES;
        _activeHandle = h;
        _dragOrigin = pt;
        _dragStartRect = _selectionRect;
    } else {
        [self pauseSnapAnimation];
        _hasSelection = NO;
        [_annotations removeAllObjects];
        [_undoSteps removeAllObjects]; [_redoSteps removeAllObjects];
        _annotationsView.selected=nil;
        _toolbarView.canRedo=NO;
        _draftAnnotation = nil;
        _annotationsView.draftAnnotationRef = nil;
        _nextCounter = 1;
        _activeTool = BloodSnapOverlayToolSelect;
        _isDraggingSelection = YES;
        _activeHandle = BloodSnapHandleNone;
        _dragOrigin = pt;
        _selectionRect = NSMakeRect(pt.x, pt.y, 1.0, 1.0);
    }
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    [_toolbarView setActiveTool:_activeTool];
    [_toolbarView setCanUndo:_undoSteps.count>0];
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

    if (_draggingBar) {
        CGFloat x=fmax(0,fmin(self.bounds.size.width-_toolbarView.frame.size.width,pt.x-_barOffset.x));
        CGFloat y=fmax(0,fmin(self.bounds.size.height-_toolbarView.frame.size.height,pt.y-_barOffset.y));
        [_toolbarView setFrameOrigin:NSMakePoint(x,y)];
        [self positionStyles];
        [self positionPills];
        return;
    }
    if (_dragOriginal) { [self editTo:pt]; return; }
    if (_erasing) {
        CGFloat dx=pt.x-_dragOrigin.x, dy=pt.y-_dragOrigin.y;
        NSInteger n=MAX(1,ceil(hypot(dx,dy)/5));
        for (NSInteger i=1;i<=n;i++) [self eraseAt:NSMakePoint(_dragOrigin.x+dx*i/n,_dragOrigin.y+dy*i/n)];
        _dragOrigin=pt;
        return;
    }
    if (_draftAnnotation != nil) {
        NSPoint origin=_draftAnnotation.startPt;
        if (event.modifierFlags & NSEventModifierFlagShift) {
            CGFloat dx=pt.x-origin.x,dy=pt.y-origin.y;
            if (_activeTool==BloodSnapOverlayToolRect || _activeTool==BloodSnapOverlayToolEllipse) {
                CGFloat side=fmax(fabs(dx),fabs(dy));
                pt=NSMakePoint(origin.x+copysign(side,dx),origin.y+copysign(side,dy));
            } else if (_activeTool==BloodSnapOverlayToolLine || _activeTool==BloodSnapOverlayToolArrow) {
                CGFloat angle=round(atan2(dy,dx)/M_PI_4)*M_PI_4;
                pt=NSMakePoint(origin.x+hypot(dx,dy)*cos(angle),origin.y+hypot(dx,dy)*sin(angle));
            }
        }
        _draftAnnotation.endPt = pt;
        if (_draftAnnotation.tool == BloodSnapOverlayToolMosaic || _draftAnnotation.tool == BloodSnapOverlayToolBlur) {
            [CATransaction begin];
            [CATransaction setDisableActions:YES];
            [self syncEffectPreviewLayers];
            [CATransaction commit];
            return;
        }
        if (_draftAnnotation.points.count) {
            NSPoint last=_draftAnnotation.points.lastObject.pointValue;
            CGFloat dx=pt.x-last.x,dy=pt.y-last.y;
            NSInteger n=MAX(1,ceil(hypot(dx,dy)/3));
            for (NSInteger i=1;i<=n;i++) [_draftAnnotation.points addObject:[NSValue valueWithPoint:NSMakePoint(last.x+dx*i/n,last.y+dy*i/n)]];
        }
        NSRect nowRect = [_draftAnnotation boundingRect];
        NSRect dirty = NSUnionRect(_draftPrevDirtyRect, nowRect);
        _draftPrevDirtyRect = nowRect;
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        [self invalidateAnnotationsInOverlayRect:_draftAnnotation.tool==BloodSnapOverlayToolSpotlight ? _selectionRect : dirty];
        [CATransaction commit];
        return;
    }

    if (!_isDraggingSelection) return;

    if (_activeHandle == BloodSnapHandleNone) {
        NSRect r = bloodsnap_norm_rect(_dragOrigin, pt);
        if (r.size.width >= 3.0 || r.size.height >= 3.0) {
            _hasSelection = YES;
            _selectionRect = [self clampRectToBounds:r];
        }
    } else if (_activeHandle == BloodSnapHandleBody) {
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

        if (_activeHandle == BloodSnapHandleTopLeft || _activeHandle == BloodSnapHandleLeft || _activeHandle == BloodSnapHandleBottomLeft) {
            minX = fmin(maxX - minSz, fmax(0.0, minX + dx));
        }
        if (_activeHandle == BloodSnapHandleTopRight || _activeHandle == BloodSnapHandleRight || _activeHandle == BloodSnapHandleBottomRight) {
            maxX = fmax(minX + minSz, fmin(self.bounds.size.width, maxX + dx));
        }
        if (_activeHandle == BloodSnapHandleTopLeft || _activeHandle == BloodSnapHandleTop || _activeHandle == BloodSnapHandleTopRight) {
            minY = fmin(maxY - minSz, fmax(0.0, minY + dy));
        }
        if (_activeHandle == BloodSnapHandleBottomLeft || _activeHandle == BloodSnapHandleBottom || _activeHandle == BloodSnapHandleBottomRight) {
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

    if (_draggingBar) { _draggingBar=NO; return; }
    if (_erasing || _dragOriginal) {
        _erasing=NO; _dragOriginal=nil;
        if (_edited) [self refreshAnnotations];
        return;
    }
    if (_draftAnnotation != nil) {
        BloodSnapOverlayAnnotation *done = _draftAnnotation;
        _draftAnnotation = nil;
        _annotationsView.draftAnnotationRef = nil;
        if (done.tool==BloodSnapOverlayToolText) {
            [_annotationsView setNeedsDisplay:YES];
            [self beginText:done];
            return;
        }
        if (done.tool!=BloodSnapOverlayToolCounter && !done.points.count && NSEqualPoints(done.startPt,done.endPt)) {
            [self refreshAnnotations]; return;
        }
        [self checkpointAnnotations];
        [_annotations addObject:done];
        _annotationsView.selected=done;
        [self refreshAnnotations];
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
        if (_hasSelection) {
            uint32_t action=captureSession.action;
            if (action==BLOODSNAP_EVENT_MENU_TRANSLATE) [self handleActionBarClick:BLOODSNAP_BAR_TRANSLATE];
            if (action==BLOODSNAP_EVENT_MENU_CAPTURE_OCR) [self finishWithEventKind:BLOODSNAP_EVENT_OVERLAY_OCR];
            if (action==BLOODSNAP_EVENT_MENU_LONG_SHOT || action==BLOODSNAP_EVENT_MENU_RECORD_MP4 || action==BLOODSNAP_EVENT_MENU_RECORD_GIF)
                [self startLiveSelection:action];
        }
    }
}

- (void)rightMouseDown:(NSEvent *)event {
    (void)event;
    [self finishWithEventKind:BLOODSNAP_EVENT_OVERLAY_CANCEL];
}

- (void)flagsChanged:(NSEvent *)event {
    _optionHeld = (event.modifierFlags & NSEventModifierFlagOption) != 0;
    [self syncMagnifier];
}

- (void)copyCursorValue:(BOOL)coordinate {
    if (!_hasMouse || !_backdropImage) return;
    [self sampleCursor];
    NSString *value = coordinate ? _magnifierView.coordinateText : _magnifierView.colorText;
    if (!value || bloodsnap_mac_clipboard_write_text((const uint8_t *)value.UTF8String, [value lengthOfBytesUsingEncoding:NSUTF8StringEncoding]) != BLOODSNAP_MAC_OK) {
        NSBeep();
        return;
    }
    if (!_hasSelection) [self finishWithEventKind:BLOODSNAP_EVENT_OVERLAY_CANCEL];
}

- (void)keyDown:(NSEvent *)event {
    if (!(event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl))) {
        BOOL opt = (event.modifierFlags & NSEventModifierFlagOption) != 0;
        if (!_hasSelection && !opt) {
            if (event.keyCode==33 || event.keyCode==27) { [self stepSnap:-1]; return; }
            if (event.keyCode==30 || event.keyCode==24) { [self stepSnap:1]; return; }
        }
        if (!_pinCompletion && event.keyCode==3) {
            if (_hasSelection) [self usePill:2 delta:0 modifiers:event.modifierFlags];
            else if (opt) [self captureWindowAt:_mousePt pin:NO];
            else for (NSValue *v in _snapRects) {
                if (!NSPointInRect(_mousePt,v.rectValue)) continue;
                _selectionRect=NSIntersectionRect(self.bounds,v.rectValue);
                _hasSelection=YES;
                [self pauseSnapAnimation];
                [self syncVeilLayers]; [self syncSnapBorderLayer];
                [self syncSelectionChrome]; [self syncMagnifier];
                break;
            }
            return;
        }
        if (_pinCompletion && (event.keyCode==6 || event.keyCode==8 || event.keyCode==7 || event.keyCode==34)) return;
        if ((!opt && event.keyCode==6) || (event.keyCode==53 && _caliper)) {
            if (event.isARepeat) return;
            if (_caliper) { [_caliper removeFromSuperlayer]; _caliper=nil; }
            else { _caliper=[BloodSnapCaliper layer]; _caliper.frame=self.bounds; [self.layer addSublayer:_caliper]; }
            [self syncMagnifier];
            return;
        }
        if (_hasSelection && !opt) {
            if (event.keyCode == 11) { [self bloodsnapShowCorner]; return; }
            if (event.keyCode == 38) { [self bloodsnapShowEffects]; return; }
            if (event.keyCode == 5) { [self bloodsnapShowBackdrop]; return; }
        }
        if (event.keyCode == 8 && (!_hasSelection || opt || _eyedropper)) { [self copyCursorValue:NO]; return; }
        if (event.keyCode == 7) { [self copyCursorValue:YES]; return; }
        if (event.keyCode == 48) {
            [_magnifierView cycleFormat];
            [self syncMagnifier];
            return;
        }
        if (event.keyCode == 32 && !opt && !event.isARepeat) {
            captureSession.snapDisabled = !captureSession.snapDisabled;
            [self pauseSnapAnimation];
            [self updateHoveredSnapAt:_mousePt];
            _hasAnimatedSnap = _hasHoveredSnap;
            _animatedSnapRect = _hoveredSnapRect;
            [self syncVeilLayers];
            [self syncSnapBorderLayer];
            return;
        }
        if (event.keyCode == 34 && !opt) { _eyedropper = !_eyedropper; [self syncMagnifier]; return; }
        if (event.keyCode == 31 && !opt && !_hasSelection) { _loupeVisible = @(_magnifierView.hidden); [self syncMagnifier]; return; }
        if (event.keyCode == 5 && !_hasSelection) {
            _magnifierView.readoutView.relative = !_magnifierView.readoutView.relative;
            [self syncMagnifier];
            return;
        }
    }
    unsigned short keyCode = event.keyCode;
    NSEventModifierFlags mods = event.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
    BOOL cmd = (mods & NSEventModifierFlagCommand) != 0;
    BOOL ctrlOrOpt = (mods & (NSEventModifierFlagControl | NSEventModifierFlagOption)) != 0;
    NSString *chars = event.charactersIgnoringModifiers.lowercaseString ?: @"";

    if (keyCode == 53) { /* Escape */
        if ([_effects dismiss]) return;
        if (_annotationsView.selected || _activeTool) {
            [self setActiveToolAndSync:BloodSnapOverlayToolSelect];
            return;
        }
        [self finishWithEventKind:BLOODSNAP_EVENT_OVERLAY_CANCEL];
        return;
    }
    if (_pinCompletion && (keyCode==36 || keyCode==76 || [chars isEqual:@"s"] || [chars isEqual:@"p"])) {
        [self finishWithEventKind:BLOODSNAP_EVENT_OVERLAY_PIN];
        return;
    }
    if (_pinCompletion && [@[@"c",@"o",@"t",@"y"] containsObject:chars]) return;
    if ((keyCode==36 || keyCode==76) && (mods & NSEventModifierFlagShift) && !cmd) {
        [self captureWindowAt:_hasSelection ? NSMakePoint(NSMidX(_selectionRect),NSMidY(_selectionRect)) : _mousePt pin:(mods & NSEventModifierFlagOption)!=0];
        return;
    }
    if (keyCode == 36 || keyCode == 76) { /* Return / Keypad Enter */
        [self finishWithEventKind:BLOODSNAP_EVENT_OVERLAY_COPY];
        return;
    }
    if (cmd && [chars isEqualToString:@"c"]) {
        [self finishWithEventKind:BLOODSNAP_EVENT_OVERLAY_COPY];
        return;
    }
    if (cmd && [chars isEqualToString:@"s"]) {
        [self saveAs:nil];
        return;
    }
    if (cmd && [chars isEqualToString:@"b"] && _activeTool==BloodSnapOverlayToolText) {
        [self changeStyle:(NSControl *)[_subbar viewWithTag:BloodSnapStyleCapsule]];
        return;
    }
    if (cmd && [chars isEqualToString:@"z"]) {
        [self restoreAnnotations:(mods & NSEventModifierFlagShift)!=0];
        return;
    }
    if (!cmd && !(mods & NSEventModifierFlagControl) && [chars isEqualToString:@"y"] && _hasSelection) {
        _recognitionMode=(mods & NSEventModifierFlagOption)?4:3;
        [self finishWithEventKind:BLOODSNAP_EVENT_OVERLAY_OCR];
        _recognitionMode=0;
        return;
    }
    if (!cmd && !ctrlOrOpt) {
        /* Confirm / Export / Exit shortcuts */
        if ([chars isEqualToString:@"p"]) { [self finishWithEventKind:BLOODSNAP_EVENT_OVERLAY_PIN]; return; }
        if ([chars isEqualToString:@"o"]) { [self finishWithEventKind:BLOODSNAP_EVENT_OVERLAY_OCR]; return; }
        if ([chars isEqualToString:@"c"]) { [self finishWithEventKind:BLOODSNAP_EVENT_OVERLAY_COPY]; return; }
        if ([chars isEqualToString:@"s"]) { [self handleActionBarClick:BLOODSNAP_BAR_SAVE]; return; }
        if ([chars isEqualToString:@"t"]) { [self handleActionBarClick:(mods & NSEventModifierFlagShift)?BLOODSNAP_BAR_FORMULA:BLOODSNAP_BAR_OCR]; return; }
        if ([chars isEqualToString:@"q"]) { [self finishWithEventKind:BLOODSNAP_EVENT_OVERLAY_CANCEL]; return; }

        if (!_hasSelection) return;
        if ((keyCode==51 || keyCode==117) && _annotationsView.selected) {
            [self checkpointAnnotations];
            [_annotations removeObject:_annotationsView.selected];
            _annotationsView.selected=nil;
            [self refreshAnnotations];
            return;
        }
        if ([chars isEqualToString:@"k"] && _activeTool==BloodSnapOverlayToolText) {
            [self changeStyle:(NSControl *)[_subbar viewWithTag:BloodSnapStyleCapsule]];
            return;
        }
        BOOL shift=(mods & NSEventModifierFlagShift)!=0;
        NSDictionary *shortcuts=@{@"0":@(BloodSnapOverlayToolText), @"w":@(BloodSnapOverlayToolText),
            @"1":@(BloodSnapOverlayToolRect), @"r":@(shift ? BloodSnapOverlayToolEllipse : BloodSnapOverlayToolRect),
            @"2":@(BloodSnapOverlayToolEllipse), @"3":@(BloodSnapOverlayToolArrow), @"a":@(BloodSnapOverlayToolArrow),
            @"4":@(BloodSnapOverlayToolLine), @"5":@(BloodSnapOverlayToolPen), @"d":@(shift ? BloodSnapOverlayToolHighlight : BloodSnapOverlayToolPen),
            @"6":@(BloodSnapOverlayToolHighlight), @"7":@(BloodSnapOverlayToolCounter), @"n":@(BloodSnapOverlayToolCounter),
            @"8":@(BloodSnapOverlayToolMosaic), @"m":@(shift ? BloodSnapOverlayToolBlur : BloodSnapOverlayToolMosaic),
            @"9":@(BloodSnapOverlayToolBlur), @"e":@(BloodSnapOverlayToolEraser), @"v":@(BloodSnapOverlayToolSelect)};
        NSNumber *tool=shortcuts[chars];
        if (tool) [self setActiveToolAndSync:tool.integerValue];
    }
}

@end

/* ---- C Overlay Entrypoints ---- */

void bloodsnap_repeat_last_capture(void) {
    bloodsnap_close_overlay_on_main();
    if (!lastDisplay || !CGDisplayIsActive(lastDisplay)) {
        bloodsnap_mac_event_push(BLOODSNAP_EVENT_MENU_CAPTURE_AREA, 0, 0, 0, 0, 0, 0);
        return;
    }
    void *raw = NULL;
    double scale = 1;
    int32_t space = BLOODSNAP_CS_UNKNOWN;
    if (bloodsnap_mac_capture_display_cgimage(lastDisplay, &raw, &scale, &space) != BLOODSNAP_MAC_OK) {
        NSBeep();
        return;
    }
    CGImageRef image = raw;
    NSRect bounds = NSMakeRect(0, 0, CGImageGetWidth(image) / scale, CGImageGetHeight(image) / scale);
    BloodSnapOverlayView *view = [[BloodSnapOverlayView alloc] initWithFrame:bounds cgImage:image scale:scale colorSpace:space lang:BloodSnapLangZhHans snapRects:@[]];
    CGImageRelease(image);
    [view repeatSelection:lastSelection];
}

int32_t bloodsnap_mac_overlay_begin_cgimage(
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
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    CGImageRef rawImg = (CGImageRef)cgimage_ptr;
    size_t w = CGImageGetWidth(rawImg);
    size_t h = CGImageGetHeight(rawImg);
    if (w == 0 || h == 0 || w > 32768u || h > 32768u) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }

    @autoreleasepool {
        if (NSApp == nil) {
            return BLOODSNAP_MAC_ERR_NO_APP;
        }
        BloodSnapFrozenDisplay *frame = [BloodSnapFrozenDisplay new];
        frame.image = (__bridge id)rawImg;
        frame.scale = scale;
        frame.colorSpace = color_space;

        NSMutableArray<NSValue *> *snaps = [NSMutableArray arrayWithCapacity:(NSUInteger)(snap_f64_len / 4u)];
        uint64_t n_snaps = snap_f64_len / 4u;
        for (uint64_t i = 0u; i < n_snaps; i++) {
            const double *q = snap_rects_f64 + (i * 4u);
            NSRect sr = NSMakeRect((CGFloat)q[0], (CGFloat)q[1], (CGFloat)q[2], (CGFloat)q[3]);
            [snaps addObject:[NSValue valueWithRect:sr]];
        }

        return bloodsnap_begin_frozen_displays(@[frame], snaps, @{}, lang_tag, lang_len);
    }
}

int32_t bloodsnap_begin_frozen_displays(NSArray<BloodSnapFrozenDisplay *> *displays, NSArray<NSValue *> *snaps,
                                  NSDictionary<NSValue *, NSNumber *> *owners, const uint8_t *lang_tag, uint64_t lang_len) {
    if (!displays.count) return BLOODSNAP_MAC_ERR_FAILED;
    BloodSnapOverlayLang lang = bloodsnap_overlay_parse_lang(lang_tag, lang_len);
    __block int32_t rc = BLOODSNAP_MAC_OK;
    dispatch_block_t blk = ^{
        bloodsnap_close_overlay_on_main();
        captureSession = [BloodSnapCaptureSession new];
        captureSession.panels = [NSMutableArray array];
        captureSession.owners = owners;
        captureSession.observer = [NSNotificationCenter.defaultCenter addObserverForName:NSApplicationDidChangeScreenParametersNotification object:nil queue:NSOperationQueue.mainQueue usingBlock:^(__unused NSNotification *note) {
            bloodsnap_close_overlay_on_main();
            bloodsnap_mac_event_push(BLOODSNAP_EVENT_OVERLAY_CANCEL, 0, 0, 0, 0, 0, 0);
        }];
        for (BloodSnapFrozenDisplay *snapshot in displays) {
            @autoreleasepool {
                CGImageRef img = (__bridge CGImageRef)snapshot.image;
                double scale = snapshot.scale;
                int32_t color_space = snapshot.colorSpace;
                NSScreen *screen = snapshot.displayID ? nil : NSScreen.mainScreen;
                for (NSScreen *candidate in NSScreen.screens) {
                    if ([candidate.deviceDescription[@"NSScreenNumber"] unsignedIntValue] == snapshot.displayID) screen = candidate;
                }
                if (screen == nil) {
                    rc = BLOODSNAP_MAC_ERR_FAILED;
                    return;
                }
                NSRect frame = screen.frame;
                BloodSnapOverlayPanel *panel = [[BloodSnapOverlayPanel alloc]
                    initWithContentRect:frame
                              styleMask:(NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel)
                                backing:NSBackingStoreBuffered
                                  defer:NO];
                if (panel == nil) {
                    rc = BLOODSNAP_MAC_ERR_FAILED;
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
                if (captureSession.activity == nil) {
                    captureSession.activity = [[NSProcessInfo processInfo]
                        beginActivityWithOptions:(NSActivityUserInitiatedAllowingIdleSystemSleep | NSActivityLatencyCritical)
                                          reason:@"BloodSnap interactive high-refresh screenshot overlay"];
                }

                NSNumber *dispNum = screen.deviceDescription[@"NSScreenNumber"];
                CGRect dispBounds = (dispNum != nil)
                    ? CGDisplayBounds((CGDirectDisplayID)dispNum.unsignedIntValue)
                    : CGRectZero;
                NSArray<NSValue *> *localSnaps = bloodsnap_local_snaps(snaps,dispBounds.origin);

                double effScale = (scale > 0.0 && isfinite(scale)) ? scale : (double)screen.backingScaleFactor;
                BloodSnapOverlayView *view = [[BloodSnapOverlayView alloc]
                    initWithFrame:NSMakeRect(0.0, 0.0, frame.size.width, frame.size.height)
                          cgImage:img
                            scale:effScale
                       colorSpace:color_space
                             lang:lang
                        snapRects:localSnaps];
                panel.contentView = view;
                [view configureDisplay:dispNum.unsignedIntValue];
                [captureSession.panels addObject:panel];

                /* Non-activating panel grabs key & first-mouse immediately with zero activation swallow */
                [panel orderFrontRegardless];
                if (displays.count == 1) [view activateDisplay];

                /* Sync initial cursor & window auto-snap on frame 0 + warm up 1x1 sampler off-thread */
                NSPoint screenPt = [NSEvent mouseLocation];
                NSPoint winPt = [panel convertPointFromScreen:screenPt];
                NSPoint viewPt = [view convertPoint:winPt fromView:nil];
                if (NSPointInRect(viewPt, view.bounds)) {
                    [view syncInitialCursorAtPoint:viewPt];
                }
            }
        }
    };
    dispatch_block_t present = ^{
        blk();
        if (rc != BLOODSNAP_MAC_OK) bloodsnap_close_overlay_on_main();
    };
    if (NSThread.isMainThread) present(); else dispatch_sync(dispatch_get_main_queue(), present);
    return rc;
}

int32_t bloodsnap_mac_overlay_begin(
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
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    uint64_t expected = (uint64_t)w * (uint64_t)h * 4u;
    if (expected > BLOODSNAP_MAC_MAX_BUF_BYTES || len < expected) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    @autoreleasepool {
        if (NSApp == nil) {
            return BLOODSNAP_MAC_ERR_NO_APP;
        }
        CGImageRef img = bloodsnap_overlay_cgimage_from_rgba(rgba, w, h, true);
        if (img == NULL) {
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        int32_t rc = bloodsnap_mac_overlay_begin_cgimage(
            (void *)img,
            scale,
            BLOODSNAP_CS_SRGB,
            snap_rects_f64,
            snap_f64_len,
            (const uint8_t *)"zh-Hans",
            7u
        );
        CGImageRelease(img);
        return rc;
    }
}

void bloodsnap_mac_overlay_close(void) {
    @autoreleasepool {
        if ([NSThread isMainThread]) {
            bloodsnap_close_overlay_on_main();
        } else if (NSApp != nil) {
            dispatch_sync(dispatch_get_main_queue(), ^{
                @autoreleasepool {
                    bloodsnap_close_overlay_on_main();
                }
            });
        }
    }
}

/* ---- Offscreen Debug Snapshot of Toolbar + Hover Tooltip Pill ---- */

@interface BloodSnapOverlayPreviewCanvasView : NSView
@end
@implementation BloodSnapOverlayPreviewCanvasView
- (BOOL)isFlipped { return YES; }
@end

static int32_t bloodsnap_render_toolbar_snapshot_at_scale(NSString *outPath, BloodSnapOverlayLang lang, CGFloat scale) {
    BloodSnapOverlayToolbarView *toolbar = [[BloodSnapOverlayToolbarView alloc] initWithLang:lang scale:scale];
    BloodSnapOverlayTooltipView *tooltip = [[BloodSnapOverlayTooltipView alloc] initWithScale:scale];

    CGFloat barW = toolbar.frame.size.width;
    CGFloat barH = toolbar.frame.size.height;
    CGFloat canvasW = fmax(580.0, barW + 64.0);
    CGFloat canvasH = 148.0;

    BloodSnapOverlayPreviewCanvasView *canvas = [[BloodSnapOverlayPreviewCanvasView alloc]
        initWithFrame:NSMakeRect(0.0, 0.0, canvasW, canvasH)];
    canvas.wantsLayer = YES;
    canvas.layer.backgroundColor = bloodsnap_hex_cgcolor(0x11141Bu, 1.0);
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
    card.backgroundColor = bloodsnap_hex_cgcolor(0x181C26u, 1.0);
    card.borderColor = bloodsnap_hex_cgcolor(0xFFFFFFu, 0.10);
    card.borderWidth = 1.0;
    card.zPosition = 0.0;
    [canvas.layer addSublayer:card];

    CALayer *selHint = [CALayer layer];
    selHint.frame = CGRectMake(28.0, 24.0, canvasW - 56.0, 44.0);
    selHint.backgroundColor = bloodsnap_hex_cgcolor(0x232B3Cu, 0.55);
    selHint.borderColor = bloodsnap_hex_cgcolor(0x338FFAu, 0.85);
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
    [toolbar setActiveTool:BloodSnapOverlayToolArrow];
    [toolbar setHoveredAction:BLOODSNAP_BAR_TOOL_MOSAIC];
    NSRect btnLocal = [toolbar buttonRectForAction:BLOODSNAP_BAR_TOOL_MOSAIC];
    NSRect btnInCanvas = NSOffsetRect(btnLocal, toolbar.frame.origin.x, toolbar.frame.origin.y);
    [tooltip showText:[toolbar tooltipForAction:BLOODSNAP_BAR_TOOL_MOSAIC]
        forButtonRect:btnInCanvas
          toolbarRect:toolbar.frame
             inBounds:canvas.bounds];
    [CATransaction commit];

    [offscreenWin layoutIfNeeded];
    [canvas layoutSubtreeIfNeeded];
    [toolbar displayIfNeeded];
    [tooltip displayIfNeeded];
    [CATransaction flush];

    int32_t rc = BLOODSNAP_MAC_ERR_FAILED;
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
                    rc = BLOODSNAP_MAC_OK;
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

int32_t bloodsnap_mac_overlay_debug_render_toolbar(
    const uint8_t *out_png_path,
    uint64_t path_len,
    const uint8_t *lang_tag,
    uint64_t lang_len
) {
    if (out_png_path == NULL || path_len == 0u) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    @autoreleasepool {
        NSString *outPath = bloodsnap_overlay_copy_utf8(out_png_path, path_len);
        if (outPath.length == 0) return BLOODSNAP_MAC_ERR_INVALID_ARG;
        BloodSnapOverlayLang lang = bloodsnap_overlay_parse_lang(lang_tag, lang_len);

        __block int32_t rc = BLOODSNAP_MAC_ERR_FAILED;
        dispatch_block_t blk = ^{
            @autoreleasepool {
                NSApplication *app = [NSApplication sharedApplication];
                [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
                rc = bloodsnap_render_toolbar_snapshot_at_scale(outPath, lang, 2.0);
                if (rc == BLOODSNAP_MAC_OK && [outPath containsString:@"overlay-toolbar-"]) {
                    NSString *p1x = [outPath stringByReplacingOccurrencesOfString:@"overlay-toolbar-"
                                                                       withString:@"overlay-toolbar-1x-"];
                    (void)bloodsnap_render_toolbar_snapshot_at_scale(p1x, lang, 1.0);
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

@class BloodSnapPinPanel;

@interface BloodSnapPinView : NSView <NSDraggingSource> {
    CGImageRef _image;
}
@property (nonatomic, weak) BloodSnapPinPanel *pinPanel;
- (instancetype)initWithFrame:(NSRect)frame image:(CGImageRef)image;
- (void)releaseImage;
- (void)deferHideBar;
- (void)performBarAction:(NSInteger)index modifiers:(NSEventModifierFlags)flags;
@end
#import "overlay_pin_bar.h"

@interface BloodSnapPinPanel : NSPanel
@property (nonatomic, assign) uint32_t pinId;
@property (nonatomic, assign) uint32_t imgW;
@property (nonatomic, assign) uint32_t imgH;
@property (nonatomic, assign) double imgScale;
@property (nonatomic, assign) NSSize baseSize;
@property (nonatomic, assign) double zoomFactor;
@property (nonatomic, assign) BOOL isDraggingWindow;
@property (nonatomic, assign) BOOL isClickThrough;
@property (nonatomic, strong) BloodSnapPinView *pinView;
- (void)closePinAndNotify;
- (void)applyZoom:(double)newZoom;
- (void)toggleClickThrough;
@end

static NSMutableDictionary<NSNumber *, BloodSnapPinPanel *> *g_pins = nil;
static uint32_t g_next_pin_id = 1u;

@interface BloodSnapPinExport : NSObject <NSFilePromiseProviderDelegate>
@property(strong) id image;
@property double scale;
@end
@implementation BloodSnapPinExport
- (NSString *)filePromiseProvider:(__unused NSFilePromiseProvider *)provider fileNameForType:(__unused NSString *)type {
    return [NSString stringWithFormat:@"BloodSnap-%@.png",NSUUID.UUID.UUIDString];
}
- (void)filePromiseProvider:(__unused NSFilePromiseProvider *)provider writePromiseToURL:(NSURL *)url completionHandler:(void (^)(NSError *))completion {
    BOOL ok=bloodsnap_overlay_write_cgimage_file((__bridge CGImageRef)_image,_scale,url,NO);
    completion(ok?nil:[NSError errorWithDomain:NSCocoaErrorDomain code:NSFileWriteUnknownError userInfo:nil]);
}
@end

@implementation BloodSnapPinView {
    NSArray<BloodSnapTextLine *> *_lines;
    NSString *_selectedText;
    CAShapeLayer *_highlight;
    NSPanel *_barPanel;
    __weak BloodSnapOverlayView *_editor;
    BOOL _reading, _exporting;
    NSUInteger _anchorLine, _generation;
    CGFloat _anchorX;
    NSPoint _dragMouseStart;
    NSPoint _dragOriginStart;
}

- (instancetype)initWithFrame:(NSRect)frame image:(CGImageRef)image {
    self = [super initWithFrame:frame];
    if (self != nil) {
        self.wantsLayer = YES;
        self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawNever;
        self.layer.actions = bloodsnap_no_actions_dict();
        self.layer.contentsGravity = kCAGravityResize;
        self.layer.borderColor = bloodsnap_srgb_cgcolor(0.25, 0.58, 0.98, 0.75);
        self.layer.borderWidth = 1.5;
        _anchorLine=NSNotFound;
        [self addTrackingArea:[[NSTrackingArea alloc] initWithRect:NSZeroRect options:NSTrackingInVisibleRect|NSTrackingActiveAlways|NSTrackingMouseEnteredAndExited owner:self userInfo:nil]];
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

#include "overlay_pin.h"

- (void)releaseImage {
    if (_editor && captureSession.active==_editor) bloodsnap_close_overlay_on_main();
    [self hideBar];
    _generation++;
    _reading=NO;
    _lines=nil;
    [self clearSelection];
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
    BloodSnapPinPanel *p = self.pinPanel;
    if (p == nil) return;
    [p makeKeyAndOrderFront:nil];
    [p makeFirstResponder:self];
    [self clearSelection];
    _exporting=(event.modifierFlags & NSEventModifierFlagCommand)!=0;
    NSPoint point=[self convertPoint:event.locationInWindow fromView:nil];
    _anchorLine=(_exporting || (event.modifierFlags & NSEventModifierFlagOption))?NSNotFound:[self lineAt:point nearest:NO];
    _anchorX=point.x;
    if (event.clickCount==2 && !_exporting) {
        if (_anchorLine==NSNotFound) [p closePinAndNotify];
        else {
            NSRect line=[self lineRect:_lines[_anchorLine]];
            _anchorX=NSMinX(line);
            [self selectTo:NSMakePoint(NSMaxX(line),NSMidY(line))];
        }
        return;
    }
    p.isDraggingWindow = !_exporting && _anchorLine==NSNotFound;
    _dragMouseStart = [NSEvent mouseLocation];
    _dragOriginStart = p.frame.origin;
}

- (void)mouseDragged:(NSEvent *)event {
    if (_exporting) { _exporting=NO; [self dragPNG:event]; return; }
    if (_anchorLine!=NSNotFound) { [self selectTo:[self convertPoint:event.locationInWindow fromView:nil]]; return; }
    BloodSnapPinPanel *p = self.pinPanel;
    if (p == nil || !p.isDraggingWindow) return;
    NSPoint now = [NSEvent mouseLocation];
    NSRect f = p.frame;
    f.origin.x = _dragOriginStart.x + (now.x - _dragMouseStart.x);
    f.origin.y = _dragOriginStart.y + (now.y - _dragMouseStart.y);
    [p setFrame:f display:YES];
}

- (void)mouseUp:(NSEvent *)event {
    (void)event;
    BloodSnapPinPanel *p = self.pinPanel;
    if (p == nil) return;
    _exporting=NO;
    _anchorLine=NSNotFound;
    if (!p.isDraggingWindow) return;
    p.isDraggingWindow = NO;
    [self positionBar];
    NSRect settled = [p constrainFrameRect:p.frame toScreen:p.screen];
    if (!NSEqualRects(settled, p.frame)) {
        [p setFrame:settled display:YES];
    }
}

- (void)scrollWheel:(NSEvent *)event {
    BloodSnapPinPanel *p = self.pinPanel;
    if (p == nil) return;
    double delta = (double)event.scrollingDeltaY;
    if (fabs(delta) < 0.01) return;
    double factor = (delta > 0.0) ? 1.06 : (1.0 / 1.06);
    [p applyZoom:(p.zoomFactor * factor)];
}

- (void)otherMouseDown:(NSEvent *)event {
    if (event.buttonNumber==2) [self.pinPanel closePinAndNotify];
}

- (void)keyDown:(NSEvent *)event {
    BloodSnapPinPanel *p = self.pinPanel;
    if (p == nil) return;
    if (event.keyCode==8 && (event.modifierFlags & NSEventModifierFlagCommand)) {
        if (_selectedText.length) [self copySelection:nil]; else [self onMenuCopy:nil];
        return;
    }
    if (event.keyCode==14) { [self onMenuEdit:nil]; return; }
    if (event.keyCode == 53) { /* Esc */
        if (_selectedText.length) { [self clearSelection]; return; }
        [p closePinAndNotify];
        return;
    }
    NSString *chars = event.charactersIgnoringModifiers.lowercaseString ?: @"";
    if ([chars isEqual:@"t"]) [self onMenuOcr:nil];
    if ([chars isEqual:@"y"]) [self performBarAction:3 modifiers:event.modifierFlags];
    if ([chars isEqual:@"p"]) [p toggleClickThrough];
    if ([chars isEqual:@"s"] && (event.modifierFlags & NSEventModifierFlagCommand)) [self performBarAction:5 modifiers:event.modifierFlags];
}

- (void)pushPinEventWithKind:(uint32_t)kind {
    BloodSnapPinPanel *p = self.pinPanel;
    if (p == nil || _image == NULL) return;
    bloodsnap_ov_buf_t rgba = {0};
    if (!bloodsnap_overlay_cgimage_to_straight_rgba(_image, &rgba) || rgba.ptr == NULL) {
        return;
    }
    uint64_t tok = 0u, outLen = 0u;
    int32_t rc = bloodsnap_mac_buf_store_bytes(rgba.ptr, (uint64_t)rgba.len, &tok, &outLen);
    bloodsnap_ov_buf_free(&rgba);
    if (rc == BLOODSNAP_MAC_OK) {
        (void)bloodsnap_mac_event_push(kind, (int64_t)p.pinId, (int64_t)p.imgW,
                                  (int64_t)p.imgH, (int64_t)llround(p.imgScale * 100.0), tok, outLen);
    }
}

- (void)onMenuCopy:(__unused id)sender {
    [self pushPinEventWithKind:BLOODSNAP_EVENT_PIN_COPY];
}

- (void)onMenuSave:(__unused id)sender {
    [self pushPinEventWithKind:BLOODSNAP_EVENT_PIN_SAVE];
}

- (void)onMenuOcr:(__unused id)sender {
    BloodSnapPinPanel *p = self.pinPanel;
    if (p == nil || _image == NULL) return;
    NSData *msg=[bloodsnap_ui(@"正在识字…",@"正在辨識文字…",@"Recognizing text…") dataUsingEncoding:NSUTF8StringEncoding];
    (void)bloodsnap_mac_show_toast(BLOODSNAP_TOAST_TITLE(" OCR"), msg.bytes, msg.length, 1200u);
    (void)bloodsnap_mac_vision_ocr_async_cgimage((void *)_image, p.imgScale, 1, 1, p.frame);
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
    if (_selectedText.length) [menu addItemWithTitle:bloodsnap_ui(@"复制所选文字",@"複製所選文字",@"Copy selected text") action:@selector(copySelection:) keyEquivalent:@"c"].target=self;
    [menu addItemWithTitle:bloodsnap_ui(@"再次标注 (E)",@"再次標註 (E)",@"Annotate (E)") action:@selector(onMenuEdit:) keyEquivalent:@""].target=self;
    NSMenuItem *iCopy = [[NSMenuItem alloc] initWithTitle:bloodsnap_ui(@"复制图像",@"複製影像",@"Copy image") action:@selector(onMenuCopy:) keyEquivalent:@""];
    iCopy.target = self;
    [menu addItem:iCopy];

    NSMenuItem *iSave = [[NSMenuItem alloc] initWithTitle:bloodsnap_ui(@"保存图像",@"儲存影像",@"Save image") action:@selector(onMenuSave:) keyEquivalent:@""];
    iSave.target = self;
    [menu addItem:iSave];

    NSMenuItem *iOcr = [[NSMenuItem alloc] initWithTitle:bloodsnap_ui(@"截图识字",@"截圖辨識文字",@"Recognize text") action:@selector(onMenuOcr:) keyEquivalent:@""];
    iOcr.target = self;
    [menu addItem:iOcr];

    [menu addItem:[NSMenuItem separatorItem]];

    NSMenuItem *iZoom = [[NSMenuItem alloc] initWithTitle:bloodsnap_ui(@"重置缩放 (100%)",@"重設縮放 (100%)",@"Reset zoom (100%)") action:@selector(onMenuResetZoom:) keyEquivalent:@""];
    iZoom.target = self;
    [menu addItem:iZoom];

    NSMenuItem *iGhost = [[NSMenuItem alloc] initWithTitle:bloodsnap_ui(@"鼠标穿透",@"滑鼠穿透",@"Click through") action:@selector(onMenuToggleClickThrough:) keyEquivalent:@""];
    iGhost.target = self;
    iGhost.state = (self.pinPanel != nil && self.pinPanel.isClickThrough) ? NSControlStateValueOn : NSControlStateValueOff;
    [menu addItem:iGhost];

    [menu addItem:[NSMenuItem separatorItem]];

    NSMenuItem *iClose = [[NSMenuItem alloc] initWithTitle:bloodsnap_ui(@"关闭贴图",@"關閉貼圖",@"Close pin") action:@selector(onMenuClose:) keyEquivalent:@""];
    iClose.target = self;
    [menu addItem:iClose];

    return menu;
}

@end

@implementation BloodSnapPinPanel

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
    [self.pinView clearSelection];
    self.zoomFactor = newZoom;
    NSRect oldFrame = self.frame;
    CGFloat newW = fmax(32.0, self.baseSize.width * (CGFloat)newZoom);
    CGFloat newH = fmax(32.0, self.baseSize.height * (CGFloat)newZoom);
    CGFloat cx = NSMidX(oldFrame);
    CGFloat cy = NSMidY(oldFrame);
    NSRect nextFrame = NSMakeRect(cx - newW * 0.5, cy - newH * 0.5, newW, newH);
    [self setFrame:nextFrame display:YES];
    self.pinView.frame = NSMakeRect(0.0, 0.0, newW, newH);
    [self.pinView positionBar];
}

- (void)toggleClickThrough {
    [self.pinView hideBar];
    self.isClickThrough = !self.isClickThrough;
    self.ignoresMouseEvents = self.isClickThrough;
    self.alphaValue = self.isClickThrough ? 0.65 : 1.0;
    if (self.isClickThrough) {
        NSData *msg=[bloodsnap_ui(@"鼠标已穿透，可从菜单栏恢复贴图交互",@"滑鼠已穿透，可從選單列恢復貼圖互動",@"Click through enabled. Restore pin interaction from the menu bar.") dataUsingEncoding:NSUTF8StringEncoding];
        bloodsnap_mac_show_toast(BLOODSNAP_TOAST_TITLE(""),msg.bytes,msg.length,2000);
    }
}

- (void)closePinAndNotify {
    if (!self.pinView) return;
    uint32_t pid = self.pinId;
    BloodSnapPinView *view=self.pinView;
    self.pinView=nil;
    [view releaseImage];
    self.contentView = nil;
    [self close];
    if (g_pins != nil) {
        [g_pins removeObjectForKey:@(pid)];
    }
    (void)bloodsnap_mac_event_push(BLOODSNAP_EVENT_PIN_CLOSED, (int64_t)pid, 0, 0, 0, 0u, 0u);
    bloodsnap_mac_reclaim_memory();
}

@end

static int32_t bloodsnap_pin_show_cgimage_on_main(
    CGImageRef cgImg,
    double scale,
    double x,
    double y,
    uint32_t *out_pin_id
) {
    if (cgImg == NULL) return BLOODSNAP_MAC_ERR_INVALID_ARG;
    uint32_t w = (uint32_t)CGImageGetWidth(cgImg);
    uint32_t h = (uint32_t)CGImageGetHeight(cgImg);
    if (w == 0u || h == 0u) return BLOODSNAP_MAC_ERR_INVALID_ARG;

    double s = (scale > 0.0 && isfinite(scale)) ? scale : 2.0;
    CGFloat bw = fmax(16.0, (CGFloat)w / (CGFloat)s);
    CGFloat bh = fmax(16.0, (CGFloat)h / (CGFloat)s);

    NSScreen *screen = [NSScreen mainScreen] ?: [NSScreen screens].firstObject;
    NSRect vis = (screen != nil) ? screen.visibleFrame : NSMakeRect(0.0, 0.0, 1280.0, 800.0);
    BOOL autoCenter = (isnan(x) || isnan(y));
    CGFloat wx = (!autoCenter && isfinite(x)) ? (CGFloat)x : (vis.origin.x + floor((vis.size.width - bw) * 0.5));
    CGFloat wy = (!autoCenter && isfinite(y)) ? (CGFloat)y : (vis.origin.y + floor((vis.size.height - bh) * 0.5));
    NSRect frame = NSMakeRect(wx, wy, bw, bh);

    BloodSnapPinPanel *panel = [[BloodSnapPinPanel alloc]
        initWithContentRect:frame
                  styleMask:(NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    if (panel == nil) return BLOODSNAP_MAC_ERR_FAILED;
    [panel setFrame:frame display:NO];
    panel.level = NSFloatingWindowLevel;
    panel.floatingPanel = YES;
    panel.hidesOnDeactivate = NO;
    panel.becomesKeyOnlyIfNeeded = NO;
    panel.opaque = NO;
    panel.backgroundColor = NSColor.clearColor;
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

    BloodSnapPinView *pv = [[BloodSnapPinView alloc] initWithFrame:NSMakeRect(0.0, 0.0, bw, bh) image:cgImg];
    pv.pinPanel = panel;
    panel.pinView = pv;
    panel.contentView = pv;

    if (g_pins == nil) {
        g_pins = [NSMutableDictionary dictionary];
    }
    g_pins[@(pid)] = panel;
    [panel orderFrontRegardless];
    if (out_pin_id != NULL) *out_pin_id = pid;
    return BLOODSNAP_MAC_OK;
}

int32_t bloodsnap_mac_pin_show(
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
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    *out_pin_id = 0u;
    uint64_t expected = (uint64_t)w * (uint64_t)h * 4u;
    if (expected > BLOODSNAP_MAC_MAX_BUF_BYTES || len < expected) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    @autoreleasepool {
        if (NSApp == nil) {
            return BLOODSNAP_MAC_ERR_NO_APP;
        }
        CGImageRef cgImg = bloodsnap_overlay_cgimage_from_rgba(rgba, w, h, false);
        if (cgImg == NULL) {
            return BLOODSNAP_MAC_ERR_FAILED;
        }

        __block int32_t rc = BLOODSNAP_MAC_OK;
        __block uint32_t pid = 0u;

        dispatch_block_t blk = ^{
            @autoreleasepool {
                rc = bloodsnap_pin_show_cgimage_on_main(cgImg, scale, x, y, &pid);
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

int32_t bloodsnap_mac_pin_close(uint32_t pin_id) {
    @autoreleasepool {
        if (pin_id == 0u) return BLOODSNAP_MAC_ERR_INVALID_ARG;
        __block int32_t rc = BLOODSNAP_MAC_ERR_NOT_FOUND;
        dispatch_block_t blk = ^{
            BloodSnapPinPanel *p = g_pins[@(pin_id)];
            if (p != nil) {
                [p closePinAndNotify];
                rc = BLOODSNAP_MAC_OK;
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

BOOL bloodsnap_has_click_through_pins(void) {
    for (BloodSnapPinPanel *pin in g_pins.allValues) if (pin.isClickThrough) return YES;
    return NO;
}

void bloodsnap_restore_pin_interaction(void) {
    for (BloodSnapPinPanel *pin in g_pins.allValues) if (pin.isClickThrough) [pin toggleClickThrough];
}

void bloodsnap_mac_pin_close_all(void) {
    @autoreleasepool {
        dispatch_block_t blk = ^{
            NSArray<BloodSnapPinPanel *> *all = g_pins.allValues;
            for (BloodSnapPinPanel *p in all) {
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
