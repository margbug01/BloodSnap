/* macOS app shell, menu-bar status item, Carbon global hotkeys, thread-safe
 * event inbox ring buffer, token-handle byte-buffer store, ToastHUD, and
 * system helpers for BloodSnap (ARC only).
 */
#include "bridge.h"
#import "legacy_storage.h"
#import "save_location.h"

#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>
#import "capture_mark.h"
#import "shortcuts.h"
#import "update_check.h"
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <QuartzCore/QuartzCore.h>
#import <Security/Security.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#if !__has_feature(objc_arc)
#error "mac_app.m must be compiled with -fobjc-arc"
#endif

/* ---- Shared UTF-8 copy helper ---- */

static NSString *bloodsnap_copy_utf8(const uint8_t *ptr, uint64_t len, uint64_t max_len, bool allow_empty) {
    if (len == 0) {
        return allow_empty ? @"" : nil;
    }
    if (ptr == NULL || len > max_len || len > (uint64_t)SIZE_MAX || len > (uint64_t)NSUIntegerMax) {
        return nil;
    }
    if (memchr(ptr, 0, (size_t)len) != NULL) {
        return nil;
    }
    return [[NSString alloc] initWithBytes:ptr length:(NSUInteger)len encoding:NSUTF8StringEncoding];
}

static bool bloodsnap_has_ascii_iprefix(const uint8_t *ptr, size_t len, const char *prefix_lower, size_t plen) {
    if (len < plen) return false;
    for (size_t i = 0; i < plen; i++) {
        uint8_t b = ptr[i];
        if (b >= (uint8_t)'A' && b <= (uint8_t)'Z') {
            b = (uint8_t)(b + 32u);
        }
        if (b != (uint8_t)prefix_lower[i]) return false;
    }
    return true;
}

/* ---- Version and environment probes ---- */

uint32_t bloodsnap_mac_abi_version(void) {
    return 1u;
}

double bloodsnap_mac_main_screen_scale(void) {
    @autoreleasepool {
        NSScreen *screen = [NSScreen mainScreen];
        if (screen == nil) {
            return 2.0;
        }
        double s = (double)screen.backingScaleFactor;
        return (s >= 1.0) ? s : 2.0;
    }
}

int32_t bloodsnap_mac_has_screen_capture_permission(void) {
    return CGPreflightScreenCaptureAccess() ? 1 : 0;
}

int32_t bloodsnap_mac_has_tcc_cdhash(void) {
    @autoreleasepool {
        SecCodeRef code = NULL;
        SecStaticCodeRef static_code = NULL;
        CFDictionaryRef info = NULL;
        int32_t has_hash = 0;

        if (SecCodeCopySelf(kSecCSDefaultFlags, &code) == errSecSuccess && code != NULL) {
            if (SecCodeCopyStaticCode(code, kSecCSDefaultFlags, &static_code) == errSecSuccess && static_code != NULL) {
                if (SecCodeCopySigningInformation(static_code, kSecCSSigningInformation, &info) == errSecSuccess && info != NULL) {
                    NSDictionary *dict = (__bridge NSDictionary *)info;
                    id unique = dict[(__bridge NSString *)kSecCodeInfoUnique];
                    if ([unique isKindOfClass:[NSData class]] && ((NSData *)unique).length > 0) {
                        has_hash = 1;
                    }
                    CFRelease(info);
                }
                CFRelease(static_code);
            }
            CFRelease(code);
        }
        return has_hash;
    }
}

/* ---- Token-handle byte-buffer store ---- */

#define BLOODSNAP_BUF_SLOT_CAP 256
#define BLOODSNAP_BUF_MMAP_THRESHOLD ((size_t)262144u) /* 256 KiB */

typedef struct {
    uint64_t token;
    uint8_t *data;
    size_t len;
    bool is_mmap;
} bloodsnap_buf_slot_t;

static pthread_mutex_t g_buf_mu = PTHREAD_MUTEX_INITIALIZER;
static bloodsnap_buf_slot_t g_buf_slots[BLOODSNAP_BUF_SLOT_CAP];
static uint64_t g_next_buf_token = 1u;

int32_t bloodsnap_mac_buf_store_bytes(
    const void *data,
    uint64_t len,
    uint64_t *out_token,
    uint64_t *out_len
) {
    if (out_token == NULL || out_len == NULL || out_token == out_len) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    *out_token = 0u;
    *out_len = 0u;
    if (len == 0u) {
        return BLOODSNAP_MAC_OK;
    }
    if (data == NULL || len > BLOODSNAP_MAC_MAX_BUF_BYTES || len > (uint64_t)SIZE_MAX) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }

    size_t n = (size_t)len;
    bool is_mmap = false;
    uint8_t *copy = NULL;
    if (n >= BLOODSNAP_BUF_MMAP_THRESHOLD) {
        void *mapped = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (mapped != MAP_FAILED) {
            copy = (uint8_t *)mapped;
            is_mmap = true;
        }
    }
    if (copy == NULL) {
        copy = (uint8_t *)malloc(n);
    }
    if (copy == NULL) {
        return BLOODSNAP_MAC_ERR_FAILED;
    }
    memcpy(copy, data, n);

    uint64_t tok = 0u;
    bool stored = false;
    pthread_mutex_lock(&g_buf_mu);
    for (int i = 0; i < BLOODSNAP_BUF_SLOT_CAP; i++) {
        if (g_buf_slots[i].token == 0u) {
            tok = g_next_buf_token++;
            if (g_next_buf_token == 0u) {
                g_next_buf_token = 1u;
            }
            g_buf_slots[i].token = tok;
            g_buf_slots[i].data = copy;
            g_buf_slots[i].len = n;
            g_buf_slots[i].is_mmap = is_mmap;
            stored = true;
            break;
        }
    }
    pthread_mutex_unlock(&g_buf_mu);

    if (!stored) {
        if (is_mmap) {
            (void)munmap(copy, n);
        } else {
            free(copy);
        }
        return BLOODSNAP_MAC_ERR_FAILED;
    }
    *out_token = tok;
    *out_len = len;
    return BLOODSNAP_MAC_OK;
}

uint64_t bloodsnap_mac_buf_copy(uint64_t token, uint8_t *out, uint64_t out_cap) {
    if (token == 0u || out == NULL || out_cap == 0u) {
        return 0u;
    }
    uint64_t written = 0u;
    pthread_mutex_lock(&g_buf_mu);
    for (int i = 0; i < BLOODSNAP_BUF_SLOT_CAP; i++) {
        if (g_buf_slots[i].token == token) {
            if (g_buf_slots[i].data != NULL && (uint64_t)g_buf_slots[i].len <= out_cap) {
                memcpy(out, g_buf_slots[i].data, g_buf_slots[i].len);
                written = (uint64_t)g_buf_slots[i].len;
            }
            break;
        }
    }
    pthread_mutex_unlock(&g_buf_mu);
    return written;
}

void bloodsnap_mac_buf_free(uint64_t token) {
    if (token == 0u) {
        return;
    }
    uint8_t *to_free = NULL;
    size_t to_len = 0;
    bool to_is_mmap = false;
    pthread_mutex_lock(&g_buf_mu);
    for (int i = 0; i < BLOODSNAP_BUF_SLOT_CAP; i++) {
        if (g_buf_slots[i].token == token) {
            to_free = g_buf_slots[i].data;
            to_len = g_buf_slots[i].len;
            to_is_mmap = g_buf_slots[i].is_mmap;
            g_buf_slots[i].token = 0u;
            g_buf_slots[i].data = NULL;
            g_buf_slots[i].len = 0;
            g_buf_slots[i].is_mmap = false;
            break;
        }
    }
    pthread_mutex_unlock(&g_buf_mu);
    if (to_free != NULL) {
        if (to_is_mmap) {
            (void)munmap(to_free, to_len);
        } else {
            free(to_free);
        }
    }
}

/* ---- Thread-safe event inbox ring buffer ---- */

#define BLOODSNAP_EVENT_RING_CAP 256u

typedef struct {
    uint32_t kind;
    int64_t param1;
    int64_t param2;
    int64_t param3;
    int64_t param4;
    uint64_t token;
    uint64_t len;
} bloodsnap_event_entry_t;

static pthread_mutex_t g_event_mu = PTHREAD_MUTEX_INITIALIZER;
static bloodsnap_event_entry_t g_event_ring[BLOODSNAP_EVENT_RING_CAP];
static uint32_t g_event_head = 0u;
static uint32_t g_event_count = 0u;
static atomic_bool g_app_wake_pending = false;

static void bloodsnap_wake_app_runloop(void) {
    if (NSApp == nil) return;
    bool expected = false;
    if (!atomic_compare_exchange_strong(&g_app_wake_pending, &expected, true)) {
        return;
    }
    NSEvent *wake = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                       location:NSZeroPoint
                                  modifierFlags:0
                                      timestamp:0
                                   windowNumber:0
                                        context:nil
                                        subtype:0x4D59
                                          data1:0
                                          data2:0];
    if (wake != nil) {
        [NSApp postEvent:wake atStart:NO];
    } else {
        atomic_store(&g_app_wake_pending, false);
    }
}

static bool bloodsnap_event_has_pending(void) {
    pthread_mutex_lock(&g_event_mu);
    bool non_empty = (g_event_count > 0u);
    pthread_mutex_unlock(&g_event_mu);
    return non_empty;
}

int32_t bloodsnap_mac_event_push(
    uint32_t kind,
    int64_t param1,
    int64_t param2,
    int64_t param3,
    int64_t param4,
    uint64_t token,
    uint64_t len
) {
    if (kind == BLOODSNAP_EVENT_NONE) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    uint64_t dropped_token = 0u;
    pthread_mutex_lock(&g_event_mu);
    if (g_event_count == BLOODSNAP_EVENT_RING_CAP) {
        dropped_token = g_event_ring[g_event_head].token;
        g_event_head = (g_event_head + 1u) % BLOODSNAP_EVENT_RING_CAP;
        g_event_count--;
    }
    uint32_t tail = (g_event_head + g_event_count) % BLOODSNAP_EVENT_RING_CAP;
    g_event_ring[tail].kind = kind;
    g_event_ring[tail].param1 = param1;
    g_event_ring[tail].param2 = param2;
    g_event_ring[tail].param3 = param3;
    g_event_ring[tail].param4 = param4;
    g_event_ring[tail].token = token;
    g_event_ring[tail].len = len;
    g_event_count++;
    pthread_mutex_unlock(&g_event_mu);

    if (dropped_token != 0u) {
        bloodsnap_mac_buf_free(dropped_token);
    }
    bloodsnap_wake_app_runloop();
    return BLOODSNAP_MAC_OK;
}

int32_t bloodsnap_mac_event_push_bytes(
    uint32_t kind,
    int64_t param1,
    int64_t param2,
    int64_t param3,
    int64_t param4,
    const uint8_t *payload,
    uint64_t payload_len
) {
    if (kind == BLOODSNAP_EVENT_NONE) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    uint64_t tok = 0u;
    uint64_t out_len = 0u;
    if (payload_len > 0u) {
        int32_t rc = bloodsnap_mac_buf_store_bytes(payload, payload_len, &tok, &out_len);
        if (rc != BLOODSNAP_MAC_OK) {
            return rc;
        }
    }
    int32_t rc = bloodsnap_mac_event_push(kind, param1, param2, param3, param4, tok, out_len);
    if (rc != BLOODSNAP_MAC_OK && tok != 0u) {
        bloodsnap_mac_buf_free(tok);
    }
    return rc;
}

int32_t bloodsnap_mac_poll_event(
    uint32_t *out_kind,
    int64_t *out_param1,
    int64_t *out_param2,
    int64_t *out_param3,
    int64_t *out_param4,
    uint64_t *out_token,
    uint64_t *out_len
) {
    if (out_kind == NULL || out_param1 == NULL || out_param2 == NULL ||
        out_param3 == NULL || out_param4 == NULL || out_token == NULL || out_len == NULL) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    *out_kind = BLOODSNAP_EVENT_NONE;
    *out_param1 = 0;
    *out_param2 = 0;
    *out_param3 = 0;
    *out_param4 = 0;
    *out_token = 0u;
    *out_len = 0u;

    int32_t has = 0;
    pthread_mutex_lock(&g_event_mu);
    if (g_event_count > 0u) {
        bloodsnap_event_entry_t ev = g_event_ring[g_event_head];
        g_event_head = (g_event_head + 1u) % BLOODSNAP_EVENT_RING_CAP;
        g_event_count--;
        *out_kind = ev.kind;
        *out_param1 = ev.param1;
        *out_param2 = ev.param2;
        *out_param3 = ev.param3;
        *out_param4 = ev.param4;
        *out_token = ev.token;
        *out_len = ev.len;
        has = 1;
    }
    pthread_mutex_unlock(&g_event_mu);
    return has;
}

void bloodsnap_mac_event_clear(void) {
    uint64_t tokens[BLOODSNAP_EVENT_RING_CAP];
    uint32_t n_tok = 0u;
    pthread_mutex_lock(&g_event_mu);
    for (uint32_t i = 0u; i < g_event_count; i++) {
        uint32_t idx = (g_event_head + i) % BLOODSNAP_EVENT_RING_CAP;
        if (g_event_ring[idx].token != 0u) {
            tokens[n_tok++] = g_event_ring[idx].token;
        }
    }
    g_event_head = 0u;
    g_event_count = 0u;
    pthread_mutex_unlock(&g_event_mu);

    for (uint32_t i = 0u; i < n_tok; i++) {
        bloodsnap_mac_buf_free(tokens[i]);
    }
}

/* ---- Menu-Bar Status Item & App Shell ---- */

#import "capture_session.h"

@interface BloodSnapCountdown : NSView
@property (strong) NSPanel *panel;
@property (strong) NSTimer *timer;
@property (strong) id localMonitor;
@property (strong) id globalMonitor;
@property NSTimeInterval deadline;
@property NSInteger seconds;
@end

@implementation BloodSnapCountdown
- (BOOL)isFlipped { return YES; }
- (void)cancel {
    [_timer invalidate];
    _timer = nil;
    if (_localMonitor) [NSEvent removeMonitor:_localMonitor];
    if (_globalMonitor) [NSEvent removeMonitor:_globalMonitor];
    _localMonitor = nil;
    _globalMonitor = nil;
    [_panel orderOut:nil];
    _panel.contentView = nil;
    _panel = nil;
}
- (void)fire {
    if (!_panel) return;
    [self cancel];
    [CATransaction flush];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 50 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
        bloodsnap_mac_event_push(BLOODSNAP_EVENT_MENU_CAPTURE_AREA, 0, 0, 0, 0, 0, 0);
    });
}
- (void)rightMouseDown:(__unused NSEvent *)event { [self cancel]; }
- (void)mouseDown:(NSEvent *)event {
    NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
    if (NSPointInRect(pt, NSMakeRect(217,10,24,24))) [self cancel];
    else if (NSPointInRect(pt, NSMakeRect(143,9,68,26))) [self fire];
    else [self.window performWindowDragWithEvent:event];
}
- (BOOL)acceptsFirstMouse:(__unused NSEvent *)event { return YES; }
- (void)drawRect:(__unused NSRect)dirty {
    double remaining = MAX(0, _deadline - CACurrentMediaTime());
    [[NSColor colorWithWhite:0.11 alpha:0.97] setFill];
    [[NSBezierPath bezierPathWithRoundedRect:self.bounds xRadius:22 yRadius:22] fill];
    NSBezierPath *ring = [NSBezierPath bezierPath];
    [ring appendBezierPathWithArcWithCenter:NSMakePoint(23,22) radius:11.5 startAngle:-90 endAngle:-90+360*remaining/_seconds];
    ring.lineWidth = 2.5;
    ring.lineCapStyle = NSLineCapStyleRound;
    [NSColor.systemBlueColor set];
    [ring stroke];
    [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(143,9,68,26) xRadius:13 yRadius:13] fill];
    [[NSColor colorWithWhite:1 alpha:0.2] setFill];
    NSRectFill(NSMakeRect(134,13,1,18));
    void (^label)(NSString *, CGFloat, CGFloat, NSFontWeight) = ^(NSString *text, CGFloat x, CGFloat size, NSFontWeight weight) {
        NSDictionary *attrs = @{NSFontAttributeName:[NSFont monospacedDigitSystemFontOfSize:size weight:weight], NSForegroundColorAttributeName:NSColor.whiteColor};
        NSSize s = [text sizeWithAttributes:attrs];
        [text drawAtPoint:NSMakePoint(round(x-s.width/2),round(22-s.height/2)) withAttributes:attrs];
    };
    label(@((int)ceil(remaining)).stringValue,23,remaining>9 ? 10.5 : 12.5,NSFontWeightBold);
    label(@"即将冻结画面",84,12.5,NSFontWeightMedium);
    label(@"立即冻结",177,11.5,NSFontWeightSemibold);
    label(@"×",229,17,NSFontWeightMedium);
}
- (void)start:(NSInteger)seconds {
    [self cancel];
    bloodsnap_mac_overlay_close();
    _seconds = seconds;
    _deadline = CACurrentMediaTime() + seconds;
    NSRect vf = NSScreen.mainScreen.visibleFrame;
    for (NSScreen *s in NSScreen.screens) if (NSPointInRect(NSEvent.mouseLocation, s.frame)) vf = s.visibleFrame;
    NSRect frame = NSMakeRect(round(NSMidX(vf)-125),NSMaxY(vf)-60,250,44);
    _panel = [[NSPanel alloc] initWithContentRect:frame styleMask:NSWindowStyleMaskNonactivatingPanel | NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
    _panel.opaque = NO;
    _panel.backgroundColor = NSColor.clearColor;
    _panel.level = NSScreenSaverWindowLevel;
    _panel.hidesOnDeactivate = NO;
    _panel.animationBehavior = NSWindowAnimationBehaviorNone;
    _panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
    _panel.contentView = self;
    [_panel orderFrontRegardless];
    __weak BloodSnapCountdown *weakSelf = self;
    _localMonitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown handler:^NSEvent *(NSEvent *e) {
        if (e.keyCode != 53) return e;
        [weakSelf cancel];
        return nil;
    }];
    _globalMonitor = [NSEvent addGlobalMonitorForEventsMatchingMask:NSEventMaskKeyDown handler:^(NSEvent *e) {
        if (e.keyCode == 53) [weakSelf cancel];
    }];
    _timer = [NSTimer timerWithTimeInterval:1.0/30 repeats:YES block:^(__unused NSTimer *timer) {
        BloodSnapCountdown *view = weakSelf;
        if (CACurrentMediaTime() >= view.deadline) [view fire];
        else view.needsDisplay = YES;
    }];
    [NSRunLoop.mainRunLoop addTimer:_timer forMode:NSRunLoopCommonModes];
}
@end

@interface BloodSnapStatusMenuTarget : NSObject <NSMenuDelegate>
@property (weak) NSMenuItem *restorePins;
@property (strong) BloodSnapCountdown *countdown;
- (void)onCaptureArea:(id)sender;
- (void)onCaptureFull:(id)sender;
- (void)onLongShot:(id)sender;
- (void)onPinClipboard:(id)sender;
- (void)onCaptureOcr:(id)sender;
- (void)onQuit:(id)sender;
@end

#import "launcher.h"
@implementation BloodSnapStatusMenuTarget
- (void)onLauncher:(id)sender { bloodsnap_launcher_show(self); }
- (void)menuNeedsUpdate:(__unused NSMenu *)menu {
    self.restorePins.hidden=!bloodsnap_has_click_through_pins();
    self.restorePins.title=bloodsnap_ui(@"恢复贴图交互",@"恢復貼圖互動",@"Turn Off Click Through for Pins");
}
- (void)restorePins:(__unused id)sender { bloodsnap_restore_pin_interaction(); }
- (void)onDelay:(NSMenuItem *)sender {
    if (!_countdown) _countdown = [[BloodSnapCountdown alloc] initWithFrame:NSMakeRect(0,0,250,44)];
    if (_countdown.panel && (!sender || sender.tag == 3)) [_countdown cancel];
    else [_countdown start:sender.tag ?: 3];
}
- (void)onRepeat:(__unused id)sender {
    [_countdown cancel];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 100 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{ bloodsnap_repeat_last_capture(); });
}
- (void)onCaptureArea:(__unused id)sender {
    [_countdown cancel];
    (void)bloodsnap_mac_event_push(BLOODSNAP_EVENT_MENU_CAPTURE_AREA, 0, 0, 0, 0, 0u, 0u);
}
- (void)onCaptureFull:(__unused id)sender {
    [_countdown cancel];
    (void)bloodsnap_mac_event_push(BLOODSNAP_EVENT_MENU_CAPTURE_FULL, 0, 0, 0, 0, 0u, 0u);
}
- (void)onLongShot:(__unused id)sender {
    (void)bloodsnap_mac_event_push(BLOODSNAP_EVENT_MENU_LONG_SHOT, 0, 0, 0, 0, 0u, 0u);
}
- (void)onPinClipboard:(__unused id)sender {
    (void)bloodsnap_mac_event_push(BLOODSNAP_EVENT_MENU_PIN_CLIPBOARD, 0, 0, 0, 0, 0u, 0u);
}
- (void)onCaptureOcr:(__unused id)sender {
    (void)bloodsnap_mac_event_push(BLOODSNAP_EVENT_MENU_CAPTURE_OCR, 0, 0, 0, 0, 0u, 0u);
}
- (void)onSystemAudio:(NSMenuItem *)sender {
    BOOL enabled=sender.state!=NSControlStateValueOn;
    [NSUserDefaults.standardUserDefaults setBool:enabled forKey:@"BloodSnap.systemAudio"];
    sender.state=enabled ? NSControlStateValueOn : NSControlStateValueOff;
}
- (void)onRecoverRecording:(id)sender { bloodsnap_mac_rec_recover(); }
- (void)onRecordMic:(NSMenuItem *)sender {
    sender.state = sender.state == NSControlStateValueOn ? NSControlStateValueOff : NSControlStateValueOn;
    [NSUserDefaults.standardUserDefaults setBool:sender.state == NSControlStateValueOn forKey:@"BloodSnap.mic"];
}
- (void)onRecordMp4:(__unused id)sender {
    (void)bloodsnap_mac_event_push(BLOODSNAP_EVENT_MENU_RECORD_MP4, 0, 0, 0, 0, 0u, 0u);
}
- (void)onRecordGif:(__unused id)sender {
    (void)bloodsnap_mac_event_push(BLOODSNAP_EVENT_MENU_RECORD_GIF, 0, 0, 0, 0, 0u, 0u);
}
- (void)onTranslate:(__unused id)sender {
    (void)bloodsnap_mac_event_push(BLOODSNAP_EVENT_MENU_TRANSLATE, 0, 0, 0, 0, 0u, 0u);
}
- (void)onCollage:(__unused id)sender {
    (void)bloodsnap_mac_event_push(BLOODSNAP_EVENT_MENU_COLLAGE, 0, 0, 0, 0, 0u, 0u);
}
- (void)onShelf:(__unused id)sender {
    (void)bloodsnap_mac_event_push(BLOODSNAP_EVENT_MENU_SHELF, 0, 0, 0, 0, 0u, 0u);
}
- (void)onHistory:(__unused id)sender {
    (void)bloodsnap_mac_event_push(BLOODSNAP_EVENT_MENU_HISTORY, 0, 0, 0, 0, 0u, 0u);
}
- (void)onSettings:(__unused id)sender {
    (void)bloodsnap_mac_event_push(BLOODSNAP_EVENT_MENU_SETTINGS, 0, 0, 0, 0, 0u, 0u);
}
- (void)onPermissions:(__unused id)sender {
    (void)bloodsnap_mac_event_push(BLOODSNAP_EVENT_MENU_PERMISSIONS, 0, 0, 0, 0, 0u, 0u);
}
- (void)onCheckUpdate:(__unused id)sender { bloodsnap_check_update(); }
- (void)onTranslateImage:(__unused id)sender { bloodsnap_mac_event_push(BLOODSNAP_EVENT_HOTKEY,10,0,0,0,0,0); }
- (void)onReplaceSelection:(__unused id)sender { bloodsnap_mac_event_push(BLOODSNAP_EVENT_SELECTION_ACTION,4,0,0,0,0,0); }
- (void)onQuit:(__unused id)sender {
    bloodsnap_mac_longshot_shutdown();
    (void)bloodsnap_mac_event_push(BLOODSNAP_EVENT_MENU_QUIT, 0, 0, 0, 0, 0u, 0u);
}
@end

static BOOL g_app_initialized = NO;
static NSArray<NSMenuItem *> *g_shortcuts;
static NSStatusItem *g_status_item = nil;
void bloodsnap_sync_menu_keys(void) {
    if (!g_status_item.menu) return;
    NSArray *selectors=@[@"onCaptureArea:",@"onCaptureFull:",@"onLongShot:",@"onRepeat:",@"onPinClipboard:",@"onCaptureOcr:",@"onRecordMp4:",@"onRecordMic:",@"onRecordGif:",@"onTranslate:",@"onTranslateImage:",@"onReplaceSelection:",@"onCollage:",@"onShelf:",@"onHistory:",@"onPermissions:",@"onSettings:",@"onCheckUpdate:",@"onQuit:"];
    NSArray *titles=[bloodsnap_ui(@"区域截图|截取当前全屏|滚动长截图|重截上次选区|贴图剪贴板|截图识字|录屏 MP4|MP4 录制麦克风|录屏 GIF|划词翻译|截图翻译|原地翻译选中文字|拼图工作室|暂存架|截图历史|权限引导…|设置…|检查更新|退出 BloodSnap",@"區域截圖|擷取目前全螢幕|捲動長截圖|重截上次選區|剪貼簿貼圖|截圖辨識|錄製 MP4|MP4 錄製麥克風|錄製 GIF|劃詞翻譯|截圖翻譯|原地翻譯選取文字|拼圖工作室|暫存架|截圖記錄|權限引導…|設定…|檢查更新|結束 BloodSnap",@"Capture Area|Capture Screen|Scrolling Capture|Repeat Last Selection|Pin Clipboard|Recognize Text|Record MP4|Record Microphone in MP4|Record GIF|Translate Selection|Translate Screenshot|Replace Selection|Collage Studio|Shelf|Capture History|Permissions…|Settings…|Check for Updates|Quit BloodSnap") componentsSeparatedByString:@"|"];
    for (NSMenuItem *item in g_status_item.menu.itemArray) {
        if (item.action) {
            NSUInteger i=[selectors indexOfObject:NSStringFromSelector(item.action)];
            if (i<titles.count) item.title=titles[i];
            if (item.action==@selector(onLauncher:)) item.title=bloodsnap_ui(@"快捷操作…",@"快速操作…",@"Quick Actions…");
            if (item.action==@selector(onSystemAudio:)) item.title=bloodsnap_ui(@"MP4 录制系统声音",@"MP4 錄製系統聲音",@"Record System Audio in MP4");
            if (item.action==@selector(onRecoverRecording:)) item.title=bloodsnap_ui(@"恢复录屏…",@"復原錄影…",@"Recover Recording…");
        }
        if (item.submenu.numberOfItems && [item.submenu itemAtIndex:0].action==@selector(onDelay:)) {
            item.title=bloodsnap_ui(@"延时截图",@"延時截圖",@"Delayed Capture");
            for (NSMenuItem *preset in item.submenu.itemArray) preset.title=[NSString stringWithFormat:@"%ld %@",preset.tag,bloodsnap_ui(@"秒后截图",@"秒後截圖",@"seconds")];
        }
    }
    NSArray<NSNumber *> *keys=bloodsnap_saved_keys();
    for (NSUInteger i=0;i<g_shortcuts.count;i++) {
        unsigned key=keys[i].unsignedIntValue;
        g_shortcuts[i].keyEquivalent=bloodsnap_menu_key(key);
        g_shortcuts[i].keyEquivalentModifierMask=bloodsnap_modifiers(key);
    }
    bloodsnap_launcher_sync_keys(bloodsnapLauncher,keys);
}
static BloodSnapStatusMenuTarget *g_menu_target = nil;

static void bloodsnap_init_app_on_main(void) {
    if (g_app_initialized) {
        return;
    }
    bloodsnap_register_legacy_defaults(NSUserDefaults.standardUserDefaults);
    NSApplication *app = [NSApplication sharedApplication];
    [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
    if (!app.isRunning) {
        [app finishLaunching];
    }

    g_menu_target = [[BloodSnapStatusMenuTarget alloc] init];
    g_status_item = [[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength];
    if (g_status_item != nil && g_status_item.button != nil) {
        NSImage *img = [NSImage imageWithSize:NSMakeSize(18, 18) flipped:NO drawingHandler:^BOOL(NSRect rect) {
            CGContextRef c = NSGraphicsContext.currentContext.CGContext;
            CGContextSaveGState(c);
            CGContextTranslateCTM(c, NSMidX(rect), NSMidY(rect));
            CGContextScaleCTM(c, rect.size.width / 640., rect.size.height / 640.);
            bloodsnap_draw_capture_mark(c, true, true);
            CGContextRestoreGState(c);
            return YES;
        }];
        img.accessibilityDescription = @"BloodSnap";
        if (img != nil) {
            img.template = YES;
            g_status_item.button.image = img;
            g_status_item.button.toolTip = @"BloodSnap";
        } else {
            g_status_item.button.title = @"BloodSnap";
        }

        NSMenu *menu = [[NSMenu alloc] initWithTitle:@"BloodSnap"];
        menu.autoenablesItems = NO;
        NSMenuItem *launcher=[menu addItemWithTitle:@"BloodSnap" action:@selector(onLauncher:) keyEquivalent:@""];
        launcher.image=[NSImage imageWithSystemSymbolName:@"square.grid.2x2" accessibilityDescription:nil];
        launcher.target=g_menu_target;
        [menu addItem:NSMenuItem.separatorItem];

        NSMenuItem *itArea = [[NSMenuItem alloc] initWithTitle:@"区域截图"
                                                        action:@selector(onCaptureArea:)
                                                 keyEquivalent:@""];
        itArea.image = [NSImage imageWithSystemSymbolName:@"viewfinder" accessibilityDescription:nil];
        itArea.target = g_menu_target;
        [menu addItem:itArea];

        NSMenuItem *itFull = [[NSMenuItem alloc] initWithTitle:@"截取当前全屏"
                                                        action:@selector(onCaptureFull:)
                                                 keyEquivalent:@""];
        itFull.image = [NSImage imageWithSystemSymbolName:@"rectangle.dashed" accessibilityDescription:nil];
        itFull.target = g_menu_target;
        [menu addItem:itFull];

        NSMenuItem *itLong = [[NSMenuItem alloc] initWithTitle:@"滚动长截图"
                                                        action:@selector(onLongShot:)
                                                 keyEquivalent:@""];
        itLong.image = [NSImage imageWithSystemSymbolName:@"scroll" accessibilityDescription:nil];
        itLong.target = g_menu_target;
        [menu addItem:itLong];
        NSMenuItem *delay = [menu addItemWithTitle:@"延时截图" action:nil keyEquivalent:@""];
        delay.image = [NSImage imageWithSystemSymbolName:@"timer" accessibilityDescription:nil];
        NSMenu *presets = [NSMenu new];
        for (NSNumber *seconds in @[@3, @5, @10]) {
            NSString *title = [NSString stringWithFormat:@"%@ 秒后冻结截屏", seconds];
            NSMenuItem *item = [presets addItemWithTitle:title action:@selector(onDelay:) keyEquivalent:@""];
            item.target = g_menu_target;
            item.tag = seconds.integerValue;
        }
        delay.submenu = presets;
        NSMenuItem *repeat = [menu addItemWithTitle:@"重截上次选区" action:@selector(onRepeat:) keyEquivalent:@""];
        repeat.target = g_menu_target;
        repeat.image = [NSImage imageWithSystemSymbolName:@"arrow.counterclockwise" accessibilityDescription:nil];

        [menu addItem:[NSMenuItem separatorItem]];

        NSMenuItem *itPin = [[NSMenuItem alloc] initWithTitle:@"贴图剪贴板"
                                                       action:@selector(onPinClipboard:)
                                                keyEquivalent:@""];
        itPin.target = g_menu_target;
        [menu addItem:itPin];
        menu.delegate=g_menu_target;
        g_menu_target.restorePins=[menu addItemWithTitle:@"" action:@selector(restorePins:) keyEquivalent:@""];
        g_menu_target.restorePins.target=g_menu_target;
        g_menu_target.restorePins.hidden=YES;

        NSMenuItem *itOcr = [[NSMenuItem alloc] initWithTitle:@"截图识字"
                                                       action:@selector(onCaptureOcr:)
                                                keyEquivalent:@""];
        itOcr.target = g_menu_target;
        [menu addItem:itOcr];

        NSMenuItem *itRecMp4 = [[NSMenuItem alloc] initWithTitle:@"录屏 MP4"
                                                          action:@selector(onRecordMp4:)
                                                   keyEquivalent:@""];
        itRecMp4.target = g_menu_target;
        [menu addItem:itRecMp4];
        NSMenuItem *mic = [menu addItemWithTitle:bloodsnap_ui(@"MP4 录制麦克风", @"MP4 錄製麥克風", @"Record microphone in MP4") action:@selector(onRecordMic:) keyEquivalent:@""];
        mic.target = g_menu_target;
        NSMenuItem *audio=[menu addItemWithTitle:bloodsnap_ui(@"MP4 录制系统声音",@"MP4 錄製系統聲音",@"Record System Audio in MP4") action:@selector(onSystemAudio:) keyEquivalent:@""];
        audio.target=g_menu_target;
        audio.state=[NSUserDefaults.standardUserDefaults boolForKey:@"BloodSnap.systemAudio"] ? NSControlStateValueOn : NSControlStateValueOff;
        [menu addItemWithTitle:bloodsnap_ui(@"恢复录屏…",@"復原錄影…",@"Recover Recording…") action:@selector(onRecoverRecording:) keyEquivalent:@""].target=g_menu_target;
        mic.state = [NSUserDefaults.standardUserDefaults boolForKey:@"BloodSnap.mic"] ? NSControlStateValueOn : NSControlStateValueOff;

        NSMenuItem *itRecGif = [[NSMenuItem alloc] initWithTitle:@"录屏 GIF"
                                                          action:@selector(onRecordGif:)
                                                   keyEquivalent:@""];
        itRecGif.target = g_menu_target;
        [menu addItem:itRecGif];

        [menu addItem:[NSMenuItem separatorItem]];

        NSMenuItem *itTrans = [[NSMenuItem alloc] initWithTitle:@"划词翻译"
                                                         action:@selector(onTranslate:)
                                                  keyEquivalent:@""];
        itTrans.target = g_menu_target;
        [menu addItem:itTrans];
        NSMenuItem *translateImage=[menu addItemWithTitle:@"截图翻译" action:@selector(onTranslateImage:) keyEquivalent:@""];
        NSMenuItem *replace=[menu addItemWithTitle:@"原地翻译选中文字" action:@selector(onReplaceSelection:) keyEquivalent:@""];
        translateImage.target=replace.target=g_menu_target;

        NSMenuItem *itCollage = [[NSMenuItem alloc] initWithTitle:@"拼图工作室"
                                                           action:@selector(onCollage:)
                                                    keyEquivalent:@""];
        itCollage.target = g_menu_target;
        [menu addItem:itCollage];

        NSMenuItem *itShelf = [[NSMenuItem alloc] initWithTitle:@"暂存架"
                                                         action:@selector(onShelf:)
                                                  keyEquivalent:@""];
        itShelf.target = g_menu_target;
        [menu addItem:itShelf];

        NSMenuItem *itHistory = [[NSMenuItem alloc] initWithTitle:@"截图历史"
                                                           action:@selector(onHistory:)
                                                    keyEquivalent:@""];
        itHistory.target = g_menu_target;
        bloodsnap_mac_history_menu(menu);
        [menu addItem:itHistory];

        [menu addItem:[NSMenuItem separatorItem]];

        NSMenuItem *itPerms = [[NSMenuItem alloc] initWithTitle:@"权限引导…"
                                                         action:@selector(onPermissions:)
                                                  keyEquivalent:@""];
        itPerms.target = g_menu_target;
        [menu addItem:itPerms];

        NSMenuItem *itSettings = [[NSMenuItem alloc] initWithTitle:@"设置…"
                                                            action:@selector(onSettings:)
                                                     keyEquivalent:@""];
        itSettings.target = g_menu_target;
        [menu addItem:itSettings];

        NSMenuItem *itUpdate = [[NSMenuItem alloc] initWithTitle:@"检查更新"
                                                          action:@selector(onCheckUpdate:)
                                                   keyEquivalent:@""];
        itUpdate.target = g_menu_target;
        [menu addItem:itUpdate];

        [menu addItem:[NSMenuItem separatorItem]];

        NSMenuItem *itQuit = [[NSMenuItem alloc] initWithTitle:@"退出 BloodSnap"
                                                        action:@selector(onQuit:)
                                                 keyEquivalent:@"q"];
        itQuit.target = g_menu_target;
        [menu addItem:itQuit];

        g_status_item.menu = menu;
        g_shortcuts=@[itArea,itFull,itLong,itPin,itOcr,itRecMp4,itTrans,itShelf,[presets itemAtIndex:0],translateImage,replace,itRecGif,itCollage,itHistory,itSettings];
        bloodsnap_sync_menu_keys();
        NSArray<NSNumber *> *keys=bloodsnap_saved_keys();
        for (unsigned i=0;i<keys.count;i++) {
            unsigned key=keys[i].unsignedIntValue;
            if (key && bloodsnap_mac_register_hotkey(i+1,key&255,key&~255u)!=BLOODSNAP_MAC_OK)
                bloodsnap_notice([bloodsnap_ui(@"快捷键已占用 ",@"快速鍵已佔用 ",@"Shortcut unavailable · ") stringByAppendingString:bloodsnap_shortcut_title(key)]);
        }
    }
    g_app_initialized = YES;
}

int32_t bloodsnap_mac_app_init(void) {
    @autoreleasepool {
        if ([NSThread isMainThread]) {
            bloodsnap_init_app_on_main();
        } else {
            dispatch_sync(dispatch_get_main_queue(), ^{
                @autoreleasepool {
                    bloodsnap_init_app_on_main();
                }
            });
        }
        return BLOODSNAP_MAC_OK;
    }
}

static bool bloodsnap_event_is_motion_only(NSEvent *e) {
    if (e == nil) {
        return true;
    }
    NSEventType t = e.type;
    return (t == NSEventTypeMouseMoved || t == NSEventTypeLeftMouseDragged);
}

int32_t bloodsnap_mac_pump_events(uint32_t timeout_ms) {
    @autoreleasepool {
        if (![NSThread isMainThread] || NSApp == nil) {
            return BLOODSNAP_MAC_ERR_NO_APP;
        }
        int32_t pumped = 0;
        bool needs_window_update = false;
        NSDate *deadline = (timeout_ms == 0u || bloodsnap_event_has_pending())
            ? [NSDate distantPast]
            : [NSDate dateWithTimeIntervalSinceNow:((double)timeout_ms / 1000.0)];

        NSEvent *ev = [NSApp nextEventMatchingMask:NSEventMaskAny
                                         untilDate:deadline
                                            inMode:NSDefaultRunLoopMode
                                           dequeue:YES];
        if (ev != nil) {
            if (ev.type == NSEventTypeApplicationDefined && ev.subtype == 0x4D59) {
                atomic_store(&g_app_wake_pending, false);
            } else {
                if (!bloodsnap_event_is_motion_only(ev)) {
                    needs_window_update = true;
                }
                [NSApp sendEvent:ev];
            }
            pumped++;
            while (pumped < 16) {
                NSEvent *more = [NSApp nextEventMatchingMask:NSEventMaskAny
                                                   untilDate:[NSDate distantPast]
                                                      inMode:NSDefaultRunLoopMode
                                                     dequeue:YES];
                if (more == nil) {
                    break;
                }
                if (more.type == NSEventTypeApplicationDefined && more.subtype == 0x4D59) {
                    atomic_store(&g_app_wake_pending, false);
                } else {
                    if (!bloodsnap_event_is_motion_only(more)) {
                        needs_window_update = true;
                    }
                    [NSApp sendEvent:more];
                }
                pumped++;
            }
            if (needs_window_update) {
                [NSApp updateWindows];
            }
        }
        return pumped;
    }
}

/* ---- Carbon Global Hotkeys ---- */

#define BLOODSNAP_HOTKEY_SIG ((OSType)0x42534E50u) /* 'BSNP' */
#define BLOODSNAP_HOTKEY_CAP 64

typedef struct {
    uint32_t id;
    EventHotKeyRef ref;
} bloodsnap_hotkey_slot_t;

static EventHandlerRef g_hotkey_handler = NULL;
static bloodsnap_hotkey_slot_t g_hotkeys[BLOODSNAP_HOTKEY_CAP];

static OSStatus bloodsnap_carbon_hotkey_cb(
    EventHandlerCallRef next_handler,
    EventRef event,
    void *user_data
) {
    (void)next_handler;
    (void)user_data;
    if (event == NULL) {
        return eventNotHandledErr;
    }
    EventHotKeyID hk_id;
    memset(&hk_id, 0, sizeof(hk_id));
    OSStatus st = GetEventParameter(
        event,
        kEventParamDirectObject,
        typeEventHotKeyID,
        NULL,
        sizeof(hk_id),
        NULL,
        &hk_id
    );
    if (st != noErr || hk_id.signature != BLOODSNAP_HOTKEY_SIG) {
        return eventNotHandledErr;
    }
    // Delay and replace have native handlers. Additional bindings reuse the
    // menu events already handled by Blood, preserving the original IDs.
    switch (hk_id.id) {
        case 9: [g_menu_target onDelay:nil]; return noErr;
        case 11: [g_menu_target onReplaceSelection:nil]; return noErr;
        case 12: [g_menu_target onRecordGif:nil]; return noErr;
        case 13: [g_menu_target onCollage:nil]; return noErr;
        case 14: [g_menu_target onHistory:nil]; return noErr;
        case 15: [g_menu_target onSettings:nil]; return noErr;
    }
    if (hk_id.id == 1 || hk_id.id == 2 || hk_id.id == 5) [g_menu_target.countdown cancel];
    (void)bloodsnap_mac_event_push(BLOODSNAP_EVENT_HOTKEY, (int64_t)hk_id.id, 0, 0, 0, 0u, 0u);
    return noErr;
}

static bool bloodsnap_ensure_hotkey_handler_on_main(void) {
    if (g_hotkey_handler != NULL) {
        return true;
    }
    EventTypeSpec spec;
    spec.eventClass = kEventClassKeyboard;
    spec.eventKind = kEventHotKeyPressed;
    OSStatus st = InstallEventHandler(
        GetApplicationEventTarget(),
        bloodsnap_carbon_hotkey_cb,
        1,
        &spec,
        NULL,
        &g_hotkey_handler
    );
    return st == noErr && g_hotkey_handler != NULL;
}

static int32_t bloodsnap_register_hotkey_on_main(uint32_t hk_id, uint32_t keycode, uint32_t modifiers) {
    if (hk_id == 0u) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    if (!bloodsnap_ensure_hotkey_handler_on_main()) {
        return BLOODSNAP_MAC_ERR_FAILED;
    }
    int slot = -1;
    for (int i = 0; i < BLOODSNAP_HOTKEY_CAP; i++) {
        if (g_hotkeys[i].id == hk_id) {
            if (g_hotkeys[i].ref != NULL) {
                UnregisterEventHotKey(g_hotkeys[i].ref);
                g_hotkeys[i].ref = NULL;
            }
            g_hotkeys[i].id = 0u;
            slot = i;
            break;
        }
        if (slot < 0 && g_hotkeys[i].id == 0u) {
            slot = i;
        }
    }
    if (slot < 0) {
        return BLOODSNAP_MAC_ERR_FAILED;
    }

    EventHotKeyID eid;
    eid.signature = BLOODSNAP_HOTKEY_SIG;
    eid.id = hk_id;
    EventHotKeyRef ref = NULL;
    OSStatus st = RegisterEventHotKey(
        keycode,
        modifiers,
        eid,
        GetApplicationEventTarget(),
        kEventHotKeyExclusive,
        &ref
    );
    if (st != noErr || ref == NULL) {
        return BLOODSNAP_MAC_ERR_FAILED;
    }
    g_hotkeys[slot].id = hk_id;
    g_hotkeys[slot].ref = ref;
    return BLOODSNAP_MAC_OK;
}

int32_t bloodsnap_mac_register_hotkey(uint32_t id, uint32_t keycode, uint32_t modifiers) {
    @autoreleasepool {
        if (id == 0u) {
            return BLOODSNAP_MAC_ERR_INVALID_ARG;
        }
        __block int32_t rc = BLOODSNAP_MAC_ERR_FAILED;
        dispatch_block_t blk = ^{
            rc = bloodsnap_register_hotkey_on_main(id, keycode, modifiers);
        };
        if ([NSThread isMainThread]) {
            blk();
        } else {
            if (NSApp == nil) return BLOODSNAP_MAC_ERR_NO_APP;
            dispatch_sync(dispatch_get_main_queue(), blk);
        }
        return rc;
    }
}

int32_t bloodsnap_mac_unregister_hotkey(uint32_t id) {
    @autoreleasepool {
        if (id == 0u) {
            return BLOODSNAP_MAC_ERR_INVALID_ARG;
        }
        __block int32_t rc = BLOODSNAP_MAC_ERR_NOT_FOUND;
        dispatch_block_t blk = ^{
            for (int i = 0; i < BLOODSNAP_HOTKEY_CAP; i++) {
                if (g_hotkeys[i].id == id) {
                    if (g_hotkeys[i].ref != NULL) {
                        UnregisterEventHotKey(g_hotkeys[i].ref);
                        g_hotkeys[i].ref = NULL;
                    }
                    g_hotkeys[i].id = 0u;
                    rc = BLOODSNAP_MAC_OK;
                    break;
                }
            }
        };
        if ([NSThread isMainThread]) {
            blk();
        } else {
            if (NSApp == nil) return BLOODSNAP_MAC_ERR_NO_APP;
            dispatch_sync(dispatch_get_main_queue(), blk);
        }
        return rc;
    }
}

void bloodsnap_mac_unregister_all_hotkeys(void) {
    @autoreleasepool {
        dispatch_block_t blk = ^{
            for (int i = 0; i < BLOODSNAP_HOTKEY_CAP; i++) {
                if (g_hotkeys[i].ref != NULL) {
                    UnregisterEventHotKey(g_hotkeys[i].ref);
                    g_hotkeys[i].ref = NULL;
                }
                g_hotkeys[i].id = 0u;
            }
        };
        if ([NSThread isMainThread]) {
            blk();
        } else if (NSApp != nil) {
            dispatch_sync(dispatch_get_main_queue(), blk);
        }
    }
}

/* ---- Floating Borderless Rounded ToastHUD ---- */

static NSPanel *g_toast_panel = nil;
static uint64_t g_toast_gen = 0u;

static void bloodsnap_discard_toast_on_main(void) {
    if (g_toast_panel == nil) {
        return;
    }
    NSPanel *p = g_toast_panel;
    g_toast_panel = nil;
    [p orderOut:nil];
    p.contentView = nil;
    [NSAnimationContext runAnimationGroup:^(NSAnimationContext *ctx) {
        ctx.duration = 0.0;
        p.animator.alphaValue = 0.0;
        [p.animator setFrame:p.frame display:NO];
    }];
}

static int32_t bloodsnap_show_toast_on_main(NSString *title, NSString *body, uint32_t duration_ms) {
    if (NSApp == nil) {
        return BLOODSNAP_MAC_ERR_NO_APP;
    }
    NSScreen *screen = [NSScreen mainScreen] ?: [NSScreen screens].firstObject;
    if (screen == nil) {
        return BLOODSNAP_MAC_ERR_FAILED;
    }

    bloodsnap_discard_toast_on_main();
    uint64_t gen = ++g_toast_gen;

    BOOL hasBody = (body != nil && body.length > 0);
    CGFloat cardH = hasBody ? 64.0 : 44.0;
    CGFloat textW = 220.0;
    NSDictionary *titleAttrs = @{
        NSFontAttributeName: [NSFont systemFontOfSize:13.5 weight:NSFontWeightSemibold],
        NSForegroundColorAttributeName: [NSColor whiteColor],
    };
    NSDictionary *bodyAttrs = @{
        NSFontAttributeName: [NSFont systemFontOfSize:11.5 weight:NSFontWeightRegular],
        NSForegroundColorAttributeName: [[NSColor whiteColor] colorWithAlphaComponent:0.82],
    };
    CGFloat measuredTitle = [title sizeWithAttributes:titleAttrs].width;
    CGFloat measuredBody = hasBody ? [body sizeWithAttributes:bodyAttrs].width : 0.0;
    CGFloat maxText = (measuredTitle > measuredBody) ? measuredTitle : measuredBody;
    CGFloat cardW = maxText + 44.0;
    if (cardW < textW) cardW = textW;
    if (cardW > 460.0) cardW = 460.0;

    NSRect vis = screen.visibleFrame;
    CGFloat x = vis.origin.x + floor((vis.size.width - cardW) * 0.5);
    CGFloat y = vis.origin.y + 44.0;
    NSRect frame = NSMakeRect(x, y, cardW, cardH);

    NSPanel *panel = [[NSPanel alloc]
        initWithContentRect:frame
                  styleMask:(NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    if (panel == nil) {
        return BLOODSNAP_MAC_ERR_FAILED;
    }
    NSInteger shieldPlus = (NSInteger)CGShieldingWindowLevel() + 1;
    NSInteger maxSafe = (NSInteger)CGWindowLevelForKey(kCGMaximumWindowLevelKey) - 2;
    NSInteger targetLevel = (shieldPlus < maxSafe) ? shieldPlus : maxSafe;
    panel.level = targetLevel;
    panel.floatingPanel = YES;
    panel.hidesOnDeactivate = NO;
    panel.ignoresMouseEvents = YES;
    panel.opaque = NO;
    panel.backgroundColor = [NSColor clearColor];
    panel.hasShadow = YES;
    panel.animationBehavior = NSWindowAnimationBehaviorNone;
    panel.collectionBehavior = (NSWindowCollectionBehaviorCanJoinAllSpaces |
                                NSWindowCollectionBehaviorFullScreenAuxiliary |
                                NSWindowCollectionBehaviorStationary);

    NSView *card = [[NSView alloc] initWithFrame:NSMakeRect(0.0, 0.0, cardW, cardH)];
    card.wantsLayer = YES;
    card.layer.cornerRadius = 14.0;
    card.layer.masksToBounds = YES;
    card.layer.backgroundColor = [[NSColor colorWithDeviceRed:0.10 green:0.11 blue:0.13 alpha:0.92] CGColor];
    card.layer.borderWidth = 1.0;
    card.layer.borderColor = [[NSColor colorWithDeviceWhite:1.0 alpha:0.14] CGColor];

    NSTextField *titleLabel = [NSTextField labelWithString:title];
    titleLabel.font = titleAttrs[NSFontAttributeName];
    titleLabel.textColor = titleAttrs[NSForegroundColorAttributeName];
    titleLabel.alignment = NSTextAlignmentCenter;
    titleLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    titleLabel.frame = hasBody
        ? NSMakeRect(16.0, cardH - 28.0, cardW - 32.0, 20.0)
        : NSMakeRect(16.0, floor((cardH - 20.0) * 0.5), cardW - 32.0, 20.0);
    [card addSubview:titleLabel];

    if (hasBody) {
        NSTextField *bodyLabel = [NSTextField labelWithString:body];
        bodyLabel.font = bodyAttrs[NSFontAttributeName];
        bodyLabel.textColor = bodyAttrs[NSForegroundColorAttributeName];
        bodyLabel.alignment = NSTextAlignmentCenter;
        bodyLabel.lineBreakMode = NSLineBreakByTruncatingTail;
        bodyLabel.frame = NSMakeRect(16.0, 11.0, cardW - 32.0, 18.0);
        [card addSubview:bodyLabel];
    }

    panel.contentView = card;
    panel.alphaValue = 0.0;
    g_toast_panel = panel;
    [panel orderFrontRegardless];

    [NSAnimationContext runAnimationGroup:^(NSAnimationContext *ctx) {
        ctx.duration = 0.16;
        panel.animator.alphaValue = 1.0;
    }];

    uint32_t clamped = (duration_ms == 0u) ? 1800u : duration_ms;
    if (clamped < 300u) clamped = 300u;
    if (clamped > 15000u) clamped = 15000u;

    dispatch_time_t fadeAt = dispatch_time(DISPATCH_TIME_NOW, (int64_t)clamped * (int64_t)NSEC_PER_MSEC);
    dispatch_after(fadeAt, dispatch_get_main_queue(), ^{
        @autoreleasepool {
            if (g_toast_gen != gen || g_toast_panel != panel) {
                return;
            }
            [NSAnimationContext runAnimationGroup:^(NSAnimationContext *ctx) {
                ctx.duration = 0.20;
                panel.animator.alphaValue = 0.0;
            }];
            dispatch_time_t closeAt = dispatch_time(DISPATCH_TIME_NOW, (int64_t)220 * (int64_t)NSEC_PER_MSEC);
            dispatch_after(closeAt, dispatch_get_main_queue(), ^{
                @autoreleasepool {
                    if (g_toast_gen == gen && g_toast_panel == panel) {
                        bloodsnap_discard_toast_on_main();
                    }
                }
            });
        }
    });

    return BLOODSNAP_MAC_OK;
}

int32_t bloodsnap_mac_show_toast(
    const uint8_t *title_ptr,
    uint64_t title_len,
    const uint8_t *body_ptr,
    uint64_t body_len,
    uint32_t duration_ms
) {
    @autoreleasepool {
        NSString *title = bloodsnap_copy_utf8(title_ptr, title_len, BLOODSNAP_MAC_MAX_TEXT_BYTES, false);
        NSString *body = bloodsnap_copy_utf8(body_ptr, body_len, BLOODSNAP_MAC_MAX_TEXT_BYTES, true);
        if (title == nil || body == nil) {
            return BLOODSNAP_MAC_ERR_INVALID_ARG;
        }
        if (NSApp == nil) {
            return BLOODSNAP_MAC_ERR_NO_APP;
        }
        if ([NSThread isMainThread]) {
            return bloodsnap_show_toast_on_main(title, body, duration_ms);
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            @autoreleasepool {
                (void)bloodsnap_show_toast_on_main(title, body, duration_ms);
            }
        });
        return BLOODSNAP_MAC_OK;
    }
}

/* ---- Save Location, Open URL, Reveal File ---- */

/* Returns a new file in the default folder. Asks when Shift is held or the
 * folder cannot be written. */

int32_t bloodsnap_mac_save_panel(
    const uint8_t *default_name_ptr,
    uint64_t default_name_len,
    uint64_t *out_token,
    uint64_t *out_len
) {
    if (out_token == NULL || out_len == NULL || out_token == out_len) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    *out_token = 0u;
    *out_len = 0u;
    @autoreleasepool {
        NSString *defaultName = bloodsnap_copy_utf8(default_name_ptr, default_name_len, BLOODSNAP_MAC_MAX_TEXT_BYTES, true);
        if (defaultName == nil) {
            return BLOODSNAP_MAC_ERR_INVALID_ARG;
        }
        if (NSApp == nil) {
            return BLOODSNAP_MAC_ERR_NO_APP;
        }
        __block int32_t status = BLOODSNAP_MAC_ERR_FAILED;
        __block uint64_t tok = 0u;
        __block uint64_t len = 0u;

        dispatch_block_t blk = ^{
            @autoreleasepool {
                if (NSApp == nil) {
                    status = BLOODSNAP_MAC_ERR_NO_APP;
                    return;
                }
                NSURL *quick = bloodsnap_quick_save_url(defaultName.pathExtension.lowercaseString);
                if (quick != nil) {
                    NSData *path = [quick.path dataUsingEncoding:NSUTF8StringEncoding];
                    status = bloodsnap_mac_buf_store_bytes(path.bytes, (uint64_t)path.length, &tok, &len);
                    return;
                }
                NSSavePanel *panel = [NSSavePanel savePanel];
                if (panel == nil) {
                    status = BLOODSNAP_MAC_ERR_FAILED;
                    return;
                }
                panel.canCreateDirectories = YES;
                panel.directoryURL = bloodsnap_save_directory();
                if (defaultName.length > 0) {
                    panel.nameFieldStringValue = defaultName;
                }
                NSString *ext = defaultName.pathExtension.lowercaseString;
                panel.allowsOtherFileTypes = NO;
                panel.allowedContentTypes = [ext isEqual:@"mp4"] ? @[UTTypeMPEG4Movie] :
                    [ext isEqual:@"gif"] ? @[UTTypeGIF] : @[UTTypePNG, UTTypeJPEG];
                if (@available(macOS 14.0, *)) {
                    [NSApp activate];
                } else {
                    [NSApp activateIgnoringOtherApps:YES];
                }
                NSModalResponse resp = [panel runModal];
                if (resp != NSModalResponseOK) {
                    status = BLOODSNAP_MAC_CANCELLED;
                    return;
                }
                NSURL *u = panel.URL;
                if (u == nil || !u.isFileURL || u.path.length == 0) {
                    status = BLOODSNAP_MAC_ERR_FAILED;
                    return;
                }
                NSData *utf8 = [u.path dataUsingEncoding:NSUTF8StringEncoding];
                if (utf8 == nil || utf8.length == 0) {
                    status = BLOODSNAP_MAC_ERR_FAILED;
                    return;
                }
                status = bloodsnap_mac_buf_store_bytes(utf8.bytes, (uint64_t)utf8.length, &tok, &len);
            }
        };
        if ([NSThread isMainThread]) {
            blk();
        } else {
            dispatch_sync(dispatch_get_main_queue(), blk);
        }
        *out_token = tok;
        *out_len = len;
        return status;
    }
}

int32_t bloodsnap_mac_open_url(const uint8_t *url_ptr, uint64_t url_len) {
    @autoreleasepool {
        if (url_ptr == NULL || url_len == 0u || url_len > 65536u) {
            return BLOODSNAP_MAC_ERR_INVALID_URL;
        }
        size_t n = (size_t)url_len;
        for (size_t i = 0; i < n; i++) {
            uint8_t b = url_ptr[i];
            if (b <= 0x20u || b == 0x7fu) {
                return BLOODSNAP_MAC_ERR_INVALID_URL;
            }
        }
        bool is_https = bloodsnap_has_ascii_iprefix(url_ptr, n, "https://", 8);
        bool is_http = bloodsnap_has_ascii_iprefix(url_ptr, n, "http://", 7);
        bool is_mailto = bloodsnap_has_ascii_iprefix(url_ptr, n, "mailto:", 7);
        if (!is_https && !is_http && !is_mailto) {
            return BLOODSNAP_MAC_ERR_INVALID_URL;
        }
        NSString *s = [[NSString alloc] initWithBytes:url_ptr length:(NSUInteger)n encoding:NSUTF8StringEncoding];
        if (s == nil) {
            return BLOODSNAP_MAC_ERR_INVALID_URL;
        }
        NSURL *url = [NSURL URLWithString:s];
        if (url == nil || url.scheme == nil) {
            return BLOODSNAP_MAC_ERR_INVALID_URL;
        }
        if ((is_https || is_http) && (url.host == nil || url.host.length == 0)) {
            return BLOODSNAP_MAC_ERR_INVALID_URL;
        }
        if (is_mailto && n <= 7) {
            return BLOODSNAP_MAC_ERR_INVALID_URL;
        }
        if ([NSThread isMainThread]) {
            BOOL ok = [[NSWorkspace sharedWorkspace] openURL:url];
            return ok ? BLOODSNAP_MAC_OK : BLOODSNAP_MAC_ERR_FAILED;
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            @autoreleasepool {
                (void)[[NSWorkspace sharedWorkspace] openURL:url];
            }
        });
        return BLOODSNAP_MAC_OK;
    }
}

int32_t bloodsnap_mac_reveal_file(const uint8_t *path_ptr, uint64_t path_len) {
    @autoreleasepool {
        NSString *path = bloodsnap_copy_utf8(path_ptr, path_len, BLOODSNAP_MAC_MAX_TEXT_BYTES, false);
        if (path == nil || ![path hasPrefix:@"/"]) {
            return BLOODSNAP_MAC_ERR_INVALID_ARG;
        }
        if (![[NSFileManager defaultManager] fileExistsAtPath:path]) {
            return BLOODSNAP_MAC_ERR_NOT_FOUND;
        }
        NSURL *url = [NSURL fileURLWithPath:path];
        if (url == nil) {
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        if ([NSThread isMainThread]) {
            [[NSWorkspace sharedWorkspace] activateFileViewerSelectingURLs:@[url]];
            return BLOODSNAP_MAC_OK;
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            @autoreleasepool {
                [[NSWorkspace sharedWorkspace] activateFileViewerSelectingURLs:@[url]];
            }
        });
        return BLOODSNAP_MAC_OK;
    }
}
