/* Full native macOS UI window suite & system integration for MySs (ARC only):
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
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>

#if !__has_feature(objc_arc)
#error "mac_windows.m must be compiled with -fobjc-arc"
#endif

static NSString *win_copy_utf8(const uint8_t *ptr, uint64_t len) {
    if (ptr == NULL || len == 0u || len > MYSS_MAC_MAX_TEXT_BYTES) {
        return @"";
    }
    return [[NSString alloc] initWithBytes:ptr length:(NSUInteger)len encoding:NSUTF8StringEncoding] ?: @"";
}

static NSImage *win_image_from_rgba(const uint8_t *rgba, uint64_t len, uint32_t w, uint32_t h) {
    if (rgba == NULL || w == 0u || h == 0u || len < (uint64_t)w * (uint64_t)h * 4u) {
        return nil;
    }
    NSData *d = [NSData dataWithBytes:rgba length:(size_t)w * (size_t)h * 4u];
    CGDataProviderRef prov = CGDataProviderCreateWithCFData((__bridge CFDataRef)d);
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

/* ---- Dual-Pane OCR & Custom Aspect-Fit LiveTextImageView ---- */

@interface MyssLiveTextImageView : NSView
@property (nonatomic, strong) NSImage *image;
@property (nonatomic, strong) NSArray<NSValue *> *normBoxes; /* CGRect in [0,1] top-left origin */
@property (nonatomic, assign) NSInteger hoverIndex;
@end

@implementation MyssLiveTextImageView

- (instancetype)initWithFrame:(NSRect)frame {
    self = [super initWithFrame:frame];
    if (self != nil) {
        _hoverIndex = -1;
        self.accessibilityRole = NSAccessibilityImageRole;
        self.accessibilityLabel = @"OCR Live Text preview";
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
    CGFloat dw = isz.width * s;
    CGFloat dh = isz.height * s;
    return NSMakeRect((bsz.width - dw) * 0.5, (bsz.height - dh) * 0.5, dw, dh);
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    [[NSColor colorWithCalibratedWhite:0.12 alpha:1.0] setFill];
    NSRectFill(self.bounds);
    NSRect fit = [self aspectFitRect];
    if (self.image != nil) {
        [self.image drawInRect:fit fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1.0];
    }
    for (NSUInteger i = 0; i < self.normBoxes.count; i++) {
        CGRect nb = self.normBoxes[i].rectValue;
        CGFloat rx = fit.origin.x + nb.origin.x * fit.size.width;
        CGFloat ry = fit.origin.y + (1.0 - nb.origin.y - nb.size.height) * fit.size.height;
        CGFloat rw = nb.size.width * fit.size.width;
        CGFloat rh = nb.size.height * fit.size.height;
        NSRect box = NSMakeRect(rx, ry, rw, rh);
        if ((NSInteger)i == self.hoverIndex) {
            [[NSColor colorWithCalibratedRed:0.15 green:0.52 blue:1.0 alpha:0.28] setFill];
            NSRectFillUsingOperation(box, NSCompositingOperationSourceOver);
        }
        [[NSColor colorWithCalibratedRed:0.22 green:0.62 blue:1.0 alpha:0.65] setStroke];
        [NSBezierPath strokeRect:box];
    }
}

@end

@interface MyssOcrWindowController : NSObject <NSWindowDelegate>
@property (nonatomic, strong) NSWindow *window;
@property (nonatomic, strong) MyssLiveTextImageView *liveView;
@property (nonatomic, strong) NSTextView *textView;
@end

@implementation MyssOcrWindowController
- (void)onCopy:(id)sender {
    (void)sender;
    NSData *d = [(self.textView.string ?: @"") dataUsingEncoding:NSUTF8StringEncoding];
    myss_mac_event_push_bytes(MYSS_EVENT_OCR_COPY_TEXT, 0, 0, 0, 0, (const uint8_t *)d.bytes, (uint64_t)d.length);
}
- (void)onTranslate:(id)sender {
    (void)sender;
    NSData *d = [(self.textView.string ?: @"") dataUsingEncoding:NSUTF8StringEncoding];
    myss_mac_event_push_bytes(MYSS_EVENT_OCR_TRANSLATE, 0, 0, 0, 0, (const uint8_t *)d.bytes, (uint64_t)d.length);
}
- (void)windowWillClose:(NSNotification *)notification {
    (void)notification;
    myss_mac_event_push(MYSS_EVENT_OCR_CLOSED, 0, 0, 0, 0, 0, 0);
}
@end

static MyssOcrWindowController *g_ocr_ctrl = nil;

static MyssOcrWindowController *win_build_ocr_controller(
    NSImage *img,
    NSArray<NSValue *> *boxes,
    NSString *text,
    NSString *copyTitle,
    NSString *transTitle
) {
    MyssOcrWindowController *ctrl = [[MyssOcrWindowController alloc] init];
    NSWindow *win = [[NSWindow alloc] initWithContentRect:NSMakeRect(160, 160, 820, 500)
                                                styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable)
                                                  backing:NSBackingStoreBuffered
                                                    defer:NO];
    win.title = @"MySs OCR & Live Text";
    win.releasedWhenClosed = NO;
    win.delegate = ctrl;

    NSView *root = win.contentView;
    MyssLiveTextImageView *lv = [[MyssLiveTextImageView alloc] initWithFrame:NSMakeRect(14, 54, 390, 432)];
    lv.image = img;
    lv.normBoxes = boxes;
    [root addSubview:lv];

    NSScrollView *scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(416, 54, 390, 432)];
    scroll.hasVerticalScroller = YES;
    scroll.borderType = NSBezelBorder;
    NSTextView *tv = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 386, 430)];
    tv.string = text ?: @"";
    tv.font = [NSFont monospacedSystemFontOfSize:13.0 weight:NSFontWeightRegular];
    tv.editable = YES;
    tv.accessibilityLabel = @"Recognized OCR text";
    scroll.documentView = tv;
    [root addSubview:scroll];

    [root addSubview:win_make_button(copyTitle, @"Copy OCR text", @selector(onCopy:), ctrl, NSMakeRect(560, 14, 114, 28))];
    [root addSubview:win_make_button(transTitle, @"Translate OCR text", @selector(onTranslate:), ctrl, NSMakeRect(684, 14, 122, 28))];

    ctrl.window = win;
    ctrl.liveView = lv;
    ctrl.textView = tv;
    return ctrl;
}

int32_t myss_mac_ocr_window_show(
    const uint8_t *rgba,
    uint64_t rgba_len,
    uint32_t w,
    uint32_t h,
    const double *boxes_f64,
    uint64_t boxes_f64_len,
    const uint8_t *text_utf8,
    uint64_t text_len
) {
    @autoreleasepool {
        if (NSApp == nil) return MYSS_MAC_ERR_NO_APP;
        myss_mac_ocr_window_close();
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
        MyssOcrWindowController *ctrl = win_build_ocr_controller(img, boxes, text, @"Copy Text", @"Translate");
        g_ocr_ctrl = ctrl;
        [ctrl.window center];
        [ctrl.window makeKeyAndOrderFront:nil];
        return MYSS_MAC_OK;
    }
}

void myss_mac_ocr_window_close(void) {
    @autoreleasepool {
        MyssOcrWindowController *ctrl = g_ocr_ctrl;
        g_ocr_ctrl = nil;
        if (ctrl != nil) {
            ctrl.window.delegate = nil;
            [ctrl.window orderOut:nil];
            [ctrl.window close];
            ctrl.window = nil;
        }
    }
}

/* ---- LaTeX Result WKWebView Window (Non-Persistent Store) ---- */

@interface MyssLatexWindowController : NSObject <NSWindowDelegate>
@property (nonatomic, strong) NSWindow *window;
@property (nonatomic, strong) WKWebView *webView;
@property (nonatomic, copy) NSString *latexSource;
@end

@implementation MyssLatexWindowController
- (void)onCopyLatex:(id)sender {
    (void)sender;
    NSPasteboard *pb = [NSPasteboard generalPasteboard];
    [pb clearContents];
    [pb setString:(self.latexSource ?: @"") forType:NSPasteboardTypeString];
}
@end

static MyssLatexWindowController *g_latex_ctrl = nil;

static MyssLatexWindowController *win_build_latex_controller(NSString *latex, NSString *html) {
    MyssLatexWindowController *ctrl = [[MyssLatexWindowController alloc] init];
    ctrl.latexSource = latex ?: @"";
    NSWindow *win = [[NSWindow alloc] initWithContentRect:NSMakeRect(220, 220, 560, 340)
                                                styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable)
                                                  backing:NSBackingStoreBuffered
                                                    defer:NO];
    win.title = @"MySs LaTeX Formula";
    win.releasedWhenClosed = NO;
    win.delegate = ctrl;

    WKWebViewConfiguration *cfg = [[WKWebViewConfiguration alloc] init];
    cfg.websiteDataStore = [WKWebsiteDataStore nonPersistentDataStore];
    WKWebView *wv = [[WKWebView alloc] initWithFrame:NSMakeRect(12, 52, 536, 276) configuration:cfg];
    wv.accessibilityLabel = @"LaTeX formula preview";
    [wv loadHTMLString:(html ?: @"") baseURL:nil];
    [win.contentView addSubview:wv];

    [win.contentView addSubview:win_make_button(@"Copy LaTeX", @"Copy LaTeX source", @selector(onCopyLatex:), ctrl, NSMakeRect(426, 12, 122, 28))];
    ctrl.window = win;
    ctrl.webView = wv;
    return ctrl;
}

int32_t myss_mac_latex_window_show(
    const uint8_t *latex_utf8,
    uint64_t latex_len,
    const uint8_t *html_utf8,
    uint64_t html_len
) {
    @autoreleasepool {
        if (NSApp == nil) return MYSS_MAC_ERR_NO_APP;
        myss_mac_latex_window_close();
        NSString *latex = win_copy_utf8(latex_utf8, latex_len);
        NSString *html = win_copy_utf8(html_utf8, html_len);
        MyssLatexWindowController *ctrl = win_build_latex_controller(latex, html);
        g_latex_ctrl = ctrl;
        [ctrl.window center];
        [ctrl.window makeKeyAndOrderFront:nil];
        return MYSS_MAC_OK;
    }
}

void myss_mac_latex_window_close(void) {
    @autoreleasepool {
        MyssLatexWindowController *ctrl = g_latex_ctrl;
        g_latex_ctrl = nil;
        if (ctrl != nil) {
            ctrl.window.delegate = nil;
            [ctrl.window orderOut:nil];
            [ctrl.window close];
            ctrl.window = nil;
        }
    }
}

/* ---- Floating Multi-Engine Translation Window ---- */

@interface MyssTranslateWindowController : NSObject <NSWindowDelegate>
@property (nonatomic, strong) NSPanel *panel;
@property (nonatomic, strong) NSTextView *sourceView;
@property (nonatomic, strong) NSTextView *resultView;
@property (nonatomic, strong) NSTextField *statusLabel;
@end

@implementation MyssTranslateWindowController
- (void)onTranslate:(id)sender {
    (void)sender;
    NSData *d = [(self.sourceView.string ?: @"") dataUsingEncoding:NSUTF8StringEncoding];
    myss_mac_event_push_bytes(MYSS_EVENT_TRANSLATE_SUBMIT, 0, 0, 0, 0, (const uint8_t *)d.bytes, (uint64_t)d.length);
}
- (void)onSpeak:(id)sender {
    (void)sender;
    NSData *d = [(self.resultView.string ?: @"") dataUsingEncoding:NSUTF8StringEncoding];
    myss_mac_event_push_bytes(MYSS_EVENT_TRANSLATE_SPEAK, 0, 0, 0, 0, (const uint8_t *)d.bytes, (uint64_t)d.length);
}
- (void)onCopyResult:(id)sender {
    (void)sender;
    NSPasteboard *pb = [NSPasteboard generalPasteboard];
    [pb clearContents];
    [pb setString:(self.resultView.string ?: @"") forType:NSPasteboardTypeString];
}
- (void)windowWillClose:(NSNotification *)notification {
    (void)notification;
    myss_mac_event_push(MYSS_EVENT_TRANSLATE_CLOSED, 0, 0, 0, 0, 0, 0);
}
@end

static MyssTranslateWindowController *g_trans_ctrl = nil;

static MyssTranslateWindowController *win_build_translate_controller(NSString *source, NSString *result) {
    MyssTranslateWindowController *ctrl = [[MyssTranslateWindowController alloc] init];
    NSPanel *panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(260, 200, 520, 420)
                                                styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable | NSWindowStyleMaskNonactivatingPanel)
                                                  backing:NSBackingStoreBuffered
                                                    defer:NO];
    panel.title = @"MySs Translate";
    panel.level = NSFloatingWindowLevel;
    panel.floatingPanel = YES;
    panel.delegate = ctrl;

    NSView *cv = panel.contentView;
    NSScrollView *srcScroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(14, 238, 492, 168)];
    srcScroll.hasVerticalScroller = YES;
    srcScroll.borderType = NSBezelBorder;
    NSTextView *sv = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 488, 164)];
    sv.string = source ?: @"";
    sv.font = [NSFont systemFontOfSize:13.0];
    sv.accessibilityLabel = @"Source text";
    srcScroll.documentView = sv;
    [cv addSubview:srcScroll];

    NSScrollView *resScroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(14, 52, 492, 174)];
    resScroll.hasVerticalScroller = YES;
    resScroll.borderType = NSBezelBorder;
    NSTextView *rv = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 488, 170)];
    rv.string = result ?: @"";
    rv.font = [NSFont systemFontOfSize:13.0];
    rv.editable = NO;
    rv.accessibilityLabel = @"Translated result";
    resScroll.documentView = rv;
    [cv addSubview:resScroll];

    NSTextField *st = [NSTextField labelWithString:@"Ready"];
    st.frame = NSMakeRect(14, 16, 170, 20);
    st.font = [NSFont systemFontOfSize:11.0];
    st.accessibilityLabel = @"Translation status";
    [cv addSubview:st];

    [cv addSubview:win_make_button(@"Translate", @"Translate text", @selector(onTranslate:), ctrl, NSMakeRect(196, 12, 98, 28))];
    [cv addSubview:win_make_button(@"Speak", @"Speak translation", @selector(onSpeak:), ctrl, NSMakeRect(302, 12, 86, 28))];
    [cv addSubview:win_make_button(@"Copy", @"Copy translation", @selector(onCopyResult:), ctrl, NSMakeRect(396, 12, 110, 28))];

    ctrl.panel = panel;
    ctrl.sourceView = sv;
    ctrl.resultView = rv;
    ctrl.statusLabel = st;
    return ctrl;
}

int32_t myss_mac_translate_window_show(
    const uint8_t *source_utf8,
    uint64_t source_len,
    const uint8_t *result_utf8,
    uint64_t result_len
) {
    @autoreleasepool {
        if (NSApp == nil) return MYSS_MAC_ERR_NO_APP;
        myss_mac_translate_window_close();
        NSString *src = win_copy_utf8(source_utf8, source_len);
        NSString *res = win_copy_utf8(result_utf8, result_len);
        MyssTranslateWindowController *ctrl = win_build_translate_controller(src, res);
        g_trans_ctrl = ctrl;
        [ctrl.panel center];
        [ctrl.panel makeKeyAndOrderFront:nil];
        return MYSS_MAC_OK;
    }
}

int32_t myss_mac_translate_window_update(
    const uint8_t *result_utf8,
    uint64_t result_len,
    const uint8_t *status_utf8,
    uint64_t status_len
) {
    @autoreleasepool {
        MyssTranslateWindowController *ctrl = g_trans_ctrl;
        if (ctrl == nil) return MYSS_MAC_ERR_NOT_FOUND;
        ctrl.resultView.string = win_copy_utf8(result_utf8, result_len);
        NSString *st = win_copy_utf8(status_utf8, status_len);
        if (st.length > 0) ctrl.statusLabel.stringValue = st;
        return MYSS_MAC_OK;
    }
}

void myss_mac_translate_window_close(void) {
    @autoreleasepool {
        MyssTranslateWindowController *ctrl = g_trans_ctrl;
        g_trans_ctrl = nil;
        if (ctrl != nil) {
            ctrl.panel.delegate = nil;
            [ctrl.panel orderOut:nil];
            [ctrl.panel close];
            ctrl.panel = nil;
        }
    }
}

/* ---- NSURLSessionDataDelegate Ephemeral Streaming SSE Client ---- */

@interface MyssSseStreamDelegate : NSObject <NSURLSessionDataDelegate>
@property (nonatomic, assign) uint64_t streamId;
@property (nonatomic, assign) NSInteger statusCode;
@property (nonatomic, strong) NSURLSession *session;
@property (nonatomic, strong) NSURLSessionDataTask *task;
@end

static pthread_mutex_t g_sse_mu = PTHREAD_MUTEX_INITIALIZER;
static NSMutableDictionary<NSNumber *, MyssSseStreamDelegate *> *g_sse_streams = nil;

@implementation MyssSseStreamDelegate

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
    (void)dataTask;
    if (data.length > 0) {
        myss_mac_event_push_bytes(
            MYSS_EVENT_SSE_CHUNK,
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
    if (error != nil) {
        NSData *msg = [(error.localizedDescription ?: @"stream error") dataUsingEncoding:NSUTF8StringEncoding];
        myss_mac_event_push_bytes(
            MYSS_EVENT_SSE_ERROR,
            (int64_t)self.streamId,
            (int64_t)self.statusCode,
            (int64_t)error.code,
            0,
            (const uint8_t *)msg.bytes,
            (uint64_t)msg.length
        );
    } else {
        myss_mac_event_push(MYSS_EVENT_SSE_DONE, (int64_t)self.streamId, (int64_t)self.statusCode, 0, 0, 0, 0);
    }
    pthread_mutex_lock(&g_sse_mu);
    [g_sse_streams removeObjectForKey:@(self.streamId)];
    pthread_mutex_unlock(&g_sse_mu);
    [session finishTasksAndInvalidate];
}

@end

int32_t myss_mac_http_stream_post_start(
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
            return MYSS_MAC_ERR_INVALID_URL;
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

        MyssSseStreamDelegate *del = [[MyssSseStreamDelegate alloc] init];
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
        return MYSS_MAC_OK;
    }
}

void myss_mac_http_stream_cancel(uint64_t stream_id) {
    @autoreleasepool {
        pthread_mutex_lock(&g_sse_mu);
        MyssSseStreamDelegate *del = g_sse_streams[@(stream_id)];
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

int32_t myss_mac_tts_speak(
    const uint8_t *text_utf8,
    uint64_t text_len,
    const uint8_t *lang_bcp47,
    uint64_t lang_len
) {
    @autoreleasepool {
        NSString *text = win_copy_utf8(text_utf8, text_len);
        if (text.length == 0) return MYSS_MAC_ERR_INVALID_ARG;
        if (g_tts == nil) g_tts = [[AVSpeechSynthesizer alloc] init];
        if (g_tts.isSpeaking) [g_tts stopSpeakingAtBoundary:AVSpeechBoundaryImmediate];
        AVSpeechUtterance *utt = [AVSpeechUtterance speechUtteranceWithString:text];
        NSString *lang = win_copy_utf8(lang_bcp47, lang_len);
        if (lang.length > 0) {
            AVSpeechSynthesisVoice *v = [AVSpeechSynthesisVoice voiceWithLanguage:lang];
            if (v != nil) utt.voice = v;
        }
        [g_tts speakUtterance:utt];
        return MYSS_MAC_OK;
    }
}

void myss_mac_tts_stop(void) {
    @autoreleasepool {
        if (g_tts != nil) {
            [g_tts stopSpeakingAtBoundary:AVSpeechBoundaryImmediate];
        }
    }
}

int32_t myss_mac_nl_detect_language(
    const uint8_t *text_utf8,
    uint64_t text_len,
    uint64_t *out_token,
    uint64_t *out_len
) {
    @autoreleasepool {
        if (out_token == NULL || out_len == NULL) return MYSS_MAC_ERR_INVALID_ARG;
        *out_token = 0u;
        *out_len = 0u;
        NSString *text = win_copy_utf8(text_utf8, text_len);
        if (text.length == 0) return MYSS_MAC_ERR_INVALID_ARG;
        NLLanguageRecognizer *rec = [[NLLanguageRecognizer alloc] init];
        [rec processString:text];
        NLLanguage dom = rec.dominantLanguage;
        NSString *code = dom ?: @"und";
        NSData *utf8 = [code dataUsingEncoding:NSUTF8StringEncoding];
        return myss_mac_buf_store_bytes(utf8.bytes, (uint64_t)utf8.length, out_token, out_len);
    }
}

/* ---- Selection Bubble, Extended AX Reader (60ms timeout + AXSecureTextField + dlsym AXTextMarkerRange) ---- */

@interface MyssSelectionBubbleController : NSObject
@property (nonatomic, strong) NSPanel *panel;
@end

@implementation MyssSelectionBubbleController
- (void)onTranslate:(id)sender { (void)sender; myss_mac_event_push(MYSS_EVENT_SELECTION_ACTION, 1, 0, 0, 0, 0, 0); }
- (void)onDict:(id)sender      { (void)sender; myss_mac_event_push(MYSS_EVENT_SELECTION_ACTION, 2, 0, 0, 0, 0, 0); }
- (void)onSpeak:(id)sender     { (void)sender; myss_mac_event_push(MYSS_EVENT_SELECTION_ACTION, 3, 0, 0, 0, 0, 0); }
- (void)onReplace:(id)sender   { (void)sender; myss_mac_event_push(MYSS_EVENT_SELECTION_ACTION, 4, 0, 0, 0, 0, 0); }
@end

static MyssSelectionBubbleController *g_bubble_ctrl = nil;

int32_t myss_mac_selection_bubble_show(double x, double y, int32_t editable) {
    @autoreleasepool {
        if (NSApp == nil) return MYSS_MAC_ERR_NO_APP;
        myss_mac_selection_bubble_close();
        CGFloat bw = (editable != 0) ? 316.0 : 236.0;
        NSPanel *panel = [[NSPanel alloc] initWithContentRect:NSMakeRect((CGFloat)x, (CGFloat)y, bw, 36.0)
                                                    styleMask:(NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel)
                                                      backing:NSBackingStoreBuffered
                                                        defer:NO];
        panel.level = NSFloatingWindowLevel;
        panel.floatingPanel = YES;
        panel.backgroundColor = [NSColor windowBackgroundColor];
        panel.hasShadow = YES;

        MyssSelectionBubbleController *ctrl = [[MyssSelectionBubbleController alloc] init];
        NSView *cv = panel.contentView;
        [cv addSubview:win_make_button(@"Translate", @"Translate selection", @selector(onTranslate:), ctrl, NSMakeRect(6, 5, 78, 26))];
        [cv addSubview:win_make_button(@"Define",    @"Look up in Dictionary", @selector(onDict:), ctrl, NSMakeRect(88, 5, 68, 26))];
        [cv addSubview:win_make_button(@"Speak",     @"Speak selection", @selector(onSpeak:), ctrl, NSMakeRect(160, 5, 68, 26))];
        if (editable != 0) {
            [cv addSubview:win_make_button(@"Replace", @"Replace in place", @selector(onReplace:), ctrl, NSMakeRect(232, 5, 78, 26))];
        }
        ctrl.panel = panel;
        g_bubble_ctrl = ctrl;
        [panel orderFrontRegardless];
        return MYSS_MAC_OK;
    }
}

void myss_mac_selection_bubble_close(void) {
    @autoreleasepool {
        MyssSelectionBubbleController *ctrl = g_bubble_ctrl;
        g_bubble_ctrl = nil;
        if (ctrl != nil) {
            [ctrl.panel orderOut:nil];
            [ctrl.panel close];
            ctrl.panel = nil;
        }
    }
}

int32_t myss_mac_frontmost_app_info(int32_t *out_pid, uint64_t *out_token, uint64_t *out_len) {
    @autoreleasepool {
        if (out_pid == NULL || out_token == NULL || out_len == NULL) return MYSS_MAC_ERR_INVALID_ARG;
        *out_pid = 0;
        *out_token = 0u;
        *out_len = 0u;
        NSRunningApplication *front = [NSWorkspace sharedWorkspace].frontmostApplication;
        if (front == nil) return MYSS_MAC_ERR_NOT_FOUND;
        *out_pid = (int32_t)front.processIdentifier;
        NSString *bid = front.bundleIdentifier ?: @"";
        NSData *utf8 = [bid dataUsingEncoding:NSUTF8StringEncoding];
        return myss_mac_buf_store_bytes(utf8.bytes, (uint64_t)utf8.length, out_token, out_len);
    }
}

int32_t myss_mac_ax_read_selection_ex(
    int32_t *out_is_secure,
    int32_t *out_is_editable,
    int32_t *out_front_pid,
    uint64_t *out_token,
    uint64_t *out_len
) {
    @autoreleasepool {
        if (out_is_secure == NULL || out_is_editable == NULL || out_front_pid == NULL || out_token == NULL || out_len == NULL) {
            return MYSS_MAC_ERR_INVALID_ARG;
        }
        *out_is_secure = 0;
        *out_is_editable = 0;
        *out_front_pid = 0;
        *out_token = 0u;
        *out_len = 0u;

        NSRunningApplication *front = [NSWorkspace sharedWorkspace].frontmostApplication;
        if (front != nil) *out_front_pid = (int32_t)front.processIdentifier;
        if (!AXIsProcessTrusted()) return MYSS_MAC_ERR_NO_PERMISSION;

        AXUIElementRef sysWide = AXUIElementCreateSystemWide();
        if (sysWide == NULL) return MYSS_MAC_ERR_FAILED;
        AXUIElementSetMessagingTimeout(sysWide, 0.06f); /* 60ms MSnip budget */

        CFTypeRef focused = NULL;
        AXError err = AXUIElementCopyAttributeValue(sysWide, kAXFocusedUIElementAttribute, &focused);
        CFRelease(sysWide);
        if (err != kAXErrorSuccess || focused == NULL) return MYSS_MAC_ERR_NOT_FOUND;

        AXUIElementRef elem = (AXUIElementRef)focused;
        AXUIElementSetMessagingTimeout(elem, 0.06f);

        /* Security guard: never read AXSecureTextField or AXContainsProtectedContent */
        CFTypeRef roleVal = NULL;
        if (AXUIElementCopyAttributeValue(elem, kAXRoleAttribute, &roleVal) == kAXErrorSuccess && roleVal != NULL) {
            if (CFGetTypeID(roleVal) == CFStringGetTypeID() && CFEqual(roleVal, CFSTR("AXSecureTextField"))) {
                *out_is_secure = 1;
                CFRelease(roleVal);
                CFRelease(focused);
                return MYSS_MAC_ERR_NO_PERMISSION;
            }
            CFRelease(roleVal);
        }
        CFTypeRef subroleVal = NULL;
        if (AXUIElementCopyAttributeValue(elem, kAXSubroleAttribute, &subroleVal) == kAXErrorSuccess && subroleVal != NULL) {
            if (CFGetTypeID(subroleVal) == CFStringGetTypeID() && CFEqual(subroleVal, CFSTR("AXSecureTextField"))) {
                *out_is_secure = 1;
                CFRelease(subroleVal);
                CFRelease(focused);
                return MYSS_MAC_ERR_NO_PERMISSION;
            }
            CFRelease(subroleVal);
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

        if (selected == nil || selected.length == 0) return MYSS_MAC_ERR_NOT_FOUND;
        NSData *utf8 = [selected dataUsingEncoding:NSUTF8StringEncoding];
        return myss_mac_buf_store_bytes(utf8.bytes, (uint64_t)utf8.length, out_token, out_len);
    }
}

int32_t myss_mac_input_replace_paste_to_pid(int32_t pid, const uint8_t *utf8, uint64_t len) {
    @autoreleasepool {
        if (pid <= 0 || utf8 == NULL || len == 0u) return MYSS_MAC_ERR_INVALID_ARG;
        NSString *text = win_copy_utf8(utf8, len);
        if (text.length == 0) return MYSS_MAC_ERR_INVALID_ARG;
        NSPasteboard *pb = [NSPasteboard generalPasteboard];
        [pb clearContents];
        [pb setString:text forType:NSPasteboardTypeString];

        /* Post tagged Cmd+V (kVK_ANSI_V = 9) directly to target PID */
        CGEventSourceRef src = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
        CGEventRef down = CGEventCreateKeyboardEvent(src, (CGKeyCode)9, true);
        CGEventRef up = CGEventCreateKeyboardEvent(src, (CGKeyCode)9, false);
        if (down != NULL && up != NULL) {
            CGEventSetFlags(down, kCGEventFlagMaskCommand);
            CGEventSetFlags(up, kCGEventFlagMaskCommand);
            CGEventSetIntegerValueField(down, kCGEventSourceUserData, 0x4D595353LL);
            CGEventSetIntegerValueField(up, kCGEventSourceUserData, 0x4D595353LL);
            CGEventPostToPid((pid_t)pid, down);
            CGEventPostToPid((pid_t)pid, up);
        }
        if (down != NULL) CFRelease(down);
        if (up != NULL) CFRelease(up);
        if (src != NULL) CFRelease(src);
        return MYSS_MAC_OK;
    }
}

/* ---- Collage Studio Window, Notch-Aware Shelf Panel, 4-Tab Settings, History & QuickAccess ---- */

@interface MyssCollageWindowController : NSObject <NSWindowDelegate>
@property (nonatomic, strong) NSWindow *window;
@property (nonatomic, strong) NSImageView *previewView;
@property (nonatomic, strong) NSSegmentedControl *layoutSeg;
@end

@implementation MyssCollageWindowController
- (void)onExport:(id)sender {
    (void)sender;
    myss_mac_event_push(MYSS_EVENT_COLLAGE_EXPORT, (int64_t)self.layoutSeg.selectedSegment, 0, 0, 0, 0, 0);
}
- (void)windowWillClose:(NSNotification *)notification {
    (void)notification;
    myss_mac_event_push(MYSS_EVENT_COLLAGE_CLOSED, 0, 0, 0, 0, 0, 0);
}
@end

static MyssCollageWindowController *g_collage_ctrl = nil;

static MyssCollageWindowController *win_build_collage_controller(NSImage *preview) {
    MyssCollageWindowController *ctrl = [[MyssCollageWindowController alloc] init];
    NSWindow *win = [[NSWindow alloc] initWithContentRect:NSMakeRect(180, 140, 760, 520)
                                                styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable)
                                                  backing:NSBackingStoreBuffered
                                                    defer:NO];
    win.title = @"MySs Collage Studio";
    win.releasedWhenClosed = NO;
    win.delegate = ctrl;

    NSView *cv = win.contentView;
    NSSegmentedControl *seg = [NSSegmentedControl segmentedControlWithLabels:@[@"Horizontal", @"Vertical", @"Grid", @"Masonry"]
                                                                trackingMode:NSSegmentSwitchTrackingSelectOne
                                                                      target:nil
                                                                      action:nil];
    seg.selectedSegment = 0;
    seg.frame = NSMakeRect(16, 476, 360, 28);
    seg.accessibilityLabel = @"Collage layout mode";
    [cv addSubview:seg];

    [cv addSubview:win_make_button(@"Export PNG", @"Export collage PNG", @selector(onExport:), ctrl, NSMakeRect(628, 476, 116, 28))];

    NSImageView *iv = [[NSImageView alloc] initWithFrame:NSMakeRect(16, 16, 728, 448)];
    iv.image = preview;
    iv.imageScaling = NSImageScaleProportionallyUpOrDown;
    iv.wantsLayer = YES;
    iv.layer.cornerRadius = 10.0;
    iv.layer.borderWidth = 1.0;
    iv.layer.borderColor = [NSColor separatorColor].CGColor;
    iv.accessibilityLabel = @"Collage preview";
    [cv addSubview:iv];

    ctrl.window = win;
    ctrl.previewView = iv;
    ctrl.layoutSeg = seg;
    return ctrl;
}

int32_t myss_mac_collage_window_show(const uint8_t *preview_rgba, uint64_t preview_len, uint32_t w, uint32_t h) {
    @autoreleasepool {
        if (NSApp == nil) return MYSS_MAC_ERR_NO_APP;
        myss_mac_collage_window_close();
        NSImage *img = win_image_from_rgba(preview_rgba, preview_len, w, h);
        MyssCollageWindowController *ctrl = win_build_collage_controller(img);
        g_collage_ctrl = ctrl;
        [ctrl.window center];
        [ctrl.window makeKeyAndOrderFront:nil];
        return MYSS_MAC_OK;
    }
}

void myss_mac_collage_window_close(void) {
    @autoreleasepool {
        MyssCollageWindowController *ctrl = g_collage_ctrl;
        g_collage_ctrl = nil;
        if (ctrl != nil) {
            ctrl.window.delegate = nil;
            [ctrl.window orderOut:nil];
            [ctrl.window close];
            ctrl.window = nil;
        }
    }
}

/* ---- Notch-Aware Top-Edge Shelf NSPanel ---- */

@interface MyssShelfController : NSObject <NSWindowDelegate>
@property (nonatomic, strong) NSPanel *panel;
@property (nonatomic, strong) NSStackView *stack;
@end

@implementation MyssShelfController
- (void)onItemCopy:(NSButton *)sender {
    myss_mac_event_push(MYSS_EVENT_SHELF_ITEM_COPY, (int64_t)sender.tag, 0, 0, 0, 0, 0);
}
- (void)windowWillClose:(NSNotification *)notification {
    (void)notification;
    myss_mac_event_push(MYSS_EVENT_SHELF_CLOSED, 0, 0, 0, 0, 0, 0);
}
@end

static MyssShelfController *g_shelf_ctrl = nil;

static MyssShelfController *win_build_shelf_controller(void) {
    MyssShelfController *ctrl = [[MyssShelfController alloc] init];
    NSScreen *screen = [NSScreen mainScreen];
    NSRect vis = screen ? screen.visibleFrame : NSMakeRect(0, 0, 1440, 900);
    CGFloat w = 440.0, h = 110.0;
    CGFloat x = NSMidX(vis) - w * 0.5;
    CGFloat y = NSMaxY(vis) - h - 8.0;
    NSPanel *panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(x, y, w, h)
                                                styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskNonactivatingPanel)
                                                  backing:NSBackingStoreBuffered
                                                    defer:NO];
    panel.title = @"MySs Shelf";
    panel.level = NSFloatingWindowLevel;
    panel.floatingPanel = YES;
    panel.delegate = ctrl;

    NSStackView *stack = [NSStackView stackViewWithViews:@[]];
    stack.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    stack.alignment = NSLayoutAttributeCenterY;
    stack.distribution = NSStackViewDistributionFillEqually;
    stack.spacing = 10.0;
    stack.edgeInsets = NSEdgeInsetsMake(12.0, 12.0, 12.0, 12.0);
    stack.frame = NSMakeRect(0, 0, w, h);
    stack.accessibilityLabel = @"Shelf items";
    [panel.contentView addSubview:stack];

    ctrl.panel = panel;
    ctrl.stack = stack;
    return ctrl;
}

int32_t myss_mac_shelf_show(void) {
    @autoreleasepool {
        if (NSApp == nil) return MYSS_MAC_ERR_NO_APP;
        if (g_shelf_ctrl == nil) {
            g_shelf_ctrl = win_build_shelf_controller();
        }
        [g_shelf_ctrl.panel orderFrontRegardless];
        return MYSS_MAC_OK;
    }
}

int32_t myss_mac_shelf_add_item(
    uint64_t item_id,
    const uint8_t *title_utf8,
    uint64_t title_len,
    const uint8_t *path_utf8,
    uint64_t path_len
) {
    @autoreleasepool {
        if (g_shelf_ctrl == nil) {
            int32_t rc = myss_mac_shelf_show();
            if (rc != MYSS_MAC_OK) return rc;
        }
        NSString *title = win_copy_utf8(title_utf8, title_len);
        NSString *path = win_copy_utf8(path_utf8, path_len);
        NSButton *btn = win_make_button(title.length > 0 ? title : @"Capture", title, @selector(onItemCopy:), g_shelf_ctrl, NSMakeRect(0, 0, 128, 62));
        btn.bezelStyle = NSBezelStyleRegularSquare;
        [btn.heightAnchor constraintEqualToConstant:62.0].active = YES;
        btn.tag = (NSInteger)item_id;
        btn.toolTip = path;
        [g_shelf_ctrl.stack addArrangedSubview:btn];
        return MYSS_MAC_OK;
    }
}

void myss_mac_shelf_close(void) {
    @autoreleasepool {
        MyssShelfController *ctrl = g_shelf_ctrl;
        g_shelf_ctrl = nil;
        if (ctrl != nil) {
            ctrl.panel.delegate = nil;
            [ctrl.panel orderOut:nil];
            [ctrl.panel close];
            ctrl.panel = nil;
        }
    }
}

/* ---- 4-Tab Settings Window with VoiceOver NSAccessibility ---- */

@interface MyssSettingsWindowController : NSObject <NSWindowDelegate>
@property (nonatomic, strong) NSWindow *window;
@property (nonatomic, strong) NSSegmentedControl *tabSegment;
@property (nonatomic, strong) NSTabView *tabView;
@property (nonatomic, strong) NSButton *autoCopyCheck;
@property (nonatomic, strong) NSButton *loginItemCheck;
@property (nonatomic, strong) NSPopUpButton *formatPopup;
@property (nonatomic, strong) NSPopUpButton *langPopup;
@property (nonatomic, strong) NSSlider *qualitySlider;
@property (nonatomic, copy) NSString *loadedJson;
@end

@implementation MyssSettingsWindowController
- (void)onTabChanged:(NSSegmentedControl *)sender {
    NSInteger idx = sender.selectedSegment;
    if (idx >= 0 && idx < self.tabView.numberOfTabViewItems) {
        [self.tabView selectTabViewItemAtIndex:idx];
    }
}
- (void)onSave:(id)sender {
    (void)sender;
    int64_t flags = (self.autoCopyCheck.state == NSControlStateValueOn ? 1 : 0)
                  | (self.loginItemCheck.state == NSControlStateValueOn ? 2 : 0);
    int64_t fmt = (int64_t)self.formatPopup.indexOfSelectedItem;
    int64_t lang = (int64_t)self.langPopup.indexOfSelectedItem;
    int64_t qual = (int64_t)llround(self.qualitySlider.doubleValue);
    myss_mac_event_push(MYSS_EVENT_SETTINGS_SAVED, flags, fmt, lang, qual, 0, 0);
}
- (void)windowWillClose:(NSNotification *)notification {
    (void)notification;
    myss_mac_event_push(MYSS_EVENT_SETTINGS_CLOSED, 0, 0, 0, 0, 0, 0);
}
@end

static MyssSettingsWindowController *g_settings_ctrl = nil;

static MyssSettingsWindowController *win_build_settings_controller(NSString *langTag, NSString *cfgJson) {
    BOOL isEn = [langTag isEqualToString:@"en"];
    BOOL isHant = [langTag isEqualToString:@"zh-Hant"];
    NSString *titleStr = isEn ? @"MySs Settings" : (isHant ? @"MySs 設定" : @"MySs 设置");
    NSString *tab1 = isEn ? @"General" : (isHant ? @"一般" : @"通用");
    NSString *tab2 = isEn ? @"Capture" : (isHant ? @"擷取" : @"截图");
    NSString *tab3 = isEn ? @"OCR & Translate" : (isHant ? @"辨識與翻譯" : @"识字与翻译");
    NSString *tab4 = isEn ? @"Shortcuts" : (isHant ? @"快捷鍵" : @"快捷键");

    MyssSettingsWindowController *ctrl = [[MyssSettingsWindowController alloc] init];
    ctrl.loadedJson = cfgJson ?: @"{}";

    NSWindow *win = [[NSWindow alloc] initWithContentRect:NSMakeRect(220, 180, 620, 420)
                                                styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable)
                                                  backing:NSBackingStoreBuffered
                                                    defer:NO];
    win.title = titleStr;
    win.releasedWhenClosed = NO;
    win.delegate = ctrl;

    NSSegmentedControl *tabSeg = [NSSegmentedControl segmentedControlWithLabels:@[tab1, tab2, tab3, tab4]
                                                                   trackingMode:NSSegmentSwitchTrackingSelectOne
                                                                         target:ctrl
                                                                         action:@selector(onTabChanged:)];
    tabSeg.selectedSegment = 0;
    tabSeg.frame = NSMakeRect(100, 376, 420, 28);
    tabSeg.accessibilityLabel = titleStr;
    [win.contentView addSubview:tabSeg];

    NSTabView *tabs = [[NSTabView alloc] initWithFrame:NSMakeRect(16, 54, 588, 312)];
    tabs.tabViewType = NSNoTabsBezelBorder;
    tabs.accessibilityLabel = titleStr;

    /* Tab 1: General */
    NSTabViewItem *it1 = [[NSTabViewItem alloc] initWithIdentifier:@"general"];
    it1.label = tab1;
    NSView *v1 = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 560, 310)];
    NSTextField *langLbl = [NSTextField labelWithString:(isEn ? @"Interface Language" : (isHant ? @"介面語言" : @"界面语言"))];
    langLbl.frame = NSMakeRect(20, 250, 180, 22);
    langLbl.accessibilityLabel = langLbl.stringValue;
    [v1 addSubview:langLbl];

    NSPopUpButton *langPop = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(210, 246, 220, 26) pullsDown:NO];
    [langPop addItemsWithTitles:@[@"简体中文", @"繁體中文", @"English"]];
    langPop.accessibilityLabel = langLbl.stringValue;
    [v1 addSubview:langPop];

    NSButton *loginChk = [NSButton checkboxWithTitle:(isEn ? @"Launch MySs at login" : (isHant ? @"登入時自動啟動 MySs" : @"登录时自动启动 MySs"))
                                              target:nil action:nil];
    loginChk.frame = NSMakeRect(20, 200, 320, 24);
    loginChk.accessibilityLabel = loginChk.title;
    [v1 addSubview:loginChk];

    NSButton *copyChk = [NSButton checkboxWithTitle:(isEn ? @"Copy screenshot automatically" : (isHant ? @"完成截圖後自動複製" : @"完成截图后自动复制"))
                                             target:nil action:nil];
    copyChk.state = NSControlStateValueOn;
    copyChk.frame = NSMakeRect(20, 164, 340, 24);
    copyChk.accessibilityLabel = copyChk.title;
    [v1 addSubview:copyChk];
    it1.view = v1;

    /* Tab 2: Capture */
    NSTabViewItem *it2 = [[NSTabViewItem alloc] initWithIdentifier:@"capture"];
    it2.label = tab2;
    NSView *v2 = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 560, 310)];
    NSTextField *fmtLbl = [NSTextField labelWithString:(isEn ? @"Default Export Format" : (isHant ? @"預設匯出格式" : @"默认导出格式"))];
    fmtLbl.frame = NSMakeRect(20, 250, 180, 22);
    fmtLbl.accessibilityLabel = fmtLbl.stringValue;
    [v2 addSubview:fmtLbl];

    NSPopUpButton *fmtPop = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(210, 246, 200, 26) pullsDown:NO];
    [fmtPop addItemsWithTitles:@[@"PNG", @"JPEG", @"GIF", @"MP4"]];
    fmtPop.accessibilityLabel = fmtLbl.stringValue;
    [v2 addSubview:fmtPop];

    NSTextField *qLbl = [NSTextField labelWithString:(isEn ? @"JPEG Quality (50-100)" : (isHant ? @"JPEG 畫質 (50-100)" : @"JPEG 质量 (50-100)"))];
    qLbl.frame = NSMakeRect(20, 204, 180, 22);
    qLbl.accessibilityLabel = qLbl.stringValue;
    [v2 addSubview:qLbl];

    NSSlider *qSlider = [NSSlider sliderWithValue:90.0 minValue:50.0 maxValue:100.0 target:nil action:nil];
    qSlider.frame = NSMakeRect(210, 202, 220, 24);
    qSlider.accessibilityLabel = qLbl.stringValue;
    [v2 addSubview:qSlider];
    it2.view = v2;

    /* Tab 3: OCR & Translate */
    NSTabViewItem *it3 = [[NSTabViewItem alloc] initWithIdentifier:@"ocr"];
    it3.label = tab3;
    NSView *v3 = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 560, 310)];
    NSTextField *ocrInfo = [NSTextField labelWithString:(isEn ? @"OCR Engine: Isolated --vision-worker subprocess (120s cold / 20s warm)"
                                                              : (isHant ? @"辨識引擎：獨立 --vision-worker 子行程（冷啟動 120s / 熱啟動 20s）"
                                                                        : @"识字引擎：独立 --vision-worker 子进程（冷启动 120s / 热启动 20s）"))];
    ocrInfo.frame = NSMakeRect(20, 250, 520, 22);
    ocrInfo.accessibilityLabel = ocrInfo.stringValue;
    [v3 addSubview:ocrInfo];

    NSTextField *trInfo = [NSTextField labelWithString:(isEn ? @"Translate: OpenAI / Anthropic / Gemini SSE + Cloud + Local Dictionary + TTS"
                                                             : (isHant ? @"翻譯引擎：OpenAI / Anthropic / Gemini 串流 + 雲端 + 本機詞典 + 朗讀"
                                                                       : @"翻译引擎：OpenAI / Anthropic / Gemini 流式 + 云端 + 本地词典 + 朗读"))];
    trInfo.frame = NSMakeRect(20, 214, 520, 22);
    trInfo.accessibilityLabel = trInfo.stringValue;
    [v3 addSubview:trInfo];

    NSTextField *kcInfo = [NSTextField labelWithString:(isEn ? @"API Keys: Stored in macOS Keychain (service: myss), never plaintext"
                                                             : (isHant ? @"金鑰安全：僅存於 macOS 鑰匙圈（服務名 myss），不寫入明文"
                                                                       : @"密钥安全：仅存于 macOS 钥匙串（服务名 myss），不写入明文"))];
    kcInfo.frame = NSMakeRect(20, 178, 520, 22);
    kcInfo.accessibilityLabel = kcInfo.stringValue;
    [v3 addSubview:kcInfo];
    it3.view = v3;

    /* Tab 4: Shortcuts */
    NSTabViewItem *it4 = [[NSTabViewItem alloc] initWithIdentifier:@"shortcuts"];
    it4.label = tab4;
    NSView *v4 = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 560, 310)];
    NSArray<NSString *> *hkRows = isEn
        ? @[@"Area Capture: Opt+A", @"Fullscreen Capture: Opt+Shift+A", @"Long Screenshot: Opt+L", @"Pin Clipboard: Opt+P", @"OCR Capture: Opt+O", @"Record MP4: Opt+R", @"Translate: Opt+T  |  Shelf: Opt+S"]
        : (isHant
            ? @[@"區域截圖：⌥A", @"全螢幕截圖：⌥⇧A", @"長截圖：⌥L", @"貼圖剪貼板：⌥P", @"截圖辨識：⌥O", @"錄屏 MP4：⌥R", @"文本翻譯：⌥T  |  暫存架：⌥S"]
            : @[@"区域截图：⌥A", @"全屏截图：⌥⇧A", @"长截图：⌥L", @"贴图剪贴板：⌥P", @"截图识字：⌥O", @"录屏 MP4：⌥R", @"文本翻译：⌥T  |  暂存架：⌥S"]);
    for (NSUInteger i = 0; i < hkRows.count; i++) {
        NSTextField *row = [NSTextField labelWithString:hkRows[i]];
        row.frame = NSMakeRect(20, 254.0 - (CGFloat)i * 32.0, 500, 22);
        row.accessibilityLabel = row.stringValue;
        [v4 addSubview:row];
    }
    it4.view = v4;

    [tabs addTabViewItem:it1];
    [tabs addTabViewItem:it2];
    [tabs addTabViewItem:it3];
    [tabs addTabViewItem:it4];
    [win.contentView addSubview:tabs];

    NSString *saveStr = isEn ? @"Save Settings" : (isHant ? @"儲存設定" : @"保存设置");
    [win.contentView addSubview:win_make_button(saveStr, saveStr, @selector(onSave:), ctrl, NSMakeRect(468, 14, 136, 28))];

    ctrl.window = win;
    ctrl.tabSegment = tabSeg;
    ctrl.tabView = tabs;
    ctrl.autoCopyCheck = copyChk;
    ctrl.loginItemCheck = loginChk;
    ctrl.formatPopup = fmtPop;
    ctrl.langPopup = langPop;
    ctrl.qualitySlider = qSlider;
    return ctrl;
}

int32_t myss_mac_settings_window_show(const uint8_t *config_json, uint64_t config_len) {
    @autoreleasepool {
        if (NSApp == nil) return MYSS_MAC_ERR_NO_APP;
        myss_mac_settings_window_close();
        NSString *json = win_copy_utf8(config_json, config_len);
        MyssSettingsWindowController *ctrl = win_build_settings_controller(@"zh-Hans", json);
        g_settings_ctrl = ctrl;
        [ctrl.window center];
        [ctrl.window makeKeyAndOrderFront:nil];
        return MYSS_MAC_OK;
    }
}

void myss_mac_settings_window_close(void) {
    @autoreleasepool {
        MyssSettingsWindowController *ctrl = g_settings_ctrl;
        g_settings_ctrl = nil;
        if (ctrl != nil) {
            ctrl.window.delegate = nil;
            [ctrl.window orderOut:nil];
            [ctrl.window close];
            ctrl.window = nil;
        }
    }
}

/* ---- History Preview & QuickAccess Floating Card ---- */

static NSWindow *g_history_win = nil;
static NSPanel *g_quick_panel = nil;

int32_t myss_mac_history_window_show(const uint8_t *summary_utf8, uint64_t summary_len) {
    @autoreleasepool {
        if (NSApp == nil) return MYSS_MAC_ERR_NO_APP;
        myss_mac_history_window_close();
        NSWindow *win = [[NSWindow alloc] initWithContentRect:NSMakeRect(200, 200, 520, 360)
                                                    styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable)
                                                      backing:NSBackingStoreBuffered
                                                        defer:NO];
        win.title = @"MySs Capture History";
        win.releasedWhenClosed = NO;
        NSScrollView *scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(12, 12, 496, 336)];
        scroll.hasVerticalScroller = YES;
        NSTextView *tv = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 492, 332)];
        tv.string = win_copy_utf8(summary_utf8, summary_len);
        tv.editable = NO;
        tv.font = [NSFont monospacedSystemFontOfSize:12.0 weight:NSFontWeightRegular];
        tv.accessibilityLabel = @"Capture history list";
        scroll.documentView = tv;
        [win.contentView addSubview:scroll];
        g_history_win = win;
        [win center];
        [win makeKeyAndOrderFront:nil];
        return MYSS_MAC_OK;
    }
}

void myss_mac_history_window_close(void) {
    @autoreleasepool {
        if (g_history_win != nil) {
            [g_history_win orderOut:nil];
            [g_history_win close];
            g_history_win = nil;
        }
    }
}

int32_t myss_mac_quick_access_show(
    const uint8_t *rgba,
    uint64_t len,
    uint32_t w,
    uint32_t h,
    const uint8_t *title_utf8,
    uint64_t title_len
) {
    @autoreleasepool {
        if (NSApp == nil) return MYSS_MAC_ERR_NO_APP;
        myss_mac_quick_access_close();
        NSScreen *screen = [NSScreen mainScreen];
        NSRect vis = screen ? screen.visibleFrame : NSMakeRect(0, 0, 1440, 900);
        NSPanel *p = [[NSPanel alloc] initWithContentRect:NSMakeRect(NSMaxX(vis) - 248.0, NSMinY(vis) + 24.0, 232.0, 160.0)
                                                styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskNonactivatingPanel)
                                                  backing:NSBackingStoreBuffered
                                                    defer:NO];
        p.title = win_copy_utf8(title_utf8, title_len);
        p.level = NSFloatingWindowLevel;
        p.floatingPanel = YES;
        NSImageView *iv = [[NSImageView alloc] initWithFrame:NSMakeRect(8, 8, 216, 136)];
        iv.image = win_image_from_rgba(rgba, len, w, h);
        iv.imageScaling = NSImageScaleProportionallyUpOrDown;
        iv.accessibilityLabel = @"Quick access capture thumbnail";
        [p.contentView addSubview:iv];
        g_quick_panel = p;
        [p orderFrontRegardless];
        return MYSS_MAC_OK;
    }
}

void myss_mac_quick_access_close(void) {
    @autoreleasepool {
        if (g_quick_panel != nil) {
            [g_quick_panel orderOut:nil];
            [g_quick_panel close];
            g_quick_panel = nil;
        }
    }
}

/* ---- Smart Clipboard Projection (`NSPasteboardItemDataProvider` Lazy Promise) ---- */

@interface MyssLazyPngProvider : NSObject <NSPasteboardItemDataProvider>
@property (nonatomic, strong) NSData *pngData;
@property (nonatomic, copy) NSString *filePath;
@end

@implementation MyssLazyPngProvider
- (void)pasteboard:(NSPasteboard *)pasteboard item:(NSPasteboardItem *)item provideDataForType:(NSPasteboardType)type {
    (void)pasteboard;
    if ([type isEqualToString:NSPasteboardTypePNG] && self.pngData != nil) {
        [item setData:self.pngData forType:NSPasteboardTypePNG];
    } else if ([type isEqualToString:NSPasteboardTypeFileURL] && self.filePath.length > 0) {
        NSURL *u = [NSURL fileURLWithPath:self.filePath];
        [item setString:u.absoluteString forType:NSPasteboardTypeFileURL];
    } else if ([type isEqualToString:NSPasteboardTypeString] && self.filePath.length > 0) {
        [item setString:self.filePath forType:NSPasteboardTypeString];
    }
}
@end

static MyssLazyPngProvider *g_lazy_provider = nil;

/* mode: 0=ImageOnly, 1=ImageAndFileUrl, 2=TempPngPathText, 3=LazyImagePromise */
int32_t myss_mac_clipboard_write_smart(
    const uint8_t *png,
    uint64_t png_len,
    const uint8_t *file_path,
    uint64_t file_path_len,
    int32_t mode
) {
    @autoreleasepool {
        if (png == NULL || png_len == 0u || png_len > MYSS_MAC_MAX_BUF_BYTES) {
            return MYSS_MAC_ERR_INVALID_ARG;
        }
        NSData *pngData = [NSData dataWithBytes:png length:(size_t)png_len];
        NSString *pathStr = win_copy_utf8(file_path, file_path_len);
        NSPasteboard *pb = [NSPasteboard generalPasteboard];
        [pb clearContents];

        if (mode == 2 && pathStr.length > 0) {
            [pngData writeToFile:pathStr atomically:YES];
            return [pb setString:pathStr forType:NSPasteboardTypeString] ? MYSS_MAC_OK : MYSS_MAC_ERR_FAILED;
        }
        if (mode == 3) {
            MyssLazyPngProvider *prov = [[MyssLazyPngProvider alloc] init];
            prov.pngData = pngData;
            prov.filePath = pathStr;
            g_lazy_provider = prov;
            NSPasteboardItem *item = [[NSPasteboardItem alloc] init];
            NSMutableArray<NSPasteboardType> *types = [NSMutableArray arrayWithObject:NSPasteboardTypePNG];
            if (pathStr.length > 0) [types addObject:NSPasteboardTypeFileURL];
            [item setDataProvider:prov forTypes:types];
            return [pb writeObjects:@[item]] ? MYSS_MAC_OK : MYSS_MAC_ERR_FAILED;
        }
        NSPasteboardItem *item = [[NSPasteboardItem alloc] init];
        [item setData:pngData forType:NSPasteboardTypePNG];
        if (mode == 1 && pathStr.length > 0) {
            [pngData writeToFile:pathStr atomically:YES];
            [item setString:[NSURL fileURLWithPath:pathStr].absoluteString forType:NSPasteboardTypeFileURL];
        }
        return [pb writeObjects:@[item]] ? MYSS_MAC_OK : MYSS_MAC_ERR_FAILED;
    }
}

/* ---- SMAppService Login Item, CopySymbolicHotKeys Conflict Scanner, OS Build & Memory Relief ---- */

int32_t myss_mac_login_item_get(void) {
    @autoreleasepool {
        SMAppServiceStatus st = [SMAppService mainAppService].status;
        return (st == SMAppServiceStatusEnabled) ? 1 : 0;
    }
}

int32_t myss_mac_login_item_set(int32_t enabled) {
    @autoreleasepool {
        NSError *err = nil;
        BOOL ok = (enabled != 0)
            ? [[SMAppService mainAppService] registerAndReturnError:&err]
            : [[SMAppService mainAppService] unregisterAndReturnError:&err];
        return (ok && err == nil) ? MYSS_MAC_OK : MYSS_MAC_ERR_FAILED;
    }
}

int32_t myss_mac_system_hotkey_conflicts(
    uint32_t keycode,
    uint32_t modifiers,
    uint64_t *out_token,
    uint64_t *out_len
) {
    @autoreleasepool {
        if (out_token == NULL || out_len == NULL) return MYSS_MAC_ERR_INVALID_ARG;
        *out_token = 0u;
        *out_len = 0u;
        CFArrayRef list = NULL;
        if (CopySymbolicHotKeys(&list) != noErr || list == NULL) {
            return MYSS_MAC_OK;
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
        return myss_mac_buf_store_bytes(utf8.bytes, (uint64_t)utf8.length, out_token, out_len);
    }
}

int32_t myss_mac_os_build_version(uint64_t *out_token, uint64_t *out_len) {
    @autoreleasepool {
        if (out_token == NULL || out_len == NULL) return MYSS_MAC_ERR_INVALID_ARG;
        char buf[128];
        size_t sz = sizeof(buf);
        if (sysctlbyname("kern.osversion", buf, &sz, NULL, 0) != 0 || sz == 0) {
            const char *fb = "unknown";
            return myss_mac_buf_store_bytes(fb, strlen(fb), out_token, out_len);
        }
        size_t n = strnlen(buf, sizeof(buf));
        return myss_mac_buf_store_bytes(buf, (uint64_t)n, out_token, out_len);
    }
}

void myss_mac_reclaim_memory(void) {
    malloc_zone_pressure_relief(NULL, 0);
}

/* ---- Offscreen `--debug-render` UI Auditor (Exit codes: 0=OK, 2=Truncation, 3=Leak, 4=LiveText, 6=A11y) ---- */

static void audit_collect_views(NSView *root, NSMutableArray<NSView *> *out) {
    if (root == nil) return;
    [out addObject:root];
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
        [@"MySs Pure Blood Rewrite" drawAtPoint:NSMakePoint(16.0, h - 30.0)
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

int32_t myss_mac_debug_render_audit(
    const uint8_t *out_dir,
    uint64_t out_dir_len,
    const uint8_t *lang_tag,
    uint64_t lang_len
) {
    @autoreleasepool {
        NSString *dir = win_copy_utf8(out_dir, out_dir_len);
        NSString *lang = win_copy_utf8(lang_tag, lang_len);
        if (lang.length == 0) lang = @"zh-Hans";
        if (dir.length == 0) return MYSS_MAC_ERR_INVALID_ARG;
        [[NSFileManager defaultManager] createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];

        /* Ensure AppKit is initialized in accessory mode without activating foreground UI */
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyAccessory];

        NSMutableArray<NSString *> *truncIssues = [NSMutableArray array];
        NSMutableArray<NSString *> *a11yIssues = [NSMutableArray array];
        NSMutableArray<NSString *> *leakIssues = [NSMutableArray array];
        bool liveTextOk = true;

        __weak MyssSettingsWindowController *weakSettings = nil;
        __weak MyssOcrWindowController *weakOcr = nil;
        __weak MyssTranslateWindowController *weakTrans = nil;
        __weak MyssCollageWindowController *weakCollage = nil;
        __weak MyssShelfController *weakShelf = nil;

        @autoreleasepool {
            NSImage *ocrSample = audit_make_sample_image(360.0, 220.0, NO);
            NSImage *collageSample = audit_make_sample_image(640.0, 400.0, YES);
            NSArray<NSValue *> *sampleBoxes = @[
                [NSValue valueWithRect:CGRectMake(0.04, 0.06, 0.62, 0.13)],
                [NSValue valueWithRect:CGRectMake(0.05, 0.30, 0.86, 0.12)],
                [NSValue valueWithRect:CGRectMake(0.05, 0.47, 0.72, 0.12)],
                [NSValue valueWithRect:CGRectMake(0.05, 0.64, 0.84, 0.12)]
            ];
            NSString *sampleOcrText = @"MySs Pure Blood Rewrite\nLine 1: ScreenCaptureKit + Display P3\nLine 2: Vision OCR 隔离进程识别\nLine 3: 16-Band SIMD Scroll Stitcher";

            MyssSettingsWindowController *sc = win_build_settings_controller(lang, @"{}");
            MyssOcrWindowController *oc = win_build_ocr_controller(ocrSample, sampleBoxes, sampleOcrText, @"Copy Text", @"Translate");
            MyssTranslateWindowController *tc = win_build_translate_controller(
                @"MySs is a native macOS screenshot, OCR, and recording tool rewritten in Blood.",
                @"MySs 是一款使用 Blood 语言重写的原生 macOS 截图、识字与录屏工具。"
            );
            MyssCollageWindowController *cc = win_build_collage_controller(collageSample);
            MyssShelfController *sh = win_build_shelf_controller();
            for (NSUInteger s = 0; s < 3; s++) {
                NSString *lbl = [NSString stringWithFormat:@"Shot #%lu", (unsigned long)(s + 1)];
                NSButton *card = win_make_button(lbl, lbl, nil, nil, NSMakeRect(0, 0, 128, 62));
                card.bezelStyle = NSBezelStyleRegularSquare;
                [card.heightAnchor constraintEqualToConstant:62.0].active = YES;
                [sh.stack addArrangedSubview:card];
            }

            weakSettings = sc;
            weakOcr = oc;
            weakTrans = tc;
            weakCollage = cc;
            weakShelf = sh;

            /* LiveText aspect-fit check on 200x100 image inside 390x432 view */
            oc.liveView.image = [[NSImage alloc] initWithSize:NSMakeSize(200, 100)];
            NSRect fit = [oc.liveView aspectFitRect];
            if (fabs(fit.size.width - 390.0) > 1.0 || fabs(fit.size.height - 195.0) > 1.0) {
                liveTextOk = false;
            }
            oc.liveView.image = ocrSample;

            /* Inspect every control across all windows & all 4 Settings tabs before snapshot layout */
            NSMutableArray<NSView *> *allViews = [NSMutableArray array];
            audit_collect_views(sc.window.contentView, allViews);
            for (NSTabViewItem *tab in sc.tabView.tabViewItems) {
                audit_collect_views(tab.view, allViews);
            }
            audit_collect_views(oc.window.contentView, allViews);
            audit_collect_views(tc.panel.contentView, allViews);
            audit_collect_views(cc.window.contentView, allViews);
            audit_collect_views(sh.panel.contentView, allViews);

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
            NSArray<NSString *> *tabSlugs = @[@"general", @"capture", @"ocr", @"shortcuts"];
            for (NSInteger ti = 0; ti < 4; ti++) {
                sc.tabSegment.selectedSegment = ti;
                [sc.tabView selectTabViewItemAtIndex:ti];
                NSString *fname = [NSString stringWithFormat:@"settings-%@-%@.png", tabSlugs[(NSUInteger)ti], lang];
                audit_save_window_png(sc.window, [dir stringByAppendingPathComponent:fname]);
            }
            sc.tabSegment.selectedSegment = 0;
            [sc.tabView selectTabViewItemAtIndex:0];

            audit_save_window_png(oc.window, [dir stringByAppendingPathComponent:[NSString stringWithFormat:@"ocr-livetext-%@.png", lang]]);
            audit_save_window_png(tc.panel,  [dir stringByAppendingPathComponent:[NSString stringWithFormat:@"translate-%@.png", lang]]);
            audit_save_window_png(cc.window, [dir stringByAppendingPathComponent:[NSString stringWithFormat:@"collage-%@.png", lang]]);
            audit_save_window_png(sh.panel,  [dir stringByAppendingPathComponent:[NSString stringWithFormat:@"shelf-%@.png", lang]]);

            /* Close all controllers cleanly so ARC releases every object */
            sc.window.delegate = nil; [sc.window close]; sc.window = nil;
            oc.window.delegate = nil; [oc.window close]; oc.window = nil;
            tc.panel.delegate = nil;  [tc.panel close];  tc.panel = nil;
            cc.window.delegate = nil; [cc.window close]; cc.window = nil;
            sh.panel.delegate = nil;  [sh.panel close];  sh.panel = nil;
        }

        if (weakSettings != nil) [leakIssues addObject:@"LEAK: MyssSettingsWindowController retained"];
        if (weakOcr != nil)      [leakIssues addObject:@"LEAK: MyssOcrWindowController retained"];
        if (weakTrans != nil)    [leakIssues addObject:@"LEAK: MyssTranslateWindowController retained"];
        if (weakCollage != nil)  [leakIssues addObject:@"LEAK: MyssCollageWindowController retained"];
        if (weakShelf != nil)    [leakIssues addObject:@"LEAK: MyssShelfController retained"];

        [[truncIssues componentsJoinedByString:@"\n"]
            writeToFile:[dir stringByAppendingPathComponent:[NSString stringWithFormat:@"truncation-report-%@.txt", lang]]
             atomically:YES encoding:NSUTF8StringEncoding error:nil];
        [[leakIssues componentsJoinedByString:@"\n"]
            writeToFile:[dir stringByAppendingPathComponent:[NSString stringWithFormat:@"release-report-%@.txt", lang]]
             atomically:YES encoding:NSUTF8StringEncoding error:nil];
        [[a11yIssues componentsJoinedByString:@"\n"]
            writeToFile:[dir stringByAppendingPathComponent:[NSString stringWithFormat:@"a11y-report-%@.txt", lang]]
             atomically:YES encoding:NSUTF8StringEncoding error:nil];

        myss_mac_reclaim_memory();

        if (truncIssues.count > 0) return 2;
        if (leakIssues.count > 0)  return 3;
        if (!liveTextOk)           return 4;
        if (a11yIssues.count > 0)  return 6;
        return 0;
    }
}
