#pragma once
static id bloodsnap_mouse_monitor;
static NSUInteger bloodsnap_selection_generation;
static BloodSnapLanguageJob *bloodsnap_replacement;
static void bloodsnap_feedback(NSString *s) {
    NSData *d=[s dataUsingEncoding:NSUTF8StringEncoding];
    bloodsnap_mac_show_toast(BLOODSNAP_TOAST_TITLE(""),d.bytes,d.length,2200);
}
static NSString *bloodsnap_selection(int32_t *pid,int32_t *editable) {
    uint64_t token=0,length=0;
    int32_t secure=0;
    int rc=bloodsnap_mac_ax_read_selection_ex(&secure,editable,pid,&token,&length);
    NSString *selected=nil;
    if (!rc && !secure && length && length<=65536 && *pid!=getpid()) {
        NSMutableData *bytes=[NSMutableData dataWithLength:length];
        if (bloodsnap_mac_buf_copy(token,bytes.mutableBytes,length)==length) selected=[[NSString alloc] initWithData:bytes encoding:NSUTF8StringEncoding];
    }
    if (token) bloodsnap_mac_buf_free(token);
    return selected;
}
static id bloodsnap_replacement_range(AXUIElementRef element) {
    CFTypeRef range=NULL;
    AXUIElementSetMessagingTimeout(element,.08);
    if (AXUIElementCopyAttributeValue(element,kAXSelectedTextRangeAttribute,&range)!=kAXErrorSuccess)
        AXUIElementCopyAttributeValue(element,CFSTR("AXSelectedTextMarkerRange"),&range);
    if (!range) return nil;
    if (CFGetTypeID(range)==AXValueGetTypeID()) {
        CFRange pos={0};
        if (!AXValueGetValue((AXValueRef)range,kAXValueCFRangeType,&pos) || pos.location<0 || pos.length<1) {
            CFRelease(range); return nil;
        }
    }
    return CFBridgingRelease(range);
}
static void bloodsnap_replace_selected(void) {
    int32_t pid=0,editable=0;
    NSString *source=bloodsnap_selection(&pid,&editable);
    if (!source.length || !editable) {
        bloodsnap_feedback(bloodsnap_ui(@"请授权辅助功能并选中可编辑文字",@"請授予輔助使用權限並選取可編輯文字",@"Select editable text and grant Accessibility"));return;
    }
    AXUIElementRef app=AXUIElementCreateApplication(pid);
    AXUIElementSetMessagingTimeout(app,.08);
    CFTypeRef raw=NULL;
    AXUIElementCopyAttributeValue(app,kAXFocusedUIElementAttribute,&raw);
    CFRelease(app);
    if (!raw) return;
    id element=CFBridgingRelease(raw);
    id selectedRange=bloodsnap_replacement_range((__bridge AXUIElementRef)element);
    if (!selectedRange) {
        bloodsnap_feedback(bloodsnap_ui(@"无法定位选区，请使用划词翻译",@"無法定位選取範圍，請使用劃詞翻譯",@"Cannot verify the range. Use Translate Selection instead."));
        return;
    }
    [bloodsnap_replacement cancel];
    bloodsnap_replacement=[BloodSnapLanguageJob new];
    [bloodsnap_replacement run:@[source] image:nil remote:[NSUserDefaults.standardUserDefaults integerForKey:@"BloodSnap.engine"]==1 completion:^(NSArray *result,NSString *error){
        bloodsnap_replacement=nil;
        if (error) { bloodsnap_feedback(error);return; }
        int32_t now=0,canEdit=0;
        NSString *current=bloodsnap_selection(&now,&canEdit);
        CFTypeRef focus=NULL;
        AXUIElementRef target=AXUIElementCreateApplication(pid);
        AXUIElementSetMessagingTimeout(target,.08);
        AXUIElementCopyAttributeValue(target,kAXFocusedUIElementAttribute,&focus);
        CFRelease(target);
        id rangeNow=bloodsnap_replacement_range((__bridge AXUIElementRef)element);
        BOOL same=focus && CFEqual(focus,(__bridge CFTypeRef)element) && rangeNow && CFEqual((__bridge CFTypeRef)rangeNow,(__bridge CFTypeRef)selectedRange);
        if (focus) CFRelease(focus);
        if (now!=pid || !canEdit || ![current isEqual:source] || !same) {
            bloodsnap_feedback(bloodsnap_ui(@"选区已变化，已取消替换",@"選取範圍已變更，已取消替換",@"Selection changed. Replacement cancelled."));return;
        }
        NSData *d=[result.firstObject dataUsingEncoding:NSUTF8StringEncoding];
        if (bloodsnap_mac_input_replace_paste_to_pid(pid,d.bytes,d.length)!=BLOODSNAP_MAC_OK) bloodsnap_feedback(bloodsnap_ui(@"无法替换",@"無法替換",@"Replacement failed"));
    }];
}
static void bloodsnap_pin_text(NSString *text) {
    size_t w=360,h=160;
    CGColorSpaceRef cs=CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx=CGBitmapContextCreate(NULL,w,h,8,4*w,cs,(CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(cs); if (!ctx) return;
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext=[NSGraphicsContext graphicsContextWithCGContext:ctx flipped:NO];
    NSColor *bg=[NSColor colorWithSRGBRed:1 green:.96 blue:.73 alpha:1];
    unsigned rgb=0;
    if (text.length==7 && [text hasPrefix:@"#"]) {
        NSScanner *scanner=[NSScanner scannerWithString:[text substringFromIndex:1]];
        if ([scanner scanHexInt:&rgb] && scanner.isAtEnd) bg=[NSColor colorWithSRGBRed:(rgb>>16)/255. green:((rgb>>8)&255)/255. blue:(rgb&255)/255. alpha:1];
    }
    [bg setFill]; NSRectFill(NSMakeRect(0,0,w,h));
    [text drawInRect:NSMakeRect(14,12,w-28,h-24) withAttributes:@{NSFontAttributeName:[NSFont systemFontOfSize:16],NSForegroundColorAttributeName:bg.brightnessComponent<.65 ? NSColor.whiteColor:NSColor.blackColor}];
    [NSGraphicsContext restoreGraphicsState];
    uint32_t pin=0;
    bloodsnap_mac_pin_show(CGBitmapContextGetData(ctx),w*h*4,w,h,1,NAN,NAN,&pin);
    CGContextRelease(ctx);
}
static void bloodsnap_selection_action(NSInteger tag) {
    bloodsnap_mac_selection_bubble_close();
    if (tag==4) {bloodsnap_replace_selected();return;}
    if (tag<=3) {bloodsnap_mac_event_push(BLOODSNAP_EVENT_SELECTION_ACTION,tag,0,0,0,0,0);return;}
    int32_t pid=0,editable=0;
    NSString *s=bloodsnap_selection(&pid,&editable);
    if (!s.length) return;
    if (tag==5) {
        NSURLComponents *url=[NSURLComponents componentsWithString:@"https://www.google.com/search"];
        url.queryItems=@[[NSURLQueryItem queryItemWithName:@"q" value:s]];
        [NSWorkspace.sharedWorkspace openURL:url.URL];
    } else if (tag==6) {
        NSString *path=s.stringByExpandingTildeInPath;
        if (path.isAbsolutePath && [NSFileManager.defaultManager fileExistsAtPath:path]) [NSWorkspace.sharedWorkspace activateFileViewerSelectingURLs:@[[NSURL fileURLWithPath:path]]];
        else if (bloodsnap_service_url([s componentsSeparatedByString:@"?"].firstObject,NO) || [s hasPrefix:@"http://"]) {
            NSURL *u=[NSURL URLWithString:s]; if (u.host && !u.user && !u.password) [NSWorkspace.sharedWorkspace openURL:u];
        } else NSBeep();
    } else if (tag==10) {
        NSData *data=[s dataUsingEncoding:NSUTF8StringEncoding];
        if (bloodsnap_mac_shelf_add_text(data.bytes,data.length)!=BLOODSNAP_MAC_OK) NSBeep();
    } else if (tag==11) bloodsnap_pin_text(s);
    else {
        NSPasteboard *pb=NSPasteboard.generalPasteboard;
        if (tag==8) {
            NSString *existing=[pb stringForType:NSPasteboardTypeString];
            if (existing.length) s=[NSString stringWithFormat:@"%@\n%@",existing,s];
        } else if (tag==9) s=[[s componentsSeparatedByCharactersInSet:NSCharacterSet.newlineCharacterSet] componentsJoinedByString:@" "];
        [pb clearContents]; [pb setString:s forType:NSPasteboardTypeString];
    }
}
void bloodsnap_watch_selection(BOOL enabled) {
    bloodsnap_selection_generation++;
    if (bloodsnap_mouse_monitor) [NSEvent removeMonitor:bloodsnap_mouse_monitor];
    bloodsnap_mouse_monitor=nil;
    bloodsnap_mac_selection_bubble_close();
    if (!enabled || !AXIsProcessTrusted()) return;
    __block BOOL dragged=NO;
    bloodsnap_mouse_monitor=[NSEvent addGlobalMonitorForEventsMatchingMask:NSEventMaskLeftMouseDown|NSEventMaskLeftMouseDragged|NSEventMaskLeftMouseUp|NSEventMaskScrollWheel|NSEventMaskKeyDown handler:^(NSEvent *e){
        NSUInteger generation=++bloodsnap_selection_generation;
        if (e.type==NSEventTypeLeftMouseDragged) {dragged=YES;return;}
        if (e.type!=NSEventTypeLeftMouseUp) {dragged=NO;bloodsnap_mac_selection_bubble_close();return;}
        if (!dragged && e.clickCount<2) return;
        dragged=NO;
        NSPoint point=NSEvent.mouseLocation;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW,120*NSEC_PER_MSEC),dispatch_get_main_queue(),^{
            if (generation!=bloodsnap_selection_generation) return;
            int32_t pid=0,editable=0;
            if (bloodsnap_selection(&pid,&editable).length) bloodsnap_mac_selection_bubble_show(point.x-100,point.y+12,editable);
        });
    }];
}
