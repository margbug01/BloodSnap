#include "bridge.h"

#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>

#if !__has_feature(objc_arc)
#error "mac_boot.m must be compiled with -fobjc-arc"
#endif

uint32_t myss_mac_abi_version(void) {
    return 1u;
}

double myss_mac_main_screen_scale(void) {
    @autoreleasepool {
        NSScreen *screen = [NSScreen mainScreen];
        if (screen == nil) {
            return 2.0;
        }
        return (double)screen.backingScaleFactor;
    }
}

int32_t myss_mac_has_screen_capture_permission(void) {
    return CGPreflightScreenCaptureAccess() ? 1 : 0;
}
