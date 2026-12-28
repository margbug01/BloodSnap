#import <AppKit/AppKit.h>
#import "../mac/launcher.h"
#include <assert.h>

@interface LauncherTarget : NSObject
@property(nonatomic) int count;
@end
@implementation LauncherTarget
- (void)onCaptureArea:(id)sender { self.count++; }
@end
int main(int argc,char **argv) { @autoreleasepool {
    [NSApplication sharedApplication];
    LauncherTarget *target=[LauncherTarget new];
    for (int i=0;i<100;i++) {
        __weak BloodSnapLauncher *weak;
        @autoreleasepool {
            bloodsnapLauncher=bloodsnap_launcher_build(target); weak=bloodsnapLauncher;
            NSView *view=weak.panel.contentView;
            int count=0;
            for (NSView *v in view.subviews) if ([v isKindOfClass:BloodSnapActionTile.class]) {
                assert(v.accessibilityLabel.length && NSContainsRect(view.bounds,v.frame));
                for (int j=0;j<count;j++) assert(!NSIntersectsRect(v.frame,launcherTiles[j]));
                count++;
            }
            assert(count==12);
            if (!i && argc==2) {
                NSBitmapImageRep *bitmap=[view bitmapImageRepForCachingDisplayInRect:view.bounds];
                [view cacheDisplayInRect:view.bounds toBitmapImageRep:bitmap];
                assert([[bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:@(argv[1]) atomically:YES]);
                [(NSButton *)view.subviews[2] performClick:nil];
                [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:.24]];
                assert(target.count==1);
            } else [weak.panel close];
        }
        assert(!weak);
    }
    puts("Quick Actions: 12 tiles, 100 controllers released");
} }
