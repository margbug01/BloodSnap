/* Full native macOS UI window suite & system integration for BloodSnap (ARC only):
 * - Dual-pane OCR & LiveText window (custom aspect-fit LiveTextImageView)
 * - LaTeX Result WKWebView window (non-persistent data store)
 * - Multi-engine Floating TextTranslateWindow + NSURLSessionDataDelegate SSE streaming
 * - AVSpeechSynthesizer TTS + NLLanguageRecognizer dominant language detection
 * - SelectionBubbleController, extended AX reader (60ms timeout + AXSecureTextField + dlsym AXTextMarkerRange)
 * - InputReplacementService (pasteboard borrow + tagged CGEventPostToPid)
 * - Collage Studio window, Notch-aware Shelf NSPanel, 4-Tab Settings window (VoiceOver a11y),
 *   HistoryPreview, QuickAccess card
 * - Smart Clipboard Projection (NSPasteboardItemDataProvider lazy PNG/file promise)
 * - SMAppService.mainApp login item, Carbon CopySymbolicHotKeys conflict scanner
 * - Offscreen `--debug-render` truncation / leak / LiveText-alignment / a11y auditor
 */
#include "bridge.h"
#include "bridge_windows.h"

#import <AVFoundation/AVFoundation.h>
#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreText/CoreText.h>
#import <Foundation/Foundation.h>
#import <NaturalLanguage/NaturalLanguage.h>
#import <QuartzCore/QuartzCore.h>
#import <ServiceManagement/ServiceManagement.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <WebKit/WebKit.h>
#include <dlfcn.h>
#include <malloc/malloc.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/sysctl.h>

#if !__has_feature(objc_arc)
#error "mac_windows.m must be compiled with -fobjc-arc"
#endif

static NSString *win_copy_utf8(const uint8_t *ptr, uint64_t len) {
    if (ptr == NULL || len == 0u || len > BLOODSNAP_MAC_MAX_TEXT_BYTES) {
        return @"";
    }
    return [[NSString alloc] initWithBytes:ptr length:(NSUInteger)len encoding:NSUTF8StringEncoding] ?: @"";
}

static void win_provider_munmap_cb(void *info, const void *data, size_t size) {
    (void)info;
    if (data != NULL && size > 0) {
        (void)munmap((void *)(uintptr_t)data, size);
    }
}

static NSImage *win_image_from_rgba(const uint8_t *rgba, uint64_t len, uint32_t w, uint32_t h) {
    if (rgba == NULL || w == 0u || h == 0u || len < (uint64_t)w * (uint64_t)h * 4u) {
        return nil;
    }
    size_t total = (size_t)w * (size_t)h * 4u;
    CGDataProviderRef prov = NULL;
    if (total >= 262144u) {
        void *mapped = mmap(NULL, total, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (mapped != MAP_FAILED) {
            memcpy(mapped, rgba, total);
            prov = CGDataProviderCreateWithData(NULL, mapped, total, win_provider_munmap_cb);
            if (prov == NULL) {
                (void)munmap(mapped, total);
            }
        }
    }
    if (prov == NULL) {
        NSData *d = [NSData dataWithBytes:rgba length:total];
        if (d == nil) return nil;
        prov = CGDataProviderCreateWithCFData((__bridge CFDataRef)d);
    }
    if (prov == NULL) return nil;
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGImageRef cg = CGImageCreate(
        w, h, 8, 32, (size_t)w * 4u, cs,
        (CGBitmapInfo)(kCGBitmapByteOrder32Big | kCGImageAlphaLast),
        prov, NULL, true, kCGRenderingIntentDefault
    );
    CGColorSpaceRelease(cs);
    CGDataProviderRelease(prov);
    if (cg == NULL) return nil;
    NSImage *img = [[NSImage alloc] initWithCGImage:cg size:NSMakeSize(w, h)];
    CGImageRelease(cg);
    return img;
}

static NSImage *win_thumbnail_from_rgba(
    const uint8_t *rgba,
    uint64_t len,
    uint32_t w,
    uint32_t h,
    uint32_t max_edge
) {
    if (rgba == NULL || w == 0u || h == 0u || max_edge == 0u || len < (uint64_t)w * (uint64_t)h * 4u) {
        return nil;
    }
    uint32_t tw = w;
    uint32_t th = h;
    if (w > max_edge || h > max_edge) {
        double scale = (w >= h)
            ? ((double)max_edge / (double)w)
            : ((double)max_edge / (double)h);
        tw = (uint32_t)llround((double)w * scale);
        th = (uint32_t)llround((double)h * scale);
        if (tw < 1u) tw = 1u;
        if (th < 1u) th = 1u;
    }

    size_t src_total = (size_t)w * (size_t)h * 4u;
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    if (cs == NULL) return nil;

    /* Borrow incoming full-res RGBA synchronously only for the duration of CGContextDrawImage. */
    CGDataProviderRef prov = CGDataProviderCreateWithData(NULL, rgba, src_total, NULL);
    if (prov == NULL) {
        CGColorSpaceRelease(cs);
        return nil;
    }
    CGImageRef src_cg = CGImageCreate(
        w, h, 8, 32, (size_t)w * 4u, cs,
        (CGBitmapInfo)(kCGBitmapByteOrder32Big | kCGImageAlphaLast),
        prov, NULL, true, kCGRenderingIntentDefault
    );
    CGDataProviderRelease(prov);
    if (src_cg == NULL) {
        CGColorSpaceRelease(cs);
        return nil;
    }

    CGContextRef ctx = CGBitmapContextCreate(
        NULL,
        tw,
        th,
        8,
        (size_t)tw * 4u,
        cs,
        (CGBitmapInfo)(kCGBitmapByteOrder32Big | kCGImageAlphaPremultipliedLast)
    );
    CGColorSpaceRelease(cs);
    if (ctx == NULL) {
        CGImageRelease(src_cg);
        return nil;
    }
    CGContextSetInterpolationQuality(ctx, kCGInterpolationHigh);
    CGContextDrawImage(ctx, CGRectMake(0.0, 0.0, (CGFloat)tw, (CGFloat)th), src_cg);
    CGImageRelease(src_cg);

    CGImageRef thumb_cg = CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    if (thumb_cg == NULL) return nil;
    NSImage *img = [[NSImage alloc] initWithCGImage:thumb_cg size:NSMakeSize((CGFloat)tw, (CGFloat)th)];
    CGImageRelease(thumb_cg);
    return img;
}

static NSButton *win_make_button(NSString *title, NSString *a11yLabel, SEL sel, id target, NSRect frame) {
    NSButton *b = [[NSButton alloc] initWithFrame:frame];
    b.title = title;
    b.bezelStyle = NSBezelStyleRounded;
    b.font = [NSFont systemFontOfSize:12.0 weight:NSFontWeightMedium];
    b.target = target;
    b.action = sel;
    b.accessibilityLabel = a11yLabel ?: title;
    return b;
}

static void win_activate_app(void) {
    if (NSApp == nil) return;
    if (@available(macOS 14.0, *)) {
        [NSApp activate];
    } else {
        [NSApp activateIgnoringOtherApps:YES];
    }
}

#include "language_services.h"
#include "selection_tools.h"

static void bloodsnap_surface(NSWindow *window) {
    NSInteger surface=[NSUserDefaults.standardUserDefaults integerForKey:@"BloodSnap.surface"];
    if (!surface) return;
    NSView *content=window.contentView;
    NSView *back=nil;
    if (@available(macOS 26,*)) {
        if (surface==2) {
            NSGlassEffectView *glass=[[NSGlassEffectView alloc] initWithFrame:content.bounds];
            glass.cornerRadius=16;
            back=glass;
        }
    }
    if (!back) {
        NSVisualEffectView *blur=[[NSVisualEffectView alloc] initWithFrame:content.bounds];
        blur.material=NSVisualEffectMaterialHUDWindow;
        blur.blendingMode=NSVisualEffectBlendingModeBehindWindow;
        back=blur;
    }
    window.opaque=NO; window.backgroundColor=NSColor.clearColor;
    back.autoresizingMask=NSViewWidthSizable|NSViewHeightSizable;
    [content addSubview:back positioned:NSWindowBelow relativeTo:nil];
}
static void bloodsnap_present_ocr(NSWindow *window) {
    bloodsnap_surface(window);
    NSInteger position=[NSUserDefaults.standardUserDefaults integerForKey:@"BloodSnap.ocrPosition"];
    [window center];
    if (position==1) { [window setFrameAutosaveName:@"MySsOCR"]; [window setFrameUsingName:@"MySsOCR"]; }
    if (position==2) {
        NSPoint p=NSEvent.mouseLocation;
        for (NSScreen *screen in NSScreen.screens) if (NSPointInRect(p,screen.frame)) {
            NSRect v=screen.visibleFrame;
            [window setFrameOrigin:NSMakePoint(MAX(NSMinX(v),MIN(p.x+10,NSMaxX(v)-NSWidth(window.frame))),MAX(NSMinY(v),MIN(p.y-NSHeight(window.frame),NSMaxY(v)-NSHeight(window.frame))))];
            break;
        }
    }
    [window makeKeyAndOrderFront:nil];
}
/* ---- Dual-Pane OCR & Custom Aspect-Fit LiveTextImageView ---- */

@interface BloodSnapLiveTextImageView : NSView
@property (nonatomic, strong) NSImage *image;
@property (nonatomic, strong) NSArray<NSValue *> *normBoxes; /* Vision and this unflipped view both use bottom-left coordinates. */
@property(nonatomic,weak) NSTextView *editor;
@property(nonatomic,copy) NSArray<NSString *> *observations;
@property(nonatomic,copy) NSArray<NSValue *> *ranges;
@property(nonatomic) CGFloat zoom;
@property(nonatomic) NSPoint pan;
@property(nonatomic) BOOL hideBoxes, handTool;
- (void)mapText;
- (void)zoomBy:(CGFloat)factor at:(NSPoint)point;
@end

@implementation BloodSnapLiveTextImageView {
    NSPoint _start, _previous;
    NSRect _marquee;
    BOOL _dragImage;
}

- (instancetype)initWithFrame:(NSRect)frame {
    self = [super initWithFrame:frame];
    if (self != nil) {
        _zoom = 1;
        self.accessibilityRole = NSAccessibilityImageRole;
        self.accessibilityLabel = bloodsnap_ui(@"拖动框选文字，按住 ⌥ 拖动图片",@"拖動框選文字，按住 ⌥ 拖動圖片",@"Drag to select text. Option-drag to pan.");
        self.toolTip=self.accessibilityLabel;
    }
    return self;
}

- (NSRect)aspectFitRect {
    if (self.image == nil || self.image.size.width <= 0.0 || self.image.size.height <= 0.0) {
        return self.bounds;
    }
    NSSize isz = self.image.size;
    NSSize bsz = self.bounds.size;
    CGFloat s = MIN(bsz.width / isz.width, bsz.height / isz.height);
    CGFloat dw=isz.width*s*_zoom, dh=isz.height*s*_zoom;
    CGFloat dx=MAX(0,(dw-bsz.width)/2), dy=MAX(0,(dh-bsz.height)/2);
    _pan.x=MIN(dx,MAX(-dx,_pan.x)); _pan.y=MIN(dy,MAX(-dy,_pan.y));
    return NSMakeRect((bsz.width-dw)/2+_pan.x,(bsz.height-dh)/2+_pan.y,dw,dh);
}
- (void)mapText {
    NSString *text=self.editor.string;
    NSMutableArray *ranges=[NSMutableArray array];
    NSMutableDictionary<NSString *,NSNumber *> *offsets=[NSMutableDictionary dictionary];
    for (NSString *line in self.observations) {
        NSString *needle=[line stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
        NSUInteger start=offsets[needle].unsignedIntegerValue;
        NSRange found=needle.length ? [text rangeOfString:needle options:NSLiteralSearch range:NSMakeRange(start,text.length-start)] : NSMakeRange(NSNotFound,0);
        if (found.length) offsets[needle]=@(NSMaxRange(found));
        [ranges addObject:[NSValue valueWithRange:found]];
    }
    self.ranges=ranges;
    self.needsDisplay=YES;
}
- (NSRect)boxAt:(NSUInteger)i fit:(NSRect)fit {
    NSRect b=_normBoxes[i].rectValue;
    return NSMakeRect(fit.origin.x+b.origin.x*fit.size.width,fit.origin.y+b.origin.y*fit.size.height,b.size.width*fit.size.width,b.size.height*fit.size.height);
}
- (void)zoomBy:(CGFloat)factor at:(NSPoint)point {
    NSRect fit=[self aspectFitRect];
    CGFloat old=_zoom;
    _zoom=MIN(64,MAX(1,_zoom*factor));
    _pan.x+=(point.x-NSMidX(fit))*(1-_zoom/old);
    _pan.y+=(point.y-NSMidY(fit))*(1-_zoom/old);
    [self aspectFitRect];
    self.needsDisplay=YES;
}
- (void)magnifyWithEvent:(NSEvent *)event {
    [self zoomBy:1+event.magnification at:[self convertPoint:event.locationInWindow fromView:nil]];
}
- (void)scrollWheel:(NSEvent *)event {
    if (event.modifierFlags & NSEventModifierFlagCommand) {
        [self zoomBy:exp(event.scrollingDeltaY*.02) at:[self convertPoint:event.locationInWindow fromView:nil]];
    } else {
        CGFloat scale=event.hasPreciseScrollingDeltas ? 1 : 12;
        _pan.x+=event.scrollingDeltaX*scale; _pan.y-=event.scrollingDeltaY*scale;
        [self aspectFitRect]; self.needsDisplay=YES;
    }
}
- (void)mouseDown:(NSEvent *)event {
    _start=_previous=[self convertPoint:event.locationInWindow fromView:nil];
    _dragImage=self.handTool || (event.modifierFlags & NSEventModifierFlagOption);
    if (_dragImage) [NSCursor.closedHandCursor set];
}
- (void)mouseDragged:(NSEvent *)event {
    NSPoint p=[self convertPoint:event.locationInWindow fromView:nil];
    if (_dragImage) {
        _pan.x+=p.x-_previous.x; _pan.y+=p.y-_previous.y;
        _previous=p; [self aspectFitRect];
    } else {
        _marquee=NSMakeRect(MIN(_start.x,p.x),MIN(_start.y,p.y),MAX(1,fabs(_start.x-p.x)),MAX(1,fabs(_start.y-p.y)));
    }
    self.needsDisplay=YES;
}
- (void)mouseUp:(NSEvent *)event {
    [self mouseDragged:event];
    if (_dragImage) { [NSCursor.arrowCursor set]; return; }
    NSRect fit=[self aspectFitRect];
    NSMutableIndexSet *characters=[NSMutableIndexSet indexSet];
    for (NSUInteger i=0;i<MIN(_normBoxes.count,_ranges.count);i++) {
        NSRange range=_ranges[i].rangeValue;
        if (range.length && NSMaxRange(range)<=_editor.string.length && NSIntersectsRect(_marquee,[self boxAt:i fit:fit])) [characters addIndexesInRange:range];
    }
    _marquee=NSZeroRect;
    NSMutableArray *selection=[NSMutableArray array];
    [characters enumerateRangesUsingBlock:^(NSRange range, __unused BOOL *stop){ [selection addObject:[NSValue valueWithRange:range]]; }];
    if (selection.count) {
        [self.window makeFirstResponder:_editor];
        _editor.selectedRanges=selection;
        [_editor scrollRangeToVisible:_editor.selectedRange];
    } else _editor.selectedRange=NSMakeRange(0,0);
    self.needsDisplay=YES;
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    [NSColor.underPageBackgroundColor setFill];
    NSRectFill(self.bounds);
    NSRect fit = [self aspectFitRect];
    if (self.image != nil) {
        [self.image drawInRect:fit fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1.0];
    }
    NSMutableIndexSet *selected=[NSMutableIndexSet indexSet];
    for (NSValue *value in _editor.selectedRanges) if (value.rangeValue.length) [selected addIndexesInRange:value.rangeValue];
    for (NSUInteger i=0;i<_normBoxes.count;i++) {
        NSRect box=[self boxAt:i fit:fit];
        if (!NSIntersectsRect(box,dirtyRect)) continue;
        BOOL highlight=!NSIsEmptyRect(_marquee) ? NSIntersectsRect(box,_marquee) : i<_ranges.count && _ranges[i].rangeValue.length && [selected intersectsIndexesInRange:_ranges[i].rangeValue];
        if (_hideBoxes && !highlight) continue;
        if (highlight) {
            [[NSColor.systemBlueColor colorWithAlphaComponent:.28] setFill];
            NSRectFillUsingOperation(box,NSCompositingOperationSourceOver);
        }
        [[NSColor.systemBlueColor colorWithAlphaComponent:highlight ? 1 : .52] setStroke];
        [[NSBezierPath bezierPathWithRoundedRect:box xRadius:3 yRadius:3] stroke];
    }
    if (!NSIsEmptyRect(_marquee)) {
        [[NSColor.systemBlueColor colorWithAlphaComponent:.12] setFill];
        NSRectFillUsingOperation(_marquee,NSCompositingOperationSourceOver);
        [NSColor.systemBlueColor setStroke]; [NSBezierPath strokeRect:_marquee];
    }
}

@end

#include "text_workspace.h"
static void workspace_translate(BloodSnapTextWorkspace *root);
static void workspace_end(BloodSnapTextWorkspace *root);
@interface BloodSnapOcrWindowController : NSObject <NSWindowDelegate>
@property (nonatomic, strong) NSWindow *window;
@property (nonatomic, strong) BloodSnapLiveTextImageView *liveView;
@property (nonatomic, strong) NSTextView *textView;
@end

@implementation BloodSnapOcrWindowController
- (void)onCopy:(id)sender {
    (void)sender;
    NSData *d = [(self.textView.string ?: @"") dataUsingEncoding:NSUTF8StringEncoding];
    bloodsnap_mac_event_push_bytes(BLOODSNAP_EVENT_OCR_COPY_TEXT, 0, 0, 0, 0, (const uint8_t *)d.bytes, (uint64_t)d.length);
}
- (void)onTranslate:(id)sender {
    workspace_translate((BloodSnapTextWorkspace *)self.window.contentView);
}
- (void)collapse:(id)sender {
    workspace_end((BloodSnapTextWorkspace *)self.window.contentView);
}
- (void)windowWillClose:(NSNotification *)notification {
    (void)notification;
    bloodsnap_mac_event_push(BLOODSNAP_EVENT_OCR_CLOSED, 0, 0, 0, 0, 0, 0);
}
@end

static BloodSnapOcrWindowController *g_ocr_ctrl = nil;

static BloodSnapOcrWindowController *win_build_ocr_controller(
    NSImage *img,
    NSArray<NSValue *> *boxes,
    NSString *text,
    NSString *copyTitle,
    NSString *transTitle
) {
    BloodSnapOcrWindowController *ctrl = [[BloodSnapOcrWindowController alloc] init];
    NSWindow *win = [[NSWindow alloc] initWithContentRect:NSMakeRect(160, 160, 820, 500)
                                                styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable)
                                                  backing:NSBackingStoreBuffered
                                                    defer:NO];
    win.title = bloodsnap_ui(@"BloodSnap 识字与翻译",@"BloodSnap 辨識與翻譯",@"BloodSnap OCR & Translation");
    win.releasedWhenClosed = NO;
    win.delegate = ctrl;

    BloodSnapLiveTextImageView *lv = [[BloodSnapLiveTextImageView alloc] initWithFrame:NSZeroRect];
    lv.image = img;
    lv.normBoxes = boxes;
    BloodSnapTextWorkspace *root=workspace_create(win,lv,text,@"",ctrl,transTitle);
    root.sourceCopy.toolTip=copyTitle;
    [root showResult:NO compare:NO];
    NSTextView *tv=root.source.documentView;

    ctrl.window = win;
    ctrl.liveView = lv;
    ctrl.textView = tv;
    return ctrl;
}

int32_t bloodsnap_mac_ocr_window_show(
    const uint8_t *rgba,
    uint64_t rgba_len,
    uint32_t w,
    uint32_t h,
    const double *boxes_f64,
    uint64_t boxes_f64_len,
    const uint8_t *text_utf8,
    uint64_t text_len,
    const uint8_t *observation_utf8,
    uint64_t observation_len
) {
    @autoreleasepool {
        if (NSApp == nil) return BLOODSNAP_MAC_ERR_NO_APP;
        bloodsnap_mac_ocr_window_close();
        NSImage *img = win_image_from_rgba(rgba, rgba_len, w, h);
        NSMutableArray<NSValue *> *boxes = [NSMutableArray array];
        if (boxes_f64 != NULL && boxes_f64_len >= 4u) {
            uint64_t count = boxes_f64_len / 4u;
            for (uint64_t i = 0; i < count; i++) {
                CGRect r = CGRectMake(boxes_f64[i * 4u], boxes_f64[i * 4u + 1u], boxes_f64[i * 4u + 2u], boxes_f64[i * 4u + 3u]);
                [boxes addObject:[NSValue valueWithRect:r]];
            }
        }
        NSString *text = win_copy_utf8(text_utf8, text_len);
        BloodSnapOcrWindowController *ctrl = win_build_ocr_controller(img, boxes, text, bloodsnap_ui(@"复制文字",@"複製文字",@"Copy Text"), bloodsnap_ui(@"翻译",@"翻譯",@"Translate"));
        ctrl.liveView.observations=[win_copy_utf8(observation_utf8,observation_len) componentsSeparatedByString:@"\n"];
        [ctrl.liveView mapText];
        g_ocr_ctrl = ctrl;
        win_activate_app();
        bloodsnap_present_ocr(ctrl.window);
        return BLOODSNAP_MAC_OK;
    }
}

extern void *bloodsnap_mac_vision_ocr_take_cached_cgimage(void);

int32_t bloodsnap_mac_ocr_window_show_cached(
    const double *boxes_f64,
    uint64_t boxes_f64_len,
    const uint8_t *text_utf8,
    uint64_t text_len,
    const uint8_t *observation_utf8,
    uint64_t observation_len
) {
    @autoreleasepool {
        if (NSApp == nil) return BLOODSNAP_MAC_ERR_NO_APP;
        bloodsnap_mac_ocr_window_close();
        CGImageRef cg = (CGImageRef)bloodsnap_mac_vision_ocr_take_cached_cgimage();
        NSImage *img = nil;
        if (cg != NULL) {
            img = [[NSImage alloc] initWithCGImage:cg size:NSMakeSize((CGFloat)CGImageGetWidth(cg), (CGFloat)CGImageGetHeight(cg))];
            CGImageRelease(cg);
        }
        NSMutableArray<NSValue *> *boxes = [NSMutableArray array];
        if (boxes_f64 != NULL && boxes_f64_len >= 4u) {
            uint64_t count = boxes_f64_len / 4u;
            for (uint64_t i = 0; i < count; i++) {
                CGRect r = CGRectMake(boxes_f64[i * 4u], boxes_f64[i * 4u + 1u], boxes_f64[i * 4u + 2u], boxes_f64[i * 4u + 3u]);
                [boxes addObject:[NSValue valueWithRect:r]];
            }
        }
        NSString *text = win_copy_utf8(text_utf8, text_len);
        BloodSnapOcrWindowController *ctrl = win_build_ocr_controller(img, boxes, text, bloodsnap_ui(@"复制文字",@"複製文字",@"Copy Text"), bloodsnap_ui(@"翻译",@"翻譯",@"Translate"));
        ctrl.liveView.observations=[win_copy_utf8(observation_utf8,observation_len) componentsSeparatedByString:@"\n"];
        [ctrl.liveView mapText];
        g_ocr_ctrl = ctrl;
        win_activate_app();
        bloodsnap_present_ocr(ctrl.window);
        return BLOODSNAP_MAC_OK;
    }
}

void bloodsnap_mac_ocr_window_close(void) {
    @autoreleasepool {
        BloodSnapOcrWindowController *ctrl = g_ocr_ctrl;
        g_ocr_ctrl = nil;
        if (ctrl != nil) {
            ctrl.window.delegate = nil;
            workspace_end((BloodSnapTextWorkspace *)ctrl.window.contentView);
            ctrl.liveView.image=nil;
            [ctrl.window makeFirstResponder:nil];
            ctrl.window.contentView=nil;
            [ctrl.window orderOut:nil];
            [ctrl.window close];
            ctrl.window = nil;
        }
    }
}

/* ---- LaTeX Result WKWebView Window (Non-Persistent Store) ---- */

@interface BloodSnapLatexWindowController : NSObject <NSWindowDelegate>
@property (nonatomic, strong) NSWindow *window;
@property (nonatomic, strong) WKWebView *webView;
@property (nonatomic, copy) NSString *latexSource;
@end

static BloodSnapLatexWindowController *g_latex_ctrl = nil;

@implementation BloodSnapLatexWindowController
- (void)onCopyLatex:(id)sender {
    (void)sender;
    NSPasteboard *pb = [NSPasteboard generalPasteboard];
    [pb clearContents];
    [pb setString:(self.latexSource ?: @"") forType:NSPasteboardTypeString];
}
- (void)windowWillClose:(NSNotification *)notification {
    (void)notification;
    if (self.webView != nil) {
        [self.webView stopLoading];
        [self.webView removeFromSuperview];
        self.webView = nil;
    }
    self.window.delegate = nil;
    self.window = nil;
    if (g_latex_ctrl == self) {
        g_latex_ctrl = nil;
    }
    bloodsnap_mac_reclaim_memory();
}
@end

static BloodSnapLatexWindowController *win_build_latex_controller(NSString *latex, NSString *html) {
    BloodSnapLatexWindowController *ctrl = [[BloodSnapLatexWindowController alloc] init];
    ctrl.latexSource = latex ?: @"";
    NSWindow *win = [[NSWindow alloc] initWithContentRect:NSMakeRect(220, 220, 560, 340)
                                                styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable)
                                                  backing:NSBackingStoreBuffered
                                                    defer:NO];
    win.title = bloodsnap_ui(@"BloodSnap 公式预览",@"BloodSnap 公式預覽",@"BloodSnap Formula Preview");
    win.contentMinSize=NSMakeSize(400,240);
    win.releasedWhenClosed = NO;
    win.delegate = ctrl;

    WKWebViewConfiguration *cfg = [[WKWebViewConfiguration alloc] init];
    cfg.websiteDataStore = [WKWebsiteDataStore nonPersistentDataStore];
    WKWebView *wv = [[WKWebView alloc] initWithFrame:NSMakeRect(12, 52, 536, 276) configuration:cfg];
    wv.autoresizingMask=NSViewWidthSizable|NSViewHeightSizable;
    wv.accessibilityLabel = @"LaTeX formula preview";
    [wv loadHTMLString:(html ?: @"") baseURL:nil];
    [win.contentView addSubview:wv];

    NSButton *copy=win_make_button(bloodsnap_ui(@"复制 LaTeX",@"複製 LaTeX",@"Copy LaTeX"),nil,@selector(onCopyLatex:),ctrl,NSMakeRect(426,12,122,28));
    copy.autoresizingMask=NSViewMinXMargin;
    [win.contentView addSubview:copy];
    ctrl.window = win;
    ctrl.webView = wv;
    return ctrl;
}

int32_t bloodsnap_mac_latex_window_show(
    const uint8_t *latex_utf8,
    uint64_t latex_len,
    const uint8_t *html_utf8,
    uint64_t html_len
) {
    @autoreleasepool {
        if (NSApp == nil) return BLOODSNAP_MAC_ERR_NO_APP;
        bloodsnap_mac_latex_window_close();
        NSString *latex = win_copy_utf8(latex_utf8, latex_len);
        NSString *html = win_copy_utf8(html_utf8, html_len);
        BloodSnapLatexWindowController *ctrl = win_build_latex_controller(latex, html);
        g_latex_ctrl = ctrl;
        [ctrl.window center];
        [ctrl.window makeKeyAndOrderFront:nil];
        return BLOODSNAP_MAC_OK;
    }
}

void bloodsnap_mac_latex_window_close(void) {
    @autoreleasepool {
        BloodSnapLatexWindowController *ctrl = g_latex_ctrl;
        g_latex_ctrl = nil;
        if (ctrl != nil) {
            if (ctrl.webView != nil) {
                [ctrl.webView stopLoading];
                [ctrl.webView removeFromSuperview];
                ctrl.webView = nil;
            }
            ctrl.window.delegate = nil;
            [ctrl.window orderOut:nil];
            [ctrl.window close];
            ctrl.window = nil;
        }
    }
}

/* ---- Floating Multi-Engine Translation Window ---- */

@interface BloodSnapTranslateWindowController : NSObject <NSWindowDelegate>
@property (nonatomic, strong) NSPanel *panel;
@property(nonatomic,strong) BloodSnapTextWorkspace *workspace;
@property (nonatomic, strong) NSTextView *sourceView;
@property (nonatomic, strong) NSTextView *resultView, *comparison;
@property (nonatomic, strong) BloodSnapLanguageJob *localJob, *remoteJob;
@property(nonatomic) BOOL awaitingProfile;
@end

@implementation BloodSnapTranslateWindowController
- (void)onTranslate:(id)sender {
    BloodSnapTextWorkspace *root=self.workspace;
    if (root.state==BloodSnapRunning) { workspace_stop(root); return; }
    if (![self.sourceView.string stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet].length) {
        root.status.stringValue=bloodsnap_ui(@"请先输入原文",@"請先輸入原文",@"Enter source text first");
        [root.window makeFirstResponder:self.sourceView]; return;
    }
    NSData *d=[self.sourceView.string dataUsingEncoding:NSUTF8StringEncoding];
    if (root.engine.indexOfSelectedItem==BloodSnapProfile) {
        self.awaitingProfile=YES;
        [root showResult:YES compare:NO];
        [root display:@"" secondary:NO valid:NO];
        root.state=BloodSnapRunning;
        bloodsnap_mac_event_push_bytes(BLOODSNAP_EVENT_TRANSLATE_SUBMIT,root.from.indexOfSelectedItem,root.to.indexOfSelectedItem,0,0,d.bytes,d.length);
    } else bloodsnap_mac_translate_native(d.bytes,d.length,0,0);
}
- (void)onSpeak:(id)sender {
    NSTextView *result=sender==self.workspace.otherSpeak ? self.comparison : self.resultView;
    NSData *d=[result.string dataUsingEncoding:NSUTF8StringEncoding];
    bloodsnap_mac_event_push_bytes(BLOODSNAP_EVENT_TRANSLATE_SPEAK, 0, 0, 0, 0, (const uint8_t *)d.bytes, (uint64_t)d.length);
}
- (void)copyResult:(NSButton *)sender toBoard:(NSPasteboard *)pb {
    if (!sender.enabled) return;
    NSTextView *result=sender==self.workspace.otherCopy ? self.comparison : self.resultView;
    [pb clearContents]; [pb setString:result.string forType:NSPasteboardTypeString];
}
- (void)onCopyResult:(NSButton *)sender {
    [self copyResult:sender toBoard:NSPasteboard.generalPasteboard];
}
- (void)windowWillClose:(NSNotification *)notification {
    (void)notification;
    [self.localJob cancel]; [self.remoteJob cancel];
    self.awaitingProfile=NO;
    bloodsnap_mac_event_push(BLOODSNAP_EVENT_TRANSLATE_CLOSED, 0, 0, 0, 0, 0, 0);
}
@end

static BloodSnapTranslateWindowController *g_trans_ctrl = nil;
static void workspace_stop(BloodSnapTextWorkspace *root) {
    if (g_trans_ctrl.workspace!=root) return;
    [g_trans_ctrl.localJob cancel]; [g_trans_ctrl.remoteJob cancel];
    g_trans_ctrl.localJob=nil; g_trans_ctrl.remoteJob=nil;
    g_trans_ctrl.awaitingProfile=NO;
    if (!root.resultCopy.enabled) [root display:@"" secondary:NO valid:NO];
    if (!root.otherCopy.enabled) [root display:@"" secondary:YES valid:NO];
    bloodsnap_mac_event_push(BLOODSNAP_EVENT_TRANSLATE_CLOSED,1,0,0,0,0,0);
    root.state=BloodSnapStopped;
}

static void workspace_bind(BloodSnapTranslateWindowController *ctrl, BloodSnapTextWorkspace *root) {
    ctrl.workspace=root;
    ctrl.sourceView=root.source.documentView;
    ctrl.resultView=root.result.documentView;
    ctrl.comparison=root.other.documentView;
    root.speak.target=root.resultCopy.target=root.otherCopy.target=root.otherSpeak.target=ctrl;
}
static void workspace_translate(BloodSnapTextWorkspace *root) {
    if (g_trans_ctrl.workspace!=root) {
        bloodsnap_mac_translate_window_close();
        g_trans_ctrl=[BloodSnapTranslateWindowController new];
        workspace_bind(g_trans_ctrl,root);
    }
    [g_trans_ctrl onTranslate:nil];
}
static void workspace_end(BloodSnapTextWorkspace *root) {
    if (root && g_trans_ctrl.workspace==root) {
        bloodsnap_mac_translate_window_close();
        bloodsnap_mac_event_push(BLOODSNAP_EVENT_TRANSLATE_CLOSED,1,0,0,0,0,0);
    }
}
static BloodSnapTranslateWindowController *win_build_translate_controller(NSString *source, NSString *result) {
    BloodSnapTranslateWindowController *ctrl = [[BloodSnapTranslateWindowController alloc] init];
    NSPanel *panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(260, 200, 680, 480)
                                                styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable | NSWindowStyleMaskNonactivatingPanel)
                                                  backing:NSBackingStoreBuffered
                                                    defer:NO];
    panel.title = bloodsnap_ui(@"BloodSnap 翻译",@"BloodSnap 翻譯",@"BloodSnap Translate");
    panel.releasedWhenClosed=NO;
    panel.level = NSFloatingWindowLevel;
    panel.floatingPanel = YES;
    panel.delegate = ctrl;

    ctrl.panel=panel;
    workspace_bind(ctrl,workspace_create(panel,nil,source,result,ctrl,bloodsnap_ui(@"翻译",@"翻譯",@"Translate")));
    return ctrl;
}

int32_t bloodsnap_mac_translate_window_show(
    const uint8_t *source_utf8,
    uint64_t source_len,
    const uint8_t *result_utf8,
    uint64_t result_len
) {
    @autoreleasepool {
        if (NSApp == nil) return BLOODSNAP_MAC_ERR_NO_APP;
        bloodsnap_mac_translate_window_close();
        NSString *src = win_copy_utf8(source_utf8, source_len);
        NSString *res = win_copy_utf8(result_utf8, result_len);
        BloodSnapTranslateWindowController *ctrl = win_build_translate_controller(src, res);
        g_trans_ctrl = ctrl;
        bloodsnap_surface(ctrl.panel);
        [ctrl.panel center];
        [ctrl.panel makeKeyAndOrderFront:nil];
        return BLOODSNAP_MAC_OK;
    }
}

int32_t bloodsnap_mac_translate_profile_pending(void) {
    return g_trans_ctrl.awaitingProfile && g_trans_ctrl.workspace.engine.indexOfSelectedItem==BloodSnapProfile;
}

int32_t bloodsnap_mac_translate_native(const uint8_t *source, uint64_t length, int32_t replace, int32_t configured) {
    if (replace) { bloodsnap_replace_selected(); return 1; }
    BloodSnapTranslateWindowController *ctrl=g_trans_ctrl;
    BloodSnapTextWorkspace *root=ctrl.workspace;
    NSString *text=win_copy_utf8(source,length);
    if (!ctrl || ![ctrl.sourceView.string isEqual:text]) return 1;
    BloodSnapEngine engine=root.engine.indexOfSelectedItem;
    BOOL compare=engine==BloodSnapCompare;
    if (engine==BloodSnapProfile && root.state==BloodSnapStopped) return 1;
    [root showResult:YES compare:compare];
    if (engine==BloodSnapProfile) {
        ctrl.awaitingProfile=configured;
        root.state=configured ? BloodSnapRunning : BloodSnapFailed;
        if (!configured) [root display:bloodsnap_ui(@"未找到配置文件服务，请选择 Apple 或设置自定义模型",@"找不到設定檔服務，請選擇 Apple 或設定自訂模型",@"No profile available. Choose Apple or configure a custom model.") secondary:NO valid:NO];
        return !configured;
    }
    [ctrl.localJob cancel]; [ctrl.remoteJob cancel];
    BOOL retry=compare && root.state==BloodSnapFailed;
    ctrl.localJob=engine==BloodSnapModel || (retry && root.resultCopy.enabled) ? nil : [BloodSnapLanguageJob new];
    ctrl.remoteJob=engine==BloodSnapApple || (retry && root.otherCopy.enabled) ? nil : [BloodSnapLanguageJob new];
    root.state=BloodSnapRunning;
    for (int index=0;index<(compare?2:1);index++) {
        BOOL remote=index || engine==BloodSnapModel;
        BloodSnapLanguageJob *job=remote ? ctrl.remoteJob : ctrl.localJob;
        if (!job) continue;
        job.sourceLanguage=root.sourceCode; job.targetLanguage=root.targetCode;
        [root display:root.status.stringValue secondary:index valid:NO];
        __weak BloodSnapTranslateWindowController *weak=ctrl;
        [job run:@[text] image:nil remote:remote completion:^(NSArray *lines,NSString *error){
            BloodSnapTranslateWindowController *owner=weak;
            BloodSnapTextWorkspace *view=owner.workspace;
            if (remote) owner.remoteJob=nil; else owner.localJob=nil;
            [view display:lines.firstObject ?: error secondary:index valid:lines.count>0];
            if (!owner.remoteJob && !owner.localJob) {
                view.state=view.resultCopy.enabled && (!compare || view.otherCopy.enabled) ? BloodSnapDone : BloodSnapFailed;
            }
        }];
    }
    return 1;
}

#include "image_translation.h"

int32_t bloodsnap_mac_translate_window_update(
    const uint8_t *result_utf8,
    uint64_t result_len,
    const uint8_t *status_utf8,
    uint64_t status_len
) {
    @autoreleasepool {
        BloodSnapTranslateWindowController *ctrl = g_trans_ctrl;
        if (ctrl == nil) return BLOODSNAP_MAC_ERR_NOT_FOUND;
        if (!ctrl.awaitingProfile) return BLOODSNAP_MAC_OK;
        NSString *text=win_copy_utf8(result_utf8,result_len);
        NSString *st=win_copy_utf8(status_utf8,status_len);
        BOOL running=[st hasPrefix:@"Streaming"], done=[st isEqual:@"Done"] && text.length;
        ctrl.awaitingProfile=running;
        if (!running && !done) {
            NSInteger code=[st isEqual:@"Auth required"] ? 401 : 0;
            for (NSNumber *candidate in @[@401,@403,@402,@429,@408,@500,@503]) {
                if ([st containsString:candidate.stringValue]) code=candidate.integerValue;
            }
            if ([st containsString:@"413"]) text=bloodsnap_ui(@"译文过长，请分段翻译",@"譯文過長，請分段翻譯",@"Response too long. Translate in smaller sections.");
            else if (![st isEqual:@"Auth required"] || !text.length) text=bloodsnap_service_error(code,nil,nil);
        }
        [ctrl.workspace display:text secondary:NO valid:done];
        ctrl.workspace.state=running ? BloodSnapRunning : done ? BloodSnapDone : BloodSnapFailed;
        return BLOODSNAP_MAC_OK;
    }
}

void bloodsnap_mac_translate_window_close(void) {
    @autoreleasepool {
        BloodSnapTranslateWindowController *ctrl = g_trans_ctrl;
        g_trans_ctrl = nil;
        [ctrl.localJob cancel]; [ctrl.remoteJob cancel];
        ctrl.localJob=nil; ctrl.remoteJob=nil;
        ctrl.awaitingProfile=NO;
        if (ctrl.workspace.preview) {
            [ctrl.workspace showResult:NO compare:NO];
            [ctrl.workspace display:@"" secondary:NO valid:NO];
            [ctrl.workspace display:@"" secondary:YES valid:NO];
            ctrl.workspace.state=BloodSnapReady;
        }
        if (ctrl.panel != nil) {
            ctrl.panel.delegate = nil;
            [ctrl.panel makeFirstResponder:nil];
            ctrl.panel.contentView=nil;
            [ctrl.panel orderOut:nil];
            [ctrl.panel close];
            ctrl.panel = nil;
        }
    }
}

/* ---- NSURLSessionDataDelegate Ephemeral Streaming SSE Client ---- */

@interface BloodSnapSseStreamDelegate : NSObject <NSURLSessionDataDelegate>
@property (nonatomic, assign) uint64_t streamId;
@property (nonatomic) NSUInteger received;
@property (nonatomic, strong) NSData *partialUTF8;
@property (nonatomic, assign) NSInteger statusCode;
@property (nonatomic, strong) NSURLSession *session;
@property (nonatomic, strong) NSURLSessionDataTask *task;
@end

static pthread_mutex_t g_sse_mu = PTHREAD_MUTEX_INITIALIZER;
static NSMutableDictionary<NSNumber *, BloodSnapSseStreamDelegate *> *g_sse_streams = nil;

@implementation BloodSnapSseStreamDelegate

- (void)URLSession:(NSURLSession *)session
          dataTask:(NSURLSessionDataTask *)dataTask
didReceiveResponse:(NSURLResponse *)response
 completionHandler:(void (^)(NSURLSessionResponseDisposition))completionHandler {
    (void)session;
    (void)dataTask;
    if ([response isKindOfClass:[NSHTTPURLResponse class]]) {
        self.statusCode = ((NSHTTPURLResponse *)response).statusCode;
    }
    completionHandler(NSURLSessionResponseAllow);
}

- (void)URLSession:(NSURLSession *)session
          dataTask:(NSURLSessionDataTask *)dataTask
    didReceiveData:(NSData *)data {
    (void)session;
    if (self.statusCode<200 || self.statusCode>=300) { [dataTask cancel]; return; }
    if (data.length>2097152-self.received) { self.statusCode=413; [dataTask cancel]; return; }
    self.received+=data.length;
    // NSURLSession may split a multibyte character at any byte boundary.
    if (self.partialUTF8.length) {
        NSMutableData *joined=self.partialUTF8.mutableCopy;
        [joined appendData:data]; data=joined;
        self.partialUTF8=nil;
    }
    if (data.length) {
        const uint8_t *bytes=data.bytes;
        NSUInteger last=data.length-1;
        while (last && data.length-last<4 && (bytes[last]&0xc0)==0x80) last--;
        NSUInteger expected=bytes[last]>=0xf0 ? 4 : bytes[last]>=0xe0 ? 3 : bytes[last]>=0xc0 ? 2 : 1;
        if (data.length-last<expected) {
            self.partialUTF8=[data subdataWithRange:NSMakeRange(last,data.length-last)];
            if (!last) return;
            data=[data subdataWithRange:NSMakeRange(0,last)];
        }
        bloodsnap_mac_event_push_bytes(
            BLOODSNAP_EVENT_SSE_CHUNK,
            (int64_t)self.streamId,
            (int64_t)self.statusCode,
            0, 0,
            (const uint8_t *)data.bytes,
            (uint64_t)data.length
        );
    }
}

- (void)URLSession:(NSURLSession *)session
              task:(NSURLSessionTask *)task
didCompleteWithError:(NSError *)error {
    (void)task;
    if (error || self.statusCode<200 || self.statusCode>=300 || self.partialUTF8.length) {
        NSData *msg = [[NSString stringWithFormat:@"HTTP %ld",(long)self.statusCode] dataUsingEncoding:NSUTF8StringEncoding];
        bloodsnap_mac_event_push_bytes(
            BLOODSNAP_EVENT_SSE_ERROR,
            (int64_t)self.streamId,
            (int64_t)self.statusCode,
            (int64_t)error.code,
            0,
            (const uint8_t *)msg.bytes,
            (uint64_t)msg.length
        );
    } else {
        bloodsnap_mac_event_push(BLOODSNAP_EVENT_SSE_DONE, (int64_t)self.streamId, (int64_t)self.statusCode, 0, 0, 0, 0);
    }
    pthread_mutex_lock(&g_sse_mu);
    if (g_sse_streams[@(self.streamId)]==self) [g_sse_streams removeObjectForKey:@(self.streamId)];
    pthread_mutex_unlock(&g_sse_mu);
    [session finishTasksAndInvalidate];
}

@end

int32_t bloodsnap_mac_http_stream_post_start(
    uint64_t stream_id,
    const uint8_t *url,
    uint64_t url_len,
    const uint8_t *auth_header,
    uint64_t auth_len,
    const uint8_t *body,
    uint64_t body_len,
    uint32_t timeout_ms
) {
    @autoreleasepool {
        NSString *urlStr = win_copy_utf8(url, url_len);
        NSURL *nsUrl = [NSURL URLWithString:urlStr];
        if (nsUrl == nil || (![nsUrl.scheme isEqualToString:@"https"] && ![nsUrl.scheme isEqualToString:@"http"])) {
            return BLOODSNAP_MAC_ERR_INVALID_URL;
        }
        NSMutableURLRequest *req = [NSMutableURLRequest requestWithURL:nsUrl];
        req.HTTPMethod = @"POST";
        req.timeoutInterval = (timeout_ms > 0u) ? ((double)timeout_ms / 1000.0) : 60.0;
        [req setValue:@"application/json" forHTTPHeaderField:@"Content-Type"];
        [req setValue:@"text/event-stream" forHTTPHeaderField:@"Accept"];
        if (auth_header != NULL && auth_len > 0u) {
            NSString *auth = win_copy_utf8(auth_header, auth_len);
            if (auth.length > 0) [req setValue:auth forHTTPHeaderField:@"Authorization"];
        }
        if (body != NULL && body_len > 0u) {
            req.HTTPBody = [NSData dataWithBytes:body length:(size_t)body_len];
        }

        BloodSnapSseStreamDelegate *del = [[BloodSnapSseStreamDelegate alloc] init];
        del.streamId = stream_id;
        NSURLSessionConfiguration *cfg = [NSURLSessionConfiguration ephemeralSessionConfiguration];
        cfg.HTTPShouldSetCookies = NO;
        cfg.URLCache = nil;
        NSURLSession *sess = [NSURLSession sessionWithConfiguration:cfg delegate:del delegateQueue:nil];
        NSURLSessionDataTask *task = [sess dataTaskWithRequest:req];
        del.session = sess;
        del.task = task;

        pthread_mutex_lock(&g_sse_mu);
        if (g_sse_streams == nil) g_sse_streams = [NSMutableDictionary dictionary];
        g_sse_streams[@(stream_id)] = del;
        pthread_mutex_unlock(&g_sse_mu);

        [task resume];
        return BLOODSNAP_MAC_OK;
    }
}

void bloodsnap_mac_http_stream_cancel(uint64_t stream_id) {
    @autoreleasepool {
        pthread_mutex_lock(&g_sse_mu);
        BloodSnapSseStreamDelegate *del = g_sse_streams[@(stream_id)];
        [g_sse_streams removeObjectForKey:@(stream_id)];
        pthread_mutex_unlock(&g_sse_mu);
        if (del != nil) {
            [del.task cancel];
            [del.session invalidateAndCancel];
        }
    }
}

/* ---- AVSpeechSynthesizer TTS & NLLanguageRecognizer ---- */

static AVSpeechSynthesizer *g_tts = nil;

int32_t bloodsnap_mac_tts_speak(
    const uint8_t *text_utf8,
    uint64_t text_len,
    const uint8_t *lang_bcp47,
    uint64_t lang_len
) {
    @autoreleasepool {
        NSString *text = win_copy_utf8(text_utf8, text_len);
        if (text.length == 0) return BLOODSNAP_MAC_ERR_INVALID_ARG;
        if (g_tts == nil) g_tts = [[AVSpeechSynthesizer alloc] init];
        if (g_tts.isSpeaking) [g_tts stopSpeakingAtBoundary:AVSpeechBoundaryImmediate];
        AVSpeechUtterance *utt = [AVSpeechUtterance speechUtteranceWithString:text];
        NSString *lang = win_copy_utf8(lang_bcp47, lang_len);
        if (lang.length > 0) {
            AVSpeechSynthesisVoice *v = [AVSpeechSynthesisVoice voiceWithLanguage:lang];
            if (v != nil) utt.voice = v;
        }
        [g_tts speakUtterance:utt];
        return BLOODSNAP_MAC_OK;
    }
}

void bloodsnap_mac_tts_stop(void) {
    @autoreleasepool {
        if (g_tts != nil) {
            [g_tts stopSpeakingAtBoundary:AVSpeechBoundaryImmediate];
            g_tts = nil;
        }
    }
}

int32_t bloodsnap_mac_nl_detect_language(
    const uint8_t *text_utf8,
    uint64_t text_len,
    uint64_t *out_token,
    uint64_t *out_len
) {
    @autoreleasepool {
        if (out_token == NULL || out_len == NULL) return BLOODSNAP_MAC_ERR_INVALID_ARG;
        *out_token = 0u;
        *out_len = 0u;
        NSString *text = win_copy_utf8(text_utf8, text_len);
        if (text.length == 0) return BLOODSNAP_MAC_ERR_INVALID_ARG;
        NLLanguageRecognizer *rec = [[NLLanguageRecognizer alloc] init];
        [rec processString:text];
        NLLanguage dom = rec.dominantLanguage;
        NSString *code = dom ?: @"und";
        NSData *utf8 = [code dataUsingEncoding:NSUTF8StringEncoding];
        return bloodsnap_mac_buf_store_bytes(utf8.bytes, (uint64_t)utf8.length, out_token, out_len);
    }
}

/* ---- Selection Bubble, Extended AX Reader (60ms timeout + AXSecureTextField + dlsym AXTextMarkerRange) ---- */

@interface BloodSnapSelectionBubbleController : NSObject
@property (nonatomic, strong) NSPanel *panel;
@end

@implementation BloodSnapSelectionBubbleController
- (void)act:(NSButton *)sender { bloodsnap_selection_action(sender.tag); }
@end

static BloodSnapSelectionBubbleController *g_bubble_ctrl = nil;

int32_t bloodsnap_mac_selection_bubble_show(double x, double y, int32_t editable) {
    @autoreleasepool {
        if (NSApp == nil) return BLOODSNAP_MAC_ERR_NO_APP;
        bloodsnap_mac_selection_bubble_close();
        NSArray *order=[NSUserDefaults.standardUserDefaults arrayForKey:@"BloodSnap.actions"] ?: @[@1,@2,@3,@4,@5,@6,@7,@8,@9,@10,@11];
        NSMutableOrderedSet *visible=[NSMutableOrderedSet orderedSet];
        for (id value in order) {
            if (![value respondsToSelector:@selector(integerValue)]) continue;
            NSInteger i=[value integerValue];
            if (i>=1 && i<=11 && (i!=4 || editable)) [visible addObject:@(i)];
        }
        if (!visible.count) return BLOODSNAP_MAC_OK;
        CGFloat bw=12+visible.count*34;
        for (NSScreen *screen in NSScreen.screens) if (NSPointInRect(NSEvent.mouseLocation,screen.frame)) {
            NSRect v=screen.visibleFrame;
            x=MAX(NSMinX(v),MIN(x,NSMaxX(v)-bw)); y=MAX(NSMinY(v),MIN(y,NSMaxY(v)-36));
        }
        NSPanel *panel = [[NSPanel alloc] initWithContentRect:NSMakeRect((CGFloat)x, (CGFloat)y, bw, 36.0)
                                                    styleMask:(NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel)
                                                      backing:NSBackingStoreBuffered
                                                        defer:NO];
        panel.level = NSFloatingWindowLevel;
        panel.floatingPanel = YES;
        panel.backgroundColor = [NSColor windowBackgroundColor];
        panel.hasShadow = YES;

        BloodSnapSelectionBubbleController *ctrl = [[BloodSnapSelectionBubbleController alloc] init];
        NSView *cv = panel.contentView;
        NSArray *icons=@[@"character.bubble",@"book",@"speaker.wave.2",@"arrow.left.arrow.right",@"magnifyingglass",@"link",@"doc.on.doc",@"plus.rectangle",@"text.alignleft",@"tray",@"pin"];
        NSArray *titles=[bloodsnap_ui(@"翻译 词典 朗读 原地替换 搜索 打开 复制 追加复制 单行复制 暂存 贴图",@"翻譯 詞典 朗讀 原地替換 搜尋 開啟 複製 追加複製 單行複製 暫存 貼圖",@"Translate Define Speak Replace Search Open Copy Append Single-line Shelf Pin") componentsSeparatedByString:@" "];
        NSUInteger xPos=6;
        for (NSNumber *number in visible) {
            NSInteger i=number.integerValue-1;
            NSButton *b=win_make_button(@"",titles[i],@selector(act:),ctrl,NSMakeRect(xPos,4,32,28));
            b.bordered=NO; b.tag=i+1; b.toolTip=titles[i];
            b.image=[NSImage imageWithSystemSymbolName:icons[i] accessibilityDescription:titles[i]];
            [cv addSubview:b]; xPos+=34;
        }
        ctrl.panel = panel;
        g_bubble_ctrl = ctrl;
        [panel orderFrontRegardless];
        return BLOODSNAP_MAC_OK;
    }
}

void bloodsnap_mac_selection_bubble_close(void) {
    @autoreleasepool {
        BloodSnapSelectionBubbleController *ctrl = g_bubble_ctrl;
        g_bubble_ctrl = nil;
        if (ctrl != nil) {
            [ctrl.panel orderOut:nil];
            [ctrl.panel close];
            ctrl.panel = nil;
        }
    }
}

int32_t bloodsnap_mac_frontmost_app_info(int32_t *out_pid, uint64_t *out_token, uint64_t *out_len) {
    @autoreleasepool {
        if (out_pid == NULL || out_token == NULL || out_len == NULL) return BLOODSNAP_MAC_ERR_INVALID_ARG;
        *out_pid = 0;
        *out_token = 0u;
        *out_len = 0u;
        NSRunningApplication *front = [NSWorkspace sharedWorkspace].frontmostApplication;
        if (front == nil) return BLOODSNAP_MAC_ERR_NOT_FOUND;
        *out_pid = (int32_t)front.processIdentifier;
        NSString *bid = front.bundleIdentifier ?: @"";
        NSData *utf8 = [bid dataUsingEncoding:NSUTF8StringEncoding];
        return bloodsnap_mac_buf_store_bytes(utf8.bytes, (uint64_t)utf8.length, out_token, out_len);
    }
}

int32_t bloodsnap_mac_ax_read_selection_ex(
    int32_t *out_is_secure,
    int32_t *out_is_editable,
    int32_t *out_front_pid,
    uint64_t *out_token,
    uint64_t *out_len
) {
    @autoreleasepool {
        if (out_is_secure == NULL || out_is_editable == NULL || out_front_pid == NULL || out_token == NULL || out_len == NULL) {
            return BLOODSNAP_MAC_ERR_INVALID_ARG;
        }
        *out_is_secure = 0;
        *out_is_editable = 0;
        *out_front_pid = 0;
        *out_token = 0u;
        *out_len = 0u;

        NSRunningApplication *front = [NSWorkspace sharedWorkspace].frontmostApplication;
        if (front != nil) *out_front_pid = (int32_t)front.processIdentifier;
        if (!AXIsProcessTrusted()) return BLOODSNAP_MAC_ERR_NO_PERMISSION;

        AXUIElementRef sysWide = AXUIElementCreateSystemWide();
        if (sysWide == NULL) return BLOODSNAP_MAC_ERR_FAILED;
        AXUIElementSetMessagingTimeout(sysWide, 0.06f); /* 60ms MSnip budget */

        CFTypeRef focused = NULL;
        AXError err = AXUIElementCopyAttributeValue(sysWide, kAXFocusedUIElementAttribute, &focused);
        CFRelease(sysWide);
        if (err != kAXErrorSuccess || focused == NULL) return BLOODSNAP_MAC_ERR_NOT_FOUND;

        AXUIElementRef elem = (AXUIElementRef)focused;
        AXUIElementSetMessagingTimeout(elem, 0.06f);

        /* Security guard: never read AXSecureTextField or AXContainsProtectedContent */
        CFTypeRef roleVal = NULL;
        if (AXUIElementCopyAttributeValue(elem, kAXRoleAttribute, &roleVal) == kAXErrorSuccess && roleVal != NULL) {
            if (CFGetTypeID(roleVal) == CFStringGetTypeID() && CFEqual(roleVal, CFSTR("AXSecureTextField"))) {
                *out_is_secure = 1;
                CFRelease(roleVal);
                CFRelease(focused);
                return BLOODSNAP_MAC_ERR_NO_PERMISSION;
            }
            CFRelease(roleVal);
        }
        CFTypeRef subroleVal = NULL;
        if (AXUIElementCopyAttributeValue(elem, kAXSubroleAttribute, &subroleVal) == kAXErrorSuccess && subroleVal != NULL) {
            if (CFGetTypeID(subroleVal) == CFStringGetTypeID() && CFEqual(subroleVal, CFSTR("AXSecureTextField"))) {
                *out_is_secure = 1;
                CFRelease(subroleVal);
                CFRelease(focused);
                return BLOODSNAP_MAC_ERR_NO_PERMISSION;
            }
            CFRelease(subroleVal);
        }

        CFTypeRef protectedValue=NULL;
        AXUIElementCopyAttributeValue(elem,CFSTR("AXContainsProtectedContent"),&protectedValue);
        if (protectedValue) {
            BOOL secure=CFEqual(protectedValue,kCFBooleanTrue);
            CFRelease(protectedValue);
            if (secure) { *out_is_secure=1; CFRelease(focused); return BLOODSNAP_MAC_ERR_NO_PERMISSION; }
        }
        Boolean settable = false;
        if (AXUIElementIsAttributeSettable(elem, kAXSelectedTextAttribute, &settable) == kAXErrorSuccess && settable) {
            *out_is_editable = 1;
        }

        NSString *selected = nil;
        CFTypeRef selVal = NULL;
        if (AXUIElementCopyAttributeValue(elem, kAXSelectedTextAttribute, &selVal) == kAXErrorSuccess && selVal != NULL) {
            if (CFGetTypeID(selVal) == CFStringGetTypeID()) {
                selected = [(__bridge NSString *)selVal copy];
            }
            CFRelease(selVal);
        }

        // Some editors only supply the selected range and AXStringForRange.
        if (!selected.length) {
            CFTypeRef range=NULL;
            AXUIElementCopyAttributeValue(elem,kAXSelectedTextRangeAttribute,&range);
            CFRange span={0};
            if (range && CFGetTypeID(range)==AXValueGetTypeID() && AXValueGetValue((AXValueRef)range,kAXValueCFRangeType,&span) && span.location>=0 && span.length>0 && span.length<=65536) {
                CFTypeRef value=NULL;
                AXUIElementCopyParameterizedAttributeValue(elem,kAXStringForRangeParameterizedAttribute,range,&value);
                if (value && CFGetTypeID(value)==CFStringGetTypeID()) selected=[(__bridge NSString *)value copy];
                if (value) CFRelease(value);
            }
            if (range) CFRelease(range);
        }
        /* Chromium/WebKit AXTextMarkerRange fallback via dlsym */
        if (selected == nil || selected.length == 0) {
            typedef CFTypeID (*marker_type_fn)(void);
            marker_type_fn getMarkerRangeType = (marker_type_fn)dlsym(RTLD_DEFAULT, "AXTextMarkerRangeGetTypeID");
            CFTypeRef markerRange = NULL;
            if (getMarkerRangeType != NULL &&
                AXUIElementCopyAttributeValue(elem, CFSTR("AXSelectedTextMarkerRange"), &markerRange) == kAXErrorSuccess &&
                markerRange != NULL) {
                if (CFGetTypeID(markerRange) == getMarkerRangeType()) {
                    CFTypeRef strVal = NULL;
                    if (AXUIElementCopyParameterizedAttributeValue(elem, CFSTR("AXStringForTextMarkerRange"), markerRange, &strVal) == kAXErrorSuccess && strVal != NULL) {
                        if (CFGetTypeID(strVal) == CFStringGetTypeID()) {
                            selected = [(__bridge NSString *)strVal copy];
                        }
                        CFRelease(strVal);
                    }
                }
                CFRelease(markerRange);
            }
        }
        CFRelease(focused);

        if (selected == nil || selected.length == 0) return BLOODSNAP_MAC_ERR_NOT_FOUND;
        NSData *utf8 = [selected dataUsingEncoding:NSUTF8StringEncoding];
        return bloodsnap_mac_buf_store_bytes(utf8.bytes, (uint64_t)utf8.length, out_token, out_len);
    }
}

int32_t bloodsnap_mac_input_replace_paste_to_pid(int32_t pid, const uint8_t *utf8, uint64_t len) {
    @autoreleasepool {
        if (pid <= 0 || utf8 == NULL || len == 0u) return BLOODSNAP_MAC_ERR_INVALID_ARG;
        NSString *text = win_copy_utf8(utf8, len);
        if (text.length == 0) return BLOODSNAP_MAC_ERR_INVALID_ARG;
        if (!AXIsProcessTrusted() || NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier!=pid) return BLOODSNAP_MAC_ERR_NO_PERMISSION;
        NSPasteboard *pb = [NSPasteboard generalPasteboard];
        // Do not materialize a large image or destroy non-text pasteboard items.
        if (pb.pasteboardItems.count>1 || (pb.types.count && (pb.types.count>1 || ![pb.types containsObject:NSPasteboardTypeString]))) {
            AXUIElementRef app=AXUIElementCreateApplication(pid);
            CFTypeRef focus=NULL;
            AXUIElementSetMessagingTimeout(app,.08);
            AXUIElementCopyAttributeValue(app,kAXFocusedUIElementAttribute,&focus);
            CFRelease(app);
            if (!focus) return BLOODSNAP_MAC_ERR_FAILED;
            AXError err=AXUIElementSetAttributeValue((AXUIElementRef)focus,kAXSelectedTextAttribute,(__bridge CFStringRef)text);
            CFRelease(focus);
            return err==kAXErrorSuccess ? BLOODSNAP_MAC_OK : BLOODSNAP_MAC_ERR_FAILED;
        }
        NSInteger before=pb.changeCount;
        NSString *old=[pb stringForType:NSPasteboardTypeString];
        if ((pb.types.count && !old) || pb.changeCount!=before || NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier!=pid) return BLOODSNAP_MAC_ERR_FAILED;
        NSInteger cleared=[pb clearContents];
        if (pb.changeCount!=cleared || ![pb setString:text forType:NSPasteboardTypeString]) {
            if (old && pb.changeCount==cleared) [pb setString:old forType:NSPasteboardTypeString];
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        NSInteger change=pb.changeCount;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW,400*NSEC_PER_MSEC),dispatch_get_main_queue(),^{
            if (pb.changeCount!=change) return;
            [pb clearContents];
            if (old) [pb setString:old forType:NSPasteboardTypeString];
        });

        /* Post tagged Cmd+V (kVK_ANSI_V = 9) directly to target PID */
        CGEventSourceRef src = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
        CGEventRef down = CGEventCreateKeyboardEvent(src, (CGKeyCode)9, true);
        CGEventRef up = CGEventCreateKeyboardEvent(src, (CGKeyCode)9, false);
        if (down != NULL && up != NULL) {
            CGEventSetFlags(down, kCGEventFlagMaskCommand);
            CGEventSetFlags(up, kCGEventFlagMaskCommand);
            CGEventSetIntegerValueField(down, kCGEventSourceUserData, 0x42534E50LL);
            CGEventSetIntegerValueField(up, kCGEventSourceUserData, 0x42534E50LL);
            CGEventPostToPid((pid_t)pid, down);
            CGEventPostToPid((pid_t)pid, up);
        }
        if (down != NULL) CFRelease(down);
        if (up != NULL) CFRelease(up);
        if (src != NULL) CFRelease(src);
        return down && up ? BLOODSNAP_MAC_OK : BLOODSNAP_MAC_ERR_FAILED;
    }
}

/* ---- Collage Studio Window, Notch-Aware Shelf Panel, 4-Tab Settings, History & QuickAccess ---- */

#include "capture_library.h"

/* ---- 4-Tab Settings Window with VoiceOver NSAccessibility ---- */

#include "settings_window.h"

int32_t bloodsnap_mac_settings_window_show(const uint8_t *config_json, uint64_t config_len) {
    @autoreleasepool {
        if (NSApp == nil) return BLOODSNAP_MAC_ERR_NO_APP;
        BOOL services=workspace_services_requested;
        workspace_services_requested=NO;
        if (g_settings_ctrl.window.visible) {
            if (services) [g_settings_ctrl selectPage:4];
            win_activate_app();
            [g_settings_ctrl.window makeKeyAndOrderFront:nil];
            return BLOODSNAP_MAC_OK;
        }
        bloodsnap_mac_settings_window_close();
        NSString *json = win_copy_utf8(config_json, config_len);
        BloodSnapSettingsWindowController *ctrl = win_build_settings_controller(@"zh-Hans", json);
        g_settings_ctrl = ctrl;
        if (services) [ctrl selectPage:4];
        bloodsnap_surface(ctrl.window);
        win_activate_app();
        [ctrl.window center];
        [ctrl.window makeKeyAndOrderFront:nil];
        return BLOODSNAP_MAC_OK;
    }
}

void bloodsnap_mac_settings_window_close(void) {
    @autoreleasepool {
        BloodSnapSettingsWindowController *ctrl = g_settings_ctrl;
        g_settings_ctrl = nil;
        if (ctrl != nil) {
            [ctrl stopRecording];
            ctrl.window.delegate = nil;
            [ctrl.window orderOut:nil];
            [ctrl.window close];
            ctrl.window = nil;
        }
    }
}

/* ---- History Preview & QuickAccess Floating Card ---- */

@interface BloodSnapQuickAccessController : NSObject <NSWindowDelegate>
@property (nonatomic, strong) NSPanel *panel;
@property (nonatomic, strong) NSTimer *dismissTimer;
- (void)cancelTimer;
@end

static NSPanel *g_quick_panel = nil;
static BloodSnapQuickAccessController *g_quick_ctrl = nil;

@implementation BloodSnapQuickAccessController
- (void)cancelTimer {
    if (self.dismissTimer != nil) {
        [self.dismissTimer invalidate];
        self.dismissTimer = nil;
    }
}
- (void)windowWillClose:(NSNotification *)notification {
    (void)notification;
    [self cancelTimer];
    if (g_quick_panel == self.panel) {
        g_quick_panel = nil;
    }
    if (g_quick_ctrl == self) {
        g_quick_ctrl = nil;
    }
    self.panel.delegate = nil;
    self.panel.contentView = nil;
    self.panel = nil;
    bloodsnap_mac_reclaim_memory();
}
@end

static NSImage *win_thumbnail_from_cgimage(CGImageRef src, uint32_t max_edge) {
    if (src == NULL) return nil;
    size_t w = CGImageGetWidth(src);
    size_t h = CGImageGetHeight(src);
    if (w == 0 || h == 0) return nil;
    uint32_t limit = (max_edge == 0u) ? 480u : max_edge;
    size_t tw = w;
    size_t th = h;
    if (w > limit || h > limit) {
        if (w >= h) {
            tw = limit;
            th = (size_t)llround((double)h * (double)limit / (double)w);
        } else {
            th = limit;
            tw = (size_t)llround((double)w * (double)limit / (double)h);
        }
        if (tw < 1u) tw = 1u;
        if (th < 1u) th = 1u;
    }
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    if (cs == NULL) return nil;
    CGBitmapInfo bi = (CGBitmapInfo)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big;
    CGContextRef ctx = CGBitmapContextCreate(NULL, tw, th, 8, tw * 4u, cs, bi);
    CGColorSpaceRelease(cs);
    if (ctx == NULL) return nil;
    CGContextSetInterpolationQuality(ctx, kCGInterpolationHigh);
    CGContextDrawImage(ctx, CGRectMake(0.0, 0.0, (CGFloat)tw, (CGFloat)th), src);
    CGImageRef scaled = CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    if (scaled == NULL) return nil;
    NSImage *out = [[NSImage alloc] initWithCGImage:scaled size:NSMakeSize((CGFloat)tw, (CGFloat)th)];
    CGImageRelease(scaled);
    return out;
}

static int32_t win_quick_access_show_image(NSImage *thumb, NSString *titleStr) {
    if (NSApp == nil) return BLOODSNAP_MAC_ERR_NO_APP;
    bloodsnap_mac_quick_access_close();
    NSScreen *screen = [NSScreen mainScreen];
    NSRect vis = screen ? screen.visibleFrame : NSMakeRect(0, 0, 1440, 900);
    NSPanel *p = [[NSPanel alloc] initWithContentRect:NSMakeRect(NSMaxX(vis) - 248.0, NSMinY(vis) + 24.0, 232.0, 160.0)
                                            styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskNonactivatingPanel)
                                              backing:NSBackingStoreBuffered
                                                defer:NO];
    p.title = titleStr ?: @"BloodSnap";
    p.level = NSFloatingWindowLevel;
    p.floatingPanel = YES;
    p.releasedWhenClosed = NO;

    BloodSnapQuickAccessController *ctrl = [[BloodSnapQuickAccessController alloc] init];
    ctrl.panel = p;
    p.delegate = ctrl;

    NSImageView *iv = [[NSImageView alloc] initWithFrame:NSMakeRect(8, 8, 216, 136)];
    iv.image = thumb;
    iv.imageScaling = NSImageScaleProportionallyUpOrDown;
    iv.accessibilityLabel = @"Quick access capture thumbnail";
    [p.contentView addSubview:iv];

    __weak BloodSnapQuickAccessController *weakCtrl = ctrl;
    ctrl.dismissTimer = [NSTimer scheduledTimerWithTimeInterval:3.5 repeats:NO block:^(__unused NSTimer *timer) {
        @autoreleasepool {
            BloodSnapQuickAccessController *strongCtrl = weakCtrl;
            if (strongCtrl == nil) return;
            [strongCtrl cancelTimer];
            NSPanel *panel = strongCtrl.panel;
            if (panel != nil) {
                [panel orderOut:nil];
                [panel close];
            } else if (g_quick_ctrl == strongCtrl) {
                g_quick_ctrl = nil;
                g_quick_panel = nil;
                bloodsnap_mac_reclaim_memory();
            }
        }
    }];

    g_quick_ctrl = ctrl;
    g_quick_panel = p;
    [p orderFrontRegardless];
    return BLOODSNAP_MAC_OK;
}

int32_t bloodsnap_mac_quick_access_show_cgimage(
    void *cgimage_ptr,
    const uint8_t *title_utf8,
    uint64_t title_len
) {
    @autoreleasepool {
        if (cgimage_ptr == NULL) return BLOODSNAP_MAC_ERR_INVALID_ARG;
        NSImage *thumb = win_thumbnail_from_cgimage((CGImageRef)cgimage_ptr, 480u);
        NSString *title = win_copy_utf8(title_utf8, title_len);
        return win_quick_access_show_image(thumb, title);
    }
}

int32_t bloodsnap_mac_quick_access_show(
    const uint8_t *rgba,
    uint64_t len,
    uint32_t w,
    uint32_t h,
    const uint8_t *title_utf8,
    uint64_t title_len
) {
    @autoreleasepool {
        NSImage *thumb = win_thumbnail_from_rgba(rgba, len, w, h, 480u);
        NSString *title = win_copy_utf8(title_utf8, title_len);
        return win_quick_access_show_image(thumb, title);
    }
}

void bloodsnap_mac_quick_access_close(void) {
    @autoreleasepool {
        BloodSnapQuickAccessController *ctrl = g_quick_ctrl;
        NSPanel *p = g_quick_panel;
        g_quick_ctrl = nil;
        g_quick_panel = nil;
        if (ctrl != nil) {
            [ctrl cancelTimer];
            if (p == nil) p = ctrl.panel;
            ctrl.panel = nil;
        }
        if (p != nil) {
            p.delegate = nil;
            [p orderOut:nil];
            [p close];
            p.contentView = nil;
        }
    }
}

/* ---- Smart Clipboard Projection (`NSPasteboardItemDataProvider` Lazy Promise) ---- */

@interface BloodSnapLazyPngProvider : NSObject <NSPasteboardItemDataProvider>
@property (nonatomic, strong) NSData *pngData;
@property (nonatomic, copy) NSString *filePath;
@end

static BloodSnapLazyPngProvider *g_lazy_provider = nil;

@implementation BloodSnapLazyPngProvider
- (void)pasteboard:(NSPasteboard *)pasteboard item:(NSPasteboardItem *)item provideDataForType:(NSPasteboardType)type {
    (void)pasteboard;
    if ([type isEqualToString:NSPasteboardTypePNG] || [type isEqualToString:NSPasteboardTypeTIFF]) {
        NSData *data = self.pngData;
        if (data == nil && self.filePath.length > 0) {
            data = [NSData dataWithContentsOfFile:self.filePath options:NSDataReadingMappedIfSafe error:nil];
        }
        if (data && [type isEqualToString:NSPasteboardTypeTIFF]) {
            NSBitmapImageRep *rep = [NSBitmapImageRep imageRepWithData:data];
            data = rep.TIFFRepresentation;
        }
        if (data) [item setData:data forType:type];
    } else if ([type isEqualToString:NSPasteboardTypeFileURL] && self.filePath.length > 0) {
        NSURL *u = [NSURL fileURLWithPath:self.filePath];
        [item setString:u.absoluteString forType:NSPasteboardTypeFileURL];
    } else if ([type isEqualToString:NSPasteboardTypeString] && self.filePath.length > 0) {
        [item setString:self.filePath forType:NSPasteboardTypeString];
    }
}
- (void)pasteboardFinishedWithDataProvider:(NSPasteboard *)pasteboard {
    (void)pasteboard;
    self.pngData = nil;
    self.filePath = nil;
    if (g_lazy_provider == self) {
        g_lazy_provider = nil;
    }
    bloodsnap_mac_reclaim_memory();
}
@end

static int bloodsnap_projection(NSString *bundle) {
    if ([bundle isEqual:@"com.apple.finder"]) return 1;
    if ([@[@"com.apple.Terminal",@"com.googlecode.iterm2",@"dev.warp.Warp-Stable",@"com.mitchellh.ghostty",@"net.kovidgoyal.kitty",@"org.alacritty",@"com.github.wez.wezterm"] containsObject:bundle]) return 2;
    return 3;
}

static int32_t bloodsnap_promise_png(NSPasteboard *pb, NSData *owned, NSString *path, BOOL includeURL) {
    BloodSnapLazyPngProvider *provider=[BloodSnapLazyPngProvider new];
    provider.pngData=owned;
    provider.filePath=path;
    NSPasteboardItem *item=[NSPasteboardItem new];
    // TIFF is decoded on demand. Avoid offering a second full bitmap for long captures.
    uint32_t w = 0, h = 0;
    if (owned.length >= 24 && !memcmp(owned.bytes,"\x89PNG\r\n\x1a\n",8)) {
        memcpy(&w,(const uint8_t *)owned.bytes+16,4);
        memcpy(&h,(const uint8_t *)owned.bytes+20,4);
    }
    BOOL tiff = w && h && (uint64_t)ntohl(w)*ntohl(h) <= 12000000;
    [item setDataProvider:provider forTypes:tiff ? @[NSPasteboardTypePNG,NSPasteboardTypeTIFF] : @[NSPasteboardTypePNG]];
    if (includeURL) [item setString:[NSURL fileURLWithPath:path].absoluteString forType:NSPasteboardTypeFileURL];
    if (![pb writeObjects:@[item]]) return BLOODSNAP_MAC_ERR_FAILED;
    g_lazy_provider=provider;
    return BLOODSNAP_MAC_OK;
}

static int32_t bloodsnap_write_projection(NSPasteboard *pb, NSString *bundle,
    const uint8_t *png,
    uint64_t png_len,
    const uint8_t *file_path,
    uint64_t file_path_len,
    int32_t mode
) {
    @autoreleasepool {
        if (png == NULL || png_len == 0u || png_len > BLOODSNAP_MAC_MAX_BUF_BYTES) {
            return BLOODSNAP_MAC_ERR_INVALID_ARG;
        }
        NSData *pngData = [NSData dataWithBytesNoCopy:(void *)png length:(size_t)png_len freeWhenDone:NO];
        NSString *pathStr = win_copy_utf8(file_path, file_path_len);
        if (mode == 3) {
            mode = bloodsnap_projection(bundle);
            if (mode == 3 && !pathStr.length) {
                NSData *owned = [NSData dataWithBytes:png length:(NSUInteger)png_len];
                [pb clearContents];
                return bloodsnap_promise_png(pb,owned,nil,NO);
            }
            if (!pathStr.length) {
                NSString *dir = [NSTemporaryDirectory() stringByAppendingPathComponent:@"BloodSnap-Clipboard"];
                NSFileManager *files = NSFileManager.defaultManager;
                [files createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:@{NSFilePosixPermissions:@0700} error:nil];
                for (NSString *name in [files contentsOfDirectoryAtPath:dir error:nil]) {
                    if (![name hasPrefix:@"clip-"] || ![name hasSuffix:@".png"]) continue;
                    NSString *path = [dir stringByAppendingPathComponent:name];
                    if ([files attributesOfItemAtPath:path error:nil].fileModificationDate.timeIntervalSinceNow < -86400) [files removeItemAtPath:path error:nil];
                }
                pathStr = [dir stringByAppendingPathComponent:[NSString stringWithFormat:@"clip-%@.png", NSUUID.UUID.UUIDString]];
            }
        }
        if (mode && (!pathStr.length || ![pngData writeToFile:pathStr atomically:YES])) mode = 0;
        if (mode==0) pngData = [NSData dataWithBytes:png length:(size_t)png_len];
        [pb clearContents];

        if (mode == 2 && pathStr.length > 0) {
            g_lazy_provider = nil;
            return [pb setString:pathStr forType:NSPasteboardTypeString] ? BLOODSNAP_MAC_OK : BLOODSNAP_MAC_ERR_FAILED;
        }
        if (mode==3 || mode==1) return bloodsnap_promise_png(pb,nil,pathStr,mode==1);
        g_lazy_provider = nil;
        NSPasteboardItem *item = [[NSPasteboardItem alloc] init];
        [item setData:pngData forType:NSPasteboardTypePNG];
        return [pb writeObjects:@[item]] ? BLOODSNAP_MAC_OK : BLOODSNAP_MAC_ERR_FAILED;
    }
}

int32_t bloodsnap_mac_clipboard_write_smart(const uint8_t *png,uint64_t len,const uint8_t *path,uint64_t pathLen,int32_t mode) {
    NSString *bundle=NSWorkspace.sharedWorkspace.frontmostApplication.bundleIdentifier ?: @"";
    return bloodsnap_write_projection(NSPasteboard.generalPasteboard,bundle,png,len,path,pathLen,mode);
}

#include "longshot_process.h"

/* ---- SMAppService Login Item, CopySymbolicHotKeys Conflict Scanner, OS Build & Memory Relief ---- */

int32_t bloodsnap_mac_login_item_get(void) {
    @autoreleasepool {
        SMAppServiceStatus st = [SMAppService mainAppService].status;
        return (st == SMAppServiceStatusEnabled) ? 1 : 0;
    }
}

int32_t bloodsnap_mac_login_item_set(int32_t enabled) {
    @autoreleasepool {
        NSError *err = nil;
        BOOL ok = (enabled != 0)
            ? [[SMAppService mainAppService] registerAndReturnError:&err]
            : [[SMAppService mainAppService] unregisterAndReturnError:&err];
        return (ok && err == nil) ? BLOODSNAP_MAC_OK : BLOODSNAP_MAC_ERR_FAILED;
    }
}

int32_t bloodsnap_mac_system_hotkey_conflicts(
    uint32_t keycode,
    uint32_t modifiers,
    uint64_t *out_token,
    uint64_t *out_len
) {
    @autoreleasepool {
        if (out_token == NULL || out_len == NULL) return BLOODSNAP_MAC_ERR_INVALID_ARG;
        *out_token = 0u;
        *out_len = 0u;
        CFArrayRef list = NULL;
        if (CopySymbolicHotKeys(&list) != noErr || list == NULL) {
            return BLOODSNAP_MAC_OK;
        }
        NSArray *arr = (__bridge_transfer NSArray *)list;
        NSMutableArray<NSString *> *hits = [NSMutableArray array];
        for (id obj in arr) {
            if (![obj isKindOfClass:[NSDictionary class]]) continue;
            NSDictionary *d = (NSDictionary *)obj;
            NSNumber *en = d[(__bridge NSString *)kHISymbolicHotKeyEnabled];
            NSNumber *kc = d[(__bridge NSString *)kHISymbolicHotKeyCode];
            NSNumber *md = d[(__bridge NSString *)kHISymbolicHotKeyModifiers];
            if (en.boolValue && kc != nil && md != nil) {
                uint32_t sysKc = kc.unsignedIntValue;
                uint32_t sysMd = md.unsignedIntValue;
                if (sysKc == keycode && (sysMd & 0x1F00u) == (modifiers & 0x1F00u)) {
                    [hits addObject:[NSString stringWithFormat:@"symbolic:%u:%u", sysKc, sysMd]];
                }
            }
        }
        NSString *joined = [hits componentsJoinedByString:@"\n"];
        NSData *utf8 = [joined dataUsingEncoding:NSUTF8StringEncoding];
        return bloodsnap_mac_buf_store_bytes(utf8.bytes, (uint64_t)utf8.length, out_token, out_len);
    }
}

int32_t bloodsnap_mac_os_build_version(uint64_t *out_token, uint64_t *out_len) {
    @autoreleasepool {
        if (out_token == NULL || out_len == NULL) return BLOODSNAP_MAC_ERR_INVALID_ARG;
        char buf[128];
        size_t sz = sizeof(buf);
        if (sysctlbyname("kern.osversion", buf, &sz, NULL, 0) != 0 || sz == 0) {
            const char *fb = "unknown";
            return bloodsnap_mac_buf_store_bytes(fb, strlen(fb), out_token, out_len);
        }
        size_t n = strnlen(buf, sizeof(buf));
        return bloodsnap_mac_buf_store_bytes(buf, (uint64_t)n, out_token, out_len);
    }
}

static _Atomic bool g_reclaim_scheduled = false;

void bloodsnap_mac_reclaim_memory(void) {
    malloc_zone_pressure_relief(NULL, 0);
    bool expected = false;
    if (atomic_compare_exchange_strong(&g_reclaim_scheduled, &expected, true)) {
        dispatch_after(
            dispatch_time(DISPATCH_TIME_NOW, (int64_t)(500LL * NSEC_PER_MSEC)),
            dispatch_get_global_queue(QOS_CLASS_UTILITY, 0),
            ^{
                atomic_store(&g_reclaim_scheduled, false);
                malloc_zone_pressure_relief(NULL, 0);
            }
        );
    }
}

/* ---- Guided macOS Permission Wizard, Status Probes, Requests & Relaunch ---- */

static void perm_open_settings_pane(NSString *anchor) {
    if (anchor.length == 0) return;
    NSString *urlStr = [@"x-apple.systempreferences:com.apple.preference.security?" stringByAppendingString:anchor];
    NSURL *url = [NSURL URLWithString:urlStr];
    if (url == nil) return;
    dispatch_block_t blk = ^{
        @autoreleasepool {
            (void)[[NSWorkspace sharedWorkspace] openURL:url];
        }
    };
    if ([NSThread isMainThread]) {
        blk();
    } else {
        dispatch_async(dispatch_get_main_queue(), blk);
    }
}

int32_t bloodsnap_mac_permission_status(int32_t kind) {
    @autoreleasepool {
        if (kind == BLOODSNAP_PERM_SCREEN_RECORDING) {
            return CGPreflightScreenCaptureAccess() ? BLOODSNAP_PERM_STATUS_GRANTED : BLOODSNAP_PERM_STATUS_DENIED;
        }
        if (kind == BLOODSNAP_PERM_ACCESSIBILITY) {
            return AXIsProcessTrusted() ? BLOODSNAP_PERM_STATUS_GRANTED : BLOODSNAP_PERM_STATUS_DENIED;
        }
        if (kind == BLOODSNAP_PERM_MICROPHONE) {
            AVAuthorizationStatus st = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio];
            if (st == AVAuthorizationStatusAuthorized) return BLOODSNAP_PERM_STATUS_GRANTED;
            if (st == AVAuthorizationStatusNotDetermined) return BLOODSNAP_PERM_STATUS_NOT_DETERMINED;
            return BLOODSNAP_PERM_STATUS_DENIED;
        }
        if (kind == BLOODSNAP_PERM_ALL) {
            bool ok = CGPreflightScreenCaptureAccess() && AXIsProcessTrusted();
            return ok ? BLOODSNAP_PERM_STATUS_GRANTED : BLOODSNAP_PERM_STATUS_DENIED;
        }
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
}

@interface BloodSnapPermissionGuideController : NSObject <NSWindowDelegate>
@property (nonatomic, strong) NSWindow *window;
@property (nonatomic, strong) NSImageView *headerIcon;
@property (nonatomic, strong) NSTextField *subtitleLabel;
@property (nonatomic, strong) NSTextField *footerHint;
@property (nonatomic, strong) NSView *screenCard;
@property (nonatomic, strong) NSView *axCard;
@property (nonatomic, strong) NSView *micCard;
@property (nonatomic, strong) NSTextField *screenStatus;
@property (nonatomic, strong) NSTextField *axStatus;
@property (nonatomic, strong) NSTextField *micStatus;
@property (nonatomic, strong) NSButton *screenBtn;
@property (nonatomic, strong) NSButton *axBtn;
@property (nonatomic, strong) NSButton *micBtn;
@property (nonatomic, strong) NSButton *relaunchBtn;
@property (nonatomic, strong) NSButton *closeBtn;
@property (nonatomic, strong) NSTimer *pollTimer;
@property (nonatomic, assign) int32_t focusKind;
@property (nonatomic, assign) int32_t lastScr;
@property (nonatomic, assign) int32_t lastAx;
@property (nonatomic, assign) int32_t lastMic;
@property (nonatomic, assign) int32_t lastFocus;
@property (nonatomic, copy) NSString *langTag;
- (void)refreshStatus;
- (void)stopPolling;
@end

static BloodSnapPermissionGuideController *g_perm_ctrl = nil;

int32_t bloodsnap_mac_permission_request(int32_t kind) {
    @autoreleasepool {
        if (kind == BLOODSNAP_PERM_SCREEN_RECORDING) {
            (void)CGRequestScreenCaptureAccess();
            perm_open_settings_pane(@"Privacy_ScreenCapture");
            return BLOODSNAP_MAC_OK;
        }
        if (kind == BLOODSNAP_PERM_ACCESSIBILITY) {
            NSDictionary *opts = @{ (__bridge NSString *)kAXTrustedCheckOptionPrompt: @YES };
            (void)AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)opts);
            perm_open_settings_pane(@"Privacy_Accessibility");
            return BLOODSNAP_MAC_OK;
        }
        if (kind == BLOODSNAP_PERM_MICROPHONE) {
            AVAuthorizationStatus st = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio];
            if (st == AVAuthorizationStatusNotDetermined) {
                [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio completionHandler:^(BOOL granted) {
                    (void)granted;
                    dispatch_async(dispatch_get_main_queue(), ^{
                        @autoreleasepool {
                            if (g_perm_ctrl != nil) {
                                [g_perm_ctrl refreshStatus];
                            }
                        }
                    });
                }];
            } else if (st != AVAuthorizationStatusAuthorized) {
                perm_open_settings_pane(@"Privacy_Microphone");
            }
            return BLOODSNAP_MAC_OK;
        }
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
}

int32_t bloodsnap_mac_relaunch_app(void) {
    @autoreleasepool {
        NSString *bundlePath = [NSBundle mainBundle].bundleURL.path;
        if (bundlePath.length == 0 || ![bundlePath hasSuffix:@".app"]) {
            return BLOODSNAP_MAC_ERR_UNSUPPORTED;
        }
        if (![[NSFileManager defaultManager] fileExistsAtPath:bundlePath]) {
            return BLOODSNAP_MAC_ERR_NOT_FOUND;
        }
        NSTask *task = [[NSTask alloc] init];
        task.executableURL = [NSURL fileURLWithPath:@"/bin/sh"];
        task.arguments = @[@"-c", @"sleep 0.35 && /usr/bin/open -n \"$1\"", @"bloodsnap-relaunch", bundlePath];
        task.standardInput = [NSFileHandle fileHandleWithNullDevice];
        task.standardOutput = [NSFileHandle fileHandleWithNullDevice];
        task.standardError = [NSFileHandle fileHandleWithNullDevice];
        NSError *err = nil;
        if (![task launchAndReturnError:&err] || err != nil) {
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        return BLOODSNAP_MAC_OK;
    }
}

static void perm_style_card(NSView *card, BOOL focused, BOOL granted) {
    if (card == nil || card.layer == nil) return;
    if (focused && !granted) {
        card.layer.borderWidth = 1.5;
        card.layer.borderColor = [[NSColor controlAccentColor] colorWithAlphaComponent:0.85].CGColor;
    } else if (granted) {
        card.layer.borderWidth = 1.0;
        card.layer.borderColor = [[NSColor systemGreenColor] colorWithAlphaComponent:0.45].CGColor;
    } else {
        card.layer.borderWidth = 1.0;
        card.layer.borderColor = [NSColor separatorColor].CGColor;
    }
}

@implementation BloodSnapPermissionGuideController

- (void)stopPolling {
    if (self.pollTimer != nil) {
        [self.pollTimer invalidate];
        self.pollTimer = nil;
    }
}

- (void)applyStatusToLabel:(NSTextField *)lbl
                    button:(NSButton *)btn
                      card:(NSView *)card
                    status:(int32_t)st
                   focused:(BOOL)focused
                     isMic:(BOOL)isMic {
    BOOL isEn = [self.langTag isEqualToString:@"en"];
    BOOL isHant = [self.langTag isEqualToString:@"zh-Hant"];
    BOOL granted = (st == BLOODSNAP_PERM_STATUS_GRANTED);

    if (granted) {
        lbl.stringValue = isEn ? @"● Granted" : (isHant ? @"● 已授權" : @"● 已授权");
        lbl.textColor = [NSColor systemGreenColor];
        btn.title = isEn ? @"Enabled" : (isHant ? @"已開啟" : @"已开启");
        btn.enabled = NO;
        btn.keyEquivalent = @"";
    } else if (st == BLOODSNAP_PERM_STATUS_NOT_DETERMINED && isMic) {
        lbl.stringValue = isEn ? @"○ Not Asked" : (isHant ? @"○ 未請求" : @"○ 未请求");
        lbl.textColor = [NSColor secondaryLabelColor];
        btn.title = isEn ? @"Allow Access" : (isHant ? @"請求授權" : @"请求授权");
        btn.enabled = YES;
        btn.keyEquivalent = focused ? @"\r" : @"";
    } else {
        lbl.stringValue = isEn ? @"○ Not Granted" : (isHant ? @"○ 未授權" : @"○ 未授权");
        lbl.textColor = [NSColor systemOrangeColor];
        btn.title = isEn ? @"Open Settings" : (isHant ? @"前往設定" : @"打开设置");
        btn.enabled = YES;
        btn.keyEquivalent = focused ? @"\r" : @"";
    }
    lbl.accessibilityLabel = lbl.stringValue;
    btn.accessibilityLabel = btn.title;
    perm_style_card(card, focused, granted);
}

- (void)refreshStatus {
    int32_t scr = bloodsnap_mac_permission_status(BLOODSNAP_PERM_SCREEN_RECORDING);
    int32_t ax  = bloodsnap_mac_permission_status(BLOODSNAP_PERM_ACCESSIBILITY);
    int32_t mic = bloodsnap_mac_permission_status(BLOODSNAP_PERM_MICROPHONE);
    if (scr == self.lastScr && ax == self.lastAx && mic == self.lastMic && self.focusKind == self.lastFocus) {
        return;
    }
    self.lastScr = scr;
    self.lastAx = ax;
    self.lastMic = mic;
    self.lastFocus = self.focusKind;

    BOOL focusScr = (self.focusKind == BLOODSNAP_PERM_SCREEN_RECORDING) ||
                    (self.focusKind == BLOODSNAP_PERM_ALL && scr != BLOODSNAP_PERM_STATUS_GRANTED);
    BOOL focusAx  = (self.focusKind == BLOODSNAP_PERM_ACCESSIBILITY) ||
                    (self.focusKind == BLOODSNAP_PERM_ALL && scr == BLOODSNAP_PERM_STATUS_GRANTED && ax != BLOODSNAP_PERM_STATUS_GRANTED);
    BOOL focusMic = (self.focusKind == BLOODSNAP_PERM_MICROPHONE);

    [self applyStatusToLabel:self.screenStatus button:self.screenBtn card:self.screenCard status:scr focused:focusScr isMic:NO];
    [self applyStatusToLabel:self.axStatus     button:self.axBtn     card:self.axCard     status:ax  focused:focusAx  isMic:NO];
    [self applyStatusToLabel:self.micStatus    button:self.micBtn    card:self.micCard    status:mic focused:focusMic isMic:YES];

    BOOL isEn = [self.langTag isEqualToString:@"en"];
    BOOL isHant = [self.langTag isEqualToString:@"zh-Hant"];
    BOOL coreReady = (scr == BLOODSNAP_PERM_STATUS_GRANTED && ax == BLOODSNAP_PERM_STATUS_GRANTED);
    if (self.headerIcon != nil) {
        NSString *sym = coreReady ? @"checkmark.shield.fill" : @"lock.shield.fill";
        NSImage *img = [NSImage imageWithSystemSymbolName:sym accessibilityDescription:@"Permission status"];
        self.headerIcon.image = img;
        self.headerIcon.contentTintColor = coreReady ? [NSColor systemGreenColor] : [NSColor controlAccentColor];
    }
    if (coreReady) {
        self.footerHint.stringValue = isEn
            ? @"Core permissions are ready. You can start using BloodSnap."
            : (isHant ? @"核心權限已全部就緒，可直接開始使用 BloodSnap。" : @"核心权限已全部就绪，可直接开始使用 BloodSnap。");
        self.footerHint.textColor = [NSColor systemGreenColor];
        self.closeBtn.title = isEn ? @"Done" : (isHant ? @"開始使用" : @"开始使用");
        self.closeBtn.keyEquivalent = @"\r";
    } else if (scr == BLOODSNAP_PERM_STATUS_GRANTED) {
        self.closeBtn.title = isEn ? @"Done" : (isHant ? @"完成" : @"完成");
        self.closeBtn.keyEquivalent = @"";
    } else {
        self.closeBtn.title = isEn ? @"Later" : (isHant ? @"稍後再說" : @"稍后再说");
        self.closeBtn.keyEquivalent = @"";
    }
    self.footerHint.accessibilityLabel = self.footerHint.stringValue;
    self.closeBtn.accessibilityLabel = self.closeBtn.title;
}

- (void)onGrantScreen:(id)sender {
    (void)sender;
    (void)bloodsnap_mac_permission_request(BLOODSNAP_PERM_SCREEN_RECORDING);
    BOOL isEn = [self.langTag isEqualToString:@"en"];
    BOOL isHant = [self.langTag isEqualToString:@"zh-Hant"];
    self.footerHint.stringValue = isEn
        ? @"Opened Screen Recording settings. Toggle BloodSnap on, then click Relaunch."
        : (isHant ? @"已開啟螢幕錄製設定。勾選 BloodSnap 後請點擊下方「重啟 BloodSnap」。" : @"已打开录屏与系统录音设置。勾选 BloodSnap 后点击下方「重启 BloodSnap」。");
    self.footerHint.textColor = [NSColor controlAccentColor];
    self.footerHint.accessibilityLabel = self.footerHint.stringValue;
    [self refreshStatus];
}

- (void)onGrantAx:(id)sender {
    (void)sender;
    (void)bloodsnap_mac_permission_request(BLOODSNAP_PERM_ACCESSIBILITY);
    BOOL isEn = [self.langTag isEqualToString:@"en"];
    BOOL isHant = [self.langTag isEqualToString:@"zh-Hant"];
    self.footerHint.stringValue = isEn
        ? @"Opened Accessibility settings. Toggle BloodSnap on; status updates automatically."
        : (isHant ? @"已開啟輔助使用設定。勾選 BloodSnap 後會自動偵測生效。" : @"已打开辅助功能设置。勾选 BloodSnap 后状态会自动更新生效。");
    self.footerHint.textColor = [NSColor controlAccentColor];
    self.footerHint.accessibilityLabel = self.footerHint.stringValue;
    [self refreshStatus];
}

- (void)onGrantMic:(id)sender {
    (void)sender;
    (void)bloodsnap_mac_permission_request(BLOODSNAP_PERM_MICROPHONE);
    [self refreshStatus];
}

- (void)onRefresh:(id)sender {
    (void)sender;
    [self refreshStatus];
}

- (void)onRelaunch:(id)sender {
    (void)sender;
    bloodsnap_mac_event_push(BLOODSNAP_EVENT_PERMISSION_RELAUNCH, 0, 0, 0, 0, 0, 0);
}

- (void)onClose:(id)sender {
    (void)sender;
    [self stopPolling];
    [self.window close];
}

- (void)windowWillClose:(NSNotification *)notification {
    (void)notification;
    [self stopPolling];
    bloodsnap_mac_event_push(BLOODSNAP_EVENT_PERMISSION_CLOSED, 0, 0, 0, 0, 0, 0);
}

@end

static NSView *perm_build_card(
    CGFloat y,
    NSString *title,
    NSString *desc,
    NSString *tip,
    SEL action,
    id target,
    NSTextField **outStatus,
    NSButton **outBtn
) {
    NSView *card = [[NSView alloc] initWithFrame:NSMakeRect(20, y, 580, 86)];
    card.wantsLayer = YES;
    card.layer.cornerRadius = 10.0;
    card.layer.masksToBounds = YES;
    card.layer.backgroundColor = [NSColor controlBackgroundColor].CGColor;
    card.layer.borderWidth = 1.0;
    card.layer.borderColor = [NSColor separatorColor].CGColor;

    NSTextField *tLbl = [NSTextField labelWithString:title];
    tLbl.font = [NSFont systemFontOfSize:13.5 weight:NSFontWeightSemibold];
    tLbl.frame = NSMakeRect(16, 56, 260, 20);
    tLbl.accessibilityLabel = title;
    [card addSubview:tLbl];

    NSTextField *sLbl = [NSTextField labelWithString:@""];
    sLbl.font = [NSFont systemFontOfSize:12.0 weight:NSFontWeightMedium];
    sLbl.frame = NSMakeRect(284, 57, 130, 18);
    sLbl.accessibilityLabel = @"Permission status";
    [card addSubview:sLbl];

    NSTextField *dLbl = [NSTextField labelWithString:desc];
    dLbl.font = [NSFont systemFontOfSize:11.5 weight:NSFontWeightRegular];
    dLbl.textColor = [NSColor secondaryLabelColor];
    dLbl.frame = NSMakeRect(16, 33, 408, 18);
    dLbl.accessibilityLabel = desc;
    [card addSubview:dLbl];

    NSTextField *tipLbl = [NSTextField labelWithString:tip];
    tipLbl.font = [NSFont systemFontOfSize:11.0 weight:NSFontWeightRegular];
    tipLbl.textColor = [NSColor tertiaryLabelColor];
    tipLbl.frame = NSMakeRect(16, 12, 408, 16);
    tipLbl.accessibilityLabel = tip;
    [card addSubview:tipLbl];

    NSButton *btn = win_make_button(@"Open Settings", title, action, target, NSMakeRect(436, 28, 128, 30));
    [card addSubview:btn];

    if (outStatus != NULL) *outStatus = sLbl;
    if (outBtn != NULL) *outBtn = btn;
    return card;
}

static NSString *perm_subtitle_for_focus(int32_t focusKind, BOOL isEn, BOOL isHant) {
    if (focusKind == BLOODSNAP_PERM_SCREEN_RECORDING) {
        return isEn
            ? @"Capture and OCR need Screen Recording. Click below to open Settings."
            : (isHant ? @"截圖、錄影與辨識需要螢幕錄製權限，點擊按鈕自動開啟設定。" : @"截图、录屏与识字需要屏幕录制权限，点击按钮自动打开设置。");
    }
    if (focusKind == BLOODSNAP_PERM_ACCESSIBILITY) {
        return isEn
            ? @"Auto-scroll and text lookup need Accessibility. Click below to grant."
            : (isHant ? @"自動捲動與劃詞翻譯需要輔助使用權限，點擊按鈕自動開啟設定。" : @"自动滚动与划词翻译需要辅助功能权限，点击按钮自动打开设置。");
    }
    if (focusKind == BLOODSNAP_PERM_MICROPHONE) {
        return isEn
            ? @"Voiceover recording needs Microphone access. Click below to allow."
            : (isHant ? @"錄影收音需要麥克風權限，點擊按鈕直接發起系統授權。" : @"录屏收音需要麦克风权限，点击按钮直接发起系统授权。");
    }
    return isEn
        ? @"Grant permissions below. Each button opens the exact Settings pane."
        : (isHant ? @"請按需授權下方權限，點擊按鈕會自動開啟對應系統設定頁。" : @"请按需授权下方权限，点击按钮会自动打开对应系统设置页。");
}

static BloodSnapPermissionGuideController *win_build_permission_guide_controller(int32_t focusKind, NSString *langTag) {
    BOOL isEn = [langTag isEqualToString:@"en"];
    BOOL isHant = [langTag isEqualToString:@"zh-Hant"];

    BloodSnapPermissionGuideController *ctrl = [[BloodSnapPermissionGuideController alloc] init];
    ctrl.focusKind = focusKind;
    ctrl.lastScr = -1;
    ctrl.lastAx = -1;
    ctrl.lastMic = -1;
    ctrl.lastFocus = -1;
    ctrl.langTag = langTag ?: @"zh-Hans";

    NSString *winTitle = isEn ? @"BloodSnap Permission Guide" : (isHant ? @"BloodSnap 權限引導" : @"BloodSnap 权限引导");
    NSWindow *win = [[NSWindow alloc] initWithContentRect:NSMakeRect(220, 180, 620, 464)
                                                styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable)
                                                  backing:NSBackingStoreBuffered
                                                    defer:NO];
    win.title = winTitle;
    win.releasedWhenClosed = NO;
    win.delegate = ctrl;

    NSView *root = win.contentView;

    NSImageView *icon = [[NSImageView alloc] initWithFrame:NSMakeRect(22, 396, 38, 38)];
    icon.imageScaling = NSImageScaleProportionallyUpOrDown;
    icon.accessibilityLabel = winTitle;
    [root addSubview:icon];

    NSTextField *hdr = [NSTextField labelWithString:winTitle];
    hdr.font = [NSFont systemFontOfSize:16.0 weight:NSFontWeightSemibold];
    hdr.frame = NSMakeRect(70, 416, 520, 22);
    hdr.accessibilityLabel = winTitle;
    [root addSubview:hdr];

    NSString *subText = perm_subtitle_for_focus(focusKind, isEn, isHant);
    NSTextField *sub = [NSTextField labelWithString:subText];
    sub.font = [NSFont systemFontOfSize:12.0 weight:NSFontWeightRegular];
    sub.textColor = [NSColor secondaryLabelColor];
    sub.frame = NSMakeRect(70, 392, 520, 18);
    sub.accessibilityLabel = subText;
    [root addSubview:sub];

    NSTextField *scrSt = nil, *axSt = nil, *micSt = nil;
    NSButton *scrBtn = nil, *axBtn = nil, *micBtn = nil;

    NSView *c1 = perm_build_card(
        290,
        isEn ? @"Screen Recording (Required)" : (isHant ? @"螢幕錄製與系統音訊（必需）" : @"录屏与系统录音（必需）"),
        isEn ? @"Area capture, fullscreen, LongShot, recording, and OCR"
             : (isHant ? @"用於區域截圖、全螢幕、長截圖、錄影與截圖辨識" : @"用于区域截图、全屏截图、长截图、录屏与截图识字"),
        isEn ? @"Enable BloodSnap in Settings, then click Relaunch below"
             : (isHant ? @"點擊右側開啟設定並勾選 BloodSnap，再點下方重啟生效" : @"点击右侧打开设置并勾选 BloodSnap，再点下方重启生效"),
        @selector(onGrantScreen:), ctrl, &scrSt, &scrBtn
    );
    [root addSubview:c1];

    NSView *c2 = perm_build_card(
        194,
        isEn ? @"Accessibility (Recommended)" : (isHant ? @"輔助使用（推薦）" : @"辅助功能（推荐）"),
        isEn ? @"Auto-scroll LongShot, text selection, and in-place replace"
             : (isHant ? @"用於長截圖自動捲動、劃詞翻譯與原地替換" : @"用于长截图自动滚动、划词翻译与原地替换"),
        isEn ? @"Enable BloodSnap in Settings; takes effect automatically"
             : (isHant ? @"點擊右側開啟設定並勾選 BloodSnap，開啟後立即生效" : @"点击右侧打开设置并勾选 BloodSnap，开启后立即生效"),
        @selector(onGrantAx:), ctrl, &axSt, &axBtn
    );
    [root addSubview:c2];

    NSView *c3 = perm_build_card(
        98,
        isEn ? @"Microphone (Optional)" : (isHant ? @"麥克風（可選）" : @"麦克风（可选）"),
        isEn ? @"Optional voiceover audio during screen recording"
             : (isHant ? @"用於錄影時同步錄製麥克風人聲解說" : @"用于录屏时同步录制麦克风人声解说"),
        isEn ? @"Click Allow when macOS prompts for microphone access"
             : (isHant ? @"點擊右側彈出系統授權框，直接允許即可" : @"点击右侧弹出系统授权框，直接允许即可"),
        @selector(onGrantMic:), ctrl, &micSt, &micBtn
    );
    [root addSubview:c3];

    NSString *defaultHint = isEn
        ? @"Status refreshes automatically while this guide is open."
        : (isHant ? @"本視窗會自動偵測權限變化，無需手動尋找系統設定。" : @"本窗口会自动检测权限变化，无需手动查找系统设置。");
    NSTextField *hint = [NSTextField labelWithString:defaultHint];
    hint.font = [NSFont systemFontOfSize:11.5 weight:NSFontWeightRegular];
    hint.textColor = [NSColor secondaryLabelColor];
    hint.frame = NSMakeRect(22, 62, 576, 20);
    hint.accessibilityLabel = defaultHint;
    [root addSubview:hint];

    NSString *refreshTitle = isEn ? @"Refresh" : (isHant ? @"重新整理" : @"刷新状态");
    [root addSubview:win_make_button(refreshTitle, refreshTitle, @selector(onRefresh:), ctrl, NSMakeRect(20, 18, 112, 30))];

    NSString *relaunchTitle = isEn ? @"Relaunch BloodSnap" : (isHant ? @"重啟 BloodSnap 生效" : @"重启 BloodSnap 生效");
    NSButton *relaunchBtn = win_make_button(relaunchTitle, relaunchTitle, @selector(onRelaunch:), ctrl, NSMakeRect(326, 18, 148, 30));
    [root addSubview:relaunchBtn];

    NSString *closeTitle = isEn ? @"Later" : (isHant ? @"稍後再說" : @"稍后再说");
    NSButton *closeBtn = win_make_button(closeTitle, closeTitle, @selector(onClose:), ctrl, NSMakeRect(486, 18, 114, 30));
    [root addSubview:closeBtn];

    ctrl.window = win;
    ctrl.headerIcon = icon;
    ctrl.subtitleLabel = sub;
    ctrl.footerHint = hint;
    ctrl.screenCard = c1;
    ctrl.axCard = c2;
    ctrl.micCard = c3;
    ctrl.screenStatus = scrSt;
    ctrl.axStatus = axSt;
    ctrl.micStatus = micSt;
    ctrl.screenBtn = scrBtn;
    ctrl.axBtn = axBtn;
    ctrl.micBtn = micBtn;
    ctrl.relaunchBtn = relaunchBtn;
    ctrl.closeBtn = closeBtn;
    [ctrl refreshStatus];
    return ctrl;
}

int32_t bloodsnap_mac_permission_guide_show(
    int32_t focus_kind,
    const uint8_t *lang_tag,
    uint64_t lang_len
) {
    @autoreleasepool {
        if (NSApp == nil) return BLOODSNAP_MAC_ERR_NO_APP;
        NSString *lang = win_copy_utf8(lang_tag, lang_len);
        if (lang.length == 0) lang = @"zh-Hans";

        if (g_perm_ctrl != nil && g_perm_ctrl.window != nil) {
            g_perm_ctrl.focusKind = focus_kind;
            g_perm_ctrl.langTag = lang;
            BOOL isEn = [lang isEqualToString:@"en"];
            BOOL isHant = [lang isEqualToString:@"zh-Hant"];
            NSString *subText = perm_subtitle_for_focus(focus_kind, isEn, isHant);
            g_perm_ctrl.subtitleLabel.stringValue = subText;
            g_perm_ctrl.subtitleLabel.accessibilityLabel = subText;
            [g_perm_ctrl refreshStatus];
            win_activate_app();
            [g_perm_ctrl.window makeKeyAndOrderFront:nil];
            return BLOODSNAP_MAC_OK;
        }

        BloodSnapPermissionGuideController *ctrl = win_build_permission_guide_controller(focus_kind, lang);
        __weak BloodSnapPermissionGuideController *weakCtrl = ctrl;
        ctrl.pollTimer = [NSTimer scheduledTimerWithTimeInterval:0.8 repeats:YES block:^(__unused NSTimer *timer) {
            @autoreleasepool {
                BloodSnapPermissionGuideController *strongCtrl = weakCtrl;
                if (strongCtrl == nil) return;
                [strongCtrl refreshStatus];
            }
        }];
        g_perm_ctrl = ctrl;
        win_activate_app();
        [ctrl.window center];
        [ctrl.window makeKeyAndOrderFront:nil];
        return BLOODSNAP_MAC_OK;
    }
}

void bloodsnap_mac_permission_guide_close(void) {
    @autoreleasepool {
        BloodSnapPermissionGuideController *ctrl = g_perm_ctrl;
        g_perm_ctrl = nil;
        if (ctrl != nil) {
            [ctrl stopPolling];
            ctrl.window.delegate = nil;
            [ctrl.window orderOut:nil];
            [ctrl.window close];
            ctrl.window = nil;
        }
    }
}

/* ---- Offscreen `--debug-render` UI Auditor (Exit codes: 0=OK, 2=Truncation, 3=Leak, 4=LiveText, 6=A11y) ---- */

static void audit_collect_views(NSView *root, NSMutableArray<NSView *> *out) {
    if (root == nil) return;
    [out addObject:root];
    // AppKit may create private text fields for a button's title after layout.
    // VoiceOver exposes the labeled button as a single control.
    if ([root isKindOfClass:NSButton.class]) return;
    for (NSView *sub in root.subviews) {
        audit_collect_views(sub, out);
    }
}

static bool audit_control_truncated(NSString *title, NSFont *font, CGFloat availWidth) {
    if (title == nil || title.length == 0 || font == nil) return false;
    NSDictionary *attrs = @{ NSFontAttributeName: font };
    CFAttributedStringRef astr = CFAttributedStringCreate(kCFAllocatorDefault, (__bridge CFStringRef)title, (__bridge CFDictionaryRef)attrs);
    if (astr == NULL) return false;
    CTLineRef line = CTLineCreateWithAttributedString(astr);
    CFRelease(astr);
    if (line == NULL) return false;
    double textW = CTLineGetTypographicBounds(line, NULL, NULL, NULL);
    CFRelease(line);
    return textW > (double)availWidth + 2.0;
}

static void audit_save_window_png(NSWindow *win, NSString *path) {
    if (win == nil || path.length == 0) return;
    @autoreleasepool {
        [win layoutIfNeeded];
        NSView *target = win.contentView.superview ?: win.contentView;
        if (target == nil) return;
        [target layoutSubtreeIfNeeded];
        NSRect bounds = target.bounds;
        if (bounds.size.width < 2.0 || bounds.size.height < 2.0) return;
        NSBitmapImageRep *rep = [target bitmapImageRepForCachingDisplayInRect:bounds];
        if (rep == nil) return;
        [target cacheDisplayInRect:bounds toBitmapImageRep:rep];
        NSData *png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
        if (png.length > 0) {
            [png writeToFile:path atomically:YES];
        }
    }
}

static NSImage *audit_make_sample_image(CGFloat w, CGFloat h, BOOL isCollage) {
    NSImage *img = [[NSImage alloc] initWithSize:NSMakeSize(w, h)];
    [img lockFocus];
    if (isCollage) {
        [[NSColor colorWithCalibratedRed:0.11 green:0.15 blue:0.24 alpha:1.0] setFill];
        NSRectFill(NSMakeRect(0, 0, w, h));
        NSColor *tiles[4] = {
            [NSColor colorWithCalibratedRed:0.18 green:0.42 blue:0.78 alpha:1.0],
            [NSColor colorWithCalibratedRed:0.16 green:0.56 blue:0.54 alpha:1.0],
            [NSColor colorWithCalibratedRed:0.48 green:0.30 blue:0.72 alpha:1.0],
            [NSColor colorWithCalibratedRed:0.78 green:0.38 blue:0.24 alpha:1.0]
        };
        CGFloat pad = 16.0, gap = 12.0;
        CGFloat tw = (w - pad * 2.0 - gap) * 0.5;
        CGFloat th = (h - pad * 2.0 - gap) * 0.5;
        for (int i = 0; i < 4; i++) {
            CGFloat cx = pad + (i % 2) * (tw + gap);
            CGFloat cy = pad + (1 - i / 2) * (th + gap);
            NSBezierPath *bp = [NSBezierPath bezierPathWithRoundedRect:NSMakeRect(cx, cy, tw, th) xRadius:10.0 yRadius:10.0];
            [tiles[i] setFill];
            [bp fill];
            NSString *lbl = [NSString stringWithFormat:@"Capture #%d", i + 1];
            [lbl drawAtPoint:NSMakePoint(cx + 14.0, cy + th - 32.0)
              withAttributes:@{
                  NSFontAttributeName: [NSFont systemFontOfSize:14.0 weight:NSFontWeightSemibold],
                  NSForegroundColorAttributeName: [NSColor whiteColor]
              }];
        }
    } else {
        [[NSColor colorWithCalibratedRed:0.96 green:0.97 blue:0.99 alpha:1.0] setFill];
        NSRectFill(NSMakeRect(0, 0, w, h));
        [[NSColor colorWithCalibratedRed:0.12 green:0.16 blue:0.26 alpha:1.0] setFill];
        NSRectFill(NSMakeRect(0, h - 42.0, w, 42.0));
        [@"BloodSnap · Built with Blood" drawAtPoint:NSMakePoint(16.0, h - 30.0)
                                withAttributes:@{
                                    NSFontAttributeName: [NSFont boldSystemFontOfSize:15.0],
                                    NSForegroundColorAttributeName: [NSColor whiteColor]
                                }];
        [@"Line 1: ScreenCaptureKit + Display P3" drawAtPoint:NSMakePoint(18.0, h - 86.0)
                                             withAttributes:@{
                                                 NSFontAttributeName: [NSFont monospacedSystemFontOfSize:13.0 weight:NSFontWeightRegular],
                                                 NSForegroundColorAttributeName: [NSColor colorWithCalibratedWhite:0.14 alpha:1.0]
                                             }];
        [@"Line 2: Vision OCR 隔离进程识别" drawAtPoint:NSMakePoint(18.0, h - 122.0)
                                        withAttributes:@{
                                            NSFontAttributeName: [NSFont systemFontOfSize:13.0],
                                            NSForegroundColorAttributeName: [NSColor colorWithCalibratedWhite:0.18 alpha:1.0]
                                        }];
        [@"Line 3: 16-Band SIMD Scroll Stitcher" drawAtPoint:NSMakePoint(18.0, h - 158.0)
                                             withAttributes:@{
                                                 NSFontAttributeName: [NSFont monospacedSystemFontOfSize:13.0 weight:NSFontWeightRegular],
                                                 NSForegroundColorAttributeName: [NSColor colorWithCalibratedWhite:0.14 alpha:1.0]
                                             }];
    }
    [img unlockFocus];
    return img;
}

int32_t bloodsnap_mac_debug_render_audit(
    const uint8_t *out_dir,
    uint64_t out_dir_len,
    const uint8_t *lang_tag,
    uint64_t lang_len
) {
    @autoreleasepool {
        NSString *dir = win_copy_utf8(out_dir, out_dir_len);
        NSString *lang = win_copy_utf8(lang_tag, lang_len);
        if (lang.length == 0) lang = @"zh-Hans";
        if (dir.length == 0) return BLOODSNAP_MAC_ERR_INVALID_ARG;
        [[NSFileManager defaultManager] createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];

        // Scope the language override to this debug-render process.
        NSUserDefaults *defaults=NSUserDefaults.standardUserDefaults;
        NSDictionary *previous=[defaults volatileDomainForName:NSArgumentDomain];
        NSMutableDictionary *args=[previous mutableCopy] ?: [NSMutableDictionary new];
        args[@"BloodSnap.language"]=[lang hasPrefix:@"en"] ? @"En" : [lang isEqual:@"zh-Hant"] ? @"ZhHant" : @"ZhHans";
        [defaults setVolatileDomain:args forName:NSArgumentDomain];
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyAccessory];

        NSMutableArray<NSString *> *truncIssues = [NSMutableArray array];
        NSMutableArray<NSString *> *a11yIssues = [NSMutableArray array];
        NSMutableArray<NSString *> *leakIssues = [NSMutableArray array];
        bool liveTextOk = true;

        __weak BloodSnapSettingsWindowController *weakSettings = nil;
        __weak BloodSnapOcrWindowController *weakOcr = nil;
        __weak BloodSnapTranslateWindowController *weakTrans = nil;
        __weak BloodSnapCollageWindowController *weakCollage = nil;
        __weak BloodSnapShelfController *weakShelf = nil;
        __weak BloodSnapPermissionGuideController *weakPerm = nil;

        @autoreleasepool {
            NSImage *ocrSample = audit_make_sample_image(360.0, 220.0, NO);
            NSImage *collageSample = audit_make_sample_image(640.0, 400.0, YES);
            NSArray<NSValue *> *sampleBoxes = @[
                [NSValue valueWithRect:CGRectMake(0.04, 0.86, 0.59, 0.09)],
                [NSValue valueWithRect:CGRectMake(0.05, 0.59, 0.86, 0.10)],
                [NSValue valueWithRect:CGRectMake(0.05, 0.42, 0.72, 0.10)],
                [NSValue valueWithRect:CGRectMake(0.05, 0.27, 0.84, 0.10)]
            ];
            NSString *sampleOcrText = @"BloodSnap · Built with Blood\nLine 1: ScreenCaptureKit + Display P3\nLine 2: Vision OCR 隔离进程识别\nLine 3: 16-Band SIMD Scroll Stitcher";

            BloodSnapSettingsWindowController *sc = win_build_settings_controller(lang, @"{}");
            BloodSnapOcrWindowController *oc = win_build_ocr_controller(ocrSample, sampleBoxes, sampleOcrText, bloodsnap_ui(@"复制文字",@"複製文字",@"Copy Text"),bloodsnap_ui(@"翻译",@"翻譯",@"Translate"));
            BloodSnapTranslateWindowController *tc = win_build_translate_controller(
                @"BloodSnap is a native macOS screenshot, OCR, and recording tool rewritten in Blood.",
                @"BloodSnap 是一款使用 Blood 语言重写的原生 macOS 截图、识字与录屏工具。"
            );
            BloodSnapCollageWindowController *cc = win_build_collage_controller();
            cc.previewView.image = collageSample;
            cc.status.stringValue = @"640 × 400";
            BloodSnapShelfController *sh = win_build_shelf_controller(NO);
            BloodSnapPermissionGuideController *pg = win_build_permission_guide_controller(BLOODSNAP_PERM_SCREEN_RECORDING, lang);
            [sh reload];

            weakSettings = sc;
            weakOcr = oc;
            weakTrans = tc;
            weakCollage = cc;
            weakShelf = sh;
            weakPerm = pg;

            /* Verify aspect fit after expanding the window as well as at launch. */
            oc.liveView.image = [[NSImage alloc] initWithSize:NSMakeSize(200, 100)];
            NSRect fit = [oc.liveView aspectFitRect];
            if (fit.size.width<380 || fabs(fit.size.width-NSWidth(oc.liveView.bounds))>1 || fabs(fit.size.height*2-fit.size.width)>1) {
                liveTextOk = false;
            }
            oc.liveView.image = ocrSample;

            /* Inspect every control across all windows & all 4 Settings tabs before snapshot layout */
            NSMutableArray<NSView *> *allViews = [NSMutableArray array];
            audit_collect_views(sc.window.contentView, allViews);
            audit_collect_views(oc.window.contentView, allViews);
            audit_collect_views(tc.panel.contentView, allViews);
            audit_collect_views(cc.window.contentView, allViews);
            audit_collect_views(sh.panel.contentView, allViews);
            audit_collect_views(pg.window.contentView, allViews);

            for (NSView *v in allViews) {
                if ([v isKindOfClass:[NSButton class]]) {
                    NSButton *b = (NSButton *)v;
                    CGFloat pad = (b.bezelStyle == NSBezelStyleRounded) ? 20.0 : 22.0;
                    if (audit_control_truncated(b.title, b.font, b.frame.size.width - pad)) {
                        [truncIssues addObject:[NSString stringWithFormat:@"NSButton truncated: '%@' width=%.1f", b.title, b.frame.size.width]];
                    }
                    if (b.accessibilityLabel.length == 0) {
                        [a11yIssues addObject:[NSString stringWithFormat:@"NSButton missing a11y label: '%@'", b.title]];
                    }
                } else if ([v isKindOfClass:[NSTextField class]]) {
                    NSTextField *tf = (NSTextField *)v;
                    if (audit_control_truncated(tf.stringValue, tf.font, tf.frame.size.width - 4.0)) {
                        [truncIssues addObject:[NSString stringWithFormat:@"NSTextField truncated: '%@' width=%.1f", tf.stringValue, tf.frame.size.width]];
                    }
                    if (tf.accessibilityLabel.length == 0) {
                        [a11yIssues addObject:[NSString stringWithFormat:@"NSTextField missing a11y label: '%@'", tf.stringValue]];
                    }
                } else if ([v isKindOfClass:[NSSlider class]]) {
                    NSSlider *sl = (NSSlider *)v;
                    if (sl.accessibilityLabel.length == 0) {
                        [a11yIssues addObject:@"NSSlider missing a11y label"];
                    }
                }
            }

            /* Render offscreen window PNG snapshots for visual verification */
            NSArray<NSString *> *tabSlugs = @[@"general", @"capture", @"ocr", @"shortcuts", @"services", @"appearance"];
            for (NSInteger ti = 0; ti < (NSInteger)tabSlugs.count; ti++) {
                [sc selectPage:ti];
                NSString *fname = [NSString stringWithFormat:@"settings-%@-%@.png", tabSlugs[(NSUInteger)ti], lang];
                audit_save_window_png(sc.window, [dir stringByAppendingPathComponent:fname]);
            }
            [sc selectPage:0];

            audit_save_window_png(oc.window, [dir stringByAppendingPathComponent:[NSString stringWithFormat:@"ocr-livetext-%@.png", lang]]);
            [oc.window setContentSize:NSMakeSize(1088,864)];
            BloodSnapTextWorkspace *workspace=(BloodSnapTextWorkspace *)oc.window.contentView;
            [workspace showResult:YES compare:NO];
            [workspace display:@"BloodSnap 是一款原生截图工具。\n它支持截图识字和滚动长截图。" secondary:NO valid:YES];
            workspace.state=BloodSnapDone;
            if (NSHeight(oc.liveView.frame)<740 || NSMaxX(workspace.source.frame)<1070) liveTextOk=false;
            audit_save_window_png(oc.window,[dir stringByAppendingPathComponent:[NSString stringWithFormat:@"ocr-translation-%@.png",lang]]);
            [workspace.engine selectItemAtIndex:BloodSnapCompare];
            [workspace showResult:YES compare:YES];
            [workspace display:@"BloodSnap 支持在同一窗口识字和翻译。" secondary:YES valid:YES];
            audit_save_window_png(oc.window,[dir stringByAppendingPathComponent:[NSString stringWithFormat:@"ocr-compare-%@.png",lang]]);
            audit_save_window_png(tc.panel,  [dir stringByAppendingPathComponent:[NSString stringWithFormat:@"translate-%@.png", lang]]);
            audit_save_window_png(cc.window, [dir stringByAppendingPathComponent:[NSString stringWithFormat:@"collage-%@.png", lang]]);
            audit_save_window_png(sh.panel,  [dir stringByAppendingPathComponent:[NSString stringWithFormat:@"shelf-%@.png", lang]]);
            audit_save_window_png(pg.window, [dir stringByAppendingPathComponent:[NSString stringWithFormat:@"permission-guide-%@.png", lang]]);

            NSString *tbPath = [dir stringByAppendingPathComponent:[NSString stringWithFormat:@"overlay-toolbar-%@.png", lang]];
            NSData *tbPathUtf8 = [tbPath dataUsingEncoding:NSUTF8StringEncoding];
            NSData *langUtf8 = [lang dataUsingEncoding:NSUTF8StringEncoding];
            if (tbPathUtf8 != nil && langUtf8 != nil) {
                (void)bloodsnap_mac_overlay_debug_render_toolbar(
                    (const uint8_t *)tbPathUtf8.bytes,
                    (uint64_t)tbPathUtf8.length,
                    (const uint8_t *)langUtf8.bytes,
                    (uint64_t)langUtf8.length
                );
            }

            /* Close all controllers cleanly so ARC releases every object */
            sc.window.delegate = nil; [sc.window close]; sc.window = nil;
            oc.window.delegate = nil; [oc.window close]; oc.window = nil;
            tc.panel.delegate = nil;  [tc.panel close];  tc.panel = nil;
            cc.window.delegate = nil; [cc.window close]; cc.window = nil;
            sh.panel.delegate = nil;  [sh.panel close];  sh.panel = nil;
            [pg stopPolling]; pg.window.delegate = nil; [pg.window close]; pg.window = nil;
        }

        if (weakSettings != nil) [leakIssues addObject:@"LEAK: BloodSnapSettingsWindowController retained"];
        if (weakOcr != nil)      [leakIssues addObject:@"LEAK: BloodSnapOcrWindowController retained"];
        if (weakTrans != nil)    [leakIssues addObject:@"LEAK: BloodSnapTranslateWindowController retained"];
        if (weakCollage != nil)  [leakIssues addObject:@"LEAK: BloodSnapCollageWindowController retained"];
        if (weakShelf != nil)    [leakIssues addObject:@"LEAK: BloodSnapShelfController retained"];
        if (weakPerm != nil)     [leakIssues addObject:@"LEAK: BloodSnapPermissionGuideController retained"];

        [[truncIssues componentsJoinedByString:@"\n"]
            writeToFile:[dir stringByAppendingPathComponent:[NSString stringWithFormat:@"truncation-report-%@.txt", lang]]
             atomically:YES encoding:NSUTF8StringEncoding error:nil];
        [[leakIssues componentsJoinedByString:@"\n"]
            writeToFile:[dir stringByAppendingPathComponent:[NSString stringWithFormat:@"release-report-%@.txt", lang]]
             atomically:YES encoding:NSUTF8StringEncoding error:nil];
        [[a11yIssues componentsJoinedByString:@"\n"]
            writeToFile:[dir stringByAppendingPathComponent:[NSString stringWithFormat:@"a11y-report-%@.txt", lang]]
             atomically:YES encoding:NSUTF8StringEncoding error:nil];

        bloodsnap_mac_reclaim_memory();

        [defaults setVolatileDomain:previous ?: @{} forName:NSArgumentDomain];
        if (truncIssues.count > 0) return 2;
        if (leakIssues.count > 0)  return 3;
        if (!liveTextOk)           return 4;
        if (a11yIssues.count > 0)  return 6;
        return 0;
    }
}
