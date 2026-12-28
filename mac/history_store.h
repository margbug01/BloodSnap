#import "legacy_storage.h"
// An index exists only after consent. No shelf text, OCR text or external URLs are stored.
static NSURL *history_root(void) {
#ifdef BLOODSNAP_HISTORY_TEST_ROOT
    return BLOODSNAP_HISTORY_TEST_ROOT;
#else
    NSURL *base = [NSFileManager.defaultManager URLsForDirectory:NSApplicationSupportDirectory inDomains:NSUserDomainMask].firstObject;
    return bloodsnap_support_directory(base, @"CaptureHistory");
#endif
}
static BOOL history_enabled, history_error;
static const NSUInteger history_max_bytes = 256*1024*1024;
static NSString *const history_index = @"captures.plist";

static BOOL history_private_directory(NSURL *dir) {
    NSDictionary *attrs = [NSFileManager.defaultManager attributesOfItemAtPath:dir.path error:nil];
    return [attrs.fileType isEqual:NSFileTypeDirectory] && attrs.fileOwnerAccountID.unsignedIntValue == geteuid() && attrs.filePosixPermissions == 0700;
}

static BOOL history_prune(NSURL *dir, NSSet *keep) {
    NSFileManager *fm = NSFileManager.defaultManager;
    NSArray<NSURL *> *files = [fm contentsOfDirectoryAtURL:dir includingPropertiesForKeys:nil options:0 error:nil];
    BOOL ok = files != nil;
    for (NSURL *url in files) {
        NSString *name = url.lastPathComponent;
        if ([keep containsObject:name] || (![name isEqual:history_index] && ![[NSUUID alloc] initWithUUIDString:name])) continue;
        NSDictionary *attrs = [fm attributesOfItemAtPath:url.path error:nil];
        if (![attrs.fileType isEqual:NSFileTypeRegular] || ![fm removeItemAtURL:url error:nil]) ok = NO;
    }
    return ok;
}

static BOOL history_write(void) {
    NSURL *dir = history_root();
    NSFileManager *fm = NSFileManager.defaultManager;
    if (![fm createDirectoryAtURL:dir withIntermediateDirectories:YES attributes:@{NSFilePosixPermissions:@0700} error:nil] || !history_private_directory(dir)) return NO;
    if (![dir setResourceValue:@YES forKey:NSURLIsExcludedFromBackupKey error:nil]) return NO;
    NSMutableArray *records = [NSMutableArray array];
    NSMutableSet *keep = [NSMutableSet setWithObject:history_index];
    for (BloodSnapCapture *item in capture_history) {
        [keep addObject:item.identifier];
        [records addObject:@{@"id":item.identifier,@"date":item.date,@"star":@(item.favorite)}];
    }
    if (!history_prune(dir,keep)) return NO;
    for (BloodSnapCapture *item in capture_history) {
        NSURL *url = [dir URLByAppendingPathComponent:item.identifier];
        NSDictionary *attrs = [fm attributesOfItemAtPath:url.path error:nil];
        if (attrs && (![attrs.fileType isEqual:NSFileTypeRegular] || attrs.fileOwnerAccountID.unsignedIntValue != geteuid())) return NO;
        if (!attrs || attrs.fileSize != item.data.length) {
            if (![item.data writeToURL:url options:NSDataWritingAtomic error:nil]) return NO;
        } else if (attrs.filePosixPermissions == 0600) continue;
        if (![fm setAttributes:@{NSFilePosixPermissions:@0600} ofItemAtPath:url.path error:nil]) return NO;
    }
    NSURL *index = [dir URLByAppendingPathComponent:history_index];
    return [records writeToURL:index error:nil] && [fm setAttributes:@{NSFilePosixPermissions:@0600} ofItemAtPath:index.path error:nil];
}

static BOOL history_set_enabled(BOOL enabled) {
    NSURL *dir = history_root();
    BOOL ok = enabled ? history_write() : ![NSFileManager.defaultManager fileExistsAtPath:dir.path] || (history_private_directory(dir) && history_prune(dir,nil));
    if (ok) history_enabled = enabled;
    else if (enabled && !history_enabled && history_private_directory(dir)) history_prune(dir,nil);
    history_error = !ok;
    return ok;
}

static void history_load(void) {
    NSURL *dir = history_root();
    if (![NSFileManager.defaultManager fileExistsAtPath:dir.path]) return;
    if (!history_private_directory(dir)) { history_error = YES; return; }
    NSURL *index = [dir URLByAppendingPathComponent:history_index];
    NSDictionary *attr = [NSFileManager.defaultManager attributesOfItemAtPath:index.path error:nil];
    if (!attr) {
        // Interrupted initial save. Without a consent index, never resume saving.
        history_error = !history_prune(dir,nil);
        return;
    }
    NSArray *records = [attr.fileType isEqual:NSFileTypeRegular] && attr.fileSize < 65536 ? [NSArray arrayWithContentsOfURL:index error:nil] : nil;
    if (!records || records.count > 40) { history_error = YES; return; }
    history_enabled = YES;
    NSUInteger remaining = history_max_bytes;
    NSMutableSet *seen = [NSMutableSet set];
    for (NSDictionary *record in records) @autoreleasepool {
        if (capture_history.count >= capture_limit) break;
        if (![record isKindOfClass:NSDictionary.class] || ![record[@"id"] isKindOfClass:NSString.class] || ![record[@"date"] isKindOfClass:NSDate.class] || ![record[@"star"] isKindOfClass:NSNumber.class]) continue;
        NSString *name = record[@"id"];
        if (![[[NSUUID alloc] initWithUUIDString:name].UUIDString isEqual:name] || [seen containsObject:name]) continue;
        [seen addObject:name];
        NSURL *url = [dir URLByAppendingPathComponent:name];
        NSDictionary *attrs = [NSFileManager.defaultManager attributesOfItemAtPath:url.path error:nil];
        if (![attrs.fileType isEqual:NSFileTypeRegular] || attrs.fileSize > MIN(remaining,128*1024*1024)) continue;
        NSData *data = [NSData dataWithContentsOfURL:url options:NSDataReadingMappedAlways error:nil];
        BloodSnapCapture *item = [BloodSnapCapture capture:data mappedPreview:nil owned:YES];
        if (!item || item.data.length > remaining) continue;
        item.identifier = name;
        item.favorite = [record[@"star"] boolValue];
        [item stamp:record[@"date"]];
        [capture_history addObject:item];
        remaining -= item.data.length;
    }
}
