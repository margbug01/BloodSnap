// Records the README demos. Real overlay and OCR code, synthetic desktop, no window ever reaches the screen.
// Usage: bash scripts/check-overlay.sh --demo OUT_DIR
// Each clip becomes OUT_DIR/NAME/0000.png and so on, about 200 MB per clip at 20 fps. Then for docs/media:
//   ffmpeg -framerate 20 -i OUT_DIR/NAME/%04d.png -filter_complex "scale=1080:-1:flags=lanczos,split[a][b];
//   [a]palettegen=stats_mode=full[p];[b][p]paletteuse=dither=sierra2_4a:diff_mode=rectangle" docs/media/NAME.gif
#import "../mac/mac_overlay.m"
#import "../mac/mac_windows.m"
#include <assert.h>

enum { W=1200, H=750, FPS=20 };
@interface DemoTick : NSObject
@property double timestamp, targetTimestamp;
@end
@implementation DemoTick
@end
@interface DemoLoad : NSObject <WKNavigationDelegate>
@property BOOL done;
@end
@implementation DemoLoad
- (void)webView:(WKWebView *)web didFinishNavigation:(WKNavigation *)navigation { self.done=YES; }
@end

static NSString *outDir, *clip, *keys;
static int frameIndex;
static double now=1;
static BloodSnapOverlayView *view;
static NSWindow *host, *card;
static NSPoint cardOrigin, mouse;
static CGFloat cardAlpha;
static CGImageRef desktop;
static NSView *pressed;

static void spin(double seconds) { [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:seconds]]; }
static void waitFor(BOOL (^ready)(void)) {
    NSDate *limit=[NSDate dateWithTimeIntervalSinceNow:30];
    while (!ready()) { assert(limit.timeIntervalSinceNow>0); spin(.02); }
}
static CGContextRef canvas(size_t w, size_t h) {
    CGColorSpaceRef space=CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef c=CGBitmapContextCreate(NULL,w*2,h*2,8,0,space,(CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(space);
    CGContextScaleCTM(c,2,2);
    return c;
}
static void writePNG(CGImageRef image, NSString *path) {
    NSData *png=[[[NSBitmapImageRep alloc] initWithCGImage:image] representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    assert([png writeToFile:path atomically:YES]);
}
static CGImageRef snapshotScene(NSString *anchor) {
    WKWebView *web=[[WKWebView alloc] initWithFrame:NSMakeRect(0,0,W,H)];
    NSURL *file=[NSURL fileURLWithPath:@"scripts/demo/scene.html"];
    DemoLoad *load=[DemoLoad new];
    web.navigationDelegate=load;
    [web loadFileURL:[NSURL URLWithString:[@"#" stringByAppendingString:anchor] relativeToURL:file].absoluteURL allowingReadAccessToURL:file.URLByDeletingLastPathComponent];
    waitFor(^BOOL{ return load.done; });
    spin(.3);
    __block NSImage *shot;
    WKSnapshotConfiguration *config=[WKSnapshotConfiguration new];
    config.snapshotWidth=@(W);
    [web takeSnapshotWithConfiguration:config completionHandler:^(NSImage *image, NSError *error) { assert(!error); shot=image; }];
    waitFor(^BOOL{ return shot!=nil; });
    CGContextRef c=canvas(W,H);
    NSRect r=NSMakeRect(0,0,W,H);
    CGContextDrawImage(c,r,[shot CGImageForProposedRect:&r context:nil hints:nil]);
    CGImageRef image=CGBitmapContextCreateImage(c);
    CGContextRelease(c);
    return image;
}
static void paintLayers(CALayer *layer) {
    [layer layoutIfNeeded];
    [layer displayIfNeeded];
    for (CALayer *child in layer.sublayers.copy) paintLayers(child);
}
static void drawView(CGContextRef c, NSView *v) {
    [v.window layoutIfNeeded];
    [v displayIfNeeded];
    paintLayers(v.layer);
    [CATransaction flush];
    // The overlay is a flipped view. renderInContext: starts from its top-left origin.
    CGContextSaveGState(c);
    CGContextTranslateCTM(c,0,H);
    CGContextScaleCTM(c,1,-1);
    [v.layer renderInContext:c];
    CGContextRestoreGState(c);
}
static void frame(void) { @autoreleasepool {
    spin(.004);
    if (view && ![[view valueForKey:@"hasSelection"] boolValue]) {
        DemoTick *tick=[DemoTick new];
        tick.timestamp=now; tick.targetTimestamp=now+1./FPS;
        [view onSnapDisplayLink:(id)tick];
    }
    now+=1./FPS;
    CGContextRef c=canvas(W,H);
    if (view) {
        drawView(c,view);
    } else {
        CGContextDrawImage(c,CGRectMake(0,0,W,H),desktop);
    }
    if (card && cardAlpha>0) {
        NSView *chrome=card.contentView.superview;
        CGContextSaveGState(c);
        CGContextTranslateCTM(c,cardOrigin.x,H-cardOrigin.y-NSHeight(chrome.bounds));
        CGPathRef shape=CGPathCreateWithRoundedRect(chrome.bounds,12,12,NULL);
        CGContextSetAlpha(c,cardAlpha);
        CGContextSetShadowWithColor(c,CGSizeMake(0,-16),40,[NSColor colorWithWhite:0 alpha:.35].CGColor);
        CGContextBeginTransparencyLayer(c,NULL);
        CGContextAddPath(c,shape); CGContextClip(c); CGPathRelease(shape);
        NSBitmapImageRep *rep=[chrome bitmapImageRepForCachingDisplayInRect:chrome.bounds];
        [chrome cacheDisplayInRect:chrome.bounds toBitmapImageRep:rep];
        CGContextSetFillColorWithColor(c,NSColor.windowBackgroundColor.CGColor);
        CGContextFillRect(c,chrome.bounds);
        CGContextDrawImage(c,chrome.bounds,rep.CGImage);
        CGContextEndTransparencyLayer(c);
        CGContextRestoreGState(c);
    }
    NSGraphicsContext.currentContext=[NSGraphicsContext graphicsContextWithCGContext:c flipped:NO];
    if (keys.length) {
        // A recording aid, not part of the app.
        NSDictionary *style=@{NSFontAttributeName:[NSFont systemFontOfSize:21 weight:NSFontWeightSemibold],NSForegroundColorAttributeName:NSColor.whiteColor};
        NSSize size=[keys sizeWithAttributes:style];
        NSRect pill=NSMakeRect((W-size.width)/2-20,H-62,size.width+40,46);
        [[NSColor colorWithSRGBRed:.08 green:.07 blue:.1 alpha:.88] setFill];
        [[NSBezierPath bezierPathWithRoundedRect:pill xRadius:13 yRadius:13] fill];
        [keys drawAtPoint:NSMakePoint(NSMinX(pill)+20,NSMidY(pill)-size.height/2) withAttributes:style];
    }
    BOOL cross=view && ![[view valueForKey:@"hasSelection"] boolValue];
    NSCursor *cursor=cross ? NSCursor.crosshairCursor : NSCursor.arrowCursor;
    NSSize size=cursor.image.size;
    [cursor.image drawInRect:NSMakeRect(mouse.x-cursor.hotSpot.x*1.35,H-mouse.y-(size.height-cursor.hotSpot.y)*1.35,size.width*1.35,size.height*1.35)];
    CGImageRef image=CGBitmapContextCreateImage(c);
    writePNG(image,[NSString stringWithFormat:@"%@/%@/%04d.png",outDir,clip,frameIndex++]);
    CGImageRelease(image);
    CGContextRelease(c);
    NSGraphicsContext.currentContext=nil;
} }
static void hold(double seconds) { for (int i=0;i<lround(seconds*FPS);i++) frame(); }

static NSWindow *target(void) { return card && cardAlpha>0 ? card : host; }
static NSEvent *event(NSEventType type) {
    NSPoint p=target()==card ? NSMakePoint(mouse.x-cardOrigin.x,NSHeight(card.contentView.superview.bounds)-(mouse.y-cardOrigin.y)) : NSMakePoint(mouse.x,H-mouse.y);
    return [NSEvent mouseEventWithType:type location:p modifierFlags:0 timestamp:now windowNumber:target().windowNumber context:nil eventNumber:1 clickCount:1 pressure:1];
}
static NSView *hit(void) {
    NSView *root=target().contentView;
    return [root hitTest:[root.superview convertPoint:event(NSEventTypeMouseMoved).locationInWindow fromView:nil]] ?: root;
}
static void moveTo(CGFloat x, CGFloat y, double seconds) {
    NSPoint from=mouse;
    int n=MAX(1,lround(seconds*FPS));
    for (int i=1;i<=n;i++) {
        double t=(double)i/n;
        t=t*t*(3-2*t);
        mouse=NSMakePoint(from.x+(x-from.x)*t,from.y+(y-from.y)*t);
        if (pressed) [pressed mouseDragged:event(NSEventTypeLeftMouseDragged)];
        else if (view) {
            [view mouseMoved:event(NSEventTypeMouseMoved)];
            NSView *over=hit(), *pills=[view valueForKey:@"pills"];
            if (over!=view && ([over isKindOfClass:BloodSnapSidePills.class] || [over isKindOfClass:BloodSnapEffectPanel.class])) [over mouseMoved:event(NSEventTypeMouseMoved)];
            if (over!=pills) [pills mouseExited:event(NSEventTypeMouseMoved)];
        }
        frame();
    }
}
static void press(void) { pressed=hit(); [pressed mouseDown:event(NSEventTypeLeftMouseDown)]; }
static void lift(void) { [pressed mouseUp:event(NSEventTypeLeftMouseUp)]; pressed=nil; }
static void click(void) {
    NSView *v=hit();
    if ([v isKindOfClass:NSButton.class]) [(NSButton *)v performClick:nil];
    else { press(); lift(); }
}
static void drag(CGFloat x, CGFloat y, CGFloat x1, CGFloat y1, double seconds) {
    moveTo(x,y,.45);
    press(); moveTo(x1,y1,seconds); lift();
    hold(.25);
}
static void key(NSString *character, unsigned short code, NSString *caption) {
    keys=caption;
    [view keyDown:[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:0 timestamp:now windowNumber:host.windowNumber context:nil characters:character charactersIgnoringModifiers:character isARepeat:NO keyCode:code]];
}
static NSPoint barButton(int action) {
    BloodSnapOverlayToolbarView *bar=[view valueForKey:@"toolbarView"];
    NSRect r=NSOffsetRect([bar buttonRectForAction:action],NSMinX(bar.frame),NSMinY(bar.frame));
    return NSMakePoint(NSMidX(r),NSMidY(r));
}
static NSPoint pill(NSInteger slot) {
    NSRect r=bloodsnap_side_button([[view valueForKey:@"pills"] frame],slot);
    return NSMakePoint(NSMidX(r),NSMidY(r));
}
static void type(NSString *text) {
    NSTextField *input=[view valueForKey:@"textInput"];
    assert(input);
    for (NSUInteger i=1;i<=text.length;i++) {
        [input.currentEditor setString:[text substringToIndex:i]];
        [view controlTextDidChange:[NSNotification notificationWithName:NSControlTextDidChangeNotification object:input]];
        if (i%2 || i==text.length) frame();
    }
    [view finishText:YES];
}

static void begin(NSString *name, NSString *scene, NSRect window) {
    clip=name; frameIndex=0; keys=nil; card=nil; cardAlpha=0; view=nil; pressed=nil;
    [NSFileManager.defaultManager removeItemAtPath:[outDir stringByAppendingPathComponent:name] error:NULL];
    assert([NSFileManager.defaultManager createDirectoryAtPath:[outDir stringByAppendingPathComponent:name] withIntermediateDirectories:YES attributes:nil error:NULL]);
    if (desktop) CGImageRelease(desktop);
    desktop=snapshotScene(scene);
    mouse=NSMakePoint(1060,690);
    hold(.5);
    keys=@"⌥ A   Capture area";
    hold(.35);
    NSApp.appearance=[NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    view=[[BloodSnapOverlayView alloc] initWithFrame:NSMakeRect(0,0,W,H) cgImage:desktop scale:2 colorSpace:BLOODSNAP_CS_SRGB lang:BloodSnapLangEn snapRects:@[[NSValue valueWithRect:window]]];
    host=[[NSWindow alloc] initWithContentRect:NSMakeRect(0,0,W,H) styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
    host.releasedWhenClosed=NO;
    host.contentView=view;
    captureSession=[BloodSnapCaptureSession new];
    captureSession.active=view;
}
static void end(void) {
    printf("%s %d frames\n",clip.UTF8String,frameIndex);
    [view releaseMediaResources];
    host.contentView=nil; view=nil; captureSession=nil;
}

static void annotate(void) {
    begin(@"annotate",@"dash",NSMakeRect(130,82,860,520));
    moveTo(880,215,.8); hold(.35);
    moveTo(520,190,.6); hold(.3);
    moveTo(420,330,.55); hold(.3);
    moveTo(560,104,.5); hold(.4);
    keys=@"Click to snap";
    click(); hold(.5);
    key(@"r",15,@"R   Rectangle");
    drag(610,360,745,520,.7);
    key(@"a",0,@"A   Arrow");
    drag(470,535,602,470,.6);
    key(@"w",13,@"W   Text");
    moveTo(214,512,.5); click(); hold(.15);
    type(@"Checkout bug shipped");
    hold(.3);
    key(@"n",45,@"N   Numbered steps");
    moveTo(716,160,.6); click(); hold(.3);
    moveTo(592,362,.45); click(); hold(.4);
    keys=@"↩   Copy";
    NSPoint copy=barButton(BLOODSNAP_BAR_COPY);
    moveTo(copy.x,copy.y,.7); hold(1.5);
    end();
}
static void redact(void) {
    begin(@"redact",@"order",NSMakeRect(250,82,700,500));
    moveTo(600,104,.8); hold(.2);
    click(); hold(.4);
    NSPoint p=barButton(BLOODSNAP_BAR_TOOL_MOSAIC);
    keys=@"M   Mosaic";
    moveTo(p.x,p.y,.6); click(); hold(.5);
    NSButton *button=(id)[[view valueForKey:@"subbar"] viewWithTag:BLOODSNAP_BAR_REDACT];
    assert(button);
    NSRect r=[button convertRect:button.bounds toView:view];
    moveTo(NSMidX(r),NSMidY(r),.5);
    keys=@"Find private data on this Mac";
    hold(.3);
    click();
    for (int i=0;[[view valueForKey:@"redactionRunning"] boolValue] && i<400;i++) { spin(.05); if (i<8) frame(); }
    NSArray *items=[view valueForKey:@"annotations"];
    printf("redact found %lu regions\n",items.count);
    assert(items.count==3);
    hold(.4);
    moveTo(1040,640,.6);
    hold(2.2);
    end();
}
static void beautify(void) {
    begin(@"beautify",@"dash",NSMakeRect(130,82,860,520));
    moveTo(560,104,.8); hold(.2);
    moveTo(420,400,.6); hold(.5);
    click(); hold(.4);
    NSPoint p=pill(0);
    keys=@"B   Round corners";
    moveTo(p.x,p.y,.7);
    for (int i=0;i<8;i++) { ((BloodSnapSidePills *)[view valueForKey:@"pills"]).performSlot(0,.02,0); frame(); }
    hold(.4);
    p=pill(3);
    keys=@"G   Backdrop";
    moveTo(p.x,p.y,.5); click(); hold(.4);
    BloodSnapEffectPanel *panel=((BloodSnapOverlayEffects *)[view valueForKey:@"effects"]).panel;
    assert(panel);
    for (int i=1;i<=3;i++) {
        NSPoint swatch=[panel convertPoint:NSMakePoint(8+34*i+15,18) toView:view];
        moveTo(swatch.x,swatch.y,.4); click(); hold(.7);
    }
    NSPoint swatch=[panel convertPoint:NSMakePoint(8+34*2+15,18) toView:view];
    moveTo(swatch.x,swatch.y,.35); click(); hold(1.6);
    CGImageRef result=[view newFinishedImage];
    writePNG(result,[outDir stringByAppendingPathComponent:@"beautify-export.png"]);
    CGImageRelease(result);
    end();
}
static void recognize(void) {
    begin(@"ocr",@"poster",NSMakeRect(330,70,540,560));
    moveTo(620,300,.8); hold(.4);
    click(); hold(.4);
    keys=@"T   Extract text";
    NSPoint p=barButton(BLOODSNAP_BAR_OCR);
    moveTo(p.x,p.y,.6); hold(.35);
    CGImageRef crop=[view copyCroppedAnnotatedCGImage:NULL height:NULL];
    __block NSArray<BloodSnapTextLine *> *found;
    bloodsnap_read_lines(crop,^(NSArray<BloodSnapTextLine *> *result) { found=result; });
    waitFor(^BOOL{ return found!=nil; });
    assert(found.count);
    NSMutableArray *boxes=[NSMutableArray array];
    for (BloodSnapTextLine *line in found) [boxes addObject:[NSValue valueWithRect:line.box]];
    NSArray *lines=[found valueForKey:@"text"];
    NSString *text=[lines componentsJoinedByString:@"\n"];
    printf("--- OCR\n%s\n---\n",text.UTF8String);
    NSImage *image=[[NSImage alloc] initWithCGImage:crop size:NSMakeSize(540,560)];
    CGImageRelease(crop);
    NSApp.appearance=[NSAppearance appearanceNamed:NSAppearanceNameAqua];
    BloodSnapOcrWindowController *ocr=win_build_ocr_controller(image,boxes,text,@"Copy Text",@"Translate");
    [ocr.window setContentSize:NSMakeSize(900,540)];
    ocr.liveView.observations=lines;
    [ocr.liveView mapText];
    [view releaseMediaResources]; host.contentView=nil; view=nil;
    card=ocr.window;
    cardOrigin=NSMakePoint(150,70);
    for (int i=1;i<=5;i++) { cardAlpha=i/5.; frame(); }
    keys=@"Recognized on this Mac";
    hold(1.1);
    keys=@"Drag over the image to select text";
    NSRect area=[ocr.liveView convertRect:ocr.liveView.bounds toView:nil];
    CGFloat top=cardOrigin.y+NSHeight(card.contentView.superview.bounds);
    CGFloat x=cardOrigin.x+NSMinX(area), y=top-NSMaxY(area), h=NSHeight(area), w=NSWidth(area);
    drag(x+w*.05,y+h*.505,x+w*.72,y+h*.70,1.1);
    hold(1.8);
    printf("selected %lu ranges\n",ocr.textView.selectedRanges.count);
    ocr.window.delegate=nil;
    end();
}

int main(int argc, const char **argv) { @autoreleasepool {
    if (argc==3 && !strcmp(argv[1],"--vision-worker") && !strcmp(argv[2],"--serve")) return bloodsnap_mac_vision_worker_serve();
    if (argc<2) { fputs("usage: render-demo OUT_DIR\n",stderr); return 2; }
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
    [NSUserDefaults.standardUserDefaults registerDefaults:@{@"BloodSnap.language":@"En"}];
    outDir=@(argv[1]);
    annotate(); redact(); beautify(); recognize();
    return 0;
} }
