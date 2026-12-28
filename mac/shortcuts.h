#pragma once
#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>
#import "ui_language.h"

// Carbon codes are physical keys. Menu equivalents need AppKit characters,
// while the recorder and launcher need readable labels.
static unsigned bloodsnap_function_number(unsigned code) {
    static const unsigned char codes[]={kVK_F1,kVK_F2,kVK_F3,kVK_F4,kVK_F5,kVK_F6,kVK_F7,kVK_F8,kVK_F9,kVK_F10,
                                        kVK_F11,kVK_F12,kVK_F13,kVK_F14,kVK_F15,kVK_F16,kVK_F17,kVK_F18,kVK_F19,kVK_F20};
    for (unsigned i=0;i<sizeof(codes);i++) if (code==codes[i]) return i+1;
    return 0;
}
static const struct { unsigned code; NSString *name; unichar character; } bloodsnap_special_keys[]={
    {kVK_Space,@"Space",' '}, {kVK_Return,@"↩",'\r'}, {kVK_Tab,@"⇥",'\t'}, {kVK_Escape,@"Esc",'\e'},
    {kVK_Delete,@"⌫",NSDeleteCharacter}, {kVK_ForwardDelete,@"⌦",NSDeleteFunctionKey},
    {kVK_ANSI_KeypadEnter,@"⌤",NSEnterCharacter}, {kVK_Home,@"↖",NSHomeFunctionKey}, {kVK_End,@"↘",NSEndFunctionKey},
    {kVK_PageUp,@"⇞",NSPageUpFunctionKey}, {kVK_PageDown,@"⇟",NSPageDownFunctionKey},
    {kVK_LeftArrow,@"←",NSLeftArrowFunctionKey}, {kVK_RightArrow,@"→",NSRightArrowFunctionKey},
    {kVK_UpArrow,@"↑",NSUpArrowFunctionKey}, {kVK_DownArrow,@"↓",NSDownArrowFunctionKey}
};
static NSString *bloodsnap_key_string(unsigned code, BOOL menu) {
    unsigned fn=bloodsnap_function_number(code);
    if (fn) return menu ? [NSString stringWithFormat:@"%C",(unichar)(NSF1FunctionKey+fn-1)] : [NSString stringWithFormat:@"F%u",fn];
    for (unsigned i=0;i<sizeof(bloodsnap_special_keys)/sizeof(*bloodsnap_special_keys);i++) {
        if (code==bloodsnap_special_keys[i].code)
            return menu ? [NSString stringWithFormat:@"%C",bloodsnap_special_keys[i].character] : bloodsnap_special_keys[i].name;
    }
    if (code>kVK_ANSI_Grave) return nil;
    if (NSThread.isMainThread) {
        TISInputSourceRef src=TISCopyCurrentKeyboardLayoutInputSource();
        CFDataRef data=src ? TISGetInputSourceProperty(src,kTISPropertyUnicodeKeyLayoutData) : NULL;
        UInt32 state=0; UniChar chars[8]; UniCharCount count=0;
        OSStatus status=data ? UCKeyTranslate((const UCKeyboardLayout *)CFDataGetBytePtr(data),code,kUCKeyActionDisplay,0,LMGetKbdType(),kUCKeyTranslateNoDeadKeysMask,&state,8,&count,chars) : paramErr;
        if (src) CFRelease(src);
        if (!status && count==1 && chars[0]>32 && chars[0]!=127) {
            NSString *s=[NSString stringWithCharacters:chars length:1];
            return menu ? s.lowercaseString : s.uppercaseString;
        }
    }
    // Fallback for input sources without Unicode layout data. Indexed by virtual key code.
    static const unichar letters[]=u"ASDFHGZXCV§BQWERYT123465=97-80]OU[IP LJ'K;\\,/NM.  `";
    NSString *s=[NSString stringWithCharacters:&letters[code] length:1];
    return menu ? s.lowercaseString : s;
}
static inline NSString *bloodsnap_key_name(unsigned code) { return bloodsnap_key_string(code,NO); }
static inline NSString *bloodsnap_menu_key(unsigned key) { return key ? bloodsnap_key_string(key&255,YES) : @""; }

// A bare A has code zero. Only function keys may be used alone, so a packed
// value of zero unambiguously disables a slot without changing any later IDs.
static BOOL bloodsnap_valid_binding(unsigned key) {
    if (key&~(255u|optionKey|shiftKey|cmdKey|controlKey)) return NO;
    if (!key || bloodsnap_function_number(key&255)) return YES;
    return (key&(cmdKey|controlKey|optionKey)) && bloodsnap_key_name(key&255);
}
static NSArray<NSNumber *> *bloodsnap_default_keys(void) {
    return @[@(optionKey|kVK_ANSI_A),@(optionKey|shiftKey|kVK_ANSI_A),@(optionKey|kVK_ANSI_F),@(optionKey|kVK_ANSI_P),@(optionKey|kVK_ANSI_E),@(optionKey|kVK_ANSI_R),@(optionKey|kVK_ANSI_X),@(optionKey|kVK_ANSI_Q),@(optionKey|kVK_ANSI_W),@(optionKey|kVK_ANSI_D),@(optionKey|shiftKey|kVK_ANSI_X),
             @0,@0,@0,@0]; // GIF, collage, history, settings
}
static NSArray<NSNumber *> *bloodsnap_normalized_keys(NSArray *keys) {
    NSArray *defaults=bloodsnap_default_keys();
    if (![keys isKindOfClass:NSArray.class] || (keys.count!=11 && keys.count!=defaults.count)) return nil;
    NSMutableArray *result=defaults.mutableCopy;
    for (NSUInteger i=0;i<keys.count;i++) {
        NSNumber *n=keys[i];
        if (![n isKindOfClass:NSNumber.class] || CFGetTypeID((__bridge CFTypeRef)n)==CFBooleanGetTypeID() ||
            n.doubleValue!=n.unsignedIntValue || !bloodsnap_valid_binding(n.unsignedIntValue)) return nil;
        if (n.unsignedIntValue && [keys indexOfObject:n]!=i) return nil;
        result[i]=@(n.unsignedIntValue);
    }
    return result;
}
static NSArray<NSNumber *> *bloodsnap_saved_keys(void) {
    return bloodsnap_normalized_keys([NSUserDefaults.standardUserDefaults arrayForKey:@"BloodSnap.hotkeys"]) ?: bloodsnap_default_keys();
}
static inline NSUInteger bloodsnap_modifiers(unsigned key) {
    return ((key&controlKey)?NSEventModifierFlagControl:0) | ((key&optionKey)?NSEventModifierFlagOption:0) | ((key&shiftKey)?NSEventModifierFlagShift:0) | ((key&cmdKey)?NSEventModifierFlagCommand:0);
}
static inline NSString *bloodsnap_shortcut_title(unsigned key) {
    if (!key) return @"";
    NSString *name=bloodsnap_key_name(key&255);
    if (!(key&~255u)) return name;
    return [NSString stringWithFormat:@"%@%@%@%@  %@",key&controlKey?@"⌃":@"",key&optionKey?@"⌥":@"",key&shiftKey?@"⇧":@"",key&cmdKey?@"⌘":@"",name];
}
void bloodsnap_sync_menu_keys(void);
