// Offline AppKit smoke test. Uses synthetic pixels and no system clipboard or screen capture.
#import "../mac/mac_overlay.m"
#import "../mac/mac_windows.m"
#include <assert.h>
#include <libproc.h>

static void reportFootprint(const char *phase) {
    struct rusage_info_v4 info = {0};
    assert(proc_pid_rusage(getpid(),RUSAGE_INFO_V4,(rusage_info_t *)&info)==0);
    printf("%s %.2f MiB\n",phase,info.ri_phys_footprint/1048576.);
}

@interface TestWheel : NSObject
@property NSPoint locationInWindow;
@property CGFloat scrollingDeltaY, scrollingDeltaX;
@property BOOL hasPreciseScrollingDeltas;
@property NSEventPhase phase, momentumPhase;
@property NSEventModifierFlags modifierFlags;
@property NSTimeInterval timestamp;
@end
@implementation TestWheel
- (NSEventType)type { return NSEventTypeScrollWheel; }
@end

@interface TestRedactionView : MyssOverlayView
@end
@implementation TestRedactionView
- (void)showRedactionStatus:(NSString *)message { (void)message; }
@end

static void checkRedaction(void) {
    NSRect area=NSMakeRect(0,0,900,480);
    CGColorSpaceRef space=CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef c=CGBitmapContextCreate(NULL,900,480,8,0,space,(CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(space);
    CGContextSetGrayFillColor(c,1,1);
    CGContextFillRect(c,area);
    NSArray *strings=@[@"Contact: demo123@example.org",@"Address: 192.0.2.19",@"Loopback: 127.0.0.1",@"Public text"];
    for (int i=0;i<4;i++) {
        CTLineRef line=myss_fx_line(strings[i],[NSFont systemFontOfSize:36],NSColor.blackColor);
        CGContextSetTextPosition(c,50,400-i*100);
        CTLineDraw(line,c);
        CFRelease(line);
    }
    CGImageRef image=CGBitmapContextCreateImage(c);
    CGContextRelease(c);
    MyssPinView *pin=[[MyssPinView alloc] initWithFrame:area image:image];
    [pin readText];
    NSDate *deadline=[NSDate dateWithTimeIntervalSinceNow:30];
    while ([[pin valueForKey:@"reading"] boolValue] && deadline.timeIntervalSinceNow>0)
        [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:.05]];
    NSArray<MyssTextLine *> *lines=[pin valueForKey:@"lines"];
    assert(lines.count);
    NSRect box=[pin lineRect:lines.lastObject];
    [pin setValue:@(lines.count-1) forKey:@"anchorLine"];
    [pin setValue:@(NSMinX(box)) forKey:@"anchorX"];
    [pin selectTo:NSMakePoint(NSMaxX(box),NSMidY(box))];
    assert([[pin valueForKey:@"selectedText"] isEqual:lines.lastObject.text]);
    [pin releaseImage];
    TestRedactionView *view=[[TestRedactionView alloc] initWithFrame:area cgImage:image scale:1 colorSpace:0 lang:MyssLangZhHans snapRects:@[]];
    CGImageRelease(image);
    NSWindow *win=[[NSWindow alloc] initWithContentRect:area styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
    win.contentView=view;
    [view setValue:@YES forKey:@"hasSelection"];
    [view setValue:[NSValue valueWithRect:NSMakeRect(20,20,720,355)] forKey:@"selectionRect"];
    [view syncSelectionChrome];
    NSArray<MyssOverlayAnnotation *> *items=[view valueForKey:@"annotations"];
    for (NSNumber *tool in @[@(MyssOverlayToolMosaic),@(MyssOverlayToolBlur)]) {
        [view setActiveToolAndSync:tool.intValue];
        NSButton *button=(id)[[view valueForKey:@"subbar"] viewWithTag:MYSS_BAR_REDACT];
        assert(button && button.target==view);
        [button performClick:nil];
        NSDate *timeout=[NSDate dateWithTimeIntervalSinceNow:20];
        while ([[view valueForKey:@"redactionRunning"] boolValue] && timeout.timeIntervalSinceNow>0)
            [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:.05]];
        assert(items.count==2);
        for (MyssOverlayAnnotation *item in items) assert(item.tool==tool.intValue && item.endPt.y<240);
        CGImageRef out=[view newFinishedImage];
        assert(out && CGImageGetWidth(out)==720);
        NSData *png=myss_overlay_encode_png_data(out,1);
        CGImageRelease(out);
        NSString *dir=NSProcessInfo.processInfo.environment[@"MYSS_AUDIT_OUT"];
        if (dir) assert([png writeToFile:[dir stringByAppendingPathComponent:tool.intValue==MyssOverlayToolBlur?@"blur.png":@"mosaic.png"] atomically:YES]);
        [view restoreAnnotations:NO]; assert(!items.count);
        [view restoreAnnotations:YES]; assert(items.count==2);
        [view restoreAnnotations:NO]; assert(!items.count);
    }
    [view releaseMediaResources];
    puts("Local Vision, mosaic and blur selection, grouped undo/redo passed");
}

static int mismatches;
static void compareImage(NSView *view, NSString *directory, NSString *file) {
    NSBitmapImageRep *rep=[view bitmapImageRepForCachingDisplayInRect:view.bounds];
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext=[NSGraphicsContext graphicsContextWithBitmapImageRep:rep];
    [[NSColor colorWithWhite:.55 alpha:1] setFill]; NSRectFill(view.bounds);
    [NSGraphicsContext restoreGraphicsState];
    [view cacheDisplayInRect:view.bounds toBitmapImageRep:rep];
    NSString *out = [NSProcessInfo.processInfo.environment objectForKey:@"MYSS_AUDIT_OUT"];
    if (out) assert([[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:[out stringByAppendingPathComponent:file] atomically:YES]);
    if (!directory) return;
    NSBitmapImageRep *ref=(NSBitmapImageRep *)[NSBitmapImageRep imageRepWithContentsOfFile:[directory stringByAppendingPathComponent:file]];
    // The click-through slot is new. Compare every original pixel, including the shifted close icon.
    NSInteger inserted = 0, split = 0;
    if ([view isKindOfClass:MyssPinBar.class]) {
        MyssPinBar *bar = (MyssPinBar *)view;
        NSRect slot = [bar slot:7];
        assert(NSContainsRect(bar.bounds,slot) && NSMaxX([bar slot:5]) == NSMinX(slot) && NSMaxX(slot) == NSMinX([bar slot:6]));
        CGFloat scale = rep.pixelsWide / NSWidth(view.bounds);
        inserted = NSWidth(slot)*scale;
        split = NSMinX(slot)*scale;
        NSUInteger background[4]={0}, ink=0;
        [rep getPixel:background atX:split y:rep.pixelsHigh/2];
        for (NSInteger y=5*scale; y<rep.pixelsHigh-5*scale; y++) for (NSInteger x=split+4*scale; x<split+inserted-4*scale; x++) {
            NSUInteger pixel[4]={0};
            [rep getPixel:pixel atX:x y:y];
            if (labs((long)pixel[0]-(long)background[0]) > 40) ink++;
        }
        assert(ink > 8);
    }
    assert(ref && ref.pixelsWide+inserted==rep.pixelsWide && ref.pixelsHigh==rep.pixelsHigh);
    NSUInteger different=0, dithered=0;
    for (NSInteger y=0; y<rep.pixelsHigh; y++) for (NSInteger x=0; x<ref.pixelsWide; x++) {
        NSUInteger a[4]={0}, b[4]={0};
        [ref getPixel:a atX:x y:y]; [rep getPixel:b atX:x+(x>=split ? inserted : 0) y:y];
        if (memcmp(a,b,sizeof(a))!=0) {
            // The gradient's dither pattern depends on absolute x after the inserted slot.
            BOOL shifted = inserted && x >= split && a[3] == b[3];
            for (int i=0;shifted && i<3;i++) shifted = labs((long)a[i]-(long)b[i]) <= 1;
            if (shifted) dithered++; else different++;
        }
    }
    printf("%s: %lu / %ld pixels differ\n",file.UTF8String,different+dithered,ref.pixelsHigh*ref.pixelsWide);
    if (dithered) printf("  %lu shifted pixels within 1 RGB level\n",dithered);
    if (different) mismatches++;
}

static void checkSettings(void) {
    NSString *json=@"{\"interface_language\":\"En\",\"default_capture_format\":\"Jpeg\",\"jpeg_quality\":78,\"auto_copy_on_capture\":false,\"capture_preferences\":{\"show_thumbnail\":false,\"ocr_mode\":2,\"markdown_tables\":false,\"translation_target\":4}}";
    myss_mac_settings_apply((const uint8_t *)json.UTF8String,strlen(json.UTF8String));
    assert(myss_mac_save_as_jpeg() && !myss_mac_show_thumbnail() && !myss_mac_copy_after_save());
    assert(fabs(myss_mac_jpeg_quality()-.78)<.001);
    MyssSettingsWindowController *sc=win_build_settings_controller(@"zh-Hans",json);
    assert(sc.language.indexOfSelectedItem==2 && sc.quality.enabled && sc.quality.integerValue==78);
    assert(sc.presentation.indexOfSelectedItem==2 && sc.targetLanguage.indexOfSelectedItem==4);
    assert(!sc.autoCopy.state && !sc.preview.state && !sc.markdown.state);
    assert(sc.pages.count==6 && sc.keys.count==11);
    NSDictionary *portable=sc.portableValues;
    assert(!portable[@"endpoint"] && !portable[@"password"] && !portable[@"folder"]);
    [sc resetPortable:nil];
    assert(!sc.format.indexOfSelectedItem && sc.quality.integerValue==90 && sc.autoCopy.state);
    NSMutableDictionary *bad=portable.mutableCopy;
    bad[@"quality"]=@123;
    assert(![sc applyPortable:bad] && sc.quality.integerValue==90);
    assert([sc applyPortable:portable] && [sc.portableValues isEqual:portable] && sc.quality.enabled);
    assert([sc.keys[2].title hasSuffix:myss_key_name(kVK_ANSI_F)] && [sc.keys[4].title hasSuffix:myss_key_name(kVK_ANSI_E)]);
    assert(!myss_key_name(kVK_Tab) && !myss_key_name(kVK_Return) && !myss_key_name(kVK_Space));
    NSMutableArray *keys=myss_default_keys().mutableCopy;
    keys[3]=keys[0];
    assert(myss_conflict(keys)>=0);
    assert(myss_service_url(@"http://127.0.0.1:11434/v1/chat/completions",YES));
    assert(!myss_service_url(@"http://example.com",YES));
    assert(!myss_service_url(@"https://example.com/?private=hello",NO));
    assert(myss_projection(@"com.apple.finder")==1 && myss_projection(@"com.apple.Terminal")==2 && myss_projection(@"com.apple.MobileSMS")==3);
    assert([myss_formula_html(@"\\frac{a}{b}") containsString:@"<mfrac>"]);
    assert(![myss_formula_html(@"<script>") containsString:@"<script>"]);
    NSString *matrix=myss_formula_html(@"\\begin{bmatrix}a&b\\\\c&\\int_0^1 x dx\\end{bmatrix}");
    assert([matrix containsString:@"<msubsup>"] && [matrix containsString:@"<mo>[</mo>"] && [matrix componentsSeparatedByString:@"<mtd>"].count==5);
    assert([myss_formula_html(@"a=1\nb=2") componentsSeparatedByString:@"<mtr>"].count==3);
    MyssTranslatedView *view=[[MyssTranslatedView alloc] initWithFrame:NSMakeRect(0,0,160,90)];
    MyssTextLine *line=[MyssTextLine new]; line.box=CGRectMake(.1,.1,.5,.2); line.text=@"Source";
    view.lines=@[line]; view.translations=@[@"A long translation that extends beyond the box"];
    assert([[view view:view stringForToolTip:0 point:NSZeroPoint userData:(void *)1] isEqual:view.translations.firstObject]);
    NSImage *preview=[[NSImage alloc] initWithSize:view.bounds.size];
    [preview lockFocus]; [view drawRect:view.bounds]; [preview unlockFocus];
    for (NSUInteger i=0;i<sc.navigation.count;i++) {
        [sc.navigation[i] performClick:nil];
        for (NSUInteger j=0;j<sc.pages.count;j++) assert(sc.pages[j].hidden==(i!=j));
        NSString *out=NSProcessInfo.processInfo.environment[@"MYSS_AUDIT_OUT"];
        if (out) compareImage(sc.window.contentView,nil,[NSString stringWithFormat:@"settings-%lu.png",i]);
    }
    [sc.format selectItemAtIndex:0];
    [sc updateQuality:nil];
    assert(!sc.quality.enabled);
    sc.login.state=NSControlStateValueOff;
    [sc onSave:nil];
    uint32_t kind; int64_t flags,format,language,quality; uint64_t token,len;
    assert(myss_mac_poll_event(&kind,&flags,&format,&language,&quality,&token,&len)==1);
    assert(kind==MYSS_EVENT_SETTINGS_SAVED && flags==(512|(2<<4)|(4<<6)) && format==0 && language==2 && quality==78);
    [sc.window close];
    puts("Settings round trip passed");
}

#include "check-services.h"
static void checkWindowLifetime(void) {
    checkServices();
    NSHashTable *windows=[NSHashTable weakObjectsHashTable];
    for (int cycle=0;cycle<120;cycle++) {
        __weak NSWindow *sw;
        __weak NSWindow *tw;
        __weak NSWindow *ow;
        __weak MyssSettingsWindowController *settings;
        __weak MyssTranslateWindowController *translations;
        __weak MyssKeyButton *button;
        __weak MyssLanguageJob *job;
        __weak MyssOcrWindowController *ocr;
        @autoreleasepool {
            MyssSettingsWindowController *s=win_build_settings_controller(@"zh-Hans",@"{}");
            settings=s; sw=s.window;
            button=s.keys.firstObject;
            [s.keys.firstObject record:nil];
            [s.window close];
            MyssTranslateWindowController *t=win_build_translate_controller(@"text",@"");
            translations=t; tw=t.panel;
            g_trans_ctrl=t;
            t.localJob=[MyssLanguageJob new];
            job=t.localJob;
            [t.localJob run:@[@"hello"] image:nil remote:NO completion:^(__unused NSArray *lines, __unused NSString *message){}];
            [t.panel setContentSize:NSMakeSize(850,640)];
            [t.panel.contentView layoutSubtreeIfNeeded];
            assert(NSWidth(t.workspace.source.frame)==818 && NSHeight(t.workspace.result.frame)>245);
            myss_mac_translate_window_close();
            MyssOcrWindowController *o=win_build_ocr_controller(nil,@[],@"test",@"Copy",@"Translate");
            ocr=o; ow=o.window; g_ocr_ctrl=o;
            MyssTextWorkspace *root=(MyssTextWorkspace *)ow.contentView;
            [ow setContentSize:cycle%2 ? NSMakeSize(1088,864) : ow.contentMinSize];
            [root layoutSubtreeIfNeeded];
            assert(NSMaxX(root.source.frame)==NSWidth(root.bounds)-16 && NSMaxY(o.liveView.frame)==NSHeight(root.bounds)-44);
            o.textView.string=@"edited";
            [root.engine selectItemAtIndex:MyssProfile];
            [root optionsChanged:root.engine];
            [o onTranslate:nil];
            __weak MyssTranslateWindowController *inlineController=g_trans_ctrl;
            assert(inlineController && !inlineController.panel && inlineController.resultView.window==ow);
            assert(inlineController.sourceView==o.textView && !root.result.hidden && !NSIntersectsRect(root.source.frame,root.result.frame));
            assert(!myss_mac_translate_window_update((const uint8_t *)"result",6,(const uint8_t *)"Done",4));
            assert([inlineController.resultView.string isEqual:@"result"] && root.speak.enabled && root.resultCopy.enabled);
            [o onTranslate:nil];
            [o onTranslate:nil];
            assert(root.state==MyssStopped);
            assert(!myss_mac_translate_window_update((const uint8_t *)"late",4,(const uint8_t *)"Done",4));
            assert(!inlineController.resultView.string.length && !root.speak.enabled);
            [o onTranslate:nil];
            assert(g_trans_ctrl==inlineController && !g_trans_ctrl.panel);
            assert(!myss_mac_translate_window_update((const uint8_t *)"setup",5,(const uint8_t *)"Auth required",13));
            [root layoutSubtreeIfNeeded];
            assert(!root.settings.hidden && !root.resultCopy.enabled && !NSIntersectsRect(root.settings.frame,root.speak.frame));
            [o onTranslate:nil];
            assert(root.state==MyssRunning);
            if (cycle%2) {
                [o collapse:nil];
                assert(root.result.hidden && !g_trans_ctrl && [o.textView.string isEqual:@"edited"]);
            }
            myss_mac_ocr_window_close();
            assert(!g_trans_ctrl);
            myss_mac_event_clear();
            [windows addObject:sw]; [windows addObject:tw]; [windows addObject:ow];
            [CATransaction flush];
        }
        @autoreleasepool { myss_mac_pump_events(10); }
        assert(!settings && !translations && !job && !ocr && !button);
        if (cycle%12==11) @autoreleasepool {fprintf(stderr,"windows still retained=%lu settings=%d translate=%d OCR=%d\n",windows.allObjects.count,sw!=nil,tw!=nil,ow!=nil);}
        if (cycle%12==11) { myss_mac_reclaim_memory(); reportFootprint("closed-windows"); }
    }
    fflush(stdout);
    if (windows.allObjects.count) NSLog(@"%@",[windows.allObjects valueForKeyPath:@"@distinctUnionOfObjects.title"]);
    assert(!windows.allObjects.count);
    puts("Window controllers, shortcut monitors and cancelled jobs released");
}

static void checkPinLifetime(void) {
    CGColorSpaceRef space=CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx=CGBitmapContextCreate(NULL,640,360,8,0,space,(CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(space);
    CGContextSetGrayFillColor(ctx,1,1);
    CGContextFillRect(ctx,CGRectMake(0,0,640,360));
    CGImageRef image=CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    NSHashTable *panels=[NSHashTable weakObjectsHashTable];
    for (int i=0;i<12;i++) {
        __weak MyssPinView *pin;
        __weak MyssOverlayView *editor;
        @autoreleasepool {
            uint32_t pid=0;
            assert(myss_pin_show_cgimage_on_main(image,2,NAN,NAN,&pid)==MYSS_MAC_OK);
            MyssPinPanel *panel=g_pins[@(pid)];
            [panels addObject:panel];
            pin=panel.pinView;
            [panel applyZoom:1.3];
            [pin performBarAction:1 modifiers:0];
            editor=captureSession.active;
            assert(editor && !panel.visible);
            NSRect selection=[[editor valueForKey:@"selectionRect"] rectValue];
            MyssOverlayAnnotation *arrow=[MyssOverlayAnnotation new];
            arrow.tool=MyssOverlayToolArrow;
            arrow.strokeWidth=5;
            arrow.startPt=NSMakePoint(NSMinX(selection)+20,NSMinY(selection)+20);
            arrow.endPt=NSMakePoint(NSMidX(selection),NSMidY(selection));
            [[editor valueForKey:@"annotations"] addObject:arrow];
            [editor refreshAnnotations];
            if (i%3) {
                [editor finishWithEventKind:i%3==1?MYSS_EVENT_OVERLAY_CANCEL:MYSS_EVENT_OVERLAY_COPY];
                assert(!captureSession && panel.visible && panel.imgW==640 && panel.imgH==360);
                assert((pin.layer.contents==(__bridge id)image)==(i%3==1));
            }
            [panel closePinAndNotify];
            assert(!g_pins.count && !captureSession);
            [CATransaction flush];
        }
        @autoreleasepool { myss_mac_pump_events(10); [NSApp updateWindows]; [CATransaction flush]; }
        assert(!pin && !editor);
    }
    CGImageRelease(image);
    assert(!panels.allObjects.count);
    puts("Pin editor commit, cancel, close during editing and release passed");
}

int main(int argc,const char **argv) { @autoreleasepool {
    if (argc==3 && !strcmp(argv[1],"--vision-worker") && !strcmp(argv[2],"--serve")) return myss_mac_vision_worker_serve();
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
    if (argc==2 && !strcmp(argv[1],"--pins")) { checkPinLifetime(); return 0; }
    if (argc==2 && !strcmp(argv[1],"--lifetime")) { checkWindowLifetime(); return 0; }
    checkSettings();
    reportFootprint("before-redaction");
    @autoreleasepool { checkRedaction(); }
    [CATransaction flush];
    myss_mac_reclaim_memory();
    reportFootprint("after-redaction");
    NSRect bounds=NSMakeRect(0,0,1100,720);
    CGColorSpaceRef space=CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef context=CGBitmapContextCreate(NULL,1100,720,8,0,space,(CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(space);
    CGContextSetRGBFillColor(context,1,1,1,1);
    CGContextFillRect(context,bounds);
    CGContextSetRGBFillColor(context,0,1,0,1);
    CGContextFillRect(context,CGRectMake(100,200,130,140));
    CGImageRef image=CGBitmapContextCreateImage(context);
    CGRect detected=myss_visual_target(image,2,NSMakePoint(76,210),NSMakeRect(0,0,550,360));
    assert(CGRectEqualToRect(detected,CGRectMake(50,190,65,70)));
    NSRect measured=[[MyssCaliper layer] measure:image point:NSMakePoint(76,210) bounds:NSMakeRect(0,0,550,360)];
    assert(NSEqualRects(measured,detected));
    NSArray *stack=myss_snap_stack(@[[NSValue valueWithRect:NSInsetRect(measured,-12,-12)],[NSValue valueWithRect:measured]],NSMakePoint(76,210),bounds);
    assert(stack.count==3 && NSEqualRects([stack.firstObject rectValue],measured) && NSEqualRects([stack.lastObject rectValue],bounds));
    CGImageRef shadow=myss_shadow_window(image,1);
    NSBitmapImageRep *rep=[[NSBitmapImageRep alloc] initWithCGImage:shadow];
    assert([rep colorAtX:0 y:0].alphaComponent==0 && [rep colorAtX:39 y:100].alphaComponent>0 && [rep colorAtX:100 y:100].alphaComponent==1);
    CGImageRelease(shadow);
    MyssPinExport *export=[MyssPinExport new];
    export.image=(__bridge id)image;
    export.scale=2;
    NSFilePromiseProvider *promise=[[NSFilePromiseProvider alloc] initWithFileType:UTTypePNG.identifier delegate:export];
    NSString *name=[export filePromiseProvider:promise fileNameForType:UTTypePNG.identifier];
    NSURL *file=[NSURL fileURLWithPath:[NSTemporaryDirectory() stringByAppendingPathComponent:name]];
    [export filePromiseProvider:promise writePromiseToURL:file completionHandler:^(NSError *error){assert(!error);}];
    NSImageRep *png=[NSBitmapImageRep imageRepWithContentsOfFile:file.path];
    assert(png.pixelsWide==1100 && png.pixelsHigh==720);
    [NSFileManager.defaultManager removeItemAtURL:file error:NULL];
    puts("Pin text selection, PNG promise, window shadow, snap stack and caliper passed");
    assert([myss_format_sample(MyssHSV,0,255,0) isEqual:@"hsv(120, 100%, 100%)"]);
    CGContextRelease(context);
    NSRect region=NSMakeRect(40,60,640,400);
    MyssOverlayView *view=[[MyssOverlayView alloc] initWithFrame:bounds cgImage:image scale:1 colorSpace:MYSS_CS_SRGB lang:MyssLangZhHans snapRects:@[[NSValue valueWithRect:region]]];
    CGImageRelease(image);
    NSWindow *window=[[NSWindow alloc] initWithContentRect:bounds styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
    window.contentView=view;
    [view setValue:@YES forKey:@"hasSelection"];
    [view setValue:[NSValue valueWithRect:NSInsetRect(region,10,10)] forKey:@"selectionRect"];
    [view syncSelectionChrome];
    MyssSidePills *pills=[view valueForKey:@"pills"];
    assert(!pills.hidden && pills.performSlot);
    pills.performSlot(2,0,0);
    assert(NSEqualRects([[view valueForKey:@"selectionRect"] rectValue],region));
    MyssOverlayEffects *fx=[view valueForKey:@"effects"];
    pills.performSlot(0,.36,0);
    assert(fx.panel.kind==MyssEffectCorner && fabs(fx.radiusRatio-.36)<.001);
    pills.performSlot(1,0,0);
    assert(fx.panel.kind==MyssEffectWatermark && fx.active);
    CGImageRef finished=[view newFinishedImage];
    assert(finished && CGImageGetWidth(finished)==640 && CGImageGetHeight(finished)==400);
    CGImageRelease(finished);
    pills.performSlot(3,0,0);
    finished=[view newFinishedImage];
    assert(finished && CGImageGetWidth(finished)>640);
    CGImageRelease(finished);
    [fx reset];
    assert(!fx.active && !fx.panel);
    puts("Selection and effects passed");
    NSEvent *(^mouse)(NSEventType,CGFloat,CGFloat)=^NSEvent *(NSEventType type, CGFloat x, CGFloat y) {
        return [NSEvent mouseEventWithType:type location:NSMakePoint(x,NSHeight(bounds)-y) modifierFlags:0 timestamp:0 windowNumber:window.windowNumber context:nil eventNumber:1 clickCount:1 pressure:1];
    };
    void (^drag)(CGFloat,CGFloat,CGFloat,CGFloat)=^(CGFloat x, CGFloat y, CGFloat x1, CGFloat y1) {
        [view mouseDown:mouse(NSEventTypeLeftMouseDown,x,y)];
        [view mouseDragged:mouse(NSEventTypeLeftMouseDragged,x1,y1)];
        [view mouseUp:mouse(NSEventTypeLeftMouseUp,x1,y1)];
    };
    NSArray<MyssOverlayAnnotation *> *items=[view valueForKey:@"annotations"];
    MyssOverlayAnnotationsView *ink=[view valueForKey:@"annotationsView"];
    for (int tool=1;tool<MyssOverlayToolEraser;tool++) {
        [view setActiveToolAndSync:tool];
        void (^draw)(CGFloat)=^(CGFloat x) {
            drag(x,100,x+100,185);
            if (tool==MyssOverlayToolText) {
                NSTextField *input=[view valueForKey:@"textInput"];
                input.stringValue=@"标题";
                [view finishText:YES];
            }
            assert(ink.selected && ink.selected.tool==tool);
        };
        draw(80);
        assert(ink.selected.strokeWidth==3);
        if (tool==MyssOverlayToolArrow) assert(NSWidth(ink.frame)<NSWidth(region));
        if (tool==MyssOverlayToolSpotlight) assert(NSContainsRect(ink.frame,region));
        TestWheel *wheel=[TestWheel new];
        wheel.locationInWindow=[view convertPoint:NSMakePoint(110,120) toView:nil];
        wheel.scrollingDeltaY=1;
        [view scrollWheel:(id)wheel]; [view scrollWheel:(id)wheel];
        assert(ink.selected.strokeWidth==5);
        NSSlider *slider=(id)[[view valueForKey:@"subbar"] viewWithTag:MyssStyleSize];
        assert(slider.doubleValue==5);
        wheel.locationInWindow=[slider convertPoint:NSMakePoint(10,10) toView:nil];
        [slider scrollWheel:(id)wheel]; assert(ink.selected.strokeWidth==6);
        wheel.hasPreciseScrollingDeltas=YES;
        wheel.scrollingDeltaY=-6;
        wheel.phase=NSEventPhaseBegan;
        [view scrollWheel:(id)wheel]; assert(ink.selected.strokeWidth==6);
        wheel.phase=NSEventPhaseChanged;
        [view scrollWheel:(id)wheel]; assert(ink.selected.strokeWidth==5);
        wheel.momentumPhase=NSEventPhaseChanged;
        wheel.scrollingDeltaY=-24;
        [view scrollWheel:(id)wheel]; assert(ink.selected.strokeWidth==5);
        NSPoint first=[slider convertPoint:NSMakePoint(32,10) toView:view];
        NSPoint last=[slider convertPoint:NSMakePoint(59,10) toView:view];
        [slider mouseDown:mouse(NSEventTypeLeftMouseDown,first.x,first.y)];
        assert(ink.selected.strokeWidth>5);
        [slider mouseDragged:mouse(NSEventTypeLeftMouseDragged,last.x,last.y)];
        assert(ink.selected.strokeWidth==18);
        [slider mouseUp:mouse(NSEventTypeLeftMouseUp,last.x,last.y)];
        [view restoreAnnotations:NO]; assert(items[0].strokeWidth==5);
        slider=(id)[[view valueForKey:@"subbar"] viewWithTag:MyssStyleSize];
        slider.doubleValue=5;
        [view changeStyle:slider];
        draw(400); assert(ink.selected.strokeWidth==5 && items.count==2);
        if (tool==MyssOverlayToolBlur || tool==MyssOverlayToolMosaic) {
            assert([[view valueForKey:@"redactionTextures"] count]==1);
            wheel.momentumPhase=NSEventPhaseNone;
            [view scrollWheel:(id)wheel];
            assert([[view valueForKey:@"redactionTextures"] count]==2);
            [view restoreAnnotations:NO];
        }
        [view restoreAnnotations:NO]; assert(items.count==1);
        [view restoreAnnotations:NO]; assert(items[0].strokeWidth==6);
        [view restoreAnnotations:NO]; assert(items[0].strokeWidth==3);
        [view restoreAnnotations:YES]; assert(items[0].strokeWidth==6);
        [view restoreAnnotations:NO]; [view restoreAnnotations:NO]; assert(!items.count);
        // Restore the default size before comparing default-state reference images.
        slider=(id)[[view valueForKey:@"subbar"] viewWithTag:MyssStyleSize];
        slider.doubleValue=3;
        [view changeStyle:slider];
        [view setActiveToolAndSync:MyssOverlayToolSelect];
    }
    printf("Selection, wheel, trackpad and undo passed for %ld tools\n",(long)MyssOverlayToolEraser-1);
    [view handleActionBarClick:MyssOverlayToolRect];
    drag(80,100,200,160);
    assert(items.count==1);
    drag(80,120,105,140);
    assert(items[0].startPt.x==105);
    drag(225,180,270,190);
    assert(items[0].endPt.x==270);
    [view restoreAnnotations:NO]; assert(items[0].endPt.x==225);
    [view restoreAnnotations:YES]; assert(items[0].endPt.x==270);
    [view setActiveToolAndSync:MyssOverlayToolHighlight]; drag(65,230,300,230);
    [view setActiveToolAndSync:MyssOverlayToolEraser]; drag(120,225,120,235);
    assert(items.count==3);
    [view restoreAnnotations:NO]; assert(items.count==2);
    [view setActiveToolAndSync:MyssOverlayToolSpotlight]; drag(60,80,340,280);
    [view setActiveToolAndSync:MyssOverlayToolText]; drag(400,140,445,145);
    NSTextField *input=[view valueForKey:@"textInput"];
    input.stringValue=@"文字 Test";
    [view finishText:YES];
    assert(items.count==4);
    finished=[view newFinishedImage];
    assert(finished && CGImageGetWidth(finished)==640);
    CGImageRelease(finished);
    puts("Annotation editing, segmented erasing and export passed");
    NSString *reference=argc>1 ? [NSString stringWithUTF8String:argv[1]] : nil;
    // The reference renders a detached view in Generic RGB, not the monitor's ICC profile.
    [pills removeFromSuperview];
    for (int dark=1;dark>=0;dark--) {
        pills.appearance=[NSAppearance appearanceNamed:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
        compareImage(pills,reference,dark?@"zh-bar-side-pills.png":@"zh-bar-side-pills-light.png");
        for (int max=0;max<=1;max++) {
            fx.radiusRatio=max ? 1 : .36;
            MyssEffectPanel *panel=[[MyssEffectPanel alloc] initWithEffects:fx kind:MyssEffectCorner];
            panel.appearance=pills.appearance;
            compareImage(panel,reference,[NSString stringWithFormat:@"zh-bar-corner-slider%@%@.png",max?@"-max":@"",dark?@"":@"-light"]);
        }
        fx.date=YES; fx.mark=MyssMarkTiled; fx.text=@"@msnip";
        for (int min=0;min<=1;min++) {
            fx.opacity=min?.15:1; fx.sizeLevel=min?1:100;
            MyssEffectPanel *panel=[[MyssEffectPanel alloc] initWithEffects:fx kind:MyssEffectWatermark];
            panel.appearance=pills.appearance;
            compareImage(panel,reference,[NSString stringWithFormat:@"zh-bar-watermark-panel%@%@.png",min?@"-min":@"",dark?@"":@"-light"]);
        }
    }
    window.colorSpace=NSColorSpace.genericRGBColorSpace;
    NSDictionary *tools=@{@"rect":@(MyssOverlayToolRect), @"text":@(MyssOverlayToolText), @"mosaic":@(MyssOverlayToolMosaic), @"eraser":@(MyssOverlayToolEraser)};
    for (int dark=1;dark>=0;dark--) {
        window.appearance=[NSAppearance appearanceNamed:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
        NSString *suffix=dark?@"":@"-light";
        MyssOverlayToolbarView *toolbar=[[MyssOverlayToolbarView alloc] initWithLang:MyssLangZhHans scale:1];
        toolbar.appearance=window.appearance;
        compareImage(toolbar,reference,[NSString stringWithFormat:@"zh-bar-toolbar-idle%@.png",suffix]);
        MyssPinBar *bar=[MyssPinBar new];
        bar.appearance=window.appearance;
        compareImage(bar,reference,[NSString stringWithFormat:@"zh-bar-pin-hover%@.png",suffix]);
        MyssOverlayToolbarView *edit=[[MyssOverlayToolbarView alloc] initWithLang:MyssLangZhHans scale:1];
        edit.appearance=window.appearance;
        [edit configureForPin];
        [edit setCanUndo:YES];
        compareImage(edit,reference,[NSString stringWithFormat:@"zh-bar-toolbar-pinedit%@.png",suffix]);
        [toolbar setCanUndo:YES];
        for (NSString *name in tools) {
            [toolbar setActiveTool:[tools[name] intValue]];
            compareImage(toolbar,reference,[NSString stringWithFormat:@"zh-bar-toolbar-%@%@.png",name,suffix]);
            [view setActiveToolAndSync:[tools[name] intValue]];
            compareImage([view valueForKey:@"subbar"],reference,[NSString stringWithFormat:@"zh-bar-subbar-%@%@.png",name,suffix]);
        }
    }
    [view releaseMediaResources];
    return mismatches ? 1 : 0;
} }
