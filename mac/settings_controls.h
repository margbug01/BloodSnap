#pragma once
#import "shortcuts.h"

static void myss_restore_keys(NSArray<NSNumber *> *keys) {
    myss_mac_unregister_all_hotkeys();
    for (unsigned i=0;i<keys.count;i++) {
        unsigned key=keys[i].unsignedIntValue;
        myss_mac_register_hotkey(i+1,key&255,key&~255u);
    }
}
@interface MyssKeyButton : NSButton
@property(nonatomic) BOOL suspended;
@property(nonatomic) unsigned binding;
@property(nonatomic,strong) id monitor;
@end
@implementation MyssKeyButton
- (void)setBinding:(unsigned)value {
    _binding=value;
    self.title=myss_shortcut_title(value);
}
- (void)endRecording {
    if (_monitor) [NSEvent removeMonitor:_monitor];
    _monitor=nil;
    if (_suspended) { _suspended=NO; myss_restore_keys(myss_saved_keys()); }
    self.binding=_binding;
}
- (void)viewWillMoveToWindow:(NSWindow *)window {
    if (!window) [self endRecording];
    [super viewWillMoveToWindow:window];
}
- (void)dealloc {
    if (_monitor) [NSEvent removeMonitor:_monitor];
    if (_suspended) myss_restore_keys(myss_saved_keys());
}
- (void)record:(id)sender {
    (void)sender;
    [self endRecording];
    if (self.window.isKeyWindow) { myss_mac_unregister_all_hotkeys(); _suspended=YES; }
    self.title=myss_ui(@"请按组合键",@"請按組合鍵",@"Press keys");
    __weak MyssKeyButton *weak=self;
    self.monitor=[NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown|NSEventMaskLeftMouseDown handler:^NSEvent *(NSEvent *event) {
        MyssKeyButton *button=weak;
        if (!button) return event;
        if (event.type!=NSEventTypeKeyDown || event.window!=button.window) { [button endRecording]; return event; }
        if (event.keyCode==53) { [button endRecording]; return nil; }
        NSUInteger flags=event.modifierFlags;
        unsigned mods=(flags&NSEventModifierFlagCommand?cmdKey:0)|(flags&NSEventModifierFlagShift?shiftKey:0)|(flags&NSEventModifierFlagOption?optionKey:0)|(flags&NSEventModifierFlagControl?controlKey:0);
        if (!myss_key_name(event.keyCode) || !(mods&(cmdKey|optionKey|controlKey))) { NSBeep(); return nil; }
        button.binding=mods|event.keyCode;
        [button endRecording];
        return nil;
    }];
}
@end

static NSInteger myss_install_keys(NSArray<NSNumber *> *keys) {
    myss_mac_unregister_all_hotkeys();
    for (unsigned i=0;i<keys.count;i++) {
        unsigned key=keys[i].unsignedIntValue;
        if (myss_mac_register_hotkey(i+1,key&255,key&~255u)!=MYSS_MAC_OK) return i;
    }
    return -1;
}
static NSInteger myss_conflict(NSArray<NSNumber *> *keys) {
    for (NSUInteger i=0;i<keys.count;i++) {
        if ([keys indexOfObject:keys[i]]!=i) return i;
        unsigned key=keys[i].unsignedIntValue;
        uint64_t token=0,len=0;
        myss_mac_system_hotkey_conflicts(key&255,key&~255u,&token,&len);
        if (token) myss_mac_buf_free(token);
        if (len) return i;
    }
    return -1;
}
static BOOL myss_service_url(NSString *url, BOOL localAllowed) {
    NSURL *u=[NSURL URLWithString:url];
    if (!u.host.length || u.user || u.password || u.query || u.fragment) return NO;
    return [u.scheme.lowercaseString isEqual:@"https"] || (localAllowed && [u.scheme.lowercaseString isEqual:@"http"] && [@[@"localhost",@"127.0.0.1",@"::1"] containsObject:u.host.lowercaseString]);
}
static NSString *myss_model_account(NSString *url) { return [@"vision-chat/" stringByAppendingString:url]; }
