// Use two generated codes, no screen capture, network or general pasteboard.
#import "../mac/mac_vision_net.m"
#import <CoreImage/CoreImage.h>
#include <assert.h>

static void drawCode(CGContextRef ctx, NSString *text, NSInteger x) {
    CIFilter *generator = [CIFilter filterWithName:@"CIQRCodeGenerator"];
    [generator setValue:[text dataUsingEncoding:NSUTF8StringEncoding] forKey:@"inputMessage"];
    CIImage *output = generator.outputImage;
    CGImageRef image = [[CIContext context] createCGImage:output fromRect:output.extent];
    CGContextDrawImage(ctx,CGRectMake(x,64,288,288),image);
    CGImageRelease(image);
}
int main(void) { @autoreleasepool {
    [NSApplication sharedApplication];
    CGColorSpaceRef color = CGColorSpaceCreateDeviceRGB();
    CGContextRef ctx = CGBitmapContextCreate(NULL,832,416,8,832*4,color,(CGBitmapInfo)kCGImageAlphaNoneSkipLast);
    CGColorSpaceRelease(color);
    CGContextSetInterpolationQuality(ctx,kCGInterpolationNone);
    CGContextSetRGBFillColor(ctx,1,1,1,1);
    CGContextFillRect(ctx,CGRectMake(0,0,832,416));
    drawCode(ctx,@"https://example.invalid/hello",64);
    drawCode(ctx,@"WIFI:T:WPA;S:Test\\;Network;P:demo\\;value;;",480);
    uint64_t token=0,n=0;
    assert(bloodsnap_mac_vision_ocr_rgba(CGBitmapContextGetData(ctx),832*416*4,832,416,0,&token,&n)==BLOODSNAP_MAC_OK);
    CGContextRelease(ctx);
    NSMutableData *data = [NSMutableData dataWithLength:n];
    assert(bloodsnap_mac_buf_copy(token,data.mutableBytes,n)==n);
    bloodsnap_mac_buf_free(token);
    NSArray *codes = bloodsnap_qr_parse([[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding]);
    assert(codes.count == 2);
    bloodsnap_qr_present(codes,NSScreen.mainScreen.visibleFrame);
    assert(bloodsnap_code_panels.count == 2 && !NSIntersectsRect(bloodsnap_code_panels[0].frame,bloodsnap_code_panels[1].frame));
    BOOL sawURL = NO, sawWiFi = NO;
    NSPasteboard *pb = NSPasteboard.pasteboardWithUniqueName;
    for (BloodSnapCodePanel *panel in bloodsnap_code_panels) {
        BloodSnapCodeAction *code = panel.code;
        if (code.network) {
            sawWiFi = YES;
            assert([code.network isEqual:@"Test;Network"] && ![code.label containsString:@"demo"]);
            assert(NSMidX(code.box) > .5);
            [panel writeValue:code.value to:pb sender:[NSButton new]];
            assert([[pb stringForType:NSPasteboardTypeString] isEqual:@"demo;value"]);
            assert([pb.types containsObject:@"org.nspasteboard.ConcealedType"]);
        } else {
            sawURL = YES;
            assert(NSMidX(code.box) < .5 && [code.url.host isEqual:@"example.invalid"]);
        }
    }
    [pb releaseGlobally];
    assert(sawURL && sawWiFi);
    assert(!bloodsnap_qr_parse(@"BARCODE\tQR\tfile:///demo").firstObject.url);
    bloodsnap_qr_dismiss();
    assert(!bloodsnap_code_timeout && !bloodsnap_code_panels.count);
    puts("Multi-code Vision, position, link, Wi-Fi actions and dismissal passed");
    return 0;
} }
