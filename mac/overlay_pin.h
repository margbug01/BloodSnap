// BloodSnapPinView interactions. All OCR geometry is normalized so zoom never starts another request.
- (void)readText {
    if (!_image || _lines || _reading) return;
    _reading=YES;
    __weak BloodSnapPinView *weakSelf=self;
    NSUInteger generation=_generation;
    bloodsnap_read_pin_lines(_image,^(NSArray<BloodSnapTextLine *> *lines){
        BloodSnapPinView *view=weakSelf;
        if (!view || view->_generation!=generation) return;
        view->_reading=NO;
        view->_lines=lines;
        [view.window invalidateCursorRectsForView:view];
    });
}

- (void)hideBar {
    if (!_barPanel) return;
    [_barPanel.parentWindow removeChildWindow:_barPanel];
    [_barPanel orderOut:nil];
    _barPanel.contentView=nil;
    _barPanel=nil;
}
- (void)deferHideBar {
    __weak BloodSnapPinView *weakSelf=self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,150*NSEC_PER_MSEC),dispatch_get_main_queue(),^{
        BloodSnapPinView *view=weakSelf;
        if (!view || !view->_barPanel) return;
        NSPoint pt=NSEvent.mouseLocation;
        if (!NSPointInRect(pt,view.window.frame) && !NSPointInRect(pt,view->_barPanel.frame)) [view hideBar];
    });
}
- (void)positionBar {
    if (!_barPanel) return;
    NSRect frame=self.window.frame, work=self.window.screen.visibleFrame;
    NSRect r=_barPanel.frame;
    r.origin.x=round(MAX(NSMinX(work),MIN(NSMaxX(work)-NSWidth(r),NSMidX(frame)-NSWidth(r)/2)));
    r.origin.y=NSMaxY(frame)+2;
    if (NSMaxY(r)>NSMaxY(work)) r.origin.y=MAX(NSMinY(work),NSMinY(frame)-NSHeight(r)-2);
    [_barPanel setFrameOrigin:r.origin];
}
- (void)mouseEntered:(__unused NSEvent *)event {
    if (!_image || !self.window.visible || self.pinPanel.isClickThrough) return;
    [self readText];
    if (_barPanel) return;
    BloodSnapPinBar *bar=[BloodSnapPinBar new];
    bar.pin=self;
    _barPanel=[[NSPanel alloc] initWithContentRect:bar.bounds styleMask:NSWindowStyleMaskBorderless|NSWindowStyleMaskNonactivatingPanel backing:NSBackingStoreBuffered defer:NO];
    _barPanel.opaque=NO;
    _barPanel.backgroundColor=NSColor.clearColor;
    _barPanel.hasShadow=YES;
    _barPanel.hidesOnDeactivate=NO;
    _barPanel.releasedWhenClosed=NO;
    _barPanel.contentView=bar;
    [self positionBar];
    [self.window addChildWindow:_barPanel ordered:NSWindowAbove];
}
- (void)mouseExited:(__unused NSEvent *)event { [self deferHideBar]; }
- (void)performBarAction:(NSInteger)index modifiers:(NSEventModifierFlags)flags {
    if (!_image) return;
    switch (index) {
        case 1: [self onMenuEdit:nil]; break;
        case 2: [self onMenuOcr:nil]; break;
        case 3: bloodsnap_language_image(_image,self.pinPanel.imgScale,3,self.window.frame); break;
        case 4: [self onMenuCopy:nil]; break;
        case 5: {
            NSURL *folder=bloodsnap_save_directory();
            NSString *name=[NSString stringWithFormat:@"BloodSnap-%@.png",NSUUID.UUID.UUIDString];
            if ((flags & NSEventModifierFlagShift) || !bloodsnap_overlay_write_cgimage_file(_image,self.pinPanel.imgScale,[folder URLByAppendingPathComponent:name],NO)) [self onMenuSave:nil];
            else {
                NSData *msg=[[bloodsnap_ui(@"已保存到 ",@"已儲存至 ",@"Saved to ") stringByAppendingString:folder.lastPathComponent] dataUsingEncoding:NSUTF8StringEncoding];
                bloodsnap_mac_show_toast(BLOODSNAP_TOAST_TITLE(""),msg.bytes,msg.length,1200);
            }
            break;
        }
        case 6: [self onMenuClose:nil]; break;
        case 7:
            if (flags & NSEventModifierFlagShift) bloodsnap_restore_pin_interaction();
            else [self.pinPanel toggleClickThrough];
            break;
    }
}

- (NSRect)lineRect:(BloodSnapTextLine *)line {
    return CGRectApplyAffineTransform(line.box,CGAffineTransformMakeScale(NSWidth(self.bounds),NSHeight(self.bounds)));
}
- (void)resetCursorRects {
    for (BloodSnapTextLine *line in _lines) [self addCursorRect:[self lineRect:line] cursor:NSCursor.IBeamCursor];
}

- (NSUInteger)lineAt:(NSPoint)point nearest:(BOOL)nearest {
    CGFloat best=CGFLOAT_MAX;
    NSUInteger index=NSNotFound;
    for (NSUInteger i=0;i<_lines.count;i++) {
        NSRect r=[self lineRect:_lines[i]];
        if (NSPointInRect(point,r)) return i;
        if (!nearest) continue;
        CGFloat dx=MAX(0,MAX(NSMinX(r)-point.x,point.x-NSMaxX(r)));
        CGFloat distance=hypot(dx,point.y-NSMidY(r));
        if (distance<best) { best=distance; index=i; }
    }
    return index;
}

- (void)clearSelection {
    [_highlight removeFromSuperlayer];
    _highlight=nil;
    _selectedText=nil;
}

// Interpolate Core Text advances between measured word edges. Ignore
// overlapping Vision boxes that would invert a selection.
static CGFloat pin_offset(BloodSnapTextLine *line, CTLineRef run, CGFloat value, BOOL toText) {
    CGFloat width = MAX(1,CTLineGetTypographicBounds(run,NULL,NULL,NULL));
    CGFloat a = 0, b = 0;
    for (NSNumber *key in [line.wordEdges.allKeys sortedArrayUsingSelector:@selector(compare:)]) {
        CGFloat x = (line.wordEdges[key].doubleValue - NSMinX(line.box))/NSWidth(line.box);
        CGFloat y = CTLineGetOffsetForStringIndex(run,key.integerValue,NULL)/width;
        CGFloat input = toText ? x : y, output = toText ? y : x;
        if (input <= a || input >= 1 || output <= b || output >= 1) continue;
        if (input >= value) return b + (value-a)*(output-b)/(input-a);
        a = input;
        b = output;
    }
    return b + (value-a)*(1-b)/(1-a);
}

- (void)selectTo:(NSPoint)point {
    NSUInteger end=[self lineAt:point nearest:YES];
    if (_anchorLine==NSNotFound || end==NSNotFound) return;
    BOOL reverse=end<_anchorLine || (end==_anchorLine && point.x<_anchorX);
    NSUInteger first=MIN(_anchorLine,end), last=MAX(_anchorLine,end);
    NSMutableArray *parts=[NSMutableArray array];
    CGMutablePathRef path=CGPathCreateMutable();
    for (NSUInteger i=first;i<=last;i++) {
        BloodSnapTextLine *line=_lines[i];
        NSRect r=[self lineRect:line];
        CTLineRef run=bloodsnap_fx_line(line.text,[NSFont systemFontOfSize:16],NSColor.blackColor);
        CGFloat width=MAX(1,CTLineGetTypographicBounds(run,NULL,NULL,NULL));
        CGFloat x0=i==first ? (reverse?point.x:_anchorX) : NSMinX(r);
        CGFloat x1=i==last ? (reverse?_anchorX:point.x) : NSMaxX(r);
        if (x1<=NSMinX(r) || x0>=NSMaxX(r) || NSIsEmptyRect(r)) { CFRelease(run); continue; }
        CFIndex start=x0<=NSMinX(r)?0:CTLineGetStringIndexForPosition(run,CGPointMake(pin_offset(line,run,(x0-NSMinX(r))/NSWidth(r),YES)*width,0));
        CFIndex stop=x1>=NSMaxX(r)?line.text.length:CTLineGetStringIndexForPosition(run,CGPointMake(pin_offset(line,run,(x1-NSMinX(r))/NSWidth(r),YES)*width,0));
        if (start>=0 && stop>start && (NSUInteger)stop<=line.text.length) {
            NSRange range=[line.text rangeOfComposedCharacterSequencesForRange:NSMakeRange(start,stop-start)];
            [parts addObject:[line.text substringWithRange:range]];
            CGFloat left=pin_offset(line,run,CTLineGetOffsetForStringIndex(run,range.location,NULL)/width,NO)*NSWidth(r);
            CGFloat right=pin_offset(line,run,CTLineGetOffsetForStringIndex(run,NSMaxRange(range),NULL)/width,NO)*NSWidth(r);
            CGPathAddRect(path,NULL,NSMakeRect(NSMinX(r)+left,NSMinY(r),right-left,NSHeight(r)));
        }
        CFRelease(run);
    }
    if (!_highlight) {
        _highlight=[CAShapeLayer layer];
        _highlight.fillColor=[NSColor.systemBlueColor colorWithAlphaComponent:.35].CGColor;
        [self.layer addSublayer:_highlight];
    }
    _highlight.path=path;
    CGPathRelease(path);
    _selectedText=[parts componentsJoinedByString:@"\n"];
}

- (void)copySelection:(__unused id)sender {
    if (!_selectedText.length) return;
    NSData *data=[_selectedText dataUsingEncoding:NSUTF8StringEncoding];
    bloodsnap_mac_clipboard_write_text(data.bytes,data.length);
}

- (void)onMenuEdit:(__unused id)sender {
    BloodSnapPinPanel *pin=self.pinPanel;
    if (!_image || !pin || captureSession) return;
    [self clearSelection];
    NSScreen *screen=pin.screen ?: NSScreen.mainScreen;
    NSRect frame=screen.visibleFrame;
    NSRect rect=NSMakeRect(NSMinX(pin.frame)-NSMinX(frame),NSMaxY(frame)-NSMaxY(pin.frame),NSWidth(pin.frame),NSHeight(pin.frame));
    CGFloat fit=MIN(1,MIN((NSWidth(frame)-60)/NSWidth(rect),(NSHeight(frame)-112)/NSHeight(rect)));
    rect.size.width*=fit;
    rect.size.height*=fit;
    rect.origin.x=MAX(0,MIN(rect.origin.x,NSWidth(frame)-NSWidth(rect)));
    rect.origin.y=MAX(0,MIN(rect.origin.y,NSHeight(frame)-NSHeight(rect)));
    BloodSnapOverlayPanel *panel=[[BloodSnapOverlayPanel alloc] initWithContentRect:frame styleMask:NSWindowStyleMaskBorderless|NSWindowStyleMaskNonactivatingPanel backing:NSBackingStoreBuffered defer:NO];
    panel.opaque=NO;
    panel.backgroundColor=NSColor.clearColor;
    panel.level=NSFloatingWindowLevel+1;
    panel.hasShadow=NO;
    panel.hidesOnDeactivate=NO;
    panel.acceptsMouseMovedEvents=YES;
    panel.releasedWhenClosed=NO;
    NSData *tag=[bloodsnap_ui(@"zh-Hans",@"zh-Hant",@"en") dataUsingEncoding:NSUTF8StringEncoding];
    BloodSnapOverlayLang lang=bloodsnap_overlay_parse_lang(tag.bytes,tag.length);
    BloodSnapOverlayView *view=[[BloodSnapOverlayView alloc] initWithFrame:NSMakeRect(0,0,NSWidth(frame),NSHeight(frame)) cgImage:_image scale:screen.backingScaleFactor colorSpace:0 lang:lang snapRects:@[]];
    panel.contentView=view;
    captureSession=[BloodSnapCaptureSession new];
    captureSession.panels=[NSMutableArray arrayWithObject:panel];
    captureSession.active=view;
    _editor=view;
    __weak BloodSnapPinView *weakSelf=self;
    [view editPinInRect:rect completion:^(CGImageRef image) {
        BloodSnapPinView *target=weakSelf;
        BloodSnapPinPanel *p=target.pinPanel;
        if (!target || !p.pinView) return;
        target->_editor=nil;
        if (image) {
            CGImageRetain(image);
            [target releaseImage];
            target->_image=image;
            target.layer.contents=(__bridge id)image;
            p.imgW=(uint32_t)CGImageGetWidth(image);
            p.imgH=(uint32_t)CGImageGetHeight(image);
            p.baseSize=NSMakeSize(p.imgW/p.imgScale,p.imgH/p.imgScale);
            [p applyZoom:p.zoomFactor];
        }
        [p orderFrontRegardless];
    }];
    [self hideBar];
    [pin orderOut:nil];
    captureSession.observer=[NSNotificationCenter.defaultCenter addObserverForName:NSApplicationDidChangeScreenParametersNotification object:nil queue:NSOperationQueue.mainQueue usingBlock:^(__unused NSNotification *note) {
        BloodSnapPinView *owner=weakSelf;
        if (owner && owner->_editor && owner->_editor==captureSession.active) bloodsnap_close_overlay_on_main();
    }];
    [panel makeKeyAndOrderFront:nil];
    [panel makeFirstResponder:view];
}

- (NSDragOperation)draggingSession:(__unused NSDraggingSession *)session sourceOperationMaskForDraggingContext:(__unused NSDraggingContext)context {
    return NSDragOperationCopy;
}
- (void)dragPNG:(NSEvent *)event {
    if (!_image) return;
    BloodSnapPinExport *export=[BloodSnapPinExport new];
    export.image=(__bridge id)_image;
    export.scale=self.pinPanel.imgScale;
    BloodSnapPinPromise *promise=[[BloodSnapPinPromise alloc] initWithFileType:UTTypePNG.identifier delegate:export];
    promise.sourceImage=export.image;
    promise.sourceScale=export.scale;
    promise.userInfo=export;
    NSDraggingItem *item=[[NSDraggingItem alloc] initWithPasteboardWriter:promise];
    CGFloat factor=MIN(1,320/MAX(NSWidth(self.bounds),NSHeight(self.bounds)));
    NSPoint point=[self convertPoint:event.locationInWindow fromView:nil];
    NSRect rect=NSMakeRect(point.x*(1-factor),point.y*(1-factor),NSWidth(self.bounds)*factor,NSHeight(self.bounds)*factor);
    [item setDraggingFrame:rect contents:[[NSImage alloc] initWithCGImage:_image size:rect.size]];
    [self beginDraggingSessionWithItems:@[item] event:event source:self];
}
