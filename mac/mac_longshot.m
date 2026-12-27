/* LongShot SCStream region sampler (<0.5ms copy-and-unlock ring),
 * 60Hz CGEvent synthetic scroll synthesis with scrollCount tag,
 * user-input activity clock, and floating live preview NSPanel (ARC only).
 */
#include "bridge.h"
#include "bridge_recording.h"

#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <QuartzCore/QuartzCore.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if !__has_feature(objc_arc)
#error "mac_longshot.m must be compiled with -fobjc-arc"
#endif

static NSString *ls_copy_utf8(const uint8_t *ptr, uint64_t len) {
    if (ptr == NULL || len == 0u || len > MYSS_MAC_MAX_TEXT_BYTES) {
        return @"";
    }
    return [[NSString alloc] initWithBytes:ptr length:(NSUInteger)len encoding:NSUTF8StringEncoding] ?: @"";
}

/* ---- Lock-minimized latest-frame slot for SCStream (< 0.5 ms in callback) ---- */

@interface MyssLongShotSampler : NSObject <SCStreamOutput, SCStreamDelegate> {
@public
    pthread_mutex_t _mu;
    uint8_t *_latestRGBA;
    size_t _latestCap;
    size_t _latestLen;
    uint32_t _latestW;
    uint32_t _latestH;
    uint64_t _seq;
    uint64_t _lastPolledSeq;
}
@property (nonatomic, strong) SCStream *stream;
@property (nonatomic, strong) dispatch_queue_t sampleQueue;
@end

@implementation MyssLongShotSampler

- (instancetype)init {
    self = [super init];
    if (self != nil) {
        pthread_mutex_init(&_mu, NULL);
        _sampleQueue = dispatch_queue_create("local.myss.longshot.sampler", DISPATCH_QUEUE_SERIAL);
    }
    return self;
}

- (void)dealloc {
    pthread_mutex_lock(&_mu);
    free(_latestRGBA);
    _latestRGBA = NULL;
    _latestCap = 0;
    _latestLen = 0;
    pthread_mutex_unlock(&_mu);
    pthread_mutex_destroy(&_mu);
}

- (void)stream:(SCStream *)stream
didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer
        ofType:(SCStreamOutputType)type {
    (void)stream;
    if (type != SCStreamOutputTypeScreen || sampleBuffer == NULL) {
        return;
    }
    CVImageBufferRef imgBuf = CMSampleBufferGetImageBuffer(sampleBuffer);
    if (imgBuf == NULL) {
        return;
    }
    if (CVPixelBufferLockBaseAddress(imgBuf, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) {
        return;
    }
    size_t w = CVPixelBufferGetWidth(imgBuf);
    size_t h = CVPixelBufferGetHeight(imgBuf);
    size_t bpr = CVPixelBufferGetBytesPerRow(imgBuf);
    const uint8_t *base = (const uint8_t *)CVPixelBufferGetBaseAddress(imgBuf);

    if (base == NULL || w == 0 || h == 0 || w > 16384 || h > 16384) {
        CVPixelBufferUnlockBaseAddress(imgBuf, kCVPixelBufferLock_ReadOnly);
        return;
    }

    size_t rowBytes = w * 4u;
    size_t total = rowBytes * h;
    uint8_t *staging = (uint8_t *)malloc(total);
    if (staging == NULL) {
        CVPixelBufferUnlockBaseAddress(imgBuf, kCVPixelBufferLock_ReadOnly);
        return;
    }

    /* Convert BGRA -> straight RGBA while pixel buffer is locked, then unlock immediately */
    for (size_t y = 0; y < h; y++) {
        const uint8_t *srcRow = base + y * bpr;
        uint8_t *dstRow = staging + y * rowBytes;
        for (size_t x = 0; x < w; x++) {
            size_t o = x * 4u;
            dstRow[o]     = srcRow[o + 2u];
            dstRow[o + 1] = srcRow[o + 1u];
            dstRow[o + 2] = srcRow[o];
            dstRow[o + 3] = 255u;
        }
    }
    CVPixelBufferUnlockBaseAddress(imgBuf, kCVPixelBufferLock_ReadOnly);

    pthread_mutex_lock(&_mu);
    uint8_t *old = _latestRGBA;
    _latestRGBA = staging;
    _latestCap = total;
    _latestLen = total;
    _latestW = (uint32_t)w;
    _latestH = (uint32_t)h;
    _seq += 1u;
    pthread_mutex_unlock(&_mu);
    free(old);
}

- (void)stream:(SCStream *)stream didStopWithError:(NSError *)error {
    (void)stream;
    (void)error;
}

@end

static MyssLongShotSampler *g_ls_sampler = nil;

int32_t myss_mac_longshot_stream_start(
    uint32_t display_id,
    double x,
    double y,
    double w,
    double h,
    uint32_t fps
) {
    @autoreleasepool {
        if (w < 16.0 || h < 16.0 || !isfinite(x) || !isfinite(y) || !isfinite(w) || !isfinite(h)) {
            return MYSS_MAC_ERR_INVALID_ARG;
        }
        if (!CGPreflightScreenCaptureAccess()) {
            return MYSS_MAC_ERR_NO_PERMISSION;
        }
        myss_mac_longshot_stream_stop();

        dispatch_semaphore_t sem = dispatch_semaphore_create(0);
        __block SCShareableContent *shareable = nil;
        __block NSError *contentErr = nil;

        [SCShareableContent getShareableContentExcludingDesktopWindows:YES
                                                   onScreenWindowsOnly:YES
                                                     completionHandler:^(SCShareableContent *c, NSError *err) {
            shareable = c;
            contentErr = err;
            dispatch_semaphore_signal(sem);
        }];
        if (dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC)) != 0) {
            return MYSS_MAC_ERR_TIMEOUT;
        }
        if (shareable == nil || contentErr != nil || shareable.displays.count == 0) {
            return MYSS_MAC_ERR_FAILED;
        }

        SCDisplay *targetDisplay = shareable.displays.firstObject;
        if (display_id != 0u) {
            for (SCDisplay *d in shareable.displays) {
                if (d.displayID == display_id) {
                    targetDisplay = d;
                    break;
                }
            }
        }

        SCContentFilter *filter = [[SCContentFilter alloc] initWithDisplay:targetDisplay excludingWindows:@[]];
        SCStreamConfiguration *cfg = [[SCStreamConfiguration alloc] init];
        double scale = myss_mac_main_screen_scale();
        size_t pxW = (size_t)llround(w * scale);
        size_t pxH = (size_t)llround(h * scale);
        if (pxW < 16) pxW = 16;
        if (pxH < 16) pxH = 16;
        cfg.sourceRect = CGRectMake(x, y, w, h);
        cfg.width = pxW;
        cfg.height = pxH;
        cfg.pixelFormat = kCVPixelFormatType_32BGRA;
        cfg.queueDepth = 4;
        cfg.showsCursor = NO;
        uint32_t clampedFps = (fps < 5u) ? 5u : ((fps > 60u) ? 60u : fps);
        cfg.minimumFrameInterval = CMTimeMake(1, (int32_t)clampedFps);

        MyssLongShotSampler *sampler = [[MyssLongShotSampler alloc] init];
        SCStream *stream = [[SCStream alloc] initWithFilter:filter configuration:cfg delegate:sampler];
        NSError *addErr = nil;
        if (![stream addStreamOutput:sampler type:SCStreamOutputTypeScreen sampleHandlerQueue:sampler.sampleQueue error:&addErr]) {
            return MYSS_MAC_ERR_FAILED;
        }
        sampler.stream = stream;

        __block NSError *startErr = nil;
        dispatch_semaphore_t startSem = dispatch_semaphore_create(0);
        [stream startCaptureWithCompletionHandler:^(NSError *err) {
            startErr = err;
            dispatch_semaphore_signal(startSem);
        }];
        if (dispatch_semaphore_wait(startSem, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC)) != 0 || startErr != nil) {
            return MYSS_MAC_ERR_FAILED;
        }

        g_ls_sampler = sampler;
        return MYSS_MAC_OK;
    }
}

int32_t myss_mac_longshot_stream_poll_frame(
    uint32_t *out_w,
    uint32_t *out_h,
    uint64_t *out_seq,
    uint64_t *out_token,
    uint64_t *out_len
) {
    if (out_w == NULL || out_h == NULL || out_seq == NULL || out_token == NULL || out_len == NULL) {
        return MYSS_MAC_ERR_INVALID_ARG;
    }
    *out_w = 0u;
    *out_h = 0u;
    *out_seq = 0u;
    *out_token = 0u;
    *out_len = 0u;

    MyssLongShotSampler *sampler = g_ls_sampler;
    if (sampler == nil) {
        return MYSS_MAC_ERR_NOT_FOUND;
    }

    pthread_mutex_lock(&sampler->_mu);
    if (sampler->_latestRGBA == NULL || sampler->_latestLen == 0 || sampler->_seq == sampler->_lastPolledSeq) {
        pthread_mutex_unlock(&sampler->_mu);
        return MYSS_MAC_ERR_NOT_FOUND;
    }
    uint32_t w = sampler->_latestW;
    uint32_t h = sampler->_latestH;
    uint64_t seq = sampler->_seq;
    size_t len = sampler->_latestLen;
    uint8_t *copy = (uint8_t *)malloc(len);
    if (copy != NULL) {
        memcpy(copy, sampler->_latestRGBA, len);
        sampler->_lastPolledSeq = seq;
    }
    pthread_mutex_unlock(&sampler->_mu);

    if (copy == NULL) {
        return MYSS_MAC_ERR_FAILED;
    }
    int32_t rc = myss_mac_buf_store_bytes(copy, (uint64_t)len, out_token, out_len);
    free(copy);
    if (rc != MYSS_MAC_OK) {
        return rc;
    }
    *out_w = w;
    *out_h = h;
    *out_seq = seq;
    return MYSS_MAC_OK;
}

void myss_mac_longshot_stream_stop(void) {
    @autoreleasepool {
        MyssLongShotSampler *sampler = g_ls_sampler;
        g_ls_sampler = nil;
        if (sampler != nil && sampler.stream != nil) {
            dispatch_semaphore_t sem = dispatch_semaphore_create(0);
            [sampler.stream stopCaptureWithCompletionHandler:^(NSError *err) {
                (void)err;
                dispatch_semaphore_signal(sem);
            }];
            (void)dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 1 * NSEC_PER_SEC));
            sampler.stream = nil;
        }
    }
}

/* ---- 60Hz CGEvent synthetic scroll with scrollCount tagging + input idle clock ---- */

static const int64_t MYSS_SYNTHETIC_SCROLL_MAGIC = 0x4D595353LL; /* 'MYSS' */

int32_t myss_mac_post_synthetic_scroll(
    double screen_x,
    double screen_y,
    int32_t delta_y,
    int32_t delta_x,
    uint32_t scroll_count
) {
    if (!isfinite(screen_x) || !isfinite(screen_y)) {
        return MYSS_MAC_ERR_INVALID_ARG;
    }
    CGEventRef ev = CGEventCreateScrollWheelEvent(
        NULL,
        kCGScrollEventUnitPixel,
        2,
        delta_y,
        delta_x
    );
    if (ev == NULL) {
        return MYSS_MAC_ERR_FAILED;
    }
    CGEventSetLocation(ev, CGPointMake(screen_x, screen_y));
    CGEventSetIntegerValueField(ev, kCGEventSourceUserData, MYSS_SYNTHETIC_SCROLL_MAGIC);
    /* Tag scrollCount for Mos / smooth-scroller compatibility */
    CGEventSetIntegerValueField(ev, kCGScrollWheelEventScrollCount, (int64_t)(scroll_count > 0u ? scroll_count : 1u));
    CGEventPost(kCGHIDEventTap, ev);
    CFRelease(ev);
    return MYSS_MAC_OK;
}

double myss_mac_seconds_since_user_input(void) {
    double sWheel = CGEventSourceSecondsSinceLastEventType(kCGEventSourceStateHIDSystemState, kCGEventScrollWheel);
    double sKey   = CGEventSourceSecondsSinceLastEventType(kCGEventSourceStateHIDSystemState, kCGEventKeyDown);
    double sDrag  = CGEventSourceSecondsSinceLastEventType(kCGEventSourceStateHIDSystemState, kCGEventLeftMouseDragged);
    double best = sWheel;
    if (sKey < best) best = sKey;
    if (sDrag < best) best = sDrag;
    return best;
}

/* ---- Live Floating LongShot Preview NSPanel ---- */

@interface MyssLongShotPreviewController : NSObject <NSWindowDelegate>
@property (nonatomic, strong) NSPanel *panel;
@property (nonatomic, strong) NSImageView *imageView;
@property (nonatomic, strong) NSTextField *statusLabel;
@end

@implementation MyssLongShotPreviewController

- (void)onAuto:(id)sender { (void)sender; myss_mac_event_push(MYSS_EVENT_LONGSHOT_AUTO, 0, 0, 0, 0, 0, 0); }
- (void)onManual:(id)sender { (void)sender; myss_mac_event_push(MYSS_EVENT_LONGSHOT_MANUAL, 0, 0, 0, 0, 0, 0); }
- (void)onUndo:(id)sender { (void)sender; myss_mac_event_push(MYSS_EVENT_LONGSHOT_UNDO, 0, 0, 0, 0, 0, 0); }
- (void)onCopy:(id)sender { (void)sender; myss_mac_event_push(MYSS_EVENT_LONGSHOT_COPY, 0, 0, 0, 0, 0, 0); }
- (void)onSave:(id)sender { (void)sender; myss_mac_event_push(MYSS_EVENT_LONGSHOT_SAVE, 0, 0, 0, 0, 0, 0); }
- (void)onStop:(id)sender { (void)sender; myss_mac_event_push(MYSS_EVENT_LONGSHOT_STOP, 0, 0, 0, 0, 0, 0); }

- (void)windowWillClose:(NSNotification *)notification {
    (void)notification;
    myss_mac_event_push(MYSS_EVENT_LONGSHOT_STOP, 0, 0, 0, 0, 0, 0);
}

@end

static MyssLongShotPreviewController *g_ls_preview = nil;

static NSButton *ls_make_button(NSString *title, SEL sel, id target, NSRect frame) {
    NSButton *b = [[NSButton alloc] initWithFrame:frame];
    b.title = title;
    b.bezelStyle = NSBezelStyleRounded;
    b.font = [NSFont systemFontOfSize:11.0 weight:NSFontWeightMedium];
    b.target = target;
    b.action = sel;
    b.accessibilityLabel = title;
    return b;
}

int32_t myss_mac_longshot_preview_show(double anchor_x, double anchor_y) {
    @autoreleasepool {
        if (NSApp == nil) {
            return MYSS_MAC_ERR_NO_APP;
        }
        myss_mac_longshot_preview_close();

        MyssLongShotPreviewController *ctrl = [[MyssLongShotPreviewController alloc] init];
        CGFloat panelW = 290.0;
        CGFloat panelH = 420.0;
        NSScreen *screen = [NSScreen mainScreen];
        NSRect vis = screen ? screen.visibleFrame : NSMakeRect(0, 0, 1440, 900);
        CGFloat px = isfinite(anchor_x) ? (CGFloat)anchor_x : NSMaxX(vis) - panelW - 24.0;
        CGFloat py = isfinite(anchor_y) ? (CGFloat)anchor_y : NSMidY(vis) - panelH * 0.5;
        if (px < NSMinX(vis) + 8.0) px = NSMinX(vis) + 8.0;
        if (px + panelW > NSMaxX(vis) - 8.0) px = NSMaxX(vis) - panelW - 8.0;
        if (py < NSMinY(vis) + 8.0) py = NSMinY(vis) + 8.0;

        NSPanel *panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(px, py, panelW, panelH)
                                                    styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskNonactivatingPanel)
                                                      backing:NSBackingStoreBuffered
                                                        defer:NO];
        panel.title = @"MySs LongShot";
        panel.level = NSFloatingWindowLevel;
        panel.floatingPanel = YES;
        panel.hidesOnDeactivate = NO;
        panel.delegate = ctrl;
        panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;

        NSView *root = panel.contentView;
        NSTextField *status = [NSTextField labelWithString:@"Scrolling..."];
        status.frame = NSMakeRect(12, panelH - 32, panelW - 24, 20);
        status.font = [NSFont monospacedDigitSystemFontOfSize:11.0 weight:NSFontWeightMedium];
        status.accessibilityLabel = @"LongShot status";
        [root addSubview:status];

        NSImageView *iv = [[NSImageView alloc] initWithFrame:NSMakeRect(12, 74, panelW - 24, panelH - 114)];
        iv.imageScaling = NSImageScaleProportionallyUpOrDown;
        iv.wantsLayer = YES;
        iv.layer.cornerRadius = 8.0;
        iv.layer.borderWidth = 1.0;
        iv.layer.borderColor = [NSColor separatorColor].CGColor;
        iv.accessibilityLabel = @"Stitched preview";
        [root addSubview:iv];

        [root addSubview:ls_make_button(@"Auto",   @selector(onAuto:),   ctrl, NSMakeRect(12,  40, 62, 26))];
        [root addSubview:ls_make_button(@"Manual", @selector(onManual:), ctrl, NSMakeRect(78,  40, 66, 26))];
        [root addSubview:ls_make_button(@"Undo",   @selector(onUndo:),   ctrl, NSMakeRect(148, 40, 60, 26))];
        [root addSubview:ls_make_button(@"Stop",   @selector(onStop:),   ctrl, NSMakeRect(212, 40, 66, 26))];
        [root addSubview:ls_make_button(@"Copy",   @selector(onCopy:),   ctrl, NSMakeRect(12,  10, 128, 26))];
        [root addSubview:ls_make_button(@"Save",   @selector(onSave:),   ctrl, NSMakeRect(150, 10, 128, 26))];

        ctrl.panel = panel;
        ctrl.imageView = iv;
        ctrl.statusLabel = status;
        g_ls_preview = ctrl;
        [panel orderFrontRegardless];
        return MYSS_MAC_OK;
    }
}

int32_t myss_mac_longshot_preview_update(
    const uint8_t *rgba,
    uint64_t len,
    uint32_t w,
    uint32_t h,
    const uint8_t *status_utf8,
    uint64_t status_len
) {
    @autoreleasepool {
        MyssLongShotPreviewController *ctrl = g_ls_preview;
        if (ctrl == nil || ctrl.panel == nil) {
            return MYSS_MAC_ERR_NOT_FOUND;
        }
        NSString *statusText = ls_copy_utf8(status_utf8, status_len);
        if (statusText.length > 0) {
            ctrl.statusLabel.stringValue = statusText;
        }
        if (rgba != NULL && w > 0u && h > 0u && len >= (uint64_t)w * (uint64_t)h * 4u) {
            size_t total = (size_t)w * (size_t)h * 4u;
            NSData *data = [NSData dataWithBytes:rgba length:total];
            CGDataProviderRef prov = CGDataProviderCreateWithCFData((__bridge CFDataRef)data);
            CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
            CGImageRef cg = CGImageCreate(
                w, h, 8, 32, (size_t)w * 4u, cs,
                (CGBitmapInfo)(kCGBitmapByteOrder32Big | kCGImageAlphaLast),
                prov, NULL, true, kCGRenderingIntentDefault
            );
            CGColorSpaceRelease(cs);
            CGDataProviderRelease(prov);
            if (cg != NULL) {
                ctrl.imageView.image = [[NSImage alloc] initWithCGImage:cg size:NSMakeSize(w, h)];
                CGImageRelease(cg);
            }
        }
        return MYSS_MAC_OK;
    }
}

void myss_mac_longshot_preview_close(void) {
    @autoreleasepool {
        MyssLongShotPreviewController *ctrl = g_ls_preview;
        g_ls_preview = nil;
        if (ctrl != nil && ctrl.panel != nil) {
            ctrl.panel.delegate = nil;
            [ctrl.panel orderOut:nil];
            [ctrl.panel close];
            ctrl.panel = nil;
        }
    }
}
