/* macOS Vision OCR & Barcode Detection, Audited Ephemeral NSURLSession HTTPS,
 * Apple CommonCrypto SHA-256 / HMAC-SHA256, Security.framework Keychain,
 * System Dictionary (DCSCopyTextDefinition), and AXUIElement Selected Text
 * for MySs (ARC only).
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
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if !__has_feature(objc_arc)
#error "mac_vision_net.m must be compiled with -fobjc-arc"
#endif

/* ---- Local Helpers ---- */

static NSString *myss_vnet_copy_utf8(const uint8_t *ptr, uint64_t len, uint64_t max_len, bool allow_empty) {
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

static NSString *myss_sanitize_tsv_field(NSString *s) {
    if (s == nil) return @"";
    NSString *t = [s stringByReplacingOccurrencesOfString:@"\t" withString:@" "];
    t = [t stringByReplacingOccurrencesOfString:@"\r" withString:@" "];
    t = [t stringByReplacingOccurrencesOfString:@"\n" withString:@" "];
    return t;
}

static CGImageRef myss_vnet_cgimage_from_rgba(const uint8_t *rgba, uint32_t w, uint32_t h) {
    if (rgba == NULL || w == 0u || h == 0u) return NULL;
    size_t bpr = (size_t)w * 4u;
    size_t total = bpr * (size_t)h;
    CFDataRef data = CFDataCreate(kCFAllocatorDefault, rgba, (CFIndex)total);
    if (data == NULL) return NULL;
    CGDataProviderRef prov = CGDataProviderCreateWithCFData(data);
    CFRelease(data);
    if (prov == NULL) return NULL;
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    if (cs == NULL) cs = CGColorSpaceCreateDeviceRGB();
    CGBitmapInfo bi = (CGBitmapInfo)kCGImageAlphaLast | kCGBitmapByteOrder32Big;
    CGImageRef img = CGImageCreate(w, h, 8, 32, bpr, cs, bi, prov, NULL, false, kCGRenderingIntentDefault);
    CGDataProviderRelease(prov);
    CGColorSpaceRelease(cs);
    return img;
}

/* ---- Vision OCR (Revision 3) + Barcode Detection ---- */

int32_t myss_mac_vision_ocr_rgba(
    const uint8_t *rgba,
    uint64_t len,
    uint32_t w,
    uint32_t h,
    int32_t accurate,
    uint64_t *out_token,
    uint64_t *out_len
) {
    if (rgba == NULL || w == 0u || h == 0u || out_token == NULL || out_len == NULL || out_token == out_len) {
        return MYSS_MAC_ERR_INVALID_ARG;
    }
    *out_token = 0u;
    *out_len = 0u;

    uint64_t expected = (uint64_t)w * (uint64_t)h * 4u;
    if (expected > MYSS_MAC_MAX_BUF_BYTES || len < expected) {
        return MYSS_MAC_ERR_INVALID_ARG;
    }

    @autoreleasepool {
        CGImageRef cgImg = myss_vnet_cgimage_from_rgba(rgba, w, h);
        if (cgImg == NULL) {
            return MYSS_MAC_ERR_FAILED;
        }

        VNRecognizeTextRequest *textReq = [[VNRecognizeTextRequest alloc] init];
        if (@available(macOS 13.0, *)) {
            textReq.revision = VNRecognizeTextRequestRevision3;
            textReq.automaticallyDetectsLanguage = YES;
        }
        textReq.recognitionLevel = (accurate != 0)
            ? VNRequestTextRecognitionLevelAccurate
            : VNRequestTextRecognitionLevelFast;
        textReq.recognitionLanguages = @[@"zh-Hans", @"zh-Hant", @"en-US"];
        textReq.usesLanguageCorrection = YES;

        VNDetectBarcodesRequest *barcodeReq = [[VNDetectBarcodesRequest alloc] init];
        barcodeReq.symbologies = @[
            VNBarcodeSymbologyQR,
            VNBarcodeSymbologyEAN13,
            VNBarcodeSymbologyEAN8,
            VNBarcodeSymbologyCode128,
            VNBarcodeSymbologyCode39,
            VNBarcodeSymbologyUPCE,
            VNBarcodeSymbologyAztec,
            VNBarcodeSymbologyPDF417,
            VNBarcodeSymbologyDataMatrix,
        ];

        VNImageRequestHandler *handler = [[VNImageRequestHandler alloc] initWithCGImage:cgImg options:@{}];
        NSError *err = nil;
        BOOL ok = [handler performRequests:@[textReq, barcodeReq] error:&err];
        CGImageRelease(cgImg);

        if (!ok) {
            /* If Vision barcode or text request returns an error on tiny/blank image, treat empty cleanly if no results. */
            if (textReq.results.count == 0 && barcodeReq.results.count == 0) {
                return MYSS_MAC_ERR_FAILED;
            }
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

        for (VNRecognizedTextObservation *obs in sortedText) {
            VNRecognizedText *top = [obs topCandidates:1].firstObject;
            if (top == nil || top.string.length == 0) continue;
            CGRect bb = obs.boundingBox;
            NSString *clean = myss_sanitize_tsv_field(top.string);
            [out appendFormat:@"LINE\t%.6f\t%.6f\t%.6f\t%.6f\t%@\n",
                (double)bb.origin.x, (double)bb.origin.y,
                (double)bb.size.width, (double)bb.size.height,
                clean];
        }

        NSArray<VNBarcodeObservation *> *barResults = barcodeReq.results ?: @[];
        for (VNBarcodeObservation *bobs in barResults) {
            NSString *payload = bobs.payloadStringValue;
            if (payload == nil || payload.length == 0) continue;
            NSString *sym = myss_sanitize_tsv_field(bobs.symbology ?: @"unknown");
            NSString *cleanPayload = myss_sanitize_tsv_field(payload);
            [out appendFormat:@"BARCODE\t%@\t%@\n", sym, cleanPayload];
        }

        if (out.length == 0) {
            return MYSS_MAC_OK;
        }
        NSData *utf8 = [out dataUsingEncoding:NSUTF8StringEncoding];
        if (utf8 == nil) {
            return MYSS_MAC_ERR_FAILED;
        }
        return myss_mac_buf_store_bytes(utf8.bytes, (uint64_t)utf8.length, out_token, out_len);
    }
}

/* ---- Audited Ephemeral NSURLSession HTTPS Client ---- */

static NSURL *myss_validate_http_url(const uint8_t *url_ptr, uint64_t url_len) {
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

static bool myss_header_value_safe(const uint8_t *ptr, uint64_t len) {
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

static int32_t myss_http_request(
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
        return MYSS_MAC_ERR_INVALID_ARG;
    }
    *out_status = 0;
    *out_token = 0u;
    *out_len = 0u;

    if (body_len > MYSS_MAC_MAX_BUF_BYTES || (body_len > 0u && body_ptr == NULL)) {
        return MYSS_MAC_ERR_INVALID_ARG;
    }
    if (!myss_header_value_safe(auth_ptr, auth_len)) {
        return MYSS_MAC_ERR_INVALID_ARG;
    }

    @autoreleasepool {
        NSURL *url = myss_validate_http_url(url_ptr, url_len);
        if (url == nil) {
            return MYSS_MAC_ERR_INVALID_URL;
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
        [req setValue:@"MySs/0.1.0" forHTTPHeaderField:@"User-Agent"];
        if ([method isEqualToString:@"POST"]) {
            [req setValue:@"application/json; charset=utf-8" forHTTPHeaderField:@"Content-Type"];
            if (body_len > 0u) {
                req.HTTPBody = [NSData dataWithBytes:body_ptr length:(NSUInteger)body_len];
            }
        }
        if (auth_len > 0u) {
            NSString *auth = [[NSString alloc] initWithBytes:auth_ptr length:(NSUInteger)auth_len encoding:NSUTF8StringEncoding];
            if (auth == nil) {
                return MYSS_MAC_ERR_INVALID_ARG;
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
            return MYSS_MAC_ERR_TIMEOUT;
        }
        [session finishTasksAndInvalidate];

        if (reqErr != nil) {
            if (reqErr.code == NSURLErrorTimedOut) {
                return MYSS_MAC_ERR_TIMEOUT;
            }
            return MYSS_MAC_ERR_FAILED;
        }

        *out_status = (int32_t)statusCode;
        if (respData != nil && respData.length > 0) {
            int32_t rc = myss_mac_buf_store_bytes(respData.bytes, (uint64_t)respData.length, out_token, out_len);
            if (rc != MYSS_MAC_OK) {
                return rc;
            }
        }
        return MYSS_MAC_OK;
    }
}

int32_t myss_mac_http_post_json(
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
    return myss_http_request(@"POST", url, url_len, auth_header, auth_len, body, body_len, timeout_ms, out_status, out_token, out_len);
}

int32_t myss_mac_http_get(
    const uint8_t *url,
    uint64_t url_len,
    const uint8_t *auth_header,
    uint64_t auth_len,
    uint32_t timeout_ms,
    int32_t *out_status,
    uint64_t *out_token,
    uint64_t *out_len
) {
    return myss_http_request(@"GET", url, url_len, auth_header, auth_len, NULL, 0u, timeout_ms, out_status, out_token, out_len);
}

/* ---- Apple CommonCrypto SHA-256 & HMAC-SHA256 ---- */

int32_t myss_mac_sha256(
    const uint8_t *data,
    uint64_t len,
    uint8_t *out_32,
    uint64_t out_cap
) {
    if (out_32 == NULL || out_cap < CC_SHA256_DIGEST_LENGTH) {
        return MYSS_MAC_ERR_INVALID_ARG;
    }
    if (len > 0u && data == NULL) {
        return MYSS_MAC_ERR_INVALID_ARG;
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
    return MYSS_MAC_OK;
}

int32_t myss_mac_hmac_sha256(
    const uint8_t *key,
    uint64_t key_len,
    const uint8_t *data,
    uint64_t data_len,
    uint8_t *out_32,
    uint64_t out_cap
) {
    if (out_32 == NULL || out_cap < CC_SHA256_DIGEST_LENGTH) {
        return MYSS_MAC_ERR_INVALID_ARG;
    }
    if ((key_len > 0u && key == NULL) || (data_len > 0u && data == NULL)) {
        return MYSS_MAC_ERR_INVALID_ARG;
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
    return MYSS_MAC_OK;
}

/* ---- Security.framework Keychain (Zero Plaintext Cache) ---- */

static int32_t myss_map_sec_status(OSStatus st) {
    switch (st) {
        case errSecSuccess:               return MYSS_MAC_OK;
        case errSecItemNotFound:          return MYSS_MAC_ERR_NOT_FOUND;
        case errSecAuthFailed:
        case errSecInteractionNotAllowed:
        case errSecUserCanceled:
        case errSecNoAccessForItem:
        case errSecMissingEntitlement:    return MYSS_MAC_ERR_NO_PERMISSION;
        case errSecParam:                 return MYSS_MAC_ERR_INVALID_ARG;
        default:                          return MYSS_MAC_ERR_FAILED;
    }
}

int32_t myss_mac_keychain_set(
    const uint8_t *service_ptr,
    uint64_t service_len,
    const uint8_t *account_ptr,
    uint64_t account_len,
    const uint8_t *secret_ptr,
    uint64_t secret_len
) {
    @autoreleasepool {
        NSString *svc = myss_vnet_copy_utf8(service_ptr, service_len, 1024u, false);
        NSString *acct = myss_vnet_copy_utf8(account_ptr, account_len, 1024u, false);
        if (svc == nil || acct == nil || secret_ptr == NULL || secret_len == 0u || secret_len > MYSS_MAC_MAX_SECRET_BYTES) {
            return MYSS_MAC_ERR_INVALID_ARG;
        }
        NSData *secretData = [NSData dataWithBytesNoCopy:(void *)(uintptr_t)secret_ptr
                                                  length:(NSUInteger)secret_len
                                            freeWhenDone:NO];
        if (secretData == nil) {
            return MYSS_MAC_ERR_FAILED;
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
        return myss_map_sec_status(st);
    }
}

int32_t myss_mac_keychain_get(
    const uint8_t *service_ptr,
    uint64_t service_len,
    const uint8_t *account_ptr,
    uint64_t account_len,
    uint8_t *out,
    uint64_t out_cap,
    uint64_t *out_len
) {
    if (out_len == NULL) {
        return MYSS_MAC_ERR_INVALID_ARG;
    }
    *out_len = 0u;
    @autoreleasepool {
        NSString *svc = myss_vnet_copy_utf8(service_ptr, service_len, 1024u, false);
        NSString *acct = myss_vnet_copy_utf8(account_ptr, account_len, 1024u, false);
        if (svc == nil || acct == nil) {
            return MYSS_MAC_ERR_INVALID_ARG;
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
            return myss_map_sec_status(st);
        }
        if (result == NULL) {
            return MYSS_MAC_ERR_FAILED;
        }
        id obj = (__bridge_transfer id)result;
        if (![obj isKindOfClass:[NSData class]]) {
            return MYSS_MAC_ERR_FAILED;
        }
        NSData *data = (NSData *)obj;
        uint64_t len = (uint64_t)data.length;
        if (len == 0u || len > MYSS_MAC_MAX_SECRET_BYTES || data.bytes == NULL) {
            return MYSS_MAC_ERR_FAILED;
        }
        *out_len = len;
        if (out == NULL || out_cap < len) {
            return MYSS_MAC_ERR_INVALID_ARG;
        }
        memcpy(out, data.bytes, (size_t)len);
        return MYSS_MAC_OK;
    }
}

int32_t myss_mac_keychain_delete(
    const uint8_t *service_ptr,
    uint64_t service_len,
    const uint8_t *account_ptr,
    uint64_t account_len
) {
    @autoreleasepool {
        NSString *svc = myss_vnet_copy_utf8(service_ptr, service_len, 1024u, false);
        NSString *acct = myss_vnet_copy_utf8(account_ptr, account_len, 1024u, false);
        if (svc == nil || acct == nil) {
            return MYSS_MAC_ERR_INVALID_ARG;
        }
        NSDictionary *query = @{
            (__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
            (__bridge id)kSecAttrService: svc,
            (__bridge id)kSecAttrAccount: acct,
        };
        OSStatus st = SecItemDelete((__bridge CFDictionaryRef)query);
        return myss_map_sec_status(st);
    }
}

/* ---- System Dictionary (DCSCopyTextDefinition) & AX Selected Text ---- */

int32_t myss_mac_dict_lookup(
    const uint8_t *word_ptr,
    uint64_t word_len,
    uint64_t *out_token,
    uint64_t *out_len
) {
    if (out_token == NULL || out_len == NULL || out_token == out_len) {
        return MYSS_MAC_ERR_INVALID_ARG;
    }
    *out_token = 0u;
    *out_len = 0u;
    @autoreleasepool {
        NSString *word = myss_vnet_copy_utf8(word_ptr, word_len, 4096u, false);
        if (word == nil || word.length == 0) {
            return MYSS_MAC_ERR_INVALID_ARG;
        }
        CFStringRef def = DCSCopyTextDefinition(
            NULL,
            (__bridge CFStringRef)word,
            CFRangeMake(0, (CFIndex)word.length)
        );
        if (def == NULL) {
            return MYSS_MAC_ERR_NOT_FOUND;
        }
        NSString *nsDef = (__bridge_transfer NSString *)def;
        NSData *utf8 = [nsDef dataUsingEncoding:NSUTF8StringEncoding];
        if (utf8 == nil || utf8.length == 0) {
            return MYSS_MAC_ERR_NOT_FOUND;
        }
        return myss_mac_buf_store_bytes(utf8.bytes, (uint64_t)utf8.length, out_token, out_len);
    }
}

int32_t myss_mac_ax_selected_text(uint64_t *out_token, uint64_t *out_len) {
    if (out_token == NULL || out_len == NULL || out_token == out_len) {
        return MYSS_MAC_ERR_INVALID_ARG;
    }
    *out_token = 0u;
    *out_len = 0u;
    if (!AXIsProcessTrusted()) {
        return MYSS_MAC_ERR_NO_PERMISSION;
    }
    @autoreleasepool {
        AXUIElementRef sysWide = AXUIElementCreateSystemWide();
        if (sysWide == NULL) {
            return MYSS_MAC_ERR_FAILED;
        }
        CFTypeRef focused = NULL;
        AXError err = AXUIElementCopyAttributeValue(sysWide, kAXFocusedUIElementAttribute, &focused);
        CFRelease(sysWide);
        if (err != kAXErrorSuccess || focused == NULL) {
            return MYSS_MAC_ERR_NOT_FOUND;
        }
        if (CFGetTypeID(focused) != AXUIElementGetTypeID()) {
            CFRelease(focused);
            return MYSS_MAC_ERR_NOT_FOUND;
        }
        CFTypeRef selected = NULL;
        AXError selErr = AXUIElementCopyAttributeValue((AXUIElementRef)focused, kAXSelectedTextAttribute, &selected);
        CFRelease(focused);
        if (selErr != kAXErrorSuccess || selected == NULL) {
            return MYSS_MAC_ERR_NOT_FOUND;
        }
        int32_t rc = MYSS_MAC_ERR_NOT_FOUND;
        if (CFGetTypeID(selected) == CFStringGetTypeID()) {
            NSString *str = (__bridge NSString *)selected;
            if (str.length > 0) {
                NSData *utf8 = [str dataUsingEncoding:NSUTF8StringEncoding];
                if (utf8 != nil && utf8.length > 0) {
                    rc = myss_mac_buf_store_bytes(utf8.bytes, (uint64_t)utf8.length, out_token, out_len);
                }
            }
        }
        CFRelease(selected);
        return rc;
    }
}
