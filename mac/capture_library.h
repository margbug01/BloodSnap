#import "ui_language.h"
#import <ImageIO/ImageIO.h>
#include <unistd.h>

// Snapshot encoded bytes once. The mapping outlives the anonymous file descriptor
// and is shared by history, the shelf and an open collage, even after eviction.
static NSData *capture_snapshot(NSData *data) {
    FILE *file = tmpfile();
    if (!file) return nil;
    void *bytes = MAP_FAILED;
    if (fwrite(data.bytes, 1, data.length, file) == data.length && !fflush(file)) {
        bytes = mmap(NULL, data.length, PROT_READ, MAP_PRIVATE, fileno(file), 0);
    }
    fclose(file);
    if (bytes == MAP_FAILED) return nil;
    return [[NSData alloc] initWithBytesNoCopy:bytes length:data.length deallocator:^(void *addr, NSUInteger size) {
        munmap(addr, size);
    }];
}

@interface BloodSnapCapture : NSObject
@property(nonatomic,strong) NSData *data;
@property(nonatomic,strong) NSImage *thumbnail;
@property(nonatomic,copy) NSString *title, *text;
@property NSSize pixels;
@property BOOL png, favorite;
@property(nonatomic,strong) NSDate *date;
@property(nonatomic,copy) NSString *identifier;
- (void)stamp:(NSDate *)date;
+ (instancetype)capture:(NSData *)data mappedPreview:(NSImage *)preview owned:(BOOL)owned;
- (CGImageRef)imageAtSize:(CGFloat)edge CF_RETURNS_RETAINED;
@end

@implementation BloodSnapCapture
- (CGImageRef)imageAtSize:(CGFloat)edge {
    CGImageSourceRef source = CGImageSourceCreateWithData((__bridge CFDataRef)_data, NULL);
    if (!source) return NULL;
    NSDictionary *options = @{
        (id)kCGImageSourceCreateThumbnailFromImageAlways:@YES,
        (id)kCGImageSourceCreateThumbnailWithTransform:@YES,
        (id)kCGImageSourceThumbnailMaxPixelSize:@(ceil(edge)),
        (id)kCGImageSourceShouldCacheImmediately:@YES
    };
    CGImageRef image = CGImageSourceCreateThumbnailAtIndex(source, 0, (__bridge CFDictionaryRef)options);
    CFRelease(source);
    return image;
}
+ (instancetype)capture:(NSData *)data {
    return [self capture:data mappedPreview:nil owned:NO];
}
// The worker's read-only mapping already owns an anonymous snapshot.
+ (instancetype)capture:(NSData *)data mappedPreview:(NSImage *)preview {
    return [self capture:data mappedPreview:preview owned:YES];
}
+ (instancetype)capture:(NSData *)data mappedPreview:(NSImage *)preview owned:(BOOL)owned {
    if (!data.length || data.length > 128*1024*1024) return nil;
    CGImageSourceRef source = CGImageSourceCreateWithData((__bridge CFDataRef)data, NULL);
    if (!source) return nil;
    NSDictionary *p = CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(source, 0, NULL));
    BOOL png = [(__bridge NSString *)CGImageSourceGetType(source) isEqual:UTTypePNG.identifier];
    CFRelease(source);
    double w = [p[(id)kCGImagePropertyPixelWidth] doubleValue], h = [p[(id)kCGImagePropertyPixelHeight] doubleValue];
    if (w < 1 || h < 1 || w > 65535 || h > 65535 || w*h > 128e6) return nil;
    BloodSnapCapture *item = [self new];
    item.pixels = [p[(id)kCGImagePropertyOrientation] integerValue] >= 5 ? NSMakeSize(h,w) : NSMakeSize(w,h);
    item.png = png;
    item.data = owned ? data : capture_snapshot(data);
    if (!item.data) return nil;
    if (preview) item.thumbnail=preview;
    else {
        CGImageRef image = [item imageAtSize:240];
        if (!image) return nil;
        item.thumbnail = [[NSImage alloc] initWithCGImage:image size:NSZeroSize];
        CGImageRelease(image);
    }
    item.identifier = NSUUID.UUID.UUIDString;
    [item stamp:NSDate.date];
    return item;
}
- (void)stamp:(NSDate *)date {
    _date = date;
    NSString *time = [NSDateFormatter localizedStringFromDate:date dateStyle:NSDateFormatterShortStyle timeStyle:NSDateFormatterShortStyle];
    self.title = [NSString stringWithFormat:@"%@  ·  %.0f × %.0f",time,_pixels.width,_pixels.height];
}
- (void)restore:(id)sender {
    (void)sender;
    int32_t rc;
    if (_text) {
        NSData *utf8 = [_text dataUsingEncoding:NSUTF8StringEncoding];
        rc = bloodsnap_mac_clipboard_write_text(utf8.bytes, utf8.length);
    } else {
        NSData *png = _data;
        if (!_png) {
            NSBitmapImageRep *rep = [NSBitmapImageRep imageRepWithData:_data];
            png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
        }
        rc = bloodsnap_mac_clipboard_write_png(png.bytes, png.length);
    }
    if (rc != BLOODSNAP_MAC_OK) NSBeep();
}
@end

static NSMutableArray<BloodSnapCapture *> *capture_history, *capture_shelf;
static NSUInteger capture_limit;
#include "history_store.h"
static __weak NSMenu *capture_menu;
static __weak NSMenuItem *capture_menu_item;
static void capture_refresh(void);
static NSTimer *shelf_timer;

static void capture_refresh_menu(void) {
    NSMenu *menu = capture_menu;
    if (!menu) return;
    capture_menu_item.title = bloodsnap_ui(@"最近截图",@"最近截圖",@"Recent Captures");
    [menu removeAllItems];
    if (!capture_history.count) {
        [menu addItemWithTitle:bloodsnap_ui(@"暂无截图",@"暫無截圖",@"No captures yet") action:nil keyEquivalent:@""].enabled = NO;
    }
    for (BloodSnapCapture *item in capture_history) {
        NSMenuItem *entry = [menu addItemWithTitle:item.title action:@selector(restore:) keyEquivalent:@""];
        entry.target = item;
        if (item.favorite) entry.title = [@"★  " stringByAppendingString:item.title];
        NSImage *thumb = [item.thumbnail copy];
        CGFloat scale = MIN(80/thumb.size.width, 50/thumb.size.height);
        thumb.size = NSMakeSize(thumb.size.width*scale, thumb.size.height*scale);
        entry.image = thumb;
        if (menu.numberOfItems == 10) break;
    }
}

void bloodsnap_mac_history_menu(NSMenu *menu) {
    NSString *title = bloodsnap_ui(@"最近截图",@"最近截圖",@"Recent Captures");
    NSMenuItem *entry = [menu addItemWithTitle:title action:nil keyEquivalent:@""];
    entry.submenu = [[NSMenu alloc] initWithTitle:title];
    capture_menu_item = entry;
    capture_menu = entry.submenu;
    capture_refresh_menu();
}

static NSButton *capture_button(NSString *title, id target, SEL action, NSRect frame) {
    return win_make_button(title, title, action, target, frame);
}

#include "collage_studio.h"

@interface BloodSnapCaptureGrid : NSView
@end
@implementation BloodSnapCaptureGrid
- (BOOL)isFlipped { return YES; }
@end

@interface BloodSnapShelfController : NSObject <NSWindowDelegate, NSSearchFieldDelegate>
@property(nonatomic,strong) NSSearchField *search;
@property(nonatomic,strong) NSSegmentedControl *filter;
@property(nonatomic,strong) NSButton *star, *storage, *all;
@property(nonatomic,strong) NSTextField *hint;
@property(nonatomic,strong) NSArray<BloodSnapCapture *> *items;
@property(nonatomic,strong) NSPanel *panel;
@property(nonatomic,strong) NSScrollView *scroll;
@property(nonatomic,strong) NSButton *combine, *remove;
@property(nonatomic,strong) NSMutableOrderedSet<BloodSnapCapture *> *selection;
@property BOOL history;
- (void)reload;
@end
static BloodSnapShelfController *g_shelf_ctrl, *g_history_ctrl;

@implementation BloodSnapShelfController
- (void)controlTextDidChange:(__unused NSNotification *)note { [self filterChanged:nil]; }
- (void)filterChanged:(__unused id)sender {
    [self reload];
    [_scroll.documentView scrollPoint:NSZeroPoint];
}
- (void)toggleAll:(__unused id)sender {
    if (_selection.count == _items.count) [_selection removeAllObjects];
    else [_selection addObjectsFromArray:_items];
    [self reload];
}
- (BOOL)allFavorites {
    for (BloodSnapCapture *item in _selection) if (!item.favorite) return NO;
    return _selection.count > 0;
}
- (void)toggleFavorite:(__unused id)sender {
    BOOL star = ![self allFavorites];
    for (BloodSnapCapture *item in _selection) item.favorite = star;
    capture_refresh();
}
- (void)toggleStorage:(__unused id)sender {
    BOOL enable = !history_enabled && !history_error;
    NSAlert *alert = [NSAlert new];
    alert.messageText = enable ? bloodsnap_ui(@"在本机保留截图历史？",@"在本機保留截圖歷史？",@"Keep captures on this Mac?") : bloodsnap_ui(@"关闭并删除本机历史？",@"關閉並刪除本機歷史？",@"Turn off storage and delete local history?");
    alert.informativeText = enable ? bloodsnap_ui(@"当前和后续截图将以未加密文件保存在本机用户目录，最多 40 张、256 MiB。收藏也受上限约束。关闭后删除磁盘副本。",@"目前與之後的截圖將以未加密檔案保存在本機使用者目錄，最多 40 張、256 MiB。收藏也受上限約束。關閉後刪除磁碟副本。",@"Current and future captures will be stored unencrypted in your user folder. The limits of 40 images and 256 MiB include favorites. Turning this off deletes the saved copies.") : bloodsnap_ui(@"本次会话仍可使用当前截图。",@"本次工作階段仍可使用目前截圖。",@"Your current captures stay available until you quit.");
    [alert addButtonWithTitle:bloodsnap_ui(@"取消",@"取消",@"Cancel")];
    [alert addButtonWithTitle:enable ? bloodsnap_ui(@"开启",@"開啟",@"Enable") : bloodsnap_ui(@"删除",@"刪除",@"Delete")];
    [alert beginSheetModalForWindow:_panel completionHandler:^(NSModalResponse result) {
        if (result == NSAlertSecondButtonReturn) history_set_enabled(enable);
        [self reload];
    }];
}
- (void)layoutGrid {
    NSView *grid = _scroll.documentView;
    NSSize size = _scroll.contentSize;
    NSUInteger count = self.items.count;
    NSUInteger columns = _history ? MAX(1, floor(size.width / 172)) : MAX(1u,count);
    NSUInteger rows = (count + columns - 1) / columns;
    CGFloat width = _history ? size.width / columns : 172;
    grid.frame = NSMakeRect(0,0,MAX(size.width,round(columns*width)),MAX(size.height,122*rows));
    if (!count) {
        grid.subviews.firstObject.frame = NSMakeRect(0,floor(size.height/2)-11,size.width,22);
        return;
    }
    for (NSButton *button in grid.subviews) {
        NSUInteger column = button.tag % columns;
        CGFloat x = round(column*width);
        button.frame = NSMakeRect(x+4,122*(button.tag/columns)+4,round((column+1)*width)-x-8,114);
    }
}
- (void)windowDidResize:(NSNotification *)note {
    (void)note;
    [self layoutGrid];
}
- (void)reload {
    NSMutableArray<BloodSnapCapture *> *items = [NSMutableArray array];
    NSString *query = [_search.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    for (BloodSnapCapture *item in (_history ? capture_history : capture_shelf)) {
        if (_filter.selectedSegment == 1 && !item.favorite) continue;
        if (query.length && ![item.title localizedStandardContainsString:query]) continue;
        [items addObject:item];
    }
    self.items = items;
    [_selection intersectSet:[NSSet setWithArray:items ?: @[]]];
    _remove.enabled = _selection.count > 0;
    _star.enabled = _remove.enabled;
    _all.enabled = items.count > 0;
    _all.title = items.count && _selection.count == items.count ? bloodsnap_ui(@"取消全选",@"取消全選",@"Deselect All") : bloodsnap_ui(@"全选",@"全選",@"Select All");
    _star.image = [NSImage imageWithSystemSymbolName:[self allFavorites] ? @"star.fill" : @"star" accessibilityDescription:nil];
    _star.title = [self allFavorites] ? bloodsnap_ui(@"取消收藏",@"取消收藏",@"Unfavorite") : bloodsnap_ui(@"收藏",@"收藏",@"Favorite");
    _storage.state = history_enabled || history_error ? NSControlStateValueOn : NSControlStateValueOff;
    _storage.enabled = capture_limit > 0 || history_enabled || history_error;
    _hint.stringValue = _selection.count ? [NSString stringWithFormat:bloodsnap_ui(@"已选 %lu 项",@"已選 %lu 項",@"%lu selected"),(unsigned long)_selection.count] : _hint.toolTip;
    if (_history && history_error) _hint.stringValue = bloodsnap_ui(@"本机存储失败，请关闭后重试",@"本機儲存失敗，請關閉後重試",@"Storage failed. Turn off and retry.");
    _combine.enabled = _selection.count > 0 && _selection.count <= collage_limit;
    for (BloodSnapCapture *item in _selection) if (item.text) _combine.enabled = NO;
    BloodSnapCaptureGrid *grid = [BloodSnapCaptureGrid new];
    if (!items.count) {
        NSTextField *label = [NSTextField labelWithString:(_history && capture_history.count) ? bloodsnap_ui(@"没有符合条件的截图",@"沒有符合條件的截圖",@"No matching captures") : bloodsnap_ui(@"暂无截图",@"暫無截圖",@"No captures yet")];
        label.textColor = NSColor.secondaryLabelColor;
        label.alignment = NSTextAlignmentCenter;
        label.accessibilityLabel = label.stringValue;
        [grid addSubview:label];
    }
    for (NSUInteger i=0; i<items.count; i++) {
        BloodSnapCapture *item = items[i];
        NSButton *button = capture_button(item.title,self,@selector(choose:),NSZeroRect);
        if (item.favorite) button.title = [@"★  " stringByAppendingString:item.title];
        button.toolTip = button.accessibilityLabel = button.title;
        button.bordered = NO;
        button.layerContentsRedrawPolicy = NSViewLayerContentsRedrawOnSetNeedsDisplay;
        button.bezelStyle = NSBezelStyleRegularSquare;
        button.font = [NSFont systemFontOfSize:11];
        button.tag = i;
        button.image = item.thumbnail;
        button.imagePosition = item.text ? NSNoImage : NSImageAbove;
        button.imageScaling = NSImageScaleProportionallyDown;
        button.lineBreakMode = NSLineBreakByTruncatingTail;
        button.wantsLayer = YES;
        button.layer.cornerRadius = 8;
        button.layer.backgroundColor = [NSColor.systemGrayColor colorWithAlphaComponent:.10].CGColor;
        button.layer.borderColor = NSColor.systemBlueColor.CGColor;
        button.layer.borderWidth = [_selection containsObject:item] ? 2 : 0;
        [grid addSubview:button];
    }
    NSPoint origin = _scroll.contentView.bounds.origin;
    _scroll.documentView = grid;
    [self layoutGrid];
    [grid scrollPoint:origin];
}
- (void)choose:(NSButton *)button {
    [self choose:button modifiers:NSApp.currentEvent.modifierFlags];
}
- (void)choose:(NSButton *)button modifiers:(NSEventModifierFlags)flags {
    if ((NSUInteger)button.tag >= _items.count || button.superview != _scroll.documentView) return;
    BloodSnapCapture *item = self.items[button.tag];
    if (flags & NSEventModifierFlagCommand) {
        if ([_selection containsObject:item]) [_selection removeObject:item];
        else [_selection addObject:item];
        [self reload];
    } else {
        [item restore:nil];
        if (!_history) [_panel close];
    }
}
- (void)combine:(id)sender {
    (void)sender;
    if (!_combine.enabled) return;
    if (collage_open(_selection.array)) [_panel close];
}
- (void)remove:(id)sender {
    (void)sender;
    [capture_shelf removeObjectsInArray:_selection.array];
    if (_history) [capture_history removeObjectsInArray:_selection.array];
    capture_refresh();
}
- (void)windowWillClose:(NSNotification *)note {
    (void)note;
    _panel.delegate = nil;
    bloodsnap_mac_event_push(_history ? BLOODSNAP_EVENT_HISTORY_CLOSED : BLOODSNAP_EVENT_SHELF_CLOSED,0,0,0,0,0,0);
    if (self == g_shelf_ctrl) g_shelf_ctrl = nil;
    if (self == g_history_ctrl) g_history_ctrl = nil;
}
@end

static BloodSnapShelfController *win_build_shelf_controller(BOOL history) {
    BloodSnapShelfController *c = [BloodSnapShelfController new];
    c.history = history;
    c.selection = [NSMutableOrderedSet orderedSet];
    CGFloat height = history ? 448 : 194;
    NSUInteger mask = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable;
    mask |= history ? NSWindowStyleMaskResizable : NSWindowStyleMaskNonactivatingPanel;
    NSPanel *panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0,0,732,height) styleMask:mask backing:NSBackingStoreBuffered defer:NO];
    if (history) panel.contentMinSize = NSMakeSize(620,320);
    c.panel = panel;
    panel.delegate = c;
    panel.releasedWhenClosed = NO;
    panel.hidesOnDeactivate = NO;
    panel.sharingType = NSWindowSharingNone;
    panel.title = history ? bloodsnap_ui(@"截图历史",@"截圖歷史",@"Capture History") : bloodsnap_ui(@"暂存架",@"暫存架",@"Shelf");
    panel.floatingPanel = !history;
    if (!history) panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
    if (history) {
        c.search = [[NSSearchField alloc] initWithFrame:NSMakeRect(16,height-40,294,26)];
        c.search.placeholderString = bloodsnap_ui(@"搜索日期、时间或尺寸",@"搜尋日期、時間或尺寸",@"Date, time or size");
        c.search.delegate = c;
        c.search.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
        [panel.contentView addSubview:c.search];
        c.filter = [NSSegmentedControl segmentedControlWithLabels:@[bloodsnap_ui(@"全部",@"全部",@"All"),bloodsnap_ui(@"收藏",@"收藏",@"Favorites")] trackingMode:NSSegmentSwitchTrackingSelectOne target:c action:@selector(filterChanged:)];
        c.filter.frame = NSMakeRect(320,height-41,142,28);
        c.filter.selectedSegment = 0;
        c.all = capture_button(@"",c,@selector(toggleAll:),NSMakeRect(468,height-41,108,28));
        c.storage = [NSButton checkboxWithTitle:bloodsnap_ui(@"保存在本机",@"保存在本機",@"Save on this Mac") target:c action:@selector(toggleStorage:)];
        c.storage.frame = NSMakeRect(588,height-40,130,26);
        for (NSControl *control in @[c.filter,c.all,c.storage]) {
            control.autoresizingMask = NSViewMinXMargin | NSViewMinYMargin;
            [panel.contentView addSubview:control];
        }
        c.star = capture_button(@"",c,@selector(toggleFavorite:),NSMakeRect(334,12,110,28));
        c.star.imagePosition = NSImageLeading;
        c.star.contentTintColor = NSColor.systemBlueColor;
        c.star.autoresizingMask = NSViewMinXMargin;
        [panel.contentView addSubview:c.star];
    }
    c.scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(12,50,708,height-(history ? 102 : 54))];
    c.scroll.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    c.scroll.hasVerticalScroller = history;
    c.scroll.hasHorizontalScroller = !history;
    c.scroll.drawsBackground = NO;
    [panel.contentView addSubview:c.scroll];
    NSString *help = bloodsnap_ui(@"点击复制 · ⌘ 点选多项",@"點擊複製 · ⌘ 點選多項",@"Click to copy · ⌘-click to select multiple items");
    NSTextField *hint = [NSTextField labelWithString:help];
    c.hint = hint;
    hint.toolTip = help;
    hint.accessibilityLabel=help;
    hint.textColor = NSColor.secondaryLabelColor;
    hint.font = [NSFont systemFontOfSize:12];
    hint.frame = NSMakeRect(20,14,history ? 308 : 420,22);
    hint.autoresizingMask = NSViewWidthSizable;
    hint.lineBreakMode = NSLineBreakByTruncatingTail;
    [panel.contentView addSubview:hint];
    c.remove = capture_button(bloodsnap_ui(@"移除所选",@"移除所選",@"Remove"),c,@selector(remove:),NSMakeRect(450,12,120,28));
    c.combine = capture_button(bloodsnap_ui(@"加入拼图",@"加入拼圖",@"Add to Collage"),c,@selector(combine:),NSMakeRect(576,12,140,28));
    c.remove.image = [NSImage imageWithSystemSymbolName:@"trash" accessibilityDescription:nil];
    c.combine.image = [NSImage imageWithSystemSymbolName:@"square.grid.2x2" accessibilityDescription:nil];
    c.remove.imagePosition = c.combine.imagePosition = NSImageLeading;
    c.combine.bezelColor = NSColor.systemBlueColor;
    c.remove.autoresizingMask = c.combine.autoresizingMask = NSViewMinXMargin;
    [panel.contentView addSubview:c.remove];
    [panel.contentView addSubview:c.combine];
    [c reload];
    return c;
}

static NSPoint shelf_origin(NSRect visible, CGFloat safeTop, CGFloat width) {
    return NSMakePoint(NSMidX(visible)-width/2,MIN(NSMaxY(visible),safeTop)-5);
}
static void shelf_show_on_screen(NSScreen *screen) {
    if (!screen) return;
    if (!g_shelf_ctrl) g_shelf_ctrl = win_build_shelf_controller(NO);
    NSPanel *panel = g_shelf_ctrl.panel;
    [panel setContentSize:NSMakeSize(MAX(300,MIN(732,NSWidth(screen.visibleFrame)-12)),194)];
    [g_shelf_ctrl layoutGrid];
    CGFloat top = NSMaxY(screen.frame);
    if (@available(macOS 12.0,*)) top -= screen.safeAreaInsets.top;
    [panel setFrameTopLeftPoint:shelf_origin(screen.visibleFrame,top,NSWidth(panel.frame))];
    [panel orderFrontRegardless];
}
int32_t bloodsnap_mac_shelf_show(void) {
    if (!NSApp) return BLOODSNAP_MAC_ERR_NO_APP;
    for (NSScreen *screen in NSScreen.screens) {
        if (NSPointInRect(NSEvent.mouseLocation,screen.frame)) { shelf_show_on_screen(screen); return BLOODSNAP_MAC_OK; }
    }
    shelf_show_on_screen(NSScreen.mainScreen);
    return BLOODSNAP_MAC_OK;
}
void bloodsnap_mac_shelf_close(void) { [g_shelf_ctrl.panel close]; }
int32_t bloodsnap_mac_history_window_show(void) {
    if (!NSApp) return BLOODSNAP_MAC_ERR_NO_APP;
    if (!g_history_ctrl) {
        g_history_ctrl = win_build_shelf_controller(YES);
        [g_history_ctrl.panel center];
    }
    win_activate_app();
    [g_history_ctrl.panel makeKeyAndOrderFront:nil];
    return BLOODSNAP_MAC_OK;
}
void bloodsnap_mac_history_window_close(void) { [g_history_ctrl.panel close]; }

static void shelf_update_timer(void);
static void capture_refresh(void) {
    NSUInteger bytes = 0;
    for (BloodSnapCapture *item in capture_history) bytes += item.data.length;
    while (capture_history.count > capture_limit || bytes > history_max_bytes) {
        BloodSnapCapture *victim = capture_history.lastObject;
        for (BloodSnapCapture *item in capture_history.reverseObjectEnumerator) {
            if (item == capture_history.firstObject) break;
            if (!item.favorite) { victim = item; break; }
        }
        bytes -= victim.data.length;
        [capture_shelf removeObject:victim];
        [capture_history removeObject:victim];
    }
    if (history_enabled) history_error = !history_write();
    while (capture_shelf.count > 16) [capture_shelf removeLastObject];
    shelf_update_timer();
    capture_refresh_menu();
    [g_history_ctrl reload];
    [g_shelf_ctrl reload];
}
static NSScreen *shelf_edge_screen(NSPoint p) {
    for (NSScreen *screen in NSScreen.screens) {
        if (p.y < NSMaxY(screen.frame)-2 || p.y > NSMaxY(screen.frame) || !NSPointInRect(NSMakePoint(p.x,p.y-.01),screen.frame)) continue;
        if (fabs(p.x-NSMidX(screen.frame)) <= 140) return screen;
        if (@available(macOS 12.0,*)) {
            if (screen.safeAreaInsets.top > 0 && (fabs(p.x-NSMaxX(screen.auxiliaryTopLeftArea)) < 80 || fabs(p.x-NSMinX(screen.auxiliaryTopRightArea)) < 80)) return screen;
        }
    }
    return nil;
}
void bloodsnap_mac_history_configure(uint32_t limit) {
    capture_limit = MIN(limit, 40u);
    if (!capture_history) {
        capture_history = [NSMutableArray array];
        history_load();
    }
    if (!capture_shelf) capture_shelf = [NSMutableArray array];
    capture_refresh();
}
static void shelf_update_timer(void) {
    if (!capture_shelf.count) {
        [shelf_timer invalidate];
        shelf_timer = nil;
        return;
    }
    if (shelf_timer) return;
    __block NSUInteger ticks = 0;
    __block NSScreen *lastScreen = nil;
    shelf_timer = [NSTimer scheduledTimerWithTimeInterval:0.1 repeats:YES block:^(NSTimer *timer) {
        (void)timer;
        @autoreleasepool {
            NSScreen *screen = shelf_edge_screen(NSEvent.mouseLocation);
            if (!screen || NSApp.modalWindow || NSEvent.pressedMouseButtons) { ticks = 0; return; }
            if (lastScreen != screen) { lastScreen = screen; ticks = 0; }
            if (++ticks != 3 || (g_shelf_ctrl.panel.visible && g_shelf_ctrl.panel.screen == screen)) return;
            for (NSWindow *win in NSApp.windows) if (win.visible && win.level >= CGShieldingWindowLevel()) return;
            shelf_show_on_screen(screen);
        }
    }];
    shelf_timer.tolerance = 0.025;
}
void bloodsnap_mac_history_shutdown(void) {
    [shelf_timer invalidate];
    shelf_timer = nil;
    history_enabled = history_error = NO;
    capture_limit = 0;
    capture_history = capture_shelf = nil;
    [g_history_ctrl reload];
    [g_shelf_ctrl reload];
    capture_refresh_menu();
}
int32_t bloodsnap_mac_history_add(const uint8_t *image, uint64_t length) {
    @autoreleasepool {
        if (!capture_limit) return BLOODSNAP_MAC_OK;
        if (!image || !length || length > BLOODSNAP_MAC_MAX_BUF_BYTES) return BLOODSNAP_MAC_ERR_INVALID_ARG;
        if (length > 128*1024*1024) return BLOODSNAP_MAC_ERR_INVALID_ARG;
        BloodSnapCapture *item = [BloodSnapCapture capture:[NSData dataWithBytes:image length:length] mappedPreview:nil owned:YES];
        if (!item) return BLOODSNAP_MAC_ERR_FAILED;
        [capture_history insertObject:item atIndex:0];
        [capture_shelf insertObject:item atIndex:0];
        capture_refresh();
        return BLOODSNAP_MAC_OK;
    }
}
int32_t bloodsnap_mac_shelf_add_text(const uint8_t *text, uint64_t length) {
    if (length > BLOODSNAP_MAC_MAX_TEXT_BYTES) return BLOODSNAP_MAC_ERR_INVALID_ARG;
    NSString *value = win_copy_utf8(text,length);
    if (!value.length || !capture_shelf) return BLOODSNAP_MAC_ERR_INVALID_ARG;
    BloodSnapCapture *item = [BloodSnapCapture new];
    item.text = value;
    item.title = value.length > 80 ? [[value substringWithRange:[value rangeOfComposedCharacterSequencesForRange:NSMakeRange(0,80)]] stringByAppendingString:@"…"] : value;
    [capture_shelf insertObject:item atIndex:0];
    capture_refresh();
    return BLOODSNAP_MAC_OK;
}
