/* Screen recording subsystem for MySs (ARC only):
 * - SCStream + AVAssetWriter zero-copy H.264/AAC (60_000 timescale) + AVCaptureSession mic
 * - Post-recording AVAssetReaderAudioMixOutput dual-track mixdown
 * - Disk-spooled LZ4 GIF recorder + binary GIF89a SparseGIF patcher
 * - AVMutableComposition / AVMutableVideoComposition / AVAssetExportSession trim/crop/speed/MP4->GIF
 * - Click-through recording border HUD, countdown, control bar, RecordingTrimWindow (AVPlayerLayer)
 * - Crash-recovery directory helper (`~/Library/Application Support/MySs/Recovered Recordings`)
 */
#include "bridge.h"
#include "bridge_recording.h"

#import <AVFoundation/AVFoundation.h>
#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreText/CoreText.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <QuartzCore/QuartzCore.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#if !__has_feature(objc_arc)
#error "mac_recording.m must be compiled with -fobjc-arc"
#endif

static NSString *rec_copy_utf8(const uint8_t *ptr, uint64_t len) {
    if (ptr == NULL || len == 0u || len > MYSS_MAC_MAX_TEXT_BYTES) {
        return nil;
    }
    if (memchr(ptr, 0, (size_t)len) != NULL) {
        return nil;
    }
    return [[NSString alloc] initWithBytes:ptr length:(NSUInteger)len encoding:NSUTF8StringEncoding];
}

/* ---- Recovered Recordings directory ---- */

static NSString *rec_recovered_directory_path(void) {
    NSArray<NSString *> *paths = NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES);
    NSString *base = paths.firstObject ?: NSTemporaryDirectory();
    NSString *dir = [[base stringByAppendingPathComponent:@"MySs"] stringByAppendingPathComponent:@"Recovered Recordings"];
    [[NSFileManager defaultManager] createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];
    return dir;
}

int32_t myss_mac_rec_recovered_dir(uint64_t *out_token, uint64_t *out_len) {
    @autoreleasepool {
        if (out_token == NULL || out_len == NULL) {
            return MYSS_MAC_ERR_INVALID_ARG;
        }
        NSString *dir = rec_recovered_directory_path();
        NSData *utf8 = [dir dataUsingEncoding:NSUTF8StringEncoding];
        return myss_mac_buf_store_bytes(utf8.bytes, (uint64_t)utf8.length, out_token, out_len);
    }
}

/* ---- SparseGIF: 512-slot 255-color palette table + changed-rect diff + GIF89a binary patcher ---- */

typedef struct {
    uint32_t slots[512];
    int count;
} myss_palette_table_t;

static bool myss_palette_insert(myss_palette_table_t *t, uint32_t color) {
    uint32_t idx = ((color * 2654435761u) >> 23u) & 511u;
    for (;;) {
        uint32_t ex = t->slots[idx];
        if (ex == color) return true;
        if (ex == 0u) {
            if (t->count >= 255) return false;
            t->slots[idx] = color;
            t->count += 1;
            return true;
        }
        idx = (idx + 1u) & 511u;
    }
}

static bool myss_sparse_gif_accepts(
    const uint8_t *rgba,
    uint32_t width,
    int rx, int ry, int rw, int rh,
    myss_palette_table_t *pal
) {
    uint32_t last = 0u;
    bool hasLast = false;
    for (int y = ry; y < ry + rh; y++) {
        for (int x = rx; x < rx + rw; x++) {
            size_t off = ((size_t)y * (size_t)width + (size_t)x) * 4u;
            if (rgba[off + 3u] != 255u) return false;
            uint32_t c;
            memcpy(&c, rgba + off, 4u);
            if (hasLast && c == last) continue;
            if (!myss_palette_insert(pal, c)) return false;
            last = c;
            hasLast = true;
        }
    }
    return true;
}

static CGRect myss_sparse_gif_diff(
    const uint8_t *curr,
    const uint8_t *prev,
    uint32_t w,
    uint32_t h
) {
    int left = (int)w, right = -1, top = (int)h, bottom = -1;
    size_t rowBytes = (size_t)w * 4u;
    for (int y = 0; y < (int)h; y++) {
        size_t row = (size_t)y * rowBytes;
        if (memcmp(curr + row, prev + row, rowBytes) == 0) continue;
        int x = 0;
        while (x < left) {
            uint32_t a, b;
            memcpy(&a, curr + row + (size_t)x * 4u, 4u);
            memcpy(&b, prev + row + (size_t)x * 4u, 4u);
            if (a != b) break;
            x++;
        }
        left = x;
        x = (int)w - 1;
        while (x > right) {
            uint32_t a, b;
            memcpy(&a, curr + row + (size_t)x * 4u, 4u);
            memcpy(&b, prev + row + (size_t)x * 4u, 4u);
            if (a != b) break;
            x--;
        }
        right = x;
        if (y < top) top = y;
        bottom = y;
    }
    if (right < 0) return CGRectMake(0, 0, 1, 1);
    return CGRectMake(left, top, right - left + 1, bottom - top + 1);
}

static size_t myss_gif_table_bytes(uint8_t flags) {
    return (flags & 0x80u) == 0u ? 0u : (size_t)(3u << ((flags & 7u) + 1u));
}

/* Binary-patches ImageIO GIF89a output in place: sets Image Descriptor (x,y)
 * and Graphic Control Extension disposal=1 (keep canvas) for SparseGIF frames. */
static bool myss_gif_patch_positions(NSMutableData *data, const CGRect *regions, size_t regionCount) {
    size_t count = data.length;
    if (count < 13u) return false;
    uint8_t *b = (uint8_t *)data.mutableBytes;
    if (b[0] != 0x47u || b[1] != 0x49u || b[2] != 0x46u) return false; /* "GIF" */
    size_t offset = 13u + myss_gif_table_bytes(b[10]);
    size_t frameIdx = 0u;
    ssize_t ctrlOffset = -1;

    while (offset < count) {
        uint8_t tag = b[offset];
        if (tag == 0x3Bu) {
            if (frameIdx == regionCount && offset == count - 1u) {
                /* GCE (0x21 0xF9) extensions require GIF89a header version per spec */
                b[3] = '8'; b[4] = '9'; b[5] = 'a';
                return true;
            }
            return false;
        } else if (tag == 0x21u) {
            if (offset + 2u >= count) return false;
            if (b[offset + 1u] == 0xF9u) {
                if (b[offset + 2u] != 4u || offset + 7u >= count) return false;
                ctrlOffset = (ssize_t)(offset + 3u);
            }
            offset += 2u;
        } else if (tag == 0x2Cu) {
            if (offset + 10u >= count || frameIdx >= regionCount || ctrlOffset < 0) return false;
            CGRect r = regions[frameIdx];
            int rw = (int)llround(r.size.width);
            int rh = (int)llround(r.size.height);
            int ox = (int)b[offset + 1u] | ((int)b[offset + 2u] << 8);
            int oy = (int)b[offset + 3u] | ((int)b[offset + 4u] << 8);
            int ow = (int)b[offset + 5u] | ((int)b[offset + 6u] << 8);
            int oh = (int)b[offset + 7u] | ((int)b[offset + 8u] << 8);
            if (ox != 0 || oy != 0 || ow != rw || oh != rh) return false;
            uint16_t rx = (uint16_t)llround(r.origin.x);
            uint16_t ry = (uint16_t)llround(r.origin.y);
            b[offset + 1u] = (uint8_t)(rx & 0xFFu);
            b[offset + 2u] = (uint8_t)((rx >> 8u) & 0xFFu);
            b[offset + 3u] = (uint8_t)(ry & 0xFFu);
            b[offset + 4u] = (uint8_t)((ry >> 8u) & 0xFFu);
            b[ctrlOffset] = (uint8_t)((b[ctrlOffset] & ~0x1Cu) | 0x04u); /* disposal = 1 */
            frameIdx += 1u;
            ctrlOffset = -1;
            offset += 11u + myss_gif_table_bytes(b[offset + 9u]);
        } else {
            return false;
        }
        while (offset < count && b[offset] != 0u) {
            offset += 1u + (size_t)b[offset];
        }
        if (offset >= count) return false;
        offset += 1u;
    }
    return false;
}

static CGImageRef myss_make_cgimage_from_rgba(const uint8_t *rgba, uint32_t w, uint32_t h) {
    size_t total = (size_t)w * (size_t)h * 4u;
    NSData *d = [NSData dataWithBytes:rgba length:total];
    CGDataProviderRef prov = CGDataProviderCreateWithCFData((__bridge CFDataRef)d);
    if (prov == NULL) return NULL;
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGImageRef cg = CGImageCreate(
        w, h, 8, 32, (size_t)w * 4u, cs,
        (CGBitmapInfo)(kCGBitmapByteOrder32Big | kCGImageAlphaLast),
        prov, NULL, false, kCGRenderingIntentDefault
    );
    CGColorSpaceRelease(cs);
    CGDataProviderRelease(prov);
    return cg;
}

/* Encodes RGBA frames using SparseGIF when <=255 opaque colors, otherwise full-frame ImageIO GIF. */
static NSData *myss_encode_gif_from_frames(
    const uint8_t *frames_rgba,
    uint32_t width,
    uint32_t height,
    uint32_t frame_count,
    double delay_sec
) {
    if (frames_rgba == NULL || width == 0u || height == 0u || frame_count == 0u) {
        return nil;
    }
    size_t frameBytes = (size_t)width * (size_t)height * 4u;
    NSDictionary *gifFileProps = @{
        (__bridge NSString *)kCGImagePropertyGIFDictionary: @{
            (__bridge NSString *)kCGImagePropertyGIFLoopCount: @0,
            (__bridge NSString *)kCGImagePropertyGIFHasGlobalColorMap: @NO,
        }
    };
    NSDictionary *frameProps = @{
        (__bridge NSString *)kCGImagePropertyGIFDictionary: @{
            (__bridge NSString *)kCGImagePropertyGIFUnclampedDelayTime: @(delay_sec),
            (__bridge NSString *)kCGImagePropertyGIFDelayTime: @(delay_sec),
        }
    };

    /* Attempt SparseGIF first */
    NSMutableData *sparseOut = [NSMutableData data];
    CGImageDestinationRef sparseDest = CGImageDestinationCreateWithData(
        (__bridge CFMutableDataRef)sparseOut,
        (__bridge CFStringRef)UTTypeGIF.identifier,
        (size_t)frame_count,
        NULL
    );
    if (sparseDest != NULL) {
        CGImageDestinationSetProperties(sparseDest, (__bridge CFDictionaryRef)gifFileProps);
        myss_palette_table_t pal;
        memset(&pal, 0, sizeof(pal));
        CGRect *regions = (CGRect *)calloc((size_t)frame_count, sizeof(CGRect));
        bool sparseOk = (regions != NULL);

        for (uint32_t i = 0; sparseOk && i < frame_count; i++) {
            @autoreleasepool {
                const uint8_t *cur = frames_rgba + (size_t)i * frameBytes;
                CGRect r = (i == 0u)
                    ? CGRectMake(0, 0, width, height)
                    : myss_sparse_gif_diff(cur, frames_rgba + (size_t)(i - 1u) * frameBytes, width, height);
                if (!myss_sparse_gif_accepts(cur, width, (int)r.origin.x, (int)r.origin.y, (int)r.size.width, (int)r.size.height, &pal)) {
                    sparseOk = false;
                    break;
                }
                CGImageRef full = myss_make_cgimage_from_rgba(cur, width, height);
                CGImageRef patch = (full != NULL) ? CGImageCreateWithImageInRect(full, r) : NULL;
                if (full != NULL) CGImageRelease(full);
                if (patch == NULL) {
                    sparseOk = false;
                    break;
                }
                CGImageDestinationAddImage(sparseDest, patch, (__bridge CFDictionaryRef)frameProps);
                CGImageRelease(patch);
                regions[i] = r;
            }
        }
        if (sparseOk && CGImageDestinationFinalize(sparseDest)) {
            if (myss_gif_patch_positions(sparseOut, regions, (size_t)frame_count)) {
                free(regions);
                CFRelease(sparseDest);
                return sparseOut;
            }
        }
        free(regions);
        CFRelease(sparseDest);
    }

    /* Fallback: full-frame ImageIO GIF */
    NSMutableData *fullOut = [NSMutableData data];
    CGImageDestinationRef fullDest = CGImageDestinationCreateWithData(
        (__bridge CFMutableDataRef)fullOut,
        (__bridge CFStringRef)UTTypeGIF.identifier,
        (size_t)frame_count,
        NULL
    );
    if (fullDest == NULL) return nil;
    CGImageDestinationSetProperties(fullDest, (__bridge CFDictionaryRef)gifFileProps);
    for (uint32_t i = 0; i < frame_count; i++) {
        @autoreleasepool {
            const uint8_t *cur = frames_rgba + (size_t)i * frameBytes;
            CGImageRef img = myss_make_cgimage_from_rgba(cur, width, height);
            if (img != NULL) {
                CGImageDestinationAddImage(fullDest, img, (__bridge CFDictionaryRef)frameProps);
                CGImageRelease(img);
            }
        }
    }
    bool ok = CGImageDestinationFinalize(fullDest);
    CFRelease(fullDest);
    return ok ? fullOut : nil;
}

int32_t myss_mac_rec_encode_sparse_gif(
    const uint8_t *frames_rgba,
    uint64_t frames_len,
    uint32_t width,
    uint32_t height,
    uint32_t frame_count,
    uint32_t delay_cs,
    uint64_t *out_token,
    uint64_t *out_len
) {
    @autoreleasepool {
        if (frames_rgba == NULL || out_token == NULL || out_len == NULL || width == 0u || height == 0u || frame_count == 0u) {
            return MYSS_MAC_ERR_INVALID_ARG;
        }
        uint64_t expected = (uint64_t)width * (uint64_t)height * 4u * (uint64_t)frame_count;
        if (expected > MYSS_MAC_MAX_BUF_BYTES || frames_len < expected) {
            return MYSS_MAC_ERR_INVALID_ARG;
        }
        double delaySec = (delay_cs < 2u) ? 0.02 : ((double)delay_cs / 100.0);
        NSData *gif = myss_encode_gif_from_frames(frames_rgba, width, height, frame_count, delaySec);
        if (gif == nil || gif.length == 0) {
            return MYSS_MAC_ERR_FAILED;
        }
        return myss_mac_buf_store_bytes(gif.bytes, (uint64_t)gif.length, out_token, out_len);
    }
}

/* ---- Headless H.264 MP4 Encoder (`AVAssetWriter`, `60_000` timescale) ---- */

static CVPixelBufferRef myss_alloc_bgra_pixelbuffer(CVPixelBufferPoolRef pool, const uint8_t *rgba, uint32_t w, uint32_t h) {
    CVPixelBufferRef pb = NULL;
    CVReturn cr = (pool != NULL)
        ? CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, pool, &pb)
        : CVPixelBufferCreate(kCFAllocatorDefault, w, h, kCVPixelFormatType_32BGRA, NULL, &pb);
    if (cr != kCVReturnSuccess || pb == NULL) {
        return NULL;
    }
    if (CVPixelBufferLockBaseAddress(pb, 0) != kCVReturnSuccess) {
        CVPixelBufferRelease(pb);
        return NULL;
    }
    uint8_t *dst = (uint8_t *)CVPixelBufferGetBaseAddress(pb);
    size_t dstBpr = CVPixelBufferGetBytesPerRow(pb);
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t *sr = rgba + (size_t)y * (size_t)w * 4u;
        uint8_t *dr = dst + (size_t)y * dstBpr;
        for (uint32_t x = 0; x < w; x++) {
            size_t o = (size_t)x * 4u;
            dr[o]     = sr[o + 2u];
            dr[o + 1] = sr[o + 1u];
            dr[o + 2] = sr[o];
            dr[o + 3] = sr[o + 3u];
        }
    }
    CVPixelBufferUnlockBaseAddress(pb, 0);
    return pb;
}

int32_t myss_mac_rec_encode_mp4_frames(
    const uint8_t *frames_rgba,
    uint64_t frames_len,
    uint32_t width,
    uint32_t height,
    uint32_t frame_count,
    uint32_t fps,
    const uint8_t *out_path,
    uint64_t out_path_len
) {
    @autoreleasepool {
        NSString *path = rec_copy_utf8(out_path, out_path_len);
        if (frames_rgba == NULL || path == nil || width < 16u || height < 16u || frame_count == 0u) {
            return MYSS_MAC_ERR_INVALID_ARG;
        }
        uint32_t evenW = width & ~1u;
        uint32_t evenH = height & ~1u;
        uint64_t expected = (uint64_t)width * (uint64_t)height * 4u * (uint64_t)frame_count;
        if (expected > MYSS_MAC_MAX_BUF_BYTES || frames_len < expected || evenW < 16u || evenH < 16u) {
            return MYSS_MAC_ERR_INVALID_ARG;
        }

        NSURL *url = [NSURL fileURLWithPath:path];
        [[NSFileManager defaultManager] removeItemAtURL:url error:nil];

        NSError *err = nil;
        AVAssetWriter *writer = [AVAssetWriter assetWriterWithURL:url fileType:AVFileTypeMPEG4 error:&err];
        if (writer == nil || err != nil) {
            return MYSS_MAC_ERR_FAILED;
        }

        uint32_t clampedFps = (fps < 1u) ? 30u : ((fps > 120u) ? 120u : fps);
        NSDictionary *videoSettings = @{
            AVVideoCodecKey: AVVideoCodecTypeH264,
            AVVideoWidthKey: @(evenW),
            AVVideoHeightKey: @(evenH),
            AVVideoCompressionPropertiesKey: @{
                AVVideoAverageBitRateKey: @(MAX(800000, (int)evenW * (int)evenH * 4)),
                AVVideoExpectedSourceFrameRateKey: @(clampedFps),
                AVVideoProfileLevelKey: AVVideoProfileLevelH264HighAutoLevel,
            },
        };
        AVAssetWriterInput *input = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo outputSettings:videoSettings];
        input.expectsMediaDataInRealTime = NO;

        NSDictionary *bufAttrs = @{
            (__bridge NSString *)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_32BGRA),
            (__bridge NSString *)kCVPixelBufferWidthKey: @(evenW),
            (__bridge NSString *)kCVPixelBufferHeightKey: @(evenH),
        };
        AVAssetWriterInputPixelBufferAdaptor *adaptor = [AVAssetWriterInputPixelBufferAdaptor
            assetWriterInputPixelBufferAdaptorWithAssetWriterInput:input
                                       sourcePixelBufferAttributes:bufAttrs];
        if (![writer canAddInput:input]) {
            return MYSS_MAC_ERR_FAILED;
        }
        [writer addInput:input];
        if (![writer startWriting]) {
            return MYSS_MAC_ERR_FAILED;
        }
        [writer startSessionAtSourceTime:kCMTimeZero];

        int64_t stepTicks = 60000LL / (int64_t)clampedFps;
        size_t frameBytes = (size_t)width * (size_t)height * 4u;
        for (uint32_t i = 0; i < frame_count; i++) {
            int spin = 0;
            while (!input.isReadyForMoreMediaData && spin < 200) {
                usleep(2000);
                spin++;
            }
            if (!input.isReadyForMoreMediaData) break;
            const uint8_t *cur = frames_rgba + (size_t)i * frameBytes;
            CVPixelBufferRef pb = myss_alloc_bgra_pixelbuffer(adaptor.pixelBufferPool, cur, evenW, evenH);
            if (pb == NULL) {
                [writer cancelWriting];
                return MYSS_MAC_ERR_FAILED;
            }
            CMTime pts = CMTimeMake((int64_t)i * stepTicks, 60000);
            BOOL ok = [adaptor appendPixelBuffer:pb withPresentationTime:pts];
            CVPixelBufferRelease(pb);
            if (!ok) {
                [writer cancelWriting];
                return MYSS_MAC_ERR_FAILED;
            }
        }

        [input markAsFinished];
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        [writer finishWritingWithCompletionHandler:^{
            dispatch_semaphore_signal(done);
        }];
        if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC)) != 0) {
            [writer cancelWriting];
            return MYSS_MAC_ERR_TIMEOUT;
        }
        return (writer.status == AVAssetWriterStatusCompleted) ? MYSS_MAC_OK : MYSS_MAC_ERR_FAILED;
    }
}

/* ---- Lossless Trim / Crop / Speed / MP4->GIF Exporter ---- */

int32_t myss_mac_rec_export_clip(
    const uint8_t *src_path,
    uint64_t src_path_len,
    const uint8_t *dst_path,
    uint64_t dst_path_len,
    double trim_start_sec,
    double trim_end_sec,
    double speed_mult,
    int32_t crop_x,
    int32_t crop_y,
    int32_t crop_w,
    int32_t crop_h,
    int32_t to_gif
) {
    @autoreleasepool {
        NSString *srcStr = rec_copy_utf8(src_path, src_path_len);
        NSString *dstStr = rec_copy_utf8(dst_path, dst_path_len);
        if (srcStr == nil || dstStr == nil) {
            return MYSS_MAC_ERR_INVALID_ARG;
        }
        NSURL *srcURL = [NSURL fileURLWithPath:srcStr];
        NSURL *dstURL = [NSURL fileURLWithPath:dstStr];
        [[NSFileManager defaultManager] removeItemAtURL:dstURL error:nil];

        AVURLAsset *asset = [AVURLAsset URLAssetWithURL:srcURL options:nil];
        dispatch_semaphore_t loadSem = dispatch_semaphore_create(0);
        __block CMTime totalDur = kCMTimeZero;
        __block NSArray<AVAssetTrack *> *videoTracks = @[];
        __block NSArray<AVAssetTrack *> *audioTracks = @[];

        [asset loadTracksWithMediaType:AVMediaTypeVideo completionHandler:^(NSArray<AVAssetTrack *> *vTracks, NSError *err) {
            (void)err;
            videoTracks = vTracks ?: @[];
            [asset loadTracksWithMediaType:AVMediaTypeAudio completionHandler:^(NSArray<AVAssetTrack *> *aTracks, NSError *aErr) {
                (void)aErr;
                audioTracks = aTracks ?: @[];
                [asset loadValuesAsynchronouslyForKeys:@[@"duration"] completionHandler:^{
                    totalDur = asset.duration;
                    dispatch_semaphore_signal(loadSem);
                }];
            }];
        }];
        if (dispatch_semaphore_wait(loadSem, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)) != 0) {
            return MYSS_MAC_ERR_TIMEOUT;
        }
        double durSec = CMTimeGetSeconds(totalDur);
        if (!isfinite(durSec) || durSec <= 0.0 || videoTracks.count == 0) {
            return MYSS_MAC_ERR_FAILED;
        }

        double s0 = (trim_start_sec > 0.0 && trim_start_sec < durSec) ? trim_start_sec : 0.0;
        double s1 = (trim_end_sec > s0 && trim_end_sec <= durSec) ? trim_end_sec : durSec;
        double sp = (speed_mult >= 0.25 && speed_mult <= 4.0) ? speed_mult : 1.0;

        /* MP4 -> GIF path using AVAssetImageGenerator + SparseGIF */
        if (to_gif != 0) {
            AVAssetImageGenerator *gen = [AVAssetImageGenerator assetImageGeneratorWithAsset:asset];
            gen.appliesPreferredTrackTransform = YES;
            gen.requestedTimeToleranceBefore = kCMTimeZero;
            gen.requestedTimeToleranceAfter = CMTimeMakeWithSeconds(0.05, 600);
            double span = s1 - s0;
            uint32_t fps = 12u;
            uint32_t count = (uint32_t)llround((span / sp) * (double)fps);
            if (count < 1u) count = 1u;
            if (count > 240u) count = 240u;

            NSMutableData *rawFrames = [NSMutableData data];
            uint32_t fw = 0u, fh = 0u;
            uint32_t captured = 0u;
            for (uint32_t i = 0; i < count; i++) {
                double t = s0 + (span * (double)i) / (double)MAX(1u, count);
                CMTime cm = CMTimeMakeWithSeconds(t, 600);
                __block CGImageRef frameCG = NULL;
                dispatch_semaphore_t fSem = dispatch_semaphore_create(0);
                [gen generateCGImageAsynchronouslyForTime:cm completionHandler:^(CGImageRef img, CMTime actual, NSError *gErr) {
                    (void)actual;
                    (void)gErr;
                    if (img != NULL) frameCG = CGImageRetain(img);
                    dispatch_semaphore_signal(fSem);
                }];
                (void)dispatch_semaphore_wait(fSem, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC));
                if (frameCG == NULL) continue;
                if (crop_w > 0 && crop_h > 0) {
                    CGRect cr = CGRectMake(crop_x, crop_y, crop_w, crop_h);
                    CGImageRef cropped = CGImageCreateWithImageInRect(frameCG, cr);
                    if (cropped != NULL) {
                        CGImageRelease(frameCG);
                        frameCG = cropped;
                    }
                }
                if (fw == 0u) {
                    fw = (uint32_t)CGImageGetWidth(frameCG);
                    fh = (uint32_t)CGImageGetHeight(frameCG);
                }
                size_t bytes = (size_t)fw * (size_t)fh * 4u;
                uint8_t *buf = (uint8_t *)calloc(1u, bytes);
                CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
                CGContextRef ctx = CGBitmapContextCreate(buf, fw, fh, 8, (size_t)fw * 4u, cs,
                                                         (CGBitmapInfo)(kCGBitmapByteOrder32Big | kCGImageAlphaPremultipliedLast));
                if (ctx != NULL) {
                    CGContextDrawImage(ctx, CGRectMake(0, 0, fw, fh), frameCG);
                    CGContextRelease(ctx);
                    [rawFrames appendBytes:buf length:bytes];
                    captured += 1u;
                }
                CGColorSpaceRelease(cs);
                free(buf);
                CGImageRelease(frameCG);
            }
            if (captured == 0u) return MYSS_MAC_ERR_FAILED;
            NSData *gif = myss_encode_gif_from_frames((const uint8_t *)rawFrames.bytes, fw, fh, captured, 1.0 / (double)fps);
            if (gif == nil) return MYSS_MAC_ERR_FAILED;
            return [gif writeToURL:dstURL atomically:YES] ? MYSS_MAC_OK : MYSS_MAC_ERR_FAILED;
        }

        /* MP4 trim/speed/crop composition */
        AVMutableComposition *comp = [AVMutableComposition composition];
        CMTimeRange range = CMTimeRangeMake(CMTimeMakeWithSeconds(s0, 60000), CMTimeMakeWithSeconds(s1 - s0, 60000));
        AVMutableCompositionTrack *vComp = [comp addMutableTrackWithMediaType:AVMediaTypeVideo preferredTrackID:kCMPersistentTrackID_Invalid];
        NSError *insErr = nil;
        if (![vComp insertTimeRange:range ofTrack:videoTracks.firstObject atTime:kCMTimeZero error:&insErr]) {
            return MYSS_MAC_ERR_FAILED;
        }
        for (AVAssetTrack *at in audioTracks) {
            AVMutableCompositionTrack *aComp = [comp addMutableTrackWithMediaType:AVMediaTypeAudio preferredTrackID:kCMPersistentTrackID_Invalid];
            (void)[aComp insertTimeRange:range ofTrack:at atTime:kCMTimeZero error:nil];
        }
        if (fabs(sp - 1.0) > 0.01) {
            CMTime scaledDur = CMTimeMakeWithSeconds((s1 - s0) / sp, 60000);
            [comp scaleTimeRange:CMTimeRangeMake(kCMTimeZero, comp.duration) toDuration:scaledDur];
        }

        bool needsReencode = (fabs(sp - 1.0) > 0.01) || (crop_w > 0 && crop_h > 0) || (audioTracks.count > 1);
        NSString *preset = needsReencode ? AVAssetExportPresetHighestQuality : AVAssetExportPresetPassthrough;
        AVAssetExportSession *session = [[AVAssetExportSession alloc] initWithAsset:comp presetName:preset];
        if (session == nil) return MYSS_MAC_ERR_FAILED;
        session.outputURL = dstURL;
        session.outputFileType = AVFileTypeMPEG4;

        if (crop_w > 0 && crop_h > 0) {
            AVMutableVideoComposition *vc = [AVMutableVideoComposition videoComposition];
            vc.renderSize = CGSizeMake((CGFloat)(crop_w & ~1), (CGFloat)(crop_h & ~1));
            vc.frameDuration = CMTimeMake(1, 30);
            AVMutableVideoCompositionInstruction *instr = [AVMutableVideoCompositionInstruction videoCompositionInstruction];
            instr.timeRange = CMTimeRangeMake(kCMTimeZero, comp.duration);
            AVMutableVideoCompositionLayerInstruction *layer = [AVMutableVideoCompositionLayerInstruction videoCompositionLayerInstructionWithAssetTrack:vComp];
            [layer setTransform:CGAffineTransformMakeTranslation(-(CGFloat)crop_x, -(CGFloat)crop_y) atTime:kCMTimeZero];
            instr.layerInstructions = @[layer];
            vc.instructions = @[instr];
            session.videoComposition = vc;
        }

        dispatch_semaphore_t expSem = dispatch_semaphore_create(0);
        [session exportAsynchronouslyWithCompletionHandler:^{
            dispatch_semaphore_signal(expSem);
        }];
        if (dispatch_semaphore_wait(expSem, dispatch_time(DISPATCH_TIME_NOW, 30 * NSEC_PER_SEC)) != 0) {
            [session cancelExport];
            return MYSS_MAC_ERR_TIMEOUT;
        }
        return (session.status == AVAssetExportSessionStatusCompleted) ? MYSS_MAC_OK : MYSS_MAC_ERR_FAILED;
    }
}

/* ---- Live Screen Recorder (SCStream + AVAssetWriter + AVCaptureSession Mic + LZ4 GIF Spool) ---- */

@interface MyssLiveRecorder : NSObject <SCStreamOutput, SCStreamDelegate, AVCaptureAudioDataOutputSampleBufferDelegate> {
@public
    pthread_mutex_t _mu;
    bool _isGif;
    bool _paused;
    bool _stopped;
    uint32_t _fps;
    uint32_t _frameCount;
    uint32_t _gifW;
    uint32_t _gifH;
    double _startTime;
    double _lastFrameTime;
    int64_t _lastVideoTicks;
    int _spoolFd;
}
@property (nonatomic, strong) SCStream *stream;
@property (nonatomic, strong) AVCaptureSession *micSession;
@property (nonatomic, strong) AVAssetWriter *writer;
@property (nonatomic, strong) AVAssetWriterInput *videoInput;
@property (nonatomic, strong) AVAssetWriterInput *sysAudioInput;
@property (nonatomic, strong) AVAssetWriterInput *micAudioInput;
@property (nonatomic, strong) AVAssetWriterInputPixelBufferAdaptor *adaptor;
@property (nonatomic, strong) dispatch_queue_t queue;
@property (nonatomic, copy) NSString *outputPath;
@property (nonatomic, copy) NSString *spoolPath;
@end

@implementation MyssLiveRecorder

- (instancetype)init {
    self = [super init];
    if (self != nil) {
        pthread_mutex_init(&_mu, NULL);
        _spoolFd = -1;
        _lastVideoTicks = -1;
        _queue = dispatch_queue_create("local.myss.recording.queue", DISPATCH_QUEUE_SERIAL);
    }
    return self;
}

- (void)dealloc {
    if (_spoolFd >= 0) {
        close(_spoolFd);
        _spoolFd = -1;
    }
    pthread_mutex_destroy(&_mu);
}

- (void)stream:(SCStream *)stream
didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer
        ofType:(SCStreamOutputType)type {
    (void)stream;
    if (sampleBuffer == NULL) return;
    double now = CACurrentMediaTime();

    pthread_mutex_lock(&_mu);
    if (_stopped || _paused) {
        pthread_mutex_unlock(&_mu);
        return;
    }
    if (_startTime <= 0.0) _startTime = now;
    double elapsed = now - _startTime;

    if (type == SCStreamOutputTypeAudio && !_isGif && _sysAudioInput != nil) {
        if (_sysAudioInput.isReadyForMoreMediaData) {
            [_sysAudioInput appendSampleBuffer:sampleBuffer];
        }
        pthread_mutex_unlock(&_mu);
        return;
    }

    if (type != SCStreamOutputTypeScreen) {
        pthread_mutex_unlock(&_mu);
        return;
    }
    CVImageBufferRef pb = CMSampleBufferGetImageBuffer(sampleBuffer);
    if (pb == NULL) {
        pthread_mutex_unlock(&_mu);
        return;
    }

    if (_isGif) {
        double minStep = 1.0 / (double)MAX(5u, _fps);
        if (_frameCount > 0u && (now - _lastFrameTime) < minStep * 0.9) {
            pthread_mutex_unlock(&_mu);
            return;
        }
        if (CVPixelBufferLockBaseAddress(pb, kCVPixelBufferLock_ReadOnly) == kCVReturnSuccess) {
            uint32_t w = (uint32_t)CVPixelBufferGetWidth(pb);
            uint32_t h = (uint32_t)CVPixelBufferGetHeight(pb);
            size_t bpr = CVPixelBufferGetBytesPerRow(pb);
            const uint8_t *base = (const uint8_t *)CVPixelBufferGetBaseAddress(pb);
            if (_gifW == 0u) { _gifW = w; _gifH = h; }
            if (base != NULL && w == _gifW && h == _gifH && _spoolFd >= 0 && _frameCount < 300u) {
                size_t rawLen = (size_t)w * (size_t)h * 4u;
                NSMutableData *raw = [NSMutableData dataWithLength:rawLen];
                uint8_t *dst = (uint8_t *)raw.mutableBytes;
                for (uint32_t y = 0; y < h; y++) {
                    const uint8_t *sr = base + (size_t)y * bpr;
                    uint8_t *dr = dst + (size_t)y * (size_t)w * 4u;
                    for (uint32_t x = 0; x < w; x++) {
                        size_t o = (size_t)x * 4u;
                        dr[o] = sr[o + 2u]; dr[o + 1] = sr[o + 1u]; dr[o + 2] = sr[o]; dr[o + 3] = 255u;
                    }
                }
                NSError *cErr = nil;
                NSData *lz4 = [raw compressedDataUsingAlgorithm:NSDataCompressionAlgorithmLZ4 error:&cErr];
                if (lz4 != nil && cErr == nil) {
                    uint32_t clen = (uint32_t)lz4.length;
                    (void)write(_spoolFd, &clen, sizeof(clen));
                    (void)write(_spoolFd, lz4.bytes, lz4.length);
                    _frameCount += 1u;
                    _lastFrameTime = now;
                }
            }
            CVPixelBufferUnlockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
        }
    } else if (_writer != nil && _writer.status == AVAssetWriterStatusWriting && _videoInput.isReadyForMoreMediaData) {
        int64_t ticks = (int64_t)llround(elapsed * 60000.0);
        if (ticks <= _lastVideoTicks) ticks = _lastVideoTicks + 60;
        if ([_adaptor appendPixelBuffer:pb withPresentationTime:CMTimeMake(ticks, 60000)]) {
            _lastVideoTicks = ticks;
            _frameCount += 1u;
            _lastFrameTime = now;
        }
    }
    pthread_mutex_unlock(&_mu);
}

- (void)captureOutput:(AVCaptureOutput *)output
didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer
       fromConnection:(AVCaptureConnection *)connection {
    (void)output;
    (void)connection;
    if (sampleBuffer == NULL) return;
    pthread_mutex_lock(&_mu);
    if (!_stopped && !_paused && !_isGif && _micAudioInput != nil && _micAudioInput.isReadyForMoreMediaData) {
        [_micAudioInput appendSampleBuffer:sampleBuffer];
    }
    pthread_mutex_unlock(&_mu);
}

- (void)stream:(SCStream *)stream didStopWithError:(NSError *)error {
    (void)stream;
    (void)error;
}

@end

static MyssLiveRecorder *g_recorder = nil;

int32_t myss_mac_rec_start_live(
    uint32_t display_id,
    double x,
    double y,
    double w,
    double h,
    int32_t is_gif,
    uint32_t fps,
    int32_t capture_sys_audio,
    int32_t capture_mic,
    const uint8_t *out_path,
    uint64_t out_path_len
) {
    @autoreleasepool {
        NSString *path = rec_copy_utf8(out_path, out_path_len);
        if (path == nil || w < 32.0 || h < 32.0) return MYSS_MAC_ERR_INVALID_ARG;
        if (!CGPreflightScreenCaptureAccess()) return MYSS_MAC_ERR_NO_PERMISSION;

        dispatch_semaphore_t sem = dispatch_semaphore_create(0);
        __block SCShareableContent *shareable = nil;
        [SCShareableContent getShareableContentExcludingDesktopWindows:YES
                                                   onScreenWindowsOnly:YES
                                                     completionHandler:^(SCShareableContent *c, NSError *err) {
            (void)err;
            shareable = c;
            dispatch_semaphore_signal(sem);
        }];
        if (dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC)) != 0 || shareable.displays.count == 0) {
            return MYSS_MAC_ERR_FAILED;
        }
        SCDisplay *disp = shareable.displays.firstObject;
        if (display_id != 0u) {
            for (SCDisplay *d in shareable.displays) {
                if (d.displayID == display_id) { disp = d; break; }
            }
        }

        double scale = myss_mac_main_screen_scale();
        uint32_t pxW = ((uint32_t)llround(w * scale)) & ~1u;
        uint32_t pxH = ((uint32_t)llround(h * scale)) & ~1u;
        if (pxW < 32u) pxW = 32u;
        if (pxH < 32u) pxH = 32u;

        MyssLiveRecorder *rec = [[MyssLiveRecorder alloc] init];
        rec->_isGif = (is_gif != 0);
        rec->_fps = (fps < 5u) ? (is_gif ? 15u : 30u) : ((fps > 120u) ? 120u : fps);
        rec.outputPath = path;

        if (rec->_isGif) {
            NSString *spool = [NSTemporaryDirectory() stringByAppendingPathComponent:
                               [NSString stringWithFormat:@"myss-gifspool-%@.bin", [NSUUID UUID].UUIDString]];
            rec.spoolPath = spool;
            rec->_spoolFd = open(spool.fileSystemRepresentation, O_CREAT | O_EXCL | O_RDWR, 0600);
            if (rec->_spoolFd < 0) return MYSS_MAC_ERR_FAILED;
        } else {
            NSURL *url = [NSURL fileURLWithPath:path];
            [[NSFileManager defaultManager] removeItemAtURL:url error:nil];
            NSError *wErr = nil;
            AVAssetWriter *writer = [AVAssetWriter assetWriterWithURL:url fileType:AVFileTypeMPEG4 error:&wErr];
            if (writer == nil || wErr != nil) return MYSS_MAC_ERR_FAILED;

            NSDictionary *vSettings = @{
                AVVideoCodecKey: AVVideoCodecTypeH264,
                AVVideoWidthKey: @(pxW),
                AVVideoHeightKey: @(pxH),
                AVVideoCompressionPropertiesKey: @{
                    AVVideoAverageBitRateKey: @(MAX(2000000, (int)pxW * (int)pxH * 4)),
                    AVVideoExpectedSourceFrameRateKey: @(rec->_fps),
                    AVVideoProfileLevelKey: AVVideoProfileLevelH264HighAutoLevel,
                },
            };
            AVAssetWriterInput *vIn = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo outputSettings:vSettings];
            vIn.expectsMediaDataInRealTime = YES;
            NSDictionary *bufAttrs = @{
                (__bridge NSString *)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_32BGRA),
                (__bridge NSString *)kCVPixelBufferWidthKey: @(pxW),
                (__bridge NSString *)kCVPixelBufferHeightKey: @(pxH),
            };
            AVAssetWriterInputPixelBufferAdaptor *adaptor = [AVAssetWriterInputPixelBufferAdaptor
                assetWriterInputPixelBufferAdaptorWithAssetWriterInput:vIn sourcePixelBufferAttributes:bufAttrs];
            [writer addInput:vIn];
            rec.videoInput = vIn;
            rec.adaptor = adaptor;

            NSDictionary *aSettings = @{
                AVFormatIDKey: @(kAudioFormatMPEG4AAC),
                AVSampleRateKey: @48000,
                AVNumberOfChannelsKey: @2,
                AVEncoderBitRateKey: @128000,
            };
            if (capture_sys_audio != 0) {
                AVAssetWriterInput *aIn = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeAudio outputSettings:aSettings];
                aIn.expectsMediaDataInRealTime = YES;
                if ([writer canAddInput:aIn]) { [writer addInput:aIn]; rec.sysAudioInput = aIn; }
            }
            if (capture_mic != 0) {
                AVAssetWriterInput *mIn = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeAudio outputSettings:aSettings];
                mIn.expectsMediaDataInRealTime = YES;
                if ([writer canAddInput:mIn]) { [writer addInput:mIn]; rec.micAudioInput = mIn; }
            }
            if (![writer startWriting]) return MYSS_MAC_ERR_FAILED;
            [writer startSessionAtSourceTime:kCMTimeZero];
            rec.writer = writer;
        }

        SCContentFilter *filter = [[SCContentFilter alloc] initWithDisplay:disp excludingWindows:@[]];
        SCStreamConfiguration *cfg = [[SCStreamConfiguration alloc] init];
        cfg.sourceRect = CGRectMake(x, y, w, h);
        cfg.width = pxW;
        cfg.height = pxH;
        cfg.pixelFormat = kCVPixelFormatType_32BGRA;
        cfg.queueDepth = 6;
        cfg.showsCursor = YES;
        cfg.capturesAudio = (!rec->_isGif && capture_sys_audio != 0);
        cfg.sampleRate = 48000;
        cfg.channelCount = 2;
        cfg.minimumFrameInterval = CMTimeMake(1, (int32_t)rec->_fps);

        SCStream *stream = [[SCStream alloc] initWithFilter:filter configuration:cfg delegate:rec];
        NSError *outErr = nil;
        if (![stream addStreamOutput:rec type:SCStreamOutputTypeScreen sampleHandlerQueue:rec.queue error:&outErr]) {
            return MYSS_MAC_ERR_FAILED;
        }
        if (cfg.capturesAudio) {
            (void)[stream addStreamOutput:rec type:SCStreamOutputTypeAudio sampleHandlerQueue:rec.queue error:nil];
        }
        rec.stream = stream;

        if (!rec->_isGif && capture_mic != 0) {
            AVCaptureDevice *mic = [AVCaptureDevice defaultDeviceWithMediaType:AVMediaTypeAudio];
            if (mic != nil) {
                AVCaptureSession *ms = [[AVCaptureSession alloc] init];
                AVCaptureDeviceInput *mi = [AVCaptureDeviceInput deviceInputWithDevice:mic error:nil];
                AVCaptureAudioDataOutput *mo = [[AVCaptureAudioDataOutput alloc] init];
                [mo setSampleBufferDelegate:rec queue:rec.queue];
                if (mi != nil && [ms canAddInput:mi] && [ms canAddOutput:mo]) {
                    [ms addInput:mi];
                    [ms addOutput:mo];
                    [ms startRunning];
                    rec.micSession = ms;
                }
            }
        }

        __block NSError *sErr = nil;
        dispatch_semaphore_t startSem = dispatch_semaphore_create(0);
        [stream startCaptureWithCompletionHandler:^(NSError *err) {
            sErr = err;
            dispatch_semaphore_signal(startSem);
        }];
        if (dispatch_semaphore_wait(startSem, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC)) != 0 || sErr != nil) {
            return MYSS_MAC_ERR_FAILED;
        }

        g_recorder = rec;
        return MYSS_MAC_OK;
    }
}

int32_t myss_mac_rec_pause_toggle(void) {
    MyssLiveRecorder *rec = g_recorder;
    if (rec == nil) return MYSS_MAC_ERR_NOT_FOUND;
    pthread_mutex_lock(&rec->_mu);
    rec->_paused = !rec->_paused;
    int32_t paused = rec->_paused ? 1 : 0;
    pthread_mutex_unlock(&rec->_mu);
    return paused;
}

int32_t myss_mac_rec_stop_live(
    uint32_t *out_frames,
    double *out_duration_sec,
    uint64_t *out_token,
    uint64_t *out_len
) {
    @autoreleasepool {
        if (out_frames == NULL || out_duration_sec == NULL || out_token == NULL || out_len == NULL) {
            return MYSS_MAC_ERR_INVALID_ARG;
        }
        *out_frames = 0u;
        *out_duration_sec = 0.0;
        *out_token = 0u;
        *out_len = 0u;

        MyssLiveRecorder *rec = g_recorder;
        g_recorder = nil;
        if (rec == nil) return MYSS_MAC_ERR_NOT_FOUND;

        pthread_mutex_lock(&rec->_mu);
        rec->_stopped = true;
        uint32_t frames = rec->_frameCount;
        double dur = (rec->_startTime > 0.0 && rec->_lastFrameTime >= rec->_startTime)
            ? (rec->_lastFrameTime - rec->_startTime) : 0.0;
        pthread_mutex_unlock(&rec->_mu);

        if (rec.micSession != nil) { [rec.micSession stopRunning]; rec.micSession = nil; }
        if (rec.stream != nil) {
            dispatch_semaphore_t sem = dispatch_semaphore_create(0);
            [rec.stream stopCaptureWithCompletionHandler:^(NSError *err) {
                (void)err;
                dispatch_semaphore_signal(sem);
            }];
            (void)dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC));
            rec.stream = nil;
        }

        NSString *finalPath = rec.outputPath;
        if (rec->_isGif) {
            if (rec->_spoolFd >= 0 && frames > 0u && rec->_gifW > 0u && rec->_gifH > 0u) {
                lseek(rec->_spoolFd, 0, SEEK_SET);
                NSMutableData *allRGBA = [NSMutableData data];
                uint32_t loaded = 0u;
                for (uint32_t i = 0; i < frames; i++) {
                    uint32_t clen = 0u;
                    if (read(rec->_spoolFd, &clen, sizeof(clen)) != (ssize_t)sizeof(clen) || clen == 0u || clen > 32u * 1024u * 1024u) {
                        break;
                    }
                    NSMutableData *comp = [NSMutableData dataWithLength:clen];
                    if (read(rec->_spoolFd, comp.mutableBytes, clen) != (ssize_t)clen) break;
                    NSData *raw = [comp decompressedDataUsingAlgorithm:NSDataCompressionAlgorithmLZ4 error:nil];
                    if (raw != nil && raw.length == (size_t)rec->_gifW * (size_t)rec->_gifH * 4u) {
                        [allRGBA appendData:raw];
                        loaded += 1u;
                    }
                }
                close(rec->_spoolFd);
                rec->_spoolFd = -1;
                if (rec.spoolPath != nil) [[NSFileManager defaultManager] removeItemAtPath:rec.spoolPath error:nil];
                NSData *gif = myss_encode_gif_from_frames((const uint8_t *)allRGBA.bytes, rec->_gifW, rec->_gifH, loaded, 1.0 / (double)MAX(5u, rec->_fps));
                if (gif != nil && ![gif writeToFile:finalPath atomically:YES]) {
                    /* Auto-save recovery fallback */
                    NSString *recov = [rec_recovered_directory_path() stringByAppendingPathComponent:finalPath.lastPathComponent];
                    if ([gif writeToFile:recov atomically:YES]) finalPath = recov;
                }
            }
        } else if (rec.writer != nil) {
            [rec.videoInput markAsFinished];
            [rec.sysAudioInput markAsFinished];
            [rec.micAudioInput markAsFinished];
            dispatch_semaphore_t finSem = dispatch_semaphore_create(0);
            [rec.writer finishWritingWithCompletionHandler:^{
                dispatch_semaphore_signal(finSem);
            }];
            (void)dispatch_semaphore_wait(finSem, dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC));
        }

        *out_frames = frames;
        *out_duration_sec = dur;
        NSData *utf8 = [finalPath dataUsingEncoding:NSUTF8StringEncoding];
        return myss_mac_buf_store_bytes(utf8.bytes, (uint64_t)utf8.length, out_token, out_len);
    }
}

/* ---- Click-Through Recording Frame HUD & Trim Preview Window (AVPlayerLayer) ---- */

@interface MyssRecBorderView : NSView
@end

@implementation MyssRecBorderView
- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    [[NSColor clearColor] setFill];
    NSRectFill(self.bounds);
    NSBezierPath *p = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(self.bounds, 2.0, 2.0) xRadius:4.0 yRadius:4.0];
    p.lineWidth = 3.0;
    [[NSColor systemRedColor] setStroke];
    [p stroke];
}
@end

@interface MyssRecHudController : NSObject
@property (nonatomic, strong) NSWindow *borderWin;
@property (nonatomic, strong) NSPanel *barPanel;
@property (nonatomic, strong) NSTextField *timerLabel;
@end

@implementation MyssRecHudController
- (void)onPause:(id)sender { (void)sender; myss_mac_event_push(MYSS_EVENT_REC_PAUSE_TOGGLE, 0, 0, 0, 0, 0, 0); }
- (void)onStop:(id)sender  { (void)sender; myss_mac_event_push(MYSS_EVENT_REC_STOP, 0, 0, 0, 0, 0, 0); }
- (void)onCancel:(id)sender { (void)sender; myss_mac_event_push(MYSS_EVENT_REC_CANCEL, 0, 0, 0, 0, 0, 0); }
@end

static MyssRecHudController *g_rec_hud = nil;

int32_t myss_mac_rec_hud_show(double x, double y, double w, double h, uint32_t countdown_sec) {
    @autoreleasepool {
        if (NSApp == nil) return MYSS_MAC_ERR_NO_APP;
        myss_mac_rec_hud_close();

        NSScreen *screen = [NSScreen mainScreen];
        CGFloat screenH = screen ? screen.frame.size.height : 900.0;
        CGFloat cocoaY = screenH - (CGFloat)(y + h);

        MyssRecHudController *ctrl = [[MyssRecHudController alloc] init];
        NSWindow *border = [[NSWindow alloc] initWithContentRect:NSMakeRect((CGFloat)x - 3.0, cocoaY - 3.0, (CGFloat)w + 6.0, (CGFloat)h + 6.0)
                                                       styleMask:NSWindowStyleMaskBorderless
                                                         backing:NSBackingStoreBuffered
                                                           defer:NO];
        border.opaque = NO;
        border.releasedWhenClosed = NO;
        border.backgroundColor = [NSColor clearColor];
        border.ignoresMouseEvents = YES;
        border.level = NSFloatingWindowLevel;
        border.contentView = [[MyssRecBorderView alloc] initWithFrame:NSMakeRect(0, 0, (CGFloat)w + 6.0, (CGFloat)h + 6.0)];

        NSPanel *bar = [[NSPanel alloc] initWithContentRect:NSMakeRect((CGFloat)x, MAX(24.0, cocoaY - 46.0), 260.0, 38.0)
                                                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskNonactivatingPanel)
                                                    backing:NSBackingStoreBuffered
                                                      defer:NO];
        bar.title = @"Recording";
        bar.level = NSFloatingWindowLevel;
        bar.floatingPanel = YES;

        NSView *cv = bar.contentView;
        NSTextField *lbl = [NSTextField labelWithString:(countdown_sec > 0u ? [NSString stringWithFormat:@"%us", countdown_sec] : @"REC")];
        lbl.frame = NSMakeRect(10, 9, 44, 20);
        lbl.textColor = [NSColor systemRedColor];
        lbl.font = [NSFont monospacedDigitSystemFontOfSize:12.0 weight:NSFontWeightBold];
        [cv addSubview:lbl];

        NSButton *pauseBtn = [[NSButton alloc] initWithFrame:NSMakeRect(58, 6, 62, 26)];
        pauseBtn.title = @"Pause";
        pauseBtn.bezelStyle = NSBezelStyleRounded;
        pauseBtn.target = ctrl;
        pauseBtn.action = @selector(onPause:);
        [cv addSubview:pauseBtn];

        NSButton *stopBtn = [[NSButton alloc] initWithFrame:NSMakeRect(124, 6, 62, 26)];
        stopBtn.title = @"Stop";
        stopBtn.bezelStyle = NSBezelStyleRounded;
        stopBtn.target = ctrl;
        stopBtn.action = @selector(onStop:);
        [cv addSubview:stopBtn];

        NSButton *cancelBtn = [[NSButton alloc] initWithFrame:NSMakeRect(190, 6, 62, 26)];
        cancelBtn.title = @"Cancel";
        cancelBtn.bezelStyle = NSBezelStyleRounded;
        cancelBtn.target = ctrl;
        cancelBtn.action = @selector(onCancel:);
        [cv addSubview:cancelBtn];

        ctrl.borderWin = border;
        ctrl.barPanel = bar;
        ctrl.timerLabel = lbl;
        g_rec_hud = ctrl;
        [border orderFrontRegardless];
        [bar orderFrontRegardless];
        return MYSS_MAC_OK;
    }
}

void myss_mac_rec_hud_close(void) {
    @autoreleasepool {
        MyssRecHudController *ctrl = g_rec_hud;
        g_rec_hud = nil;
        if (ctrl != nil) {
            [ctrl.borderWin orderOut:nil];
            [ctrl.borderWin close];
            [ctrl.barPanel orderOut:nil];
            [ctrl.barPanel close];
        }
    }
}

@interface MyssTrimWindowController : NSObject <NSWindowDelegate>
@property (nonatomic, strong) NSWindow *window;
@property (nonatomic, strong) AVPlayer *player;
@property (nonatomic, strong) NSSlider *startSlider;
@property (nonatomic, strong) NSSlider *endSlider;
@property (nonatomic, copy) NSString *mediaPath;
@end

@implementation MyssTrimWindowController
- (void)onPlayPause:(id)sender {
    (void)sender;
    if (self.player.rate > 0.0f) { [self.player pause]; } else { [self.player play]; }
}
- (void)onExportMP4:(id)sender {
    (void)sender;
    int64_t sMs = (int64_t)llround(self.startSlider.doubleValue * 1000.0);
    int64_t eMs = (int64_t)llround(self.endSlider.doubleValue * 1000.0);
    NSData *p = [self.mediaPath dataUsingEncoding:NSUTF8StringEncoding];
    myss_mac_event_push_bytes(MYSS_EVENT_REC_TRIM_EXPORT, sMs, eMs, 0, 100, (const uint8_t *)p.bytes, (uint64_t)p.length);
}
- (void)onExportGIF:(id)sender {
    (void)sender;
    int64_t sMs = (int64_t)llround(self.startSlider.doubleValue * 1000.0);
    int64_t eMs = (int64_t)llround(self.endSlider.doubleValue * 1000.0);
    NSData *p = [self.mediaPath dataUsingEncoding:NSUTF8StringEncoding];
    myss_mac_event_push_bytes(MYSS_EVENT_REC_TRIM_EXPORT, sMs, eMs, 1, 100, (const uint8_t *)p.bytes, (uint64_t)p.length);
}
- (void)windowWillClose:(NSNotification *)notification {
    (void)notification;
    [self.player pause];
    myss_mac_event_push(MYSS_EVENT_REC_TRIM_CLOSED, 0, 0, 0, 0, 0, 0);
}
@end

static MyssTrimWindowController *g_trim_ctrl = nil;

int32_t myss_mac_rec_trim_show(const uint8_t *media_path, uint64_t media_path_len) {
    @autoreleasepool {
        if (NSApp == nil) return MYSS_MAC_ERR_NO_APP;
        NSString *path = rec_copy_utf8(media_path, media_path_len);
        if (path == nil) return MYSS_MAC_ERR_INVALID_ARG;
        myss_mac_rec_trim_close();

        MyssTrimWindowController *ctrl = [[MyssTrimWindowController alloc] init];
        ctrl.mediaPath = path;
        NSWindow *win = [[NSWindow alloc] initWithContentRect:NSMakeRect(240, 200, 640, 440)
                                                    styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable)
                                                      backing:NSBackingStoreBuffered
                                                        defer:NO];
        win.title = @"MySs Trim & Export";
        win.releasedWhenClosed = NO;
        win.delegate = ctrl;

        NSView *cv = win.contentView;
        NSView *playerHost = [[NSView alloc] initWithFrame:NSMakeRect(16, 104, 608, 320)];
        playerHost.wantsLayer = YES;
        playerHost.layer.backgroundColor = [NSColor blackColor].CGColor;
        playerHost.layer.cornerRadius = 8.0;
        AVPlayer *player = [AVPlayer playerWithURL:[NSURL fileURLWithPath:path]];
        AVPlayerLayer *pLayer = [AVPlayerLayer playerLayerWithPlayer:player];
        pLayer.frame = playerHost.bounds;
        pLayer.videoGravity = AVLayerVideoGravityResizeAspect;
        [playerHost.layer addSublayer:pLayer];
        [cv addSubview:playerHost];

        NSSlider *sSlider = [NSSlider sliderWithValue:0.0 minValue:0.0 maxValue:120.0 target:nil action:nil];
        sSlider.frame = NSMakeRect(16, 72, 290, 22);
        sSlider.accessibilityLabel = @"Trim start seconds";
        [cv addSubview:sSlider];

        NSSlider *eSlider = [NSSlider sliderWithValue:120.0 minValue:0.0 maxValue:120.0 target:nil action:nil];
        eSlider.frame = NSMakeRect(334, 72, 290, 22);
        eSlider.accessibilityLabel = @"Trim end seconds";
        [cv addSubview:eSlider];

        NSButton *playBtn = [[NSButton alloc] initWithFrame:NSMakeRect(16, 20, 96, 30)];
        playBtn.title = @"Play / Pause";
        playBtn.bezelStyle = NSBezelStyleRounded;
        playBtn.target = ctrl;
        playBtn.action = @selector(onPlayPause:);
        [cv addSubview:playBtn];

        NSButton *mp4Btn = [[NSButton alloc] initWithFrame:NSMakeRect(408, 20, 104, 30)];
        mp4Btn.title = @"Export MP4";
        mp4Btn.bezelStyle = NSBezelStyleRounded;
        mp4Btn.target = ctrl;
        mp4Btn.action = @selector(onExportMP4:);
        [cv addSubview:mp4Btn];

        NSButton *gifBtn = [[NSButton alloc] initWithFrame:NSMakeRect(520, 20, 104, 30)];
        gifBtn.title = @"Export GIF";
        gifBtn.bezelStyle = NSBezelStyleRounded;
        gifBtn.target = ctrl;
        gifBtn.action = @selector(onExportGIF:);
        [cv addSubview:gifBtn];

        ctrl.window = win;
        ctrl.player = player;
        ctrl.startSlider = sSlider;
        ctrl.endSlider = eSlider;
        g_trim_ctrl = ctrl;
        [win center];
        [win makeKeyAndOrderFront:nil];
        return MYSS_MAC_OK;
    }
}

void myss_mac_rec_trim_close(void) {
    @autoreleasepool {
        MyssTrimWindowController *ctrl = g_trim_ctrl;
        g_trim_ctrl = nil;
        if (ctrl != nil) {
            [ctrl.player pause];
            ctrl.window.delegate = nil;
            [ctrl.window orderOut:nil];
            [ctrl.window close];
            ctrl.window = nil;
        }
    }
}
