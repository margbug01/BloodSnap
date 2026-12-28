#pragma once
#import "shortcuts.h"

static void bloodsnap_restore_keys(NSArray<NSNumber *> *keys) {
    bloodsnap_mac_unregister_all_hotkeys();
    for (unsigned i=0;i<keys.count;i++) {
        unsigned key=keys[i].unsignedIntValue;
        bloodsnap_mac_register_hotkey(i+1,key&255,key&~255u);
    }
}
@interface BloodSnapKeyButton : NSButton
@property(nonatomic) BOOL suspended;
@property(nonatomic) unsigned binding;
@property(nonatomic,strong) id monitor;
@end
@implementation BloodSnapKeyButton
- (void)setBinding:(unsigned)value {
    _binding=value;
    self.title=bloodsnap_shortcut_title(value);
}
- (void)endRecording {
    if (_monitor) [NSEvent removeMonitor:_monitor];
    _monitor=nil;
    if (_suspended) { _suspended=NO; bloodsnap_restore_keys(bloodsnap_saved_keys()); }
    self.binding=_binding;
}
- (void)viewWillMoveToWindow:(NSWindow *)window {
    if (!window) [self endRecording];
    [super viewWillMoveToWindow:window];
}
- (void)dealloc {
    if (_monitor) [NSEvent removeMonitor:_monitor];
    if (_suspended) bloodsnap_restore_keys(bloodsnap_saved_keys());
}
- (void)record:(id)sender {
    (void)sender;
    [self endRecording];
    if (self.window.isKeyWindow) { bloodsnap_mac_unregister_all_hotkeys(); _suspended=YES; }
    self.title=bloodsnap_ui(@"请按组合键",@"請按組合鍵",@"Press keys");
    __weak BloodSnapKeyButton *weak=self;
    self.monitor=[NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown|NSEventMaskLeftMouseDown handler:^NSEvent *(NSEvent *event) {
        BloodSnapKeyButton *button=weak;
        if (!button) return event;
        if (event.type!=NSEventTypeKeyDown || event.window!=button.window) { [button endRecording]; return event; }
        if (event.keyCode==53) { [button endRecording]; return nil; }
        NSUInteger flags=event.modifierFlags;
        unsigned mods=(flags&NSEventModifierFlagCommand?cmdKey:0)|(flags&NSEventModifierFlagShift?shiftKey:0)|(flags&NSEventModifierFlagOption?optionKey:0)|(flags&NSEventModifierFlagControl?controlKey:0);
        if (!bloodsnap_key_name(event.keyCode) || !(mods&(cmdKey|optionKey|controlKey))) { NSBeep(); return nil; }
        button.binding=mods|event.keyCode;
        [button endRecording];
        return nil;
    }];
}
@end

static NSInteger bloodsnap_install_keys(NSArray<NSNumber *> *keys) {
    bloodsnap_mac_unregister_all_hotkeys();
    for (unsigned i=0;i<keys.count;i++) {
        unsigned key=keys[i].unsignedIntValue;
        if (bloodsnap_mac_register_hotkey(i+1,key&255,key&~255u)!=BLOODSNAP_MAC_OK) return i;
    }
    return -1;
}
static NSInteger bloodsnap_conflict(NSArray<NSNumber *> *keys) {
    for (NSUInteger i=0;i<keys.count;i++) {
        if ([keys indexOfObject:keys[i]]!=i) return i;
        unsigned key=keys[i].unsignedIntValue;
        uint64_t token=0,len=0;
        bloodsnap_mac_system_hotkey_conflicts(key&255,key&~255u,&token,&len);
        if (token) bloodsnap_mac_buf_free(token);
        if (len) return i;
    }
    return -1;
}
static BOOL bloodsnap_service_url(NSString *url, BOOL localAllowed) {
    NSURL *u=[NSURL URLWithString:url];
    if (!u.host.length || u.user || u.password || u.query || u.fragment) return NO;
    return [u.scheme.lowercaseString isEqual:@"https"] || (localAllowed && [u.scheme.lowercaseString isEqual:@"http"] && [@[@"localhost",@"127.0.0.1",@"::1"] containsObject:u.host.lowercaseString]);
}
static NSString *bloodsnap_model_account(NSString *url) { return [@"vision-chat/" stringByAppendingString:url]; }
