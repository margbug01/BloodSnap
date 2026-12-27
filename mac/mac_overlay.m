/* macOS Fullscreen Freeze Selection/Annotation Overlay & Floating Pin Window
 * for MySs (ARC only).
 *
 * Overlay:
 * - Borderless fullscreen NSPanel at CGShieldingWindowLevel
 * - Flipped NSView displaying frozen CGImage, dimmed veil, 8-handle selection,
 *   auto-snap hover highlight, dimensions HUD, 11x11 pixel magnifier & RGB/HEX
 *   readout, interactive annotations (1..8 + Cmd+Z), floating bottom action bar,
 *   and hotkeys (Esc, Enter/Cmd+C, Cmd+S, P, O).
 * - Immediately releases freeze image & RGBA buffer on close.
 *
 * Pin:
 * - Always-on-top non-activating NSPanel with unconstrained multi-display drag
 *   (constrainFrameRect override during drag), scroll-wheel zoom, click-through
 *   toggle, right-click menu (Copy/Save/OCR/Close), and immediate image release.
 */
#include "bridge.h"

#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <QuartzCore/QuartzCore.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if !__has_feature(objc_arc)
#error "mac_overlay.m must be compiled with -fobjc-arc"
#endif

/* ---- Local RGBA -> CGImage helper ---- */

static CGImageRef myss_overlay_cgimage_from_rgba(const uint8_t *rgba, uint32_t w, uint32_t h) {
    if (rgba == NULL || w == 0u || h == 0u) return NULL;
    size_t bpr = (size_t)w * 4u;
    size_t total = bpr * (size_t)h;
    CFDataRef data = CFDataCreate(kCFAllocatorDefault, rgba, (CFIndex)total);
    if (data == NULL) return NULL;
    CGDataProviderRef prov = CGDataProviderCreateWithCFData(data);
    CFRelease(data);
    if (prov == NULL) return NULL;
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    if (cs == NULL) cs = CGColorSpaceCreateDeviceRGB();
    CGBitmapInfo bi = (CGBitmapInfo)kCGImageAlphaLast | kCGBitmapByteOrder32Big;
    CGImageRef img = CGImageCreate(w, h, 8, 32, bpr, cs, bi, prov, NULL, false, kCGRenderingIntentDefault);
    CGDataProviderRelease(prov);
    CGColorSpaceRelease(cs);
    return img;
}

/* ---- Overlay Annotation Entry ---- */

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
@end

/* ---- Overlay Panel ---- */

@interface MyssOverlayPanel : NSPanel
@end

@implementation MyssOverlayPanel
- (BOOL)canBecomeKeyWindow { return YES; }
- (BOOL)canBecomeMainWindow { return YES; }
@end

/* ---- Overlay Action Bar Button ---- */

typedef struct {
    NSRect rect;
    int action_id;
    const char *label;
} myss_bar_button_t;

enum {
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

@interface MyssOverlayView : NSView {
    CGImageRef _backdropImage;
    NSData *_rgbaData;
    uint32_t _imgW;
    uint32_t _imgH;
    double _scale;
    NSArray<NSValue *> *_snapRects;

    BOOL _hasSelection;
    NSRect _selectionRect;
    NSRect _hoveredSnapRect;
    BOOL _hasHoveredSnap;

    BOOL _isDraggingSelection;
    NSPoint _dragOrigin;
    NSRect _dragStartRect;
    MyssOverlayHandle _activeHandle;

    NSPoint _mousePt;
    BOOL _hasMouse;
    NSTrackingArea *_trackingArea;

    MyssOverlayTool _activeTool;
    NSMutableArray<MyssOverlayAnnotation *> *_annotations;
    MyssOverlayAnnotation *_draftAnnotation;
    NSInteger _nextCounter;

    myss_bar_button_t _barButtons[16];
    int _barButtonCount;
}
- (instancetype)initWithFrame:(NSRect)frame
                         rgba:(NSData *)rgba
                        width:(uint32_t)w
                       height:(uint32_t)h
                        scale:(double)scale
                    snapRects:(NSArray<NSValue *> *)snapRects;
- (void)releaseMediaResources;
@end

static MyssOverlayPanel *g_overlay_panel = nil;
static MyssOverlayView *g_overlay_view = nil;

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
}

@implementation MyssOverlayView

- (instancetype)initWithFrame:(NSRect)frame
                         rgba:(NSData *)rgba
                        width:(uint32_t)w
                       height:(uint32_t)h
                        scale:(double)scale
                    snapRects:(NSArray<NSValue *> *)snapRects {
    self = [super initWithFrame:frame];
    if (self != nil) {
        _rgbaData = rgba;
        _imgW = w;
        _imgH = h;
        _scale = (scale > 0.0) ? scale : 2.0;
        _snapRects = snapRects ?: @[];
        _backdropImage = myss_overlay_cgimage_from_rgba((const uint8_t *)rgba.bytes, w, h);
        _activeTool = MyssOverlayToolSelect;
        _annotations = [NSMutableArray array];
        _nextCounter = 1;
        _barButtonCount = 0;
    }
    return self;
}

- (void)dealloc {
    [self releaseMediaResources];
}

- (void)releaseMediaResources {
    if (_trackingArea != nil) {
        [self removeTrackingArea:_trackingArea];
        _trackingArea = nil;
    }
    if (_backdropImage != NULL) {
        CGImageRelease(_backdropImage);
        _backdropImage = NULL;
    }
    _rgbaData = nil;
    _annotations = nil;
    _draftAnnotation = nil;
    _snapRects = nil;
}

- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstResponder { return YES; }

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

static NSRect myss_norm_rect(NSPoint a, NSPoint b) {
    CGFloat x = (a.x < b.x) ? a.x : b.x;
    CGFloat y = (a.y < b.y) ? a.y : b.y;
    return NSMakeRect(x, y, fabs(b.x - a.x), fabs(b.y - a.y));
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

- (void)layoutActionBar {
    _barButtonCount = 0;
    if (!_hasSelection || _selectionRect.size.width < 4.0 || _selectionRect.size.height < 4.0) {
        return;
    }
    static const struct { int aid; const char *label; CGFloat width; } kItems[] = {
        { MYSS_BAR_TOOL_RECT,    "Rect",  42.0 },
        { MYSS_BAR_TOOL_ELLIPSE, "Oval",  42.0 },
        { MYSS_BAR_TOOL_ARROW,   "Arr",   36.0 },
        { MYSS_BAR_TOOL_LINE,    "Line",  38.0 },
        { MYSS_BAR_TOOL_PEN,     "Pen",   36.0 },
        { MYSS_BAR_TOOL_MOSAIC,  "Mos",   38.0 },
        { MYSS_BAR_TOOL_BLUR,    "Blur",  38.0 },
        { MYSS_BAR_TOOL_COUNTER, "#1",    30.0 },
        { MYSS_BAR_UNDO,         "Undo",  44.0 },
        { MYSS_BAR_PIN,          "Pin",   36.0 },
        { MYSS_BAR_OCR,          "OCR",   38.0 },
        { MYSS_BAR_SAVE,         "Save",  42.0 },
        { MYSS_BAR_COPY,         "Copy",  44.0 },
        { MYSS_BAR_CANCEL,       "X",     26.0 },
    };
    const int nItems = (int)(sizeof(kItems) / sizeof(kItems[0]));
    const CGFloat pad = 6.0;
    const CGFloat gap = 4.0;
    const CGFloat btnH = 26.0;
    CGFloat totalW = pad * 2.0 + gap * (CGFloat)(nItems - 1);
    for (int i = 0; i < nItems; i++) totalW += kItems[i].width;

    CGFloat barH = btnH + pad * 2.0;
    CGFloat barX = NSMaxX(_selectionRect) - totalW;
    if (barX < 8.0) barX = 8.0;
    if (barX + totalW > self.bounds.size.width - 8.0) {
        barX = self.bounds.size.width - totalW - 8.0;
    }
    CGFloat barY = NSMaxY(_selectionRect) + 8.0;
    if (barY + barH > self.bounds.size.height - 8.0) {
        barY = NSMinY(_selectionRect) - barH - 8.0;
        if (barY < 8.0) barY = self.bounds.size.height - barH - 8.0;
    }

    CGFloat cx = barX + pad;
    for (int i = 0; i < nItems; i++) {
        _barButtons[i].rect = NSMakeRect(cx, barY + pad, kItems[i].width, btnH);
        _barButtons[i].action_id = kItems[i].aid;
        _barButtons[i].label = kItems[i].label;
        cx += kItems[i].width + gap;
    }
    _barButtonCount = nItems;
}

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
            CGContextSetRGBFillColor(ctx, 0.25, 0.25, 0.28, 0.55);
            CGContextFillRect(ctx, r);
            CGContextSetRGBStrokeColor(ctx, 0.85, 0.85, 0.90, 0.85);
            CGContextSetLineWidth(ctx, 1.0);
            CGContextStrokeRect(ctx, r);
            break;
        case MyssOverlayToolBlur:
            CGContextSetRGBFillColor(ctx, 0.45, 0.55, 0.72, 0.42);
            CGContextFillRect(ctx, r);
            CGContextSetRGBStrokeColor(ctx, 0.75, 0.86, 1.0, 0.85);
            CGContextSetLineWidth(ctx, 1.0);
            CGContextStrokeRect(ctx, r);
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

- (void)drawMagnifierInContext:(CGContextRef)ctx {
    if (!_hasMouse || _rgbaData == nil || _imgW == 0u || _imgH == 0u) return;
    if (_hasSelection && !_isDraggingSelection && _activeTool != MyssOverlayToolSelect) return;

    const int gridN = 11;
    const int half = gridN / 2;
    const CGFloat cell = 10.0;
    const CGFloat gridSide = cell * (CGFloat)gridN;
    const CGFloat infoH = 38.0;
    const CGFloat pad = 6.0;
    const CGFloat boxW = gridSide + pad * 2.0;
    const CGFloat boxH = gridSide + infoH + pad * 2.0;

    CGFloat lx = _mousePt.x + 22.0;
    CGFloat ly = _mousePt.y + 22.0;
    if (lx + boxW > self.bounds.size.width - 8.0) lx = _mousePt.x - boxW - 22.0;
    if (ly + boxH > self.bounds.size.height - 8.0) ly = _mousePt.y - boxH - 22.0;
    if (lx < 8.0) lx = 8.0;
    if (ly < 8.0) ly = 8.0;

    int centerPx = (int)llround((double)_mousePt.x * _scale);
    int centerPy = (int)llround((double)_mousePt.y * _scale);
    if (centerPx < 0) centerPx = 0;
    if (centerPy < 0) centerPy = 0;
    if (centerPx >= (int)_imgW) centerPx = (int)_imgW - 1;
    if (centerPy >= (int)_imgH) centerPy = (int)_imgH - 1;

    const uint8_t *bytes = (const uint8_t *)_rgbaData.bytes;
    size_t bpr = (size_t)_imgW * 4u;

    NSRect bgRect = NSMakeRect(lx, ly, boxW, boxH);
    NSBezierPath *bgPath = [NSBezierPath bezierPathWithRoundedRect:bgRect xRadius:10.0 yRadius:10.0];
    [[NSColor colorWithCalibratedRed:0.08 green:0.09 blue:0.11 alpha:0.92] setFill];
    [bgPath fill];
    [[NSColor colorWithCalibratedWhite:1.0 alpha:0.22] setStroke];
    bgPath.lineWidth = 1.0;
    [bgPath stroke];

    CGFloat gx = lx + pad;
    CGFloat gy = ly + pad;
    uint8_t cr = 0u, cg = 0u, cb = 0u;
    for (int dy = -half; dy <= half; dy++) {
        int py = centerPy + dy;
        if (py < 0) py = 0;
        if (py >= (int)_imgH) py = (int)_imgH - 1;
        const uint8_t *row = bytes + (size_t)py * bpr;
        for (int dx = -half; dx <= half; dx++) {
            int px = centerPx + dx;
            if (px < 0) px = 0;
            if (px >= (int)_imgW) px = (int)_imgW - 1;
            size_t o = (size_t)px * 4u;
            uint8_t r = row[o];
            uint8_t g = row[o + 1u];
            uint8_t b = row[o + 2u];
            if (dx == 0 && dy == 0) {
                cr = r; cg = g; cb = b;
            }
            CGContextSetRGBFillColor(ctx, (CGFloat)r / 255.0, (CGFloat)g / 255.0, (CGFloat)b / 255.0, 1.0);
            CGContextFillRect(ctx, CGRectMake(gx + (CGFloat)(dx + half) * cell, gy + (CGFloat)(dy + half) * cell, cell, cell));
        }
    }

    /* Subtle grid lines & center crosshair cell */
    CGContextSetRGBStrokeColor(ctx, 1.0, 1.0, 1.0, 0.14);
    CGContextSetLineWidth(ctx, 0.5);
    for (int i = 0; i <= gridN; i++) {
        CGFloat off = (CGFloat)i * cell;
        CGContextMoveToPoint(ctx, gx + off, gy);
        CGContextAddLineToPoint(ctx, gx + off, gy + gridSide);
        CGContextMoveToPoint(ctx, gx, gy + off);
        CGContextAddLineToPoint(ctx, gx + gridSide, gy + off);
    }
    CGContextStrokePath(ctx);

    CGContextSetRGBStrokeColor(ctx, 0.25, 0.65, 1.0, 1.0);
    CGContextSetLineWidth(ctx, 1.5);
    CGContextStrokeRect(ctx, CGRectMake(gx + (CGFloat)half * cell, gy + (CGFloat)half * cell, cell, cell));

    NSString *line1 = [NSString stringWithFormat:@"#%02X%02X%02X  (%d,%d)", cr, cg, cb, centerPx, centerPy];
    NSString *line2 = [NSString stringWithFormat:@"RGB %u,%u,%u", cr, cg, cb];
    NSDictionary *a1 = @{
        NSFontAttributeName: [NSFont monospacedSystemFontOfSize:10.5 weight:NSFontWeightSemibold],
        NSForegroundColorAttributeName: [NSColor whiteColor],
    };
    NSDictionary *a2 = @{
        NSFontAttributeName: [NSFont monospacedSystemFontOfSize:9.5 weight:NSFontWeightRegular],
        NSForegroundColorAttributeName: [[NSColor whiteColor] colorWithAlphaComponent:0.75],
    };
    [line1 drawAtPoint:NSMakePoint(lx + pad + 2.0, gy + gridSide + 5.0) withAttributes:a1];
    [line2 drawAtPoint:NSMakePoint(lx + pad + 2.0, gy + gridSide + 20.0) withAttributes:a2];
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    CGContextRef ctx = [[NSGraphicsContext currentContext] CGContext];
    if (ctx == NULL) return;

    /* 1. Draw frozen backdrop CGImage (flip back locally for CGContextDrawImage) */
    if (_backdropImage != NULL) {
        CGContextSaveGState(ctx);
        CGContextTranslateCTM(ctx, 0.0, self.bounds.size.height);
        CGContextScaleCTM(ctx, 1.0, -1.0);
        CGContextDrawImage(ctx, self.bounds, _backdropImage);
        CGContextRestoreGState(ctx);
    }

    /* 2. Dimmed veil outside selection (or hovered auto-snap rect) */
    NSRect cutout = NSZeroRect;
    BOOL hasCutout = NO;
    if (_hasSelection) {
        cutout = _selectionRect;
        hasCutout = YES;
    } else if (_hasHoveredSnap) {
        cutout = _hoveredSnapRect;
        hasCutout = YES;
    }

    CGContextSaveGState(ctx);
    CGContextSetRGBFillColor(ctx, 0.0, 0.0, 0.0, 0.42);
    CGContextBeginPath(ctx);
    CGContextAddRect(ctx, self.bounds);
    if (hasCutout) {
        CGContextAddRect(ctx, cutout);
    }
    CGContextEOFillPath(ctx);
    CGContextRestoreGState(ctx);

    /* 3. Auto-snap highlight outline or selection border + 8 handles + dimensions HUD */
    if (_hasSelection) {
        for (MyssOverlayAnnotation *ann in _annotations) {
            [self drawAnnotation:ann inContext:ctx];
        }
        if (_draftAnnotation != nil) {
            [self drawAnnotation:_draftAnnotation inContext:ctx];
        }

        CGContextSaveGState(ctx);
        CGContextSetRGBStrokeColor(ctx, 0.20, 0.56, 0.98, 1.0);
        CGContextSetLineWidth(ctx, 1.5);
        CGContextStrokeRect(ctx, _selectionRect);

        MyssOverlayHandle handles[8] = {
            MyssHandleTopLeft, MyssHandleTop, MyssHandleTopRight, MyssHandleRight,
            MyssHandleBottomRight, MyssHandleBottom, MyssHandleBottomLeft, MyssHandleLeft
        };
        for (int i = 0; i < 8; i++) {
            NSPoint hp = [self handlePoint:handles[i] forRect:_selectionRect];
            CGRect hr = CGRectMake(hp.x - 4.0, hp.y - 4.0, 8.0, 8.0);
            CGContextSetRGBFillColor(ctx, 1.0, 1.0, 1.0, 1.0);
            CGContextFillEllipseInRect(ctx, hr);
            CGContextSetRGBStrokeColor(ctx, 0.20, 0.56, 0.98, 1.0);
            CGContextSetLineWidth(ctx, 1.5);
            CGContextStrokeEllipseInRect(ctx, hr);
        }
        CGContextRestoreGState(ctx);

        /* Dimensions HUD pill */
        long pw = llround((double)_selectionRect.size.width * _scale);
        long ph = llround((double)_selectionRect.size.height * _scale);
        NSString *dimText = [NSString stringWithFormat:@"%ld × %ld", pw, ph];
        NSDictionary *hudAttrs = @{
            NSFontAttributeName: [NSFont monospacedSystemFontOfSize:11.5 weight:NSFontWeightMedium],
            NSForegroundColorAttributeName: [NSColor whiteColor],
        };
        NSSize dsz = [dimText sizeWithAttributes:hudAttrs];
        CGFloat hx = NSMinX(_selectionRect);
        CGFloat hy = NSMinY(_selectionRect) - dsz.height - 12.0;
        if (hy < 6.0) hy = NSMinY(_selectionRect) + 6.0;
        NSRect hudRect = NSMakeRect(hx, hy, dsz.width + 14.0, dsz.height + 6.0);
        NSBezierPath *hudPath = [NSBezierPath bezierPathWithRoundedRect:hudRect xRadius:6.0 yRadius:6.0];
        [[NSColor colorWithCalibratedRed:0.08 green:0.09 blue:0.11 alpha:0.86] setFill];
        [hudPath fill];
        [dimText drawAtPoint:NSMakePoint(hx + 7.0, hy + 3.0) withAttributes:hudAttrs];

        /* Floating bottom action bar */
        [self layoutActionBar];
        if (_barButtonCount > 0) {
            NSRect firstR = _barButtons[0].rect;
            NSRect lastR = _barButtons[_barButtonCount - 1].rect;
            NSRect barFrame = NSMakeRect(firstR.origin.x - 6.0, firstR.origin.y - 6.0,
                                         (NSMaxX(lastR) - firstR.origin.x) + 12.0,
                                         firstR.size.height + 12.0);
            NSBezierPath *barPath = [NSBezierPath bezierPathWithRoundedRect:barFrame xRadius:9.0 yRadius:9.0];
            [[NSColor colorWithCalibratedRed:0.10 green:0.11 blue:0.13 alpha:0.92] setFill];
            [barPath fill];
            [[NSColor colorWithCalibratedWhite:1.0 alpha:0.16] setStroke];
            barPath.lineWidth = 1.0;
            [barPath stroke];

            NSDictionary *btnAttrs = @{
                NSFontAttributeName: [NSFont systemFontOfSize:11.0 weight:NSFontWeightMedium],
                NSForegroundColorAttributeName: [NSColor whiteColor],
            };
            for (int i = 0; i < _barButtonCount; i++) {
                myss_bar_button_t b = _barButtons[i];
                BOOL isActive = (b.action_id >= 1 && b.action_id <= 8 && (NSInteger)_activeTool == b.action_id);
                BOOL isPrimary = (b.action_id == MYSS_BAR_COPY);
                NSBezierPath *bp = [NSBezierPath bezierPathWithRoundedRect:b.rect xRadius:6.0 yRadius:6.0];
                if (isActive || isPrimary) {
                    [[NSColor colorWithCalibratedRed:0.18 green:0.50 blue:0.93 alpha:1.0] setFill];
                    [bp fill];
                } else {
                    [[NSColor colorWithCalibratedWhite:1.0 alpha:0.08] setFill];
                    [bp fill];
                }
                NSString *lbl = [NSString stringWithUTF8String:b.label];
                NSSize lsz = [lbl sizeWithAttributes:btnAttrs];
                [lbl drawAtPoint:NSMakePoint(b.rect.origin.x + (b.rect.size.width - lsz.width) * 0.5,
                                             b.rect.origin.y + (b.rect.size.height - lsz.height) * 0.5)
                  withAttributes:btnAttrs];
            }
        }
    } else if (_hasHoveredSnap) {
        CGContextSaveGState(ctx);
        CGContextSetRGBStrokeColor(ctx, 0.28, 0.78, 1.0, 0.95);
        CGContextSetLineWidth(ctx, 2.0);
        CGFloat dash[2] = { 6.0, 4.0 };
        CGContextSetLineDash(ctx, 0.0, dash, 2);
        CGContextStrokeRect(ctx, _hoveredSnapRect);
        CGContextRestoreGState(ctx);
    }

    /* 4. 11x11 Pixel Magnifier Loupe */
    [self drawMagnifierInContext:ctx];
}

- (void)finishWithEventKind:(uint32_t)eventKind {
    if (eventKind == MYSS_EVENT_OVERLAY_CANCEL || !_hasSelection || _rgbaData == nil) {
        myss_close_overlay_on_main();
        (void)myss_mac_event_push(MYSS_EVENT_OVERLAY_CANCEL, 0, 0, 0, 0, 0u, 0u);
        return;
    }

    /* Compute physical pixel crop bounds */
    int px0 = (int)floor((double)NSMinX(_selectionRect) * _scale);
    int py0 = (int)floor((double)NSMinY(_selectionRect) * _scale);
    int px1 = (int)ceil((double)NSMaxX(_selectionRect) * _scale);
    int py1 = (int)ceil((double)NSMaxY(_selectionRect) * _scale);
    if (px0 < 0) px0 = 0;
    if (py0 < 0) py0 = 0;
    if (px1 > (int)_imgW) px1 = (int)_imgW;
    if (py1 > (int)_imgH) py1 = (int)_imgH;
    if (px1 <= px0 || py1 <= py0) {
        myss_close_overlay_on_main();
        (void)myss_mac_event_push(MYSS_EVENT_OVERLAY_CANCEL, 0, 0, 0, 0, 0u, 0u);
        return;
    }

    uint32_t cw = (uint32_t)(px1 - px0);
    uint32_t ch = (uint32_t)(py1 - py0);
    size_t src_bpr = (size_t)_imgW * 4u;
    size_t dst_bpr = (size_t)cw * 4u;
    size_t crop_len = dst_bpr * (size_t)ch;
    uint8_t *cropped = (uint8_t *)malloc(crop_len);
    if (cropped == NULL) {
        myss_close_overlay_on_main();
        (void)myss_mac_event_push(MYSS_EVENT_OVERLAY_CANCEL, 0, 0, 0, 0, 0u, 0u);
        return;
    }
    const uint8_t *src = (const uint8_t *)_rgbaData.bytes;
    for (uint32_t row = 0u; row < ch; row++) {
        memcpy(cropped + (size_t)row * dst_bpr,
               src + ((size_t)py0 + (size_t)row) * src_bpr + (size_t)px0 * 4u,
               dst_bpr);
    }

    /* Flatten annotations into 12-f64 records relative to crop top-left */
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

    uint64_t tok = 0u;
    uint64_t out_len = 0u;
    int32_t rc = MYSS_MAC_ERR_FAILED;
    if (cmdData.length > 0) {
        uint64_t f64_len = (uint64_t)(cmdData.length / sizeof(double));
        rc = myss_mac_render_annotations_rgba(
            cropped, (uint64_t)crop_len, cw, ch, _scale,
            (const double *)cmdData.bytes, f64_len,
            &tok, &out_len
        );
    } else {
        rc = myss_mac_buf_store_bytes(cropped, (uint64_t)crop_len, &tok, &out_len);
    }
    free(cropped);

    int64_t scale_x100 = (int64_t)llround(_scale * 100.0);
    /* Release fullscreen freeze image immediately on close */
    myss_close_overlay_on_main();

    if (rc == MYSS_MAC_OK) {
        (void)myss_mac_event_push(eventKind, (int64_t)cw, (int64_t)ch, scale_x100, (int64_t)MYSS_CS_SRGB, tok, out_len);
    } else {
        (void)myss_mac_event_push(MYSS_EVENT_OVERLAY_CANCEL, 0, 0, 0, 0, 0u, 0u);
    }
}

- (void)handleActionBarClick:(int)aid {
    if (aid >= 1 && aid <= 8) {
        MyssOverlayTool chosen = (MyssOverlayTool)aid;
        _activeTool = (_activeTool == chosen) ? MyssOverlayToolSelect : chosen;
        [self setNeedsDisplay:YES];
        return;
    }
    if (aid == MYSS_BAR_UNDO) {
        if (_annotations.count > 0) {
            [_annotations removeLastObject];
            [self setNeedsDisplay:YES];
        }
        return;
    }
    if (aid == MYSS_BAR_PIN)    { [self finishWithEventKind:MYSS_EVENT_OVERLAY_PIN]; return; }
    if (aid == MYSS_BAR_OCR)    { [self finishWithEventKind:MYSS_EVENT_OVERLAY_OCR]; return; }
    if (aid == MYSS_BAR_SAVE)   { [self finishWithEventKind:MYSS_EVENT_OVERLAY_SAVE]; return; }
    if (aid == MYSS_BAR_COPY)   { [self finishWithEventKind:MYSS_EVENT_OVERLAY_COPY]; return; }
    if (aid == MYSS_BAR_CANCEL) { [self finishWithEventKind:MYSS_EVENT_OVERLAY_CANCEL]; return; }
}

- (void)mouseMoved:(NSEvent *)event {
    _mousePt = [self convertPoint:event.locationInWindow fromView:nil];
    _hasMouse = YES;
    [self updateHoveredSnapAt:_mousePt];
    [self setNeedsDisplay:YES];
}

- (void)mouseDown:(NSEvent *)event {
    NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
    _mousePt = pt;
    _hasMouse = YES;

    /* Check action bar click first */
    for (int i = 0; i < _barButtonCount; i++) {
        if (NSPointInRect(pt, _barButtons[i].rect)) {
            [self handleActionBarClick:_barButtons[i].action_id];
            return;
        }
    }

    /* Double-click inside selection copies immediately */
    if (event.clickCount == 2 && _hasSelection && _activeTool == MyssOverlayToolSelect && NSPointInRect(pt, _selectionRect)) {
        [self finishWithEventKind:MYSS_EVENT_OVERLAY_COPY];
        return;
    }

    if (!_hasSelection) {
        _isDraggingSelection = YES;
        _dragOrigin = pt;
        _activeHandle = MyssHandleNone;
        _selectionRect = NSMakeRect(pt.x, pt.y, 1.0, 1.0);
        [self setNeedsDisplay:YES];
        return;
    }

    /* Interactive annotation drawing when an annotation tool is active */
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
            [self setNeedsDisplay:YES];
            return;
        }
        _draftAnnotation = ann;
        [self setNeedsDisplay:YES];
        return;
    }

    /* Selection resize or move */
    MyssOverlayHandle h = [self hitTestHandles:pt];
    if (h != MyssHandleNone) {
        _isDraggingSelection = YES;
        _activeHandle = h;
        _dragOrigin = pt;
        _dragStartRect = _selectionRect;
    } else {
        /* Start a new selection outside */
        _hasSelection = NO;
        [_annotations removeAllObjects];
        _isDraggingSelection = YES;
        _activeHandle = MyssHandleNone;
        _dragOrigin = pt;
        _selectionRect = NSMakeRect(pt.x, pt.y, 1.0, 1.0);
    }
    [self setNeedsDisplay:YES];
}

- (void)mouseDragged:(NSEvent *)event {
    NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
    _mousePt = pt;
    _hasMouse = YES;

    if (_draftAnnotation != nil) {
        _draftAnnotation.endPt = pt;
        if (_draftAnnotation.tool == MyssOverlayToolPen) {
            [_draftAnnotation.points addObject:[NSValue valueWithPoint:pt]];
        }
        [self setNeedsDisplay:YES];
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
    [self setNeedsDisplay:YES];
}

- (void)mouseUp:(NSEvent *)event {
    (void)event;
    if (_draftAnnotation != nil) {
        [_annotations addObject:_draftAnnotation];
        _draftAnnotation = nil;
        [self setNeedsDisplay:YES];
        return;
    }
    if (_isDraggingSelection) {
        _isDraggingSelection = NO;
        if (!_hasSelection && _hasHoveredSnap) {
            /* Single click adopts hovered auto-snap window rect */
            _hasSelection = YES;
            _selectionRect = _hoveredSnapRect;
        }
        [self setNeedsDisplay:YES];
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
        if (_annotations.count > 0) {
            [_annotations removeLastObject];
            [self setNeedsDisplay:YES];
        }
        return;
    }
    if (!cmd) {
        if ([chars isEqualToString:@"p"]) { [self finishWithEventKind:MYSS_EVENT_OVERLAY_PIN]; return; }
        if ([chars isEqualToString:@"o"]) { [self finishWithEventKind:MYSS_EVENT_OVERLAY_OCR]; return; }
        if ([chars isEqualToString:@"0"]) { _activeTool = MyssOverlayToolSelect;  [self setNeedsDisplay:YES]; return; }
        if ([chars isEqualToString:@"1"]) { _activeTool = MyssOverlayToolRect;    [self setNeedsDisplay:YES]; return; }
        if ([chars isEqualToString:@"2"]) { _activeTool = MyssOverlayToolEllipse; [self setNeedsDisplay:YES]; return; }
        if ([chars isEqualToString:@"3"]) { _activeTool = MyssOverlayToolArrow;   [self setNeedsDisplay:YES]; return; }
        if ([chars isEqualToString:@"4"]) { _activeTool = MyssOverlayToolLine;    [self setNeedsDisplay:YES]; return; }
        if ([chars isEqualToString:@"5"]) { _activeTool = MyssOverlayToolPen;     [self setNeedsDisplay:YES]; return; }
        if ([chars isEqualToString:@"6"]) { _activeTool = MyssOverlayToolMosaic;  [self setNeedsDisplay:YES]; return; }
        if ([chars isEqualToString:@"7"]) { _activeTool = MyssOverlayToolBlur;    [self setNeedsDisplay:YES]; return; }
        if ([chars isEqualToString:@"8"]) { _activeTool = MyssOverlayToolCounter; [self setNeedsDisplay:YES]; return; }
    }
}

@end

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
        NSData *rgbaCopy = [NSData dataWithBytes:rgba length:(NSUInteger)expected];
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
                              styleMask:NSWindowStyleMaskBorderless
                                backing:NSBackingStoreBuffered
                                  defer:NO];
                if (panel == nil) {
                    rc = MYSS_MAC_ERR_FAILED;
                    return;
                }
                [panel setFrame:frame display:NO];
                panel.level = (NSWindowLevel)CGShieldingWindowLevel();
                panel.floatingPanel = YES;
                panel.hidesOnDeactivate = NO;
                panel.opaque = NO;
                panel.backgroundColor = [NSColor clearColor];
                panel.hasShadow = NO;
                panel.acceptsMouseMovedEvents = YES;
                panel.animationBehavior = NSWindowAnimationBehaviorNone;
                panel.collectionBehavior = (NSWindowCollectionBehaviorCanJoinAllSpaces |
                                            NSWindowCollectionBehaviorFullScreenAuxiliary |
                                            NSWindowCollectionBehaviorStationary);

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

                MyssOverlayView *view = [[MyssOverlayView alloc]
                    initWithFrame:NSMakeRect(0.0, 0.0, frame.size.width, frame.size.height)
                             rgba:rgbaCopy
                            width:w
                           height:h
                            scale:scale
                        snapRects:localSnaps];
                panel.contentView = view;
                g_overlay_panel = panel;
                g_overlay_view = view;

                if (@available(macOS 14.0, *)) {
                    [NSApp activate];
                } else {
                    [NSApp activateIgnoringOtherApps:YES];
                }
                [panel makeKeyAndOrderFront:nil];
                [panel makeFirstResponder:view];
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

/* ---- Floating Pin Window ---- */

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
@property (nonatomic, strong) NSData *rgbaData;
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
        if (image != NULL) {
            _image = CGImageRetain(image);
        }
    }
    return self;
}

- (void)dealloc {
    [self releaseImage];
}

- (void)releaseImage {
    if (_image != NULL) {
        CGImageRelease(_image);
        _image = NULL;
    }
}

- (BOOL)acceptsFirstResponder { return YES; }

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    CGContextRef ctx = [[NSGraphicsContext currentContext] CGContext];
    if (ctx == NULL) return;
    if (_image != NULL) {
        CGContextSetInterpolationQuality(ctx, kCGInterpolationHigh);
        CGContextDrawImage(ctx, self.bounds, _image);
    }
    CGContextSetRGBStrokeColor(ctx, 0.25, 0.58, 0.98, 0.75);
    CGContextSetLineWidth(ctx, 1.5);
    CGContextStrokeRect(ctx, NSInsetRect(self.bounds, 0.75, 0.75));
}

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

- (void)onMenuCopy:(__unused id)sender {
    MyssPinPanel *p = self.pinPanel;
    if (p == nil || p.rgbaData == nil) return;
    uint64_t tok = 0u, outLen = 0u;
    if (myss_mac_buf_store_bytes(p.rgbaData.bytes, (uint64_t)p.rgbaData.length, &tok, &outLen) == MYSS_MAC_OK) {
        (void)myss_mac_event_push(MYSS_EVENT_PIN_COPY, (int64_t)p.pinId, (int64_t)p.imgW,
                                  (int64_t)p.imgH, (int64_t)llround(p.imgScale * 100.0), tok, outLen);
    }
}

- (void)onMenuSave:(__unused id)sender {
    MyssPinPanel *p = self.pinPanel;
    if (p == nil || p.rgbaData == nil) return;
    uint64_t tok = 0u, outLen = 0u;
    if (myss_mac_buf_store_bytes(p.rgbaData.bytes, (uint64_t)p.rgbaData.length, &tok, &outLen) == MYSS_MAC_OK) {
        (void)myss_mac_event_push(MYSS_EVENT_PIN_SAVE, (int64_t)p.pinId, (int64_t)p.imgW,
                                  (int64_t)p.imgH, (int64_t)llround(p.imgScale * 100.0), tok, outLen);
    }
}

- (void)onMenuOcr:(__unused id)sender {
    MyssPinPanel *p = self.pinPanel;
    if (p == nil || p.rgbaData == nil) return;
    uint64_t tok = 0u, outLen = 0u;
    if (myss_mac_buf_store_bytes(p.rgbaData.bytes, (uint64_t)p.rgbaData.length, &tok, &outLen) == MYSS_MAC_OK) {
        (void)myss_mac_event_push(MYSS_EVENT_PIN_OCR, (int64_t)p.pinId, (int64_t)p.imgW,
                                  (int64_t)p.imgH, (int64_t)llround(p.imgScale * 100.0), tok, outLen);
    }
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
    [self.pinView setNeedsDisplay:YES];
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
    self.rgbaData = nil;
    [self orderOut:nil];
    self.contentView = nil;
    if (g_pins != nil) {
        [g_pins removeObjectForKey:@(pid)];
    }
    (void)myss_mac_event_push(MYSS_EVENT_PIN_CLOSED, (int64_t)pid, 0, 0, 0, 0u, 0u);
}

@end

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
        NSData *copy = [NSData dataWithBytes:rgba length:(NSUInteger)expected];
        __block int32_t rc = MYSS_MAC_OK;
        __block uint32_t pid = 0u;

        dispatch_block_t blk = ^{
            @autoreleasepool {
                CGImageRef cgImg = myss_overlay_cgimage_from_rgba((const uint8_t *)copy.bytes, w, h);
                if (cgImg == NULL) {
                    rc = MYSS_MAC_ERR_FAILED;
                    return;
                }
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
                if (panel == nil) {
                    CGImageRelease(cgImg);
                    rc = MYSS_MAC_ERR_FAILED;
                    return;
                }
                [panel setFrame:frame display:NO];
                panel.level = NSFloatingWindowLevel;
                panel.floatingPanel = YES;
                panel.hidesOnDeactivate = NO;
                panel.becomesKeyOnlyIfNeeded = NO;
                panel.opaque = NO;
                panel.backgroundColor = [NSColor clearColor];
                panel.hasShadow = YES;
                panel.animationBehavior = NSWindowAnimationBehaviorNone;
                panel.collectionBehavior = (NSWindowCollectionBehaviorCanJoinAllSpaces |
                                            NSWindowCollectionBehaviorFullScreenAuxiliary);

                pid = g_next_pin_id++;
                if (g_next_pin_id == 0u) g_next_pin_id = 1u;
                panel.pinId = pid;
                panel.rgbaData = copy;
                panel.imgW = w;
                panel.imgH = h;
                panel.imgScale = s;
                panel.baseSize = NSMakeSize(bw, bh);
                panel.zoomFactor = 1.0;

                MyssPinView *pv = [[MyssPinView alloc] initWithFrame:NSMakeRect(0.0, 0.0, bw, bh) image:cgImg];
                CGImageRelease(cgImg);
                pv.pinPanel = panel;
                panel.pinView = pv;
                panel.contentView = pv;

                if (g_pins == nil) {
                    g_pins = [NSMutableDictionary dictionary];
                }
                g_pins[@(pid)] = panel;
                [panel orderFrontRegardless];
            }
        };

        if ([NSThread isMainThread]) {
            blk();
        } else {
            dispatch_sync(dispatch_get_main_queue(), blk);
        }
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
