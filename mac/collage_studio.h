// Blood computes the placement. ImageIO decodes one cell at a time at the
// requested output resolution so preview never needs all full-size bitmaps.
@interface BloodSnapCollageWindowController : NSObject <NSWindowDelegate>
@property(nonatomic,strong) NSWindow *window;
@property(nonatomic,strong) NSImageView *previewView;
@property(nonatomic,strong) NSSegmentedControl *layoutSeg, *alignment;
@property(nonatomic,strong) NSPopUpButton *background, *columns;
@property(nonatomic,strong) NSSlider *gap;
@property(nonatomic,strong) NSTextField *gapLabel;
- (BOOL)importURLs:(NSArray<NSURL *> *)urls;
- (void)moveFrom:(NSInteger)from to:(NSInteger)to;
@property(nonatomic,strong) NSTextField *status;
@property(nonatomic,strong) NSButton *save, *left, *right, *remove;
@property(nonatomic,strong) NSScrollView *strip;
@property(nonatomic,strong) NSMutableArray<BloodSnapCapture *> *items;
@property(nonatomic,strong) NSArray<NSValue *> *cells;
@property NSSize canvas, output;
@property NSInteger selected;
@property int64_t revision;
@end
static BloodSnapCollageWindowController *g_collage_ctrl;
static const NSUInteger collage_limit = 16;
static int64_t collage_revision;

@interface BloodSnapCollagePreview : NSImageView
@end
@implementation BloodSnapCollagePreview
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
    if (![sender.draggingPasteboard canReadObjectForClasses:@[NSURL.class] options:@{NSPasteboardURLReadingFileURLsOnlyKey:@YES}]) return NSDragOperationNone;
    self.layer.borderColor = NSColor.systemBlueColor.CGColor;
    self.layer.borderWidth = 2;
    return NSDragOperationCopy;
}
- (void)draggingExited:(__unused id<NSDraggingInfo>)sender { self.layer.borderWidth = 0; }
- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
    self.layer.borderWidth = 0;
    NSArray *urls = [sender.draggingPasteboard readObjectsForClasses:@[NSURL.class] options:@{NSPasteboardURLReadingFileURLsOnlyKey:@YES}];
    return urls.count && [(BloodSnapCollageWindowController *)self.window.delegate importURLs:urls];
}
@end

@interface BloodSnapCollageCard : NSButton
@end
@implementation BloodSnapCollageCard
- (void)mouseDown:(NSEvent *)event {
    [self sendAction:self.action to:self.target];
    NSView *strip = self.superview;
    NSRect origin = self.frame;
    (void)event;
    NSInteger destination = self.tag;
    while (self.window) {
        NSEvent *next = [self.window nextEventMatchingMask:NSEventMaskLeftMouseDragged | NSEventMaskLeftMouseUp];
        if (!next || next.type == NSEventTypeLeftMouseUp) break;
        [strip autoscroll:next];
        NSPoint point = [strip convertPoint:next.locationInWindow fromView:nil];
        destination = MIN((NSInteger)strip.subviews.count-1,MAX(0,(NSInteger)floor(point.x/112)));
        self.alphaValue = .8;
        self.layer.zPosition = 1;
        [self setFrameOrigin:NSMakePoint(point.x - NSWidth(origin)/2,2)];
        for (NSButton *other in strip.subviews) {
            if (other == self) continue;
            NSInteger i = other.tag;
            if (i > self.tag && i <= destination) i--;
            else if (i < self.tag && i >= destination) i++;
            [other setFrameOrigin:NSMakePoint(i*112+2,2)];
        }
    }
    self.alphaValue = 1;
    self.layer.zPosition = 0;
    self.frame = origin;
    [(BloodSnapCollageWindowController *)self.target moveFrom:self.tag to:destination];
}
@end

@implementation BloodSnapCollageWindowController
- (void)windowWillClose:(NSNotification *)notification {
    (void)notification;
    _window.delegate = nil;
    bloodsnap_mac_event_push(BLOODSNAP_EVENT_COLLAGE_CLOSED,0,0,0,0,0,0);
    if (g_collage_ctrl == self) g_collage_ctrl = nil;
}
- (CGImageRef)render:(BOOL)preview CF_RETURNS_RETAINED {
    if (!_cells.count || _cells.count != _items.count) return NULL;
    CGFloat factor = preview ? MIN(1, 1440/MAX(_output.width,_output.height)) : 1;
    size_t w = MAX(1,round(_output.width*factor)), h = MAX(1,round(_output.height*factor));
    CGColorSpaceRef rgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = CGBitmapContextCreate(NULL,w,h,8,0,rgb,(CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(rgb);
    if (!ctx) return NULL;
    switch (_background.indexOfSelectedItem) {
        case 1: CGContextSetRGBFillColor(ctx,1,1,1,1); break;
        case 2: CGContextSetRGBFillColor(ctx,.09,.10,.13,1); break;
        case 3: CGContextSetRGBFillColor(ctx,0,0,0,0); break;
        default: CGContextSetRGBFillColor(ctx,0.95,0.95,0.96,1);
    }
    CGContextFillRect(ctx,CGRectMake(0,0,w,h));
    CGContextScaleCTM(ctx,w/_canvas.width,h/_canvas.height);
    CGContextSetInterpolationQuality(ctx,kCGInterpolationHigh);
    for (NSUInteger i=0; i<_items.count; i++) @autoreleasepool {
        BloodSnapCapture *item = _items[i];
        NSRect cell = _cells[i].rectValue;
        cell.origin.y = _canvas.height-NSMaxY(cell);
        CGFloat scale = MIN(cell.size.width/item.pixels.width,cell.size.height/item.pixels.height);
        CGFloat dw = item.pixels.width*scale, dh = item.pixels.height*scale;
        CGFloat anchor = .5 * _alignment.selectedSegment;
        NSRect rect = NSMakeRect(NSMinX(cell)+(NSWidth(cell)-dw)*anchor,NSMaxY(cell)-dh-(NSHeight(cell)-dh)*anchor,dw,dh);
        CGFloat edge = MAX(dw*w/_canvas.width,dh*h/_canvas.height);
        CGImageRef image = [item imageAtSize:MAX(1,MIN(edge,MAX(item.pixels.width,item.pixels.height)))];
        if (!image) { CGContextRelease(ctx); return NULL; }
        CGContextSaveGState(ctx);
        CGFloat r = _gap.integerValue ? MIN(14,MIN(dw,dh)/2) : 0;
        CGPathRef clip = CGPathCreateWithRoundedRect(rect,r,r,NULL);
        CGContextAddPath(ctx,clip);
        CGPathRelease(clip);
        CGContextClip(ctx);
        CGContextDrawImage(ctx,rect,image);
        CGImageRelease(image);
        CGContextRestoreGState(ctx);
    }
    CGImageRef result = CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    return result;
}
- (void)selectIndex:(NSInteger)index {
    _selected = index;
    _left.enabled = index > 0;
    _right.enabled = index >= 0 && index+1 < (NSInteger)_items.count;
    _remove.enabled = index >= 0;
    for (NSButton *button in [_strip.documentView subviews]) {
        button.layer.borderWidth = button.tag == index ? 3 : 0;
        if (button.tag == index) [button scrollRectToVisible:button.bounds];
    }
}
- (void)choose:(NSButton *)sender { [self selectIndex:sender.tag]; }
- (void)requestLayout:(id)sender {
    (void)sender;
    _columns.enabled = _layoutSeg.selectedSegment >= 2;
    _gapLabel.accessibilityLabel=_gap.accessibilityLabel;
    _alignment.enabled = _layoutSeg.selectedSegment == 2;
    _gapLabel.stringValue = [NSString stringWithFormat:bloodsnap_ui(@"间距 %ld px",@"間距 %ld px",@"Gap %ld px"),(long)_gap.integerValue];
    _revision = ++collage_revision;
    _cells = nil;
    _save.enabled = NO;
    _previewView.image = nil;
    _status.stringValue = _items.count ? @"…" : _previewView.toolTip;
    NSView *strip = [[NSView alloc] initWithFrame:NSMakeRect(0,0,MAX(1u,_items.count*112),84)];
    uint16_t sizes[2*collage_limit];
    for (NSUInteger i=0; i<_items.count; i++) {
        BloodSnapCapture *item = _items[i];
        NSButton *card = [[BloodSnapCollageCard alloc] initWithFrame:NSMakeRect(i*112+2,2,106,80)];
        card.target = self;
        card.action = @selector(choose:);
        card.title = @"";
        card.bordered = NO;
        card.accessibilityLabel = card.toolTip = item.title;
        card.bezelStyle = NSBezelStyleRegularSquare;
        card.image = item.thumbnail;
        card.imageScaling = NSImageScaleProportionallyDown;
        card.imagePosition = NSImageOnly;
        card.wantsLayer = YES;
        card.layer.cornerRadius = 8;
        card.layer.borderColor = NSColor.systemBlueColor.CGColor;
        card.layer.backgroundColor = [NSColor.systemGrayColor colorWithAlphaComponent:.1].CGColor;
        card.tag = i;
        [strip addSubview:card];
        // Bound aspect ratios sent to the integer layout engine without changing proportions.
        double ratio = MIN(1,8192/MAX(item.pixels.width,item.pixels.height));
        sizes[2*i] = MAX(1,round(item.pixels.width*ratio));
        sizes[2*i+1] = MAX(1,round(item.pixels.height*ratio));
    }
    _strip.documentView = strip;
    [self selectIndex:MIN(_selected,(NSInteger)_items.count-1)];
    if (_items.count && bloodsnap_mac_event_push_bytes(BLOODSNAP_EVENT_COLLAGE_LAYOUT,_layoutSeg.selectedSegment,_revision,_gap.integerValue,_columns.indexOfSelectedItem+2,
            (const uint8_t *)sizes,4*_items.count) != BLOODSNAP_MAC_OK) {
        _status.stringValue = bloodsnap_ui(@"无法预览",@"無法預覽",@"Preview unavailable");
    }
}
- (void)moveItem:(NSButton *)sender {
    NSInteger next = _selected + (sender == _left ? -1 : 1);
    [self moveFrom:_selected to:next];
}
- (void)moveFrom:(NSInteger)from to:(NSInteger)to {
    if (from == to || (NSUInteger)from >= _items.count || (NSUInteger)to >= _items.count) return;
    BloodSnapCapture *item = _items[from];
    [_items removeObjectAtIndex:from];
    [_items insertObject:item atIndex:to];
    _selected = to;
    [self requestLayout:nil];
}
- (void)removeItem:(id)sender {
    if (_selected < 0) return;
    [_items removeObjectAtIndex:_selected];
    [self requestLayout:sender];
}
- (BOOL)append:(NSArray<BloodSnapCapture *> *)items {
    if (!items.count) return YES;
    if (_items.count + items.count > collage_limit) {
        _status.stringValue = bloodsnap_ui(@"最多 16 张图片",@"最多 16 張圖片",@"Up to 16 images");
        return NO;
    }
    _selected = _items.count;
    [_items addObjectsFromArray:items];
    [self requestLayout:nil];
    return YES;
}
- (BOOL)importURLs:(NSArray<NSURL *> *)urls {
    if (urls.count + _items.count > collage_limit) {
        _status.stringValue = bloodsnap_ui(@"最多 16 张图片",@"最多 16 張圖片",@"Up to 16 images");
        return NO;
    }
    NSMutableArray *items = [NSMutableArray array];
    for (NSURL *url in urls) @autoreleasepool {
        NSNumber *length = nil;
        [url getResourceValue:&length forKey:NSURLFileSizeKey error:nil];
        NSData *data = url.isFileURL && length && length.unsignedLongLongValue <= 128*1024*1024 ? [NSData dataWithContentsOfURL:url options:NSDataReadingMappedIfSafe error:nil] : nil;
        BloodSnapCapture *item = [BloodSnapCapture capture:data];
        if (!item) {
            _status.stringValue = [bloodsnap_ui(@"无法读取或图片过大 · ",@"無法讀取或圖片過大 · ",@"Unreadable or oversized image · ") stringByAppendingString:url.lastPathComponent];
            return NO;
        }
        item.title = url.lastPathComponent;
        [items addObject:item];
    }
    return [self append:items];
}
- (void)onImport:(id)sender {
    (void)sender;
    NSOpenPanel *panel = NSOpenPanel.openPanel;
    panel.allowedContentTypes = @[UTTypeImage];
    panel.allowsMultipleSelection = YES;
    if ([panel runModal] == NSModalResponseOK) [self importURLs:panel.URLs];
}
- (BOOL)exportPNG:(NSURL *)url {
    CGImageRef image = [self render:NO];
    if (!image) return NO;
    NSMutableData *data = [NSMutableData data];
    CGImageDestinationRef dest = CGImageDestinationCreateWithData((__bridge CFMutableDataRef)data,(__bridge CFStringRef)UTTypePNG.identifier,1,NULL);
    if (dest) CGImageDestinationAddImage(dest,image,NULL);
    CGImageRelease(image);
    BOOL ok = dest && CGImageDestinationFinalize(dest);
    if (dest) CFRelease(dest);
    return ok && [data writeToURL:url options:NSDataWritingAtomic error:nil];
}
- (void)onExport:(id)sender {
    (void)sender;
    NSSavePanel *panel = NSSavePanel.savePanel;
    panel.allowedContentTypes = @[UTTypePNG];
    panel.nameFieldStringValue = @"BloodSnap-Collage.png";
    if ([panel runModal] != NSModalResponseOK) return;
    @autoreleasepool {
        _status.stringValue = [self exportPNG:panel.URL] ? bloodsnap_ui(@"已导出",@"已匯出",@"Exported") : bloodsnap_ui(@"导出失败",@"匯出失敗",@"Export failed");
    }
    bloodsnap_mac_reclaim_memory();
}
@end

void bloodsnap_mac_collage_layout(int64_t revision, uint32_t w, uint32_t h, const int32_t *cells, uint64_t count) {
    @autoreleasepool {
        BloodSnapCollageWindowController *c = g_collage_ctrl;
        if (!c || revision != c.revision || !w || !h || !cells || count != 4*c.items.count) return;
        NSMutableArray *rects = [NSMutableArray array];
        for (NSUInteger i=0; i<count; i+=4) {
            [rects addObject:[NSValue valueWithRect:NSMakeRect(cells[i],cells[i+1],cells[i+2],cells[i+3])]];
        }
        c.cells = rects;
        c.canvas = NSMakeSize(w,h);
        CGFloat scale = MIN(1,MIN(16384.0/MAX(w,h),sqrt(32000000.0/w/h)));
        c.output = NSMakeSize(MAX(1,floor(w*scale)), MAX(1,floor(h*scale)));
        CGImageRef image = [c render:YES];
        if (!image) {
            c.status.stringValue = bloodsnap_ui(@"无法预览",@"無法預覽",@"Preview unavailable");
            return;
        }
        c.previewView.image = [[NSImage alloc] initWithCGImage:image size:NSZeroSize];
        CGImageRelease(image);
        c.save.enabled = YES;
        c.status.stringValue = [NSString stringWithFormat:@"%.0f × %.0f px",c.output.width,c.output.height];
    }
}

static BloodSnapCollageWindowController *win_build_collage_controller(void) {
    BloodSnapCollageWindowController *c = [BloodSnapCollageWindowController new];
    c.items = [NSMutableArray array];
    c.window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0,0,770,564) styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskResizable backing:NSBackingStoreBuffered defer:NO];
    c.window.contentMinSize = NSMakeSize(700,420);
    c.window.releasedWhenClosed = NO;
    c.window.sharingType = NSWindowSharingNone;
    c.window.title = bloodsnap_ui(@"拼图工作室",@"拼圖工作室",@"Collage Studio");
    c.window.delegate = c;
    NSView *v = c.window.contentView;
    NSArray *labels = @[bloodsnap_ui(@"横向",@"橫向",@"Horizontal"),bloodsnap_ui(@"纵向",@"縱向",@"Vertical"),bloodsnap_ui(@"网格",@"網格",@"Grid"),bloodsnap_ui(@"瀑布流",@"瀑布流",@"Masonry")];
    c.layoutSeg = [NSSegmentedControl segmentedControlWithLabels:labels trackingMode:NSSegmentSwitchTrackingSelectOne target:c action:@selector(requestLayout:)];
    c.layoutSeg.selectedSegment = 0;
    c.layoutSeg.frame = NSMakeRect(16,520,380,28);
    c.layoutSeg.autoresizingMask = NSViewMinYMargin;
    [v addSubview:c.layoutSeg];
    NSButton *importButton = capture_button(bloodsnap_ui(@"导入图片…",@"匯入圖片…",@"Import…"),c,@selector(onImport:),NSMakeRect(488,520,128,28));
    importButton.autoresizingMask = NSViewMinXMargin | NSViewMinYMargin;
    [v addSubview:importButton];
    c.save = capture_button(bloodsnap_ui(@"导出 PNG…",@"匯出 PNG…",@"Export PNG…"),c,@selector(onExport:),NSMakeRect(622,520,132,28));
    c.save.autoresizingMask = NSViewMinXMargin | NSViewMinYMargin;
    [v addSubview:c.save];
    c.save.bezelColor = NSColor.systemBlueColor;
    c.save.image = [NSImage imageWithSystemSymbolName:@"square.and.arrow.up" accessibilityDescription:nil];
    importButton.image = [NSImage imageWithSystemSymbolName:@"photo.badge.plus" accessibilityDescription:nil];
    importButton.imagePosition = c.save.imagePosition = NSImageLeading;
    c.gapLabel = [NSTextField labelWithString:@""];
    c.gapLabel.frame = NSMakeRect(20,487,90,20);
    c.gapLabel.textColor = NSColor.secondaryLabelColor;
    c.gap = [NSSlider sliderWithValue:24 minValue:0 maxValue:120 target:c action:@selector(requestLayout:)];
    c.gap.frame = NSMakeRect(108,486,130,22);
    c.gap.continuous = NO;
    c.gap.accessibilityLabel = bloodsnap_ui(@"间距",@"間距",@"Spacing");
    c.background = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(254,484,134,26)];
    [c.background addItemsWithTitles:@[bloodsnap_ui(@"浅灰背景",@"淺灰背景",@"Light gray"),bloodsnap_ui(@"纯白背景",@"純白背景",@"White"),bloodsnap_ui(@"深色背景",@"深色背景",@"Charcoal"),bloodsnap_ui(@"透明背景",@"透明背景",@"Transparent")]];
    c.background.accessibilityLabel = bloodsnap_ui(@"背景",@"背景",@"Background");
    c.columns = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(400,484,110,26)];
    for (int i=2;i<=4;i++) [c.columns addItemWithTitle:[NSString stringWithFormat:bloodsnap_ui(@"%d 列",@"%d 欄",@"%d columns"),i]];
    c.columns.accessibilityLabel=bloodsnap_ui(@"网格列数",@"網格欄數",@"Grid columns");
    c.columns.target = c.background.target = c;
    c.columns.action = c.background.action = @selector(requestLayout:);
    c.alignment = [NSSegmentedControl segmentedControlWithLabels:@[bloodsnap_ui(@"起始",@"起始",@"Start"),bloodsnap_ui(@"居中",@"置中",@"Center"),bloodsnap_ui(@"末尾",@"末尾",@"End")] trackingMode:NSSegmentSwitchTrackingSelectOne target:c action:@selector(requestLayout:)];
    c.alignment.frame = NSMakeRect(520,484,164,26);
    c.alignment.selectedSegment = 1;
    c.alignment.accessibilityLabel = bloodsnap_ui(@"网格内对齐",@"網格內對齊",@"Alignment in grid cells");
    c.alignment.toolTip = bloodsnap_ui(@"网格内对齐",@"網格內對齊",@"Alignment in grid cells");
    for (NSControl *control in @[c.gapLabel,c.gap,c.background,c.columns,c.alignment]) {
        control.autoresizingMask = NSViewMinYMargin;
        [v addSubview:control];
    }
    c.previewView = [[BloodSnapCollagePreview alloc] initWithFrame:NSMakeRect(16,158,738,314)];
    [c.previewView registerForDraggedTypes:@[NSPasteboardTypeFileURL]];
    c.previewView.wantsLayer = YES;
    c.previewView.layer.cornerRadius = 10;
    c.previewView.layer.backgroundColor = [NSColor.systemGrayColor colorWithAlphaComponent:.09].CGColor;
    c.previewView.toolTip = bloodsnap_ui(@"拖入图片，在下方拖动缩略图排序",@"拖入圖片，在下方拖曳縮圖排序",@"Drop images here. Drag thumbnails below to reorder.");
    c.previewView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    c.previewView.imageScaling = NSImageScaleProportionallyUpOrDown;
    c.previewView.accessibilityLabel = bloodsnap_ui(@"拼图预览",@"拼圖預覽",@"Collage preview");
    [v addSubview:c.previewView];
    c.strip = [[NSScrollView alloc] initWithFrame:NSMakeRect(16,50,738,100)];
    c.strip.autoresizingMask = NSViewWidthSizable;
    c.strip.hasHorizontalScroller = YES;
    c.strip.drawsBackground = NO;
    [v addSubview:c.strip];
    c.status = [NSTextField labelWithString:@""];
    c.status.frame = NSMakeRect(20,15,414,22);
    c.status.autoresizingMask = NSViewWidthSizable;
    c.status.accessibilityLabel = c.previewView.accessibilityLabel;
    c.status.lineBreakMode = NSLineBreakByTruncatingMiddle;
    [v addSubview:c.status];
    c.left = capture_button(bloodsnap_ui(@"左移",@"左移",@"Move Left"),c,@selector(moveItem:),NSMakeRect(438,12,100,28));
    c.right = capture_button(bloodsnap_ui(@"右移",@"右移",@"Move Right"),c,@selector(moveItem:),NSMakeRect(542,12,110,28));
    c.remove = capture_button(bloodsnap_ui(@"移除",@"移除",@"Remove"),c,@selector(removeItem:),NSMakeRect(656,12,98,28));
    for (NSButton *button in @[c.left,c.right,c.remove]) {
        button.autoresizingMask = NSViewMinXMargin;
        [v addSubview:button];
    }
    [c requestLayout:nil];
    return c;
}
static BOOL collage_open(NSArray<BloodSnapCapture *> *items) {
    if (!g_collage_ctrl) {
        g_collage_ctrl = win_build_collage_controller();
        [g_collage_ctrl.window center];
    }
    BOOL ok = [g_collage_ctrl append:items];
    win_activate_app();
    [g_collage_ctrl.window makeKeyAndOrderFront:nil];
    return ok;
}
int32_t bloodsnap_mac_collage_window_show(void) {
    if (!NSApp) return BLOODSNAP_MAC_ERR_NO_APP;
    return collage_open(@[]) ? BLOODSNAP_MAC_OK : BLOODSNAP_MAC_ERR_FAILED;
}
void bloodsnap_mac_collage_window_close(void) { [g_collage_ctrl.window close]; }
