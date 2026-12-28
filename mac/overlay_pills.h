#pragma once
#import "overlay_effects.h"

@interface BloodSnapSidePills : NSView
@property(nonatomic,copy) void (^performSlot)(NSInteger, CGFloat, NSEventModifierFlags);
@end
@implementation BloodSnapSidePills {
    NSInteger _hover;
}
- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent *)event { (void)event; return YES; }
- (instancetype)initWithEnglish:(BOOL)en traditional:(BOOL)traditional {
    if ((self=[super initWithFrame:NSMakeRect(0,0,28,82)])) {
        self.wantsLayer=YES;
        self.layer.zPosition=52;
        self.layer.shadowColor=bloodsnap_fx_color(0x0a1429).CGColor;
        self.layer.shadowOpacity=.16;
        self.layer.shadowRadius=7;
        self.layer.shadowOffset=CGSizeMake(0,2);
        _hover=-1;
        NSArray *tips = en ? @[@"Corners (B) · Scroll to adjust · ⌥ click to reset",@"Watermark (J) · Scroll for size · ⌥ scroll for opacity",@"Snap to window (F) · ⌥ click to copy with shadow · Right-click for backdrop (G)"] : traditional ? @[@"調整圓角比例（B · 滾輪微調 · ⌥ 點擊歸零）",@"浮水印（J · 滾輪調整大小 · ⌥ 滾輪調整透明度 · ⌥ 點擊關閉）",@"對齊視窗（F）· ⌥ 點擊複製含陰影的視窗 · 右鍵開啟背景美化（G）"] : @[@"调节圆角比例（B · 滚轮微调 · ⌥ 点击归零）",@"快捷水印（J · 滚轮调大小 · ⌥ 滚轮调透明度 · ⌥ 点击关闭）",@"对齐底层窗口（F）· ⌥ 点击复制带阴影的窗口 · 右键打开背景美化（G）"];
        for (NSInteger i=0;i<3;i++) [self addToolTipRect:NSMakeRect(2,3+i*26,24,24) owner:tips[i] userData:NULL];
        [self addTrackingArea:[[NSTrackingArea alloc] initWithRect:self.bounds options:NSTrackingActiveAlways|NSTrackingMouseMoved|NSTrackingMouseEnteredAndExited owner:self userInfo:nil]];
    }
    return self;
}
- (NSInteger)slot:(NSEvent *)event {
    NSPoint p=[self convertPoint:event.locationInWindow fromView:nil];
    for (NSInteger i=0;i<3;i++) if (NSPointInRect(p,NSMakeRect(2,3+26*i,24,24))) return i;
    return -1;
}
- (void)mouseMoved:(NSEvent *)event {
    NSInteger hit=[self slot:event];
    if (hit!=_hover) { _hover=hit; self.needsDisplay=YES; }
}
- (void)resetCursorRects { [self addCursorRect:self.bounds cursor:NSCursor.pointingHandCursor]; }
- (void)mouseExited:(NSEvent *)event { (void)event; _hover=-1; self.needsDisplay=YES; }
- (void)mouseDown:(NSEvent *)event {
    NSInteger slot=[self slot:event];
    if (slot>=0 && _performSlot) _performSlot(slot,0,event.modifierFlags);
}
- (void)rightMouseDown:(NSEvent *)event { if ([self slot:event]==2 && _performSlot) _performSlot(3,0,event.modifierFlags); }
- (void)scrollWheel:(NSEvent *)event {
    NSInteger slot=[self slot:event];
    CGFloat dy=event.scrollingDeltaY;
    CGFloat delta=event.hasPreciseScrollingDeltas ? -dy*.004 : copysign(.05,dy);
    if (slot>=0 && slot<2 && dy && fabs(delta)>.0005 && _performSlot) _performSlot(slot,delta,event.modifierFlags);
}
- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    BOOL dark=[[self.effectiveAppearance bestMatchFromAppearancesWithNames:@[NSAppearanceNameAqua,NSAppearanceNameDarkAqua]] isEqual:NSAppearanceNameDarkAqua];
    CGContextRef c=NSGraphicsContext.currentContext.CGContext;
    bloodsnap_fx_bar_radius(c,self.bounds,dark,13.5);
    NSArray *names=@[@"rectangle.roundedtop",@"signature",@"macwindow"];
    for (NSInteger i=0;i<3;i++) {
        CGFloat y=15+26*i;
        if (_hover==i) {
            CGContextSetFillColorWithColor(c,[bloodsnap_fx_color(dark?0xffffff:0x0f1c38) colorWithAlphaComponent:(dark?23:17)/255.].CGColor);
            CGContextFillEllipseInRect(c,CGRectMake(3,y-11,22,22));
        }
        bloodsnap_draw_ink(c,names[i],i==1?10.4:12,NSFontWeightMedium,NSMakePoint(14,y),[bloodsnap_fx_color(dark?0xf2f5fa:0x141923) colorWithAlphaComponent:.96]);
    }
}
@end
