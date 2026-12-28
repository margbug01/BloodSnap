// clang -std=c23 -fobjc-arc -Wall -Wextra scripts/check-shortcuts.m -framework AppKit -framework Carbon -framework Security -framework QuartzCore -framework UniformTypeIdentifiers -o /tmp/check-shortcuts && /tmp/check-shortcuts
// Offscreen only. Do not start the status item, register global keys or use app preferences.
#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>
#import <QuartzCore/QuartzCore.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <assert.h>

static NSUserDefaults *isolated;
@interface NSUserDefaults (ShortcutDefaults)
@property(class,readonly) NSUserDefaults *shortcutDefaults;
@end
@implementation NSUserDefaults (ShortcutDefaults)
+ (NSUserDefaults *)shortcutDefaults { return isolated; }
@end
static unsigned active[16], unavailable, reserved;
static OSStatus registerKey(UInt32 code, UInt32 mods, EventHotKeyID key, __unused EventTargetRef target, OptionBits options, EventHotKeyRef *ref) {
    assert(key.id>0 && key.id<16 && (code|mods) && options==kEventHotKeyExclusive);
    if ((code|mods)==unavailable) return eventHotKeyExistsErr;
    active[key.id]=code|mods;
    *ref=(EventHotKeyRef)&active[key.id];
    return noErr;
}
static OSStatus unregisterKey(EventHotKeyRef ref) { *(unsigned *)ref=0; return noErr; }
#define standardUserDefaults shortcutDefaults
#define RegisterEventHotKey registerKey
#define UnregisterEventHotKey unregisterKey
#import "../mac/mac_app.m"

// Substitute the unrelated host services referenced by the settings and menu controllers.
BOOL bloodsnap_has_click_through_pins(void) { return NO; }
void bloodsnap_restore_pin_interaction(void) {}
void bloodsnap_repeat_last_capture(void) {}
void bloodsnap_mac_rec_recover(void) {}
void bloodsnap_mac_overlay_close(void) {}
void bloodsnap_mac_longshot_shutdown(void) {}
void bloodsnap_mac_history_menu(__unused NSMenu *menu) {}
void bloodsnap_watch_selection(BOOL enabled) { assert(!enabled); }
int32_t bloodsnap_mac_login_item_get(void) { return 0; }
int32_t bloodsnap_mac_permission_status(__unused int32_t kind) { return 0; }
int32_t bloodsnap_mac_system_hotkey_conflicts(uint32_t code,uint32_t mods,uint64_t *token,uint64_t *length) {
    assert(code|mods);
    *token=0; *length=(code|mods)==reserved;
    return BLOODSNAP_MAC_OK;
}
int32_t bloodsnap_mac_keychain_set(const uint8_t *,uint64_t,const uint8_t *,uint64_t,const uint8_t *,uint64_t) { return BLOODSNAP_MAC_ERR_FAILED; }
static NSString *win_copy_utf8(const uint8_t *p,uint64_t n) { return [[NSString alloc] initWithBytes:p length:n encoding:NSUTF8StringEncoding]; }
static NSButton *win_make_button(NSString *title,NSString *label,SEL action,id target,NSRect frame) {
    NSButton *b=[NSButton buttonWithTitle:title target:target action:action];
    b.accessibilityLabel=label; b.frame=frame; return b;
}
@interface ShortcutWindow : NSWindow @end
@implementation ShortcutWindow
- (BOOL)isKeyWindow { return YES; }
@end
static NSString *lastWarning;
@interface ShortcutAlert : NSAlert @end
@implementation ShortcutAlert
- (void)beginSheetModalForWindow:(__unused NSWindow *)window completionHandler:(__unused void (^)(NSModalResponse))handler {
    lastWarning=self.messageText;
}
@end
#define NSAlert ShortcutAlert
#define NSWindow ShortcutWindow
static void bloodsnap_surface(NSWindow *window) { (void)window; }
#import "../mac/settings_window.h"
#undef NSWindow
#undef NSAlert
#undef standardUserDefaults

@interface TestCountdown : BloodSnapCountdown @end
@implementation TestCountdown
- (void)start:(NSInteger)seconds { self.seconds=seconds; }
@end
static void checkDispatch(void) {
    g_menu_target=[BloodSnapStatusMenuTarget new];
    g_menu_target.countdown=[TestCountdown new];
    const unsigned added[]={BLOODSNAP_EVENT_MENU_RECORD_GIF,BLOODSNAP_EVENT_MENU_COLLAGE,BLOODSNAP_EVENT_MENU_HISTORY,BLOODSNAP_EVENT_MENU_SETTINGS};
    for (unsigned i=1;i<=15;i++) {
        EventRef event=NULL;
        EventHotKeyID key={BLOODSNAP_HOTKEY_SIG,i};
        assert(!CreateEvent(NULL,kEventClassKeyboard,kEventHotKeyPressed,0,kEventAttributeNone,&event));
        assert(!SetEventParameter(event,kEventParamDirectObject,typeEventHotKeyID,sizeof(key),&key));
        assert(!bloodsnap_carbon_hotkey_cb(NULL,event,NULL));
        ReleaseEvent(event);
        uint32_t kind; int64_t action,b,c,d; uint64_t token,len;
        int count=bloodsnap_mac_poll_event(&kind,&action,&b,&c,&d,&token,&len);
        if (i==9) { assert(!count && g_menu_target.countdown.seconds==3); continue; }
        assert(count==1);
        if (i==11) assert(kind==BLOODSNAP_EVENT_SELECTION_ACTION && action==4);
        else if (i>=12) assert(kind==added[i-12]);
        else assert(kind==BLOODSNAP_EVENT_HOTKEY && action==i);
    }
}
static void checkActive(NSArray<NSNumber *> *keys) {
    for (NSUInteger i=0;i<15;i++) assert(active[i+1]==(keys ? keys[i].unsignedIntValue : 0));
}
static void press(BloodSnapKeyButton *button,unsigned code,NSEventModifierFlags flags) {
    NSEvent *event=[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:flags timestamp:1 windowNumber:button.window.windowNumber context:nil characters:@"" charactersIgnoringModifiers:@"" isARepeat:NO keyCode:code];
    [NSApp sendEvent:event];
}
@interface TestStatusItem : NSObject
@property(nonatomic,strong) NSMenu *menu;
@end
@implementation TestStatusItem @end
static void checkLayout(void) {
    NSDictionary *languages=@{@"zh-Hans":@"ZhHans",@"zh-Hant":@"ZhHant",@"en":@"En"};
    for (NSString *tag in languages) {
        [isolated setObject:languages[tag] forKey:@"BloodSnap.language"];
        BloodSnapSettingsWindowController *sc=win_build_settings_controller(tag,@"{}");
        [sc selectPage:3];
        for (BloodSnapKeyButton *button in sc.keys) {
            [button scrollRectToVisible:button.bounds];
            assert(NSContainsRect(button.superview.visibleRect,button.frame));
            assert(NSContainsRect(button.superview.visibleRect,button.clearButton.frame));
            assert(button.accessibilityLabel.length && button.clearButton.accessibilityLabel.length);
        }
        for (NSView *root in @[sc.pages[3],sc.keys[0].superview]) {
            for (NSView *v in root.subviews) if ([v isKindOfClass:NSTextField.class])
                assert(v.intrinsicContentSize.width<=NSWidth(v.frame));
        }
        [sc.window close];
    }
}
static void checkShortcuts(void) {
    unsigned functions=0;
    for (unsigned code=0;code<256;code++) if (bloodsnap_function_number(code)) {
        assert(bloodsnap_valid_binding(code) && bloodsnap_valid_binding(code|shiftKey));
        unichar c=[bloodsnap_menu_key(code) characterAtIndex:0];
        assert(c>=NSF1FunctionKey && c<=NSF20FunctionKey);
        functions|=1u<<(c-NSF1FunctionKey);
    }
    assert(functions==(1u<<20)-1);
    NSArray *defaults=bloodsnap_default_keys();
    assert(defaults.count==15 && [bloodsnap_normalized_keys(defaults) isEqual:defaults]);
    NSMutableArray *legacy=[[defaults subarrayWithRange:NSMakeRange(0,11)] mutableCopy];
    legacy[0]=@(controlKey|kVK_ANSI_K);
    [isolated setObject:legacy forKey:@"MySs.hotkeys"];
    bloodsnap_register_legacy_defaults(isolated);
    NSArray *original=bloodsnap_saved_keys();
    assert(original.count==15 && [[original subarrayWithRange:NSMakeRange(0,11)] isEqual:legacy]);
    assert(bloodsnap_install_keys(original)<0);
    checkActive(original);
    BloodSnapSettingsWindowController *sc=win_build_settings_controller(@"en",@"{}");
    [sc selectPage:3];
    assert(sc.keys.count==15 && NSContainsRect(sc.keys[0].superview.visibleRect,sc.keys[0].frame));
    BloodSnapKeyButton *button=sc.keys[0];
    [button record:nil]; checkActive(nil);
    press(button,kVK_ANSI_A,0); press(button,kVK_ANSI_J,NSEventModifierFlagShift);
    assert(button.monitor && button.binding==[legacy[0] unsignedIntValue]);
    press(button,kVK_Escape,0);
    assert(!button.monitor && button.binding==[legacy[0] unsignedIntValue]); checkActive(original);
    [button record:nil]; [sc windowDidResignKey:[NSNotification notificationWithName:NSWindowDidResignKeyNotification object:sc.window]]; checkActive(original);
    [button record:nil]; [sc selectPage:2]; checkActive(original);
    [sc selectPage:3];
    unsigned codes[]={kVK_ANSI_A,kVK_Space,kVK_Tab,kVK_Return,kVK_Delete,kVK_Escape,kVK_ForwardDelete,kVK_ANSI_Grave,kVK_PageUp,kVK_End,kVK_F20,kVK_F1,kVK_LeftArrow,kVK_DownArrow,kVK_F12};
    for (unsigned i=0;i<15;i++) {
        button=sc.keys[i];
        assert(NSContainsRect(button.superview.bounds,button.clearButton.frame));
        unsigned mods=bloodsnap_function_number(codes[i]) ? 0 : cmdKey|optionKey|controlKey|shiftKey;
        [button record:nil];
        press(button,codes[i],bloodsnap_modifiers(mods)|NSEventModifierFlagFunction|NSEventModifierFlagNumericPad);
        assert(!button.monitor && button.binding==(mods|codes[i]) && button.clearButton.enabled);
        assert(bloodsnap_menu_key(button.binding).length==1); checkActive(original);
    }
    assert([bloodsnap_menu_key(sc.keys[1].binding) isEqual:@" "]);
    assert([bloodsnap_menu_key(sc.keys[12].binding) characterAtIndex:0]==NSLeftArrowFunctionKey);
    assert([bloodsnap_menu_key(sc.keys[14].binding) characterAtIndex:0]==NSF12FunctionKey);
    [sc.keys[0].clearButton performClick:nil];
    [button record:nil]; press(button,kVK_Delete,0);
    assert(!sc.keys[0].binding && !button.binding && !button.clearButton.enabled && !bloodsnap_menu_key(0).length);
    NSDictionary *exported=[NSJSONSerialization JSONObjectWithData:[NSJSONSerialization dataWithJSONObject:sc.portableValues options:0 error:nil] options:0 error:nil];
    [sc resetKeys:nil]; assert([sc.portableValues[@"shortcuts"] isEqual:defaults]);
    NSMutableDictionary *portable=exported.mutableCopy;
    portable[@"shortcuts"]=legacy;
    assert([sc applyPortable:portable] && [sc.portableValues[@"shortcuts"] isEqual:original]);
    for (id invalid in @[@YES,@(-1),@1.5,@(1<<22),@(shiftKey|kVK_ANSI_J),@(cmdKey|kVK_Command),legacy[1],@"A",NSNull.null]) {
        NSMutableArray *bad=legacy.mutableCopy; bad[0]=invalid; portable[@"shortcuts"]=bad;
        assert(![sc applyPortable:portable] && [sc.portableValues[@"shortcuts"] isEqual:original]);
    }
    assert([sc applyPortable:exported] && [sc.portableValues isEqual:exported]);
    NSArray<NSNumber *> *next=exported[@"shortcuts"];
    sc.keys[14].binding=sc.keys[13].binding;
    [sc onSave:nil]; checkActive(original);
    assert([lastWarning containsString:@"Settings"] && [bloodsnap_saved_keys() isEqual:original]);
    sc.keys[14].binding=0;
    reserved=sc.keys[13].binding;
    [sc onSave:nil]; checkActive(original); reserved=0;
    assert([lastWarning containsString:@"Capture history"] && [bloodsnap_saved_keys() isEqual:original]);
    unavailable=sc.keys[5].binding;
    [sc onSave:nil]; checkActive(original); unavailable=0;
    assert([lastWarning containsString:@"Record MP4"] && [bloodsnap_saved_keys() isEqual:original]);
    sc.endpoint.stringValue=@"https://example.org"; sc.model.stringValue=@"test"; sc.password.stringValue=@"test";
    [sc onSave:nil]; checkActive(original); sc.password.stringValue=@"";
    assert([lastWarning containsString:@"Keychain"] && [bloodsnap_saved_keys() isEqual:original]);
    TestStatusItem *status=[TestStatusItem new]; status.menu=[NSMenu new]; g_status_item=(id)status;
    for (unsigned i=0;i<15;i++) [status.menu addItemWithTitle:@"" action:NULL keyEquivalent:@"x"];
    g_shortcuts=status.menu.itemArray;
    bloodsnapLauncher=bloodsnap_launcher_build(g_menu_target);
    [sc onSave:nil]; checkActive(next); assert([bloodsnap_saved_keys() isEqual:next]);
    for (unsigned i=0;i<15;i++) {
        assert([g_shortcuts[i].keyEquivalent isEqual:bloodsnap_menu_key(next[i].unsignedIntValue)]);
        assert(g_shortcuts[i].keyEquivalentModifierMask==bloodsnap_modifiers(next[i].unsignedIntValue));
    }
    NSArray *tiles=@[@1,@2,@3,@5,@10,@4,@6,@12,@13,@14,@8,@15];
    NSUInteger idx=0;
    for (NSView *v in bloodsnapLauncher.panel.contentView.subviews) if ([v isKindOfClass:BloodSnapActionTile.class]) {
        BloodSnapActionTile *tile=(id)v;
        assert(tile.tag==[tiles[idx++] integerValue] && [tile.shortcut isEqual:bloodsnap_shortcut_title(next[tile.tag-1].unsignedIntValue)]);
    }
    assert(idx==tiles.count);
    [bloodsnapLauncher.panel close];
    [sc resetKeys:nil]; [button record:nil]; [sc.window close];
    assert(!button.monitor && [bloodsnap_saved_keys() isEqual:next]); checkActive(next);
    bloodsnap_mac_unregister_all_hotkeys();
}
int main(void) { @autoreleasepool {
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
    NSString *suite=[@"test.bloodsnap." stringByAppendingString:NSUUID.UUID.UUIDString];
    isolated=[[NSUserDefaults alloc] initWithSuiteName:suite];
    [isolated setObject:@"En" forKey:@"BloodSnap.language"];
    checkDispatch(); checkShortcuts(); checkLayout();
    [isolated removePersistentDomainForName:suite];
    puts("15 shortcuts, Carbon dispatch, recording, cancellation, persistence and import passed");
} }
