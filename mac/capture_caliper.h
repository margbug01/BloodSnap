#pragma once

// Sample only the two one-pixel strips that intersect the cursor.
static NSRange bloodsnap_color_run(CGImageRef image, CGRect line, NSUInteger cursor) {
    CGImageRef patch = CGImageCreateWithImageInRect(image,line);
    if (!patch) return NSMakeRange(cursor,1);
    size_t w = CGImageGetWidth(patch), h = CGImageGetHeight(patch);
    CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
    CGContextRef ctx = CGBitmapContextCreate(NULL,w,h,8,w*4,space,(CGBitmapInfo)kCGImageAlphaNoneSkipLast);
    CGColorSpaceRelease(space);
    if (ctx) CGContextDrawImage(ctx,CGRectMake(0,0,w,h),patch);
    CGImageRelease(patch);
    if (!ctx) return NSMakeRange(cursor,1);
    const uint8_t *pixels = CGBitmapContextGetData(ctx);
    const uint8_t *center = pixels + cursor*4;
    NSInteger lo=cursor, hi=cursor;
    for (NSInteger step=-1; step<=1; step+=2) {
        for (NSInteger i=(NSInteger)cursor+step; i>=0 && i<(NSInteger)(w*h); i+=step) {
            const uint8_t *p = pixels + 4*i;
            if (abs(p[0]-center[0])+abs(p[1]-center[1])+abs(p[2]-center[2])>30) break;
            if (step<0) lo=i; else hi=i;
        }
    }
    CGContextRelease(ctx);
    return NSMakeRange(lo,hi-lo+1);
}

@interface BloodSnapCaliper : CAShapeLayer
- (NSRect)measure:(CGImageRef)image point:(NSPoint)pt bounds:(NSRect)bounds;
@end
@implementation BloodSnapCaliper {
    CATextLayer *_label;
}
- (instancetype)init {
    if ((self=[super init])) {
        self.strokeColor=NSColor.systemPinkColor.CGColor;
        self.lineWidth=1;
        self.zPosition=69;
        _label=[CATextLayer layer];
        _label.backgroundColor=[NSColor colorWithWhite:.1 alpha:.9].CGColor;
        _label.foregroundColor=NSColor.whiteColor.CGColor;
        _label.fontSize=12;
        _label.cornerRadius=5;
        _label.contentsScale=2;
        _label.alignmentMode=kCAAlignmentCenter;
        [self addSublayer:_label];
    }
    return self;
}
- (NSRect)measure:(CGImageRef)image point:(NSPoint)pt bounds:(NSRect)bounds {
    NSInteger w=CGImageGetWidth(image), h=CGImageGetHeight(image);
    CGFloat sx=w/NSWidth(bounds), sy=h/NSHeight(bounds);
    NSInteger x=MAX(0,MIN(w-1,floor(pt.x*sx))), y=MAX(0,MIN(h-1,floor(pt.y*sy)));
    NSRange horizontal=bloodsnap_color_run(image,CGRectMake(0,y,w,1),x);
    NSRange vertical=bloodsnap_color_run(image,CGRectMake(x,0,1,h),y);
    NSRect r=NSMakeRect(horizontal.location/sx,vertical.location/sy,horizontal.length/sx,vertical.length/sy);
    CGMutablePathRef path=CGPathCreateMutable();
    CGPathMoveToPoint(path,NULL,NSMinX(r),pt.y);
    CGPathAddLineToPoint(path,NULL,NSMaxX(r),pt.y);
    CGPathMoveToPoint(path,NULL,pt.x,NSMinY(r));
    CGPathAddLineToPoint(path,NULL,pt.x,NSMaxY(r));
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    self.path=path;
    _label.string=[NSString stringWithFormat:@"%lu × %lu px",(unsigned long)horizontal.length,(unsigned long)vertical.length];
    _label.frame=CGRectMake(MAX(0,MIN(NSWidth(bounds)-122,pt.x+12)),pt.y+36<NSHeight(bounds)?pt.y+12:pt.y-32,122,19);
    [CATransaction commit];
    CGPathRelease(path);
    return r;
}
@end
