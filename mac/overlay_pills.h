#pragma once
#import "overlay_effects.h"

@interface BloodSnapSidePills : NSView
@property(nonatomic,copy) void (^performSlot)(NSInteger, CGFloat, NSEventModifierFlags);
@end
@implementation BloodSnapSidePills {
    NSInteger _hover, _activeSlot;
    BOOL _editingPin;
    NSArray<NSString *> *_tips;
}
- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent *)event { (void)event; return YES; }
- (instancetype)initWithEnglish:(BOOL)en traditional:(BOOL)traditional {
    if ((self=[super initWithFrame:NSMakeRect(0,0,kSideDiameter,3*kSidePitch+kSideDiameter)])) {
        self.wantsLayer=YES;
        self.layer.zPosition=52;
        self.layer.shadowColor=bloodsnap_fx_color(0x0a1429).CGColor;
        self.layer.shadowOpacity=.16;
        self.layer.shadowRadius=7;
        self.layer.shadowOffset=CGSizeMake(0,2);
        _hover=-1;
        _tips = en ? @[@"Corners (B) · Scroll to adjust · ⌥ click to reset",@"Watermark (J) · Scroll for size · ⌥ scroll for opacity",@"Snap to window (F) · ⌥ click to copy with shadow · Right-click for backdrop (G)",@"Backdrop (G) · ⌥ click to reset"] : traditional ? @[@"調整圓角比例（B · 滾輪微調 · ⌥ 點擊歸零）",@"浮水印（J · 滾輪調整大小 · ⌥ 滾輪調整透明度 · ⌥ 點擊關閉）",@"對齊視窗（F）· ⌥ 點擊複製含陰影的視窗 · 右鍵開啟背景美化（G）",@"背景美化（G · ⌥ 點擊關閉）"] : @[@"调节圆角比例（B · 滚轮微调 · ⌥ 点击归零）",@"快捷水印（J · 滚轮调大小 · ⌥ 滚轮调透明度 · ⌥ 点击关闭）",@"对齐底层窗口（F）· ⌥ 点击复制带阴影的窗口 · 右键打开背景美化（G）",@"背景美化（G · ⌥ 点击关闭）"];
        [self installTips];
        [self addTrackingArea:[[NSTrackingArea alloc] initWithRect:NSZeroRect options:NSTrackingInVisibleRect|NSTrackingActiveAlways|NSTrackingMouseMoved|NSTrackingMouseEnteredAndExited owner:self userInfo:nil]];
    }
    return self;
}
- (NSRect)buttonForSlot:(NSInteger)slot {
    if (_editingPin && slot==2) return NSZeroRect;
    return bloodsnap_side_button(self.bounds,slot);
}
- (void)installTips {
    [self removeAllToolTips];
    for (NSInteger i=0;i<4;i++) {
        NSRect r=[self buttonForSlot:i];
        if (!NSIsEmptyRect(r)) [self addToolTipRect:r owner:_tips[i] userData:NULL];
    }
}
- (void)configureForPin {
    _editingPin=YES;
    [self setFrameSize:NSMakeSize(kSideDiameter,2*kSidePitch+kSideDiameter)];
    [self installTips];
    self.needsDisplay=YES;
}
- (void)setActiveSlot:(NSInteger)slot {
    if (_activeSlot==slot) return;
    _activeSlot=slot;
    self.needsDisplay=YES;
}
- (NSInteger)slotAtPoint:(NSPoint)p {
    for (NSInteger i=0;i<4;i++) {
        NSRect r=[self buttonForSlot:i];
        if (!NSIsEmptyRect(r) && hypot(p.x-NSMidX(r),p.y-NSMidY(r))<=kSideDiameter/2) return i;
    }
    return -1;
}
- (NSView *)hitTest:(NSPoint)p {
    return [super hitTest:p] && [self slotAtPoint:[self convertPoint:p fromView:self.superview]]>=0 ? self : nil;
}
- (NSInteger)slot:(NSEvent *)event {
    return [self slotAtPoint:[self convertPoint:event.locationInWindow fromView:nil]];
}
- (void)mouseEntered:(NSEvent *)event { [self mouseMoved:event]; }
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
    CGContextRef c=NSGraphicsContext.currentContext.CGContext;
    NSArray *names=@[@"rectangle.roundedtop",@"signature",@"macwindow",@"photo.on.rectangle"];
    for (NSInteger i=0;i<4;i++) {
        NSRect r=[self buttonForSlot:i];
        if (NSIsEmptyRect(r)) continue;
        BOOL highlighted = (_hover>=0 ? _hover : _activeSlot)==i;
        NSColor *fill = highlighted ? bloodsnap_fx_color(0x0989F8) : [bloodsnap_fx_color(0x232326) colorWithAlphaComponent:.76];
        CGContextSetFillColorWithColor(c,fill.CGColor);
        CGContextFillEllipseInRect(c,r);
        bloodsnap_draw_ink(c,names[i],i==1 ? 15.5 : 17,NSFontWeightMedium,NSMakePoint(NSMidX(r),NSMidY(r)),NSColor.whiteColor);
    }
}
@end
