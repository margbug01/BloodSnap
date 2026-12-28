/* macOS ScreenCaptureKit display capture, CGWindowList auto-snap enumeration,
 * ImageIO Display P3/sRGB + @2x Retina DPI PNG/JPEG encode/decode, NSPasteboard
 * clipboard read/write, and CoreGraphics + Accelerate/vImage annotation renderer
 * for BloodSnap (ARC only).
 */
#include "bridge.h"
#import "capture_session.h"
@implementation BloodSnapFrozenDisplay
@end

#import <Accelerate/Accelerate.h>
#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreText/CoreText.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#if !__has_feature(objc_arc)
#error "mac_capture.m must be compiled with -fobjc-arc"
#endif

#define BLOODSNAP_CAP_MMAP_THRESHOLD ((size_t)262144u) /* 256 KiB */

typedef struct {
    uint8_t *ptr;
    size_t len;
    bool is_mmap;
} bloodsnap_cap_buf_t;

static bloodsnap_cap_buf_t bloodsnap_cap_buf_alloc(size_t n, bool zero_init) {
    bloodsnap_cap_buf_t out = { .ptr = NULL, .len = 0, .is_mmap = false };
    if (n == 0) {
        return out;
    }
    if (n >= BLOODSNAP_CAP_MMAP_THRESHOLD) {
        void *mapped = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (mapped != MAP_FAILED) {
            out.ptr = (uint8_t *)mapped;
            out.len = n;
            out.is_mmap = true;
            return out;
        }
    }
    uint8_t *mem = zero_init ? (uint8_t *)calloc(1, n) : (uint8_t *)malloc(n);
    if (mem != NULL) {
        out.ptr = mem;
        out.len = n;
        out.is_mmap = false;
    }
    return out;
}

static void bloodsnap_cap_buf_free(bloodsnap_cap_buf_t *b) {
    if (b == NULL || b->ptr == NULL) {
        return;
    }
    if (b->is_mmap) {
        (void)munmap(b->ptr, b->len);
    } else {
        free(b->ptr);
    }
    b->ptr = NULL;
    b->len = 0;
    b->is_mmap = false;
}

static void bloodsnap_provider_munmap_cb(void *info, const void *data, size_t size) {
    (void)info;
    if (data != NULL && size > 0) {
        (void)munmap((void *)(uintptr_t)data, size);
    }
}

static void bloodsnap_provider_free_cb(void *info, const void *data, size_t size) {
    (void)info;
    (void)size;
    free((void *)(uintptr_t)data);
}

static bool bloodsnap_rgba_has_non_opaque_alpha(const uint8_t *buf, size_t pixel_count) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    const uint32_t *px = (const uint32_t *)buf;
    size_t i = 0;
    while (i < pixel_count) {
        size_t end = i + 4096u;
        if (end > pixel_count) {
            end = pixel_count;
        }
        uint32_t chunk = 0xFF000000u;
        for (; i < end; i++) {
            chunk &= px[i];
        }
        if ((chunk & 0xFF000000u) != 0xFF000000u) {
            return true;
        }
    }
    return false;
#else
    for (size_t i = 0; i < pixel_count; i++) {
        if (buf[i * 4u + 3u] != 255u) {
            return true;
        }
    }
    return false;
#endif
}

/* ---- Color space & RGBA <-> CGImage helpers ---- */

static CGColorSpaceRef bloodsnap_create_colorspace(int32_t cs_tag) {
    if (cs_tag == BLOODSNAP_CS_DISPLAY_P3) {
        CGColorSpaceRef p3 = CGColorSpaceCreateWithName(kCGColorSpaceDisplayP3);
        if (p3 != NULL) return p3;
    }
    CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    if (srgb != NULL) return srgb;
    return CGColorSpaceCreateDeviceRGB();
}

static int32_t bloodsnap_detect_colorspace_tag(CGColorSpaceRef cs) {
    if (cs == NULL) {
        return BLOODSNAP_CS_UNKNOWN;
    }
    CFStringRef name = CGColorSpaceGetName(cs);
    if (name != NULL) {
        if (CFEqual(name, kCGColorSpaceDisplayP3)) {
            return BLOODSNAP_CS_DISPLAY_P3;
        }
        if (CFEqual(name, kCGColorSpaceSRGB)) {
            return BLOODSNAP_CS_SRGB;
        }
        NSString *nsName = (__bridge NSString *)name;
        if ([nsName rangeOfString:@"Display P3" options:NSCaseInsensitiveSearch].location != NSNotFound ||
            [nsName rangeOfString:@"DisplayP3" options:NSCaseInsensitiveSearch].location != NSNotFound) {
            return BLOODSNAP_CS_DISPLAY_P3;
        }
        if ([nsName rangeOfString:@"sRGB" options:NSCaseInsensitiveSearch].location != NSNotFound) {
            return BLOODSNAP_CS_SRGB;
        }
    }
    /* Decoded ICC profiles may lack a system name; compare against system profiles & inspect ICC header. */
    CGColorSpaceRef p3 = CGColorSpaceCreateWithName(kCGColorSpaceDisplayP3);
    if (p3 != NULL) {
        BOOL eqP3 = CFEqual(cs, p3);
        CFRelease(p3);
        if (eqP3) return BLOODSNAP_CS_DISPLAY_P3;
    }
    CFDataRef icc = CGColorSpaceCopyICCData(cs);
    if (icc != NULL) {
        const uint8_t *bytes = CFDataGetBytePtr(icc);
        CFIndex icc_len = CFDataGetLength(icc);
        int32_t found = BLOODSNAP_CS_UNKNOWN;
        if (bytes != NULL && icc_len > 16) {
            NSData *data = [NSData dataWithBytesNoCopy:(void *)(uintptr_t)bytes
                                                length:(NSUInteger)icc_len
                                          freeWhenDone:NO];
            NSData *p3Needle = [@"Display P3" dataUsingEncoding:NSASCIIStringEncoding];
            NSData *srgbNeedle = [@"sRGB" dataUsingEncoding:NSASCIIStringEncoding];
            if (p3Needle != nil && [data rangeOfData:p3Needle options:0 range:NSMakeRange(0, data.length)].location != NSNotFound) {
                found = BLOODSNAP_CS_DISPLAY_P3;
            } else if (srgbNeedle != nil && [data rangeOfData:srgbNeedle options:0 range:NSMakeRange(0, data.length)].location != NSNotFound) {
                found = BLOODSNAP_CS_SRGB;
            }
        }
        CFRelease(icc);
        if (found != BLOODSNAP_CS_UNKNOWN) {
            return found;
        }
    }
    if (CGColorSpaceGetModel(cs) == kCGColorSpaceModelRGB) {
        return BLOODSNAP_CS_SRGB;
    }
    return BLOODSNAP_CS_UNKNOWN;
}

static bool bloodsnap_validate_rgba_dims(uint32_t w, uint32_t h, uint64_t len, size_t *out_bytes) {
    if (w == 0u || h == 0u || w > 32768u || h > 32768u) {
        return false;
    }
    uint64_t expected = (uint64_t)w * (uint64_t)h * 4u;
    if (expected > BLOODSNAP_MAC_MAX_BUF_BYTES || expected > (uint64_t)SIZE_MAX || len < expected) {
        return false;
    }
    *out_bytes = (size_t)expected;
    return true;
}

static void bloodsnap_premultiply_rgba_into(const uint8_t *src, uint8_t *dst, size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        size_t o = i * 4u;
        uint32_t a = src[o + 3u];
        if (a == 255u) {
            dst[o] = src[o];
            dst[o + 1u] = src[o + 1u];
            dst[o + 2u] = src[o + 2u];
            dst[o + 3u] = 255u;
        } else if (a == 0u) {
            dst[o] = 0u;
            dst[o + 1u] = 0u;
            dst[o + 2u] = 0u;
            dst[o + 3u] = 0u;
        } else {
            dst[o] = (uint8_t)((src[o] * a + 127u) / 255u);
            dst[o + 1u] = (uint8_t)((src[o + 1u] * a + 127u) / 255u);
            dst[o + 2u] = (uint8_t)((src[o + 2u] * a + 127u) / 255u);
            dst[o + 3u] = (uint8_t)a;
        }
    }
}

static void bloodsnap_unpremultiply_rgba_inplace(uint8_t *buf, size_t pixel_count) {
    for (size_t i = 0; i < pixel_count; i++) {
        size_t o = i * 4u;
        uint32_t a = buf[o + 3u];
        if (a == 255u || a == 0u) {
            continue;
        }
        uint32_t r = ((uint32_t)buf[o] * 255u + (a / 2u)) / a;
        uint32_t g = ((uint32_t)buf[o + 1u] * 255u + (a / 2u)) / a;
        uint32_t b = ((uint32_t)buf[o + 2u] * 255u + (a / 2u)) / a;
        buf[o] = (uint8_t)(r > 255u ? 255u : r);
        buf[o + 1u] = (uint8_t)(g > 255u ? 255u : g);
        buf[o + 2u] = (uint8_t)(b > 255u ? 255u : b);
    }
}

static CGImageRef bloodsnap_cgimage_from_straight_rgba(
    const uint8_t *rgba,
    uint32_t w,
    uint32_t h,
    int32_t cs_tag,
    bool opaque_rgb
) {
    size_t bpr = (size_t)w * 4u;
    size_t total = bpr * (size_t)h;
    CGColorSpaceRef cs = bloodsnap_create_colorspace(cs_tag);
    if (cs == NULL) {
        return NULL;
    }

    if (opaque_rgb) {
        /* Composite straight RGBA over white into RGBX for JPEG encoding. */
        bloodsnap_cap_buf_t tmp = bloodsnap_cap_buf_alloc(total, false);
        if (tmp.ptr == NULL) {
            CGColorSpaceRelease(cs);
            return NULL;
        }
        size_t px = (size_t)w * (size_t)h;
        for (size_t i = 0; i < px; i++) {
            size_t o = i * 4u;
            uint32_t a = rgba[o + 3u];
            uint32_t inv = 255u - a;
            tmp.ptr[o] = (uint8_t)((rgba[o] * a + 255u * inv + 127u) / 255u);
            tmp.ptr[o + 1u] = (uint8_t)((rgba[o + 1u] * a + 255u * inv + 127u) / 255u);
            tmp.ptr[o + 2u] = (uint8_t)((rgba[o + 2u] * a + 255u * inv + 127u) / 255u);
            tmp.ptr[o + 3u] = 255u;
        }
        CGDataProviderRef prov = CGDataProviderCreateWithData(
            NULL,
            tmp.ptr,
            tmp.len,
            tmp.is_mmap ? bloodsnap_provider_munmap_cb : bloodsnap_provider_free_cb
        );
        if (prov == NULL) {
            bloodsnap_cap_buf_free(&tmp);
            CGColorSpaceRelease(cs);
            return NULL;
        }
        CGBitmapInfo bi = (CGBitmapInfo)kCGImageAlphaNoneSkipLast | kCGBitmapByteOrder32Big;
        CGImageRef img = CGImageCreate(w, h, 8, 32, bpr, cs, bi, prov, NULL, false, kCGRenderingIntentDefault);
        CGDataProviderRelease(prov);
        CGColorSpaceRelease(cs);
        return img;
    }

    /* Synchronous non-copying path for encode_png_rgba: caller finishes CGImageDestinationFinalize
     * and releases the returned CGImageRef before `rgba` is mutated or freed. */
    CGDataProviderRef prov = CGDataProviderCreateWithData(NULL, rgba, total, NULL);
    if (prov == NULL) {
        CGColorSpaceRelease(cs);
        return NULL;
    }
    CGBitmapInfo bi = (CGBitmapInfo)kCGImageAlphaLast | kCGBitmapByteOrder32Big;
    CGImageRef img = CGImageCreate(w, h, 8, 32, bpr, cs, bi, prov, NULL, false, kCGRenderingIntentDefault);
    CGDataProviderRelease(prov);
    CGColorSpaceRelease(cs);
    return img;
}

static bool bloodsnap_cgimage_to_straight_rgba(
    CGImageRef image,
    uint32_t *out_w,
    uint32_t *out_h,
    int32_t *out_cs,
    bloodsnap_cap_buf_t *out_buf
) {
    if (image == NULL || out_buf == NULL) {
        return false;
    }
    out_buf->ptr = NULL;
    out_buf->len = 0;
    out_buf->is_mmap = false;

    size_t w = CGImageGetWidth(image);
    size_t h = CGImageGetHeight(image);
    if (w == 0 || h == 0 || w > 32768u || h > 32768u) {
        return false;
    }
    uint64_t total64 = (uint64_t)w * (uint64_t)h * 4u;
    if (total64 > BLOODSNAP_MAC_MAX_BUF_BYTES || total64 > (uint64_t)SIZE_MAX) {
        return false;
    }
    size_t total = (size_t)total64;
    CGColorSpaceRef src_cs = CGImageGetColorSpace(image);
    int32_t cs_tag = bloodsnap_detect_colorspace_tag(src_cs);

    bloodsnap_cap_buf_t buf = bloodsnap_cap_buf_alloc(total, true);
    if (buf.ptr == NULL) {
        return false;
    }

    CGBitmapInfo src_bi = CGImageGetBitmapInfo(image);
    CGImageAlphaInfo src_alpha = (CGImageAlphaInfo)(src_bi & kCGBitmapAlphaInfoMask);
    CGBitmapInfo src_order = src_bi & kCGBitmapByteOrderMask;
    bool cs_is_rgb = (src_cs == NULL || CGColorSpaceGetModel(src_cs) == kCGColorSpaceModelRGB);

    /* Fast exact path 1: already 8bpc straight RGBA32 (32Big), copy rows directly. */
    bool order_is_32big = (src_order == kCGBitmapByteOrderDefault || src_order == kCGBitmapByteOrder32Big);
    if (CGImageGetBitsPerComponent(image) == 8 &&
        CGImageGetBitsPerPixel(image) == 32 &&
        cs_is_rgb &&
        order_is_32big &&
        (src_alpha == kCGImageAlphaLast || src_alpha == kCGImageAlphaNoneSkipLast)) {
        CGDataProviderRef prov = CGImageGetDataProvider(image);
        CFDataRef raw = (prov != NULL) ? CGDataProviderCopyData(prov) : NULL;
        if (raw != NULL) {
            size_t src_bpr = CGImageGetBytesPerRow(image);
            const uint8_t *src_bytes = CFDataGetBytePtr(raw);
            CFIndex raw_len = CFDataGetLength(raw);
            if (src_bytes != NULL && src_bpr >= w * 4u && raw_len >= 0 &&
                (uint64_t)raw_len >= (uint64_t)src_bpr * (uint64_t)h) {
                for (size_t y = 0; y < h; y++) {
                    memcpy(buf.ptr + y * (w * 4u), src_bytes + y * src_bpr, w * 4u);
                    if (src_alpha == kCGImageAlphaNoneSkipLast) {
                        uint8_t *row = buf.ptr + y * (w * 4u);
                        for (size_t x = 0; x < w; x++) {
                            row[x * 4u + 3u] = 255u;
                        }
                    }
                }
                CFRelease(raw);
                *out_w = (uint32_t)w;
                *out_h = (uint32_t)h;
                *out_cs = cs_tag;
                *out_buf = buf;
                return true;
            }
            CFRelease(raw);
        }
    }

    /* Fast SIMD path 2: 32Little BGRA (ScreenCaptureKit / IOSurface) via vImage channel permute. */
    if (CGImageGetBitsPerComponent(image) == 8 &&
        CGImageGetBitsPerPixel(image) == 32 &&
        cs_is_rgb &&
        src_order == kCGBitmapByteOrder32Little &&
        (src_alpha == kCGImageAlphaPremultipliedFirst ||
         src_alpha == kCGImageAlphaNoneSkipFirst ||
         src_alpha == kCGImageAlphaFirst)) {
        CGDataProviderRef prov = CGImageGetDataProvider(image);
        CFDataRef raw = (prov != NULL) ? CGDataProviderCopyData(prov) : NULL;
        if (raw != NULL) {
            size_t src_bpr = CGImageGetBytesPerRow(image);
            const uint8_t *src_bytes = CFDataGetBytePtr(raw);
            CFIndex raw_len = CFDataGetLength(raw);
            if (src_bytes != NULL && src_bpr >= w * 4u && (src_bpr & 3u) == 0u &&
                raw_len >= 0 && (uint64_t)raw_len >= (uint64_t)src_bpr * (uint64_t)h) {
                vImage_Buffer src_v = {
                    .data = (void *)(uintptr_t)src_bytes,
                    .height = (vImagePixelCount)h,
                    .width = (vImagePixelCount)w,
                    .rowBytes = src_bpr,
                };
                vImage_Buffer dst_v = {
                    .data = buf.ptr,
                    .height = (vImagePixelCount)h,
                    .width = (vImagePixelCount)w,
                    .rowBytes = w * 4u,
                };
                const uint8_t permute[4] = { 2u, 1u, 0u, 3u }; /* BGRA -> RGBA */
                vImage_Error verr = vImagePermuteChannels_ARGB8888(&src_v, &dst_v, permute, kvImageNoFlags);
                CFRelease(raw);
                if (verr == kvImageNoError) {
                    size_t px_count = w * h;
                    if (src_alpha == kCGImageAlphaNoneSkipFirst) {
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
                        uint32_t *px = (uint32_t *)buf.ptr;
                        for (size_t i = 0; i < px_count; i++) {
                            px[i] |= 0xFF000000u;
                        }
#else
                        for (size_t i = 0; i < px_count; i++) {
                            buf.ptr[i * 4u + 3u] = 255u;
                        }
#endif
                    } else if (src_alpha == kCGImageAlphaPremultipliedFirst &&
                               bloodsnap_rgba_has_non_opaque_alpha(buf.ptr, px_count)) {
                        if (vImageUnpremultiplyData_RGBA8888(&dst_v, &dst_v, kvImageNoFlags) != kvImageNoError) {
                            bloodsnap_unpremultiply_rgba_inplace(buf.ptr, px_count);
                        }
                    }
                    *out_w = (uint32_t)w;
                    *out_h = (uint32_t)h;
                    *out_cs = cs_tag;
                    *out_buf = buf;
                    return true;
                }
            } else {
                CFRelease(raw);
            }
        }
    }

    /* General path: draw in image's own RGB color space (preserving Display P3 values) and unpremultiply. */
    CGColorSpaceRef draw_cs = NULL;
    if (src_cs != NULL && CGColorSpaceGetModel(src_cs) == kCGColorSpaceModelRGB) {
        draw_cs = CGColorSpaceRetain(src_cs);
    } else {
        draw_cs = bloodsnap_create_colorspace(cs_tag);
    }
    if (draw_cs == NULL) {
        bloodsnap_cap_buf_free(&buf);
        return false;
    }

    CGBitmapInfo bi = (CGBitmapInfo)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big;
    CGContextRef ctx = CGBitmapContextCreate(buf.ptr, w, h, 8, w * 4u, draw_cs, bi);
    CGColorSpaceRelease(draw_cs);
    if (ctx == NULL) {
        bloodsnap_cap_buf_free(&buf);
        return false;
    }
    CGContextSetBlendMode(ctx, kCGBlendModeCopy);
    CGContextDrawImage(ctx, CGRectMake(0.0, 0.0, (CGFloat)w, (CGFloat)h), image);
    CGContextRelease(ctx);

    if (bloodsnap_rgba_has_non_opaque_alpha(buf.ptr, w * h)) {
        bloodsnap_unpremultiply_rgba_inplace(buf.ptr, w * h);
    }
    *out_w = (uint32_t)w;
    *out_h = (uint32_t)h;
    *out_cs = cs_tag;
    *out_buf = buf;
    return true;
}

/* ---- ScreenCaptureKit Display Capture (Cached SCContentFilter + Direct CGImageRef) ---- */

static pthread_mutex_t g_sc_cache_mu = PTHREAD_MUTEX_INITIALIZER;
static NSMutableDictionary<NSNumber *, id> *g_sc_filter_cache = nil;
static NSMutableDictionary<NSNumber *, NSValue *> *g_sc_size_cache = nil;
static uint64_t g_sc_cache_evict_gen = 0u;
static dispatch_once_t g_sc_obs_once;
static id g_sc_screen_observer = nil;

static void bloodsnap_sc_cache_schedule_idle_evict(void) {
    pthread_mutex_lock(&g_sc_cache_mu);
    uint64_t gen = ++g_sc_cache_evict_gen;
    pthread_mutex_unlock(&g_sc_cache_mu);

    dispatch_time_t when = dispatch_time(DISPATCH_TIME_NOW, (int64_t)30 * (int64_t)NSEC_PER_SEC);
    dispatch_after(when, dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        @autoreleasepool {
            bool evicted = false;
            pthread_mutex_lock(&g_sc_cache_mu);
            if (g_sc_cache_evict_gen == gen && g_sc_filter_cache.count > 0) {
                [g_sc_filter_cache removeAllObjects];
                [g_sc_size_cache removeAllObjects];
                evicted = true;
            }
            pthread_mutex_unlock(&g_sc_cache_mu);
            if (evicted) {
                bloodsnap_mac_reclaim_memory();
            }
        }
    });
}

static void bloodsnap_sc_cache_ensure_observer(void) {
    dispatch_once(&g_sc_obs_once, ^{
        g_sc_screen_observer = [[NSNotificationCenter defaultCenter]
            addObserverForName:NSApplicationDidChangeScreenParametersNotification
                        object:nil
                         queue:nil
                    usingBlock:^(__unused NSNotification *note) {
                        pthread_mutex_lock(&g_sc_cache_mu);
                        [g_sc_filter_cache removeAllObjects];
                        [g_sc_size_cache removeAllObjects];
                        pthread_mutex_unlock(&g_sc_cache_mu);
                    }];
    });
}

static void bloodsnap_sc_cache_invalidate_display(CGDirectDisplayID display_id) {
    pthread_mutex_lock(&g_sc_cache_mu);
    [g_sc_filter_cache removeObjectForKey:@(display_id)];
    [g_sc_size_cache removeObjectForKey:@(display_id)];
    pthread_mutex_unlock(&g_sc_cache_mu);
}

static NSScreen *bloodsnap_find_screen_for_display(CGDirectDisplayID display_id) {
    NSArray<NSScreen *> *screens = [NSScreen screens];
    for (NSScreen *s in screens) {
        NSNumber *num = s.deviceDescription[@"NSScreenNumber"];
        if (num != nil && (CGDirectDisplayID)num.unsignedIntValue == display_id) {
            return s;
        }
    }
    return nil;
}

int32_t bloodsnap_mac_capture_display_cgimage(
    uint32_t display_id,
    void **out_cgimage,
    double *out_scale,
    int32_t *out_cs
) {
    if (out_cgimage == NULL || out_scale == NULL || out_cs == NULL) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    *out_cgimage = NULL;
    *out_scale = 1.0;
    *out_cs = BLOODSNAP_CS_UNKNOWN;

    /* Check permission silently FIRST so SCShareableContent never triggers an unexpected modal. */
    if (!CGPreflightScreenCaptureAccess()) {
        return BLOODSNAP_MAC_ERR_NO_PERMISSION;
    }

    @autoreleasepool {
        if (@available(macOS 14.0, *)) {
            bloodsnap_sc_cache_ensure_observer();
            CGDirectDisplayID target_id = display_id ?: CGMainDisplayID();
            if (!display_id) {
                NSPoint cursor = NSEvent.mouseLocation;
                for (NSScreen *s in NSScreen.screens) {
                    if (NSPointInRect(cursor, s.frame)) {
                        target_id = [s.deviceDescription[@"NSScreenNumber"] unsignedIntValue];
                        break;
                    }
                }
            }
            dispatch_time_t wait5s = dispatch_time(DISPATCH_TIME_NOW, (int64_t)5 * (int64_t)NSEC_PER_SEC);

            for (int attempt = 0; attempt < 2; attempt++) {
                SCContentFilter *filter = nil;
                CGDirectDisplayID chosen_id = target_id;
                size_t fallback_w = 0;
                size_t fallback_h = 0;
                bool from_cache = false;

                if (attempt == 0) {
                    pthread_mutex_lock(&g_sc_cache_mu);
                    id cached = g_sc_filter_cache[@(target_id)];
                    NSValue *szVal = g_sc_size_cache[@(target_id)];
                    pthread_mutex_unlock(&g_sc_cache_mu);
                    if ([cached isKindOfClass:[SCContentFilter class]]) {
                        filter = (SCContentFilter *)cached;
                        if (szVal != nil) {
                            NSSize sz = szVal.sizeValue;
                            fallback_w = (size_t)llround((double)sz.width);
                            fallback_h = (size_t)llround((double)sz.height);
                        }
                        from_cache = true;
                    }
                }

                if (filter == nil) {
                    dispatch_semaphore_t content_sem = dispatch_semaphore_create(0);
                    __block SCShareableContent *shareable = nil;
                    [SCShareableContent getShareableContentExcludingDesktopWindows:NO
                                                               onScreenWindowsOnly:YES
                                                                 completionHandler:^(SCShareableContent *content, NSError *err) {
                        (void)err;
                        shareable = content;
                        dispatch_semaphore_signal(content_sem);
                    }];

                    if (dispatch_semaphore_wait(content_sem, wait5s) != 0) {
                        return BLOODSNAP_MAC_ERR_TIMEOUT;
                    }
                    if (shareable == nil || shareable.displays.count == 0) {
                        return BLOODSNAP_MAC_ERR_FAILED;
                    }

                    SCDisplay *chosen = nil;
                    pthread_mutex_lock(&g_sc_cache_mu);
                    if (g_sc_filter_cache == nil) {
                        g_sc_filter_cache = [NSMutableDictionary dictionary];
                    }
                    if (g_sc_size_cache == nil) {
                        g_sc_size_cache = [NSMutableDictionary dictionary];
                    }
                    for (SCDisplay *d in shareable.displays) {
                        SCContentFilter *df = [[SCContentFilter alloc] initWithDisplay:d excludingWindows:@[]];
                        if (df != nil) {
                            g_sc_filter_cache[@(d.displayID)] = df;
                            g_sc_size_cache[@(d.displayID)] = [NSValue valueWithSize:NSMakeSize((CGFloat)d.width, (CGFloat)d.height)];
                        }
                        if (d.displayID == target_id) {
                            chosen = d;
                            filter = df;
                        }
                    }
                    pthread_mutex_unlock(&g_sc_cache_mu);

                    if (chosen == nil || filter == nil) {
                        return BLOODSNAP_MAC_ERR_FAILED;
                    }
                    chosen_id = chosen.displayID;
                    fallback_w = (size_t)chosen.width;
                    fallback_h = (size_t)chosen.height;
                }

                NSScreen *screen = bloodsnap_find_screen_for_display(chosen_id);
                double scale = (screen != nil && screen.backingScaleFactor >= 1.0)
                    ? (double)screen.backingScaleFactor
                    : 2.0;

                SCStreamConfiguration *cfg = [[SCStreamConfiguration alloc] init];
                size_t cap_w = (screen != nil)
                    ? (size_t)llround((double)screen.frame.size.width * scale)
                    : (size_t)llround((double)fallback_w * scale);
                size_t cap_h = (screen != nil)
                    ? (size_t)llround((double)screen.frame.size.height * scale)
                    : (size_t)llround((double)fallback_h * scale);
                if (cap_w == 0) cap_w = (fallback_w > 0) ? fallback_w : CGDisplayPixelsWide(chosen_id);
                if (cap_h == 0) cap_h = (fallback_h > 0) ? fallback_h : CGDisplayPixelsHigh(chosen_id);
                cfg.width = cap_w;
                cfg.height = cap_h;
                cfg.pixelFormat = kCVPixelFormatType_32BGRA;
                cfg.showsCursor = NO;
                cfg.capturesAudio = NO;
                cfg.ignoreShadowsDisplay = NO;
                cfg.ignoreShadowsSingleWindow = NO;

                CGColorSpaceRef disp_cs = (screen != nil && screen.colorSpace != nil)
                    ? CGColorSpaceRetain(screen.colorSpace.CGColorSpace)
                    : CGDisplayCopyColorSpace(chosen_id);
                int32_t disp_tag = bloodsnap_detect_colorspace_tag(disp_cs);
                if (disp_cs != NULL) {
                    CGColorSpaceRelease(disp_cs);
                }
                cfg.colorSpaceName = (disp_tag == BLOODSNAP_CS_DISPLAY_P3)
                    ? kCGColorSpaceDisplayP3
                    : kCGColorSpaceSRGB;

                dispatch_semaphore_t shot_sem = dispatch_semaphore_create(0);
                __block CGImageRef captured = NULL;
                [SCScreenshotManager captureImageWithFilter:filter
                                              configuration:cfg
                                          completionHandler:^(CGImageRef sampleImage, NSError *err) {
                    (void)err;
                    if (sampleImage != NULL) {
                        captured = CGImageRetain(sampleImage);
                    }
                    dispatch_semaphore_signal(shot_sem);
                }];

                if (dispatch_semaphore_wait(shot_sem, wait5s) != 0) {
                    return BLOODSNAP_MAC_ERR_TIMEOUT;
                }
                if (captured != NULL) {
                    int32_t img_cs = bloodsnap_detect_colorspace_tag(CGImageGetColorSpace(captured));
                    if (img_cs == BLOODSNAP_CS_UNKNOWN) {
                        img_cs = (disp_tag == BLOODSNAP_CS_DISPLAY_P3) ? BLOODSNAP_CS_DISPLAY_P3 : BLOODSNAP_CS_SRGB;
                    }
                    *out_cgimage = (void *)captured;
                    *out_scale = scale;
                    *out_cs = img_cs;
                    bloodsnap_sc_cache_schedule_idle_evict();
                    return BLOODSNAP_MAC_OK;
                }
                if (from_cache) {
                    bloodsnap_sc_cache_invalidate_display(target_id);
                    continue;
                }
                return BLOODSNAP_MAC_ERR_FAILED;
            }
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        return BLOODSNAP_MAC_ERR_UNSUPPORTED;
    }
}

int32_t bloodsnap_mac_capture_display_rgba(
    uint32_t display_id,
    uint32_t *out_w,
    uint32_t *out_h,
    double *out_scale,
    int32_t *out_cs,
    uint64_t *out_token,
    uint64_t *out_len
) {
    if (out_w == NULL || out_h == NULL || out_scale == NULL ||
        out_cs == NULL || out_token == NULL || out_len == NULL) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    *out_w = 0u;
    *out_h = 0u;
    *out_scale = 1.0;
    *out_cs = BLOODSNAP_CS_UNKNOWN;
    *out_token = 0u;
    *out_len = 0u;

    @autoreleasepool {
        void *raw_cg = NULL;
        double scale = 1.0;
        int32_t cap_cs = BLOODSNAP_CS_UNKNOWN;
        int32_t cap_rc = bloodsnap_mac_capture_display_cgimage(display_id, &raw_cg, &scale, &cap_cs);
        if (cap_rc != BLOODSNAP_MAC_OK || raw_cg == NULL) {
            return (cap_rc != BLOODSNAP_MAC_OK) ? cap_rc : BLOODSNAP_MAC_ERR_FAILED;
        }

        CGImageRef captured = (CGImageRef)raw_cg;
        uint32_t w = 0u, h = 0u;
        int32_t cs_tag = BLOODSNAP_CS_SRGB;
        bloodsnap_cap_buf_t rgba = {0};
        bool ok = bloodsnap_cgimage_to_straight_rgba(captured, &w, &h, &cs_tag, &rgba);
        CGImageRelease(captured);
        if (!ok || rgba.ptr == NULL) {
            bloodsnap_cap_buf_free(&rgba);
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        if (cs_tag == BLOODSNAP_CS_UNKNOWN && cap_cs != BLOODSNAP_CS_UNKNOWN) {
            cs_tag = cap_cs;
        }

        int32_t rc = bloodsnap_mac_buf_store_bytes(rgba.ptr, (uint64_t)rgba.len, out_token, out_len);
        bloodsnap_cap_buf_free(&rgba);
        if (rc != BLOODSNAP_MAC_OK) {
            return rc;
        }
        *out_w = w;
        *out_h = h;
        *out_scale = scale;
        *out_cs = cs_tag;
        return BLOODSNAP_MAC_OK;
    }
}

/* ---- Window AutoSnap List ---- */

static NSArray<NSValue *> *bloodsnap_collect_window_rects(NSMutableDictionary<NSValue *, NSNumber *> *owners) {
    CFArrayRef list = CGWindowListCopyWindowInfo(
        kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements,
        kCGNullWindowID
    );
    if (list == NULL) {
        return nil;
    }
    NSArray *windows = (__bridge_transfer NSArray *)list;
    pid_t self_pid = getpid();

    NSMutableArray *rects = [NSMutableArray arrayWithCapacity:windows.count];
    NSSet *ignored = [NSSet setWithArray:@[@"com.apple.dock", @"com.apple.WindowManager", @"com.apple.wallpaper.agent", @"com.apple.notificationcenterui"]];
    for (id entry in windows) {
        if (![entry isKindOfClass:[NSDictionary class]]) continue;
        NSDictionary *dict = (NSDictionary *)entry;

        NSNumber *pidNum = dict[(__bridge NSString *)kCGWindowOwnerPID];
        if (pidNum != nil && (pid_t)pidNum.intValue == self_pid) continue;

        NSNumber *layerNum = dict[(__bridge NSString *)kCGWindowLayer];
        if (layerNum.intValue != 0 && (!owners || layerNum.intValue < 0 || layerNum.intValue >= 500)) continue;

        NSNumber *alphaNum = dict[(__bridge NSString *)kCGWindowAlpha];
        if (alphaNum != nil && alphaNum.doubleValue < 0.01) continue;

        id boundsObj = dict[(__bridge NSString *)kCGWindowBounds];
        if (![boundsObj isKindOfClass:[NSDictionary class]]) continue;
        CGRect r = CGRectZero;
        if (!CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)boundsObj, &r)) {
            continue;
        }
        if (r.size.width < 8.0 || r.size.height < 8.0) continue;

        if (owners) {
            if (r.size.width < 20 || r.size.height < 20 || (alphaNum && alphaNum.doubleValue <= 0.05)) continue;
            if ([dict[(__bridge NSString *)kCGWindowOwnerName] isEqual:@"Window Server"] && r.size.height > 48) continue;
            if (r.size.width > 400 && r.size.height > 400) {
                NSString *bundle = [NSRunningApplication runningApplicationWithProcessIdentifier:pidNum.intValue].bundleIdentifier;
                if (bundle && [ignored containsObject:bundle]) continue;
            }
        }
        NSValue *key = [NSValue valueWithRect:r];
        if (owners && pidNum && !owners[key]) owners[key] = pidNum;
        [rects addObject:key];
    }
    return rects;
}

int32_t bloodsnap_mac_capture_and_begin_overlay(
    uint32_t display_id,
    uint32_t action,
    const uint8_t *lang_tag,
    uint64_t lang_len
) {
    @autoreleasepool {
        if (!CGPreflightScreenCaptureAccess()) {
            return BLOODSNAP_MAC_ERR_NO_PERMISSION;
        }
        if (NSApp == nil) {
            return BLOODSNAP_MAC_ERR_NO_APP;
        }

        bloodsnap_mac_overlay_close();
        NSMutableArray<BloodSnapFrozenDisplay *> *frames = [NSMutableArray array];
        dispatch_group_t group = dispatch_group_create();
        for (NSScreen *screen in NSScreen.screens) {
            uint32_t number = [screen.deviceDescription[@"NSScreenNumber"] unsignedIntValue];
            if (!number || (display_id && number != display_id)) continue;
            BloodSnapFrozenDisplay *frame = [BloodSnapFrozenDisplay new];
            frame.displayID = number;
            [frames addObject:frame];
            dispatch_group_async(group, dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
                @autoreleasepool {
                    void *image = NULL;
                    double scale = 1;
                    int32_t space = BLOODSNAP_CS_UNKNOWN;
                    frame.status = bloodsnap_mac_capture_display_cgimage(number, &image, &scale, &space);
                    frame.image = CFBridgingRelease(image);
                    frame.scale = scale;
                    frame.colorSpace = space;
                }
            });
        }
        NSMutableDictionary *owners = [NSMutableDictionary dictionary];
        NSArray *windows = bloodsnap_collect_window_rects(owners);
        dispatch_group_wait(group, DISPATCH_TIME_FOREVER);
        for (BloodSnapFrozenDisplay *frame in frames) {
            if (frame.status != BLOODSNAP_MAC_OK) return frame.status;
        }
        int32_t status = bloodsnap_begin_frozen_displays(frames, windows, owners, lang_tag, lang_len);
        if (status == BLOODSNAP_MAC_OK) bloodsnap_set_capture_action(action);
        return status;
    }
}

int32_t bloodsnap_mac_list_window_rects(uint64_t *out_token, uint64_t *out_len) {
    if (out_token == NULL || out_len == NULL || out_token == out_len) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    *out_token = 0u;
    *out_len = 0u;

    @autoreleasepool {
        NSMutableData *packed = [NSMutableData data];
        for (NSValue *value in bloodsnap_collect_window_rects(nil)) {
            CGRect r = value.rectValue;
            double quad[] = {r.origin.x, r.origin.y, r.size.width, r.size.height};
            [packed appendBytes:quad length:sizeof(quad)];
        }
        if (packed == nil || packed.length == 0) {
            return BLOODSNAP_MAC_OK;
        }
        return bloodsnap_mac_buf_store_bytes(packed.bytes, (uint64_t)packed.length, out_token, out_len);
    }
}

/* ---- ImageIO PNG & JPEG Encode / Decode ---- */

int32_t bloodsnap_mac_encode_png_rgba(
    const uint8_t *rgba,
    uint64_t len,
    uint32_t w,
    uint32_t h,
    double scale,
    int32_t color_space,
    uint64_t *out_token,
    uint64_t *out_len
) {
    if (rgba == NULL || out_token == NULL || out_len == NULL || out_token == out_len) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    *out_token = 0u;
    *out_len = 0u;
    size_t expected = 0;
    if (!bloodsnap_validate_rgba_dims(w, h, len, &expected)) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    @autoreleasepool {
        CGImageRef img = bloodsnap_cgimage_from_straight_rgba(rgba, w, h, color_space, false);
        if (img == NULL) {
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        NSMutableData *outData = [NSMutableData data];
        CGImageDestinationRef dst = CGImageDestinationCreateWithData(
            (__bridge CFMutableDataRef)outData,
            (__bridge CFStringRef)UTTypePNG.identifier,
            1,
            NULL
        );
        if (dst == NULL) {
            CGImageRelease(img);
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        double s = (scale > 0.0 && isfinite(scale)) ? scale : 1.0;
        double dpi = 72.0 * s;
        NSDictionary *props = @{
            (__bridge NSString *)kCGImagePropertyDPIWidth: @(dpi),
            (__bridge NSString *)kCGImagePropertyDPIHeight: @(dpi),
        };
        CGImageDestinationAddImage(dst, img, (__bridge CFDictionaryRef)props);
        bool finalized = CGImageDestinationFinalize(dst);
        CFRelease(dst);
        CGImageRelease(img);
        if (!finalized || outData.length == 0) {
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        return bloodsnap_mac_buf_store_bytes(outData.bytes, (uint64_t)outData.length, out_token, out_len);
    }
}

int32_t bloodsnap_mac_encode_jpeg_rgba(
    const uint8_t *rgba,
    uint64_t len,
    uint32_t w,
    uint32_t h,
    double scale,
    int32_t color_space,
    double quality,
    uint64_t *out_token,
    uint64_t *out_len
) {
    if (rgba == NULL || out_token == NULL || out_len == NULL || out_token == out_len) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    *out_token = 0u;
    *out_len = 0u;
    size_t expected = 0;
    if (!bloodsnap_validate_rgba_dims(w, h, len, &expected)) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    @autoreleasepool {
        CGImageRef img = bloodsnap_cgimage_from_straight_rgba(rgba, w, h, color_space, true);
        if (img == NULL) {
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        NSMutableData *outData = [NSMutableData data];
        CGImageDestinationRef dst = CGImageDestinationCreateWithData(
            (__bridge CFMutableDataRef)outData,
            (__bridge CFStringRef)UTTypeJPEG.identifier,
            1,
            NULL
        );
        if (dst == NULL) {
            CGImageRelease(img);
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        double s = (scale > 0.0 && isfinite(scale)) ? scale : 1.0;
        double dpi = 72.0 * s;
        double q = isfinite(quality) ? quality : 0.9;
        if (q < 0.05) q = 0.05;
        if (q > 1.0) q = 1.0;
        NSDictionary *props = @{
            (__bridge NSString *)kCGImageDestinationLossyCompressionQuality: @(q),
            (__bridge NSString *)kCGImagePropertyDPIWidth: @(dpi),
            (__bridge NSString *)kCGImagePropertyDPIHeight: @(dpi),
        };
        CGImageDestinationAddImage(dst, img, (__bridge CFDictionaryRef)props);
        bool finalized = CGImageDestinationFinalize(dst);
        CFRelease(dst);
        CGImageRelease(img);
        if (!finalized || outData.length == 0) {
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        return bloodsnap_mac_buf_store_bytes(outData.bytes, (uint64_t)outData.length, out_token, out_len);
    }
}

int32_t bloodsnap_mac_decode_image_rgba(
    const uint8_t *bytes,
    uint64_t len,
    uint32_t *out_w,
    uint32_t *out_h,
    double *out_scale,
    int32_t *out_cs,
    uint64_t *out_token,
    uint64_t *out_len
) {
    if (bytes == NULL || len == 0u || len > BLOODSNAP_MAC_MAX_BUF_BYTES ||
        out_w == NULL || out_h == NULL || out_scale == NULL ||
        out_cs == NULL || out_token == NULL || out_len == NULL) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    *out_w = 0u;
    *out_h = 0u;
    *out_scale = 1.0;
    *out_cs = BLOODSNAP_CS_UNKNOWN;
    *out_token = 0u;
    *out_len = 0u;

    @autoreleasepool {
        NSData *srcData = [NSData dataWithBytesNoCopy:(void *)(uintptr_t)bytes
                                               length:(NSUInteger)len
                                         freeWhenDone:NO];
        CGImageSourceRef src = CGImageSourceCreateWithData((__bridge CFDataRef)srcData, NULL);
        if (src == NULL) {
            return BLOODSNAP_MAC_ERR_FAILED;
        }

        double scale = 1.0;
        CFDictionaryRef props = CGImageSourceCopyPropertiesAtIndex(src, 0, NULL);
        if (props != NULL) {
            NSDictionary *pdict = (__bridge NSDictionary *)props;
            NSNumber *dpiW = pdict[(__bridge NSString *)kCGImagePropertyDPIWidth];
            if (dpiW != nil && dpiW.doubleValue > 0.0) {
                scale = dpiW.doubleValue / 72.0;
            }
            CFRelease(props);
        }

        CGImageRef img = CGImageSourceCreateImageAtIndex(src, 0, NULL);
        CFRelease(src);
        if (img == NULL) {
            return BLOODSNAP_MAC_ERR_FAILED;
        }

        uint32_t w = 0u, h = 0u;
        int32_t cs_tag = BLOODSNAP_CS_UNKNOWN;
        bloodsnap_cap_buf_t rgba = {0};
        bool ok = bloodsnap_cgimage_to_straight_rgba(img, &w, &h, &cs_tag, &rgba);
        CGImageRelease(img);
        if (!ok || rgba.ptr == NULL) {
            bloodsnap_cap_buf_free(&rgba);
            return BLOODSNAP_MAC_ERR_FAILED;
        }

        int32_t rc = bloodsnap_mac_buf_store_bytes(rgba.ptr, (uint64_t)rgba.len, out_token, out_len);
        bloodsnap_cap_buf_free(&rgba);
        if (rc != BLOODSNAP_MAC_OK) {
            return rc;
        }
        *out_w = w;
        *out_h = h;
        *out_scale = scale;
        *out_cs = cs_tag;
        return BLOODSNAP_MAC_OK;
    }
}

/* ---- Clipboard (NSPasteboard) ---- */

static int32_t bloodsnap_run_pasteboard_block(int32_t (^blk)(NSPasteboard *pb)) {
    if ([NSThread isMainThread]) {
        NSPasteboard *pb = [NSPasteboard generalPasteboard];
        if (pb == nil) return BLOODSNAP_MAC_ERR_FAILED;
        return blk(pb);
    }
    if (NSApp == nil) {
        return BLOODSNAP_MAC_ERR_NO_APP;
    }
    __block int32_t rc = BLOODSNAP_MAC_ERR_FAILED;
    dispatch_sync(dispatch_get_main_queue(), ^{
        @autoreleasepool {
            NSPasteboard *pb = [NSPasteboard generalPasteboard];
            if (pb != nil) {
                rc = blk(pb);
            }
        }
    });
    return rc;
}

int32_t bloodsnap_mac_clipboard_write_png(const uint8_t *png, uint64_t len) {
    if (png == NULL || len == 0u || len > BLOODSNAP_MAC_MAX_BUF_BYTES) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    @autoreleasepool {
        NSData *copy = [NSData dataWithBytes:png length:(NSUInteger)len];
        if (copy == nil) {
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        return bloodsnap_run_pasteboard_block(^int32_t(NSPasteboard *pb) {
            [pb clearContents];
            BOOL ok = [pb setData:copy forType:NSPasteboardTypePNG];
            return ok ? BLOODSNAP_MAC_OK : BLOODSNAP_MAC_ERR_FAILED;
        });
    }
}

int32_t bloodsnap_mac_clipboard_write_text(const uint8_t *utf8, uint64_t len) {
    if ((utf8 == NULL && len > 0u) || len > BLOODSNAP_MAC_MAX_TEXT_BYTES) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    @autoreleasepool {
        NSString *str = (len == 0u)
            ? @""
            : [[NSString alloc] initWithBytes:utf8 length:(NSUInteger)len encoding:NSUTF8StringEncoding];
        if (str == nil) {
            return BLOODSNAP_MAC_ERR_INVALID_ARG;
        }
        return bloodsnap_run_pasteboard_block(^int32_t(NSPasteboard *pb) {
            [pb clearContents];
            BOOL ok = [pb setString:str forType:NSPasteboardTypeString];
            return ok ? BLOODSNAP_MAC_OK : BLOODSNAP_MAC_ERR_FAILED;
        });
    }
}

int32_t bloodsnap_mac_clipboard_read_png(uint64_t *out_token, uint64_t *out_len) {
    if (out_token == NULL || out_len == NULL || out_token == out_len) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    *out_token = 0u;
    *out_len = 0u;
    @autoreleasepool {
        return bloodsnap_run_pasteboard_block(^int32_t(NSPasteboard *pb) {
            NSData *png = [pb dataForType:NSPasteboardTypePNG];
            if (png != nil && png.length > 0) {
                return bloodsnap_mac_buf_store_bytes(png.bytes, (uint64_t)png.length, out_token, out_len);
            }
            NSData *tiff = [pb dataForType:NSPasteboardTypeTIFF];
            if (tiff == nil || tiff.length == 0) {
                return BLOODSNAP_MAC_OK;
            }
            CGImageSourceRef src = CGImageSourceCreateWithData((__bridge CFDataRef)tiff, NULL);
            if (src == NULL) {
                return BLOODSNAP_MAC_OK;
            }
            CGImageRef img = CGImageSourceCreateImageAtIndex(src, 0, NULL);
            CFRelease(src);
            if (img == NULL) {
                return BLOODSNAP_MAC_OK;
            }
            NSMutableData *encoded = [NSMutableData data];
            CGImageDestinationRef dst = CGImageDestinationCreateWithData(
                (__bridge CFMutableDataRef)encoded,
                (__bridge CFStringRef)UTTypePNG.identifier,
                1,
                NULL
            );
            if (dst == NULL) {
                CGImageRelease(img);
                return BLOODSNAP_MAC_ERR_FAILED;
            }
            CGImageDestinationAddImage(dst, img, NULL);
            bool ok = CGImageDestinationFinalize(dst);
            CFRelease(dst);
            CGImageRelease(img);
            if (!ok || encoded.length == 0) {
                return BLOODSNAP_MAC_ERR_FAILED;
            }
            return bloodsnap_mac_buf_store_bytes(encoded.bytes, (uint64_t)encoded.length, out_token, out_len);
        });
    }
}

int32_t bloodsnap_mac_clipboard_read_text(uint64_t *out_token, uint64_t *out_len) {
    if (out_token == NULL || out_len == NULL || out_token == out_len) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    *out_token = 0u;
    *out_len = 0u;
    @autoreleasepool {
        return bloodsnap_run_pasteboard_block(^int32_t(NSPasteboard *pb) {
            NSString *str = [pb stringForType:NSPasteboardTypeString];
            if (str == nil || str.length == 0) {
                return BLOODSNAP_MAC_OK;
            }
            NSData *utf8 = [str dataUsingEncoding:NSUTF8StringEncoding];
            if (utf8 == nil || utf8.length == 0) {
                return BLOODSNAP_MAC_OK;
            }
            return bloodsnap_mac_buf_store_bytes(utf8.bytes, (uint64_t)utf8.length, out_token, out_len);
        });
    }
}

/* ---- CoreGraphics + Accelerate/vImage Annotation Renderer ---- */

static bool bloodsnap_apply_mosaic_roi(
    uint8_t *buf,
    uint32_t w,
    uint32_t h,
    int x0,
    int y0,
    int x1,
    int y1,
    int block_size
) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int)w) x1 = (int)w;
    if (y1 > (int)h) y1 = (int)h;
    if (x1 <= x0 || y1 <= y0) return true;
    if (block_size < 2) block_size = 2;
    if (block_size > 128) block_size = 128;

    const int rw = x1 - x0;
    const size_t bpr = (size_t)w * 4u;
    const size_t roi_row_bytes = (size_t)rw * 4u;
    const size_t bx_count = (size_t)((rw + block_size - 1) / block_size);

    /* Row-major strip accumulation keeps L1 sequential; block_size <= 128 so 16384 * 255 fits uint32_t. */
    uint32_t stack_sums[256u * 4u];
    uint32_t *sums = stack_sums;
    bool heap_sums = false;
    if (bx_count > 256u) {
        sums = (uint32_t *)malloc(bx_count * 4u * sizeof(uint32_t));
        if (sums == NULL) return false;
        heap_sums = true;
    }

    for (int by = y0; by < y1; by += block_size) {
        int ey = (by + block_size < y1) ? (by + block_size) : y1;
        uint32_t bh = (uint32_t)(ey - by);
        memset(sums, 0, bx_count * 4u * sizeof(uint32_t));

        for (int y = by; y < ey; y++) {
            const uint8_t *row = buf + (size_t)y * bpr + (size_t)x0 * 4u;
            size_t bi = 0u;
            for (int rx = 0; rx < rw; rx += block_size, bi++) {
                int bw = (rx + block_size < rw) ? block_size : (rw - rx);
                const uint8_t *p = row + (size_t)rx * 4u;
                uint32_t sr = 0u, sg = 0u, sb = 0u, sa = 0u;
                int k = 0;
                for (; k + 4 <= bw; k += 4, p += 16) {
                    sr += (uint32_t)p[0] + p[4] + p[8]  + p[12];
                    sg += (uint32_t)p[1] + p[5] + p[9]  + p[13];
                    sb += (uint32_t)p[2] + p[6] + p[10] + p[14];
                    sa += (uint32_t)p[3] + p[7] + p[11] + p[15];
                }
                for (; k < bw; k++, p += 4) {
                    sr += p[0];
                    sg += p[1];
                    sb += p[2];
                    sa += p[3];
                }
                uint32_t *acc = sums + bi * 4u;
                acc[0] += sr;
                acc[1] += sg;
                acc[2] += sb;
                acc[3] += sa;
            }
        }

        uint8_t *first_row = buf + (size_t)by * bpr + (size_t)x0 * 4u;
        size_t bi = 0u;
        for (int rx = 0; rx < rw; rx += block_size, bi++) {
            int bw = (rx + block_size < rw) ? block_size : (rw - rx);
            uint32_t cnt = (uint32_t)bw * bh;
            const uint32_t *acc = sums + bi * 4u;
            uint8_t px[4] = {
                (uint8_t)(acc[0] / cnt),
                (uint8_t)(acc[1] / cnt),
                (uint8_t)(acc[2] / cnt),
                (uint8_t)(acc[3] / cnt),
            };
            memset_pattern4(first_row + (size_t)rx * 4u, px, (size_t)bw * 4u);
        }

        for (int y = by + 1; y < ey; y++) {
            memcpy(buf + (size_t)y * bpr + (size_t)x0 * 4u, first_row, roi_row_bytes);
        }
    }

    if (heap_sums) {
        free(sums);
    }
    return true;
}

static bool bloodsnap_apply_vimage_blur_roi(
    uint8_t *buf,
    uint32_t w,
    uint32_t h,
    int x0,
    int y0,
    int x1,
    int y1,
    int radius
) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int)w) x1 = (int)w;
    if (y1 > (int)h) y1 = (int)h;
    if (x1 <= x0 || y1 <= y0) return true;

    if (radius < 1) radius = 1;
    if (radius > 128) radius = 128;
    uint32_t kernel = (uint32_t)(radius * 2 + 1);
    if ((kernel & 1u) == 0u) kernel += 1u;

    size_t rw = (size_t)(x1 - x0);
    size_t rh = (size_t)(y1 - y0);
    size_t rbpr = rw * 4u;
    size_t bpr = (size_t)w * 4u;
    const size_t strip = 256;
    bloodsnap_cap_buf_t scratch = bloodsnap_cap_buf_alloc(rbpr * MIN(rh, 2 * strip), false);
    if (scratch.ptr == NULL) return false;
    vImage_Buffer src_v = { .data = buf + (size_t)y0 * bpr + (size_t)x0 * 4u, .height = rh, .width = rw, .rowBytes = bpr };
    vImage_Buffer dst_v = { .data = scratch.ptr, .height = rh, .width = rw, .rowBytes = rbpr };
    // Supplying our own workspace avoids vImage retaining a large purgeable
    // allocation for every convolution. Query each distinct edge condition.
    vImage_Error capacity=0;
    for (size_t y=0; y<rh; y+=strip) {
        dst_v.height = rh<=2*strip ? rh : MIN(strip,rh-y);
        vImage_Error need=vImageTentConvolve_ARGB8888(&src_v,&dst_v,NULL,0,y,kernel,kernel,NULL,kvImageEdgeExtend|kvImageGetTempBufferSize);
        if (need<0) { bloodsnap_cap_buf_free(&scratch); return false; }
        capacity=MAX(capacity,need);
        if (rh<=2*strip) {
            need=vImageTentConvolve_ARGB8888(&dst_v,&src_v,NULL,0,0,kernel,kernel,NULL,kvImageEdgeExtend|kvImageGetTempBufferSize);
            if (need<0) { bloodsnap_cap_buf_free(&scratch); return false; }
            capacity=MAX(capacity,need);
            break;
        }
    }
    bloodsnap_cap_buf_t temp=bloodsnap_cap_buf_alloc(MAX(1,capacity),false);
    if (!temp.ptr) { bloodsnap_cap_buf_free(&scratch); return false; }
    vImage_Error err = kvImageNoError;
    if (rh <= 2 * strip) {
        err = vImageTentConvolve_ARGB8888(&src_v, &dst_v, temp.ptr, 0, 0, kernel, kernel, NULL, kvImageEdgeExtend);
        if (err == kvImageNoError)
            err = vImageTentConvolve_ARGB8888(&dst_v, &src_v, temp.ptr, 0, 0, kernel, kernel, NULL, kvImageEdgeExtend);
    } else {
        // Keep the previous strip until the next convolution has read its shared edge (radius <= strip).
        uint8_t *base = src_v.data;
        for (int pass = 0; pass < 2 && err == kvImageNoError; pass++) {
            uint8_t *pending = NULL;
            for (size_t y = 0; y < rh; y += strip) {
                dst_v.height = MIN(strip, rh - y);
                dst_v.data = (uint8_t *)scratch.ptr + (y / strip % 2) * strip * rbpr;
                err = vImageTentConvolve_ARGB8888(&src_v, &dst_v, temp.ptr, 0, y, kernel, kernel, NULL, kvImageEdgeExtend);
                if (err != kvImageNoError) break;
                if (pending) {
                    for (size_t row = 0; row < strip; row++)
                        memcpy(base + (y - strip + row) * bpr, pending + row * rbpr, rbpr);
                }
                pending = dst_v.data;
                if (y + dst_v.height == rh) {
                    for (size_t row = 0; row < dst_v.height; row++)
                        memcpy(base + (y + row) * bpr, pending + row * rbpr, rbpr);
                }
            }
        }
    }
    bloodsnap_cap_buf_free(&temp);
    bloodsnap_cap_buf_free(&scratch);
    return err == kvImageNoError;
}

bool bloodsnap_apply_rgba_effect(CGContextRef ctx, int kind, CGRect rect, double scale, double strength) {
    CGContextFlush(ctx);
    uint8_t *pixels = CGBitmapContextGetData(ctx);
    uint32_t w = (uint32_t)CGBitmapContextGetWidth(ctx);
    uint32_t h = (uint32_t)CGBitmapContextGetHeight(ctx);
    if (!pixels || CGBitmapContextGetBytesPerRow(ctx) != (size_t)w * 4u) return false;
    int x0 = (int)floor(CGRectGetMinX(rect) * scale);
    int y0 = (int)floor(CGRectGetMinY(rect) * scale);
    int x1 = (int)ceil(CGRectGetMaxX(rect) * scale);
    int y1 = (int)ceil(CGRectGetMaxY(rect) * scale);
    if (kind == BLOODSNAP_CMD_MOSAIC) {
        int block = (int)llround((strength >= 2.0 ? strength : 10.0) * scale);
        return bloodsnap_apply_mosaic_roi(pixels, w, h, x0, y0, x1, y1, block);
    }
    if (kind == BLOODSNAP_CMD_BLUR) {
        int radius = (int)llround((strength >= 1.0 ? strength : 8.0) * scale);
        return bloodsnap_apply_vimage_blur_roi(pixels, w, h, x0, y0, x1, y1, radius);
    }
    return false;
}

static void bloodsnap_draw_ct_text(
    CGContextRef ctx,
    NSString *text,
    CGFloat x,
    CGFloat y,
    CGFloat font_size,
    bool bold,
    bool centered,
    CGColorRef color
) {
    if (text == nil || text.length == 0) return;
    CTFontRef font = CTFontCreateWithName(
        bold ? CFSTR("HelveticaNeue-Bold") : CFSTR("HelveticaNeue"),
        (font_size > 4.0) ? font_size : 14.0,
        NULL
    );
    if (font == NULL) return;

    NSDictionary *attrs = @{
        (__bridge NSString *)kCTFontAttributeName: (__bridge id)font,
        (__bridge NSString *)kCTForegroundColorAttributeName: (__bridge id)color,
    };
    NSAttributedString *attrStr = [[NSAttributedString alloc] initWithString:text attributes:attrs];
    CTLineRef line = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)attrStr);
    if (line != NULL) {
        CGFloat ascent = 0.0, descent = 0.0, leading = 0.0;
        double width = CTLineGetTypographicBounds(line, &ascent, &descent, &leading);
        CGContextSaveGState(ctx);
        /* Context is y-flipped (top-left origin); invert text matrix so glyphs draw upright. */
        CGContextSetTextMatrix(ctx, CGAffineTransformMakeScale(1.0, -1.0));
        CGFloat drawX = centered ? (x - (CGFloat)(width * 0.5)) : x;
        CGFloat drawY = centered ? (y + (ascent - descent) * 0.5) : (y + ascent);
        CGContextSetTextPosition(ctx, drawX, drawY);
        CTLineDraw(line, ctx);
        CGContextRestoreGState(ctx);
        CFRelease(line);
    }
    CFRelease(font);
}

int32_t bloodsnap_mac_render_annotations_rgba(
    const uint8_t *base_rgba,
    uint64_t len,
    uint32_t w,
    uint32_t h,
    double scale,
    const double *cmds_f64,
    uint64_t cmds_f64_len,
    uint64_t *out_token,
    uint64_t *out_len
) {
    if (base_rgba == NULL || out_token == NULL || out_len == NULL || out_token == out_len) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    if ((cmds_f64_len % 12u) != 0u || (cmds_f64_len > 0u && cmds_f64 == NULL)) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    *out_token = 0u;
    *out_len = 0u;

    size_t total = 0;
    if (!bloodsnap_validate_rgba_dims(w, h, len, &total)) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }

    @autoreleasepool {
        bloodsnap_cap_buf_t work_buf = bloodsnap_cap_buf_alloc(total, false);
        uint8_t *work = work_buf.ptr;
        if (work == NULL) {
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        size_t pixel_count = (size_t)w * (size_t)h;
        if (bloodsnap_rgba_has_non_opaque_alpha(base_rgba, pixel_count)) {
            bloodsnap_premultiply_rgba_into(base_rgba, work, pixel_count);
        } else {
            memcpy(work, base_rgba, total);
        }

        CGColorSpaceRef cs = bloodsnap_create_colorspace(BLOODSNAP_CS_SRGB);
        if (cs == NULL) {
            bloodsnap_cap_buf_free(&work_buf);
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        CGBitmapInfo bi = (CGBitmapInfo)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big;
        CGContextRef ctx = CGBitmapContextCreate(work, w, h, 8, (size_t)w * 4u, cs, bi);
        if (ctx == NULL) {
            CGColorSpaceRelease(cs);
            bloodsnap_cap_buf_free(&work_buf);
            return BLOODSNAP_MAC_ERR_FAILED;
        }

        double s = (scale > 0.0 && isfinite(scale)) ? scale : 1.0;
        CGContextSetAllowsAntialiasing(ctx, true);
        CGContextSetShouldAntialias(ctx, true);
        /* Top-left logical coordinate system matching core/types.blood. */
        CGContextTranslateCTM(ctx, 0.0, (CGFloat)h);
        CGContextScaleCTM(ctx, (CGFloat)s, -(CGFloat)s);

        uint64_t cmd_count = cmds_f64_len / 12u;
        for (uint64_t i = 0u; i < cmd_count; i++) {
            const double *c = cmds_f64 + (i * 12u);
            int kind = (int)llround(c[0]);
            double x1 = c[1], y1 = c[2], x2 = c[3], y2 = c[4];
            double cr = c[5], cg = c[6], cb = c[7], ca = c[8];
            double sw = (c[9] > 0.0) ? c[9] : 2.0;
            double ex1 = c[10], ex2 = c[11];

            double rx = (x1 < x2) ? x1 : x2;
            double ry = (y1 < y2) ? y1 : y2;
            double rw = fabs(x2 - x1);
            double rh = fabs(y2 - y1);
            CGRect rect = CGRectMake((CGFloat)rx, (CGFloat)ry, (CGFloat)rw, (CGFloat)rh);

            if (kind == BLOODSNAP_CMD_MOSAIC || kind == BLOODSNAP_CMD_BLUR) {
                if (!bloodsnap_apply_rgba_effect(ctx, kind, rect, s, ex1)) {
                    CGContextRelease(ctx);
                    CGColorSpaceRelease(cs);
                    bloodsnap_cap_buf_free(&work_buf);
                    return BLOODSNAP_MAC_ERR_FAILED;
                }
                continue;
            }

            CGContextSaveGState(ctx);
            CGContextSetRGBStrokeColor(ctx, (CGFloat)cr, (CGFloat)cg, (CGFloat)cb, (CGFloat)ca);
            CGContextSetRGBFillColor(ctx, (CGFloat)cr, (CGFloat)cg, (CGFloat)cb, (CGFloat)ca);
            CGContextSetLineWidth(ctx, (CGFloat)sw);
            CGContextSetLineCap(ctx, kCGLineCapRound);
            CGContextSetLineJoin(ctx, kCGLineJoinRound);

            if (kind == BLOODSNAP_CMD_RECT) {
                if (ex2 > 0.5 && rw > 0.0 && rh > 0.0) {
                    CGFloat rad = (CGFloat)ex2;
                    CGFloat maxR = (CGFloat)(fmin(rw, rh) * 0.5);
                    if (rad > maxR) rad = maxR;
                    CGPathRef path = CGPathCreateWithRoundedRect(rect, rad, rad, NULL);
                    CGContextAddPath(ctx, path);
                    if (ex1 >= 0.5) {
                        CGContextFillPath(ctx);
                    } else {
                        CGContextStrokePath(ctx);
                    }
                    CGPathRelease(path);
                } else if (ex1 >= 0.5) {
                    CGContextFillRect(ctx, rect);
                } else {
                    CGContextStrokeRect(ctx, rect);
                }
            } else if (kind == BLOODSNAP_CMD_ELLIPSE) {
                if (ex1 >= 0.5) {
                    CGContextFillEllipseInRect(ctx, rect);
                } else {
                    CGContextStrokeEllipseInRect(ctx, rect);
                }
            } else if (kind == BLOODSNAP_CMD_LINE || kind == BLOODSNAP_CMD_PEN) {
                CGContextBeginPath(ctx);
                CGContextMoveToPoint(ctx, (CGFloat)x1, (CGFloat)y1);
                CGContextAddLineToPoint(ctx, (CGFloat)x2, (CGFloat)y2);
                CGContextStrokePath(ctx);
            } else if (kind == BLOODSNAP_CMD_MARKER) {
                CGContextSetRGBStrokeColor(ctx, (CGFloat)cr, (CGFloat)cg, (CGFloat)cb, (CGFloat)(ca * 0.45));
                CGContextSetLineCap(ctx, kCGLineCapSquare);
                CGContextBeginPath(ctx);
                CGContextMoveToPoint(ctx, (CGFloat)x1, (CGFloat)y1);
                CGContextAddLineToPoint(ctx, (CGFloat)x2, (CGFloat)y2);
                CGContextStrokePath(ctx);
            } else if (kind == BLOODSNAP_CMD_ARROW) {
                double dx = x2 - x1;
                double dy = y2 - y1;
                double dist = hypot(dx, dy);
                if (dist > 0.5) {
                    double angle = atan2(dy, dx);
                    double head_len = (ex1 >= 4.0) ? ex1 : fmax(10.0, sw * 4.0);
                    if (head_len > dist * 0.75) head_len = dist * 0.75;
                    double spread = 0.48; /* ~27.5 deg */
                    double shaft_x = x2 - cos(angle) * (head_len * 0.72);
                    double shaft_y = y2 - sin(angle) * (head_len * 0.72);

                    CGContextBeginPath(ctx);
                    CGContextMoveToPoint(ctx, (CGFloat)x1, (CGFloat)y1);
                    CGContextAddLineToPoint(ctx, (CGFloat)shaft_x, (CGFloat)shaft_y);
                    CGContextStrokePath(ctx);

                    double lx = x2 - cos(angle - spread) * head_len;
                    double ly = y2 - sin(angle - spread) * head_len;
                    double rx_pt = x2 - cos(angle + spread) * head_len;
                    double ry_pt = y2 - sin(angle + spread) * head_len;
                    CGContextBeginPath(ctx);
                    CGContextMoveToPoint(ctx, (CGFloat)x2, (CGFloat)y2);
                    CGContextAddLineToPoint(ctx, (CGFloat)lx, (CGFloat)ly);
                    CGContextAddLineToPoint(ctx, (CGFloat)rx_pt, (CGFloat)ry_pt);
                    CGContextClosePath(ctx);
                    CGContextFillPath(ctx);
                }
            } else if (kind == BLOODSNAP_CMD_SPOTLIGHT) {
                double dim_a = (ca > 0.0) ? ca : 0.55;
                CGContextSetRGBFillColor(ctx, (CGFloat)cr, (CGFloat)cg, (CGFloat)cb, (CGFloat)dim_a);
                CGRect full = CGRectMake(0.0, 0.0, (CGFloat)((double)w / s), (CGFloat)((double)h / s));
                CGContextBeginPath(ctx);
                CGContextAddRect(ctx, full);
                CGContextAddRect(ctx, rect);
                CGContextEOFillPath(ctx);
            } else if (kind == BLOODSNAP_CMD_COUNTER) {
                double rad = (ex2 >= 6.0) ? ex2 : fmax(11.0, sw * 3.5);
                CGRect circle = CGRectMake((CGFloat)(x1 - rad), (CGFloat)(y1 - rad), (CGFloat)(rad * 2.0), (CGFloat)(rad * 2.0));
                CGContextFillEllipseInRect(ctx, circle);
                CGContextSetRGBStrokeColor(ctx, 1.0, 1.0, 1.0, 1.0);
                CGContextSetLineWidth(ctx, 1.5);
                CGContextStrokeEllipseInRect(ctx, circle);
                long num = llround(ex1);
                if (num <= 0) num = 1;
                NSString *label = [NSString stringWithFormat:@"%ld", num];
                CGFloat comps[4] = { 1.0, 1.0, 1.0, 1.0 };
                CGColorRef white = CGColorCreate(cs, comps);
                if (white != NULL) {
                    bloodsnap_draw_ct_text(ctx, label, (CGFloat)x1, (CGFloat)y1, (CGFloat)(rad * 1.15), true, true, white);
                    CGColorRelease(white);
                }
            } else if (kind == BLOODSNAP_CMD_TEXT) {
                CGFloat fsize = (sw >= 8.0) ? (CGFloat)sw : 16.0;
                long code = llround(ex1);
                NSString *label = nil;
                if (code >= 32 && code <= 0x10FFFF) {
                    uint32_t cp = (uint32_t)code;
                    label = [[NSString alloc] initWithBytes:&cp length:4 encoding:NSUTF32LittleEndianStringEncoding];
                } else if (code > 0) {
                    label = [NSString stringWithFormat:@"#%ld", code];
                } else {
                    label = @"T";
                }
                CGFloat comps[4] = { (CGFloat)cr, (CGFloat)cg, (CGFloat)cb, (CGFloat)ca };
                CGColorRef col = CGColorCreate(cs, comps);
                if (col != NULL) {
                    bloodsnap_draw_ct_text(ctx, label, (CGFloat)x1, (CGFloat)y1, fsize, (ex2 >= 0.5), false, col);
                    CGColorRelease(col);
                }
            }

            CGContextRestoreGState(ctx);
        }

        CGContextRelease(ctx);
        CGColorSpaceRelease(cs);

        if (bloodsnap_rgba_has_non_opaque_alpha(work, (size_t)w * (size_t)h)) {
            bloodsnap_unpremultiply_rgba_inplace(work, (size_t)w * (size_t)h);
        }
        int32_t rc = bloodsnap_mac_buf_store_bytes(work, (uint64_t)total, out_token, out_len);
        bloodsnap_cap_buf_free(&work_buf);
        return rc;
    }
}
