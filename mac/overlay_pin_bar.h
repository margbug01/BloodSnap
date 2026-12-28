#pragma once

// Finder consumes the file promise. Image destinations can request PNG directly.
@interface BloodSnapPinPromise : NSFilePromiseProvider
@property(nonatomic,strong) id sourceImage;
@property double sourceScale;
@end
@implementation BloodSnapPinPromise
- (NSArray<NSPasteboardType> *)writableTypesForPasteboard:(NSPasteboard *)board {
    return [[super writableTypesForPasteboard:board] arrayByAddingObject:NSPasteboardTypePNG];
}
- (NSPasteboardWritingOptions)writingOptionsForType:(NSPasteboardType)type pasteboard:(NSPasteboard *)board {
    if ([type isEqual:NSPasteboardTypePNG]) return NSPasteboardWritingPromised;
    return [super writingOptionsForType:type pasteboard:board];
}
- (id)pasteboardPropertyListForType:(NSPasteboardType)type {
    if ([type isEqual:NSPasteboardTypePNG]) return bloodsnap_overlay_encode_png_data((__bridge CGImageRef)_sourceImage,_sourceScale);
    return [super pasteboardPropertyListForType:type];
}
@end

@interface BloodSnapPinBar : NSView
@property(nonatomic,weak) BloodSnapPinView *pin;
@end

@implementation BloodSnapPinBar {
    NSInteger _hover;
}
- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstMouse:(__unused NSEvent *)event { return YES; }
- (NSRect)slot:(NSInteger)i { return i?NSMakeRect(12+24*(i==7?6:i==6?7:i),2,24,22):NSMakeRect(4,2,26,22); }
- (instancetype)init {
    if ((self=[super initWithFrame:NSMakeRect(0,0,208,26)])) {
        _hover=-1;
        NSArray *tips=@[bloodsnap_ui(@"移动贴图 · ⌘ 拖出图片",@"移動貼圖 · ⌘ 拖出圖片",@"Move pin · ⌘-drag image to export"),bloodsnap_ui(@"再次标注 (E)",@"再次標註 (E)",@"Annotate (E)"),
            bloodsnap_ui(@"提取文字 (T)",@"擷取文字 (T)",@"Recognize text (T)"),bloodsnap_ui(@"翻译 (Y)",@"翻譯 (Y)",@"Translate (Y)"),
            bloodsnap_ui(@"复制图像 (⌘C)",@"複製影像 (⌘C)",@"Copy image (⌘C)"),bloodsnap_ui(@"保存 (⌘S) · ⇧ 点击另存为",@"儲存 (⌘S) · ⇧ 點擊另存為",@"Save (⌘S) · ⇧ click to save as"),
            bloodsnap_ui(@"关闭 (Esc)",@"關閉 (Esc)",@"Close (Esc)"),bloodsnap_ui(@"鼠标穿透 (P) · ⇧ 点击恢复全部贴图",@"滑鼠穿透 (P) · ⇧ 點擊恢復所有貼圖",@"Click through (P) · ⇧ click to restore all pins")];
        for (NSInteger i=0;i<8;i++) [self addToolTipRect:[self slot:i] owner:tips[i] userData:NULL];
        [self addTrackingArea:[[NSTrackingArea alloc] initWithRect:self.bounds options:NSTrackingActiveAlways|NSTrackingMouseMoved|NSTrackingMouseEnteredAndExited owner:self userInfo:nil]];
    }
    return self;
}
- (NSInteger)index:(NSEvent *)event {
    NSPoint p=[self convertPoint:event.locationInWindow fromView:nil];
    for (NSInteger i=0;i<8;i++) if (NSPointInRect(p,[self slot:i])) return i;
    return -1;
}
- (void)mouseMoved:(NSEvent *)event {
    NSInteger hit=[self index:event];
    if (_hover!=hit) { _hover=hit; self.needsDisplay=YES; }
}
- (void)mouseExited:(__unused NSEvent *)event {
    _hover=-1;
    self.needsDisplay=YES;
    [_pin deferHideBar];
}
- (void)mouseDown:(NSEvent *)event {
    NSInteger hit=[self index:event];
    if (hit>0) [_pin performBarAction:hit modifiers:event.modifierFlags];
    else [_pin.window performWindowDragWithEvent:event];
}
- (void)drawRect:(__unused NSRect)dirty {
    CGContextRef c=NSGraphicsContext.currentContext.CGContext;
    BOOL dark=[[self.effectiveAppearance bestMatchFromAppearancesWithNames:@[NSAppearanceNameAqua,NSAppearanceNameDarkAqua]] isEqual:NSAppearanceNameDarkAqua];
    bloodsnap_fx_bar_radius(c,self.bounds,dark,8);
    CGContextSetFillColorWithColor(c,[bloodsnap_fx_color(dark?0xffffff:0x141f33) colorWithAlphaComponent:(dark?26:28)/255.].CGColor);
    CGContextFillRect(c,CGRectMake(32.5,5,1,16));
    NSArray *symbols=@[@"arrow.up.and.down.and.arrow.left.and.right",@"pencil.tip",@"text.viewfinder",@"character.bubble",@"doc.on.doc",@"square.and.arrow.down",@"xmark",@"cursorarrow.rays"];
    for (NSInteger i=0;i<8;i++) {
        NSRect r=[self slot:i];
        if (_hover==i) bloodsnap_fx_round(c,r,5.5,[bloodsnap_fx_color(dark?0xffffff:0x0f1c38) colorWithAlphaComponent:(dark?23:17)/255.],0);
        unsigned tint=i==0?(dark?0x4a96ff:0x0c6ef3):i==6?(dark?0xf65d61:0xdc2626):(dark?0xf2f5fa:0x141923);
        bloodsnap_draw_ink(c,symbols[i],11.5,NSFontWeightMedium,NSMakePoint(NSMidX(r),NSMidY(r)),[bloodsnap_fx_color(tint) colorWithAlphaComponent:.94]);
    }
}
@end
