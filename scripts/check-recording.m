// Standalone AVFoundation check. No screen capture or live microphone.
#import "../mac/mac_recording.m"
#import "../mac/mac_longshot.m"
#include <assert.h>

int32_t bloodsnap_mac_show_toast(const uint8_t *, uint64_t, const uint8_t *, uint64_t, uint32_t) { abort(); }
static int trimClosed;
static uint32_t hudEvent;
static int64_t hudArgs[4];
int32_t bloodsnap_mac_event_push(uint32_t kind, int64_t x, int64_t y, int64_t fps, int64_t sound, uint64_t, uint64_t) {
    if (kind != BLOODSNAP_EVENT_REC_TRIM_CLOSED) {
        assert(g_rec_hud && (kind==BLOODSNAP_EVENT_REC_BEGIN || kind==BLOODSNAP_EVENT_REC_PAUSE_TOGGLE ||
                             kind==BLOODSNAP_EVENT_REC_STOP || kind==BLOODSNAP_EVENT_REC_CANCEL));
        hudEvent=kind; hudArgs[0]=x; hudArgs[1]=y; hudArgs[2]=fps; hudArgs[3]=sound;
        return BLOODSNAP_MAC_OK;
    }
    trimClosed++;
    return BLOODSNAP_MAC_OK;
}
int32_t bloodsnap_mac_event_push_bytes(uint32_t, int64_t, int64_t, int64_t, int64_t, const uint8_t *, uint64_t) { abort(); }
int32_t bloodsnap_mac_buf_store_bytes(const void *data, uint64_t length, uint64_t *token, uint64_t *size) {
    assert(data && length); *token = 1; *size = length; return BLOODSNAP_MAC_OK;
}

static void checkLongshotExport(void) {
    enum { width = 541, height = 401, up = 177, down = 330, before = 108, after = 99,
           stride = width * 4, frame = stride * height, length = up + height + down - before - after };
    uint8_t *doc = malloc(stride * (up + height + down));
    for (int y = 0; y < up + height + down; ++y) for (int x = 0; x < width; ++x) {
        uint8_t *p = doc + y * stride + x * 4;
        p[0] = x; p[1] = y; p[2] = x * 11 + y * 7; p[3] = 255;
    }
    for (int horizontal = 0; horizontal < 2; ++horizontal) {
        const uint8_t *middle = doc + (up + height / 2) * stride;
        const uint8_t *high = doc + (up + down) * stride;
        assert(!bloodsnap_mac_longshot_append(doc + height / 2 * stride, up * stride, doc, frame, 1, width, -up, horizontal));
        assert(!bloodsnap_mac_longshot_append(doc, down * stride, high, frame, 2, width, down, horizontal));
        uint8_t *restored = malloc(frame);
        assert(!bloodsnap_mac_longshot_pop(restored, frame) && !memcmp(restored, high, frame));
        free(restored);
        assert(!bloodsnap_mac_longshot_append(middle, down * stride, high, frame, 1, width, down, horizontal));
        LSSelection selection = {doc, high, width, height, up, down, before, length, horizontal};
        int step = 2, sw = (width + 1) / 2, sh = (length + 1) / 2;
        uint8_t *preview = malloc(sw * sh * 4);
        assert(ls_sample(&selection, step, preview));
        for (int y = 0; y < sh; ++y) for (int x = 0; x < sw; ++x)
            assert(!memcmp(preview + (horizontal ? x * sh + y : y * sw + x) * 4,
                           doc + (before + y * step) * stride + x * step * 4, 4));
        free(preview);
        FILE *png = tmpfile();
        int saved = dup(STDOUT_FILENO);
        assert(png && saved >= 0 && dup2(fileno(png), STDOUT_FILENO) >= 0);
        assert(!bloodsnap_mac_longshot_render(doc, frame, high, frame, width, height, -up, down,
                                         before, after, horizontal, 2.0, 0, NULL, 0));
        assert(dup2(saved, STDOUT_FILENO) >= 0);
        close(saved);
        bloodsnap_mac_longshot_store_close();
        rewind(png);
        NSData *data = [[[NSFileHandle alloc] initWithFileDescriptor:fileno(png) closeOnDealloc:NO] readDataToEndOfFile];
        fclose(png);
        CGImageSourceRef src = CGImageSourceCreateWithData((__bridge CFDataRef)data, NULL);
        assert(src);
        NSDictionary *props = CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(src, 0, NULL));
        assert(fabs([props[(id)kCGImagePropertyDPIWidth] doubleValue] - 144) < 0.1);
        CGImageRef image = CGImageSourceCreateImageAtIndex(src, 0, NULL);
        size_t w = horizontal ? length : width, h = horizontal ? width : length;
        assert(image && CGImageGetWidth(image) == w && CGImageGetHeight(image) == h);
        CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGContextRef ctx = CGBitmapContextCreate(NULL, w, h, 8, w * 4, cs, (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
        CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), image);
        uint8_t *pixels = CGBitmapContextGetData(ctx);
        for (int y = 0; y < length; ++y) for (int x = 0; x < width; ++x)
            assert(!memcmp(pixels + (horizontal ? x * length + y : y * width + x) * 4,
                           doc + (before + y) * stride + x * 4, 4));
        CGContextRelease(ctx); CGColorSpaceRelease(cs); CGImageRelease(image); CFRelease(src);
    }
    free(doc);
}

#define PATH_ARGS(path) (const uint8_t *)path.fileSystemRepresentation, strlen(path.fileSystemRepresentation)
static void checkTrim(NSString *path) {
    [NSApplication sharedApplication];
    __weak BloodSnapTrimWindowController *released;
    @autoreleasepool {
        assert(bloodsnap_mac_rec_trim_show(PATH_ARGS(path)) == BLOODSNAP_MAC_OK);
        BloodSnapTrimWindowController *trim = g_trim_ctrl;
        released = trim;
        NSView *content = trim.window.contentView;
        for (NSValue *size in @[[NSValue valueWithSize:NSMakeSize(951,601)], [NSValue valueWithSize:trim.window.contentMinSize]]) {
            trim.window.appearance = [NSAppearance appearanceNamed:size.sizeValue.width > 900 ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
            [trim.window setContentSize:size.sizeValue];
            [content layoutSubtreeIfNeeded];
            CGFloat width = NSWidth(content.bounds);
            NSRect left = trim.startSlider.frame, right = trim.endSlider.frame;
            assert(NSMinX(left) == 16 && NSMaxX(right) == width-16);
            assert(NSMinX(right)-NSMaxX(left) == 28 && fabs(NSWidth(left)-NSWidth(right)) <= 1);
            BOOL video = NO, gif = NO, mp4 = NO;
            for (NSView *view in content.subviews) {
                if ([view isKindOfClass:NSButton.class]) {
                    SEL action = ((NSButton *)view).action;
                    if (action == @selector(onExportGIF:)) gif = NSMaxX(view.frame) == width-16;
                    if (action == @selector(onExportMP4:)) mp4 = NSMinX(view.frame) > NSMaxX(trim.rangeLabel.frame);
                }
                for (CALayer *layer in view.layer.sublayers) if ([layer isKindOfClass:AVPlayerLayer.class]) {
                    [view.layer layoutIfNeeded];
                    video = CGRectEqualToRect(layer.frame,view.bounds) && NSWidth(view.frame) == width-32 && NSMaxY(view.frame) == NSHeight(content.bounds)-16;
                }
            }
            assert(video && gif && mp4);
            assert(NSMaxX(trim.timeline.frame) == width-16 && NSMinX(trim.endField.frame) == NSMinX(right)+100);
            assert(!NSIntersectsRect(trim.timeline.frame,trim.endField.frame));
        }
        trim.startField.doubleValue = 121;
        [trim editTime:trim.startField];
        trim.endField.doubleValue = 125;
        [trim editTime:trim.endField];
        trim.timeline.doubleValue = 122;
        [trim scrub:trim.timeline];
        [trim.speed selectItemWithTag:200];
        [trim changeSpeed:trim.speed];
        assert([trim.rangeLabel.stringValue containsString:@"00:02:02.000"] && [trim.rangeLabel.stringValue hasSuffix:@"2.00 s"]);
        assert(fabs(CMTimeGetSeconds(trim.player.currentItem.forwardPlaybackEndTime)-125) < 0.001);
        NSString *preview = [path.stringByDeletingLastPathComponent stringByAppendingPathComponent:@"preview.gif"];
        assert(!bloodsnap_mac_rec_export_clip(PATH_ARGS(path), PATH_ARGS(preview),121,125,2,0,0,0,0,1));
        [trim.window close];
        assert(trimClosed == 1 && !trim.player.currentItem);
    }
    assert(!released);
}
static double duration(NSString *path) {
    AVURLAsset *asset = [AVURLAsset URLAssetWithURL:[NSURL fileURLWithPath:path] options:nil];
    return CMTimeGetSeconds(asset.duration);
}

#import "check-recording-media.h"

static void checkSampler(void) {
    CVPixelBufferRef pb;
    assert(CVPixelBufferCreate(NULL, 72, 40, kCVPixelFormatType_32BGRA, NULL, &pb) == kCVReturnSuccess);
    CVPixelBufferLockBaseAddress(pb, 0);
    for (size_t y = 0; y < 40; y++) {
        uint8_t *row = (uint8_t *)CVPixelBufferGetBaseAddress(pb) + y * CVPixelBufferGetBytesPerRow(pb);
        for (size_t x = 0; x < 72; x++) { row[x*4+2] = x; row[x*4] = y; }
    }
    CVPixelBufferUnlockBaseAddress(pb, 0);
    CMVideoFormatDescriptionRef desc;
    assert(CMVideoFormatDescriptionCreateForImageBuffer(NULL, pb, &desc) == noErr);
    CMSampleBufferRef sample;
    CMSampleTimingInfo t = {CMTimeMake(1,30), kCMTimeZero, kCMTimeInvalid};
    assert(CMSampleBufferCreateReadyWithImageBuffer(NULL, pb, desc, &t, &sample) == noErr);
    NSArray *attachments = (__bridge NSArray *)CMSampleBufferGetSampleAttachmentsArray(sample, true);
    attachments.firstObject[SCStreamFrameInfoStatus] = @(SCFrameStatusComplete);
    for (int i = 0; i < 24; i++) {
        __weak BloodSnapLongShotSampler *sampler;
        __weak BloodSnapLiveRecorder *recorder;
        @autoreleasepool {
            g_ls_sampler = [[BloodSnapLongShotSampler alloc] initWithWidth:72 height:40];
            sampler = g_ls_sampler;
            g_ls_sampler->_horizontal = i%2;
            [g_ls_sampler stream:(id)NSNull.null didOutputSampleBuffer:sample ofType:SCStreamOutputTypeScreen];
            assert(g_ls_sampler->_seq == 1);
            for (size_t y = 0; y < 40; y++) for (size_t x = 0; x < 72; x++) {
                const uint8_t *pixel = g_ls_sampler->_latestRGBA + (i%2 ? x*40+y : y*72+x)*4;
                assert(pixel[0] == x && pixel[2] == y && pixel[3] == 255);
            }
            bloodsnap_mac_longshot_stream_stop();
            g_recorder = [BloodSnapLiveRecorder new];
            recorder = g_recorder;
            bloodsnap_mac_rec_cancel_live();
        }
        assert(!sampler && !recorder);
    }
    CFRelease(sample); CFRelease(desc); CVPixelBufferRelease(pb);
}

static void checkInk(void) {
    for (BloodSnapInkTool tool = InkPen; tool <= InkSpotlight; tool++) @autoreleasepool {
        NSBitmapImageRep *bmp = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL pixelsWide:128 pixelsHigh:96 bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:512 bitsPerPixel:32];
        [NSGraphicsContext saveGraphicsState];
        NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithBitmapImageRep:bmp];
        NSRect area = NSMakeRect(0,0,128,96);
        NSRectFillUsingOperation(area, NSCompositingOperationClear);
        BloodSnapInkStroke *stroke = [BloodSnapInkStroke new];
        stroke.tool = tool;
        stroke.start = NSMakePoint(24,24);
        stroke.end = NSMakePoint(80,70);
        stroke.label = @"1";
        stroke.path = NSBezierPath.bezierPath;
        [stroke.path moveToPoint:stroke.start];
        [stroke.path lineToPoint:stroke.end];
        [stroke paint:area opacity:1];
        [NSGraphicsContext restoreGraphicsState];
        int count = 0;
        for (int i = 0; i < 128*96; ++i) if (bmp.bitmapData[4*i+3]) count++;
        assert(count > 0 && count < 128*96);
    }
}

#import "check-recording-hud.h"

int main(void) {
    @autoreleasepool {
        checkSampler();
        checkLongshotExport();
        checkInk();
        checkRecordingHUD();
        NSString *dir = [NSTemporaryDirectory() stringByAppendingPathComponent:NSUUID.UUID.UUIDString];
        NSFileManager *files = NSFileManager.defaultManager;
        assert([files createDirectoryAtPath:dir withIntermediateDirectories:NO attributes:nil error:NULL]);
        if (getenv("BLOODSNAP_INK_STRESS")) checkLargeInk(dir);
        if (getenv("BLOODSNAP_GIF_STRESS")) checkLargeGIF(dir);
        checkSyntheticSession(dir, NO);
        if (getenv("BLOODSNAP_RECORDING_STRESS")) checkSyntheticSession(dir, YES);
        NSString *source = [dir stringByAppendingPathComponent:@"source.mp4"];
        NSString *clip = [dir stringByAppendingPathComponent:@"clip.mp4"];
        NSString *gif = [dir stringByAppendingPathComponent:@"clip.gif"];
        static uint8_t frames[128][48][64][4];
        for (int i = 0; i < 128; i++) memset(frames[i], i, sizeof(frames[i]));
        assert(bloodsnap_mac_rec_encode_mp4_frames((uint8_t *)frames, sizeof(frames), 64, 48, 128, 1, PATH_ARGS(source)) == BLOODSNAP_MAC_OK);
        assert(duration(source) > 125);
        checkTrim(source);
        assert(bloodsnap_mac_rec_export_clip(PATH_ARGS(source), PATH_ARGS(clip), 121, 125, 2, 0,0,0,0,0) == BLOODSNAP_MAC_OK);
        assert(fabs(duration(clip) - 2) < 0.05);
        NSData *original = [NSData dataWithContentsOfFile:clip];
        assert(bloodsnap_mac_rec_export_clip(PATH_ARGS(source), PATH_ARGS(clip), 124, 121, 1, 0,0,0,0,0) != BLOODSNAP_MAC_OK);
        assert(bloodsnap_mac_rec_export_clip(PATH_ARGS(source), PATH_ARGS(clip), 121, 125, 1, 0,0,0,0,1) != BLOODSNAP_MAC_OK);
        assert([original isEqual:[NSData dataWithContentsOfFile:clip]]);
        assert(bloodsnap_mac_rec_export_clip(PATH_ARGS(source), PATH_ARGS(gif), 121, 125, 2, 0,0,0,0,1) == BLOODSNAP_MAC_OK);
        CGImageSourceRef images = CGImageSourceCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:gif],NULL);
        assert(images && CGImageSourceGetCount(images) == 24);
        double time = 0;
        for (size_t i = 0; i < CGImageSourceGetCount(images); ++i) {
            NSDictionary *props = CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(images, i, NULL));
            time += [props[(id)kCGImagePropertyGIFDictionary][(id)kCGImagePropertyGIFUnclampedDelayTime] doubleValue];
        }
        assert(fabs(time - 2) < 0.01);
        printf("source %.3fs, MP4 %.3fs, GIF %.3fs, %zu frames\n",duration(source),duration(clip),time,CGImageSourceGetCount(images));
        CFRelease(images);
        assert([files removeItemAtPath:dir error:NULL]);
    }
}
