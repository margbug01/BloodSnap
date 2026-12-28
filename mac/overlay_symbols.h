#pragma once
#import <AppKit/AppKit.h>

// Trim the transparent margins before centering the ink on the device pixel grid.
static CGImageRef bloodsnap_ink_mask(NSString *name, CGFloat size, NSFontWeight weight, CGFloat scale) {
    NSImage *image;
    // Keep the text tool as T even when SF Symbols localizes "character".
    if ([name isEqual:@"bloodsnap.text"]) {
        image = [NSImage imageWithSize:NSMakeSize(size*1.5,size*1.4) flipped:YES drawingHandler:^BOOL(__unused NSRect rect) {
            [@"T" drawAtPoint:NSZeroPoint withAttributes:@{
                NSFontAttributeName: [NSFont systemFontOfSize:size*1.2 weight:NSFontWeightSemibold],
                NSForegroundColorAttributeName: NSColor.blackColor
            }];
            return YES;
        }];
    } else if ([name isEqual:@"bloodsnap.formula"]) {
        image = [NSImage imageWithSize:NSMakeSize(size*2,size*1.6) flipped:YES drawingHandler:^BOOL(__unused NSRect rect) {
            NSFontDescriptor *serif = [[NSFont systemFontOfSize:size*1.12 weight:NSFontWeightSemibold].fontDescriptor fontDescriptorWithDesign:NSFontDescriptorSystemDesignSerif];
            serif = [serif fontDescriptorWithSymbolicTraits:serif.symbolicTraits|NSFontDescriptorTraitItalic];
            [@"fx" drawAtPoint:NSMakePoint(size*.3,0) withAttributes:@{
                NSFontAttributeName: [NSFont fontWithDescriptor:serif size:size*1.12],
                NSForegroundColorAttributeName: NSColor.blackColor
            }];
            return YES;
        }];
    } else if ([name isEqual:@"bloodsnap.longshot"]) {
        image = [NSImage imageWithSize:NSMakeSize(size,size) flipped:YES drawingHandler:^BOOL(NSRect rect) {
            CGContextRef c=NSGraphicsContext.currentContext.CGContext;
            CGContextScaleCTM(c,NSWidth(rect)/16,NSHeight(rect)/16);
            CGContextSetStrokeColorWithColor(c,NSColor.blackColor.CGColor);
            CGContextSetLineWidth(c,1.62); CGContextSetLineCap(c,kCGLineCapRound); CGContextSetLineJoin(c,kCGLineJoinRound);
            CGContextMoveToPoint(c,1.9,8.6); CGContextAddLineToPoint(c,1.9,3.25);
            CGContextAddArcToPoint(c,1.9,2,3.15,2,1.25); CGContextAddLineToPoint(c,12.85,2);
            CGContextAddArcToPoint(c,14.1,2,14.1,3.25,1.25); CGContextAddLineToPoint(c,14.1,8.6); CGContextStrokePath(c);
            CGContextStrokeEllipseInRect(c,CGRectMake(2.95,10.6,3.9,3.9));
            CGContextStrokeEllipseInRect(c,CGRectMake(9.15,10.6,3.9,3.9));
            CGContextMoveToPoint(c,6.25,11.05); CGContextAddLineToPoint(c,10.95,5.55);
            CGContextMoveToPoint(c,9.75,11.05); CGContextAddLineToPoint(c,5.05,5.55); CGContextStrokePath(c);
            return YES;
        }];
    } else {
        NSImage *symbol = [NSImage imageWithSystemSymbolName:name accessibilityDescription:nil];
        if (!symbol && [name isEqual:@"translate"]) {
            symbol = [NSImage imageWithSystemSymbolName:@"globe" accessibilityDescription:nil];
        }
        image = [symbol imageWithSymbolConfiguration:[NSImageSymbolConfiguration configurationWithPointSize:size weight:weight]];
    }
    NSInteger w = ceil(image.size.width * scale) + 8*scale, h = ceil(image.size.height * scale) + 8*scale;
    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL pixelsWide:w pixelsHigh:h bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:4*w bitsPerPixel:32];
    if (!rep || !image) return NULL;
    rep.size = NSMakeSize(w/scale,h/scale);
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithBitmapImageRep:rep];
    NSGraphicsContext.currentContext.imageInterpolation = NSImageInterpolationHigh;
    [image drawInRect:NSMakeRect(4,4,image.size.width,image.size.height)];
    [NSGraphicsContext restoreGraphicsState];
    NSInteger left=w,top=h,right=-1,bottom=-1;
    const uint8_t *a = rep.bitmapData+3;
    for (NSInteger y=0; y<h; y++) for (NSInteger x=0; x<w; x++) {
        if (a[(x+y*w)*4] <= 2) continue;
        left=MIN(left,x); right=MAX(right,x); top=MIN(top,y); bottom=MAX(bottom,y);
    }
    if (right<left) return NULL;
    CGContextRef mask=CGBitmapContextCreate(NULL,right-left+1,bottom-top+1,8,0,NULL,(CGBitmapInfo)kCGImageAlphaOnly);
    if (!mask) return NULL;
    uint8_t *dst=CGBitmapContextGetData(mask);
    for (NSInteger y=top; y<=bottom; y++) for (NSInteger x=left; x<=right; x++)
        dst[(y-top)*CGBitmapContextGetBytesPerRow(mask)+x-left]=a[(x+y*w)*4];
    CGImageRef result=CGBitmapContextCreateImage(mask);
    CGContextRelease(mask);
    return result;
}

static void bloodsnap_draw_ink(CGContextRef c, NSString *name, CGFloat size, NSFontWeight weight, NSPoint center, NSColor *tint) {
    static NSCache *cache;
    if (!cache) { cache=[NSCache new]; cache.countLimit=128; }
    CGFloat scale=MAX(1,round(fabs(CGContextGetCTM(c).a)));
    NSString *key=[NSString stringWithFormat:@"%@/%.2f/%.2f/%.0f",name,size,weight,scale];
    id mask=[cache objectForKey:key];
    if (!mask) {
        mask=CFBridgingRelease(bloodsnap_ink_mask(name,size,weight,scale));
        if (!mask) return;
        [cache setObject:mask forKey:key];
    }
    CGImageRef cg=(__bridge CGImageRef)mask;
    CGFloat w=CGImageGetWidth(cg)/scale,h=CGImageGetHeight(cg)/scale;
    CGRect dest=CGRectMake(round((center.x-w/2)*scale)/scale,round((center.y-h/2)*scale)/scale,w,h);
    CGContextSaveGState(c);
    CGContextSetInterpolationQuality(c,kCGInterpolationNone);
    CGContextTranslateCTM(c,0,2*CGRectGetMidY(dest));
    CGContextScaleCTM(c,1,-1);
    CGContextClipToMask(c,dest,cg);
    CGContextSetFillColorWithColor(c,tint.CGColor);
    CGContextFillRect(c,dest);
    CGContextRestoreGState(c);
}
