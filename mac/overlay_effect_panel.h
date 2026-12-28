#pragma once
#import "overlay_symbols.h"

static void bloodsnap_fx_round(CGContextRef c, CGRect rect, CGFloat radius, NSColor *color, CGFloat stroke) {
    CGPathRef path = CGPathCreateWithRoundedRect(rect,radius,radius,NULL);
    CGContextAddPath(c,path);
    if (stroke) {
        CGContextSetLineWidth(c,stroke);
        CGContextSetStrokeColorWithColor(c,color.CGColor);
        CGContextStrokePath(c);
    } else {
        CGContextSetFillColorWithColor(c,color.CGColor);
        CGContextFillPath(c);
    }
    CGPathRelease(path);
}

static void bloodsnap_fx_label(CGContextRef c, NSString *s, NSRect rect, NSFont *font, NSColor *color, NSTextAlignment align) {
    CTLineRef line = bloodsnap_fx_line(s,font,color);
    CGFloat width = CTLineGetTypographicBounds(line,NULL,NULL,NULL);
    CGFloat x = align == NSTextAlignmentCenter ? NSMidX(rect)-width/2 : align == NSTextAlignmentRight ? NSMaxX(rect)-width : NSMinX(rect);
    CGContextSaveGState(c);
    CGContextSetTextMatrix(c,CGAffineTransformIdentity);
    CGContextTranslateCTM(c,0,2*NSMidY(rect));
    CGContextScaleCTM(c,1,-1);
    CGContextSetTextPosition(c,round(x*2)/2,round(2*NSMidY(rect)-font.capHeight)/2);
    CTLineDraw(line,c); CFRelease(line);
    CGContextRestoreGState(c);
}

static void bloodsnap_fx_bar_radius(CGContextRef c, CGRect bounds, BOOL dark, CGFloat radius) {
    CGRect rect = CGRectInset(bounds,.5,.5);
    radius = MIN(radius,MIN(NSWidth(rect),NSHeight(rect))*.5);
    CGPathRef path = CGPathCreateWithRoundedRect(rect,radius,radius,NULL);
    CGContextSaveGState(c);
    CGContextAddPath(c,path); CGContextClip(c);
    NSArray *colors = @[(__bridge id)bloodsnap_fx_color(dark?0x252932:0xffffff).CGColor,
                        (__bridge id)bloodsnap_fx_color(dark?0x1a1d25:0xf4f7fa).CGColor];
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGGradientRef g = CGGradientCreateWithColors(space,(__bridge CFArrayRef)colors,NULL);
    CGContextDrawLinearGradient(c,g,CGPointMake(0,NSMinY(rect)),CGPointMake(0,NSMaxY(rect)),0);
    CGGradientRelease(g); CGColorSpaceRelease(space);
    CGContextClipToRect(c,CGRectMake(NSMinX(rect),NSMinY(rect),NSWidth(rect),MIN(MAX(3,radius*.75),NSHeight(rect)*.42)));
    bloodsnap_fx_round(c,CGRectInset(rect,.75,.75),MAX(1,radius-.75),[NSColor colorWithWhite:1 alpha:(dark?36:242)/255.],1);
    CGContextRestoreGState(c);
    bloodsnap_fx_round(c,rect,radius,[bloodsnap_fx_color(dark?0xffffff:0x141f38) colorWithAlphaComponent:41./255],1);
    CGPathRelease(path);
}

static void bloodsnap_fx_bar(CGContextRef c, CGRect bounds, BOOL dark) {
    bloodsnap_fx_bar_radius(c,bounds,dark,9);
}

@implementation BloodSnapEffectPanel {
    NSInteger _drag, _hover;
    NSTrackingArea *_tracking;
}
- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent *)event { (void)event; return YES; }
- (BOOL)dark { return [[self.effectiveAppearance bestMatchFromAppearancesWithNames:@[NSAppearanceNameDarkAqua,NSAppearanceNameAqua]] isEqual:NSAppearanceNameDarkAqua]; }
- (NSRect)well { return _kind == BloodSnapEffectCorner ? NSMakeRect(119,5,42,22) : NSMakeRect(7,_kind == BloodSnapEffectWatermark ? 31 : 63,204,22); }
- (void)viewDidChangeEffectiveAppearance {
    [super viewDidChangeEffectiveAppearance];
    _input.textColor = bloodsnap_fx_color(self.dark?0xf2f5fa:0x141923);
    NSString *hint = _kind == BloodSnapEffectCorner ? @"0" : _kind == BloodSnapEffectWatermark
        ? (_effects.english ? @"Watermark text (default BloodSnap)" : _effects.traditional ? @"輸入浮水印文字（預設 BloodSnap）" : @"输入水印文字（默认 BloodSnap）")
        : (_effects.english ? @"Optional caption" : _effects.traditional ? @"右下角浮水印（選填）" : @"右下角水印（可选）");
    _input.placeholderAttributedString = [[NSAttributedString alloc] initWithString:hint attributes:@{
        NSFontAttributeName:[NSFont systemFontOfSize:11.5],NSForegroundColorAttributeName:bloodsnap_fx_color(self.dark?0x7a8699:0x798395)}];
    self.needsDisplay = YES;
}
- (instancetype)initWithEffects:(BloodSnapOverlayEffects *)effects kind:(BloodSnapEffectKind)kind {
    BOOL corner = kind == BloodSnapEffectCorner;
    if ((self = [super initWithFrame:corner ? NSMakeRect(0,0,168,32) : NSMakeRect(0,0,218,kind == BloodSnapEffectWatermark ? 98 : 92)])) {
        _effects = effects; _kind = kind;
        self.wantsLayer = YES;
        self.layer.zPosition = 1000;
        self.layer.shadowColor = bloodsnap_fx_color(0x0a1429).CGColor;
        self.layer.shadowOpacity = corner?.16:.18;
        self.layer.shadowRadius = 8; self.layer.shadowOffset = CGSizeMake(0,3);
        _input = [[NSTextField alloc] initWithFrame:corner ? NSMakeRect(119,9,30,14) : NSInsetRect(self.well,7,3.5)];
        _input.bordered = NO; _input.bezeled = NO; _input.drawsBackground = NO;
        _input.focusRingType = NSFocusRingTypeNone;
        _input.font = corner ? [NSFont monospacedDigitSystemFontOfSize:11.5 weight:NSFontWeightSemibold] : [NSFont systemFontOfSize:11.5 weight:NSFontWeightMedium];
        _input.alignment = corner ? NSTextAlignmentCenter : NSTextAlignmentLeft;
        _input.maximumNumberOfLines = 1; _input.usesSingleLineMode = YES; [_input.cell setScrollable:YES];
        _input.delegate = self;
        _input.accessibilityLabel = corner ? @"圆角" : kind == BloodSnapEffectWatermark ? @"水印" : @"衬底水印";
        if (effects.traditional) _input.accessibilityLabel = corner ? @"圓角" : kind == BloodSnapEffectWatermark ? @"浮水印" : @"背景浮水印";
        if (effects.english) _input.accessibilityLabel = corner ? @"Corner radius" : kind == BloodSnapEffectWatermark ? @"Watermark" : @"Caption";
        _input.stringValue = corner ? @(lround(effects.radiusRatio*100)).stringValue : kind == BloodSnapEffectWatermark ? effects.text : effects.caption;
        [self addSubview:_input];
        [self viewDidChangeEffectiveAppearance];
        _tracking = [[NSTrackingArea alloc] initWithRect:self.bounds options:NSTrackingActiveAlways|NSTrackingMouseMoved|NSTrackingMouseEnteredAndExited owner:self userInfo:nil];
        [self addTrackingArea:_tracking];
    }
    return self;
}
- (void)drawSlider:(CGContextRef)c row:(NSInteger)row ratio:(CGFloat)ratio {
    BOOL corner = _kind == BloodSnapEffectCorner, dark = self.dark, dragging = row == _drag;
    CGFloat y = corner ? 16 : row == 1 ? 65 : 85;
    CGFloat x = corner ? 13 : 61, w = corner ? 94 : 105;
    NSColor *accent = bloodsnap_fx_color(dark?0x4a96ff:0x0c6ef3);
    bloodsnap_fx_round(c,CGRectMake(x,y-1.75,w,3.5),1.75,bloodsnap_fx_color(dark?0x454c59:0xd7dfe9),0);
    if (w*ratio > 1) bloodsnap_fx_round(c,CGRectMake(x,y-1.75,w*ratio,3.5),1.75,accent,0);
    CGFloat r = dragging ? 6.5 : _hover == row ? 6.25 : 5.75;
    CGRect thumb = CGRectMake(x+ratio*w-r,y-r,2*r,2*r);
    if (dragging) {
        CGContextSetFillColorWithColor(c,[accent colorWithAlphaComponent:.2].CGColor);
        CGContextFillEllipseInRect(c,CGRectInset(thumb,-2,-2));
    }
    CGContextSaveGState(c);
    CGContextSetShadowWithColor(c,CGSizeMake(0,.8),2,[bloodsnap_fx_color(dark?0x010309:0x102345) colorWithAlphaComponent:(dark?115:66)/255.].CGColor);
    CGContextSetGrayFillColor(c,1,1); CGContextFillEllipseInRect(c,thumb);
    CGContextRestoreGState(c);
    CGContextSetStrokeColorWithColor(c,dragging ? accent.CGColor : [bloodsnap_fx_color(0x121934) colorWithAlphaComponent:33./255].CGColor);
    CGContextSetLineWidth(c,dragging?1:.55); CGContextStrokeEllipseInRect(c,thumb);
}
- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    CGContextRef c = NSGraphicsContext.currentContext.CGContext;
    BOOL dark = self.dark;
    BloodSnapOverlayEffects *fx = _effects;
    NSColor *primary = bloodsnap_fx_color(dark?0xf2f5fa:0x141923), *secondary = bloodsnap_fx_color(dark?0xc7cedc:0x515b6d);
    NSColor *accent = bloodsnap_fx_color(dark?0x4a96ff:0x0c6ef3), *selected = bloodsnap_fx_color(dark?0xabcfff:0x095dd5);
    bloodsnap_fx_bar(c,self.bounds,dark);
    NSRect well = self.well;
    bloodsnap_fx_round(c,well,6,bloodsnap_fx_color(dark?0x11141a:0xedeff4),0);
    if (_input.currentEditor || _hover == 3) {
        if (_input.currentEditor) bloodsnap_fx_round(c,NSInsetRect(well,.5,.5),5.5,[accent colorWithAlphaComponent:.2],3);
        bloodsnap_fx_round(c,NSInsetRect(well,.5,.5),5.5,[accent colorWithAlphaComponent:_input.currentEditor?.9:.42],1);
    }
    if (_kind == BloodSnapEffectCorner) {
        [self drawSlider:c row:1 ratio:fx.radiusRatio];
        CTLineRef digits = bloodsnap_fx_line(_input.stringValue.length ? _input.stringValue : @"0",_input.font,primary);
        CGFloat width = ceil(CTLineGetTypographicBounds(digits,NULL,NULL,NULL));
        CFRelease(digits);
        bloodsnap_fx_label(c,@"%",NSMakeRect(NSMidX(_input.frame)+width/2,5,13,22),_input.font,primary,NSTextAlignmentLeft);
        return;
    }
    if (_kind == BloodSnapEffectBackdrop) {
        for (NSInteger i=0;i<6;i++) {
            NSRect r = NSMakeRect(8+34*i,7,30,22);
            if (i) {
                CGContextSaveGState(c);
                CGPathRef path = CGPathCreateWithRoundedRect(r,5,5,NULL);
                CGContextAddPath(c,path); CGContextClip(c); CGPathRelease(path);
                bloodsnap_fx_gradient(c,r,i,YES); CGContextRestoreGState(c);
            } else bloodsnap_fx_label(c,fx.english?@"Off":fx.traditional?@"關":@"关",r,[NSFont systemFontOfSize:11],primary,NSTextAlignmentCenter);
            if (fx.backdrop == i || _hover == i+10) bloodsnap_fx_round(c,NSInsetRect(r,-1,-1),6,accent,fx.backdrop==i?2:1);
        }
        for (NSInteger i=0;i<4;i++) {
            NSRect r = NSMakeRect(7+51*i,35,50,22);
            if (fx.aspect == i || _hover == i+20) bloodsnap_fx_round(c,r,5,[accent colorWithAlphaComponent:fx.aspect==i?.16:.08],0);
            bloodsnap_fx_label(c,@[fx.english?@"Auto":fx.traditional?@"自動":@"自动",@"16:9",@"4:3",@"1:1"][i],r,[NSFont systemFontOfSize:11 weight:NSFontWeightMedium],fx.aspect==i?selected:secondary,NSTextAlignmentCenter);
        }
        return;
    }
    bloodsnap_fx_round(c,CGRectMake(7,5,141,22),6,bloodsnap_fx_color(dark?0x333844:0xedeff4),0);
    CGFloat edges[] = {9,46,96,146};
    for (NSInteger i=0; i<3; i++) {
        NSRect r = NSMakeRect(edges[i],7,edges[i+1]-edges[i],18);
        BOOL on = fx.mark == i;
        if (on) {
            CGContextSaveGState(c);
            CGContextSetShadowWithColor(c,CGSizeMake(0,.5),1.5,[NSColor colorWithWhite:0 alpha:dark?.25:.13].CGColor);
            bloodsnap_fx_round(c,r,4.5,bloodsnap_fx_color(dark?0x464e5e:0xffffff),0);
            CGContextRestoreGState(c);
        } else if (_hover == 5+i) bloodsnap_fx_round(c,r,4.5,[secondary colorWithAlphaComponent:.1],0);
        bloodsnap_fx_label(c,fx.english?@[@"Off",@"Corner",@"Tiled"][i]:fx.traditional?@[@"關",@"角標",@"平鋪"][i]:@[@"关",@"角标",@"平铺"][i],r,[NSFont systemFontOfSize:10.8 weight:on?NSFontWeightSemibold:NSFontWeightMedium],on?(i?selected:primary):secondary,NSTextAlignmentCenter);
    }
    if (fx.mark != BloodSnapMarkCorner) {
        CGContextSetFillColorWithColor(c,[bloodsnap_fx_color(dark?0xffffff:0x141f38) colorWithAlphaComponent:41./255].CGColor);
        CGContextFillRect(c,CGRectMake((fx.mark ? 46 : 96)-.25,11,.5,10));
    }
    if (fx.date) {
        bloodsnap_fx_round(c,CGRectMake(158,10,12,12),3.3,accent,0);
        bloodsnap_draw_ink(c,@"checkmark",8.5,NSFontWeightBold,NSMakePoint(164,16),NSColor.whiteColor);
    } else bloodsnap_fx_round(c,CGRectMake(158.5,10.5,11,11),3,_hover==4?accent:bloodsnap_fx_color(dark?0x7a8699:0x798395),1);
    bloodsnap_fx_label(c,fx.english?@"Date":@"加日期",NSMakeRect(175,5,36,22),[NSFont systemFontOfSize:10.7 weight:NSFontWeightMedium],_hover==4?selected:primary,NSTextAlignmentLeft);
    for (NSInteger row=1;row<=2;row++) {
        CGFloat y = row==1 ? 65 : 85;
        [self drawSlider:c row:row ratio:row==1?(fx.sizeLevel-1)/99.:(fx.opacity-.15)/.85];
        bloodsnap_fx_label(c,fx.english?(row==1?@"Size":@"Opacity"):(row==1?@"文字大小":@"不透明度"),NSMakeRect(9,y-9,44,18),[NSFont systemFontOfSize:10.6 weight:NSFontWeightMedium],secondary,NSTextAlignmentLeft);
        NSString *value = row==1 ? @(fx.sizeLevel).stringValue : [NSString stringWithFormat:@"%ld%%",lround(fx.opacity*100)];
        bloodsnap_fx_label(c,value,NSMakeRect(174,y-9,35,18),[NSFont monospacedDigitSystemFontOfSize:11 weight:NSFontWeightMedium],row==_drag?accent:fx.mark?primary:secondary,NSTextAlignmentRight);
    }
}
- (void)publish {
    self.needsDisplay = YES;
    if (_effects.changed) _effects.changed();
}
- (void)controlTextDidBeginEditing:(NSNotification *)obj { (void)obj; self.needsDisplay = YES; }
- (void)controlTextDidEndEditing:(NSNotification *)obj {
    (void)obj;
    if (_kind == BloodSnapEffectCorner) _input.stringValue = @(lround(_effects.radiusRatio*100)).stringValue;
    self.needsDisplay = YES;
}
- (void)controlTextDidChange:(NSNotification *)obj {
    (void)obj;
    if (_kind == BloodSnapEffectCorner) {
        if ([_input.stringValue rangeOfCharacterFromSet:NSCharacterSet.decimalDigitCharacterSet.invertedSet].location != NSNotFound) {
            _input.stringValue = @(lround(_effects.radiusRatio*100)).stringValue;
            return;
        }
        _effects.radiusRatio = MIN(100,MAX(0,_input.integerValue))/100.;
        if (_input.integerValue > 100) _input.stringValue = @"100";
    } else if (_kind == BloodSnapEffectWatermark) {
        _effects.text = _input.stringValue;
        if (!_effects.mark && _effects.text.length) _effects.mark = _effects.preferredMark;
    } else _effects.caption = _input.stringValue;
    [self publish];
}
- (BOOL)control:(NSControl *)control textView:(NSTextView *)editor doCommandBySelector:(SEL)command {
    (void)control; (void)editor;
    if (command == @selector(cancelOperation:) || command == @selector(insertNewline:)) {
        [self.window makeFirstResponder:self.superview];
        if (command == @selector(cancelOperation:)) [_effects dismiss];
        return YES;
    }
    return NO;
}
- (NSInteger)hit:(NSPoint)p {
    if (NSPointInRect(p,self.well)) return 3;
    if (_kind == BloodSnapEffectCorner) return p.x >= 5 && p.x <= 115 ? 1 : 0;
    if (_kind == BloodSnapEffectBackdrop) {
        if (p.x<7 || p.x>=211) return 0;
        if (p.y>=5 && p.y<=31) return 10+(NSInteger)((p.x-7)/34);
        if (p.y>=35 && p.y<=57) return 20+(NSInteger)((p.x-7)/51);
        return 0;
    }
    if (p.y>=5 && p.y<=27 && p.x>=7 && p.x<148) return p.x<46 ? 5 : p.x<96 ? 6 : 7;
    if (NSPointInRect(p,NSMakeRect(155,5,56,22))) return 4;
    if (p.x < 53 || p.x > 174) return 0;
    return fabs(p.y-65)<=9 ? 1 : fabs(p.y-85)<=9 ? 2 : 0;
}
- (void)mouseMoved:(NSEvent *)event {
    NSInteger hit = [self hit:[self convertPoint:event.locationInWindow fromView:nil]];
    if (_hover != hit) { _hover = hit; self.needsDisplay = YES; }
}
- (void)mouseExited:(NSEvent *)event { (void)event; _hover = 0; self.needsDisplay = YES; }
- (void)adjust:(NSInteger)row ratio:(CGFloat)ratio {
    ratio = MIN(1,MAX(0,ratio));
    if (_kind == BloodSnapEffectCorner) {
        _effects.radiusRatio = ratio;
        _input.stringValue = @(lround(ratio*100)).stringValue;
    } else {
        if (!_effects.mark) _effects.mark = _effects.preferredMark;
        if (row == 1) _effects.sizeLevel = 1 + lround(ratio*99);
        else _effects.opacity = .15 + .85*ratio;
    }
    [self publish];
}
- (void)mouseDown:(NSEvent *)event {
    NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
    NSInteger hit = [self hit:p];
    if (hit == 3) { [self.window makeFirstResponder:_input]; return; }
    [self.window makeFirstResponder:self.superview];
    if (_kind == BloodSnapEffectBackdrop) {
        if (hit>=20) {
            _effects.aspect=hit-20;
            if (!_effects.backdrop) _effects.backdrop=1;
        } else if (hit>=10) _effects.backdrop=hit-10;
    } else if (hit == 1 || hit == 2) {
        _drag = hit;
        [self mouseDragged:event];
        return;
    } else if (hit >= 5) {
        _effects.mark = hit-5;
        if (_effects.mark) _effects.preferredMark = _effects.mark;
    } else if (hit == 4) {
        _effects.date = !_effects.date;
        if (_effects.date && !_effects.mark) _effects.mark = _effects.preferredMark;
    }
    [self publish];
}
- (void)mouseDragged:(NSEvent *)event {
    if (!_drag) return;
    CGFloat x = [self convertPoint:event.locationInWindow fromView:nil].x;
    [self adjust:_drag ratio:_kind==BloodSnapEffectCorner ? (x-13)/94 : (x-61)/105];
}
- (void)mouseUp:(NSEvent *)event { (void)event; _drag = 0; self.needsDisplay = YES; }
- (void)scrollWheel:(NSEvent *)event {
    NSInteger hit = [self hit:[self convertPoint:event.locationInWindow fromView:nil]];
    if ((hit != 1 && hit != 2) || event.scrollingDeltaY == 0) return;
    CGFloat step = event.scrollingDeltaY > 0 ? 1 : -1;
    if (_kind == BloodSnapEffectCorner) [self adjust:1 ratio:_effects.radiusRatio+step/100];
    else if (hit == 1) [self adjust:1 ratio:(_effects.sizeLevel-1+step)/99.];
    else [self adjust:2 ratio:(_effects.opacity-.15+step/100)/.85];
}
@end
