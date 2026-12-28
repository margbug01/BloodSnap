/* macOS Vision OCR & Barcode Detection, Audited Ephemeral NSURLSession HTTPS,
 * Apple CommonCrypto SHA-256 / HMAC-SHA256, Security.framework Keychain,
 * System Dictionary (DCSCopyTextDefinition), and AXUIElement Selected Text
 * for BloodSnap (ARC only).
 */
#include "bridge.h"

#import <ApplicationServices/ApplicationServices.h>
#import <CommonCrypto/CommonDigest.h>
#import <CommonCrypto/CommonHMAC.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreServices/CoreServices.h>
#import <Foundation/Foundation.h>
#import <Security/Security.h>
#import <Vision/Vision.h>
#import "overlay_redaction.h"
#include <errno.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

#if !__has_feature(objc_arc)
#error "mac_vision_net.m must be compiled with -fobjc-arc"
#endif

/* ---- Local Helpers ---- */

static NSString *bloodsnap_vnet_copy_utf8(const uint8_t *ptr, uint64_t len, uint64_t max_len, bool allow_empty) {
    if (len == 0u) {
        return allow_empty ? @"" : nil;
    }
    if (ptr == NULL || len > max_len || len > (uint64_t)SIZE_MAX || len > (uint64_t)NSUIntegerMax) {
        return nil;
    }
    if (memchr(ptr, 0, (size_t)len) != NULL) {
        return nil;
    }
    return [[NSString alloc] initWithBytes:ptr length:(NSUInteger)len encoding:NSUTF8StringEncoding];
}

static NSString *bloodsnap_sanitize_tsv_field(NSString *s) {
    if (s == nil) return @"";
    NSString *t = [s stringByReplacingOccurrencesOfString:@"\t" withString:@" "];
    t = [t stringByReplacingOccurrencesOfString:@"\r" withString:@" "];
    t = [t stringByReplacingOccurrencesOfString:@"\n" withString:@" "];
    return t;
}

#define BLOODSNAP_OCR_MAX_EDGE 2048u
#define BLOODSNAP_VNET_MMAP_THRESHOLD ((size_t)262144u)

static CGImageRef bloodsnap_vnet_cgimage_from_rgba(const uint8_t *rgba, uint32_t w, uint32_t h, bool fullResolution) {
    if (rgba == NULL || w == 0u || h == 0u) return NULL;
    size_t bpr = (size_t)w * 4u;
    size_t total = bpr * (size_t)h;
    /* Synchronous zero-copy wrapper; caller releases CGImage before rgba is freed. */
    CGDataProviderRef prov = CGDataProviderCreateWithData(NULL, rgba, total, NULL);
    if (prov == NULL) return NULL;
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    if (cs == NULL) {
        CGDataProviderRelease(prov);
        return NULL;
    }
    /* Treat screenshots as opaque RGBX so Vision skips straight-to-premultiplied conversion. */
    CGBitmapInfo bi = (CGBitmapInfo)kCGImageAlphaNoneSkipLast | kCGBitmapByteOrder32Big;
    CGImageRef rawImg = CGImageCreate(w, h, 8, 32, bpr, cs, bi, prov, NULL, false, kCGRenderingIntentDefault);
    CGDataProviderRelease(prov);
    if (rawImg == NULL) {
        CGColorSpaceRelease(cs);
        return NULL;
    }

    if (fullResolution || (w <= BLOODSNAP_OCR_MAX_EDGE && h <= BLOODSNAP_OCR_MAX_EDGE)) {
        CGColorSpaceRelease(cs);
        return rawImg;
    }

    /* Downscale huge 4K/5K captures to <= 2048px long edge (identical accuracy, 3-4x faster). */
    double ratio = (double)BLOODSNAP_OCR_MAX_EDGE / (double)(w > h ? w : h);
    size_t nw = (size_t)fmax(1.0, llround((double)w * ratio));
    size_t nh = (size_t)fmax(1.0, llround((double)h * ratio));
    CGContextRef ctx = CGBitmapContextCreate(NULL, nw, nh, 8, nw * 4u, cs, bi);
    CGColorSpaceRelease(cs);
    if (ctx == NULL) {
        return rawImg;
    }
    CGContextSetInterpolationQuality(ctx, kCGInterpolationMedium);
    CGContextDrawImage(ctx, CGRectMake(0.0, 0.0, (CGFloat)nw, (CGFloat)nh), rawImg);
    CGImageRef scaled = CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    CGImageRelease(rawImg);
    return scaled;
}

/* ---- Vision OCR (Revision 3) + Concurrent Barcode Detection ---- */

int32_t bloodsnap_mac_vision_ocr_rgba(
    const uint8_t *rgba,
    uint64_t len,
    uint32_t w,
    uint32_t h,
    int32_t accurate,
    uint64_t *out_token,
    uint64_t *out_len
) {
    if (rgba == NULL || w == 0u || h == 0u || out_token == NULL || out_len == NULL || out_token == out_len) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    *out_token = 0u;
    *out_len = 0u;

    uint64_t expected = (uint64_t)w * (uint64_t)h * 4u;
    if (expected > BLOODSNAP_MAC_MAX_BUF_BYTES || len < expected) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }

    @autoreleasepool {
        CGImageRef cgImg = bloodsnap_vnet_cgimage_from_rgba(rgba, w, h, false);
        if (cgImg == NULL) {
            return BLOODSNAP_MAC_ERR_FAILED;
        }

        VNRecognizeTextRequest *textReq = [[VNRecognizeTextRequest alloc] init];
        if (@available(macOS 13.0, *)) {
            textReq.revision = VNRecognizeTextRequestRevision3;
            /* Explicit recognitionLanguages below avoids the slow 18-language auto-detection pass. */
            textReq.automaticallyDetectsLanguage = NO;
        }
        textReq.recognitionLevel = (accurate != 0)
            ? VNRequestTextRecognitionLevelAccurate
            : VNRequestTextRecognitionLevelFast;
        textReq.recognitionLanguages = @[@"zh-Hans", @"en-US", @"zh-Hant"];
        textReq.usesLanguageCorrection = NO;
        textReq.minimumTextHeight = 0.012f;

        VNDetectBarcodesRequest *barcodeReq = [[VNDetectBarcodesRequest alloc] init];
        barcodeReq.symbologies = @[
            VNBarcodeSymbologyQR,
            VNBarcodeSymbologyEAN13,
            VNBarcodeSymbologyCode128,
        ];

        /* Run text OCR and barcode detection concurrently on separate handlers (0ms barcode penalty). */
        dispatch_queue_t q = dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0);
        dispatch_group_t grp = dispatch_group_create();
        __block BOOL textOk = NO;
        __block BOOL barOk = NO;

        dispatch_group_async(grp, q, ^{
            @autoreleasepool {
                VNImageRequestHandler *th = [[VNImageRequestHandler alloc] initWithCGImage:cgImg options:@{}];
                NSError *err = nil;
                textOk = [th performRequests:@[textReq] error:&err];
            }
        });
        dispatch_group_async(grp, q, ^{
            @autoreleasepool {
                VNImageRequestHandler *bh = [[VNImageRequestHandler alloc] initWithCGImage:cgImg options:@{}];
                NSError *err = nil;
                barOk = [bh performRequests:@[barcodeReq] error:&err];
            }
        });
        dispatch_group_wait(grp, DISPATCH_TIME_FOREVER);
        CGImageRelease(cgImg);

        if (!textOk && !barOk && textReq.results.count == 0 && barcodeReq.results.count == 0) {
            return BLOODSNAP_MAC_ERR_FAILED;
        }

        NSMutableString *out = [NSMutableString string];

        /* Sort text observations top-to-bottom (higher y in Vision bottom-left coords first), then left-to-right. */
        NSArray<VNRecognizedTextObservation *> *textResults = textReq.results ?: @[];
        NSArray<VNRecognizedTextObservation *> *sortedText = [textResults
            sortedArrayUsingComparator:^NSComparisonResult(VNRecognizedTextObservation *a, VNRecognizedTextObservation *b) {
                CGFloat ay = a.boundingBox.origin.y + a.boundingBox.size.height * 0.5;
                CGFloat by = b.boundingBox.origin.y + b.boundingBox.size.height * 0.5;
                CGFloat lineTol = fmax(a.boundingBox.size.height, b.boundingBox.size.height) * 0.5;
                if (fabs(ay - by) > lineTol) {
                    return (ay > by) ? NSOrderedAscending : NSOrderedDescending;
                }
                if (a.boundingBox.origin.x < b.boundingBox.origin.x) return NSOrderedAscending;
                if (a.boundingBox.origin.x > b.boundingBox.origin.x) return NSOrderedDescending;
                return NSOrderedSame;
            }];

        __block NSUInteger wordBudget = 2048;
        for (VNRecognizedTextObservation *obs in sortedText) {
            VNRecognizedText *top = [obs topCandidates:1].firstObject;
            if (top == nil || top.string.length == 0) continue;
            CGRect bb = obs.boundingBox;
            NSString *clean = bloodsnap_sanitize_tsv_field(top.string);
            [out appendFormat:@"LINE\t%.6f\t%.6f\t%.6f\t%.6f\t%@\n",
                (double)bb.origin.x, (double)bb.origin.y,
                (double)bb.size.width, (double)bb.size.height,
                clean];
            if (accurate == 2 && wordBudget && [clean isEqual:top.string]) {
                [clean enumerateSubstringsInRange:NSMakeRange(0,clean.length) options:NSStringEnumerationByWords | NSStringEnumerationSubstringNotRequired usingBlock:^(__unused NSString *text, NSRange range, __unused NSRange enclosing, BOOL *stop) {
                    if (!--wordBudget) *stop = YES;
                    VNRectangleObservation *word = [top boundingBoxForRange:range error:nil];
                    if (!word || CGRectIsEmpty(word.boundingBox)) return;
                    [out appendFormat:@"WORD\t%lu\t%lu\t%.6f\t%.6f\n",(unsigned long)range.location,(unsigned long)NSMaxRange(range),CGRectGetMinX(word.boundingBox),CGRectGetMaxX(word.boundingBox)];
                }];
            }
        }

        NSArray<VNBarcodeObservation *> *barResults = barcodeReq.results ?: @[];
        for (VNBarcodeObservation *bobs in barResults) {
            NSString *payload = bobs.payloadStringValue;
            if (payload == nil || payload.length == 0) continue;
            NSString *sym = bloodsnap_sanitize_tsv_field(bobs.symbology ?: @"unknown");
            NSString *cleanPayload = bloodsnap_sanitize_tsv_field(payload);
            CGRect box = bobs.boundingBox;
            [out appendFormat:@"BARCODE\t%@\t%@\t%.6f\t%.6f\t%.6f\t%.6f\n", sym, cleanPayload,
                box.origin.x, box.origin.y, box.size.width, box.size.height];
        }

        if (out.length == 0) {
            return BLOODSNAP_MAC_OK;
        }
        NSData *utf8 = [out dataUsingEncoding:NSUTF8StringEncoding];
        if (utf8 == nil) {
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        return bloodsnap_mac_buf_store_bytes(utf8.bytes, (uint64_t)utf8.length, out_token, out_len);
    }
}

/* ---- Persistent Warm Vision Worker (--vision-worker --serve) + Non-Blocking Async OCR ---- */

#define BLOODSNAP_VW_SERVE_REQ_MAGIC  0x5356534Du /* 'MSVS' */
#define BLOODSNAP_VW_SERVE_RESP_MAGIC 0x5456534Du /* 'MSVT' */
#define BLOODSNAP_VW_IDLE_TIMEOUT_MS  4000
#define BLOODSNAP_VW_REDACT_MAGIC     0x5256534Du /* 'MSVR', scale in hundredths instead of accuracy */
#define BLOODSNAP_VW_MAX_REQ_BYTES    67108864u   /* 64 MiB */
#define BLOODSNAP_VW_MAX_RESP_BYTES   8388608u    /* 8 MiB */

static uint64_t bloodsnap_vnet_monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000L);
}

static bool bloodsnap_vnet_fd_read_exact(int fd, void *dst, size_t len, int timeout_ms) {
    uint8_t *p = (uint8_t *)dst;
    size_t got = 0;
    uint64_t deadline = (timeout_ms >= 0) ? (bloodsnap_vnet_monotonic_ms() + (uint64_t)timeout_ms) : 0u;
    while (got < len) {
        if (timeout_ms >= 0) {
            uint64_t now = bloodsnap_vnet_monotonic_ms();
            if (now >= deadline) return false;
            int rem = (int)(deadline - now);
            struct pollfd pfd = { .fd = fd, .events = POLLIN, .revents = 0 };
            int pr = poll(&pfd, 1, rem);
            if (pr < 0) {
                if (errno == EINTR) continue;
                return false;
            }
            if (pr == 0) return false;
        }
        ssize_t n = read(fd, p + got, len - got);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        got += (size_t)n;
    }
    return true;
}

static bool bloodsnap_vnet_fd_write_exact(int fd, const void *src, size_t len, int timeout_ms) {
    const uint8_t *p = (const uint8_t *)src;
    size_t sent = 0;
    uint64_t deadline = (timeout_ms >= 0) ? (bloodsnap_vnet_monotonic_ms() + (uint64_t)timeout_ms) : 0u;
    while (sent < len) {
        if (timeout_ms >= 0) {
            uint64_t now = bloodsnap_vnet_monotonic_ms();
            if (now >= deadline) return false;
            int rem = (int)(deadline - now);
            struct pollfd pfd = { .fd = fd, .events = POLLOUT, .revents = 0 };
            int pr = poll(&pfd, 1, rem);
            if (pr < 0) {
                if (errno == EINTR) continue;
                return false;
            }
            if (pr == 0) return false;
        }
        ssize_t n = write(fd, p + sent, len - sent);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        sent += (size_t)n;
    }
    return true;
}

static uint8_t *bloodsnap_vnet_alloc_buf(size_t n, bool *out_mmap) {
    *out_mmap = false;
    if (n == 0) return NULL;
    if (n >= BLOODSNAP_VNET_MMAP_THRESHOLD) {
        void *m = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (m != MAP_FAILED) {
            *out_mmap = true;
            return (uint8_t *)m;
        }
    }
    return (uint8_t *)malloc(n);
}

static void bloodsnap_vnet_free_buf(uint8_t *p, size_t n, bool is_mmap) {
    if (p == NULL) return;
    if (is_mmap) {
        (void)munmap(p, n);
    } else {
        free(p);
    }
}

int32_t bloodsnap_mac_vision_worker_serve(void) {
    (void)fcntl(STDOUT_FILENO, F_SETNOSIGPIPE, 1);
    for (;;) {
        uint32_t hdr[5] = {0};
        if (!bloodsnap_vnet_fd_read_exact(STDIN_FILENO, hdr, sizeof(hdr), BLOODSNAP_VW_IDLE_TIMEOUT_MS)) {
            return 0; /* Release Vision models after a short idle period. */
        }
        bool redact = hdr[0] == BLOODSNAP_VW_REDACT_MAGIC;
        if (!redact && hdr[0] != BLOODSNAP_VW_SERVE_REQ_MAGIC) {
            return 2;
        }
        uint32_t w = hdr[1];
        uint32_t h = hdr[2];
        uint32_t accurate = hdr[3];
        uint32_t plen = hdr[4];

        if (!redact && w == 0u && h == 0u && plen == 0u) {
            /* Warmup ping: load Vision + CoreML + ANE runtime on a tiny 32x32 frame */
            uint8_t dummy[32u * 32u * 4u];
            memset(dummy, 0xF5, sizeof(dummy));
            uint64_t tok = 0u, tlen = 0u;
            (void)bloodsnap_mac_vision_ocr_rgba(dummy, sizeof(dummy), 32u, 32u, (int32_t)accurate, &tok, &tlen);
            if (tok != 0u) bloodsnap_mac_buf_free(tok);
            uint32_t resp[3] = { BLOODSNAP_VW_SERVE_RESP_MAGIC, 0u, 0u };
            if (!bloodsnap_vnet_fd_write_exact(STDOUT_FILENO, resp, sizeof(resp), 5000)) {
                return 0;
            }
            continue;
        }

        if (w == 0u || h == 0u || w > 16384u || h > 16384u ||
            (uint64_t)w * (uint64_t)h * 4u != (uint64_t)plen ||
            plen > BLOODSNAP_VW_MAX_REQ_BYTES) {
            uint32_t resp[3] = { BLOODSNAP_VW_SERVE_RESP_MAGIC, 1u, 0u };
            (void)bloodsnap_vnet_fd_write_exact(STDOUT_FILENO, resp, sizeof(resp), 5000);
            return 3;
        }

        bool is_mmap = false;
        uint8_t *rgba = bloodsnap_vnet_alloc_buf((size_t)plen, &is_mmap);
        if (rgba == NULL) {
            uint32_t resp[3] = { BLOODSNAP_VW_SERVE_RESP_MAGIC, 2u, 0u };
            (void)bloodsnap_vnet_fd_write_exact(STDOUT_FILENO, resp, sizeof(resp), 5000);
            return 4;
        }
        if (!bloodsnap_vnet_fd_read_exact(STDIN_FILENO, rgba, (size_t)plen, 10000)) {
            bloodsnap_vnet_free_buf(rgba, (size_t)plen, is_mmap);
            return 0;
        }

        if (redact) {
            @autoreleasepool {
                CGImageRef image = bloodsnap_vnet_cgimage_from_rgba(rgba,w,h,true);
                NSArray *boxes = image ? bloodsnap_sensitive_regions(image,MAX(1.,accurate/100.)) : nil;
                CGImageRelease(image);
                NSMutableData *payload = [NSMutableData data];
                for (NSValue *value in boxes) {
                    CGRect rect = value.rectValue;
                    [payload appendBytes:&rect length:sizeof(rect)];
                }
                uint32_t response[] = {BLOODSNAP_VW_SERVE_RESP_MAGIC, boxes ? 0u : 1u, (uint32_t)payload.length};
                bool sent = bloodsnap_vnet_fd_write_exact(STDOUT_FILENO,response,sizeof(response),5000) &&
                    bloodsnap_vnet_fd_write_exact(STDOUT_FILENO,payload.bytes,payload.length,5000);
                if (!sent) { bloodsnap_vnet_free_buf(rgba,plen,is_mmap); return 0; }
            }
            bloodsnap_vnet_free_buf(rgba,plen,is_mmap);
            continue;
        }
        uint64_t tok = 0u, tlen = 0u;
        int32_t rc = bloodsnap_mac_vision_ocr_rgba(rgba, (uint64_t)plen, w, h, (int32_t)accurate, &tok, &tlen);
        bloodsnap_vnet_free_buf(rgba, (size_t)plen, is_mmap);

        uint32_t out_len = (rc == BLOODSNAP_MAC_OK && tlen <= BLOODSNAP_VW_MAX_RESP_BYTES) ? (uint32_t)tlen : 0u;
        uint32_t resp[3] = {
            BLOODSNAP_VW_SERVE_RESP_MAGIC,
            (rc == BLOODSNAP_MAC_OK) ? 0u : 1u,
            out_len,
        };
        bool wrote = bloodsnap_vnet_fd_write_exact(STDOUT_FILENO, resp, sizeof(resp), 5000);
        if (wrote && out_len > 0u && tok != 0u) {
            uint8_t *tmp = (uint8_t *)malloc(out_len);
            if (tmp != NULL) {
                uint64_t copied = bloodsnap_mac_buf_copy(tok, tmp, out_len);
                if (copied == out_len) {
                    wrote = bloodsnap_vnet_fd_write_exact(STDOUT_FILENO, tmp, out_len, 5000);
                } else {
                    wrote = false;
                }
                free(tmp);
            } else {
                wrote = false;
            }
        }
        if (tok != 0u) bloodsnap_mac_buf_free(tok);
        if (!wrote) return 0;
    }
}

static pthread_mutex_t g_vw_mu = PTHREAD_MUTEX_INITIALIZER;
static pid_t g_vw_pid = -1;
static int g_vw_in_fd = -1;
static int g_vw_out_fd = -1;
static bool g_vw_atexit_reg = false;
static bool g_vw_warm = false;

static pthread_mutex_t g_ocr_cache_mu = PTHREAD_MUTEX_INITIALIZER;
static CGImageRef g_last_ocr_cgimage = NULL;

static dispatch_queue_t bloodsnap_ocr_serial_queue(void) {
    static dispatch_queue_t sQueue = nil;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        dispatch_queue_attr_t attr = dispatch_queue_attr_make_with_qos_class(
            DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0
        );
        sQueue = dispatch_queue_create("local.bloodsnap.ocr.worker", attr);
    });
    return sQueue;
}

static bool bloodsnap_vw_resolve_exe(char *buf, size_t cap) {
    const char *env = getenv("BLOODSNAP_VISION_WORKER_BIN");
    if (env != NULL && env[0] != '\0') {
        size_t n = strlen(env);
        if (n < cap) {
            memcpy(buf, env, n + 1u);
            return true;
        }
    }
    uint32_t sz = (uint32_t)cap;
    if (_NSGetExecutablePath(buf, &sz) != 0) {
        return false;
    }
    const char *name = strrchr(buf, '/');
    return name && strcmp(name + 1, "BloodSnap") == 0;
}

static dispatch_group_t g_vw_exit;

static void bloodsnap_vw_close_locked(void) {
    g_vw_exit = nil;
    if (g_vw_in_fd >= 0) {
        close(g_vw_in_fd);
        g_vw_in_fd = -1;
    }
    if (g_vw_out_fd >= 0) {
        close(g_vw_out_fd);
        g_vw_out_fd = -1;
    }
    if (g_vw_pid > 0) {
        int st = 0;
        pid_t r = waitpid(g_vw_pid, &st, WNOHANG);
        if (r == 0) {
            /* Give the worker a short beat to exit on stdin EOF before SIGTERM */
            usleep(15000);
            r = waitpid(g_vw_pid, &st, WNOHANG);
            if (r == 0) {
                kill(g_vw_pid, SIGTERM);
                (void)waitpid(g_vw_pid, &st, 0);
            }
        }
        g_vw_pid = -1;
    }
    g_vw_warm = false;
}

void bloodsnap_mac_vision_worker_shutdown(void) {
    pthread_mutex_lock(&g_vw_mu);
    bloodsnap_vw_close_locked();
    pthread_mutex_unlock(&g_vw_mu);
    bloodsnap_mac_vision_ocr_clear_cached_cgimage();
}

static bool bloodsnap_vw_spawn_locked(void) {
    if (g_vw_pid > 0 && g_vw_in_fd >= 0 && g_vw_out_fd >= 0) {
        int st = 0;
        if (waitpid(g_vw_pid, &st, WNOHANG) == 0) {
            return true;
        }
        bloodsnap_vw_close_locked();
    }

    char exe[4096];
    if (!bloodsnap_vw_resolve_exe(exe, sizeof(exe))) {
        return false;
    }

    int in_pipe[2] = {-1, -1};
    int out_pipe[2] = {-1, -1};
    if (pipe(in_pipe) != 0) return false;
    if (pipe(out_pipe) != 0) {
        close(in_pipe[0]);
        close(in_pipe[1]);
        return false;
    }

    (void)fcntl(in_pipe[1], F_SETFD, FD_CLOEXEC);
    (void)fcntl(out_pipe[0], F_SETFD, FD_CLOEXEC);
    (void)fcntl(in_pipe[1], F_SETNOSIGPIPE, 1);
    (void)fcntl(out_pipe[0], F_SETNOSIGPIPE, 1);

    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, in_pipe[0], STDIN_FILENO);
    posix_spawn_file_actions_adddup2(&fa, out_pipe[1], STDOUT_FILENO);
    posix_spawn_file_actions_addclose(&fa, in_pipe[0]);
    posix_spawn_file_actions_addclose(&fa, in_pipe[1]);
    posix_spawn_file_actions_addclose(&fa, out_pipe[0]);
    posix_spawn_file_actions_addclose(&fa, out_pipe[1]);

    char arg1[] = "--vision-worker";
    char arg2[] = "--serve";
    char *argv[] = { exe, arg1, arg2, NULL };
    pid_t pid = -1;
    int sp = posix_spawn(&pid, exe, &fa, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&fa);

    close(in_pipe[0]);
    close(out_pipe[1]);
    if (sp != 0 || pid <= 0) {
        close(in_pipe[1]);
        close(out_pipe[0]);
        return false;
    }

    static uint64_t generation;
    const uint64_t launched=++generation;
    g_vw_pid = pid;
    g_vw_in_fd = in_pipe[1];
    g_vw_out_fd = out_pipe[0];
    g_vw_warm = false;
    // Wait outside the request mutex. WNOWAIT keeps reaping serialized with
    // explicit shutdown, so a stale worker cannot close a replacement's pipes.
    g_vw_exit=dispatch_group_create();
    dispatch_group_async(g_vw_exit,dispatch_get_global_queue(QOS_CLASS_UTILITY,0),^{
        siginfo_t info={0};
        int rc;
        do { rc=waitid(P_PID,pid,&info,WEXITED|WNOWAIT); } while (rc<0 && errno==EINTR);
        pthread_mutex_lock(&g_vw_mu);
        if (g_vw_pid==pid && launched==generation && !rc) bloodsnap_vw_close_locked();
        pthread_mutex_unlock(&g_vw_mu);
    });
    if (!g_vw_atexit_reg) {
        g_vw_atexit_reg = true;
        atexit(bloodsnap_mac_vision_worker_shutdown);
    }
    return true;
}

static NSArray<NSValue *> *bloodsnap_request_sensitive_regions(CGImageRef crop, CGFloat scale) {
    size_t w=CGImageGetWidth(crop), h=CGImageGetHeight(crop);
    if (!w || !h) return nil;
    // Preserve full resolution for images outside the worker's existing IPC limits.
    if (w>16384 || h>16384 || w*h*4>BLOODSNAP_VW_MAX_REQ_BYTES) return bloodsnap_sensitive_regions(crop,scale);
    CGColorSpaceRef cs=CGColorSpaceCreateDeviceRGB();
    CGContextRef c=CGBitmapContextCreate(NULL,w,h,8,w*4,cs,(CGBitmapInfo)kCGImageAlphaNoneSkipLast|kCGBitmapByteOrder32Big);
    CGColorSpaceRelease(cs);
    if (!c) return nil;
    CGContextDrawImage(c,CGRectMake(0,0,w,h),crop);
    uint32_t header[]={BLOODSNAP_VW_REDACT_MAGIC,(uint32_t)w,(uint32_t)h,(uint32_t)lround(scale*100),(uint32_t)(w*h*4)};
    uint32_t reply[3]={0};
    pthread_mutex_lock(&g_vw_mu);
    bool ok=bloodsnap_vw_spawn_locked() && bloodsnap_vnet_fd_write_exact(g_vw_in_fd,header,sizeof(header),5000) &&
        bloodsnap_vnet_fd_write_exact(g_vw_in_fd,CGBitmapContextGetData(c),w*h*4,10000);
    CGContextRelease(c);
    ok=ok && bloodsnap_vnet_fd_read_exact(g_vw_out_fd,reply,sizeof(reply),30000) && reply[0]==BLOODSNAP_VW_SERVE_RESP_MAGIC &&
        !reply[1] && reply[2]<=BLOODSNAP_VW_MAX_RESP_BYTES && reply[2]%sizeof(CGRect)==0;
    NSMutableData *data=ok ? [NSMutableData dataWithLength:reply[2]] : nil;
    if (ok && reply[2]) ok=bloodsnap_vnet_fd_read_exact(g_vw_out_fd,data.mutableBytes,reply[2],5000);
    if (!ok) bloodsnap_vw_close_locked();
    pthread_mutex_unlock(&g_vw_mu);
    if (!ok) return nil;
    const CGRect *rects=data.bytes;
    NSMutableArray *result=[NSMutableArray array];
    for (NSUInteger i=0;i<data.length/sizeof(CGRect);i++) {
        if (CGRectIsEmpty(rects[i]) || !CGRectContainsRect(CGRectMake(0,0,1,1),rects[i])) return nil;
        [result addObject:[NSValue valueWithRect:rects[i]]];
    }
    return result;
}

void bloodsnap_detect_sensitive(CGImageRef crop, CGFloat scale, void (^completion)(NSArray<NSValue *> *)) {
    CGImageRetain(crop);
    dispatch_async(bloodsnap_ocr_serial_queue(), ^{
        @autoreleasepool {
            NSArray *boxes=bloodsnap_request_sensitive_regions(crop,MAX(1,scale));
            CGImageRelease(crop);
            dispatch_async(dispatch_get_main_queue(), ^{ completion(boxes); });
        }
    });
}

void bloodsnap_mac_vision_worker_prewarm(void) {
    dispatch_async(bloodsnap_ocr_serial_queue(), ^{
        pthread_mutex_lock(&g_vw_mu);
        if (g_vw_pid > 0 && g_vw_warm) {
            pthread_mutex_unlock(&g_vw_mu);
            return;
        }
        if (bloodsnap_vw_spawn_locked()) {
            uint32_t ping[5] = { BLOODSNAP_VW_SERVE_REQ_MAGIC, 0u, 0u, 1u, 0u };
            uint32_t resp[3] = {0};
            if (bloodsnap_vnet_fd_write_exact(g_vw_in_fd, ping, sizeof(ping), 5000) &&
                bloodsnap_vnet_fd_read_exact(g_vw_out_fd, resp, sizeof(resp), 25000) &&
                resp[0] == BLOODSNAP_VW_SERVE_RESP_MAGIC && resp[1] == 0u) {
                g_vw_warm = true;
            } else {
                bloodsnap_vw_close_locked();
            }
        }
        pthread_mutex_unlock(&g_vw_mu);
    });
}

int32_t bloodsnap_mac_vision_ocr_persistent_rgba(
    const uint8_t *rgba,
    uint64_t len,
    uint32_t w,
    uint32_t h,
    int32_t accurate,
    uint64_t *out_token,
    uint64_t *out_len
) {
    if (rgba == NULL || w == 0u || h == 0u || out_token == NULL || out_len == NULL || out_token == out_len) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    *out_token = 0u;
    *out_len = 0u;

    uint64_t expected = (uint64_t)w * (uint64_t)h * 4u;
    if (expected > BLOODSNAP_VW_MAX_REQ_BYTES || len < expected) {
        return bloodsnap_mac_vision_ocr_rgba(rgba, len, w, h, accurate, out_token, out_len);
    }

    pthread_mutex_lock(&g_vw_mu);
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!bloodsnap_vw_spawn_locked()) {
            pthread_mutex_unlock(&g_vw_mu);
            return bloodsnap_mac_vision_ocr_rgba(rgba, len, w, h, accurate, out_token, out_len);
        }

        uint32_t hdr[5] = {
            BLOODSNAP_VW_SERVE_REQ_MAGIC,
            w,
            h,
            accurate == 2 ? 2u : (accurate != 0) ? 1u : 0u,
            (uint32_t)expected,
        };
        int read_timeout = g_vw_warm ? 10000 : 30000;
        bool ok = bloodsnap_vnet_fd_write_exact(g_vw_in_fd, hdr, sizeof(hdr), 5000)
               && bloodsnap_vnet_fd_write_exact(g_vw_in_fd, rgba, (size_t)expected, 10000);
        uint32_t resp[3] = {0};
        if (ok) {
            ok = bloodsnap_vnet_fd_read_exact(g_vw_out_fd, resp, sizeof(resp), read_timeout)
              && resp[0] == BLOODSNAP_VW_SERVE_RESP_MAGIC
              && resp[2] <= BLOODSNAP_VW_MAX_RESP_BYTES;
        }
        if (!ok) {
            bloodsnap_vw_close_locked();
            continue;
        }

        g_vw_warm = true;
        uint32_t status = resp[1];
        uint32_t tsv_len = resp[2];
        if (status != 0u) {
            pthread_mutex_unlock(&g_vw_mu);
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        if (tsv_len == 0u) {
            pthread_mutex_unlock(&g_vw_mu);
            return BLOODSNAP_MAC_OK;
        }

        uint8_t *tsv = (uint8_t *)malloc(tsv_len);
        if (tsv == NULL) {
            bloodsnap_vw_close_locked();
            pthread_mutex_unlock(&g_vw_mu);
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        if (!bloodsnap_vnet_fd_read_exact(g_vw_out_fd, tsv, tsv_len, 5000)) {
            free(tsv);
            bloodsnap_vw_close_locked();
            continue;
        }
        pthread_mutex_unlock(&g_vw_mu);
        int32_t rc = bloodsnap_mac_buf_store_bytes(tsv, (uint64_t)tsv_len, out_token, out_len);
        free(tsv);
        return rc;
    }
    pthread_mutex_unlock(&g_vw_mu);
    return bloodsnap_mac_vision_ocr_rgba(rgba, len, w, h, accurate, out_token, out_len);
}

void *bloodsnap_mac_vision_ocr_take_cached_cgimage(void) {
    pthread_mutex_lock(&g_ocr_cache_mu);
    CGImageRef img = g_last_ocr_cgimage;
    g_last_ocr_cgimage = NULL;
    pthread_mutex_unlock(&g_ocr_cache_mu);
    return (void *)img;
}

void bloodsnap_mac_vision_ocr_clear_cached_cgimage(void) {
    pthread_mutex_lock(&g_ocr_cache_mu);
    if (g_last_ocr_cgimage != NULL) {
        CGImageRelease(g_last_ocr_cgimage);
        g_last_ocr_cgimage = NULL;
    }
    pthread_mutex_unlock(&g_ocr_cache_mu);
}

#import "capture_lines.h"
@implementation BloodSnapTextLine
@end

static NSArray<BloodSnapTextLine *> *bloodsnap_take_lines(uint64_t token, uint64_t length) {
    if (!token) return @[];
    NSMutableData *data = [NSMutableData dataWithLength:length];
    uint64_t copied = bloodsnap_mac_buf_copy(token, data.mutableBytes, length);
    bloodsnap_mac_buf_free(token);
    if (copied != length) return nil;
    NSString *tsv = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    NSMutableArray *lines = [NSMutableArray array];
    for (NSString *row in [tsv componentsSeparatedByString:@"\n"]) {
        NSArray<NSString *> *fields = [row componentsSeparatedByString:@"\t"];
        if (fields.count == 5 && [fields.firstObject isEqual:@"WORD"]) {
            BloodSnapTextLine *line = lines.lastObject;
            NSUInteger start = fields[1].integerValue, end = fields[2].integerValue;
            double left = fields[3].doubleValue, right = fields[4].doubleValue;
            if (start < end && end <= line.text.length && left >= CGRectGetMinX(line.box) && right <= CGRectGetMaxX(line.box) && right > left) {
                if (!line.wordEdges) line.wordEdges = [NSMutableDictionary dictionary];
                line.wordEdges[@(start)] = @(left);
                line.wordEdges[@(end)] = @(right);
            }
            continue;
        }
        if (fields.count != 6 || ![fields.firstObject isEqual:@"LINE"] || !fields.lastObject.length) continue;
        CGRect box = CGRectMake(fields[1].doubleValue, fields[2].doubleValue, fields[3].doubleValue, fields[4].doubleValue);
        box = CGRectIntersection(box, CGRectMake(0,0,1,1));
        if (CGRectIsEmpty(box)) continue;
        BloodSnapTextLine *line = [BloodSnapTextLine new];
        line.text = fields.lastObject;
        line.box = box;
        [lines addObject:line];
    }
    return lines;
}

#import "qr_actions.h"
static int32_t bloodsnap_run_ocr(void *cgimage_ptr, double scale, int32_t accurate, int32_t result_mode, CGRect screenRect,
                            void (^completion)(NSArray<BloodSnapTextLine *> *)) {
    if (cgimage_ptr == NULL) return BLOODSNAP_MAC_ERR_INVALID_ARG;
    CGImageRef img = CGImageRetain((CGImageRef)cgimage_ptr);
    size_t origW = CGImageGetWidth(img);
    size_t origH = CGImageGetHeight(img);
    if (origW == 0 || origH == 0) {
        CGImageRelease(img);
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    double savedScale = (scale > 0.0 && isfinite(scale)) ? scale : 1.0;

    dispatch_async(bloodsnap_ocr_serial_queue(), ^{
        @autoreleasepool {
            if (!completion) {
                pthread_mutex_lock(&g_ocr_cache_mu);
                if (g_last_ocr_cgimage) CGImageRelease(g_last_ocr_cgimage);
                g_last_ocr_cgimage = CGImageRetain(img);
                pthread_mutex_unlock(&g_ocr_cache_mu);
            }

            size_t sendW = origW;
            size_t sendH = origH;
            if (sendW > BLOODSNAP_OCR_MAX_EDGE || sendH > BLOODSNAP_OCR_MAX_EDGE) {
                double ratio = (double)BLOODSNAP_OCR_MAX_EDGE / (double)(sendW > sendH ? sendW : sendH);
                sendW = (size_t)fmax(1.0, llround((double)sendW * ratio));
                sendH = (size_t)fmax(1.0, llround((double)sendH * ratio));
            }
            size_t bpr = sendW * 4u;
            size_t total = bpr * sendH;
            bool is_mmap = false;
            uint8_t *rgba = bloodsnap_vnet_alloc_buf(total, &is_mmap);
            uint64_t tok = 0u, tlen = 0u;
            int32_t rc = BLOODSNAP_MAC_ERR_FAILED;

            if (rgba != NULL) {
                CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
                if (cs != NULL) {
                    CGBitmapInfo bi = (CGBitmapInfo)kCGImageAlphaNoneSkipLast | kCGBitmapByteOrder32Big;
                    CGContextRef ctx = CGBitmapContextCreate(rgba, sendW, sendH, 8, bpr, cs, bi);
                    CGColorSpaceRelease(cs);
                    if (ctx != NULL) {
                        CGContextSetBlendMode(ctx, kCGBlendModeCopy);
                        CGContextSetInterpolationQuality(ctx, kCGInterpolationMedium);
                        CGContextDrawImage(ctx, CGRectMake(0.0, 0.0, (CGFloat)sendW, (CGFloat)sendH), img);
                        CGContextRelease(ctx);
                        rc = bloodsnap_mac_vision_ocr_persistent_rgba(
                            rgba, (uint64_t)total, (uint32_t)sendW, (uint32_t)sendH, accurate, &tok, &tlen
                        );
                    }
                }
                bloodsnap_vnet_free_buf(rgba, total, is_mmap);
            }

            CGImageRelease(img);
            if (completion) {
                NSArray *lines = rc == BLOODSNAP_MAC_OK ? bloodsnap_take_lines(tok,tlen) : nil;
                dispatch_async(dispatch_get_main_queue(), ^{ completion(lines); });
                return;
            }
            if (result_mode == 1 && rc == BLOODSNAP_MAC_OK) {
                NSMutableData *data = [NSMutableData dataWithLength:tlen];
                if (bloodsnap_mac_buf_copy(tok,data.mutableBytes,tlen) == tlen) {
                    NSString *tsv = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
                    NSArray *codes = bloodsnap_qr_parse(tsv);
                    dispatch_async(dispatch_get_main_queue(), ^{ bloodsnap_qr_present(codes,screenRect); });
                }
            }
            int64_t scale_x100 = (int64_t)llround(savedScale * 100.0);
            int64_t ok_flag = (rc == BLOODSNAP_MAC_OK) ? result_mode : 0;
            (void)bloodsnap_mac_event_push(
                BLOODSNAP_EVENT_OVERLAY_OCR_DONE,
                (int64_t)origW,
                (int64_t)origH,
                scale_x100,
                ok_flag,
                tok,
                tlen
            );
        }
    });
    return BLOODSNAP_MAC_OK;
}

int32_t bloodsnap_mac_vision_ocr_async_cgimage(void *image, double scale, int32_t accurate, int32_t mode, CGRect screenRect) {
    return bloodsnap_run_ocr(image, scale, accurate, mode, screenRect, nil);
}

// Request word geometry only for pin selection. Other OCR clients retain the LINE/BARCODE protocol.
void bloodsnap_read_pin_lines(CGImageRef image, void (^completion)(NSArray<BloodSnapTextLine *> *)) {
    if (bloodsnap_run_ocr(image, 1, 2, 0, CGRectZero, completion) != BLOODSNAP_MAC_OK)
        dispatch_async(dispatch_get_main_queue(), ^{ completion(nil); });
}

void bloodsnap_read_lines(CGImageRef image, void (^completion)(NSArray<BloodSnapTextLine *> *)) {
    if (bloodsnap_run_ocr(image, 1, 1, 0, CGRectZero, completion) != BLOODSNAP_MAC_OK)
        dispatch_async(dispatch_get_main_queue(), ^{ completion(nil); });
}

/* ---- Audited Ephemeral NSURLSession HTTPS Client ---- */

static NSURL *bloodsnap_validate_http_url(const uint8_t *url_ptr, uint64_t url_len) {
    if (url_ptr == NULL || url_len == 0u || url_len > 65536u) {
        return nil;
    }
    for (uint64_t i = 0u; i < url_len; i++) {
        uint8_t b = url_ptr[i];
        if (b <= 0x20u || b == 0x7fu) {
            return nil;
        }
    }
    NSString *s = [[NSString alloc] initWithBytes:url_ptr length:(NSUInteger)url_len encoding:NSUTF8StringEncoding];
    if (s == nil) return nil;
    NSURL *url = [NSURL URLWithString:s];
    if (url == nil || url.scheme == nil || url.host == nil || url.host.length == 0) {
        return nil;
    }
    NSString *scheme = url.scheme.lowercaseString;
    if ([scheme isEqualToString:@"https"]) {
        return url;
    }
    /* Allow plaintext http ONLY for explicit local loopback endpoints (e.g. local Ollama/test server). */
    if ([scheme isEqualToString:@"http"]) {
        NSString *host = url.host.lowercaseString;
        if ([host isEqualToString:@"127.0.0.1"] || [host isEqualToString:@"localhost"] || [host isEqualToString:@"::1"]) {
            return url;
        }
    }
    return nil;
}

static bool bloodsnap_header_value_safe(const uint8_t *ptr, uint64_t len) {
    if (len == 0u) return true;
    if (ptr == NULL || len > 16384u) return false;
    for (uint64_t i = 0u; i < len; i++) {
        uint8_t b = ptr[i];
        if (b == 0u || b == (uint8_t)'\r' || b == (uint8_t)'\n') {
            return false;
        }
    }
    return true;
}

static int32_t bloodsnap_http_request(
    NSString *method,
    const uint8_t *url_ptr,
    uint64_t url_len,
    const uint8_t *auth_ptr,
    uint64_t auth_len,
    const uint8_t *body_ptr,
    uint64_t body_len,
    uint32_t timeout_ms,
    int32_t *out_status,
    uint64_t *out_token,
    uint64_t *out_len
) {
    if (out_status == NULL || out_token == NULL || out_len == NULL || out_token == out_len) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    *out_status = 0;
    *out_token = 0u;
    *out_len = 0u;

    if (body_len > BLOODSNAP_MAC_MAX_BUF_BYTES || (body_len > 0u && body_ptr == NULL)) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    if (!bloodsnap_header_value_safe(auth_ptr, auth_len)) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }

    @autoreleasepool {
        NSURL *url = bloodsnap_validate_http_url(url_ptr, url_len);
        if (url == nil) {
            return BLOODSNAP_MAC_ERR_INVALID_URL;
        }

        double timeout_sec = (timeout_ms == 0u) ? 15.0 : ((double)timeout_ms / 1000.0);
        if (timeout_sec < 0.5) timeout_sec = 0.5;
        if (timeout_sec > 120.0) timeout_sec = 120.0;

        NSURLSessionConfiguration *cfg = [NSURLSessionConfiguration ephemeralSessionConfiguration];
        cfg.URLCache = nil;
        cfg.HTTPCookieStorage = nil;
        cfg.HTTPShouldSetCookies = NO;
        cfg.URLCredentialStorage = nil;
        cfg.requestCachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
        cfg.timeoutIntervalForRequest = timeout_sec;
        cfg.timeoutIntervalForResource = timeout_sec;

        NSMutableURLRequest *req = [NSMutableURLRequest requestWithURL:url
                                                           cachePolicy:NSURLRequestReloadIgnoringLocalCacheData
                                                       timeoutInterval:timeout_sec];
        req.HTTPMethod = method;
        [req setValue:@"application/json" forHTTPHeaderField:@"Accept"];
        [req setValue:@"BloodSnap/0.1.0" forHTTPHeaderField:@"User-Agent"];
        if ([method isEqualToString:@"POST"]) {
            [req setValue:@"application/json; charset=utf-8" forHTTPHeaderField:@"Content-Type"];
            if (body_len > 0u) {
                req.HTTPBody = [NSData dataWithBytes:body_ptr length:(NSUInteger)body_len];
            }
        }
        if (auth_len > 0u) {
            NSString *auth = [[NSString alloc] initWithBytes:auth_ptr length:(NSUInteger)auth_len encoding:NSUTF8StringEncoding];
            if (auth == nil) {
                return BLOODSNAP_MAC_ERR_INVALID_ARG;
            }
            [req setValue:auth forHTTPHeaderField:@"Authorization"];
        }

        NSURLSession *session = [NSURLSession sessionWithConfiguration:cfg];
        dispatch_semaphore_t sem = dispatch_semaphore_create(0);
        __block NSData *respData = nil;
        __block NSInteger statusCode = 0;
        __block NSError *reqErr = nil;

        NSURLSessionDataTask *task = [session dataTaskWithRequest:req
                                                completionHandler:^(NSData *data, NSURLResponse *response, NSError *error) {
            respData = data;
            reqErr = error;
            if ([response isKindOfClass:[NSHTTPURLResponse class]]) {
                statusCode = ((NSHTTPURLResponse *)response).statusCode;
            }
            dispatch_semaphore_signal(sem);
        }];
        [task resume];

        int64_t wait_ns = (int64_t)((timeout_sec + 1.0) * (double)NSEC_PER_SEC);
        dispatch_time_t deadline = dispatch_time(DISPATCH_TIME_NOW, wait_ns);
        if (dispatch_semaphore_wait(sem, deadline) != 0) {
            [session invalidateAndCancel];
            return BLOODSNAP_MAC_ERR_TIMEOUT;
        }
        [session finishTasksAndInvalidate];

        if (reqErr != nil) {
            if (reqErr.code == NSURLErrorTimedOut) {
                return BLOODSNAP_MAC_ERR_TIMEOUT;
            }
            return BLOODSNAP_MAC_ERR_FAILED;
        }

        *out_status = (int32_t)statusCode;
        if (respData != nil && respData.length > 0) {
            int32_t rc = bloodsnap_mac_buf_store_bytes(respData.bytes, (uint64_t)respData.length, out_token, out_len);
            if (rc != BLOODSNAP_MAC_OK) {
                return rc;
            }
        }
        return BLOODSNAP_MAC_OK;
    }
}

int32_t bloodsnap_mac_http_post_json(
    const uint8_t *url,
    uint64_t url_len,
    const uint8_t *auth_header,
    uint64_t auth_len,
    const uint8_t *body,
    uint64_t body_len,
    uint32_t timeout_ms,
    int32_t *out_status,
    uint64_t *out_token,
    uint64_t *out_len
) {
    return bloodsnap_http_request(@"POST", url, url_len, auth_header, auth_len, body, body_len, timeout_ms, out_status, out_token, out_len);
}

int32_t bloodsnap_mac_http_get(
    const uint8_t *url,
    uint64_t url_len,
    const uint8_t *auth_header,
    uint64_t auth_len,
    uint32_t timeout_ms,
    int32_t *out_status,
    uint64_t *out_token,
    uint64_t *out_len
) {
    return bloodsnap_http_request(@"GET", url, url_len, auth_header, auth_len, NULL, 0u, timeout_ms, out_status, out_token, out_len);
}

/* ---- Apple CommonCrypto SHA-256 & HMAC-SHA256 ---- */

int32_t bloodsnap_mac_sha256(
    const uint8_t *data,
    uint64_t len,
    uint8_t *out_32,
    uint64_t out_cap
) {
    if (out_32 == NULL || out_cap < CC_SHA256_DIGEST_LENGTH) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    if (len > 0u && data == NULL) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    CC_SHA256_CTX ctx;
    CC_SHA256_Init(&ctx);
    uint64_t remaining = len;
    const uint8_t *cursor = data;
    while (remaining > 0u) {
        CC_LONG chunk = (remaining > (uint64_t)UINT32_MAX) ? UINT32_MAX : (CC_LONG)remaining;
        CC_SHA256_Update(&ctx, cursor, chunk);
        cursor += chunk;
        remaining -= chunk;
    }
    CC_SHA256_Final(out_32, &ctx);
    return BLOODSNAP_MAC_OK;
}

int32_t bloodsnap_mac_hmac_sha256(
    const uint8_t *key,
    uint64_t key_len,
    const uint8_t *data,
    uint64_t data_len,
    uint8_t *out_32,
    uint64_t out_cap
) {
    if (out_32 == NULL || out_cap < CC_SHA256_DIGEST_LENGTH) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    if ((key_len > 0u && key == NULL) || (data_len > 0u && data == NULL)) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    static const uint8_t kEmpty = 0u;
    const void *kptr = (key_len > 0u) ? (const void *)key : (const void *)&kEmpty;
    const void *dptr = (data_len > 0u) ? (const void *)data : (const void *)&kEmpty;

    CCHmacContext ctx;
    CCHmacInit(&ctx, kCCHmacAlgSHA256, kptr, (size_t)key_len);
    if (data_len > 0u) {
        CCHmacUpdate(&ctx, dptr, (size_t)data_len);
    }
    CCHmacFinal(&ctx, out_32);
    return BLOODSNAP_MAC_OK;
}

/* ---- Security.framework Keychain (Zero Plaintext Cache) ---- */

static int32_t bloodsnap_map_sec_status(OSStatus st) {
    switch (st) {
        case errSecSuccess:               return BLOODSNAP_MAC_OK;
        case errSecItemNotFound:          return BLOODSNAP_MAC_ERR_NOT_FOUND;
        case errSecAuthFailed:
        case errSecInteractionNotAllowed:
        case errSecUserCanceled:
        case errSecNoAccessForItem:
        case errSecMissingEntitlement:    return BLOODSNAP_MAC_ERR_NO_PERMISSION;
        case errSecParam:                 return BLOODSNAP_MAC_ERR_INVALID_ARG;
        default:                          return BLOODSNAP_MAC_ERR_FAILED;
    }
}

int32_t bloodsnap_mac_keychain_set(
    const uint8_t *service_ptr,
    uint64_t service_len,
    const uint8_t *account_ptr,
    uint64_t account_len,
    const uint8_t *secret_ptr,
    uint64_t secret_len
) {
    @autoreleasepool {
        NSString *svc = bloodsnap_vnet_copy_utf8(service_ptr, service_len, 1024u, false);
        NSString *acct = bloodsnap_vnet_copy_utf8(account_ptr, account_len, 1024u, false);
        if (svc == nil || acct == nil || secret_ptr == NULL || secret_len == 0u || secret_len > BLOODSNAP_MAC_MAX_SECRET_BYTES) {
            return BLOODSNAP_MAC_ERR_INVALID_ARG;
        }
        NSData *secretData = [NSData dataWithBytesNoCopy:(void *)(uintptr_t)secret_ptr
                                                  length:(NSUInteger)secret_len
                                            freeWhenDone:NO];
        if (secretData == nil) {
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        NSDictionary *query = @{
            (__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
            (__bridge id)kSecAttrService: svc,
            (__bridge id)kSecAttrAccount: acct,
        };
        NSDictionary *update = @{
            (__bridge id)kSecValueData: secretData,
            (__bridge id)kSecAttrAccessible: (__bridge id)kSecAttrAccessibleAfterFirstUnlock,
        };
        OSStatus st = SecItemUpdate((__bridge CFDictionaryRef)query, (__bridge CFDictionaryRef)update);
        if (st == errSecItemNotFound) {
            NSDictionary *add = @{
                (__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
                (__bridge id)kSecAttrService: svc,
                (__bridge id)kSecAttrAccount: acct,
                (__bridge id)kSecValueData: secretData,
                (__bridge id)kSecAttrAccessible: (__bridge id)kSecAttrAccessibleAfterFirstUnlock,
            };
            st = SecItemAdd((__bridge CFDictionaryRef)add, NULL);
            if (st == errSecDuplicateItem) {
                st = SecItemUpdate((__bridge CFDictionaryRef)query, (__bridge CFDictionaryRef)update);
            }
        }
        return bloodsnap_map_sec_status(st);
    }
}

int32_t bloodsnap_mac_keychain_get(
    const uint8_t *service_ptr,
    uint64_t service_len,
    const uint8_t *account_ptr,
    uint64_t account_len,
    uint8_t *out,
    uint64_t out_cap,
    uint64_t *out_len
) {
    if (out_len == NULL) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    *out_len = 0u;
    @autoreleasepool {
        NSString *svc = bloodsnap_vnet_copy_utf8(service_ptr, service_len, 1024u, false);
        NSString *acct = bloodsnap_vnet_copy_utf8(account_ptr, account_len, 1024u, false);
        if (svc == nil || acct == nil) {
            return BLOODSNAP_MAC_ERR_INVALID_ARG;
        }
        NSDictionary *query = @{
            (__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
            (__bridge id)kSecAttrService: svc,
            (__bridge id)kSecAttrAccount: acct,
            (__bridge id)kSecReturnData: @YES,
            (__bridge id)kSecMatchLimit: (__bridge id)kSecMatchLimitOne,
        };
        CFTypeRef result = NULL;
        OSStatus st = SecItemCopyMatching((__bridge CFDictionaryRef)query, &result);
        if (st != errSecSuccess) {
            if (result != NULL) CFRelease(result);
            return bloodsnap_map_sec_status(st);
        }
        if (result == NULL) {
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        id obj = (__bridge_transfer id)result;
        if (![obj isKindOfClass:[NSData class]]) {
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        NSData *data = (NSData *)obj;
        uint64_t len = (uint64_t)data.length;
        if (len == 0u || len > BLOODSNAP_MAC_MAX_SECRET_BYTES || data.bytes == NULL) {
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        *out_len = len;
        if (out == NULL || out_cap < len) {
            return BLOODSNAP_MAC_ERR_INVALID_ARG;
        }
        memcpy(out, data.bytes, (size_t)len);
        return BLOODSNAP_MAC_OK;
    }
}

int32_t bloodsnap_mac_keychain_delete(
    const uint8_t *service_ptr,
    uint64_t service_len,
    const uint8_t *account_ptr,
    uint64_t account_len
) {
    @autoreleasepool {
        NSString *svc = bloodsnap_vnet_copy_utf8(service_ptr, service_len, 1024u, false);
        NSString *acct = bloodsnap_vnet_copy_utf8(account_ptr, account_len, 1024u, false);
        if (svc == nil || acct == nil) {
            return BLOODSNAP_MAC_ERR_INVALID_ARG;
        }
        NSDictionary *query = @{
            (__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
            (__bridge id)kSecAttrService: svc,
            (__bridge id)kSecAttrAccount: acct,
        };
        OSStatus st = SecItemDelete((__bridge CFDictionaryRef)query);
        return bloodsnap_map_sec_status(st);
    }
}

/* ---- System Dictionary (DCSCopyTextDefinition) & AX Selected Text ---- */

int32_t bloodsnap_mac_dict_lookup(
    const uint8_t *word_ptr,
    uint64_t word_len,
    uint64_t *out_token,
    uint64_t *out_len
) {
    if (out_token == NULL || out_len == NULL || out_token == out_len) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    *out_token = 0u;
    *out_len = 0u;
    @autoreleasepool {
        NSString *word = bloodsnap_vnet_copy_utf8(word_ptr, word_len, 4096u, false);
        if (word == nil || word.length == 0) {
            return BLOODSNAP_MAC_ERR_INVALID_ARG;
        }
        CFStringRef def = DCSCopyTextDefinition(
            NULL,
            (__bridge CFStringRef)word,
            CFRangeMake(0, (CFIndex)word.length)
        );
        if (def == NULL) {
            return BLOODSNAP_MAC_ERR_NOT_FOUND;
        }
        NSString *nsDef = (__bridge_transfer NSString *)def;
        NSData *utf8 = [nsDef dataUsingEncoding:NSUTF8StringEncoding];
        if (utf8 == nil || utf8.length == 0) {
            return BLOODSNAP_MAC_ERR_NOT_FOUND;
        }
        return bloodsnap_mac_buf_store_bytes(utf8.bytes, (uint64_t)utf8.length, out_token, out_len);
    }
}

int32_t bloodsnap_mac_ax_selected_text(uint64_t *out_token, uint64_t *out_len) {
    if (out_token == NULL || out_len == NULL || out_token == out_len) {
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    }
    *out_token = 0u;
    *out_len = 0u;
    if (!AXIsProcessTrusted()) {
        return BLOODSNAP_MAC_ERR_NO_PERMISSION;
    }
    @autoreleasepool {
        AXUIElementRef sysWide = AXUIElementCreateSystemWide();
        if (sysWide == NULL) {
            return BLOODSNAP_MAC_ERR_FAILED;
        }
        CFTypeRef focused = NULL;
        AXError err = AXUIElementCopyAttributeValue(sysWide, kAXFocusedUIElementAttribute, &focused);
        CFRelease(sysWide);
        if (err != kAXErrorSuccess || focused == NULL) {
            return BLOODSNAP_MAC_ERR_NOT_FOUND;
        }
        if (CFGetTypeID(focused) != AXUIElementGetTypeID()) {
            CFRelease(focused);
            return BLOODSNAP_MAC_ERR_NOT_FOUND;
        }
        CFTypeRef selected = NULL;
        AXError selErr = AXUIElementCopyAttributeValue((AXUIElementRef)focused, kAXSelectedTextAttribute, &selected);
        CFRelease(focused);
        if (selErr != kAXErrorSuccess || selected == NULL) {
            return BLOODSNAP_MAC_ERR_NOT_FOUND;
        }
        int32_t rc = BLOODSNAP_MAC_ERR_NOT_FOUND;
        if (CFGetTypeID(selected) == CFStringGetTypeID()) {
            NSString *str = (__bridge NSString *)selected;
            if (str.length > 0) {
                NSData *utf8 = [str dataUsingEncoding:NSUTF8StringEncoding];
                if (utf8 != nil && utf8.length > 0) {
                    rc = bloodsnap_mac_buf_store_bytes(utf8.bytes, (uint64_t)utf8.length, out_token, out_len);
                }
            }
        }
        CFRelease(selected);
        return rc;
    }
}
