// Synthetic images only. Exercise the pasteboard writer directly, without starting a system drag.
#import "../mac/mac_overlay.m"
#include <assert.h>

static void checkSelection(CGImageRef image) {
    BloodSnapPinView *view = [[BloodSnapPinView alloc] initWithFrame:NSMakeRect(0,0,680,180) image:image];
    [view readText];
    NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:30];
    while ([[view valueForKey:@"reading"] boolValue] && deadline.timeIntervalSinceNow > 0)
        [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:.05]];
    NSArray<BloodSnapTextLine *> *lines = [view valueForKey:@"lines"];
    assert(lines.count && lines.firstObject.wordEdges.count);
    BloodSnapTextLine *line = [BloodSnapTextLine new];
    line.text = @"alpha beta";
    line.box = CGRectMake(0,0,1,1);
    line.wordEdges = [@{@5:@.28,@6:@.72} mutableCopy];
    [view setValue:@[line] forKey:@"lines"];
    for (NSUInteger scale=1;scale<=2;scale++) {
        [view setFrameSize:NSMakeSize(680*scale,180*scale)];
        [view setValue:@0 forKey:@"anchorLine"];
        [view setValue:@(680*scale) forKey:@"anchorX"];
        [view selectTo:NSMakePoint(680*scale*.72,90*scale)];
        assert([[view valueForKey:@"selectedText"] isEqual:@"beta"]);
    }
    [view releaseImage];
    puts("Vision word geometry, reverse selection and zoom passed");
}

static void checkTransfer(CGImageRef image) {
    BloodSnapPinExport *export = [BloodSnapPinExport new];
    export.image = (__bridge id)image;
    export.scale = 2;
    BloodSnapPinPromise *promise = [[BloodSnapPinPromise alloc] initWithFileType:UTTypePNG.identifier delegate:export];
    promise.sourceImage = export.image;
    promise.sourceScale = export.scale;
    promise.userInfo = export;
    NSPasteboard *board = [NSPasteboard pasteboardWithUniqueName];
    NSArray *types = [promise writableTypesForPasteboard:board];
    assert(types.count > 1 && [types containsObject:NSPasteboardTypePNG]);
    assert([promise writingOptionsForType:NSPasteboardTypePNG pasteboard:board] == NSPasteboardWritingPromised);
    NSData *png = [promise pasteboardPropertyListForType:NSPasteboardTypePNG];
    assert([NSBitmapImageRep imageRepWithData:png].pixelsWide == 680);
    NSString *name = [export filePromiseProvider:promise fileNameForType:UTTypePNG.identifier];
    NSURL *url = [NSURL fileURLWithPath:[NSTemporaryDirectory() stringByAppendingPathComponent:name]];
    [export filePromiseProvider:promise writePromiseToURL:url completionHandler:^(NSError *error){ assert(!error); }];
    assert([NSBitmapImageRep imageRepWithData:[NSData dataWithContentsOfURL:url]].pixelsHigh == 180);
    assert([NSFileManager.defaultManager removeItemAtURL:url error:nil]);
    [board releaseGlobally];
    puts("PNG and Finder file promise passed");
}

int main(int argc, const char **argv) { @autoreleasepool {
    if (argc==3 && !strcmp(argv[1],"--vision-worker") && !strcmp(argv[2],"--serve")) return bloodsnap_mac_vision_worker_serve();
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = CGBitmapContextCreate(NULL,680,180,8,0,space,(CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(space);
    CGContextSetGrayFillColor(ctx,1,1);
    CGContextFillRect(ctx,CGRectMake(0,0,680,180));
    CTLineRef text = bloodsnap_fx_line(@"Sample text for selection",[NSFont systemFontOfSize:42],NSColor.blackColor);
    CGContextSetTextPosition(ctx,36,72);
    CTLineDraw(text,ctx);
    CFRelease(text);
    CGImageRef image = CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    checkSelection(image);
    checkTransfer(image);
    NSHashTable *views = [NSHashTable weakObjectsHashTable];
    @autoreleasepool {
        for (int i=0;i<3;i++) {
            uint32_t pid=0;
            assert(bloodsnap_pin_show_cgimage_on_main(image,2,NAN,NAN,&pid)==BLOODSNAP_MAC_OK);
            BloodSnapPinPanel *pin = g_pins[@(pid)];
            [views addObject:pin.pinView];
            if (i<2) [pin.pinView performBarAction:7 modifiers:0];
            assert(pin.ignoresMouseEvents == (i<2));
            if (i==2) [pin.pinView performBarAction:7 modifiers:NSEventModifierFlagShift];
        }
        for (BloodSnapPinPanel *pin in g_pins.allValues) {
            assert(!pin.isClickThrough && !pin.ignoresMouseEvents && pin.alphaValue == 1);
            [pin closePinAndNotify];
        }
        CGImageRelease(image);
        [CATransaction flush];
    }
    bloodsnap_mac_pump_events(10);
    assert(!views.allObjects.count && !g_pins.count);
    puts("Multiple pin recovery and release passed");
    return 0;
} }
