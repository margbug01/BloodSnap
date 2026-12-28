// Native ready/live controls, no desktop capture and no microphone access.
static void checkRecLayout(BloodSnapRecHudController *hud) {
    assert(NSContainsRect(hud.screen.visibleFrame,hud.barPanel.frame));
    for (NSView *a in hud.bar.subviews) {
        if (a.hidden) continue;
        assert(NSContainsRect(hud.bar.bounds,a.frame));
        if ([a isKindOfClass:BloodSnapRecButton.class]) {
            BloodSnapRecButton *b=(id)a;
            if (b.symbol) {
                CGImageRef mask=bloodsnap_ink_mask(b.symbol,18,NSFontWeightMedium,1);
                assert(mask && CGImageGetWidth(mask)>3 && CGImageGetHeight(mask)>3);
                CGImageRelease(mask);
            }
        }
        for (NSView *b in hud.bar.subviews) {
            if (a!=b && !b.hidden) assert(!NSIntersectsRect(a.frame,b.frame));
        }
    }
}

static void renderRecHUD(BloodSnapRecHudController *hud, NSString *name) {
    NSString *dir=NSProcessInfo.processInfo.environment[@"BLOODSNAP_RECORDING_PREVIEW"];
    if (!dir) return;
    NSRect canvas=NSMakeRect(0,0,1100,568);
    NSBitmapImageRep *rep=[[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL pixelsWide:2200 pixelsHigh:1136 bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
    rep.size=canvas.size;
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext=[NSGraphicsContext graphicsContextWithBitmapImageRep:rep];
    NSGradient *bg=[[NSGradient alloc] initWithStartingColor:[NSColor colorWithSRGBRed:.24 green:.4 blue:.76 alpha:1] endingColor:[NSColor colorWithSRGBRed:.05 green:.08 blue:.18 alpha:1]];
    [bg drawInRect:canvas angle:-65];
    NSString *path=NSProcessInfo.processInfo.environment[@"BLOODSNAP_RECORDING_BACKDROP"];
    if (path) [[[NSImage alloc] initWithContentsOfFile:path] drawInRect:canvas];
    NSPoint offset=NSMakePoint(952-NSMaxX(hud.region),104-NSMinY(hud.region));
    for (NSWindow *win in @[hud.borderWin,hud.inkWin,hud.barPanel]) {
        NSView *view=win.contentView;
        [view layoutSubtreeIfNeeded];
        NSBitmapImageRep *snap=[view bitmapImageRepForCachingDisplayInRect:view.bounds];
        [view cacheDisplayInRect:view.bounds toBitmapImageRep:snap];
        [snap drawInRect:NSOffsetRect(win.frame,offset.x,offset.y) fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1 respectFlipped:NO hints:nil];
    }
    [NSGraphicsContext restoreGraphicsState];
    NSData *png=[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    assert([png writeToFile:[dir stringByAppendingPathComponent:name] atomically:YES]);
}

static void checkRecordingHUD(void) {
    [NSApplication sharedApplication];
    assert([rec_clock_text(3) isEqual:@"00:03"] && [rec_clock_text(3665) isEqual:@"01:01:05"]);
    NSRect monitor=NSMakeRect(-1280,240,1280,720);
    NSSize size=NSMakeSize(842,48);
    for (NSValue *v in @[[NSValue valueWithRect:monitor],[NSValue valueWithRect:NSMakeRect(-1260,241,200,200)],[NSValue valueWithRect:NSMakeRect(-1100,700,130,90)]]) {
        NSRect frame={rec_bar_origin(v.rectValue,size,monitor),size};
        assert(NSContainsRect(monitor,frame));
        if (!NSEqualRects(v.rectValue,monitor)) assert(!NSIntersectsRect(frame,v.rectValue));
    }
    __weak BloodSnapRecHudController *released;
    @autoreleasepool {
        CGFloat x=MAX(40,CGDisplayBounds(CGMainDisplayID()).size.width-900);
        assert(!rec_create_hud(x,90,720,366,NO,NO));
        BloodSnapRecHudController *hud=g_rec_hud;
        released=hud;
        hud.mic=NO; hud.system=NO;
        [hud refresh];
        checkRecLayout(hud);
        assert(hud.fps==30 && !hud.live && !hud.buttons[@(RecPause)].enabled);
        assert(hud.borderWin.ignoresMouseEvents && hud.inkWin.ignoresMouseEvents);
        [hud.buttons[@(RecSystem)] performClick:nil];
        assert(hud.system && !bloodsnap_mac_rec_mic_enabled());
        renderRecHUD(hud,@"ready.png");
        [hud.buttons[@(RecMic)] performClick:nil];
        assert(bloodsnap_mac_rec_mic_enabled());
        [hud.buttons[@(InkText)] performClick:nil];
        assert(!hud.inkWin.ignoresMouseEvents && !hud.ink.text.hidden);
        checkRecLayout(hud);
        [hud.buttons[@(InkOff)] performClick:nil];
        assert(hud.inkWin.ignoresMouseEvents && hud.ink.text.hidden);
        [hud moveBy:NSMakePoint(10,-15)];
        assert(NSEqualRects(hud.inkWin.frame,hud.region));
        NSMenuItem *item=[NSMenuItem new]; item.tag=60;
        [hud selectFPS:item];
        [hud.buttons[@(RecRecord)] performClick:nil];
        assert(hudEvent==BLOODSNAP_EVENT_REC_BEGIN && hudArgs[0]==x+10 && hudArgs[1]==105 && hudArgs[2]==60 && hudArgs[3]==1);
        assert(hud.waiting && !hud.buttons[@(RecRecord)].enabled);
        g_recorder=[BloodSnapLiveRecorder new];
        g_recorder->_fps=60;
        g_recorder.outputPath=NSTemporaryDirectory();
        rec_hud_started();
        assert(hud.live && !hud.waiting && hud.buttons[@(RecPause)].enabled);
        assert(!hud.buttons[@(RecMic)].enabled && !hud.buttons[@(RecSystem)].enabled);
        checkRecLayout(hud);
        [hud.buttons[@(RecPause)] performClick:nil];
        assert(hudEvent==BLOODSNAP_EVENT_REC_PAUSE_TOGGLE && rec_toggle_at(20)==1 && hud.paused);
        assert(rec_toggle_at(23)==0 && !hud.paused);
        [hud.buttons[@(InkArrow)] performClick:nil];
        NSEvent *down=[NSEvent mouseEventWithType:NSEventTypeLeftMouseDown location:NSMakePoint(275,114)
            modifierFlags:0 timestamp:0 windowNumber:hud.inkWin.windowNumber context:nil eventNumber:1 clickCount:1 pressure:1];
        NSEvent *up=[NSEvent mouseEventWithType:NSEventTypeLeftMouseUp location:NSMakePoint(435,245)
            modifierFlags:0 timestamp:0 windowNumber:hud.inkWin.windowNumber context:nil eventNumber:2 clickCount:1 pressure:0];
        [hud.ink mouseDown:down];
        [hud.ink mouseUp:up];
        assert(hud.ink.strokes.count==1 && hud.buttons[@(RecUndo)].enabled);
        hud.timerLabel.stringValue=rec_clock_text(42);
        renderRecHUD(hud,@"live.png");
        [hud.buttons[@(RecUndo)] performClick:nil];
        assert(hud.ink.strokes.count==0 && !hud.buttons[@(RecUndo)].enabled);
        [hud.buttons[@(RecCancel)] performClick:nil];
        assert(hud.confirming && !hud.waiting && hudEvent!=BLOODSNAP_EVENT_REC_CANCEL);
        checkRecLayout(hud);
        [hud.buttons[@(RecKeep)] performClick:nil];
        [hud.buttons[@(RecRecord)] performClick:nil];
        assert(hudEvent==BLOODSNAP_EVENT_REC_STOP && hud.waiting);
        bloodsnap_mac_rec_cancel_live();
        bloodsnap_mac_rec_hud_close();
    }
    assert(!released);
    assert(!rec_create_hud(40,60,340,240,YES,NO));
    assert(g_rec_hud.gif && g_rec_hud.fps==15 && !g_rec_hud.mic && !g_rec_hud.system);
    assert(g_rec_hud.buttons[@(RecMic)].hidden && g_rec_hud.buttons[@(RecSystem)].hidden);
    [g_rec_hud.buttons[@(RecCancel)] performClick:nil];
    assert(hudEvent==BLOODSNAP_EVENT_REC_CANCEL);
    bloodsnap_mac_rec_hud_close();
    puts("Recording ready, frame movement, controls, pause, cancel, GIF and HUD teardown passed");
}
