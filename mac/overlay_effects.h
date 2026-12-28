#pragma once
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
#import <CoreText/CoreText.h>
void bloodsnap_detect_sensitive(CGImageRef crop, CGFloat scale, void (^completion)(NSArray<NSValue *> *));

typedef NS_ENUM(NSInteger, BloodSnapEffectKind) { BloodSnapEffectWatermark, BloodSnapEffectCorner, BloodSnapEffectBackdrop };
typedef NS_ENUM(NSInteger, BloodSnapMarkStyle) { BloodSnapMarkOff, BloodSnapMarkCorner, BloodSnapMarkTiled };
static const CGFloat kSideDiameter = 36, kSidePitch = 40;
static NSRect bloodsnap_side_button(NSRect frame, NSInteger slot) {
    // Backdrop is always last. Pin editing omits window snapping.
    CGFloat y = slot==3 ? NSMaxY(frame)-kSideDiameter : NSMinY(frame)+slot*kSidePitch;
    return NSMakeRect(NSMinX(frame),y,kSideDiameter,kSideDiameter);
}
static NSInteger bloodsnap_effect_slot(BloodSnapEffectKind kind) {
    return kind==BloodSnapEffectCorner ? 0 : kind==BloodSnapEffectWatermark ? 1 : 3;
}
@class BloodSnapEffectPanel;
@interface BloodSnapOverlayEffects : NSObject
@property(nonatomic, copy) void (^changed)(void);
@property(nonatomic, readonly) BOOL active;
@property(nonatomic, strong) BloodSnapEffectPanel *panel;
@property(nonatomic) NSRect pillFrame;
@property(nonatomic) BloodSnapMarkStyle mark, preferredMark;
@property(nonatomic, copy) NSString *text, *caption;
@property(nonatomic) BOOL date, english, traditional;
@property(nonatomic) CGFloat opacity, radiusRatio;
@property(nonatomic) NSInteger sizeLevel, backdrop, aspect;
- (void)toggle:(BloodSnapEffectKind)kind inView:(NSView *)view selection:(NSRect)selection;
- (BOOL)dismiss;
- (void)reset;
- (CGImageRef)newImage:(CGImageRef)crop scale:(CGFloat)scale CF_RETURNS_RETAINED;
@end

@interface BloodSnapEffectPanel : NSView <NSTextFieldDelegate>
@property(nonatomic, weak) BloodSnapOverlayEffects *effects;
@property(nonatomic) BloodSnapEffectKind kind;
@property(nonatomic, strong) NSTextField *input;
- (instancetype)initWithEffects:(BloodSnapOverlayEffects *)effects kind:(BloodSnapEffectKind)kind;
@end

static NSColor *bloodsnap_fx_color(unsigned rgb) {
    return [NSColor colorWithSRGBRed:(rgb >> 16) / 255. green:(rgb >> 8 & 255) / 255. blue:(rgb & 255) / 255. alpha:1];
}

static const unsigned bloodsnap_gradients[][3] = {
    {0x4338ca,0x7e22ce,0x0ea5e9}, {0xf43f5e,0xf97316,0xfbbf24}, {0x0d9488,0x10b981,0x6ee7b7},
    {0xecf0f6,0xd6deeb,0xc9d3e3}, {0x222734,0x141720,0x0d0f16}
};

static void bloodsnap_fx_gradient(CGContextRef ctx, CGRect r, NSInteger style, BOOL flipped) {
    const unsigned *colors = bloodsnap_gradients[style - 1];
    NSMutableArray *stops = [NSMutableArray array];
    for (int i = 0; i < 3; i++) [stops addObject:(__bridge id)bloodsnap_fx_color(colors[i]).CGColor];
    CGColorSpaceRef space = flipped ? NULL : CGBitmapContextGetColorSpace(ctx);
    CGGradientRef gradient = CGGradientCreateWithColors(space, (__bridge CFArrayRef)stops, NULL);
    CGContextDrawLinearGradient(ctx, gradient, CGPointMake(CGRectGetMinX(r), flipped ? CGRectGetMinY(r) : CGRectGetMaxY(r)),
                              CGPointMake(CGRectGetMaxX(r), flipped ? CGRectGetMaxY(r) : CGRectGetMinY(r)), 0);
    CGGradientRelease(gradient);
}

static CTLineRef bloodsnap_fx_line(NSString *text, NSFont *font, NSColor *color) {
    NSAttributedString *s = [[NSAttributedString alloc] initWithString:text attributes:@{
        NSFontAttributeName:font, (__bridge NSString *)kCTForegroundColorAttributeName:(__bridge id)color.CGColor}];
    return CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)s);
}

static BOOL bloodsnap_fx_dark(CGImageRef image) {
    uint8_t pixels[36][4] = {0};
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef c = CGBitmapContextCreate(pixels, 6, 6, 8, 24, space, (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(space);
    if (!c) return NO;
    CGContextSetInterpolationQuality(c, kCGInterpolationNone);
    CGContextDrawImage(c, CGRectMake(0, 0, 6, 6), image);
    CGContextRelease(c);
    double sum = 0;
    for (int i = 0; i < 36; i++) sum += .2126 * pixels[i][0] + .7152 * pixels[i][1] + .0722 * pixels[i][2];
    return sum < .52 * 36 * 255;
}

// Keep the corner badge inside the arc even for capsule-shaped crops.
static CGPoint bloodsnap_badge_inset(CGFloat w, CGFloat h, CGFloat radius, CGFloat margin, CGFloat height) {
    CGFloat ph = MIN(height, MAX(1, h - 2 * margin)), rp = .48 * ph;
    CGFloat diff = radius - margin - rp;
    if (diff <= .5) return CGPointMake(margin, margin);
    CGFloat limit = MAX(margin, (h - ph) * .5);
    CGFloat y = MIN(limit, margin + diff * (1 - sqrt(.5)));
    for (;;) {
        CGFloat dy = MAX(0, MAX(radius - y - rp, y + ph - rp - h + radius));
        CGFloat x = MAX(margin, radius - rp - sqrt(MAX(0, diff * diff - dy * dy)));
        if (w - 2*x >= MIN(w - 2*margin, 48) || y >= MIN(limit, radius - rp)) return CGPointMake(x, y);
        y = MIN(limit, radius - rp);
    }
}

static void bloodsnap_fx_watermark(CGContextRef ctx, BloodSnapOverlayEffects *fx, CGFloat w, CGFloat h, CGFloat radius, BOOL dark) {
    NSString *text = [fx.text stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (!text.length) text = @"BloodSnap";
    if (fx.date) {
        NSDateFormatter *format = [NSDateFormatter new];
        format.locale = [NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"];
        format.dateFormat = @"yyyy.MM.dd";
        text = [text stringByAppendingFormat:@" · %@", [format stringFromDate:NSDate.date]];
    }
    CGFloat ref = MIN(sqrt(w*h), MIN(w,h)*2.2), mul = fx.sizeLevel == 40 ? 1 : .32 * pow(5.8/.32, (fx.sizeLevel-1)/99.);
    CGFloat margin = MAX(4, MIN(round(10*pow(ref/520,.55)), floor(MIN(w,h)*.08)));
    CGFloat alpha = fx.opacity, maxH = MAX(12, h - margin*2);
    BOOL tiled = fx.mark == BloodSnapMarkTiled;
    CGFloat base = tiled ? 20*sqrt(ref/520) : 13.5*pow(ref/520,.46);
    if (ref > 1600) base *= pow(ref/1600, tiled ? .22 : .25);
    CGFloat cap = tiled ? MAX(10, MIN(260, round(MIN(MAX(w,h)*.24, ref*.30)))) : MAX(7, MIN(200, floor(maxH*.58)));
    CGFloat size = MIN(cap, MAX(6, round(base*mul*2)/2));
    NSColor *ink = tiled && !dark ? [NSColor colorWithSRGBRed:.10 green:.12 blue:.18 alpha:.20*alpha]
                               : [NSColor colorWithSRGBRed:1 green:1 blue:1 alpha:(tiled ? .24 : .92)*alpha];
    CGContextSetTextMatrix(ctx, CGAffineTransformIdentity);
    for (int attempt = 0; ; attempt++) {
        CTFontRef font = CTFontCreateUIFontForLanguage(kCTFontUIFontEmphasizedSystem, size, NULL);
        CTLineRef line = bloodsnap_fx_line(text, (__bridge NSFont *)font, ink);
        CFRelease(font);
        CGFloat asc, desc, tw = CTLineGetTypographicBounds(line, &asc, &desc, NULL);
        if (tiled) {
            CGFloat diag = hypot(w,h), maxWidth = MAX(44, diag * (.68 + .24*MIN(1, MAX(0,(mul-1)/2))));
            tw = MAX(16, tw);
            if (!attempt && tw > maxWidth && size > 6) {
                size = MAX(6, floor(size * maxWidth / tw * 2) / 2);
                CFRelease(line);
                continue;
            }
            CGFloat dx = MAX(tw + size*1.8, size*4.8), dy = MAX(size*3.2, 22);
            int rows = ceil(.65*diag/dy)+1, cols = ceil((.65*diag+tw)/dx)+1;
            CGContextClipToRect(ctx, CGRectMake(0,0,w,h));
            CGContextTranslateCTM(ctx, w*.5, h*.5);
            CGContextRotateCTM(ctx, -24*M_PI/180);
            for (int y=-rows; y<=rows; y++) for (int x=-cols; x<=cols; x++) {
                CGContextSetTextPosition(ctx, x*dx + (y&1)*dx*.5 - tw*.5, y*dy - (asc-desc)*.5);
                CTLineDraw(line, ctx);
            }
        } else {
            CGRect glyphs = CTLineGetBoundsWithOptions(line, kCTLineBoundsUseGlyphPathBounds);
            if (glyphs.size.height < 1 || glyphs.size.width < 1) glyphs = CGRectMake(0,-desc,tw,asc+desc);
            CGFloat fullW = tw + 2*MAX(4, round(size*.54));
            CGFloat fullH = MAX(12, round(MAX(size*.85,glyphs.size.height)+size*.56)), ph = MIN(fullH,maxH);
            CGPoint inset = bloodsnap_badge_inset(w,h,radius,margin,ph);
            CGFloat maxW = MAX(16, MIN(w-2*inset.x, floor(w*(.82+.18*MIN(1,MAX(0,(mul-1)/1.5))))));
            if (size > 5 && attempt < 4 && ((fullW > maxW && attempt < 3) || fullH > maxH)) {
                CGFloat fit = fullW > maxW && attempt < 3 ? (maxW-2)/fullW : maxH/fullH;
                size = MAX(5, floor(size*fit*2)/2);
                CFRelease(line);
                continue;
            }
            CGFloat pw = MIN(maxW, MAX(16,round(fullW))), r = MIN(ph*.48,pw*.5);
            CGRect pill = CGRectMake(w-inset.x-pw,inset.y,pw,ph);
            CGPathRef path = CGPathCreateWithRoundedRect(pill,r,r,NULL);
            CGContextSetFillColorWithColor(ctx, [NSColor colorWithSRGBRed:.06 green:.08 blue:.12 alpha:(dark?.58:.48)*alpha].CGColor);
            CGContextSetStrokeColorWithColor(ctx, [NSColor colorWithSRGBRed:1 green:1 blue:1 alpha:.22*alpha].CGColor);
            CGContextSetLineWidth(ctx, .8);
            CGContextAddPath(ctx,path); CGContextDrawPath(ctx,kCGPathFillStroke);
            CGContextAddPath(ctx,path); CGContextClip(ctx); CGPathRelease(path);
            CGContextSetTextPosition(ctx, CGRectGetMidX(pill)-CGRectGetMidX(glyphs), CGRectGetMidY(pill)-CGRectGetMidY(glyphs));
            CTLineDraw(line,ctx);
        }
        CFRelease(line);
        break;
    }
}

@implementation BloodSnapOverlayEffects
- (instancetype)init {
    if ((self = [super init])) {
        _preferredMark = BloodSnapMarkCorner;
        _sizeLevel = 40; _opacity = .78; _text = @""; _caption = @"";
    }
    return self;
}
- (BOOL)active { return _mark || _backdrop || _radiusRatio > .005; }
- (void)reset {
    [self dismiss];
    _mark = BloodSnapMarkOff; _backdrop = 0; _radiusRatio = 0;
    if (_changed) _changed();
}
- (BOOL)dismiss {
    if (!_panel) return NO;
    if (_panel.input.currentEditor) [_panel.window makeFirstResponder:_panel.superview];
    [_panel removeFromSuperview];
    _panel = nil;
    if (_changed) _changed();
    return YES;
}
- (void)toggle:(BloodSnapEffectKind)kind inView:(NSView *)view selection:(NSRect)selection {
    BOOL same = _panel && _panel.kind == kind;
    [self dismiss];
    if (NSApp.currentEvent.type != NSEventTypeScrollWheel && (NSEvent.modifierFlags & NSEventModifierFlagOption)) {
        if (kind == BloodSnapEffectWatermark) _mark = BloodSnapMarkOff;
        if (kind == BloodSnapEffectCorner) _radiusRatio = 0;
        if (kind == BloodSnapEffectBackdrop) _backdrop = 0;
    } else {
        if (same) return;
        if (kind == BloodSnapEffectWatermark && !_mark) _mark = _preferredMark;
        if (kind == BloodSnapEffectBackdrop && !_backdrop) _backdrop = 1;
        _panel = [[BloodSnapEffectPanel alloc] initWithEffects:self kind:kind];
        NSSize size = _panel.frame.size;
        CGFloat x = NSMaxX(selection) + 46, y = NSMidY(selection) - size.height/2;
        if (!NSIsEmptyRect(_pillFrame)) {
            x = NSMaxX(_pillFrame) + 8;
            if (x + size.width > NSWidth(view.bounds)-6) x = NSMinX(_pillFrame)-size.width-8;
            y = NSMidY(bloodsnap_side_button(_pillFrame,bloodsnap_effect_slot(kind))) - size.height/2;
        } else if (x + size.width > NSWidth(view.bounds)-6) {
            x = NSMinX(selection)-size.width-46;
        }
        [_panel setFrameOrigin:NSMakePoint(round(MAX(6,MIN(x,NSWidth(view.bounds)-size.width-6))),
                                          round(MAX(6,MIN(y,NSHeight(view.bounds)-size.height-6))))];
        [view addSubview:_panel];
    }
    if (_changed) _changed();
}
- (CGImageRef)newImage:(CGImageRef)crop scale:(CGFloat)scale {
    if (!crop || !self.active) return CGImageRetain(crop);
    scale = MAX(1, scale);
    CGFloat w = CGImageGetWidth(crop), h = CGImageGetHeight(crop);
    CGFloat radius = _radiusRatio > .005 ? _radiusRatio * MIN(w,h)*.5 : 0;
    if (radius <= .5*scale) radius = _backdrop ? MIN(12*scale,MIN(w,h)*.5) : 0;
    CGFloat pad = _backdrop ? round(round(MIN(68,MAX(32,MIN(w,h)*.12/scale)))*scale) : 0;
    CGFloat W = w + 2*pad, H = h + 2*pad;
    if (_backdrop && _aspect) {
        CGFloat ratio = _aspect == 1 ? 16./9 : _aspect == 2 ? 4./3 : 1;
        if (W/H < ratio) W = round(H*ratio); else H = round(W/ratio);
    }
    if (W*H > 128*1024*1024) return NULL;
    CGColorSpaceRef source = CGImageGetColorSpace(crop);
    CGColorSpaceRef space = source && CGColorSpaceGetModel(source) == kCGColorSpaceModelRGB && CGColorSpaceSupportsOutput(source)
        ? CGColorSpaceRetain(source) : CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = CGBitmapContextCreate(NULL,W,H,8,0,space,(CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(space);
    if (!ctx) return NULL;
    CGRect card = CGRectMake(floor((W-w)/2),floor((H-h)/2),w,h);
    CGPathRef path = CGPathCreateWithRoundedRect(card,radius,radius,NULL);
    if (_backdrop) {
        bloodsnap_fx_gradient(ctx,CGRectMake(0,0,W,H),_backdrop,NO);
        CGContextSaveGState(ctx);
        CGContextSetShadowWithColor(ctx,CGSizeMake(0,-10*scale),28*scale,[NSColor colorWithWhite:0 alpha:.36].CGColor);
        CGContextBeginTransparencyLayerWithRect(ctx,card,NULL);
    }
    CGContextSaveGState(ctx);
    if (radius > 0) { CGContextAddPath(ctx,path); CGContextClip(ctx); }
    CGContextSetInterpolationQuality(ctx,kCGInterpolationNone);
    CGContextDrawImage(ctx, card, crop);
    if (_mark) {
        CGContextTranslateCTM(ctx,card.origin.x,card.origin.y);
        CGContextScaleCTM(ctx,scale,scale);
        bloodsnap_fx_watermark(ctx,self,w/scale,h/scale,radius/scale,bloodsnap_fx_dark(crop));
    }
    CGContextRestoreGState(ctx);
    if (_backdrop) {
        CGContextEndTransparencyLayer(ctx);
        CGContextRestoreGState(ctx);
        CGContextSetGrayStrokeColor(ctx,1,.24); CGContextSetLineWidth(ctx,MAX(1,.85*scale));
        CGContextAddPath(ctx,path); CGContextStrokePath(ctx);
        NSString *caption = [_caption stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
        if (caption.length) {
            NSColor *color = _backdrop == 4 ? [NSColor colorWithSRGBRed:.12 green:.16 blue:.24 alpha:.56] : [NSColor colorWithWhite:1 alpha:.68];
            CTLineRef line = bloodsnap_fx_line(caption,[NSFont systemFontOfSize:11.5*scale weight:NSFontWeightSemibold],color);
            CGFloat descent, width = CTLineGetTypographicBounds(line,NULL,&descent,NULL);
            CGContextSetTextMatrix(ctx,CGAffineTransformIdentity);
            CGContextSetTextPosition(ctx,MAX(14*scale,W-width-14*scale),10*scale+descent);
            CTLineDraw(line,ctx); CFRelease(line);
        }
    }
    CGPathRelease(path);
    CGImageRef image = CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    return image;
}
@end

#import "overlay_effect_panel.h"
