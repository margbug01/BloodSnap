#pragma once
#import "shortcuts.h"

// On rollback, try every original slot even when one is unavailable externally.
static NSInteger bloodsnap_install_keys(NSArray<NSNumber *> *keys) {
    bloodsnap_mac_unregister_all_hotkeys();
    NSInteger conflict=-1;
    for (unsigned i=0;i<keys.count;i++) {
        unsigned key=keys[i].unsignedIntValue;
        if (!key) continue;
        if (bloodsnap_mac_register_hotkey(i+1,key&255,key&~255u)!=BLOODSNAP_MAC_OK && conflict<0) conflict=i;
    }
    return conflict;
}
static NSInteger bloodsnap_conflict(NSArray<NSNumber *> *keys) {
    for (NSUInteger i=0;i<keys.count;i++) {
        unsigned key=keys[i].unsignedIntValue;
        if (!key) continue;
        if (!bloodsnap_valid_binding(key) || [keys indexOfObject:keys[i]]!=i) return i;
        uint64_t token=0,len=0;
        bloodsnap_mac_system_hotkey_conflicts(key&255,key&~255u,&token,&len);
        if (token) bloodsnap_mac_buf_free(token);
        if (len) return i;
    }
    return -1;
}
@interface BloodSnapKeyButton : NSButton
@property(nonatomic) BOOL suspended;
@property(nonatomic) unsigned binding;
@property(nonatomic,strong) id monitor;
@property(nonatomic,weak) NSButton *clearButton;
@end
@implementation BloodSnapKeyButton
- (void)setBinding:(unsigned)value {
    _binding=value;
    self.title=value ? bloodsnap_shortcut_title(value) : bloodsnap_ui(@"未设置",@"未設定",@"Unassigned");
    self.clearButton.enabled=value!=0;
}
- (void)endRecording {
    if (_monitor) [NSEvent removeMonitor:_monitor];
    _monitor=nil;
    if (_suspended) { _suspended=NO; bloodsnap_install_keys(bloodsnap_saved_keys()); }
    self.binding=_binding;
}
- (void)clearBinding:(id)sender {
    (void)sender;
    [self endRecording];
    self.binding=0;
}
- (void)viewWillMoveToWindow:(NSWindow *)window {
    if (!window) [self endRecording];
    [super viewWillMoveToWindow:window];
}
- (void)dealloc {
    if (_monitor) [NSEvent removeMonitor:_monitor];
    if (_suspended) bloodsnap_install_keys(bloodsnap_saved_keys());
}
- (void)recordKey:(NSEvent *)event {
    if (event.isARepeat) return;
    NSUInteger flags=event.modifierFlags;
    unsigned mods=(flags&NSEventModifierFlagCommand?cmdKey:0)|(flags&NSEventModifierFlagShift?shiftKey:0)|(flags&NSEventModifierFlagOption?optionKey:0)|(flags&NSEventModifierFlagControl?controlKey:0);
    unsigned code=event.keyCode;
    if (!mods && code==kVK_Escape) { [self endRecording]; return; }
    if (!mods && (code==kVK_Delete || code==kVK_ForwardDelete)) { [self clearBinding:nil]; return; }
    if (code>255 || !(mods|code) || !bloodsnap_valid_binding(mods|code)) {
        self.title=bloodsnap_ui(@"请加 ⌃、⌥ 或 ⌘",@"請加 ⌃、⌥ 或 ⌘",@"Add ⌃, ⌥ or ⌘");
        return;
    }
    self.binding=mods|code;
    [self endRecording];
}
- (void)record:(id)sender {
    (void)sender;
    [self endRecording];
    if (self.window.isKeyWindow) { bloodsnap_mac_unregister_all_hotkeys(); _suspended=YES; }
    self.title=bloodsnap_ui(@"请按组合键",@"請按組合鍵",@"Press keys");
    __weak BloodSnapKeyButton *weak=self;
    self.monitor=[NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown|NSEventMaskLeftMouseDown|NSEventMaskRightMouseDown handler:^NSEvent *(NSEvent *event) {
        BloodSnapKeyButton *button=weak;
        if (!button) return event;
        if (event.type!=NSEventTypeKeyDown || event.window!=button.window) { [button endRecording]; return event; }
        [button recordKey:event];
        return nil;
    }];
    if (!self.monitor) [self endRecording];
}
@end

static BOOL bloodsnap_service_url(NSString *url, BOOL localAllowed) {
    NSURL *u=[NSURL URLWithString:url];
    if (!u.host.length || u.user || u.password || u.query || u.fragment) return NO;
    return [u.scheme.lowercaseString isEqual:@"https"] || (localAllowed && [u.scheme.lowercaseString isEqual:@"http"] && [@[@"localhost",@"127.0.0.1",@"::1"] containsObject:u.host.lowercaseString]);
}
static NSString *bloodsnap_model_account(NSString *url) { return [@"vision-chat/" stringByAppendingString:url]; }
