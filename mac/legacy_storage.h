#pragma once
#import <Foundation/Foundation.h>

// Registered defaults have lower priority than values saved by BloodSnap.
// Keep the original preferences intact for users rolling back to MySs.
static inline void bloodsnap_register_legacy_defaults(NSUserDefaults *defaults) {
    NSMutableDictionary *fallback = [NSMutableDictionary dictionary];
    for (NSString *key in @[@"language", @"hotkeys", @"target", @"engine", @"endpoint",
                            @"model", @"releaseFeed", @"surface", @"ocrPosition", @"bubble",
                            @"actions", @"mic", @"systemAudio"]) {
        id value = [defaults objectForKey:[@"MySs." stringByAppendingString:key]];
        if (value) fallback[[@"BloodSnap." stringByAppendingString:key]] = value;
    }
    fallback[@"BloodSnapSaveDirectory"] = [defaults objectForKey:@"MyssSaveDirectory"];
    fallback[@"BloodSnapColorFormat"] = [defaults objectForKey:@"MyssColorFormat"];
    [defaults registerDefaults:fallback];
}

// Keep existing files in place. Choose per directory so opening the recorder
// cannot hide an older screenshot history, or vice versa.
static inline NSURL *bloodsnap_support_directory(NSURL *base, NSString *name) {
    NSURL *current = [[base URLByAppendingPathComponent:@"BloodSnap" isDirectory:YES]
                      URLByAppendingPathComponent:name isDirectory:YES];
    NSURL *legacy = [[base URLByAppendingPathComponent:@"MySs" isDirectory:YES]
                     URLByAppendingPathComponent:name isDirectory:YES];
    NSFileManager *fm = NSFileManager.defaultManager;
    if (![fm fileExistsAtPath:current.path] && [fm fileExistsAtPath:legacy.path]) return legacy;
    return current;
}
