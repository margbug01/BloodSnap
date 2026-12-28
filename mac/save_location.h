#pragma once
#import <AppKit/AppKit.h>
#import "legacy_storage.h"

static inline NSURL *bloodsnap_save_directory(void) {
    NSUserDefaults *defaults=NSUserDefaults.standardUserDefaults;
    // The scrolling capture runs in a process of its own, without the app's setup.
    bloodsnap_register_legacy_defaults(defaults);
    NSString *path=[defaults stringForKey:@"BloodSnapSaveDirectory"];
    if (path.isAbsolutePath) return [NSURL fileURLWithPath:path isDirectory:YES];
    return [NSFileManager.defaultManager URLsForDirectory:NSDownloadsDirectory inDomains:NSUserDomainMask].firstObject;
}

// A free name in the default folder. Returns nil when the user holds Shift to
// choose a place, or the folder cannot be written.
static inline NSURL *bloodsnap_quick_save_url(NSString *extension) {
    NSURL *folder=bloodsnap_save_directory();
    BOOL directory=NO;
    NSFileManager *files=NSFileManager.defaultManager;
    if (!extension.length || (NSEvent.modifierFlags & NSEventModifierFlagShift) ||
        ![files fileExistsAtPath:folder.path isDirectory:&directory] || !directory ||
        ![files isWritableFileAtPath:folder.path]) return nil;
    NSDateFormatter *format=[NSDateFormatter new];
    format.locale=[NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"];
    format.dateFormat=@"yyyyMMdd-HHmmss-SSS";
    NSString *name=[@"BloodSnap-" stringByAppendingString:[format stringFromDate:NSDate.date]];
    NSURL *url=[folder URLByAppendingPathComponent:[name stringByAppendingPathExtension:extension]];
    for (int n=1; [files fileExistsAtPath:url.path]; n++)
        url=[folder URLByAppendingPathComponent:[NSString stringWithFormat:@"%@-%d.%@",name,n,extension]];
    return url;
}
