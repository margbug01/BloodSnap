static NSEvent *workspaceMouse(MyssLiveTextImageView *view, NSEventType type, CGFloat x, CGFloat y, NSEventModifierFlags flags) {
    NSPoint point=[view convertPoint:NSMakePoint(x,y) toView:nil];
    return [NSEvent mouseEventWithType:type location:point modifierFlags:flags timestamp:0 windowNumber:view.window.windowNumber context:nil eventNumber:0 clickCount:1 pressure:1];
}
static void checkStreamDelegate(void) {
    NSURLSession *session=[NSURLSession sessionWithConfiguration:NSURLSessionConfiguration.ephemeralSessionConfiguration];
    NSURLSessionDataTask *task=[session dataTaskWithURL:[NSURL URLWithString:@"https://example.invalid/"]];
    myss_mac_event_clear();
    MyssSseStreamDelegate *stream=[MyssSseStreamDelegate new];
    stream.streamId=42; stream.statusCode=200;
    NSData *message=[@"文" dataUsingEncoding:NSUTF8StringEncoding];
    for (NSUInteger index=0;index<message.length;index++) {
        [stream URLSession:session dataTask:task didReceiveData:[message subdataWithRange:NSMakeRange(index,1)]];
    }
    uint32_t event; int64_t a,b,c,d; uint64_t token,length;
    assert(myss_mac_poll_event(&event,&a,&b,&c,&d,&token,&length)==1 && event==MYSS_EVENT_SSE_CHUNK && a==42 && length==message.length);
    uint8_t output[3];
    assert(myss_mac_buf_copy(token,output,3)==3 && !memcmp(output,message.bytes,3));
    myss_mac_buf_free(token);
    stream.statusCode=429;
    [stream URLSession:session dataTask:task didReceiveData:message];
    [stream URLSession:session task:task didCompleteWithError:nil];
    assert(myss_mac_poll_event(&event,&a,&b,&c,&d,&token,&length)==1 && event==MYSS_EVENT_SSE_ERROR && b==429);
    myss_mac_buf_free(token);
    [session invalidateAndCancel];
}
static void checkWorkspace(void) {
    checkStreamDelegate();
    NSImage *image=audit_make_sample_image(360,220,NO);
    NSArray *boxes=@[[NSValue valueWithRect:NSMakeRect(.1,.7,.8,.12)], [NSValue valueWithRect:NSMakeRect(.1,.25,.8,.12)]];
    MyssOcrWindowController *ocr=win_build_ocr_controller(image,boxes,@"Second\nFirst",@"Copy",@"Translate");
    g_ocr_ctrl=ocr;
    MyssTextWorkspace *root=(MyssTextWorkspace *)ocr.window.contentView;
    MyssLiveTextImageView *view=ocr.liveView;
    view.observations=@[@"First",@"Second"];
    [view mapText];
    [ocr.window setContentSize:ocr.window.contentMinSize];
    [root layoutSubtreeIfNeeded];
    NSRect fit=[view aspectFitRect];
    CGFloat x=NSMidX(fit),y=NSMinY(fit)+.75*NSHeight(fit);
    [view mouseDown:workspaceMouse(view,NSEventTypeLeftMouseDown,x-10,y-4,0)];
    [view mouseUp:workspaceMouse(view,NSEventTypeLeftMouseUp,x+10,y+4,0)];
    assert([[ocr.textView.string substringWithRange:ocr.textView.selectedRange] isEqual:@"First"]);
    [root imageTool:root.tools.lastObject];
    assert(NSWidth(view.aspectFitRect)>NSWidth(fit));
    [view mouseDown:workspaceMouse(view,NSEventTypeLeftMouseDown,x,y,NSEventModifierFlagOption)];
    [view mouseUp:workspaceMouse(view,NSEventTypeLeftMouseUp,x+20,y,NSEventModifierFlagOption)];
    assert(NSMidX(view.aspectFitRect)>x);
    [root imageTool:root.tools[3]];
    assert(NSEqualRects(view.aspectFitRect,fit));
    [root.from selectItemAtIndex:3]; [root.to selectItemAtIndex:4];
    [root swapLanguages:nil];
    assert([root.sourceCode isEqual:@"ja"] && [root.targetCode isEqual:@"en"]);
    [root.engine selectItemAtIndex:MyssProfile];
    [root optionsChanged:nil];
    myss_mac_event_clear();
    [ocr onTranslate:nil];
    uint32_t kind; int64_t from,to,c,d; uint64_t token,len;
    assert(myss_mac_poll_event(&kind,&from,&to,&c,&d,&token,&len)==1);
    assert(kind==MYSS_EVENT_TRANSLATE_SUBMIT && from==4 && to==3 && myss_mac_translate_profile_pending());
    myss_mac_buf_free(token);
    [root.engine selectItemAtIndex:MyssCompare];
    [root optionsChanged:root.engine];
    assert(!myss_mac_translate_profile_pending());
    assert(root.state==MyssReady && !root.other.hidden && !NSIntersectsRect(root.result.frame,root.other.frame));
    assert(!NSIntersectsRect(root.settings.frame,root.to.frame));
    [root display:@"Apple result" secondary:NO valid:YES];
    [root display:@"Model result" secondary:YES valid:YES];
    myss_mac_event_clear();
    NSPasteboard *board=[NSPasteboard pasteboardWithUniqueName];
    [g_trans_ctrl copyResult:root.resultCopy toBoard:board];
    assert([[board stringForType:NSPasteboardTypeString] isEqual:@"Apple result"]);
    [g_trans_ctrl copyResult:root.otherCopy toBoard:board];
    assert([[board stringForType:NSPasteboardTypeString] isEqual:@"Model result"]);
    [board clearContents]; [board releaseGlobally];
    for (NSButton *button in @[root.speak,root.otherSpeak]) {
        [button sendAction:button.action to:button.target];
        assert(myss_mac_poll_event(&kind,&from,&to,&c,&d,&token,&len)==1 && kind==MYSS_EVENT_TRANSLATE_SPEAK);
        uint8_t bytes[64]={0}; assert(myss_mac_buf_copy(token,bytes,sizeof(bytes))==len);
        assert(!strcmp((char *)bytes,button==root.speak ? "Apple result" : "Model result"));
        myss_mac_buf_free(token);
    }
    NSString *out=NSProcessInfo.processInfo.environment[@"MYSS_AUDIT_OUT"];
    if (out) for (NSString *name in @[NSAppearanceNameAqua,NSAppearanceNameDarkAqua]) {
        ocr.window.appearance=[NSAppearance appearanceNamed:name];
        audit_save_window_png(ocr.window,[out stringByAppendingPathComponent:[name stringByAppendingString:@".png"]]);
    }
    myss_mac_ocr_window_close();
    myss_mac_event_clear();
    puts("OCR marquee, pan, fit, swap, profile event, dual results and speech payloads passed");
}
static void checkServices(void) {
    @autoreleasepool { checkWorkspace(); }
    NSPasteboard *board=[NSPasteboard pasteboardWithUniqueName];
    NSString *path=[NSTemporaryDirectory() stringByAppendingPathComponent:[NSUUID.UUID.UUIDString stringByAppendingString:@".png"]];
    NSData *name=[path dataUsingEncoding:NSUTF8StringEncoding];
    NSBitmapImageRep *rep=[[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL pixelsWide:4 pixelsHigh:4 bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:16 bitsPerPixel:32];
    NSData *image=[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    for (NSString *bundle in @[@"com.apple.MobileSMS",@"com.apple.finder",@"com.apple.Terminal"]) @autoreleasepool {
        assert(myss_write_projection(board,bundle,image.bytes,image.length,name.bytes,name.length,3)==MYSS_MAC_OK);
        if (myss_projection(bundle)==2) {
            assert([[board stringForType:NSPasteboardTypeString] isEqual:path]);
            assert([[NSData dataWithContentsOfFile:path] isEqual:image]);
        } else {
            assert([[board dataForType:NSPasteboardTypePNG] isEqual:image]);
            assert([board.types containsObject:NSPasteboardTypeFileURL]==(myss_projection(bundle)==1));
        }
    }
    [board clearContents]; [board releaseGlobally];
    [NSFileManager.defaultManager removeItemAtPath:path error:nil];
    puts("Private pasteboard PNG, Finder URL and terminal path passed");
    NSString *base=NSProcessInfo.processInfo.environment[@"MYSS_TEST_MODEL_PORT"];
    if (!base.length) return;
    NSUserDefaults *d=NSUserDefaults.standardUserDefaults;
    NSDictionary *original=[d volatileDomainForName:NSArgumentDomain];
    NSMutableDictionary *overrides=[original mutableCopy];
    overrides[@"MySs.model"]=@"synthetic";
    for (NSString *test in @[@"ok",@"bad",@"large",@"cancel"]) @autoreleasepool {
        overrides[@"MySs.endpoint"]=[NSString stringWithFormat:@"http://127.0.0.1:%d/%@",base.intValue,test];
        [d setVolatileDomain:overrides forName:NSArgumentDomain];
        __block BOOL done=NO;
        __weak MyssLanguageJob *weak;
        @autoreleasepool {
            MyssLanguageJob *job=[MyssLanguageJob new]; weak=job;
            [job run:@[@"Synthetic text"] image:nil remote:YES completion:^(NSArray *lines,NSString *error){
                assert(![test isEqual:@"cancel"]);
                if ([test isEqual:@"ok"]) assert([lines.firstObject isEqual:@"测试"] && !error);
                else assert(!lines && error.length);
                done=YES;
            }];
            if ([test isEqual:@"cancel"]) { [job cancel]; done=YES; }
        }
        NSDate *deadline=[NSDate dateWithTimeIntervalSinceNow:5];
        while ((!done || weak) && deadline.timeIntervalSinceNow>0) @autoreleasepool { myss_mac_pump_events(10); }
        assert(done && !weak);
    }
    overrides[@"MySs.endpoint"]=[NSString stringWithFormat:@"http://127.0.0.1:%d/ok",base.intValue];
    [d setVolatileDomain:overrides forName:NSArgumentDomain];
    @autoreleasepool {
        MyssTranslateWindowController *ctrl=win_build_translate_controller(@"Synthetic text",@"");
        g_trans_ctrl=ctrl;
        MyssTextWorkspace *root=ctrl.workspace;
        [root.engine selectItemAtIndex:MyssCompare];
        [root optionsChanged:nil];
        [ctrl onTranslate:nil];
        NSDate *deadline=[NSDate dateWithTimeIntervalSinceNow:5];
        while (root.state==MyssRunning && deadline.timeIntervalSinceNow>0) @autoreleasepool { myss_mac_pump_events(10); }
        assert(root.state==MyssFailed && !root.resultCopy.enabled && root.otherCopy.enabled);
        assert([ctrl.comparison.string isEqual:@"测试"] && root.otherSpeak.enabled && !root.speak.enabled);
        [ctrl onTranslate:nil];
        assert([ctrl.comparison.string isEqual:@"测试"] && root.otherCopy.enabled);
        [root.engine selectItemAtIndex:MyssModel]; [root optionsChanged:nil];
        __weak MyssLanguageJob *job;
        @autoreleasepool {
            [ctrl onTranslate:nil];
            job=ctrl.remoteJob;
            assert(root.state==MyssRunning && job);
            myss_mac_translate_window_close();
        }
        while (job && deadline.timeIntervalSinceNow>0) @autoreleasepool { myss_mac_pump_events(10); }
        assert(!job);
    }
    [d setVolatileDomain:original forName:NSArgumentDomain];
    NSMutableSet *messages=[NSMutableSet set];
    for (NSNumber *status in @[@0,@401,@402,@429,@500,@200]) [messages addObject:myss_service_error(status.integerValue,nil,nil)];
    assert(messages.count==6);
    assert([myss_service_error(429,nil,[@"insufficient_quota" dataUsingEncoding:NSUTF8StringEncoding]) isEqual:myss_service_error(402,nil,nil)]);
    puts("Synthetic model, malformed JSON, oversized response, cancellation and task release passed");
}
