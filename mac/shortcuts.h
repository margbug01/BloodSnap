#pragma once
#import <Carbon/Carbon.h>
#import "ui_language.h"
// Order follows Blood's hotkey IDs, starting at 1. Store a Carbon key and modifiers together.
static NSString *bloodsnap_key_name(unsigned code) {
    if (code>=50 || code==kVK_Return || code==kVK_Space || code==kVK_Tab) return nil;
    if (NSThread.isMainThread) {
        TISInputSourceRef src=TISCopyCurrentKeyboardLayoutInputSource();
        CFDataRef data=src ? TISGetInputSourceProperty(src,kTISPropertyUnicodeKeyLayoutData) : NULL;
        UInt32 state=0; UniChar chars[8]; UniCharCount count=0;
        OSStatus status=data ? UCKeyTranslate((const UCKeyboardLayout *)CFDataGetBytePtr(data),code,kUCKeyActionDisplay,0,LMGetKbdType(),kUCKeyTranslateNoDeadKeysMask,&state,8,&count,chars) : paramErr;
        if (src) CFRelease(src);
        if (!status && count==1 && chars[0]>32 && chars[0]!=127) return [NSString stringWithCharacters:chars length:1].uppercaseString;
    }
    static const char letters[]="ASDFHGZXCV BQWERTY123465=97-80]OU[IP";
    if (code == kVK_ANSI_L) return @"L";
    if (code == kVK_ANSI_J) return @"J";
    if (code == kVK_ANSI_K) return @"K";
    if (code == kVK_ANSI_N) return @"N";
    if (code == kVK_ANSI_M) return @"M";
    if (code >= 36 || letters[code]==' ') return nil;
    return [NSString stringWithFormat:@"%c",letters[code]];
}
static NSArray<NSNumber *> *bloodsnap_default_keys(void) {
    return @[@(optionKey|kVK_ANSI_A),@(optionKey|shiftKey|kVK_ANSI_A),@(optionKey|kVK_ANSI_F),@(optionKey|kVK_ANSI_P),@(optionKey|kVK_ANSI_E),@(optionKey|kVK_ANSI_R),@(optionKey|kVK_ANSI_X),@(optionKey|kVK_ANSI_Q),@(optionKey|kVK_ANSI_W),@(optionKey|kVK_ANSI_D),@(optionKey|shiftKey|kVK_ANSI_X)];
}
static NSArray<NSNumber *> *bloodsnap_saved_keys(void) {
    NSArray *saved=[NSUserDefaults.standardUserDefaults arrayForKey:@"BloodSnap.hotkeys"];
    if (saved.count!=bloodsnap_default_keys().count) return bloodsnap_default_keys();
    for (NSNumber *n in saved) if (![n isKindOfClass:NSNumber.class] || !bloodsnap_key_name(n.unsignedIntValue&255) || !(n.unsignedIntValue&(controlKey|optionKey|cmdKey))) return bloodsnap_default_keys();
    return saved;
}
static inline NSUInteger bloodsnap_modifiers(unsigned key) {
    return ((key&controlKey)?NSEventModifierFlagControl:0) | ((key&optionKey)?NSEventModifierFlagOption:0) | ((key&shiftKey)?NSEventModifierFlagShift:0) | ((key&cmdKey)?NSEventModifierFlagCommand:0);
}
static inline NSString *bloodsnap_shortcut_title(unsigned key) {
    return [NSString stringWithFormat:@"%@%@%@%@  %@",key&controlKey?@"⌃":@"",key&optionKey?@"⌥":@"",key&shiftKey?@"⇧":@"",key&cmdKey?@"⌘":@"",bloodsnap_key_name(key&255)];
}
void bloodsnap_sync_menu_keys(void);
