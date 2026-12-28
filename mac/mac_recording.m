/* Screen recording subsystem for BloodSnap (ARC only):
 * - SCStream + AVAssetWriter zero-copy H.264/AAC (60_000 timescale) + AVCaptureSession mic
 * - Seekable video source, streaming GIF export and deterministic SparseGIF encoder
 * - AVMutableComposition / AVMutableVideoComposition / AVAssetExportSession trim/crop/speed/MP4->GIF
 * - Click-through recording border HUD, countdown, control bar, RecordingTrimWindow (AVPlayerLayer)
 * - Crash-recovery directory helper (`~/Library/Application Support/BloodSnap/Recovered Recordings`)
 */
#include "bridge.h"
#import "legacy_storage.h"
#import "ui_language.h"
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
    if (ptr == NULL || len == 0u || len > BLOODSNAP_MAC_MAX_TEXT_BYTES) {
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
    NSString *dir = bloodsnap_support_directory([NSURL fileURLWithPath:base isDirectory:YES], @"Recovered Recordings").path;
    [[NSFileManager defaultManager] createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];
    return dir;
}

int32_t bloodsnap_mac_rec_recovered_dir(uint64_t *out_token, uint64_t *out_len) {
    @autoreleasepool {
        if (out_token == NULL || out_len == NULL) {
            return BLOODSNAP_MAC_ERR_INVALID_ARG;
        }
        NSString *dir = rec_recovered_directory_path();
        NSData *utf8 = [dir dataUsingEncoding:NSUTF8StringEncoding];
        return bloodsnap_mac_buf_store_bytes(utf8.bytes, (uint64_t)utf8.length, out_token, out_len);
    }
}

/* ---- SparseGIF: 512-slot 255-color palette table + changed-rect diff + GIF89a binary patcher ---- */

typedef struct {
    uint32_t slots[512];
    int count;
} bloodsnap_palette_table_t;

static bool bloodsnap_palette_insert(bloodsnap_palette_table_t *t, uint32_t color) {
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

static bool bloodsnap_sparse_gif_accepts(
    const uint8_t *rgba,
    uint32_t width,
    int rx, int ry, int rw, int rh,
    bloodsnap_palette_table_t *pal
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
            if (!bloodsnap_palette_insert(pal, c)) return false;
            last = c;
            hasLast = true;
        }
    }
    return true;
}

static CGRect bloodsnap_sparse_gif_diff(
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

static size_t bloodsnap_gif_table_bytes(uint8_t flags) {
    return (flags & 0x80u) == 0u ? 0u : (size_t)(3u << ((flags & 7u) + 1u));
}

/* Binary-patches ImageIO GIF89a output in place: sets Image Descriptor (x,y)
 * and Graphic Control Extension disposal=1 (keep canvas) for SparseGIF frames. */
static bool bloodsnap_gif_patch_positions(NSMutableData *data, const CGRect *regions, size_t regionCount) {
    size_t count = data.length;
    if (count < 13u) return false;
    uint8_t *b = (uint8_t *)data.mutableBytes;
    if (b[0] != 0x47u || b[1] != 0x49u || b[2] != 0x46u) return false; /* "GIF" */
    size_t offset = 13u + bloodsnap_gif_table_bytes(b[10]);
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
            offset += 11u + bloodsnap_gif_table_bytes(b[offset + 9u]);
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

static CGImageRef bloodsnap_make_cgimage_from_rgba(const uint8_t *rgba, uint32_t w, uint32_t h) {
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
static NSData *bloodsnap_encode_gif_from_frames(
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
        bloodsnap_palette_table_t pal;
        memset(&pal, 0, sizeof(pal));
        CGRect *regions = (CGRect *)calloc((size_t)frame_count, sizeof(CGRect));
        bool sparseOk = (regions != NULL);

        for (uint32_t i = 0; sparseOk && i < frame_count; i++) {
            @autoreleasepool {
                const uint8_t *cur = frames_rgba + (size_t)i * frameBytes;
                CGRect r = (i == 0u)
                    ? CGRectMake(0, 0, width, height)
                    : bloodsnap_sparse_gif_diff(cur, frames_rgba + (size_t)(i - 1u) * frameBytes, width, height);
                if (!bloodsnap_sparse_gif_accepts(cur, width, (int)r.origin.x, (int)r.origin.y, (int)r.size.width, (int)r.size.height, &pal)) {
                    sparseOk = false;
                    break;
                }
                CGImageRef full = bloodsnap_make_cgimage_from_rgba(cur, width, height);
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
            if (bloodsnap_gif_patch_positions(sparseOut, regions, (size_t)frame_count)) {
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
            CGImageRef img = bloodsnap_make_cgimage_from_rgba(cur, width, height);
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

int32_t bloodsnap_mac_rec_encode_sparse_gif(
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
            return BLOODSNAP_MAC_ERR_INVALID_ARG;
        }
        uint64_t expected = (uint64_t)width * (uint64_t)height * 4u * (uint64_t)frame_count;
        if (expected > BLOODSNAP_MAC_MAX_BUF_BYTES || frames_len < expected) {
            return BLOODSNAP_MAC_ERR_INVALID_ARG;
        }
        double delaySec = (delay_cs < 2u) ? 0.02 : ((double)delay_cs / 100.0);
        NSData *gif = bloodsnap_encode_gif_from_frames(frames_rgba, width, height, frame_count, delaySec);
        if (gif == nil || gif.length == 0) {
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        return bloodsnap_mac_buf_store_bytes(gif.bytes, (uint64_t)gif.length, out_token, out_len);
    }
}

/* ---- Headless H.264 MP4 Encoder (`AVAssetWriter`, `60_000` timescale) ---- */

static CVPixelBufferRef bloodsnap_alloc_bgra_pixelbuffer(CVPixelBufferPoolRef pool, const uint8_t *rgba, uint32_t w, uint32_t h) {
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

int32_t bloodsnap_mac_rec_encode_mp4_frames(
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
            return BLOODSNAP_MAC_ERR_INVALID_ARG;
        }
        uint32_t evenW = width & ~1u;
        uint32_t evenH = height & ~1u;
        uint64_t expected = (uint64_t)width * (uint64_t)height * 4u * (uint64_t)frame_count;
        if (expected > BLOODSNAP_MAC_MAX_BUF_BYTES || frames_len < expected || evenW < 16u || evenH < 16u) {
            return BLOODSNAP_MAC_ERR_INVALID_ARG;
        }

        NSURL *url = [NSURL fileURLWithPath:path];
        [[NSFileManager defaultManager] removeItemAtURL:url error:nil];

        NSError *err = nil;
        AVAssetWriter *writer = [AVAssetWriter assetWriterWithURL:url fileType:AVFileTypeMPEG4 error:&err];
        if (writer == nil || err != nil) {
            return BLOODSNAP_MAC_ERR_FAILED;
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
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        [writer addInput:input];
        if (![writer startWriting]) {
            return BLOODSNAP_MAC_ERR_FAILED;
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
            if (!input.isReadyForMoreMediaData) {
                [writer cancelWriting];
                return BLOODSNAP_MAC_ERR_TIMEOUT;
            }
            const uint8_t *cur = frames_rgba + (size_t)i * frameBytes;
            CVPixelBufferRef pb = bloodsnap_alloc_bgra_pixelbuffer(adaptor.pixelBufferPool, cur, evenW, evenH);
            if (pb == NULL) {
                [writer cancelWriting];
                return BLOODSNAP_MAC_ERR_FAILED;
            }
            CMTime pts = CMTimeMake((int64_t)i * stepTicks, 60000);
            BOOL ok = [adaptor appendPixelBuffer:pb withPresentationTime:pts];
            CVPixelBufferRelease(pb);
            if (!ok) {
                [writer cancelWriting];
                return BLOODSNAP_MAC_ERR_FAILED;
            }
        }

        [input markAsFinished];
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        [writer finishWritingWithCompletionHandler:^{
            dispatch_semaphore_signal(done);
        }];
        if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC)) != 0) {
            [writer cancelWriting];
            return BLOODSNAP_MAC_ERR_TIMEOUT;
        }
        return (writer.status == AVAssetWriterStatusCompleted) ? BLOODSNAP_MAC_OK : BLOODSNAP_MAC_ERR_FAILED;
    }
}

/* ---- Lossless Trim / Crop / Speed / MP4->GIF Exporter ---- */

// ImageIO retains frames until finalize. Encode one opaque frame at a time and
// move its global palette into the local image descriptor of the animation.
static BOOL rec_write_gif_frame(FILE *file, CGImageRef frame, uint16_t delay, BOOL first) {
    NSMutableData *data = [NSMutableData data];
    CGImageDestinationRef dest = CGImageDestinationCreateWithData((__bridge CFMutableDataRef)data,
        (__bridge CFStringRef)UTTypeGIF.identifier, 1, NULL);
    if (!dest) return NO;
    CGImageDestinationAddImage(dest, frame, NULL);
    BOOL ok = CGImageDestinationFinalize(dest);
    CFRelease(dest);
    if (!ok || data.length < 14) return NO;
    uint8_t *bytes = data.mutableBytes;
    size_t n = data.length - 1;
    if (memcmp(bytes,"GIF",3) || bytes[n] != 0x3b) return NO;
    size_t palette = bloodsnap_gif_table_bytes(bytes[10]);
    size_t offset = 13 + palette;
    while (offset < n && bytes[offset] == 0x21) {
        offset += 2;
        while (offset < n && bytes[offset]) offset += 1 + bytes[offset];
        offset++;
    }
    if (offset + 11 >= n || bytes[offset] != 0x2c) return NO;
    if (first) {
        static const uint8_t loop[] = {0x21,0xff,11,'N','E','T','S','C','A','P','E','2','.','0',3,1,0,0,0};
        memcpy(bytes,"GIF89a",6);
        fwrite(bytes,1,13+palette,file);
        fwrite(loop,1,sizeof(loop),file);
    }
    uint8_t control[] = {0x21,0xf9,4,4,delay & 255,delay >> 8,0,0};
    fwrite(control,1,sizeof(control),file);
    if (!(bytes[offset+9] & 0x80)) {
        if (!palette) return NO;
        bytes[offset+9] = (bytes[offset+9] & 0x40) | 0x80 | (bytes[10] & 7);
        fwrite(bytes+offset,1,10,file);
        fwrite(bytes+13,1,palette,file);
        offset += 10;
    }
    return fwrite(bytes+offset,1,n-offset,file) == n-offset && !ferror(file);
}

static int32_t rec_export(NSURL *srcURL, NSURL *dstURL,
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
            return BLOODSNAP_MAC_ERR_TIMEOUT;
        }
        double durSec = CMTimeGetSeconds(totalDur);
        if (!isfinite(durSec) || durSec <= 0.0 || videoTracks.count == 0) {
            return BLOODSNAP_MAC_ERR_FAILED;
        }

        double s0 = trim_start_sec;
        double s1 = trim_end_sec == 0 ? durSec : MIN(trim_end_sec, durSec);
        if (!isfinite(s0) || !isfinite(trim_end_sec) || s0 < 0 || s0 >= s1) return BLOODSNAP_MAC_ERR_INVALID_ARG;
        double sp = (speed_mult >= 0.25 && speed_mult <= 4.0) ? speed_mult : 1.0;

        /* Stream frames directly to the file instead of retaining the decoded movie. */
        if (to_gif != 0) {
            AVAssetImageGenerator *gen = [AVAssetImageGenerator assetImageGeneratorWithAsset:asset];
            gen.appliesPreferredTrackTransform = YES;
            gen.requestedTimeToleranceBefore = kCMTimeZero;
            gen.requestedTimeToleranceAfter = kCMTimeZero;
            double span = s1 - s0;
            uint32_t count = MAX(1, MIN(240, llround(span * 12 / sp)));
            if (span * 100 / (sp * count) > UINT16_MAX) return BLOODSNAP_MAC_ERR_INVALID_ARG;
            FILE *gif = fopen(dstURL.fileSystemRepresentation, "wbx");
            if (!gif) return BLOODSNAP_MAC_ERR_FAILED;
            BOOL ok = YES;
            for (uint32_t i = 0; i < count; i++) @autoreleasepool {
                CMTime t = CMTimeMakeWithSeconds(s0 + span * i / count, 60000);
                dispatch_semaphore_t ready = dispatch_semaphore_create(0);
                __block id image = nil;
                [gen generateCGImageAsynchronouslyForTime:t completionHandler:^(CGImageRef img, CMTime actual, NSError *err) {
                    (void)actual; (void)err;
                    image = (__bridge id)img;
                    dispatch_semaphore_signal(ready);
                }];
                if (dispatch_semaphore_wait(ready, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC))) {
                    [gen cancelAllCGImageGeneration];
                    ok = NO;
                    break;
                }
                CGImageRef frame = CGImageRetain((__bridge CGImageRef)image);
                if (frame && crop_w > 0 && crop_h > 0) {
                    CGImageRef cropped = CGImageCreateWithImageInRect(frame, CGRectMake(crop_x, crop_y, crop_w, crop_h));
                    CGImageRelease(frame);
                    frame = cropped;
                }
                if (!frame) { ok = NO; break; }
                double cs = span * 100 / (sp * count);
                uint16_t delay = MAX(2, round((i + 1) * cs) - round(i * cs));
                ok = rec_write_gif_frame(gif, frame, delay, i == 0);
                CGImageRelease(frame);
                if (!ok) break;
            }
            if (ok) ok = fputc(0x3b, gif) != EOF;
            if (fclose(gif)) ok = NO;
            return ok ? BLOODSNAP_MAC_OK : BLOODSNAP_MAC_ERR_FAILED;
        }

        /* MP4 trim/speed/crop composition */
        AVMutableComposition *comp = [AVMutableComposition composition];
        CMTimeRange range = CMTimeRangeMake(CMTimeMakeWithSeconds(s0, 60000), CMTimeMakeWithSeconds(s1 - s0, 60000));
        AVMutableCompositionTrack *vComp = [comp addMutableTrackWithMediaType:AVMediaTypeVideo preferredTrackID:kCMPersistentTrackID_Invalid];
        NSError *insErr = nil;
        if (![vComp insertTimeRange:range ofTrack:videoTracks.firstObject atTime:kCMTimeZero error:&insErr]) {
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        NSMutableArray *mixInputs = [NSMutableArray array];
        for (AVAssetTrack *at in audioTracks) {
            CMTimeRange portion = CMTimeRangeGetIntersection(range, at.timeRange);
            if (!CMTIMERANGE_IS_VALID(portion) || CMTIMERANGE_IS_EMPTY(portion)) continue;
            AVMutableCompositionTrack *aComp = [comp addMutableTrackWithMediaType:AVMediaTypeAudio preferredTrackID:kCMPersistentTrackID_Invalid];
            if (![aComp insertTimeRange:portion ofTrack:at atTime:CMTimeSubtract(portion.start, range.start) error:NULL]) return BLOODSNAP_MAC_ERR_FAILED;
            AVMutableAudioMixInputParameters *input = [AVMutableAudioMixInputParameters audioMixInputParametersWithTrack:aComp];
            [input setVolume:1 atTime:kCMTimeZero];
            [mixInputs addObject:input];
        }
        if (fabs(sp - 1.0) > 0.01) {
            CMTime scaledDur = CMTimeMakeWithSeconds((s1 - s0) / sp, 60000);
            [comp scaleTimeRange:CMTimeRangeMake(kCMTimeZero, comp.duration) toDuration:scaledDur];
        }

        bool needsReencode = (fabs(sp - 1.0) > 0.01) || (crop_w > 0 && crop_h > 0) || (audioTracks.count > 1);
        NSString *preset = needsReencode ? AVAssetExportPresetHighestQuality : AVAssetExportPresetPassthrough;
        AVAssetExportSession *session = [[AVAssetExportSession alloc] initWithAsset:comp presetName:preset];
        if (session == nil) return BLOODSNAP_MAC_ERR_FAILED;
        if (mixInputs.count > 1) {
            AVMutableAudioMix *mix = AVMutableAudioMix.audioMix;
            mix.inputParameters = mixInputs;
            session.audioMix = mix;
        }
        session.timeRange = CMTimeRangeMake(kCMTimeZero, comp.duration);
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
        float progress = -1;
        while (dispatch_semaphore_wait(expSem, dispatch_time(DISPATCH_TIME_NOW, 60 * NSEC_PER_SEC))) {
            if (session.progress <= progress) {
                [session cancelExport];
                return BLOODSNAP_MAC_ERR_TIMEOUT;
            }
            progress = session.progress;
        }
        return (session.status == AVAssetExportSessionStatusCompleted) ? BLOODSNAP_MAC_OK : BLOODSNAP_MAC_ERR_FAILED;
    }
}

static BOOL rec_editor_visible(void);

int32_t bloodsnap_mac_rec_export_clip(const uint8_t *src, uint64_t srcLen, const uint8_t *dst, uint64_t dstLen,
                                 double start, double end, double speed, int32_t x, int32_t y, int32_t w, int32_t h, int32_t gif) {
    @autoreleasepool {
        NSString *source = rec_copy_utf8(src, srcLen), *target = rec_copy_utf8(dst, dstLen);
        NSString *ext = gif ? @"gif" : @"mp4";
        if (!source || ![target.pathExtension.lowercaseString isEqual:ext] ||
            [source.stringByResolvingSymlinksInPath isEqual:target.stringByResolvingSymlinksInPath]) return BLOODSNAP_MAC_ERR_INVALID_ARG;
        NSURL *out = [NSURL fileURLWithPath:target];
        NSString *name = [NSString stringWithFormat:@".bloodsnap-%@.%@", NSUUID.UUID.UUIDString, ext];
        NSURL *temp = [out.URLByDeletingLastPathComponent URLByAppendingPathComponent:name];
        int32_t (^encode)(void) = ^{
            return rec_export([NSURL fileURLWithPath:source], temp, start, end, speed, x, y, w, h, gif);
        };
        __block int32_t result = BLOODSNAP_MAC_ERR_FAILED;
        if (NSThread.isMainThread && rec_editor_visible()) {
            NSPanel *progress = [[NSPanel alloc] initWithContentRect:NSMakeRect(0,0,320,60)
                styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:NO];
            progress.title = bloodsnap_ui(@"正在导出", @"正在輸出", @"Exporting");
            NSProgressIndicator *indicator = [[NSProgressIndicator alloc] initWithFrame:NSMakeRect(20,20,280,20)];
            indicator.indeterminate = YES;
            [progress.contentView addSubview:indicator];
            [indicator startAnimation:nil];
            [progress center];
            dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0), ^{
                int32_t status = encode();
                dispatch_async(dispatch_get_main_queue(), ^{
                    result = status;
                    if (NSApp.modalWindow == progress) [NSApp stopModal];
                });
            });
            [NSApp runModalForWindow:progress];
            [progress orderOut:nil];
        } else result = encode();
        if (result == BLOODSNAP_MAC_OK && rename(temp.fileSystemRepresentation, out.fileSystemRepresentation)) result = BLOODSNAP_MAC_ERR_FAILED;
        if (result != BLOODSNAP_MAC_OK) [NSFileManager.defaultManager removeItemAtURL:temp error:NULL];
        return result;
    }
}

/* ---- Live recorder ---- */

static void rec_notice(NSString *message) {
    NSData *body = [message dataUsingEncoding:NSUTF8StringEncoding];
    bloodsnap_mac_show_toast(BLOODSNAP_TOAST_TITLE(""), body.bytes, body.length, 6000);
}

static BOOL rec_low_space(NSString *path) {
    NSNumber *freeBytes = [NSFileManager.defaultManager attributesOfFileSystemForPath:path.stringByDeletingLastPathComponent error:NULL][NSFileSystemFreeSize];
    return freeBytes && freeBytes.unsignedLongLongValue < 128ULL * 1024 * 1024;
}

static BOOL rec_is_active(NSString *path);

void bloodsnap_mac_rec_recover(void) {
    NSOpenPanel *panel = NSOpenPanel.openPanel;
    panel.directoryURL = [NSURL fileURLWithPath:rec_recovered_directory_path()];
    panel.allowedContentTypes = @[UTTypeMPEG4Movie];
    panel.prompt = bloodsnap_ui(@"打开剪辑", @"打開剪輯", @"Open in editor");
    if ([panel runModal] != NSModalResponseOK) return;
    NSData *path = [panel.URL.path dataUsingEncoding:NSUTF8StringEncoding];
    if (rec_is_active(panel.URL.path) || bloodsnap_mac_rec_trim_show(path.bytes, path.length) != BLOODSNAP_MAC_OK)
        rec_notice(bloodsnap_ui(@"录屏尚未完成或没有可恢复的片段", @"錄影尚未完成或沒有可恢復的片段", @"Recording is active or no complete fragments could be recovered"));
}


static NSArray<SCWindow *> *rec_excluded_windows(NSArray<SCWindow *> *windows);
static void rec_hud_started(BOOL mic);
static void rec_hud_paused(BOOL paused);

@interface BloodSnapLiveRecorder : NSObject <SCStreamOutput, SCStreamDelegate, AVCaptureAudioDataOutputSampleBufferDelegate> {
@public
    pthread_mutex_t _mu;
    bool _isGif;
    bool _paused;
    bool _stopped;
    uint32_t _fps;
    uint32_t _frameCount;
    double _startTime;
    double _pauseTime, _resumeTime;
    double _micEnd, _systemEnd;
    bool _stopRequested;
    int64_t _lastVideoTicks;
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
- (void)stopInputs;
- (void)requestStop:(NSString *)reason;
@end

@implementation BloodSnapLiveRecorder

- (instancetype)init {
    self = [super init];
    if (self != nil) {
        pthread_mutex_init(&_mu, NULL);
        _lastVideoTicks = -1;
        _queue = dispatch_queue_create("local.bloodsnap.recording.queue", DISPATCH_QUEUE_SERIAL);
    }
    return self;
}

- (void)dealloc {
    pthread_mutex_destroy(&_mu);
}

- (void)stopInputs {
    pthread_mutex_lock(&_mu);
    _stopped = true;
    pthread_mutex_unlock(&_mu);
    [_micSession stopRunning];
    _micSession = nil;
    if (_stream) {
        [_stream removeStreamOutput:self type:SCStreamOutputTypeScreen error:NULL];
        if (_sysAudioInput) [_stream removeStreamOutput:self type:SCStreamOutputTypeAudio error:NULL];
        [_stream stopCaptureWithCompletionHandler:nil];
        _stream = nil;
    }
}

- (void)requestStop:(NSString *)reason {
    pthread_mutex_lock(&_mu);
    BOOL request = !_stopped && !_stopRequested;
    if (request) _stopRequested = true;
    pthread_mutex_unlock(&_mu);
    if (request) {
        rec_notice(reason);
        bloodsnap_mac_event_push(BLOODSNAP_EVENT_REC_STOP, 0, 0, 0, 0, 0, 0);
    }
}

// ScreenCaptureKit uses host time. Convert microphone timestamps before removing pauses.
- (void)appendAudio:(CMSampleBufferRef)sample to:(AVAssetWriterInput *)input {
    if (!_startTime || !input.isReadyForMoreMediaData || _writer.status != AVAssetWriterStatusWriting) return;
    CMSampleTimingInfo timing;
    if (CMSampleBufferGetSampleTimingInfo(sample, 0, &timing) != noErr) return;
    CMTime pts = timing.presentationTimeStamp;
    if (!CMTIME_IS_NUMERIC(pts)) return;
    BOOL mic = input == _micAudioInput;
    CMClockRef clock = mic ? _micSession.synchronizationClock : NULL;
    if (clock) pts = CMSyncConvertTime(pts, clock, CMClockGetHostTimeClock());
    if (!CMTIME_IS_NUMERIC(pts) || CMTimeGetSeconds(pts) < _resumeTime) return;
    double *end = mic ? &_micEnd : &_systemEnd;
    double start = CMTimeGetSeconds(pts) - _startTime;
    if (start < 0 || start < *end - 0.001) return;
    timing.presentationTimeStamp = CMTimeMakeWithSeconds(MAX(start, *end), 60000);
    timing.decodeTimeStamp = kCMTimeInvalid;
    CMSampleBufferRef adjusted = NULL;
    if (CMSampleBufferCreateCopyWithNewTiming(NULL, sample, 1, &timing, &adjusted) == noErr) {
        if ([input appendSampleBuffer:adjusted]) {
            double duration = CMTimeGetSeconds(CMSampleBufferGetDuration(sample));
            *end = CMTimeGetSeconds(timing.presentationTimeStamp) + (isfinite(duration) ? duration : 0);
        }
        CFRelease(adjusted);
    }
}

- (void)stream:(SCStream *)stream
didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer
        ofType:(SCStreamOutputType)type {
    (void)stream;
    if (sampleBuffer == NULL) return;
    double now = CMTimeGetSeconds(CMSampleBufferGetPresentationTimeStamp(sampleBuffer));

    pthread_mutex_lock(&_mu);
    if (_stopped || _paused || !isfinite(now) || now < _resumeTime) {
        pthread_mutex_unlock(&_mu);
        return;
    }
    if (type == SCStreamOutputTypeAudio) {
        [self appendAudio:sampleBuffer to:_sysAudioInput];
        pthread_mutex_unlock(&_mu);
        return;
    }

    if (type != SCStreamOutputTypeScreen) {
        pthread_mutex_unlock(&_mu);
        return;
    }
    CVImageBufferRef pb = CMSampleBufferGetImageBuffer(sampleBuffer);
    NSArray *info = (__bridge NSArray *)CMSampleBufferGetSampleAttachmentsArray(sampleBuffer, false);
    NSNumber *status = info.firstObject[SCStreamFrameInfoStatus];
    if (pb == NULL || (status && status.integerValue != SCFrameStatusComplete)) {
        pthread_mutex_unlock(&_mu);
        return;
    }

    if (_writer.status == AVAssetWriterStatusWriting && _videoInput.isReadyForMoreMediaData) {
        if (!_startTime) _startTime = now;
        int64_t ticks = (int64_t)llround((now - _startTime) * 60000.0);
        if (ticks > _lastVideoTicks && [_adaptor appendPixelBuffer:pb withPresentationTime:CMTimeMake(ticks, 60000)]) {
            _lastVideoTicks = ticks;
            _frameCount += 1u;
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
    if (!_stopped && !_paused) [self appendAudio:sampleBuffer to:_micAudioInput];
    pthread_mutex_unlock(&_mu);
}

- (void)stream:(SCStream *)stream didStopWithError:(NSError *)error {
    (void)stream;
    (void)error;
    dispatch_async(dispatch_get_main_queue(), ^{
        [self requestStop:bloodsnap_ui(@"屏幕采集中断，正在保存已录片段", @"螢幕擷取中斷，正在儲存已錄片段", @"Capture interrupted. Saving recorded footage.")];
    });
}

@end

static BloodSnapLiveRecorder *g_recorder = nil;
static BOOL rec_is_active(NSString *path) { return [path isEqual:g_recorder.outputPath]; }

int32_t bloodsnap_mac_rec_mic_enabled(void) {
    return [NSUserDefaults.standardUserDefaults boolForKey:@"BloodSnap.mic"];
}

void bloodsnap_mac_rec_cancel_live(void) {
    BloodSnapLiveRecorder *rec = g_recorder;
    g_recorder = nil;
    [rec stopInputs];
    if (rec.writer.status == AVAssetWriterStatusWriting) [rec.writer cancelWriting];
}

static BOOL rec_open_writer(BloodSnapLiveRecorder *rec, uint32_t width, uint32_t height, BOOL system, BOOL mic) {
    NSURL *url = [NSURL fileURLWithPath:rec.outputPath];
    AVAssetWriter *writer = [AVAssetWriter assetWriterWithURL:url fileType:AVFileTypeMPEG4 error:NULL];
    if (!writer) return NO;
    writer.movieFragmentInterval = CMTimeMake(10, 1);
    if (@available(macOS 14, *)) writer.initialMovieFragmentInterval = CMTimeMake(2, 1);
    NSDictionary *settings = @{
        AVVideoCodecKey: AVVideoCodecTypeH264,
        AVVideoWidthKey: @(width), AVVideoHeightKey: @(height),
        AVVideoCompressionPropertiesKey: @{
            AVVideoAverageBitRateKey: @(MAX(2000000u, width * height * 4)),
            AVVideoExpectedSourceFrameRateKey: @(rec->_fps),
            AVVideoMaxKeyFrameIntervalDurationKey: @2,
            AVVideoProfileLevelKey: AVVideoProfileLevelH264HighAutoLevel,
        },
    };
    rec.videoInput = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo outputSettings:settings];
    rec.videoInput.expectsMediaDataInRealTime = YES;
    rec.adaptor = [AVAssetWriterInputPixelBufferAdaptor assetWriterInputPixelBufferAdaptorWithAssetWriterInput:rec.videoInput
        sourcePixelBufferAttributes:@{(id)kCVPixelBufferPixelFormatTypeKey:@(kCVPixelFormatType_32BGRA),
                                      (id)kCVPixelBufferWidthKey:@(width), (id)kCVPixelBufferHeightKey:@(height)}];
    if (![writer canAddInput:rec.videoInput]) return NO;
    [writer addInput:rec.videoInput];
    for (int i = 0; i < 2; i++) {
        if (!(i ? mic : system)) continue;
        NSDictionary *audio = @{AVFormatIDKey:@(kAudioFormatMPEG4AAC), AVSampleRateKey:@48000,
                                AVNumberOfChannelsKey:@2, AVEncoderBitRateKey:@128000};
        AVAssetWriterInput *input = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeAudio outputSettings:audio];
        input.expectsMediaDataInRealTime = YES;
        if (![writer canAddInput:input]) return NO;
        [writer addInput:input];
        if (i) rec.micAudioInput = input;
        else rec.sysAudioInput = input;
    }
    if (![writer startWriting]) return NO;
    [writer startSessionAtSourceTime:kCMTimeZero];
    rec.writer = writer;
    return YES;
}

int32_t bloodsnap_mac_rec_start_live(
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
        if (g_recorder || !path || !isfinite(x) || !isfinite(y) || !isfinite(w) || !isfinite(h) || w < 32.0 || h < 32.0) return BLOODSNAP_MAC_ERR_INVALID_ARG;
        if (is_gif) capture_mic = capture_sys_audio = 0;
        capture_sys_audio = capture_sys_audio && [NSUserDefaults.standardUserDefaults boolForKey:@"BloodSnap.systemAudio"];
        if (rec_low_space(path)) {
            dispatch_async(dispatch_get_main_queue(), ^{
                rec_notice(bloodsnap_ui(@"磁盘空间不足，请至少腾出 128 MB", @"磁碟空間不足，請至少騰出 128 MB", @"Low disk space. Free at least 128 MB before recording."));
            });
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        if (capture_mic && [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio] != AVAuthorizationStatusAuthorized) return BLOODSNAP_MAC_ERR_NO_PERMISSION;
        if (!CGPreflightScreenCaptureAccess()) return BLOODSNAP_MAC_ERR_NO_PERMISSION;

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
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        SCDisplay *disp = shareable.displays.firstObject;
        if (display_id != 0u) {
            for (SCDisplay *d in shareable.displays) {
                if (d.displayID == display_id) { disp = d; break; }
            }
        }

        if (display_id && disp.displayID != display_id) return BLOODSNAP_MAC_ERR_FAILED;
        CGRect screen = CGDisplayBounds(disp.displayID);
        double scale = CGDisplayPixelsWide(disp.displayID) / MAX(1.0, screen.size.width);
        for (NSScreen *s in NSScreen.screens) {
            if ([s.deviceDescription[@"NSScreenNumber"] unsignedIntValue] == disp.displayID) scale = s.backingScaleFactor;
        }
        if ([NSFileManager.defaultManager fileExistsAtPath:path]) {
            path = [[path.stringByDeletingPathExtension stringByAppendingFormat:@"-%@",NSUUID.UUID.UUIDString] stringByAppendingPathExtension:path.pathExtension];
        }
        if (w * scale > 16384 || h * scale > 16384) return BLOODSNAP_MAC_ERR_INVALID_ARG;
        NSArray *exclude = rec_excluded_windows(shareable.windows);
        if (!exclude) return BLOODSNAP_MAC_ERR_FAILED;
        uint32_t pxW = ((uint32_t)llround(w * scale)) & ~1u;
        uint32_t pxH = ((uint32_t)llround(h * scale)) & ~1u;
        if (pxW < 32u) pxW = 32u;
        if (pxH < 32u) pxH = 32u;

        BloodSnapLiveRecorder *rec = [[BloodSnapLiveRecorder alloc] init];
        rec->_isGif = (is_gif != 0);
        rec->_fps = (fps < 5u) ? (is_gif ? 15u : 30u) : ((fps > 120u) ? 120u : fps);
        rec.outputPath = path;

        if (!rec_open_writer(rec, pxW, pxH, capture_sys_audio, capture_mic)) return BLOODSNAP_MAC_ERR_FAILED;

        SCContentFilter *filter = [[SCContentFilter alloc] initWithDisplay:disp excludingWindows:exclude];
        SCStreamConfiguration *cfg = [[SCStreamConfiguration alloc] init];
        cfg.sourceRect = CGRectMake(x - screen.origin.x, y - screen.origin.y, w, h);
        cfg.width = pxW;
        cfg.height = pxH;
        cfg.pixelFormat = kCVPixelFormatType_32BGRA;
        cfg.queueDepth = 3;
        cfg.showsCursor = YES;
        cfg.capturesAudio = (!rec->_isGif && capture_sys_audio != 0);
        cfg.sampleRate = 48000;
        cfg.channelCount = 2;
        cfg.minimumFrameInterval = CMTimeMake(1, (int32_t)rec->_fps);

        SCStream *stream = [[SCStream alloc] initWithFilter:filter configuration:cfg delegate:rec];
        NSError *outErr = nil;
        rec.stream = stream;
        g_recorder = rec;
        if (![stream addStreamOutput:rec type:SCStreamOutputTypeScreen sampleHandlerQueue:rec.queue error:&outErr] ||
            (cfg.capturesAudio && ![stream addStreamOutput:rec type:SCStreamOutputTypeAudio sampleHandlerQueue:rec.queue error:&outErr])) {
            bloodsnap_mac_rec_cancel_live();
            return BLOODSNAP_MAC_ERR_FAILED;
        }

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
            if (!rec.micSession.running) {
                bloodsnap_mac_rec_cancel_live();
                return BLOODSNAP_MAC_ERR_FAILED;
            }
        }

        __block NSError *sErr = nil;
        dispatch_semaphore_t startSem = dispatch_semaphore_create(0);
        [stream startCaptureWithCompletionHandler:^(NSError *err) {
            sErr = err;
            dispatch_semaphore_signal(startSem);
        }];
        if (dispatch_semaphore_wait(startSem, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC)) != 0 || sErr != nil) {
            bloodsnap_mac_rec_cancel_live();
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        rec_hud_started(capture_mic != 0);
        return BLOODSNAP_MAC_OK;
    }
}

static int32_t rec_toggle_at(double now) {
    BloodSnapLiveRecorder *rec = g_recorder;
    if (rec == nil) return BLOODSNAP_MAC_ERR_NOT_FOUND;
    pthread_mutex_lock(&rec->_mu);
    if (!rec->_paused) rec->_pauseTime = now;
    else {
        rec->_resumeTime = now;
        if (rec->_startTime) rec->_startTime += now - rec->_pauseTime;
    }
    rec->_paused = !rec->_paused;
    int32_t paused = rec->_paused ? 1 : 0;
    pthread_mutex_unlock(&rec->_mu);
    rec_hud_paused(paused);
    return paused;
}

int32_t bloodsnap_mac_rec_pause_toggle(void) {
    return rec_toggle_at(CACurrentMediaTime());
}

int32_t bloodsnap_mac_rec_stop_live(
    uint32_t *out_frames,
    double *out_duration_sec,
    uint64_t *out_token,
    uint64_t *out_len
) {
    @autoreleasepool {
        if (out_frames == NULL || out_duration_sec == NULL || out_token == NULL || out_len == NULL) {
            return BLOODSNAP_MAC_ERR_INVALID_ARG;
        }
        *out_frames = 0u;
        *out_duration_sec = 0.0;
        *out_token = 0u;
        *out_len = 0u;

        BloodSnapLiveRecorder *rec = g_recorder;
        g_recorder = nil;
        if (rec == nil) return BLOODSNAP_MAC_ERR_NOT_FOUND;

        double stop = CACurrentMediaTime();
        [rec stopInputs];
        uint32_t frames = rec->_frameCount;
        double dur = MAX((rec->_paused ? rec->_pauseTime : stop) - rec->_startTime, rec->_lastVideoTicks / 60000.0 + 1.0 / rec->_fps);
        NSString *finalPath = rec.outputPath;
        if (rec.writer.status != AVAssetWriterStatusWriting) {
            dispatch_async(dispatch_get_main_queue(), ^{
                rec_notice(bloodsnap_ui(@"录制写入失败，请从“恢复录屏”检查已写入片段", @"錄影寫入失敗，請從「恢復錄影」檢查已寫入片段", @"Writing failed. Check Recover Recordings for saved fragments."));
            });
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        if (!frames) {
            [rec.writer cancelWriting];
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        {
            [rec.writer endSessionAtSourceTime:CMTimeMakeWithSeconds(dur, 60000)];
            [rec.videoInput markAsFinished];
            [rec.sysAudioInput markAsFinished];
            [rec.micAudioInput markAsFinished];
            dispatch_semaphore_t finSem = dispatch_semaphore_create(0);
            [rec.writer finishWritingWithCompletionHandler:^{
                dispatch_semaphore_signal(finSem);
            }];
            if (dispatch_semaphore_wait(finSem, dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC))) return BLOODSNAP_MAC_ERR_TIMEOUT;
            if (rec.writer.status != AVAssetWriterStatusCompleted) return BLOODSNAP_MAC_ERR_FAILED;
        }

        *out_frames = frames;
        *out_duration_sec = dur;
        NSData *utf8 = [finalPath dataUsingEncoding:NSUTF8StringEncoding];
        return bloodsnap_mac_buf_store_bytes(utf8.bytes, (uint64_t)utf8.length, out_token, out_len);
    }
}

/* ---- Click-Through Recording Frame HUD & Trim Preview Window (AVPlayerLayer) ---- */

@interface BloodSnapRecBorderView : NSView
@end

@implementation BloodSnapRecBorderView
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

#import "recording_ink.h"

@interface BloodSnapRecHudController : NSObject
@property (nonatomic, strong) NSWindow *inkWin;
@property (nonatomic, strong) BloodSnapRecordingInk *ink;
@property (nonatomic, strong) NSPopUpButton *micPicker;
@property (nonatomic, strong) NSButton *pause;
@property (nonatomic, strong) NSTimer *clock;
@property (nonatomic, strong) NSWindow *borderWin;
@property (nonatomic, strong) NSPanel *barPanel;
@property (nonatomic, strong) NSTextField *timerLabel;
@end

@implementation BloodSnapRecHudController
- (void)selectMic:(NSPopUpButton *)picker {
    AVCaptureSession *session = g_recorder.micSession;
    AVCaptureDeviceInput *previous = (id)session.inputs.firstObject;
    AVCaptureDevice *device = [AVCaptureDevice deviceWithUniqueID:picker.selectedItem.representedObject];
    AVCaptureDeviceInput *next = device ? [AVCaptureDeviceInput deviceInputWithDevice:device error:NULL] : nil;
    [session beginConfiguration];
    if (previous) [session removeInput:previous];
    BOOL ok = next && [session canAddInput:next];
    if (ok) [session addInput:next];
    else if (previous && [session canAddInput:previous]) [session addInput:previous];
    [session commitConfiguration];
    if (!ok) {
        [picker selectItemAtIndex:[picker indexOfItemWithRepresentedObject:previous.device.uniqueID]];
        rec_notice(bloodsnap_ui(@"无法切换麦克风", @"無法切換麥克風", @"Cannot switch microphones"));
    }
}
- (void)onPause:(id)sender { (void)sender; bloodsnap_mac_event_push(BLOODSNAP_EVENT_REC_PAUSE_TOGGLE, 0, 0, 0, 0, 0, 0); }
- (void)onStop:(id)sender  { (void)sender; bloodsnap_mac_event_push(BLOODSNAP_EVENT_REC_STOP, 0, 0, 0, 0, 0, 0); }
- (void)onCancel:(id)sender { (void)sender; bloodsnap_mac_event_push(BLOODSNAP_EVENT_REC_CANCEL, 0, 0, 0, 0, 0, 0); }
@end

static BloodSnapRecHudController *g_rec_hud = nil;

static NSArray<SCWindow *> *rec_excluded_windows(NSArray<SCWindow *> *windows) {
    if (!g_rec_hud) return @[];
    NSMutableArray *excluded = [NSMutableArray array];
    for (SCWindow *window in windows) {
        if (window.windowID == g_rec_hud.barPanel.windowNumber || window.windowID == g_rec_hud.borderWin.windowNumber)
            [excluded addObject:window];
    }
    return excluded.count == 2 ? excluded : nil;
}

static void rec_hud_started(BOOL mic) {
    if (!g_rec_hud) return;
    if (g_recorder.sysAudioInput) g_rec_hud.barPanel.title = bloodsnap_ui(@"录屏 · 系统声音", @"錄影 · 系統聲音", @"Recording · System audio");
    if (mic) {
        NSPopUpButton *picker = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(298,6,176,26) pullsDown:NO];
        picker.accessibilityLabel = bloodsnap_ui(@"麦克风", @"麥克風", @"Microphone");
        picker.target = g_rec_hud;
        picker.action = @selector(selectMic:);
        AVCaptureDeviceInput *current = (id)g_recorder.micSession.inputs.firstObject;
        AVCaptureDeviceDiscoverySession *devices = [AVCaptureDeviceDiscoverySession discoverySessionWithDeviceTypes:@[AVCaptureDeviceTypeMicrophone, AVCaptureDeviceTypeExternal] mediaType:AVMediaTypeAudio position:AVCaptureDevicePositionUnspecified];
        for (AVCaptureDevice *device in devices.devices) {
            NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:device.localizedName action:nil keyEquivalent:@""];
            item.image = [NSImage imageWithSystemSymbolName:@"mic.fill" accessibilityDescription:picker.accessibilityLabel];
            item.representedObject = device.uniqueID;
            [picker.menu addItem:item];
        }
        [picker selectItemAtIndex:[picker indexOfItemWithRepresentedObject:current.device.uniqueID]];
        g_rec_hud.micPicker = picker;
        g_rec_hud.ink.micPicker = picker;
        [g_rec_hud.barPanel.contentView addSubview:picker positioned:NSWindowBelow relativeTo:g_rec_hud.ink.text];
    }
    __block double nextCheck = 0;
    g_rec_hud.clock = [NSTimer scheduledTimerWithTimeInterval:0.25 repeats:YES block:^(NSTimer *timer) {
        BloodSnapLiveRecorder *rec = g_recorder;
        if (!rec) { [timer invalidate]; return; }
        pthread_mutex_lock(&rec->_mu);
        int seconds = rec->_startTime ? (int)((rec->_paused ? rec->_pauseTime : CACurrentMediaTime()) - rec->_startTime) : 0;
        pthread_mutex_unlock(&rec->_mu);
        g_rec_hud.timerLabel.stringValue = [NSString stringWithFormat:@"%02d:%02d:%02d", seconds/3600, seconds/60%60, seconds%60];
        if (CACurrentMediaTime() < nextCheck) return;
        nextCheck = CACurrentMediaTime() + 2;
        if (rec_low_space(rec.outputPath)) [rec requestStop:bloodsnap_ui(@"磁盘空间不足，已停止录屏并尝试保存", @"磁碟空間不足，已停止錄影並嘗試儲存", @"Low disk space. Stopping and saving recording.")];
        else if (rec.writer.status == AVAssetWriterStatusFailed) [rec requestStop:bloodsnap_ui(@"无法继续写入录屏", @"無法繼續寫入錄影", @"Recording could not be written")];
        else if (rec.micSession && (!rec.micSession.running || ![(AVCaptureDeviceInput *)rec.micSession.inputs.firstObject device].connected))
            [rec requestStop:bloodsnap_ui(@"麦克风已断开，正在保存录屏", @"麥克風已斷開，正在儲存錄影", @"Microphone disconnected. Saving recording.")];
    }];
}

static void rec_hud_paused(BOOL paused) {
    g_rec_hud.pause.title = paused ? bloodsnap_ui(@"继续", @"繼續", @"Resume") : bloodsnap_ui(@"暂停", @"暫停", @"Pause");
    g_rec_hud.pause.image = [NSImage imageWithSystemSymbolName:paused ? @"play.fill" : @"pause.fill" accessibilityDescription:nil];
    g_rec_hud.timerLabel.textColor = paused ? NSColor.secondaryLabelColor : NSColor.systemRedColor;
}

int32_t bloodsnap_mac_rec_hud_show(double x, double y, double w, double h, uint32_t countdown_sec) {
    @autoreleasepool {
        if (NSApp == nil) return BLOODSNAP_MAC_ERR_NO_APP;
        bloodsnap_mac_rec_hud_close();

        CGFloat screenH = CGRectGetHeight(CGDisplayBounds(CGMainDisplayID()));
        CGFloat cocoaY = screenH - (CGFloat)(y + h);

        BloodSnapRecHudController *ctrl = [[BloodSnapRecHudController alloc] init];
        NSWindow *border = [[NSWindow alloc] initWithContentRect:NSMakeRect((CGFloat)x - 3.0, cocoaY - 3.0, (CGFloat)w + 6.0, (CGFloat)h + 6.0)
                                                       styleMask:NSWindowStyleMaskBorderless
                                                         backing:NSBackingStoreBuffered
                                                           defer:NO];
        border.opaque = NO;
        border.releasedWhenClosed = NO;
        border.backgroundColor = [NSColor clearColor];
        border.ignoresMouseEvents = YES;
        border.level = NSFloatingWindowLevel;
        border.contentView = [[BloodSnapRecBorderView alloc] initWithFrame:NSMakeRect(0, 0, (CGFloat)w + 6.0, (CGFloat)h + 6.0)];

        NSWindow *inkWin = [[NSWindow alloc] initWithContentRect:NSMakeRect(x, cocoaY, w, h)
            styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
        inkWin.opaque = NO;
        inkWin.backgroundColor = NSColor.clearColor;
        inkWin.hasShadow = NO;
        inkWin.ignoresMouseEvents = YES;
        inkWin.releasedWhenClosed = NO;
        inkWin.level = NSFloatingWindowLevel;
        ctrl.inkWin = inkWin;
        ctrl.ink = [[BloodSnapRecordingInk alloc] initWithFrame:NSMakeRect(0,0,w,h)];
        inkWin.contentView = ctrl.ink;
        NSPanel *bar = [[NSPanel alloc] initWithContentRect:NSMakeRect(x, cocoaY - 106, 484, 74)
                                                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskNonactivatingPanel)
                                                    backing:NSBackingStoreBuffered
                                                      defer:NO];
        bar.title = bloodsnap_ui(@"正在录屏", @"正在錄影", @"Recording");
        bar.level = NSFloatingWindowLevel + 1;
        bar.hidesOnDeactivate = NO;
        bar.releasedWhenClosed = NO;
        for (NSWindow *win in @[bar, border, inkWin]) win.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
        for (NSScreen *s in NSScreen.screens) {
            if (!NSPointInRect(NSMakePoint(x + w/2, cocoaY + h/2), s.frame)) continue;
            NSRect frame = bar.frame, visible = s.visibleFrame;
            if (NSMinY(frame) < NSMinY(visible)) frame.origin.y = cocoaY + h + 6;
            frame.origin.y = MIN(NSMaxY(visible)-frame.size.height, MAX(NSMinY(visible), frame.origin.y));
            frame.origin.x = MIN(NSMaxX(visible)-frame.size.width, MAX(NSMinX(visible), frame.origin.x));
            [bar setFrame:frame display:NO];
            break;
        }
        bar.floatingPanel = YES;

        NSView *cv = bar.contentView;
        NSTextField *lbl = [NSTextField labelWithString:(countdown_sec > 0u ? [NSString stringWithFormat:@"%us", countdown_sec] : @"REC")];
        lbl.frame = NSMakeRect(10, 9, 72, 20);
        lbl.textColor = [NSColor systemRedColor];
        lbl.font = [NSFont monospacedDigitSystemFontOfSize:12.0 weight:NSFontWeightBold];
        [cv addSubview:lbl];

        NSButton *pauseBtn = [[NSButton alloc] initWithFrame:NSMakeRect(82, 6, 90, 26)];
        ctrl.pause = pauseBtn;
        pauseBtn.title = bloodsnap_ui(@"暂停", @"暫停", @"Pause");
        pauseBtn.bezelStyle = NSBezelStyleRounded;
        pauseBtn.target = ctrl;
        pauseBtn.action = @selector(onPause:);
        [cv addSubview:pauseBtn];

        NSButton *stopBtn = [[NSButton alloc] initWithFrame:NSMakeRect(174, 6, 76, 26)];
        stopBtn.title = bloodsnap_ui(@"完成", @"完成", @"Finish");
        stopBtn.bezelStyle = NSBezelStyleRounded;
        stopBtn.target = ctrl;
        stopBtn.action = @selector(onStop:);
        [cv addSubview:stopBtn];

        NSButton *cancelBtn = [[NSButton alloc] initWithFrame:NSMakeRect(252, 6, 42, 26)];
        cancelBtn.title = bloodsnap_ui(@"取消", @"取消", @"Cancel");
        cancelBtn.bezelStyle = NSBezelStyleRounded;
        cancelBtn.target = ctrl;
        cancelBtn.action = @selector(onCancel:);
        pauseBtn.image = [NSImage imageWithSystemSymbolName:@"pause.fill" accessibilityDescription:nil];
        stopBtn.image = [NSImage imageWithSystemSymbolName:@"stop.fill" accessibilityDescription:nil];
        pauseBtn.imagePosition = stopBtn.imagePosition = NSImageLeading;
        stopBtn.bezelColor = NSColor.systemBlueColor;
        cancelBtn.image = [NSImage imageWithSystemSymbolName:@"trash" accessibilityDescription:cancelBtn.title];
        cancelBtn.imagePosition = NSImageOnly;
        cancelBtn.toolTip = cancelBtn.title;
        [cv addSubview:cancelBtn];

        NSPopUpButton *tools = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(8,40,138,28) pullsDown:NO];
        [tools addItemsWithTitles:@[bloodsnap_ui(@"操作屏幕",@"操作螢幕",@"Interact"), bloodsnap_ui(@"画笔",@"畫筆",@"Pen"),
            bloodsnap_ui(@"荧光笔",@"螢光筆",@"Highlighter"), bloodsnap_ui(@"箭头",@"箭頭",@"Arrow"),
            bloodsnap_ui(@"矩形",@"矩形",@"Rectangle"), bloodsnap_ui(@"椭圆",@"橢圓",@"Ellipse"),
            bloodsnap_ui(@"序号",@"序號",@"Step"), bloodsnap_ui(@"文字",@"文字",@"Text"), bloodsnap_ui(@"聚光灯",@"聚光燈",@"Spotlight")]];
        NSArray *symbols = @[@"cursorarrow", @"pencil", @"highlighter", @"arrow.up.right", @"rectangle", @"oval", @"1.circle", @"textformat", @"flashlight.on.fill"];
        for (NSInteger i = 0; i < tools.numberOfItems; i++)
            [tools itemAtIndex:i].image = [NSImage imageWithSystemSymbolName:symbols[i] accessibilityDescription:nil];
        tools.target = ctrl.ink;
        tools.action = @selector(choose:);
        [cv addSubview:tools];
        ctrl.ink.fade = [NSButton checkboxWithTitle:bloodsnap_ui(@"渐隐 2.6 秒", @"漸隱 2.6 秒", @"Fade 2.6 s") target:nil action:nil];
        ctrl.ink.fade.frame = NSMakeRect(152,42,118,24);
        [cv addSubview:ctrl.ink.fade];
        NSButton *undo = [NSButton buttonWithTitle:bloodsnap_ui(@"撤销", @"復原", @"Undo") target:ctrl.ink action:@selector(undo:)];
        undo.frame = NSMakeRect(272,40,94,26);
        [cv addSubview:undo];
        NSButton *clear = [NSButton buttonWithTitle:bloodsnap_ui(@"清空", @"清空", @"Clear") target:ctrl.ink action:@selector(clear:)];
        clear.frame = NSMakeRect(370,40,104,26);
        undo.image = [NSImage imageWithSystemSymbolName:@"arrow.uturn.backward" accessibilityDescription:nil];
        clear.image = [NSImage imageWithSystemSymbolName:@"eraser" accessibilityDescription:nil];
        undo.imagePosition = clear.imagePosition = NSImageLeading;
        [cv addSubview:clear];
        ctrl.ink.text = [NSTextField textFieldWithString:@""];
        ctrl.ink.text.placeholderString = bloodsnap_ui(@"输入文字再点击画面", @"輸入文字再點擊畫面", @"Type, then click video");
        ctrl.ink.text.frame = NSMakeRect(298,8,176,24);
        ctrl.ink.text.hidden = YES;
        [cv addSubview:ctrl.ink.text];
        ctrl.borderWin = border;
        ctrl.barPanel = bar;
        ctrl.timerLabel = lbl;
        g_rec_hud = ctrl;
        [border orderFrontRegardless];
        [inkWin orderFrontRegardless];
        [bar orderFrontRegardless];
        return BLOODSNAP_MAC_OK;
    }
}

void bloodsnap_mac_rec_hud_close(void) {
    @autoreleasepool {
        BloodSnapRecHudController *ctrl = g_rec_hud;
        g_rec_hud = nil;
        if (ctrl != nil) {
            [ctrl.clock invalidate];
            [ctrl.ink clear:nil];
            [ctrl.inkWin close];
            [ctrl.borderWin orderOut:nil];
            [ctrl.borderWin close];
            [ctrl.barPanel orderOut:nil];
            [ctrl.barPanel close];
        }
    }
}

@interface BloodSnapTrimWindowController : NSObject <NSWindowDelegate>
@property (nonatomic, strong) NSWindow *window;
@property (nonatomic, strong) AVPlayer *player;
@property (nonatomic, strong) NSSlider *startSlider;
@property (nonatomic, strong) NSSlider *endSlider;
@property (nonatomic, strong) NSSlider *timeline;
@property (nonatomic, strong) NSTextField *startField, *endField;
@property (nonatomic, strong) id playbackObserver;
@property (nonatomic, strong) NSButton *playButton;
@property (nonatomic, copy) NSString *mediaPath;
@property (nonatomic, strong) NSTextField *rangeLabel;
@property (nonatomic, strong) NSPopUpButton *speed;
@end

static BloodSnapTrimWindowController *g_trim_ctrl = nil;
static BOOL rec_editor_visible(void) { return g_trim_ctrl.window.visible; }

@implementation BloodSnapTrimWindowController
- (void)stopPreview {
    [_player pause];
    if (_playbackObserver) [_player removeTimeObserver:_playbackObserver];
    _playbackObserver = nil;
    [_player replaceCurrentItemWithPlayerItem:nil];
}
- (void)updateTime:(double)time {
    _timeline.doubleValue = time;
    double length = (_endSlider.doubleValue - _startSlider.doubleValue) * 100 / _speed.selectedItem.tag;
    _rangeLabel.stringValue = [NSString stringWithFormat:@"%02d:%02d:%06.3f   →   %.2f s", (int)time/3600, (int)time/60%60, fmod(time,60), length];
    _playButton.image = [NSImage imageWithSystemSymbolName:_player.rate > 0 ? @"pause.fill" : @"play.fill" accessibilityDescription:nil];
}
- (void)scrub:(NSSlider *)slider {
    [_player pause];
    double time = MAX(_startSlider.doubleValue, MIN(slider.doubleValue, _endSlider.doubleValue));
    [self updateTime:time];
    [_player seekToTime:CMTimeMakeWithSeconds(time,60000) toleranceBefore:kCMTimeZero toleranceAfter:kCMTimeZero];
}
- (void)changeSpeed:(NSPopUpButton *)speed {
    if (_player.rate > 0) _player.rate = speed.selectedItem.tag/100.0f;
    [self updateTime:_timeline.doubleValue];
}
- (void)editTime:(NSTextField *)field {
    NSSlider *slider = field == _startField ? _startSlider : _endSlider;
    slider.doubleValue = field.doubleValue;
    [self updateRange:slider];
}
- (void)windowDidResize:(NSNotification *)note {
    (void)note;
    CGFloat midpoint = NSMidX(_window.contentView.bounds);
    _startSlider.frame = NSMakeRect(16,72,floor(midpoint)-30,22);
    _endSlider.frame = NSMakeRect(floor(midpoint)+14,72,ceil(midpoint)-30,22);
    _endField.frame = NSMakeRect(NSMinX(_endSlider.frame)+100, 98, 120, 24);
}
- (void)updateRange:(NSSlider *)sender {
    [_player pause];
    double gap = MIN(1.0/30, _endSlider.maxValue);
    if (sender == _startSlider) _startSlider.doubleValue = MIN(_startSlider.doubleValue, _endSlider.doubleValue - gap);
    else _endSlider.doubleValue = MAX(_endSlider.doubleValue, _startSlider.doubleValue + gap);
    _startField.doubleValue = _startSlider.doubleValue;
    _endField.doubleValue = _endSlider.doubleValue;
    _player.currentItem.forwardPlaybackEndTime = CMTimeMakeWithSeconds(_endSlider.doubleValue, 60000);
    double time = sender == _endSlider ? _endSlider.doubleValue - gap : _startSlider.doubleValue;
    [self updateTime:time];
    [_player seekToTime:CMTimeMakeWithSeconds(time, 60000) toleranceBefore:kCMTimeZero toleranceAfter:kCMTimeZero];
}
- (void)onPlayPause:(id)sender {
    (void)sender;
    if (_player.rate > 0) { [_player pause]; return; }
    double time = CMTimeGetSeconds(_player.currentTime);
    if (time < _startSlider.doubleValue || time >= _endSlider.doubleValue - 1.0/30) {
        [_player seekToTime:CMTimeMakeWithSeconds(_startSlider.doubleValue,60000) toleranceBefore:kCMTimeZero toleranceAfter:kCMTimeZero];
    }
    [_player playImmediatelyAtRate:_speed.selectedItem.tag / 100.0f];
}
- (void)onExportMP4:(id)sender {
    (void)sender;
    int64_t sMs = (int64_t)llround(self.startSlider.doubleValue * 1000.0);
    int64_t eMs = (int64_t)llround(self.endSlider.doubleValue * 1000.0);
    NSData *p = [self.mediaPath dataUsingEncoding:NSUTF8StringEncoding];
    bloodsnap_mac_event_push_bytes(BLOODSNAP_EVENT_REC_TRIM_EXPORT, sMs, eMs, 0, _speed.selectedItem.tag, (const uint8_t *)p.bytes, (uint64_t)p.length);
}
- (void)onExportGIF:(id)sender {
    (void)sender;
    int64_t sMs = (int64_t)llround(self.startSlider.doubleValue * 1000.0);
    int64_t eMs = (int64_t)llround(self.endSlider.doubleValue * 1000.0);
    NSData *p = [self.mediaPath dataUsingEncoding:NSUTF8StringEncoding];
    bloodsnap_mac_event_push_bytes(BLOODSNAP_EVENT_REC_TRIM_EXPORT, sMs, eMs, 1, _speed.selectedItem.tag, (const uint8_t *)p.bytes, (uint64_t)p.length);
}
- (void)windowWillClose:(NSNotification *)notification {
    (void)notification;
    _window.delegate = nil;
    [self stopPreview];
    if (g_trim_ctrl == self) g_trim_ctrl = nil;
    bloodsnap_mac_event_push(BLOODSNAP_EVENT_REC_TRIM_CLOSED, 0, 0, 0, 0, 0, 0);
}
@end

int32_t bloodsnap_mac_rec_trim_show(const uint8_t *media_path, uint64_t media_path_len) {
    @autoreleasepool {
        if (NSApp == nil) return BLOODSNAP_MAC_ERR_NO_APP;
        NSString *path = rec_copy_utf8(media_path, media_path_len);
        if (path == nil) return BLOODSNAP_MAC_ERR_INVALID_ARG;
        AVURLAsset *asset = [AVURLAsset URLAssetWithURL:[NSURL fileURLWithPath:path] options:@{AVURLAssetPreferPreciseDurationAndTimingKey:@YES}];
        double duration = CMTimeGetSeconds(asset.duration);
        if (!isfinite(duration) || duration < 0.001) return BLOODSNAP_MAC_ERR_FAILED;
        bloodsnap_mac_rec_trim_close();

        BloodSnapTrimWindowController *ctrl = [[BloodSnapTrimWindowController alloc] init];
        ctrl.mediaPath = path;
        NSWindow *win = [[NSWindow alloc] initWithContentRect:NSMakeRect(240, 200, 640, 496)
                                                    styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable)
                                                      backing:NSBackingStoreBuffered
                                                        defer:NO];
        win.title = bloodsnap_ui(@"剪辑和导出", @"剪輯與輸出", @"Trim and export");
        win.contentMinSize = NSMakeSize(640,496);
        win.releasedWhenClosed = NO;
        win.delegate = ctrl;

        NSView *cv = win.contentView;
        NSView *playerHost = [[NSView alloc] initWithFrame:NSMakeRect(16, 160, 608, 320)];
        playerHost.wantsLayer = YES;
        playerHost.layer.backgroundColor = [NSColor blackColor].CGColor;
        playerHost.layer.cornerRadius = 10.0;
        playerHost.layer.masksToBounds = YES;
        playerHost.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        AVPlayer *player = [AVPlayer playerWithPlayerItem:[AVPlayerItem playerItemWithAsset:asset]];
        AVPlayerLayer *pLayer = [AVPlayerLayer playerLayerWithPlayer:player];
        pLayer.frame = playerHost.bounds;
        pLayer.autoresizingMask = kCALayerWidthSizable | kCALayerHeightSizable;
        pLayer.videoGravity = AVLayerVideoGravityResizeAspect;
        [playerHost.layer addSublayer:pLayer];
        [cv addSubview:playerHost];

        NSSlider *sSlider = [NSSlider sliderWithValue:0.0 minValue:0.0 maxValue:duration target:ctrl action:@selector(updateRange:)];
        sSlider.frame = NSMakeRect(16, 72, 290, 22);
        sSlider.accessibilityLabel = bloodsnap_ui(@"起点（秒）", @"起點（秒）", @"Start in seconds");
        sSlider.toolTip = sSlider.accessibilityLabel;
        [cv addSubview:sSlider];

        NSSlider *eSlider = [NSSlider sliderWithValue:duration minValue:0.0 maxValue:duration target:ctrl action:@selector(updateRange:)];
        eSlider.frame = NSMakeRect(334, 72, 290, 22);
        eSlider.accessibilityLabel = bloodsnap_ui(@"终点（秒）", @"終點（秒）", @"End in seconds");
        eSlider.toolTip = eSlider.accessibilityLabel;
        [cv addSubview:eSlider];

        ctrl.timeline = [NSSlider sliderWithValue:0 minValue:0 maxValue:duration target:ctrl action:@selector(scrub:)];
        ctrl.timeline.frame = NSMakeRect(16,130,608,22);
        ctrl.timeline.autoresizingMask = NSViewWidthSizable;
        ctrl.timeline.trackFillColor = NSColor.systemBlueColor;
        ctrl.timeline.accessibilityLabel = bloodsnap_ui(@"预览时间", @"預覽時間", @"Preview time");
        [cv addSubview:ctrl.timeline];
        for (NSSlider *slider in @[sSlider,eSlider]) {
            NSTextField *label = [NSTextField labelWithString:slider.accessibilityLabel];
            label.textColor = NSColor.secondaryLabelColor;
            label.font = [NSFont systemFontOfSize:12 weight:NSFontWeightMedium];
            label.frame = NSMakeRect(16,101,100,18);
            NSTextField *field = [NSTextField textFieldWithString:@""];
            field.frame = NSMakeRect(NSMinX(slider.frame)+100,98,120,24);
            field.accessibilityLabel = slider.accessibilityLabel;
            field.font = [NSFont monospacedDigitSystemFontOfSize:13 weight:NSFontWeightMedium];
            field.bezelStyle = NSTextFieldRoundedBezel;
            NSNumberFormatter *format = [NSNumberFormatter new];
            format.numberStyle = NSNumberFormatterDecimalStyle;
            format.usesGroupingSeparator = NO;
            format.minimumFractionDigits = format.maximumFractionDigits = 3;
            format.minimum = @0;
            format.maximum = @(ceil(duration*1000)/1000);
            field.formatter = format;
            field.target = ctrl;
            field.action = @selector(editTime:);
            if (slider == sSlider) ctrl.startField = field;
            else ctrl.endField = field;
            [cv addSubview:field];
            [cv addSubview:label];
            label.translatesAutoresizingMaskIntoConstraints = NO;
            [NSLayoutConstraint activateConstraints:@[[label.leadingAnchor constraintEqualToAnchor:field.leadingAnchor constant:-100],
                [label.centerYAnchor constraintEqualToAnchor:field.centerYAnchor]]];
        }

        NSButton *playBtn = [[NSButton alloc] initWithFrame:NSMakeRect(16, 20, 50, 30)];
        ctrl.playButton = playBtn;
        playBtn.imagePosition = NSImageOnly;
        playBtn.title = bloodsnap_ui(@"播放 / 暂停", @"播放 / 暫停", @"Play / Pause");
        playBtn.toolTip = playBtn.title;
        playBtn.keyEquivalent = @" ";
        playBtn.font = [NSFont systemFontOfSize:12];
        playBtn.bezelStyle = NSBezelStyleRounded;
        playBtn.target = ctrl;
        playBtn.action = @selector(onPlayPause:);
        [cv addSubview:playBtn];

        NSButton *mp4Btn = [[NSButton alloc] initWithFrame:NSMakeRect(408, 20, 104, 30)];
        mp4Btn.title = bloodsnap_ui(@"导出 MP4", @"輸出 MP4", @"Export MP4");
        mp4Btn.bezelStyle = NSBezelStyleRounded;
        mp4Btn.autoresizingMask = NSViewMinXMargin;
        mp4Btn.target = ctrl;
        mp4Btn.action = @selector(onExportMP4:);
        [cv addSubview:mp4Btn];

        NSButton *gifBtn = [[NSButton alloc] initWithFrame:NSMakeRect(520, 20, 104, 30)];
        gifBtn.title = bloodsnap_ui(@"导出 GIF", @"輸出 GIF", @"Export GIF");
        gifBtn.bezelStyle = NSBezelStyleRounded;
        gifBtn.autoresizingMask = NSViewMinXMargin;
        gifBtn.target = ctrl;
        gifBtn.action = @selector(onExportGIF:);
        [cv addSubview:gifBtn];

        ctrl.speed = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(72,20,78,30) pullsDown:NO];
        for (NSNumber *rate in @[@25,@50,@100,@150,@200,@400]) {
            [ctrl.speed addItemWithTitle:[NSString stringWithFormat:@"%g×", rate.doubleValue/100]];
            ctrl.speed.lastItem.tag = rate.integerValue;
        }
        [ctrl.speed selectItemWithTag:100];
        ctrl.speed.target = ctrl;
        ctrl.speed.action = @selector(changeSpeed:);
        ctrl.speed.accessibilityLabel = bloodsnap_ui(@"播放和导出速度", @"播放與輸出速度", @"Playback and export speed");
        [cv addSubview:ctrl.speed];
        ctrl.rangeLabel = [NSTextField labelWithString:@""];
        ctrl.rangeLabel.frame = NSMakeRect(158,24,243,20);
        ctrl.rangeLabel.autoresizingMask = NSViewWidthSizable;
        ctrl.rangeLabel.font = [NSFont monospacedDigitSystemFontOfSize:12 weight:NSFontWeightRegular];
        [cv addSubview:ctrl.rangeLabel];
        if ([path.lastPathComponent hasPrefix:@"BloodSnap-GIF-"] || [path.lastPathComponent hasPrefix:@"MySs-GIF-"]) gifBtn.keyEquivalent = @"\r";
        else mp4Btn.keyEquivalent = @"\r";
        ctrl.window = win;
        ctrl.player = player;
        ctrl.startSlider = sSlider;
        ctrl.endSlider = eSlider;
        [ctrl updateRange:sSlider];
        __weak BloodSnapTrimWindowController *weak = ctrl;
        ctrl.playbackObserver = [player addPeriodicTimeObserverForInterval:CMTimeMake(1,15) queue:dispatch_get_main_queue() usingBlock:^(CMTime time) {
            if (CMTIME_IS_NUMERIC(time)) [weak updateTime:CMTimeGetSeconds(time)];
        }];
        g_trim_ctrl = ctrl;
        [win center];
        [win makeKeyAndOrderFront:nil];
        return BLOODSNAP_MAC_OK;
    }
}

void bloodsnap_mac_rec_trim_close(void) {
    @autoreleasepool {
        BloodSnapTrimWindowController *ctrl = g_trim_ctrl;
        g_trim_ctrl = nil;
        if (ctrl != nil) {
            [ctrl stopPreview];
            ctrl.window.delegate = nil;
            [ctrl.window orderOut:nil];
            [ctrl.window close];
            ctrl.window = nil;
        }
    }
}
