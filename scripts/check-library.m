// Synthetic AppKit regression. Redirect clipboard writes to memory.
#import <Foundation/Foundation.h>
static NSURL *testRoot;
#define BLOODSNAP_HISTORY_TEST_ROOT testRoot
#define bloodsnap_mac_clipboard_write_png check_png
#define bloodsnap_mac_clipboard_write_text check_text
#import "../mac/mac_windows.m"
#include <assert.h>
#include <libproc.h>

@interface LibraryDrop : NSObject
@property(nonatomic,strong) NSPasteboard *draggingPasteboard;
@end
@implementation LibraryDrop
@end

static NSData *copied;
int32_t check_png(const uint8_t *p, uint64_t n) {
    copied = [NSData dataWithBytes:p length:n];
    return BLOODSNAP_MAC_OK;
}
int32_t check_text(const uint8_t *p, uint64_t n) { return check_png(p,n); }
static NSData *tile(NSColor *color) {
    NSImage *image = [NSImage imageWithSize:NSMakeSize(128,80) flipped:NO drawingHandler:^BOOL(NSRect rect) {
        [color setFill]; NSRectFill(rect); return YES;
    }];
    NSBitmapImageRep *rep = [NSBitmapImageRep imageRepWithData:image.TIFFRepresentation];
    return [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
}
static uint64_t memory(void) {
    struct rusage_info_v4 info = {0};
    assert(proc_pid_rusage(getpid(),RUSAGE_INFO_V4,(rusage_info_t *)&info)==0);
    return info.ri_phys_footprint;
}
static void checkHistory(NSData *png) {
    bloodsnap_mac_history_configure(12);
    for (int i=0; i<12; i++) assert(!bloodsnap_mac_history_add(png.bytes,png.length));
    __weak BloodSnapShelfController *released;
    @autoreleasepool {
        BloodSnapShelfController *history = g_history_ctrl = win_build_shelf_controller(YES);
        released = history;
        assert(history.panel.styleMask & NSWindowStyleMaskResizable);
        [history choose:[history.scroll.documentView subviews][0] clicks:1];
        for (NSValue *size in @[[NSValue valueWithSize:NSMakeSize(1100,600)], [NSValue valueWithSize:history.panel.contentMinSize]]) {
            [history.panel setContentSize:size.sizeValue];
            [history.panel.contentView layoutSubtreeIfNeeded];
            NSRect bounds = history.panel.contentView.bounds;
            assert(NSMaxX(history.combine.frame) == NSWidth(bounds)-16);
            assert(NSMaxY(history.scroll.frame) == NSHeight(bounds)-52 && NSWidth(history.scroll.frame) == NSWidth(bounds)-24);
            NSView *grid = history.scroll.documentView;
            NSArray<NSButton *> *cards = grid.subviews;
            NSUInteger columns = NSWidth(bounds) > 1000 ? 6 : 3;
            assert(cards.count == 12 && ((BloodSnapCaptureCard *)cards[0]).selected && history.combine.enabled);
            assert(NSMaxX(cards[columns-1].frame) == history.scroll.contentSize.width-4);
            assert(NSMaxY(cards[0].frame) < NSMinY(cards[columns].frame));
            assert(NSContainsRect(grid.bounds,cards.lastObject.frame));
        }
        assert(![NSFileManager.defaultManager fileExistsAtPath:testRoot.path]);
        [history toggleFavorite:nil];
        history.filter.selectedSegment = 1;
        [history filterChanged:nil];
        assert(history.items.count == 1 && history.items.firstObject.favorite);
        history.search.stringValue = @"unmatched";
        [history filterChanged:nil];
        assert(!history.items.count && !history.selection.count);
        history.search.stringValue = @"×";
        history.filter.selectedSegment = 0;
        [history filterChanged:nil];
        [history toggleAll:nil];
        assert(history.selection.count == 12);
        [history toggleAll:nil];
        assert(!history.selection.count);
        assert(history_set_enabled(YES));
        assert(history_private_directory(testRoot));
        bloodsnap_mac_history_shutdown();
        bloodsnap_mac_history_configure(2);
        assert(history_enabled && capture_history.count == 2 && capture_history.firstObject.favorite);
        assert([capture_history.firstObject.data isEqual:png] && !capture_shelf.count);
        [history toggleAll:nil];
        [history remove:nil];
        assert(!capture_history.count && [NSFileManager.defaultManager contentsOfDirectoryAtPath:testRoot.path error:nil].count == 1);
        assert(!bloodsnap_mac_history_add(png.bytes,png.length));
        assert(history_set_enabled(NO));
        assert(![NSFileManager.defaultManager contentsOfDirectoryAtPath:testRoot.path error:nil].count);
        assert([NSFileManager.defaultManager removeItemAtURL:testRoot error:nil]);
        bloodsnap_mac_history_configure(0);
        NSView *label = [history.scroll.documentView subviews].firstObject;
        assert(fabs(NSMidX(label.frame)-history.scroll.contentSize.width/2) < 1);
        bloodsnap_mac_history_window_close();
    }
    assert(!released);
    bloodsnap_mac_history_shutdown();
}
int main(void) { @autoreleasepool {
    testRoot = [NSURL fileURLWithPath:[NSTemporaryDirectory() stringByAppendingPathComponent:NSUUID.UUID.UUIDString] isDirectory:YES];
    [NSApplication sharedApplication];
    NSMenu *menu = [NSMenu new];
    bloodsnap_mac_history_menu(menu);
    bloodsnap_mac_history_configure(2);
    NSData *red = tile(NSColor.redColor), *blue = tile(NSColor.blueColor);
    NSURL *file = [NSURL fileURLWithPath:[NSTemporaryDirectory() stringByAppendingPathComponent:NSUUID.UUID.UUIDString]];
    settingsHidePreview=YES;
    settingsSkipCopy=YES;
    ls_request.quality=.85;
    assert(ls_save_jpeg(red,file));
    NSBitmapImageRep *jpeg=[NSBitmapImageRep imageRepWithData:[NSData dataWithContentsOfURL:file]];
    NSBitmapImageRep *original=[NSBitmapImageRep imageRepWithData:red];
    assert(jpeg.pixelsWide==original.pixelsWide && jpeg.pixelsHigh==original.pixelsHigh && [jpeg colorAtX:20 y:20].redComponent>.9);
    NSPasteboard *board=[NSPasteboard pasteboardWithUniqueName];
    for (NSString *bundle in @[@"com.tencent.xinWeChat",@"com.tencent.qq",@"com.bytedance.macos.feishu",@"com.larksuite.lark"]) @autoreleasepool {
        assert(!bloodsnap_write_projection(board,bundle,red.bytes,red.length,NULL,0,3));
        assert([[board dataForType:NSPasteboardTypePNG] isEqual:red]);
        NSBitmapImageRep *compat = [NSBitmapImageRep imageRepWithData:[board dataForType:NSPasteboardTypeTIFF]];
        assert(compat.pixelsWide == original.pixelsWide && [compat colorAtX:20 y:20].redComponent > .9);
        assert(![board.types containsObject:NSPasteboardTypeFileURL]);
        [board clearContents];
    }
    NSData *path = [file.path dataUsingEncoding:NSUTF8StringEncoding];
    for (NSString *bundle in @[@"com.apple.finder",@"com.apple.Terminal",@"com.googlecode.iterm2"]) @autoreleasepool {
        assert(!bloodsnap_write_projection(board,bundle,red.bytes,red.length,path.bytes,path.length,3));
        assert([[NSData dataWithContentsOfURL:file] isEqual:red]);
        if ([bundle isEqual:@"com.apple.finder"]) {
            assert([[board stringForType:NSPasteboardTypeFileURL] isEqual:file.absoluteString]);
            assert([[board dataForType:NSPasteboardTypePNG] isEqual:red]);
        } else assert([[board stringForType:NSPasteboardTypeString] isEqual:file.path]);
        [board clearContents];
    }
    __weak NSData *mapped;
    @autoreleasepool {
        NSFileHandle *out=ls_exchange_file(), *control=ls_exchange_file();
        assert([out writeData:red error:nil] && [control writeData:red error:nil]);
        ls_receive(out,control,LS_COPY,board,@"com.apple.MobileSMS");
        mapped=capture_history.firstObject.data;
        assert(mapped && mapped==g_lazy_provider.pngData);
        [out closeFile]; [control closeFile];
        assert([[board dataForType:NSPasteboardTypePNG] isEqual:red]);
        [board clearContents];
    }
    [board releaseGlobally];
    bloodsnap_mac_history_configure(0);
    bloodsnap_mac_history_configure(2);
    bloodsnap_mac_event_clear();
    bloodsnap_mac_pump_events(10);
    assert(!mapped);
    puts("Longshot anonymous mapping, lazy clipboard, JPEG save and eviction passed");
    assert([red writeToURL:file atomically:YES]);
    NSRect screen = NSScreen.mainScreen.frame;
    assert(shelf_edge_screen(NSMakePoint(NSMidX(screen),NSMaxY(screen)-1)));
    assert(!shelf_edge_screen(NSMakePoint(NSMidX(screen),NSMidY(screen))));
    NSRect above = NSMakeRect(-1440,900,1440,900);
    NSPoint origin = shelf_origin(above,NSMaxY(above)-38,732);
    assert(origin.x + 366 == NSMidX(above) && origin.y == NSMaxY(above)-43);
    assert(shelf_origin(above,NSMaxY(above)+12,732).y == NSMaxY(above)-5);
    checkHistory(red);
    bloodsnap_mac_history_configure(2);
    uint64_t baseline = 0;
    for (int iteration=0;iteration<32;iteration++) {
        __weak BloodSnapCapture *expired;
        __weak BloodSnapShelfController *shelf;
        __weak BloodSnapCollageWindowController *studio;
        @autoreleasepool {
            assert(!bloodsnap_mac_history_add(red.bytes,red.length));
            assert(!bloodsnap_mac_history_add(blue.bytes,blue.length));
            assert(capture_history.count == 2 && capture_shelf.count == 2);
            assert(capture_menu.numberOfItems == 2 && [capture_menu itemAtIndex:0].image);
            [capture_menu performActionForItemAtIndex:0];
            assert([copied isEqual:blue]);
            expired = capture_history.firstObject;
            g_shelf_ctrl = win_build_shelf_controller(NO);
            shelf = g_shelf_ctrl;
            assert(!shelf.combine.enabled && !shelf.remove.enabled && !shelf.clipboardButton.enabled);
            copied = nil;
            for (int i=0;i<2;i++) [shelf choose:[shelf.scroll.documentView subviews][i] clicks:1];
            // Plain clicks select and leave the shelf open.
            assert(!copied && g_shelf_ctrl == shelf && shelf.remove.enabled && shelf.pinButton.enabled && !shelf.clipboardButton.enabled);
            NSMenu *menu = [shelf menuForCard:[shelf.scroll.documentView subviews][0]];
            assert(menu.numberOfItems == 5 && shelf.selection.count == 2 && [menu itemAtIndex:2].enabled && [menu itemAtIndex:4].enabled);
            assert(shelf.combine.enabled && shelf.selection.count == 2);
            g_collage_ctrl = win_build_collage_controller();
            studio = g_collage_ctrl;
            assert(!studio.save.enabled && !studio.previewView.image);
            assert([studio append:shelf.selection.array]);
            if (!iteration) {
                NSView *strip = studio.strip.documentView;
                NSPoint point = [strip convertPoint:NSMakePoint(160,40) toView:nil];
                for (NSNumber *kind in @[@(NSEventTypeLeftMouseUp),@(NSEventTypeLeftMouseDragged)]) {
                    NSEvent *event = [NSEvent mouseEventWithType:kind.unsignedIntegerValue location:point modifierFlags:0 timestamp:0 windowNumber:studio.window.windowNumber context:nil eventNumber:0 clickCount:1 pressure:1];
                    [NSApp postEvent:event atStart:YES];
                }
                NSEvent *down = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown location:[strip convertPoint:NSMakePoint(40,40) toView:nil] modifierFlags:0 timestamp:0 windowNumber:studio.window.windowNumber context:nil eventNumber:0 clickCount:1 pressure:1];
                [strip.subviews.firstObject mouseDown:down];
            } else [studio moveItem:studio.right];
            assert([studio.items[0].data isEqual:red]);
            int32_t cells[] = {0,0,128,80,128,0,128,80};
            bloodsnap_mac_collage_layout(studio.revision-1,256,80,cells,8);
            assert(!studio.save.enabled);
            bloodsnap_mac_collage_layout(studio.revision,256,80,cells,8);
            assert(studio.save.enabled && studio.previewView.image);
            assert(!(shelf.panel.styleMask & NSWindowStyleMaskResizable));
            assert(studio.window.styleMask & NSWindowStyleMaskResizable);
            for (NSValue *size in @[[NSValue valueWithSize:NSMakeSize(1030,680)], [NSValue valueWithSize:studio.window.contentMinSize]]) {
                [studio.window setContentSize:size.sizeValue];
                NSRect bounds = studio.window.contentView.bounds;
                assert(NSMaxY(studio.layoutSeg.frame) == NSHeight(bounds)-16);
                assert(NSMaxX(studio.save.frame) == NSWidth(bounds)-16 && NSMaxY(studio.save.frame) == NSMaxY(studio.layoutSeg.frame));
                assert(NSMaxY(studio.previewView.frame) == NSMinY(studio.alignment.frame)-12);
                assert(NSWidth(studio.previewView.frame) == NSWidth(bounds)-32 && NSWidth(studio.strip.frame) == NSWidth(studio.previewView.frame));
                assert(NSMaxX(studio.remove.frame) == NSWidth(bounds)-16 && NSMaxX(studio.status.frame) < NSMinX(studio.left.frame));
            }
            assert([studio exportPNG:file]);
            NSBitmapImageRep *png = [NSBitmapImageRep imageRepWithData:[NSData dataWithContentsOfURL:file]];
            assert(png.pixelsWide == 256 && png.pixelsHigh == 80);
            assert([png colorAtX:64 y:40].redComponent > .9 && [png colorAtX:192 y:40].blueComponent > .9);
            if (iteration == 0) {
                studio.gap.integerValue = 0;
                studio.layoutSeg.selectedSegment = 2;
                [studio.background selectItemAtIndex:3];
                studio.alignment.selectedSegment = 0;
                [studio requestLayout:nil];
                assert(studio.columns.enabled && studio.alignment.enabled);
                int32_t squares[] = {0,0,128,128,128,0,128,128};
                bloodsnap_mac_collage_layout(studio.revision,256,128,squares,8);
                assert([studio exportPNG:file]);
                NSBitmapImageRep *grid = [NSBitmapImageRep imageRepWithData:[NSData dataWithContentsOfURL:file]];
                assert([grid colorAtX:64 y:10].redComponent > .9 && [grid colorAtX:64 y:120].alphaComponent == 0);
            }
            [studio removeItem:nil];
            if (!iteration) {
                LibraryDrop *drop = [LibraryDrop new];
                drop.draggingPasteboard = [NSPasteboard pasteboardWithUniqueName];
                assert([drop.draggingPasteboard setString:file.absoluteString forType:NSPasteboardTypeFileURL]);
                assert([studio.previewView draggingEntered:(id)drop] == NSDragOperationCopy);
                assert([studio.previewView performDragOperation:(id)drop]);
                [drop.draggingPasteboard releaseGlobally];
            } else assert([studio importURLs:@[file]]);
            assert(studio.items.lastObject.pixels.width == 256);
            [shelf remove:nil];
            assert(!capture_shelf.count);
            assert(!bloodsnap_mac_shelf_add_text((const uint8_t *)"test",4));
            [shelf choose:[shelf.scroll.documentView subviews][0] clicks:1];
            assert(!shelf.pinButton.enabled && !shelf.combine.enabled && shelf.clipboardButton.enabled);
            [shelf choose:[shelf.scroll.documentView subviews][0] clicks:2];
            assert([copied isEqual:[@"test" dataUsingEncoding:NSUTF8StringEncoding]]);
            assert(g_shelf_ctrl == shelf);
            bloodsnap_mac_shelf_close();
            bloodsnap_mac_collage_window_close();
            bloodsnap_mac_history_configure(0);
            assert(!capture_history.count);
            bloodsnap_mac_history_shutdown();
            bloodsnap_mac_history_configure(2);
            bloodsnap_mac_event_clear();
        }
        assert(!expired && !studio && !shelf);
        if (iteration == 7) baseline = memory();
    }
    printf("Library footprint after warmup %.2f MiB, final %.2f MiB\n",baseline/1048576.,memory()/1048576.);
    assert(memory() < baseline + 20*1048576);
    bloodsnap_mac_history_shutdown();
    assert(!shelf_timer);
    [NSFileManager.defaultManager removeItemAtURL:file error:nil];
    return 0;
} }
