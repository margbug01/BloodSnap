#pragma once
#import "launcher_layout.h"
#import "shortcuts.h"

// The layout is compiled with BloodUI. Keep the actions as native controls so
// keyboard navigation, VoiceOver and the existing menu commands stay in sync.
@interface BloodSnapActionTile : NSButton
@property(nonatomic,strong) NSColor *accent;
@property(nonatomic,copy) NSString *shortcut;
@property(nonatomic,copy) NSString *symbol;
@property(nonatomic,strong) NSTrackingArea *area;
@property(nonatomic) BOOL hovered;
@end
@implementation BloodSnapActionTile
- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (_area) [self removeTrackingArea:_area];
    _area=[[NSTrackingArea alloc] initWithRect:NSZeroRect options:NSTrackingMouseEnteredAndExited|NSTrackingActiveAlways|NSTrackingInVisibleRect owner:self userInfo:nil];
    [self addTrackingArea:_area];
}
- (void)mouseEntered:(NSEvent *)event { _hovered=YES; self.needsDisplay=YES; }
- (void)mouseExited:(NSEvent *)event { _hovered=NO; self.needsDisplay=YES; }
- (void)drawRect:(NSRect)dirty {
    NSBezierPath *card=[NSBezierPath bezierPathWithRoundedRect:NSInsetRect(self.bounds,.5,.5) xRadius:14 yRadius:14];
    [NSColor.controlBackgroundColor setFill]; [card fill];
    [[_accent colorWithAlphaComponent:self.highlighted ? .2 : _hovered ? .10 : .025] setFill]; [card fill];
    [(_hovered ? _accent : NSColor.separatorColor) setStroke]; [card stroke];
    NSRect badge=NSMakeRect(14,11,30,30);
    [[_accent colorWithAlphaComponent:.13] setFill];
    [[NSBezierPath bezierPathWithRoundedRect:badge xRadius:9 yRadius:9] fill];
    NSImage *icon=[NSImage imageWithSystemSymbolName:_symbol accessibilityDescription:nil];
    icon=[icon imageWithSymbolConfiguration:[NSImageSymbolConfiguration configurationWithPaletteColors:@[_accent]]];
    if (icon.size.width>0) {
        CGFloat scale=19/MAX(icon.size.width,icon.size.height);
        NSSize size=NSMakeSize(icon.size.width*scale,icon.size.height*scale);
        [icon drawInRect:NSMakeRect(NSMidX(badge)-size.width/2,NSMidY(badge)-size.height/2,size.width,size.height) fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1 respectFlipped:YES hints:nil];
    }
    NSDictionary *attrs=@{NSFontAttributeName:[NSFont systemFontOfSize:12 weight:NSFontWeightMedium],NSForegroundColorAttributeName:NSColor.secondaryLabelColor};
    [_shortcut drawAtPoint:NSMakePoint(NSWidth(self.bounds)-15-[_shortcut sizeWithAttributes:attrs].width,17) withAttributes:attrs];
    [self.title drawAtPoint:NSMakePoint(15,51) withAttributes:@{NSFontAttributeName:[NSFont systemFontOfSize:14 weight:NSFontWeightSemibold], NSForegroundColorAttributeName:NSColor.labelColor}];
}
@end

@interface BloodSnapLauncherCanvas : NSView
@end
@implementation BloodSnapLauncherCanvas
- (void)drawRect:(NSRect)rect {
    [NSColor.windowBackgroundColor setFill]; NSRectFill(rect);
    NSGradient *wash=[[NSGradient alloc] initWithStartingColor:[NSColor.systemBlueColor colorWithAlphaComponent:.075] endingColor:[NSColor.systemBlueColor colorWithAlphaComponent:0]];
    [wash drawInRect:self.bounds angle:-90];
}
@end

@interface BloodSnapLauncher : NSObject <NSWindowDelegate>
@property(nonatomic,strong) NSPanel *panel;
@property(nonatomic,weak) id target;
@end
static BloodSnapLauncher *bloodsnapLauncher;
@implementation BloodSnapLauncher
- (void)windowWillClose:(NSNotification *)note {
    self.panel.delegate=nil;
    self.panel.contentView=nil;
    if (bloodsnapLauncher==self) bloodsnapLauncher=nil;
}
- (void)run:(NSButton *)sender {
    id target=self.target;
    SEL action=NSSelectorFromString(sender.identifier);
    [self.panel close];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,100*NSEC_PER_MSEC),dispatch_get_main_queue(),^{
        [NSApp sendAction:action to:target from:nil];
    });
}
@end
static void bloodsnap_launcher_sync_keys(BloodSnapLauncher *owner, NSArray<NSNumber *> *keys) {
    for (NSView *view in owner.panel.contentView.subviews) {
        if (![view isKindOfClass:BloodSnapActionTile.class]) continue;
        BloodSnapActionTile *tile=(BloodSnapActionTile *)view;
        tile.shortcut=bloodsnap_shortcut_title(keys[tile.tag-1].unsignedIntValue);
        tile.needsDisplay=YES;
    }
}
static BloodSnapLauncher *bloodsnap_launcher_build(id target) {
    BloodSnapLauncher *owner=[BloodSnapLauncher new];
    owner.target=target;
    NSPanel *panel=[[NSPanel alloc] initWithContentRect:(NSRect){NSZeroPoint,launcherSize} styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskFullSizeContentView|NSWindowStyleMaskNonactivatingPanel backing:NSBackingStoreBuffered defer:NO];
    owner.panel=panel;
    panel.title=bloodsnap_ui(@"快捷操作",@"快速操作",@"Quick Actions");
    panel.titlebarAppearsTransparent=YES;
    panel.titleVisibility=NSWindowTitleHidden;
    panel.movableByWindowBackground=YES;
    panel.releasedWhenClosed=NO;
    panel.delegate=owner;
    panel.level=NSFloatingWindowLevel;
    NSView *root=[[BloodSnapLauncherCanvas alloc] initWithFrame:panel.contentView.bounds];
    panel.contentView=root;
    NSTextField *title=[NSTextField labelWithString:panel.title];
    title.font=[NSFont systemFontOfSize:22 weight:NSFontWeightBold];
    title.frame=NSMakeRect(24,400,340,31);
    [root addSubview:title];
    NSTextField *brand=[NSTextField labelWithString:@"BloodSnap"];
    brand.font=[NSFont systemFontOfSize:15 weight:NSFontWeightSemibold];
    brand.textColor=NSColor.secondaryLabelColor;
    brand.frame=NSMakeRect(484,404,104,22); brand.alignment=NSTextAlignmentRight;
    [root addSubview:brand];
    NSArray *titles=[bloodsnap_ui(@"区域截图|全屏截图|滚动长截图|截图识字|截图翻译|剪贴板贴图|录屏 MP4|录屏 GIF|拼图工作室|截图历史|暂存架|设置",@"區域截圖|全螢幕截圖|捲動長截圖|截圖辨識|截圖翻譯|剪貼簿貼圖|錄製 MP4|錄製 GIF|拼圖工作室|截圖記錄|暫存架|設定",@"Capture Area|Full Screen|Scrolling Capture|Recognize Text|Translate Image|Pin Clipboard|Record MP4|Record GIF|Collage Studio|Capture History|Shelf|Settings") componentsSeparatedByString:@"|"];
    NSArray *actions=@[@"onCaptureArea:",@"onCaptureFull:",@"onLongShot:",@"onCaptureOcr:",@"onTranslateImage:",@"onPinClipboard:",@"onRecordMp4:",@"onRecordGif:",@"onCollage:",@"onHistory:",@"onShelf:",@"onSettings:"];
    NSArray *symbols=@[@"viewfinder",@"macwindow",@"scroll",@"text.viewfinder",@"character.bubble",@"pin.fill",@"video.fill",@"film",@"square.grid.2x2.fill",@"clock.arrow.circlepath",@"tray.full.fill",@"gearshape.fill"];
    NSArray *palette=@[NSColor.systemBlueColor,NSColor.systemTealColor,NSColor.systemIndigoColor,NSColor.systemOrangeColor];
    const int hotkey[]={1,2,3,5,10,4,6,12,13,14,8,15};
    for (NSUInteger i=0;i<sizeof(launcherTiles)/sizeof(*launcherTiles);i++) {
        BloodSnapActionTile *b=[[BloodSnapActionTile alloc] initWithFrame:launcherTiles[i]];
        b.title=titles[i]; b.accessibilityLabel=b.title;
        b.identifier=actions[i]; b.symbol=symbols[i]; b.accent=palette[i/3];
        b.tag=hotkey[i];
        b.bordered=NO; b.target=owner; b.action=@selector(run:);
        [root addSubview:b];
    }
    bloodsnap_launcher_sync_keys(owner,bloodsnap_saved_keys());
    return owner;
}
static inline void bloodsnap_launcher_show(id target) {
    if (!bloodsnapLauncher) {
        bloodsnapLauncher=bloodsnap_launcher_build(target);
        [bloodsnapLauncher.panel center];
    }
    [bloodsnapLauncher.panel makeKeyAndOrderFront:nil];
}
