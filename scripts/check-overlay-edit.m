// Offline AppKit and Vision checks. All windows stay off screen.
#import "mac_overlay.m"
#import "overlay_redaction.h"
#import <libproc.h>

static CGContextRef bitmap(size_t w, size_t h) {
    CGColorSpaceRef space=CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx=CGBitmapContextCreate(NULL,w,h,8,w*4,space,(CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(space);
    assert(ctx);
    CGContextSetGrayFillColor(ctx,1,1);
    CGContextFillRect(ctx,CGRectMake(0,0,w,h));
    return ctx;
}

static void checkSensitive(void) {
    NSArray *lines=@[@"110105 19491231 002X",@"6222 0200 0000 0000 123",@"+86 138 0013 8000",@"sample+test @ example . org",@"2026-12-28  14:30"];
    CGFloat ends[5];
    CGContextRef ctx=bitmap(900,500);
    for (NSUInteger i=0;i<lines.count;i++) {
        CTLineRef line=bloodsnap_fx_line(lines[i],[NSFont systemFontOfSize:38],NSColor.blackColor);
        CGContextSetTextPosition(ctx,30,430-100*i);
        ends[i]=30+CTLineGetTypographicBounds(line,NULL,NULL,NULL);
        CTLineDraw(line,ctx);
        CFRelease(line);
    }
    CGImageRef image=CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    NSArray *boxes=bloodsnap_sensitive_regions(image,1);
    CGImageRelease(image);
    NSUInteger mask=0;
    for (NSValue *v in boxes) {
        int row=(int)(NSMidY(v.rectValue)*5);
        assert(row>=0 && row<4);
        if (NSMinX(v.rectValue)*900<=38 && NSMaxX(v.rectValue)*900>=ends[row]-8) mask|=1u<<row;
    }
    assert(mask==15);
    for (NSUInteger i=0;i<4;i++) {
        BOOL full=NO;
        for (NSRegularExpression *rule in bloodsnap_sensitive_rules()) {
            NSRange range=NSMakeRange(0,[lines[i] length]);
            if (NSEqualRanges(range,[rule rangeOfFirstMatchInString:lines[i] options:0 range:range])) full=YES;
        }
        assert(full);
    }
}

static void checkLargeEffects(void) {
    size_t w=7680,h=4320;
    CGContextRef ctx=bitmap(w,h);
    uint8_t *pixels=CGBitmapContextGetData(ctx);
    for (size_t x=0;x<w*h;x++) pixels[x*4]=x%2 ? 255 : 0;
    CGRect all=CGRectMake(0,0,w/2,h/2);
    struct rusage_info_v4 before={0}, after={0};
    assert(!proc_pid_rusage(getpid(),RUSAGE_INFO_V4,(rusage_info_t *)&before));
    assert(bloodsnap_apply_rgba_effect(ctx,BLOODSNAP_CMD_MOSAIC,all,2,12));
    assert(pixels[0]==127 && pixels[w*h*4-4]==127);
    for (size_t x=0;x<w*h;x++) pixels[x*4]=x%2 ? 255 : 0;
    assert(bloodsnap_apply_rgba_effect(ctx,BLOODSNAP_CMD_BLUR,all,2,24));
    assert(pixels[0]>0 && pixels[w*h*4-4]<255);
    CGContextRelease(ctx);
    assert(!proc_pid_rusage(getpid(),RUSAGE_INFO_V4,(rusage_info_t *)&after));
    printf("8K mosaic and blur passed, input footprint %.2f MiB, process peak %.2f MiB\n",before.ri_phys_footprint/1048576.,after.ri_lifetime_max_phys_footprint/1048576.);
}

static void checkBlur(void) {
    size_t width=1139, height=1307, stride=width*4;
    CGContextRef ctx=bitmap(width,height);
    uint8_t *pixels=CGBitmapContextGetData(ctx);
    for (size_t i=0;i<stride*height;i++) pixels[i]=(uint8_t)(i*37+i/83);
    uint8_t *expected=malloc(stride*height), *intermediate=malloc(stride*height);
    assert(expected && intermediate);
    memcpy(expected,pixels,stride*height);
    for (int radius=1;radius<=48;radius+=47) {
        vImage_Buffer src={expected+11*stride+28,1281,1100,stride}, tmp={intermediate,1281,1100,4400};
        int k=radius*2+1;
        assert(!vImageTentConvolve_ARGB8888(&src,&tmp,NULL,0,0,k,k,NULL,kvImageEdgeExtend));
        assert(!vImageTentConvolve_ARGB8888(&tmp,&src,NULL,0,0,k,k,NULL,kvImageEdgeExtend));
        assert(bloodsnap_apply_rgba_effect(ctx,BLOODSNAP_CMD_BLUR,CGRectMake(7,11,1100,1281),1,radius));
        assert(memcmp(expected,pixels,stride*height)==0);
    }
    free(expected); free(intermediate); CGContextRelease(ctx);
}

@interface TestFrame : NSObject
@property double timestamp,targetTimestamp;
@end
@implementation TestFrame
@end

static void checkSnap(BloodSnapOverlayView *view) {
    NSPoint origin=NSMakePoint(-1440,-220);
    NSRect window=NSMakeRect(30,20,600,450), inner=NSMakeRect(80,95,50,50);
    NSArray *global=@[[NSValue valueWithRect:NSMakeRect(-1410,-200,600,450)],
                      [NSValue valueWithRect:NSMakeRect(-1400,-190,300,300)],
                      [NSValue valueWithRect:NSMakeRect(-1360,-125,50,50)],
                      [NSValue valueWithRect:NSMakeRect(-1345,-135,120,80)]];
    NSArray *stack=bloodsnap_snap_stack(bloodsnap_local_snaps(global,origin),NSMakePoint(100,110),window);
    assert(stack.count==3 && NSEqualRects([stack.firstObject rectValue],inner) && NSEqualRects([stack.lastObject rectValue],window));
    [view setValue:@YES forKey:@"hasHoveredSnap"];
    [view setValue:@YES forKey:@"hasAnimatedSnap"];
    [view setValue:stack.firstObject forKey:@"hoveredSnapRect"];
    for (NSNumber *rate in @[@60,@120,@144]) {
        [view setValue:stack.lastObject forKey:@"animatedSnapRect"];
        TestFrame *frame=[TestFrame new];
        for (int i=0;i<rate.intValue/2;i++) {
            frame.timestamp=1+i/rate.doubleValue;
            frame.targetTimestamp=frame.timestamp+1/rate.doubleValue;
            [view onSnapDisplayLink:(id)frame];
            NSRect rect=[[view valueForKey:@"animatedSnapRect"] rectValue];
            assert(NSContainsRect(window,rect) && NSContainsRect(rect,inner));
            if (NSEqualRects(rect,inner)) break;
        }
        assert(NSEqualRects([[view valueForKey:@"animatedSnapRect"] rectValue],inner));
    }
}

static void checkToolbar(void) {
    BloodSnapOverlayToolbarView *bar=[[BloodSnapOverlayToolbarView alloc] initWithLang:BloodSnapLangZhHans scale:2];
    [bar setCanUndo:YES];
    [bar setActiveTool:BloodSnapOverlayToolText];
    assert(bar.layer.contentsScale==2);
    NSUInteger width=NSWidth(bar.bounds)*2, height=NSHeight(bar.bounds)*2;
    CGContextRef ctx=bitmap(width,height);
    CGContextTranslateCTM(ctx,0,height);
    CGContextScaleCTM(ctx,2,-2);
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext=[NSGraphicsContext graphicsContextWithCGContext:ctx flipped:YES];
    [bar drawRect:bar.bounds];
    [NSGraphicsContext restoreGraphicsState];
    uint8_t *data=CGBitmapContextGetData(ctx);
    for (int i=0;i<BLOODSNAP_TOOLBAR_ITEM_COUNT;i++) {
        int action=kBloodSnapToolbarSpecs[i].action_id;
        NSRect rect=[bar buttonRectForAction:action];
        assert(NSContainsRect(bar.bounds,rect));
        assert([bar hitTestActionAtLocalPoint:NSMakePoint(NSMidX(rect),NSMidY(rect)) outButtonRect:NULL]==action);
        int low=255,high=0;
        for (int y=2*NSMinY(rect)+4;y<2*NSMaxY(rect)-4;y++) for (int x=2*NSMinX(rect)+2;x<2*NSMaxX(rect)-2;x++) {
            int sample=data[(width*y+x)*4];
            low=MIN(low,sample); high=MAX(high,sample);
        }
        assert(high-low>15);
    }
    CGContextRelease(ctx);
}

static void checkEditor(int scale) {
    NSRect area=NSMakeRect(0,0,900,550), selection=NSMakeRect(30,20,600,450);
    CGContextRef ctx=bitmap(900*scale,550*scale);
    CGImageRef image=CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    BloodSnapOverlayView *view=[[BloodSnapOverlayView alloc] initWithFrame:area cgImage:image scale:scale colorSpace:BLOODSNAP_CS_SRGB lang:BloodSnapLangZhHans snapRects:@[]];
    CGImageRelease(image);
    NSWindow *window=[[NSWindow alloc] initWithContentRect:area styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
    window.contentView=view;
    checkSnap(view);
    [view setValue:@YES forKey:@"hasSelection"];
    [view setValue:[NSValue valueWithRect:selection] forKey:@"selectionRect"];
    [view syncSelectionChrome];
    [view setActiveToolAndSync:BloodSnapOverlayToolText];
    BloodSnapOverlayAnnotation *text=[BloodSnapOverlayAnnotation new];
    text.tool=BloodSnapOverlayToolText;
    text.startPt=text.endPt=NSMakePoint(590,420);
    [view beginText:text];
    NSTextField *field=[view valueForKey:@"textInput"];
    NSTextView *editor=(id)field.currentEditor;
    assert(editor);
    NSRange current=NSMakeRange(NSNotFound,0);
    [editor setMarkedText:@"zhong" selectedRange:NSMakeRange(5,0) replacementRange:current];
    assert(editor.hasMarkedText);
    [editor doCommandBySelector:@selector(insertNewline:)];
    assert(field.currentEditor==editor && ![[view valueForKey:@"annotations"] count]);
    [editor insertText:@"中文" replacementRange:current];
    [editor doCommandBySelector:@selector(insertLineBreak:)];
    NSString *tail=[@"" stringByPaddingToLength:80 withString:@"长文字编辑" startingAtIndex:0];
    [editor insertText:tail replacementRange:current];
    assert(NSHeight(field.frame)>text.fontSize*3);
    [editor doCommandBySelector:@selector(insertNewline:)];
    assert([text.text isEqual:[@"中文\n" stringByAppendingString:tail]]);
    assert(NSContainsRect(selection,text.geometry) && NSHeight(text.geometry)>text.fontSize*3);
    CGImageRef output=[view newFinishedImage];
    assert(output && CGImageGetWidth(output)==600u*scale && CGImageGetHeight(output)==450u*scale);
    NSBitmapImageRep *rep=[[NSBitmapImageRep alloc] initWithCGImage:output];
    CGImageRelease(output);
    int rows=0;
    for (NSInteger y=0;y<rep.pixelsHigh;y++) {
        for (NSInteger x=0;x<rep.pixelsWide;x+=4) if ([rep colorAtX:x y:y].greenComponent<.7) { rows++; break; }
    }
    assert(rows>text.fontSize*2*scale);
    BloodSnapOverlayEffects *fx=[view valueForKey:@"effects"];
    fx.radiusRatio=.38;
    output=[view newFinishedImage];
    rep=[[NSBitmapImageRep alloc] initWithCGImage:output];
    assert([rep colorAtX:0 y:0].alphaComponent==0);
    CGImageRelease(output);
    fx.text=@"SAMPLE"; fx.mark=BloodSnapMarkTiled; fx.backdrop=1;
    output=[view newFinishedImage];
    assert(CGImageGetWidth(output)==708u*scale && CGImageGetHeight(output)==558u*scale);
    rep=[[NSBitmapImageRep alloc] initWithCGImage:output];
    assert([rep colorAtX:0 y:0].alphaComponent==1);
    CGImageRelease(output);
    [fx reset];
    NSMutableArray *items=[view valueForKey:@"annotations"];
    for (int i=0;i<50;i++) {
        [view checkpointAnnotations];
        BloodSnapOverlayAnnotation *mark=[BloodSnapOverlayAnnotation new];
        mark.tool=i%2 ? BloodSnapOverlayToolArrow : BloodSnapOverlayToolPen;
        mark.startPt=NSMakePoint(40,i+50); mark.endPt=NSMakePoint(150,i+100);
        [items addObject:mark];
    }
    for (int i=0;i<51;i++) [view restoreAnnotations:NO];
    assert(!items.count);
    for (int i=0;i<51;i++) [view restoreAnnotations:YES];
    assert(items.count==51 && NSEqualRects([items.firstObject geometry],text.geometry));
    [view restoreAnnotations:NO];
    [view beginText:items.firstObject];
    [(NSTextField *)[view valueForKey:@"textInput"] setStringValue:@"改写"];
    [view finishText:YES];
    [view restoreAnnotations:YES];
    assert(items.count==50 && [[items.firstObject text] isEqual:@"改写"]);
    NSView *bar=[view valueForKey:@"toolbarView"], *styles=[view valueForKey:@"subbar"];
    for (int x=0;x<=600;x+=600) for (int y=0;y<=300;y+=20) {
        [view setValue:[NSValue valueWithRect:NSMakeRect(x,y,300,550-y)] forKey:@"selectionRect"];
        [view syncSelectionChrome];
        assert(NSContainsRect(area,bar.frame) && NSContainsRect(area,styles.frame) && !NSIntersectsRect(bar.frame,styles.frame));
        NSView *pills=[view valueForKey:@"pills"];
        assert(NSContainsRect(area,pills.frame) && !NSIntersectsRect(pills.frame,bar.frame) && !NSIntersectsRect(pills.frame,styles.frame));
    }
    [view releaseMediaResources];
}

int main(void) { @autoreleasepool {
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
    if (getenv("BLOODSNAP_TEST_8K")) { checkLargeEffects(); return 0; }
    checkToolbar();
    checkBlur();
    checkSensitive();
    checkEditor(1);
    checkEditor(2);
    puts("Retina toolbar, nested snap, display timing, blur parity, sensitive rows, composition, multiline, history and export passed");
} }
