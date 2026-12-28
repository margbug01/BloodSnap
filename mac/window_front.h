#pragma once
#import <AppKit/AppKit.h>

// BloodSnap has no Dock icon and opens windows from menus, hotkeys and queued
// events. -[NSApp activate] is only a request there. When macOS declines it,
// makeKeyAndOrderFront: leaves the window behind the active app.
static inline void bloodsnap_activate(void) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    [NSApp activateIgnoringOtherApps:YES];
#pragma clang diagnostic pop
}
static inline void bloodsnap_bring_forward(NSWindow *window) {
    bloodsnap_activate();
    [window makeKeyAndOrderFront:nil];
    [window orderFrontRegardless];
}
