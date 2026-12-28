// Included in BloodSnapOverlayView. Both save and preview render from the same annotated crop.
- (void)positionPills {
    const CGFloat gap=12;
    NSSize size=_pills.frame.size;
    NSRect safe=NSInsetRect(self.bounds,6,6);
    CGFloat x=NSMaxX(_selectionRect)+gap, y=NSMinY(_selectionRect);
    if (x+size.width>NSMaxX(safe)) {
        x=NSMinX(_selectionRect)-gap-size.width;
        if (x<NSMinX(safe)) {
            x=NSMaxX(_selectionRect)-gap-size.width;
            y+=gap;
        }
    }
    x=round(MAX(NSMinX(safe),MIN(x,NSMaxX(safe)-size.width)));
    y=round(MAX(NSMinY(safe),MIN(y,NSMaxY(safe)-size.height)));
    NSRect r=NSMakeRect(x,y,size.width,size.height);
    NSRect bars=_toolbarView.frame;
    if (!_subbar.hidden) bars=NSUnionRect(bars,_subbar.frame);
    bars=NSInsetRect(bars,-8,-8);
    if (NSIntersectsRect(bars,r)) {
        CGFloat above=NSMinY(bars)-size.height, below=NSMaxY(bars);
        BOOL fitsAbove=above>=NSMinY(safe), fitsBelow=below+size.height<=NSMaxY(safe);
        if (fitsAbove || fitsBelow) {
            r.origin.y=fitsAbove && (!fitsBelow || fabs(above-y)<fabs(below-y)) ? above : below;
        }
    }
    _pills.frame=r;
    _effects.pillFrame=r;

    // The toolbar flips above a selection near the bottom edge. Keep the
    // coordinates readable there and beside the left-hand button column.
    if (_dimHudView.hidden || _toolbarView.hidden) return;
    NSRect badge=_dimHudView.frame;
    if (NSIntersectsRect(badge,bars)) {
        CGFloat above=NSMinY(bars)-NSHeight(badge);
        CGFloat below=NSMaxY(bars);
        CGFloat inside=NSMinY(_selectionRect)+8;
        if (inside>=below && inside+NSHeight(badge)<=NSMaxY(safe)) badge.origin.y=inside;
        else badge.origin.y=above>=NSMinY(safe) ? above : below;
    }
    if (NSIntersectsRect(badge,NSInsetRect(r,-4,-4))) {
        CGFloat left=NSMinX(r)-NSWidth(badge)-8;
        badge.origin.x=left>=NSMinX(safe) ? left : NSMaxX(r)+8;
    }
    [_dimHudView setFrameOrigin:badge.origin];
}

- (void)captureWindowAt:(NSPoint)point pin:(BOOL)pin {
    if (_windowPending || _redactionRunning || !_backdropImage) return;
    for (NSValue *item in _snapRects) {
        if (!NSPointInRect(point,item.rectValue)) continue;
        NSRect frame=NSOffsetRect(item.rectValue,_quartzOrigin.x,_quartzOrigin.y);
        pid_t pid=captureSession.owners[[NSValue valueWithRect:frame]].intValue;
        if (!pid) break;
        _windowPending=YES;
        __weak BloodSnapOverlayView *weakSelf=self;
        bloodsnap_window_image(pid,frame,_scale,^(CGImageRef image) {
            BloodSnapOverlayView *view=weakSelf;
            if (!view || !view->_backdropImage) return;
            view->_windowPending=NO;
            if (captureSession.active!=view) return;
            if (!image) {
                [view showRedactionStatus:bloodsnap_ui(@"无法截取独立窗口",@"無法擷取獨立視窗",@"Could not capture window")];
                return;
            }
            view->_isolatedImage=(__bridge id)image;
            view->_hasSelection=YES;
            view->_selectionRect=NSIntersectionRect(view.bounds,item.rectValue);
            [view finishWithEventKind:pin?BLOODSNAP_EVENT_OVERLAY_PIN:BLOODSNAP_EVENT_OVERLAY_COPY];
            view->_isolatedImage=nil;
        });
        return;
    }
    [self showRedactionStatus:bloodsnap_ui(@"此处没有独立窗口",@"此處沒有獨立視窗",@"No window here")];
}

- (void)usePill:(NSInteger)slot delta:(CGFloat)delta modifiers:(NSEventModifierFlags)mods {
    if (!_hasSelection) return;
    [self finishText:YES];
    if (slot==2 && _pinCompletion) return;
    if (slot==2) {
        [_effects dismiss];
        NSPoint center=NSMakePoint(NSMidX(_selectionRect),NSMidY(_selectionRect));
        if (mods & NSEventModifierFlagOption) { [self captureWindowAt:center pin:NO]; return; }
        for (NSValue *v in _snapRects) {
            if (!NSPointInRect(center,v.rectValue)) continue;
            _selectionRect=NSIntersectionRect(self.bounds,v.rectValue);
            [self syncVeilLayers];
            [self syncSelectionChrome];
            [self syncAnnotationsViewFrame];
            [self syncEffectPreviewLayers];
            return;
        }
        NSBeep();
        return;
    }
    if (slot==3) { [self bloodsnapShowBackdrop]; return; }
    if (!delta) {
        if (slot==0) [self bloodsnapShowCorner]; else [self bloodsnapShowEffects];
        return;
    }
    if (slot==0) {
        if (!_effects.panel || _effects.panel.kind!=BloodSnapEffectCorner) [self bloodsnapShowCorner];
        _effects.radiusRatio=MAX(0,MIN(1,_effects.radiusRatio+delta));
        _effects.panel.input.stringValue=@(lround(_effects.radiusRatio*100)).stringValue;
    } else {
        if (!_effects.mark) _effects.mark=_effects.preferredMark;
        if (mods & NSEventModifierFlagOption) _effects.opacity=MAX(.15,MIN(1,_effects.opacity+delta));
        else _effects.sizeLevel=MAX(1,MIN(100,_effects.sizeLevel+(lround(delta*60) ?: (delta>0?1:-1))));
        if (!_effects.panel || _effects.panel.kind!=BloodSnapEffectWatermark) [self bloodsnapShowEffects];
    }
    _effects.panel.needsDisplay=YES;
    [self refreshEffectsPreview];
}

- (void)bloodsnapShowEffects { [_effects toggle:BloodSnapEffectWatermark inView:self selection:_selectionRect]; }
- (void)bloodsnapShowCorner { [_effects toggle:BloodSnapEffectCorner inView:self selection:_selectionRect]; }
- (void)bloodsnapShowBackdrop { [_effects toggle:BloodSnapEffectBackdrop inView:self selection:_selectionRect]; }

- (CGImageRef)newFinishedImage {
    CGImageRef crop = _isolatedImage ? CGImageRetain((__bridge CGImageRef)_isolatedImage) : [self copyCroppedAnnotatedCGImage:NULL height:NULL];
    if (!crop || !_effects.active) return crop;
    CGImageRef output = [_effects newImage:crop scale:_scale];
    CGImageRelease(crop);
    return output;
}

- (void)refreshEffectsPreview {
    [_pills setActiveSlot:_effects.panel ? bloodsnap_effect_slot(_effects.panel.kind) : 0];
    CGImageRef image = _effects.active && _hasSelection && _backdropImage && _effects.panel ? [self newFinishedImage] : NULL;
    if (!image) {
        [_effectsPreview removeFromSuperlayer];
        _effectsPreview = nil;
        [self frameEffectsCanvas:NSZeroRect];
        return;
    }
    if (!_effectsPreview) {
        _effectsPreview = [CALayer layer];
        _effectsPreview.zPosition = 22;
        _effectsPreview.contentsScale = _scale;
        [self.layer addSublayer:_effectsPreview];
    }
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    CGFloat w = CGImageGetWidth(image), h = CGImageGetHeight(image);
    CGFloat fit = MIN(NSWidth(_selectionRect)/w,NSHeight(_selectionRect)/h);
    NSRect canvas = NSMakeRect(NSMidX(_selectionRect)-w*fit/2,NSMidY(_selectionRect)-h*fit/2,w*fit,h*fit);
    _effectsPreview.frame = canvas;
    _effectsPreview.contents = (__bridge id)image;
    [self frameEffectsCanvas:canvas];
    [CATransaction commit];
    CGImageRelease(image);
}

// The finished image rarely has the selection's proportions. Outline the image
// and dim everything around it, including the rounded-off corners.
- (void)frameEffectsCanvas:(NSRect)canvas {
    if (NSEqualRects(_effectsCanvas,canvas)) return;
    _effectsCanvas = canvas;
    _annotationsView.alphaValue = NSIsEmptyRect(canvas) ? 1 : 0; // Already part of the finished image.
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    [self syncVeilLayers];
    [self syncSelectionOutline];
    [CATransaction commit];
}

- (void)showRedactionStatus:(NSString *)message {
    NSData *text = [message dataUsingEncoding:NSUTF8StringEncoding];
    bloodsnap_mac_show_toast(BLOODSNAP_TOAST_TITLE(""), text.bytes, text.length, 1600);
}

- (void)bloodsnapAutoRedact {
    if (!_hasSelection || _redactionRunning) return;
    [_effects dismiss];
    [self refreshEffectsPreview];
    CGImageRef crop = [self copyCroppedAnnotatedCGImage:NULL height:NULL];
    if (!crop) return;
    _redactionRunning = YES;
    NSRect selection = _selectionRect;
    BloodSnapOverlayAnnotation *selected = _annotationsView.selected;
    BloodSnapOverlayTool tool = selected ? selected.tool : _activeTool;
    if (tool != BloodSnapOverlayToolBlur) tool = BloodSnapOverlayToolMosaic;
    BloodSnapOverlayAnnotation *style = [_styles[tool] copy];
    if (selected.tool == tool) style.strokeWidth = selected.strokeWidth;
    [self showRedactionStatus:bloodsnap_ui(@"正在识别敏感信息…",@"正在辨識敏感資訊…",@"Checking for sensitive text…")];
    __weak BloodSnapOverlayView *weakView = self;
    bloodsnap_detect_sensitive(crop, _scale, ^(NSArray<NSValue *> *boxes) {
        BloodSnapOverlayView *view = weakView;
        if (!view || !view->_backdropImage) return;
        view->_redactionRunning = NO;
        if (!view->_hasSelection || !NSEqualRects(selection,view->_selectionRect)) return;
        if (!boxes.count) {
            [view showRedactionStatus:boxes ? bloodsnap_ui(@"未发现敏感文字，分享前请检查",@"未發現敏感文字，分享前請檢查",@"No sensitive text found. Check before sharing.") : bloodsnap_ui(@"识别失败",@"辨識失敗",@"Recognition failed")];
            return;
        }
        [view checkpointAnnotations];
        for (NSValue *box in boxes) {
            NSRect n = box.rectValue;
            BloodSnapOverlayAnnotation *ann = [style copy];
            ann.startPt = NSMakePoint(NSMinX(selection)+NSMinX(n)*NSWidth(selection), NSMinY(selection)+NSMinY(n)*NSHeight(selection));
            ann.endPt = NSMakePoint(NSMinX(selection)+NSMaxX(n)*NSWidth(selection), NSMinY(selection)+NSMaxY(n)*NSHeight(selection));
            [view->_annotations addObject:ann];
        }
        [view refreshAnnotations];
        [view showRedactionStatus:[NSString stringWithFormat:bloodsnap_ui(@"已遮盖 %lu 处，分享前请检查",@"已遮蓋 %lu 處，分享前請檢查",@"Redacted %lu areas. Check before sharing."),(unsigned long)boxes.count]];
    });
    CGImageRelease(crop);
}
