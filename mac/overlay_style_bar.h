#pragma once

// Buttons and slider own hit testing and keyboard access. Paint the row in one
// context to keep fractional strokes and the slider shadow on the same pixel grid.
@interface BloodSnapStyleSlider : NSSlider
@property(nonatomic) BloodSnapOverlayTool tool;
@property(nonatomic) BOOL continuingDrag;
@end

@implementation BloodSnapStyleSlider
- (void)drawRect:(NSRect)dirtyRect {}
- (void)setDoubleValue:(double)value {
    [super setDoubleValue:round(value)];
    self.superview.needsDisplay=YES;
}
- (void)mouseDragged:(NSEvent *)event {
    CGFloat x=[self convertPoint:event.locationInWindow fromView:nil].x;
    double value=round(fmin(18,fmax(1,1+(x-5)*17/54)));
    if (self.doubleValue==value) return;
    self.doubleValue=value;
    [self sendAction:self.action to:self.target];
    _continuingDrag=YES;
}
- (void)mouseDown:(NSEvent *)event {
    _continuingDrag=NO;
    [self mouseDragged:event];
}
- (void)mouseUp:(NSEvent *)event {
    [self mouseDragged:event];
    _continuingDrag=NO;
}
- (void)scrollWheel:(NSEvent *)event {
    [self.nextResponder scrollWheel:event];
}
@end

@interface BloodSnapStyleBar : BloodSnapOverlayBarSurface {
    NSTrackingArea *_tracking;
    __weak NSView *_hovered;
}
@property(nonatomic,strong) NSColor *pickedColor;
@end

@implementation BloodSnapStyleBar
- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (_tracking) [self removeTrackingArea:_tracking];
    _tracking=[[NSTrackingArea alloc] initWithRect:NSZeroRect options:NSTrackingMouseMoved|NSTrackingMouseEnteredAndExited|NSTrackingActiveAlways|NSTrackingInVisibleRect owner:self userInfo:nil];
    [self addTrackingArea:_tracking];
}
- (void)mouseMoved:(NSEvent *)event {
    NSPoint p=[self convertPoint:event.locationInWindow fromView:nil];
    NSView *hit=nil;
    for (NSView *v in self.subviews) if (NSPointInRect(p,v.frame)) { hit=v; break; }
    if (hit!=_hovered) { _hovered=hit; self.needsDisplay=YES; }
}
- (void)mouseExited:(NSEvent *)event { _hovered=nil; self.needsDisplay=YES; }

- (void)drawSlider:(BloodSnapStyleSlider *)slider context:(CGContextRef)c {
    CGFloat w=slider.doubleValue, x=NSMinX(slider.frame);
    BOOL dark=self.darkSurface;
    NSColor *blue=bloodsnap_fx_color(dark?0x4a96ff:0x0c6ef3);
    NSRect track=NSMakeRect(x+5,14,54,4.5);
    bloodsnap_fx_round(c,track,2.25,bloodsnap_fx_color(dark?0x272d37:0xedeff4),0);
    bloodsnap_fx_round(c,track,2.25,[bloodsnap_fx_color(dark?0xffffff:0x141f33) colorWithAlphaComponent:(dark?26:28)/255.],1);
    track.size.width=54*((w-1)/17);
    if (track.size.width>1) bloodsnap_fx_round(c,track,2.25,blue,0);
    CGFloat r=_hovered==slider?6.8:5.8;
    NSRect thumb=NSMakeRect(NSMaxX(track)-r,16-r,2*r,2*r);
    CGContextSaveGState(c);
    CGContextSetShadowWithColor(c,CGSizeMake(0,1.5),3,[bloodsnap_fx_color(0) colorWithAlphaComponent:.2].CGColor);
    CGContextSetFillColorWithColor(c,NSColor.whiteColor.CGColor);
    CGContextFillEllipseInRect(c,thumb);
    CGContextRestoreGState(c);
    CGContextSetStrokeColorWithColor(c,blue.CGColor);
    CGContextSetLineWidth(c,1.8);
    CGContextStrokeEllipseInRect(c,NSInsetRect(thumb,.5,.5));
    NSInteger value=w;
    if (slider.tool==BloodSnapOverlayToolText) value=fmin(64,fmax(12,round(10+3*w)));
    if (slider.tool==BloodSnapOverlayToolEraser || bloodsnap_group(slider.tool)==BloodSnapOverlayToolMosaic) value=bloodsnap_redaction_strength(slider.tool,w);
    bloodsnap_fx_label(c,@(value).stringValue,NSMakeRect(x+65,0,20,32),[NSFont monospacedDigitSystemFontOfSize:11.5 weight:NSFontWeightSemibold],bloodsnap_fx_color(dark?0xf2f5fa:0x141923),NSTextAlignmentLeft);
}

static void bloodsnap_style_arrow(CGContextRef c, NSPoint mid, BloodSnapArrowStyle arrow, NSColor *ink) {
    CGContextTranslateCTM(c,mid.x,mid.y);
    CGContextSetFillColorWithColor(c,ink.CGColor);
    CGContextSetStrokeColorWithColor(c,ink.CGColor);
    CGContextSetLineCap(c,kCGLineCapRound);
    CGContextSetLineJoin(c,kCGLineJoinRound);
    if (arrow==BloodSnapTapered) {
        CGFloat length=hypot(11.2,10.8);
        CGContextTranslateCTM(c,5.6,-5.4);
        CGContextRotateCTM(c,atan2(-10.8,11.2));
        CGPoint path[]={{-length,.35},{-4.3,1.35},{-6,3.1},{0,0},{-6,-3.1},{-4.3,-1.35},{-length,-.35}};
        CGContextAddLines(c,path,7);
        CGContextFillPath(c);
        return;
    }
    BOOL both=arrow==BloodSnapDouble;
    CGFloat inset=both?2.5:0, end=both?2.5:arrow==BloodSnapOpen?0:2.6;
    CGContextSetLineWidth(c,both?1.45:1.55);
    CGContextMoveToPoint(c,-5.2+inset,5-inset);
    CGContextAddLineToPoint(c,5.2-end,-5+end);
    CGContextStrokePath(c);
    CGFloat wing=both?4.8:arrow==BloodSnapOpen?5.2:5.6, tip=both?.6:arrow==BloodSnapOpen?.5:.8;
    for (int i=0;i<(both?2:1);i++) {
        CGContextMoveToPoint(c,5.2-wing,-5+tip);
        CGContextAddLineToPoint(c,5.2,-5);
        CGContextAddLineToPoint(c,5.2-tip,-5+wing);
        if (arrow==BloodSnapOpen) CGContextStrokePath(c); else CGContextFillPath(c);
        CGContextScaleCTM(c,-1,-1);
    }
}

- (void)drawButton:(NSButton *)button context:(CGContextRef)c {
    NSRect box=button.frame;
    NSInteger tag=button.tag;
    BOOL momentary=tag==BLOODSNAP_BAR_REDACT || tag==BloodSnapStyleClear || tag==BloodSnapStylePicker;
    BOOL dark=self.darkSurface, on=!momentary && button.state==NSControlStateValueOn, hover=button==_hovered;
    NSPoint mid=NSMakePoint(NSMidX(box),NSMidY(box));
    NSColor *blue=bloodsnap_fx_color(dark?0x4a96ff:0x0c6ef3);
    NSColor *ink=on?blue:bloodsnap_fx_color(dark?0xf2f5fa:0x141923);
    if (tag>=BloodSnapStyleColor && tag<BloodSnapStyleSize) {
        CGFloat side=on?14:hover?13:11.5;
        NSRect dot=NSMakeRect(mid.x-side/2,mid.y-side/2,side,side);
        CGContextSetFillColorWithColor(c,bloodsnap_fx_color(bs_annotation_palette((int)(tag-BloodSnapStyleColor))).CGColor);
        CGContextFillEllipseInRect(c,dot);
        CGContextSetStrokeColorWithColor(c,[bloodsnap_fx_color(dark?0xffffff:0x141f38) colorWithAlphaComponent:41./255].CGColor);
        CGContextSetLineWidth(c,1);
        CGContextStrokeEllipseInRect(c,dot);
        if (on) {
            CGContextSetStrokeColorWithColor(c,blue.CGColor);
            CGContextSetLineWidth(c,1.8);
            CGContextStrokeEllipseInRect(c,NSInsetRect(dot,-2.2,-2.2));
        }
        return;
    }
    if (on) {
        bloodsnap_fx_round(c,box,5.5,[bloodsnap_fx_color(dark?0x4790ff:0x0c6ef3) colorWithAlphaComponent:(dark?51:33)/255.],0);
        bloodsnap_fx_round(c,NSInsetRect(box,.5,.5),5,[blue colorWithAlphaComponent:.35],1);
    } else if (hover) {
        bloodsnap_fx_round(c,box,5.5,[bloodsnap_fx_color(dark?0xffffff:0x0f1c38) colorWithAlphaComponent:(dark?23:17)/255.],0);
    }
    if (tag>BloodSnapStyleSize) {
        CGFloat r=tag==BloodSnapStyleSize+2?2.3:tag==BloodSnapStyleSize+5?3.8:5.4;
        CGContextSetFillColorWithColor(c,[ink colorWithAlphaComponent:on?1:.65].CGColor);
        CGContextFillEllipseInRect(c,NSMakeRect(mid.x-r,mid.y-r,r*2,r*2));
    } else if (tag==BloodSnapStyleClear || tag==BLOODSNAP_BAR_REDACT) {
        BOOL clear=tag==BloodSnapStyleClear;
        NSColor *tint=clear?bloodsnap_fx_color(dark?0xf65d61:0xdc2626):blue;
        NSFont *font=[NSFont systemFontOfSize:11.5 weight:NSFontWeightSemibold];
        CTLineRef line=bloodsnap_fx_line(button.title,font,tint);
        CGFloat textWidth=CTLineGetTypographicBounds(line,NULL,NULL,NULL);
        CFRelease(line);
        CGFloat iconWidth=clear?13:18;
        CGFloat x=round(2*mid.x-iconWidth-5-textWidth)/2;
        bloodsnap_draw_ink(c,clear?@"trash":@"eye.slash",13,NSFontWeightMedium,NSMakePoint(x+iconWidth/2,mid.y),[tint colorWithAlphaComponent:.94]);
        bloodsnap_fx_label(c,button.title,NSMakeRect(x+iconWidth+5,box.origin.y,textWidth+2,box.size.height),font,tint,NSTextAlignmentLeft);
    } else if (tag==BloodSnapStyleCapsule) {
        bloodsnap_fx_label(c,button.title,box,[NSFont systemFontOfSize:11 weight:NSFontWeightSemibold],ink,NSTextAlignmentCenter);
    } else if (tag>=BloodSnapStyleShape && tag<BloodSnapStyleArrow) {
        BOOL ellipse=[button.title hasPrefix:@"circle"];
        NSRect rect=NSMakeRect(mid.x-5.8,mid.y-4.4,11.6,8.8);
        CGPathRef path=ellipse?CGPathCreateWithEllipseInRect(NSMakeRect(mid.x-5.2,mid.y-5.2,10.4,10.4),NULL):CGPathCreateWithRoundedRect(rect,2,2,NULL);
        if (tag==BloodSnapStyleShape+BloodSnapFilled) {
            CGContextSetFillColorWithColor(c,[ink colorWithAlphaComponent:.32].CGColor);
            CGContextAddPath(c,path); CGContextFillPath(c);
        }
        if (tag==BloodSnapStyleShape+BloodSnapDashed) CGContextSetLineDash(c,0,(CGFloat[]){2.6,2.1},2);
        CGContextSetStrokeColorWithColor(c,ink.CGColor);
        CGContextSetLineWidth(c,1.4);
        CGContextAddPath(c,path); CGContextStrokePath(c);
        CGPathRelease(path);
    } else if (tag==BloodSnapStyleDash) {
        CGContextSetStrokeColorWithColor(c,ink.CGColor);
        CGContextSetLineWidth(c,1.75);
        CGContextSetLineCap(c,kCGLineCapRound);
        CGContextSetLineDash(c,0,(CGFloat[]){2.8,2.6},2);
        CGContextMoveToPoint(c,mid.x-6,mid.y); CGContextAddLineToPoint(c,mid.x+6,mid.y); CGContextStrokePath(c);
    } else if (tag>=BloodSnapStyleArrow && tag<=BloodSnapStyleArrow+BloodSnapDouble) {
        bloodsnap_style_arrow(c,mid,tag-BloodSnapStyleArrow,ink);
    } else {
        CGFloat size=tag==BloodSnapOverlayToolPen?14:tag==BloodSnapOverlayToolMosaic||tag==BloodSnapOverlayToolBlur||tag==BloodSnapStylePicker?13.5:13;
        bloodsnap_draw_ink(c,button.title,size,tag==BloodSnapOverlayToolPen?NSFontWeightSemibold:NSFontWeightMedium,mid,[ink colorWithAlphaComponent:.96]);
        if (tag==BloodSnapStylePicker && self.pickedColor) {
            NSRect dot=NSMakeRect(NSMaxX(box)-8.5,NSMaxY(box)-8.5,6,6);
            CGContextSetFillColorWithColor(c,self.pickedColor.CGColor); CGContextFillEllipseInRect(c,dot);
            CGContextSetStrokeColorWithColor(c,NSColor.whiteColor.CGColor); CGContextSetLineWidth(c,1.2); CGContextStrokeEllipseInRect(c,dot);
        }
    }
}

- (void)drawRect:(NSRect)dirtyRect {
    [super drawRect:dirtyRect];
    CGContextRef c=NSGraphicsContext.currentContext.CGContext;
    for (NSView *v in self.subviews) {
        CGContextSaveGState(c);
        if ([v isKindOfClass:NSButton.class]) [self drawButton:(NSButton *)v context:c];
        else if ([v isKindOfClass:BloodSnapStyleSlider.class]) [self drawSlider:(BloodSnapStyleSlider *)v context:c];
        else {
            CGContextSetFillColorWithColor(c,[bloodsnap_fx_color(self.darkSurface?0xffffff:0x141f33) colorWithAlphaComponent:(self.darkSurface?26:28)/255.].CGColor);
            CGContextFillRect(c,v.frame);
        }
        CGContextRestoreGState(c);
    }
}
@end
