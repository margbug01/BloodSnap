/* LongShot SCStream region sampler,
 * 60Hz CGEvent synthetic scroll synthesis with scrollCount tag,
 * user-input activity clock, and floating live preview NSPanel (ARC only).
 */
#include "bridge.h"
#import "ui_language.h"
#include "bridge_recording.h"

#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <QuartzCore/QuartzCore.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#include <math.h>
#include <sys/mman.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if !__has_feature(objc_arc)
#error "mac_longshot.m must be compiled with -fobjc-arc"
#endif

static NSString *ls_copy_utf8(const uint8_t *ptr, uint64_t len) {
    if (ptr == NULL || len == 0u || len > BLOODSNAP_MAC_MAX_TEXT_BYTES) {
        return @"";
    }
    return [[NSString alloc] initWithBytes:ptr length:(NSUInteger)len encoding:NSUTF8StringEncoding] ?: @"";
}

/* ---- Latest-frame slot shared by the sample queue and main-thread poller ---- */

@interface BloodSnapLongShotSampler : NSObject <SCStreamOutput, SCStreamDelegate> {
@public
    bool _failed;
    bool _horizontal;
    uint8_t *_latestRGBA;
    size_t _latestLen;
    uint32_t _latestW;
    uint32_t _latestH;
    uint64_t _seq;
    uint64_t _lastPolledSeq;
}
- (instancetype)initWithWidth:(uint32_t)width height:(uint32_t)height;
@end

@implementation BloodSnapLongShotSampler

- (instancetype)initWithWidth:(uint32_t)width height:(uint32_t)height {
    self = [super init];
    if (self != nil) {
        _latestW = width;
        _latestH = height;
        _latestLen = (size_t)width * height * 4u;
        void *pixels = mmap(NULL, _latestLen, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (pixels == MAP_FAILED) return nil;
        _latestRGBA = pixels;
    }
    return self;
}

- (void)dealloc {
    if (_latestRGBA) munmap(_latestRGBA, _latestLen);
}

- (void)stream:(SCStream *)stream
didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer
        ofType:(SCStreamOutputType)type {
    (void)stream;
    if (type != SCStreamOutputTypeScreen || sampleBuffer == NULL ||
        !CMSampleBufferIsValid(sampleBuffer) || !CMSampleBufferDataIsReady(sampleBuffer)) {
        return;
    }
    NSArray *attachments = (__bridge NSArray *)CMSampleBufferGetSampleAttachmentsArray(sampleBuffer, false);
    NSNumber *status = attachments.firstObject[SCStreamFrameInfoStatus];
    if (![status isEqual:@(SCFrameStatusComplete)]) return;

    CVImageBufferRef imgBuf = CMSampleBufferGetImageBuffer(sampleBuffer);
    if (imgBuf == NULL || CVPixelBufferGetPixelFormatType(imgBuf) != kCVPixelFormatType_32BGRA ||
        CVPixelBufferGetWidth(imgBuf) != _latestW || CVPixelBufferGetHeight(imgBuf) != _latestH) {
        return;
    }
    if (CVPixelBufferLockBaseAddress(imgBuf, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) {
        return;
    }
    size_t bpr = CVPixelBufferGetBytesPerRow(imgBuf);
    const uint8_t *base = CVPixelBufferGetBaseAddress(imgBuf);
    size_t rowBytes = (size_t)_latestW * 4u;
    if (base != NULL && bpr >= rowBytes) {
        @synchronized (self) {
            // Limit the working set when the horizontal sampler transposes rows.
            size_t band = _horizontal ? 32 * 4 : rowBytes;
            for (size_t start = 0; start < rowBytes; start += band) {
                size_t end = MIN(start + band, rowBytes);
                for (size_t y = 0; y < _latestH; y++) {
                    const uint8_t *src = base + y * bpr;
                    for (size_t o = start; o < end; o += 4u) {
                        uint8_t *dst = _latestRGBA + (_horizontal ? o * _latestH + y * 4 : y * rowBytes + o);
                        dst[0] = src[o + 2u];
                        dst[1] = src[o + 1u];
                        dst[2] = src[o];
                        dst[3] = 255u;
                    }
                }
            }
            _seq++;
        }
    }
    CVPixelBufferUnlockBaseAddress(imgBuf, kCVPixelBufferLock_ReadOnly);
}

- (void)stream:(SCStream *)stream didStopWithError:(NSError *)error {
    (void)stream;
    (void)error;
    @synchronized (self) {
        _failed = true;
    }
}

@end

@interface BloodSnapLongShotPreviewController : NSObject <NSWindowDelegate>
@property (nonatomic, strong) NSPanel *panel;
@property (nonatomic, strong) NSImageView *imageView;
@property (nonatomic, strong) NSTextField *statusLabel;
@property (nonatomic, strong) NSSegmentedControl *axis;
@property (nonatomic, strong) NSButton *clipboardButton, *saveButton, *undoButton, *autoButton;
@property (nonatomic, strong) NSTextField *hint;
@property (nonatomic, strong) id inputMonitor;
@property (nonatomic) BOOL watchingInput;
@end

// Keep only the last bounded preview when finishing. Never decode the full PNG for history.
static NSImage *ls_export_preview;
void *bloodsnap_mac_longshot_take_thumbnail(void) {
    CGImageRef image=[ls_export_preview CGImageForProposedRect:NULL context:nil hints:nil];
    if (image) CGImageRetain(image);
    ls_export_preview=nil;
    return image;
}
static BloodSnapLongShotPreviewController *g_ls_preview = nil;
static BloodSnapLongShotSampler *g_ls_sampler = nil;
static SCStream *g_ls_stream = nil;

double bloodsnap_mac_longshot_window(uint32_t display, double x, double y, double w, double h,
                                double *wx, double *wy, double *ww, double *wh) {
    @autoreleasepool {
        CGRect selection = CGRectMake(x,y,w,h), screen = CGDisplayBounds(display);
        double scale = 1;
        for (NSScreen *s in NSScreen.screens) {
            if ([s.deviceDescription[@"NSScreenNumber"] unsignedIntValue] == display) scale = s.backingScaleFactor;
        }
        NSArray *windows = CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID));
        for (NSDictionary *entry in windows) {
            if ([entry[(id)kCGWindowLayer] integerValue] || [entry[(id)kCGWindowOwnerPID] intValue] == NSProcessInfo.processInfo.processIdentifier) continue;
            CGRect frame;
            if (!CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)entry[(id)kCGWindowBounds], &frame)) continue;
            frame = CGRectIntersection(frame, screen);
            if (!CGRectIntersectsRect(frame, selection)) continue;
            if (CGRectContainsRect(frame, selection)) {
                *wx = frame.origin.x; *wy = frame.origin.y; *ww = frame.size.width; *wh = frame.size.height;
            }
            break;
        }
        return scale;
    }
}

int32_t bloodsnap_mac_longshot_stream_start(
    uint32_t display_id,
    double x,
    double y,
    double w,
    double h,
    uint32_t fps,
    int32_t horizontal
) {
    @autoreleasepool {
        if (w < 16.0 || h < 16.0 || !isfinite(x) || !isfinite(y) || !isfinite(w) || !isfinite(h)) {
            return BLOODSNAP_MAC_ERR_INVALID_ARG;
        }
        if (!CGPreflightScreenCaptureAccess()) {
            return BLOODSNAP_MAC_ERR_NO_PERMISSION;
        }
        bloodsnap_mac_longshot_stream_stop();

        dispatch_semaphore_t sem = dispatch_semaphore_create(0);
        __block SCShareableContent *shareable = nil;
        __block NSError *contentErr = nil;

        [SCShareableContent getShareableContentExcludingDesktopWindows:YES
                                                   onScreenWindowsOnly:NO
                                                     completionHandler:^(SCShareableContent *c, NSError *err) {
            shareable = c;
            contentErr = err;
            dispatch_semaphore_signal(sem);
        }];
        if (dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC)) != 0) {
            return BLOODSNAP_MAC_ERR_TIMEOUT;
        }
        if (shareable == nil || contentErr != nil || shareable.displays.count == 0) {
            return BLOODSNAP_MAC_ERR_FAILED;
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

        if (display_id && targetDisplay.displayID != display_id) return BLOODSNAP_MAC_ERR_FAILED;
        CGRect screen = CGDisplayBounds(targetDisplay.displayID);
        SCWindow *preview = nil;
        if (g_ls_preview.panel) {
            CGWindowID previewID = (CGWindowID)g_ls_preview.panel.windowNumber;
            for (SCWindow *window in shareable.windows) {
                if (window.windowID == previewID) {
                    preview = window;
                    break;
                }
            }
            if (!preview) return BLOODSNAP_MAC_ERR_FAILED;
        }
        SCContentFilter *filter = [[SCContentFilter alloc] initWithDisplay:targetDisplay
                                                         excludingWindows:preview ? @[preview] : @[]];
        SCStreamConfiguration *cfg = [[SCStreamConfiguration alloc] init];
        double scale = filter.pointPixelScale;
        if (!isfinite(scale) || scale <= 0 || w * scale > 16384 || h * scale > 16384) {
            return BLOODSNAP_MAC_ERR_INVALID_ARG;
        }
        size_t pxW = (size_t)llround(w * scale);
        size_t pxH = (size_t)llround(h * scale);
        if (pxW < 16) pxW = 16;
        if (pxH < 16) pxH = 16;
        if (pxW * pxH * 4u > BLOODSNAP_MAC_MAX_BUF_BYTES) return BLOODSNAP_MAC_ERR_INVALID_ARG;
        cfg.sourceRect = CGRectMake(x - screen.origin.x, y - screen.origin.y, w, h);
        cfg.width = pxW;
        cfg.height = pxH;
        cfg.pixelFormat = kCVPixelFormatType_32BGRA;
        cfg.queueDepth = 3;
        cfg.showsCursor = NO;
        uint32_t clampedFps = (fps < 5u) ? 5u : ((fps > 60u) ? 60u : fps);
        cfg.minimumFrameInterval = CMTimeMake(1, (int32_t)clampedFps);

        BloodSnapLongShotSampler *sampler = [[BloodSnapLongShotSampler alloc] initWithWidth:(uint32_t)pxW height:(uint32_t)pxH];
        if (!sampler) return BLOODSNAP_MAC_ERR_FAILED;
        sampler->_horizontal = horizontal != 0;
        g_ls_preview.axis.selectedSegment = horizontal ? 1 : 0;
        dispatch_queue_t queue = dispatch_queue_create("local.bloodsnap.longshot.sampler", DISPATCH_QUEUE_SERIAL);
        SCStream *stream = [[SCStream alloc] initWithFilter:filter configuration:cfg delegate:sampler];
        NSError *addErr = nil;
        if (![stream addStreamOutput:sampler type:SCStreamOutputTypeScreen sampleHandlerQueue:queue error:&addErr]) {
            return BLOODSNAP_MAC_ERR_FAILED;
        }

        __block NSError *startErr = nil;
        dispatch_semaphore_t startSem = dispatch_semaphore_create(0);
        [stream startCaptureWithCompletionHandler:^(NSError *err) {
            startErr = err;
            dispatch_semaphore_signal(startSem);
        }];
        bool timedOut = dispatch_semaphore_wait(startSem, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC)) != 0;
        if (timedOut || startErr != nil) {
            [stream removeStreamOutput:sampler type:SCStreamOutputTypeScreen error:NULL];
            if (timedOut) [stream stopCaptureWithCompletionHandler:nil];
            return timedOut ? BLOODSNAP_MAC_ERR_TIMEOUT : BLOODSNAP_MAC_ERR_FAILED;
        }

        g_ls_stream = stream;
        g_ls_sampler = sampler;
        return BLOODSNAP_MAC_OK;
    }
}

int32_t bloodsnap_mac_longshot_stream_poll_frame(
    uint32_t *out_w,
    uint32_t *out_h,
    uint64_t *out_seq,
    uint64_t *out_token,
    uint64_t *out_len
) {
    if (out_w == NULL || out_h == NULL || out_seq == NULL || out_token == NULL || out_len == NULL) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    *out_w = 0u;
    *out_h = 0u;
    *out_seq = 0u;
    *out_token = 0u;
    *out_len = 0u;

    BloodSnapLongShotSampler *sampler = g_ls_sampler;
    if (sampler == nil) {
        return BLOODSNAP_MAC_ERR_NOT_FOUND;
    }

    @synchronized (sampler) {
        if (sampler->_failed) return BLOODSNAP_MAC_ERR_FAILED;
        if (sampler->_seq == sampler->_lastPolledSeq) return BLOODSNAP_MAC_ERR_NOT_FOUND;
        int32_t rc = bloodsnap_mac_buf_store_bytes(sampler->_latestRGBA, sampler->_latestLen, out_token, out_len);
        if (rc != BLOODSNAP_MAC_OK) return rc;
        sampler->_lastPolledSeq = sampler->_seq;
        *out_w = sampler->_horizontal ? sampler->_latestH : sampler->_latestW;
        *out_h = sampler->_horizontal ? sampler->_latestW : sampler->_latestH;
        *out_seq = sampler->_seq;
    }
    return BLOODSNAP_MAC_OK;
}

void bloodsnap_mac_longshot_stream_stop(void) {
    @autoreleasepool {
        BloodSnapLongShotSampler *sampler = g_ls_sampler;
        SCStream *stream = g_ls_stream;
        g_ls_sampler = nil;
        g_ls_stream = nil;
        if (stream != nil) {
            [stream removeStreamOutput:sampler type:SCStreamOutputTypeScreen error:NULL];
            @synchronized (sampler) {
                if (sampler->_failed) return;
            }
            dispatch_semaphore_t sem = dispatch_semaphore_create(0);
            [stream stopCaptureWithCompletionHandler:^(NSError *err) {
                (void)err;
                dispatch_semaphore_signal(sem);
            }];
            (void)dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 1 * NSEC_PER_SEC));
        }
    }
}

/* ---- 60Hz CGEvent synthetic scroll with scrollCount tagging + input idle clock ---- */

static const int64_t BLOODSNAP_SYNTHETIC_SCROLL_MAGIC = 0x42534E50LL; /* 'BSNP' */

int32_t bloodsnap_mac_post_synthetic_scroll(
    double screen_x,
    double screen_y,
    int32_t delta_y,
    int32_t delta_x,
    uint32_t scroll_count
) {
    if (!isfinite(screen_x) || !isfinite(screen_y)) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    CGEventRef ev = CGEventCreateScrollWheelEvent(
        NULL,
        kCGScrollEventUnitPixel,
        2,
        delta_y,
        delta_x
    );
    if (ev == NULL) {
        return BLOODSNAP_MAC_ERR_FAILED;
    }
    CGEventSetLocation(ev, CGPointMake(screen_x, screen_y));
    CGEventSetIntegerValueField(ev, kCGEventSourceUserData, BLOODSNAP_SYNTHETIC_SCROLL_MAGIC);
    /* Tag scrollCount for Mos / smooth-scroller compatibility */
    CGEventSetIntegerValueField(ev, kCGScrollWheelEventScrollCount, (int64_t)(scroll_count > 0u ? scroll_count : 1u));
    CGEventPost(kCGHIDEventTap, ev);
    CFRelease(ev);
    return BLOODSNAP_MAC_OK;
}

double bloodsnap_mac_seconds_since_user_input(void) {
    double sWheel = CGEventSourceSecondsSinceLastEventType(kCGEventSourceStateHIDSystemState, kCGEventScrollWheel);
    double sKey   = CGEventSourceSecondsSinceLastEventType(kCGEventSourceStateHIDSystemState, kCGEventKeyDown);
    double sDrag  = CGEventSourceSecondsSinceLastEventType(kCGEventSourceStateHIDSystemState, kCGEventLeftMouseDragged);
    double best = sWheel;
    if (sKey < best) best = sKey;
    if (sDrag < best) best = sDrag;
    return best;
}

/* ---- Live Floating LongShot Preview NSPanel ---- */

@protocol BloodSnapLongshotExport
+ (BOOL)chooseFile;
+ (NSFileHandle *)rawFile;
+ (void)ioError:(int)error;
@end
// The standalone sampler can run without the application window module.
static BOOL ls_save_pending;
static Class<BloodSnapLongshotExport> ls_exporter(void) {
    return NSClassFromString(@"BloodSnapLongshotExporter");
}
@implementation BloodSnapLongShotPreviewController

- (void)onAxis:(NSSegmentedControl *)sender {
    if (!g_ls_sampler || sender.selectedSegment == g_ls_sampler->_horizontal) return;
    bloodsnap_mac_event_push(BLOODSNAP_EVENT_LONGSHOT_AXIS, sender.selectedSegment, 0, 0, 0, 0, 0);
}
- (void)onAuto:(id)sender {
    (void)sender;
    self.watchingInput = YES;
    bloodsnap_mac_event_push(BLOODSNAP_EVENT_LONGSHOT_AUTO, 0, 0, 0, 0, 0, 0);
}
- (void)onManual:(id)sender {
    (void)sender;
    self.watchingInput = NO;
    bloodsnap_mac_event_push(BLOODSNAP_EVENT_LONGSHOT_MANUAL, 0, 0, 0, 0, 0, 0);
}
- (void)onUndo:(id)sender { (void)sender; bloodsnap_mac_event_push(BLOODSNAP_EVENT_LONGSHOT_UNDO, 0, 0, 0, 0, 0, 0); }
- (void)onCopy:(id)sender { (void)sender; bloodsnap_mac_event_push(BLOODSNAP_EVENT_LONGSHOT_COPY, 0, 0, 0, 0, 0, 0); }
- (void)onSave:(id)sender {
    (void)sender;
    ls_save_pending = bloodsnap_mac_event_push(BLOODSNAP_EVENT_LONGSHOT_SAVE, 0, 0, 0, 0, 0, 0) == BLOODSNAP_MAC_OK;
}
- (void)onStop:(id)sender { (void)sender; bloodsnap_mac_event_push(BLOODSNAP_EVENT_LONGSHOT_STOP, 0, 0, 0, 0, 0, 0); }

- (void)windowWillClose:(NSNotification *)notification {
    (void)notification;
    self.panel.delegate = nil;
    self.imageView.image = nil;
    self.panel = nil;
    bloodsnap_mac_event_push(BLOODSNAP_EVENT_LONGSHOT_STOP, 0, 0, 0, 0, 0, 0);
}

@end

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

int32_t bloodsnap_mac_longshot_preview_show(double anchor_x, double anchor_y) {
    @autoreleasepool {
        if (NSApp == nil) {
            return BLOODSNAP_MAC_ERR_NO_APP;
        }
        bloodsnap_mac_longshot_preview_close();

        BloodSnapLongShotPreviewController *ctrl = [[BloodSnapLongShotPreviewController alloc] init];
        CGFloat panelW = 310.0;
        CGFloat panelH = 480.0;
        NSScreen *screen = NSScreen.mainScreen;
        NSPoint center = NSMakePoint(anchor_x, CGRectGetHeight(CGDisplayBounds(CGMainDisplayID())) - anchor_y);
        for (NSScreen *candidate in NSScreen.screens) {
            if (NSPointInRect(center, candidate.frame)) { screen = candidate; break; }
        }
        NSRect vis = screen ? screen.visibleFrame : NSMakeRect(0, 0, 1440, 900);
        panelH = MIN(panelH, MAX(240, vis.size.height - 52));
        CGFloat px = center.x > NSMidX(vis) ? NSMinX(vis) + 24 : NSMaxX(vis) - panelW - 24;
        CGFloat py = NSMidY(vis) - panelH * 0.5;
        if (px < NSMinX(vis) + 8.0) px = NSMinX(vis) + 8.0;
        if (px + panelW > NSMaxX(vis) - 8.0) px = NSMaxX(vis) - panelW - 8.0;
        if (py < NSMinY(vis) + 8.0) py = NSMinY(vis) + 8.0;

        NSPanel *panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(px, py, panelW, panelH)
                                                    styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskNonactivatingPanel)
                                                      backing:NSBackingStoreBuffered
                                                        defer:NO];
        panel.title = bloodsnap_ui(@"长截图", @"長截圖", @"Scrolling capture");
        panel.releasedWhenClosed = NO;
        panel.level = NSFloatingWindowLevel;
        panel.floatingPanel = YES;
        panel.hidesOnDeactivate = NO;
        panel.delegate = ctrl;
        panel.movableByWindowBackground = YES;
        panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;

        NSView *root = panel.contentView;
        NSTextField *status = [NSTextField labelWithString:bloodsnap_ui(@"滚动以拼接", @"捲動以拼接", @"Scroll to stitch")];
        status.frame = NSMakeRect(12, panelH - 32, panelW - 24, 20);
        status.font = [NSFont monospacedDigitSystemFontOfSize:14.0 weight:NSFontWeightSemibold];
        status.alignment = NSTextAlignmentCenter;
        ctrl.hint = [NSTextField labelWithString:bloodsnap_ui(@"自动滚动时可随时手动接管", @"自動捲動時可隨時手動接管", @"Scroll manually at any time to take over")];
        ctrl.hint.frame = NSMakeRect(10, panelH - 53, panelW - 20, 18);
        ctrl.hint.font = [NSFont systemFontOfSize:11];
        ctrl.hint.textColor = NSColor.secondaryLabelColor;
        ctrl.hint.alignment = NSTextAlignmentCenter;
        [root addSubview:ctrl.hint];
        status.accessibilityLabel = panel.title;
        [root addSubview:status];

        ctrl.axis = [NSSegmentedControl segmentedControlWithLabels:@[bloodsnap_ui(@"纵向", @"縱向", @"Vertical"), bloodsnap_ui(@"横向", @"橫向", @"Horizontal")] trackingMode:NSSegmentSwitchTrackingSelectOne target:ctrl action:@selector(onAxis:)];
        ctrl.axis.frame = NSMakeRect(12, 74, panelW - 24, 26);
        ctrl.axis.toolTip = bloodsnap_ui(@"切换方向会重新开始拼接", @"切換方向會重新開始拼接", @"Switching direction restarts capture");
        [root addSubview:ctrl.axis];
        ctrl.inputMonitor = [NSEvent addGlobalMonitorForEventsMatchingMask:NSEventMaskScrollWheel | NSEventMaskLeftMouseDragged handler:^(NSEvent *event) {
            if (!g_ls_preview.watchingInput) return;
            if (!event.CGEvent || CGEventGetIntegerValueField(event.CGEvent, kCGEventSourceUserData) != BLOODSNAP_SYNTHETIC_SCROLL_MAGIC)
                [g_ls_preview onManual:nil];
        }];
        NSImageView *iv = [[NSImageView alloc] initWithFrame:NSMakeRect(12, 108, panelW - 24, panelH - 170)];
        iv.imageScaling = NSImageScaleProportionallyUpOrDown;
        iv.wantsLayer = YES;
        iv.layer.cornerRadius = 8.0;
        iv.layer.masksToBounds = YES;
        iv.layer.backgroundColor = NSColor.underPageBackgroundColor.CGColor;
        iv.layer.borderWidth = 1.0;
        iv.layer.borderColor = [NSColor separatorColor].CGColor;
        iv.accessibilityLabel = bloodsnap_ui(@"拼接预览", @"拼接預覽", @"Stitched preview");
        [root addSubview:iv];

        ctrl.autoButton = ls_make_button(bloodsnap_ui(@"自动", @"自動", @"Auto"), @selector(onAuto:), ctrl, NSMakeRect(12, 42, 68, 26));
        ctrl.undoButton = ls_make_button(bloodsnap_ui(@"撤销", @"復原", @"Undo"), @selector(onUndo:), ctrl, NSMakeRect(158, 42, 68, 26));
        ctrl.clipboardButton = ls_make_button(bloodsnap_ui(@"复制", @"複製", @"Copy"), @selector(onCopy:), ctrl, NSMakeRect(12, 10, 140, 28));
        ctrl.saveButton = ls_make_button(bloodsnap_ui(@"保存", @"儲存", @"Save"), @selector(onSave:), ctrl, NSMakeRect(158, 10, 140, 28));
        ctrl.clipboardButton.bezelColor = NSColor.controlAccentColor;
        for (NSButton *button in @[ctrl.autoButton,ctrl.undoButton,ctrl.clipboardButton,ctrl.saveButton]) {
            button.enabled = NO;
            [root addSubview:button];
        }
        [root addSubview:ls_make_button(bloodsnap_ui(@"手动", @"手動", @"Manual"), @selector(onManual:), ctrl, NSMakeRect(84, 42, 70, 26))];
        [root addSubview:ls_make_button(bloodsnap_ui(@"停止", @"停止", @"Stop"), @selector(onStop:), ctrl, NSMakeRect(230, 42, 68, 26))];

        ctrl.panel = panel;
        ctrl.imageView = iv;
        ctrl.statusLabel = status;
        ls_export_preview=nil;
        ls_save_pending=NO;
        g_ls_preview = ctrl;
        [panel orderFrontRegardless];
        return BLOODSNAP_MAC_OK;
    }
}

int32_t bloodsnap_mac_longshot_preview_update(
    const uint8_t *rgba,
    uint64_t len,
    uint32_t w,
    uint32_t h,
    const uint8_t *status_utf8,
    uint64_t status_len
) {
    @autoreleasepool {
        BloodSnapLongShotPreviewController *ctrl = g_ls_preview;
        if (ctrl == nil || ctrl.panel == nil) {
            return BLOODSNAP_MAC_ERR_NOT_FOUND;
        }
        NSString *statusText = ls_copy_utf8(status_utf8, status_len);
        if (statusText.length > 0) {
            ctrl.statusLabel.stringValue = statusText;
            BOOL paused = ![statusText hasSuffix:@" px"];
            ctrl.statusLabel.textColor = paused ? NSColor.systemOrangeColor : NSColor.labelColor;
            ctrl.autoButton.enabled = !paused;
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
                ctrl.clipboardButton.enabled = ctrl.saveButton.enabled = YES;
                ctrl.imageView.image = [[NSImage alloc] initWithCGImage:cg size:NSMakeSize(w, h)];
                CGImageRelease(cg);
            }
        }
        return BLOODSNAP_MAC_OK;
    }
}

void bloodsnap_mac_longshot_preview_close(void) {
    @autoreleasepool {
        BloodSnapLongShotPreviewController *ctrl = g_ls_preview;
        g_ls_preview = nil;
        if (ctrl.inputMonitor) [NSEvent removeMonitor:ctrl.inputMonitor];
        if (ctrl != nil && ctrl.panel != nil) {
            ctrl.panel.delegate = nil;
            ls_export_preview=ctrl.imageView.image;
            ctrl.imageView.image = nil;
            [ctrl.panel orderOut:nil];
            [ctrl.panel close];
            ctrl.panel = nil;
        }
    }
}

#include "longshot_store.h"
