#import "settings_controls.h"
void bloodsnap_watch_selection(BOOL enabled);
static NSDictionary *settings_dictionary(NSString *json) {
    if (!json.length) return @{};
    id parsed = [NSJSONSerialization JSONObjectWithData:[json dataUsingEncoding:NSUTF8StringEncoding] options:0 error:nil];
    return [parsed isKindOfClass:NSDictionary.class] ? parsed : @{};
}

static BOOL settingsJPEG, settingsHidePreview, settingsSkipCopy;
static double settingsQuality = 0.90;
void bloodsnap_mac_settings_apply(const uint8_t *bytes, uint64_t length) {
    NSDictionary *cfg = settings_dictionary(win_copy_utf8(bytes, length));
    NSDictionary *prefs = cfg[@"capture_preferences"];
    if ([cfg[@"interface_language"] isKindOfClass:NSString.class]) [NSUserDefaults.standardUserDefaults setObject:cfg[@"interface_language"] forKey:@"BloodSnap.language"];
    bloodsnap_sync_menu_keys();
    if ([prefs isKindOfClass:NSDictionary.class]) [NSUserDefaults.standardUserDefaults setInteger:[prefs[@"translation_target"] integerValue] forKey:@"BloodSnap.target"];
    bloodsnap_watch_selection([NSUserDefaults.standardUserDefaults boolForKey:@"BloodSnap.bubble"]);
    settingsJPEG = [cfg[@"default_capture_format"] isEqual:@"Jpeg"];
    settingsQuality = MAX(50, MIN(100, [cfg[@"jpeg_quality"] integerValue])) / 100.0;
    settingsHidePreview = [prefs isKindOfClass:NSDictionary.class] && [prefs[@"show_thumbnail"] isEqual:@NO];
    settingsSkipCopy = [cfg[@"auto_copy_on_capture"] isEqual:@NO];
}
bool bloodsnap_mac_save_as_jpeg(void) { return settingsJPEG; }
double bloodsnap_mac_jpeg_quality(void) { return settingsQuality; }
bool bloodsnap_mac_show_thumbnail(void) { return !settingsHidePreview; }
bool bloodsnap_mac_copy_after_save(void) { return !settingsSkipCopy; }

// Icons share one column. Drawn rather than layer-colored, so an open window
// follows a switch between light and dark.
@interface BloodSnapSettingsTab : NSButton
@property(nonatomic) BOOL current;
@property(nonatomic,strong) NSColor *tint;
@end
@implementation BloodSnapSettingsTab
- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    if (self.current || self.highlighted) {
        [self.current ? NSColor.controlAccentColor : [NSColor.labelColor colorWithAlphaComponent:.08] setFill];
        [[NSBezierPath bezierPathWithRoundedRect:self.bounds xRadius:8 yRadius:8] fill];
    }
    NSColor *ink=self.current ? NSColor.whiteColor : NSColor.labelColor;
    NSImageSymbolConfiguration *style=[NSImageSymbolConfiguration configurationWithPaletteColors:@[self.current ? ink : self.tint]];
    NSImage *icon=[self.image imageWithSymbolConfiguration:[self.image.symbolConfiguration configurationByApplyingConfiguration:style]];
    NSSize size=icon.size;
    [icon drawInRect:NSMakeRect(22-size.width/2,NSMidY(self.bounds)-size.height/2,size.width,size.height) fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1 respectFlipped:YES hints:nil];
    NSDictionary *text=@{NSForegroundColorAttributeName:ink,NSFontAttributeName:[NSFont systemFontOfSize:13 weight:self.current ? NSFontWeightSemibold : NSFontWeightRegular]};
    [self.title drawAtPoint:NSMakePoint(42,NSMidY(self.bounds)-[self.title sizeWithAttributes:text].height/2) withAttributes:text];
}
@end
@interface BloodSnapSettingsWindow : NSWindow
@end
@implementation BloodSnapSettingsWindow
- (void)cancelOperation:(id)sender { [self performClose:sender]; }
@end

@interface BloodSnapSettingsWindowController : NSObject <NSWindowDelegate>
@property(nonatomic,strong) NSWindow *window;
@property(nonatomic,strong) NSArray<BloodSnapSettingsTab *> *navigation;
@property(nonatomic,strong) NSArray<NSView *> *pages;
@property(nonatomic,strong) NSSwitch *autoCopy, *login, *preview, *markdown;
@property(nonatomic,strong) NSPopUpButton *format, *language, *presentation, *targetLanguage;
@property(nonatomic,strong) NSSlider *quality;
@property(nonatomic,strong) NSTextField *percentage, *permissionSummary, *status;
@property(nonatomic,copy) NSString *lang, *folder, *config;
@property(nonatomic,strong) NSArray<BloodSnapKeyButton *> *keys;
@property(nonatomic,strong) NSPopUpButton *appearance, *position, *engine;
@property(nonatomic,strong) NSSwitch *bubble;
@property(nonatomic,strong) NSTextField *endpoint, *model, *feed;
@property(nonatomic,strong) NSArray<NSString *> *actions;
@property(nonatomic,strong) NSMutableArray<NSButton *> *actionRows;
@property(nonatomic,strong) NSSecureTextField *password;
@property(nonatomic,copy) NSDictionary *saved; // Form values that match the disk.
@property(nonatomic) NSInteger page;
@property(nonatomic) BOOL closesAfterSave;
- (void)selectPage:(NSInteger)index;
- (void)didSave:(NSString *)json;
@end
static BloodSnapSettingsWindowController *g_settings_ctrl;
static void settings_build(BloodSnapSettingsWindowController *c, NSString *langTag);

static NSTextField *settings_label(NSView *view, NSString *text, NSRect frame, CGFloat size, NSFontWeight weight, NSColor *color) {
    NSTextField *label = [NSTextField labelWithString:text];
    label.font = [NSFont systemFontOfSize:size weight:weight];
    label.textColor = color;
    label.frame = frame;
    label.accessibilityLabel = text;
    [view addSubview:label];
    return label;
}

static NSBox *settings_box(NSView *view, NSRect frame, CGFloat radius, NSColor *fill) {
    NSBox *box = [[NSBox alloc] initWithFrame:frame];
    box.boxType = NSBoxCustom;
    box.titlePosition = NSNoTitle;
    box.contentViewMargins = NSZeroSize;
    box.borderWidth = radius > 0 ? 0.6 : 0;
    box.borderColor = NSColor.separatorColor;
    box.fillColor = fill;
    box.cornerRadius = radius;
    [view addSubview:box];
    return box;
}

static NSView *settings_group(NSView *page, NSString *title, CGFloat top, NSInteger count) {
    settings_label(page, title, NSMakeRect(34, top-19, 450, 19), 12, NSFontWeightSemibold, NSColor.secondaryLabelColor);
    NSView *group = settings_box(page, NSMakeRect(30, top-27-count*62, 490, count*62), 12, NSColor.controlBackgroundColor).contentView;
    for (NSInteger i=1; i<count; i++) settings_box(group, NSMakeRect(16, i*62, 456, 0.5), 0, NSColor.separatorColor);
    return group;
}

static NSTextField *settings_row(NSView *group, NSInteger row, NSString *title, NSString *hint, NSControl *control, CGFloat width) {
    CGFloat y = NSHeight(group.bounds) - (row+1)*62;
    settings_label(group, title, NSMakeRect(16, y+32, 450-width, 18), 13, NSFontWeightMedium, NSColor.labelColor);
    NSTextField *subtitle = settings_label(group, hint, NSMakeRect(16, y+12, 450-width, 17), 11.5, NSFontWeightRegular, NSColor.secondaryLabelColor);
    control.accessibilityLabel = title;
    control.accessibilityHelp = hint;
    if ([control isKindOfClass:NSSwitch.class]) {
        control.controlSize = NSControlSizeSmall;
        [control sizeToFit];
        [control setFrameOrigin:NSMakePoint(476-NSWidth(control.frame), round(y+31-NSHeight(control.frame)/2))];
    } else {
        control.frame = NSMakeRect(472-width, y+17, width, 28);
    }
    [group addSubview:control];
    return subtitle;
}

static NSSwitch *settings_switch(BOOL on) {
    NSSwitch *s = [NSSwitch new];
    s.state = on ? NSControlStateValueOn : NSControlStateValueOff;
    return s;
}
static NSPopUpButton *settings_popup(NSArray<NSString *> *titles, NSInteger index) {
    NSPopUpButton *p = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    [p addItemsWithTitles:titles];
    [p selectItemAtIndex:(index >= 0 && index < p.numberOfItems) ? index : 0];
    return p;
}

@implementation BloodSnapSettingsWindowController
#include "preferences_transfer.h"
- (void)stopRecording {
    for (BloodSnapKeyButton *button in self.keys) if (button.monitor) [button endRecording];
}
- (void)selectPage:(NSInteger)index {
    [self stopRecording];
    self.page = index;
    for (NSUInteger i=0; i<self.pages.count; ++i) {
        BOOL selected = i == (NSUInteger)index;
        self.pages[i].hidden = !selected;
        BloodSnapSettingsTab *b = self.navigation[i];
        b.current = selected;
        b.needsDisplay = YES;
        b.accessibilitySelected = selected;
    }
}
- (void)navigate:(NSButton *)button { [self selectPage:button.tag]; }
- (void)updateQuality:(id)sender {
    (void)sender;
    self.quality.enabled = self.format.indexOfSelectedItem == 1;
    self.percentage.stringValue = [NSString stringWithFormat:@"%ld%%", (long)llround(self.quality.doubleValue)];
    self.percentage.textColor = self.quality.enabled ? NSColor.controlAccentColor : NSColor.secondaryLabelColor;
}
- (void)moveUp:(NSButton *)sender {
    NSInteger i=sender.tag;
    if (i<1 || i>=(NSInteger)self.actionRows.count) return;
    NSButton *a=self.actionRows[i-1], *b=self.actionRows[i];
    NSRect rect=a.frame; a.frame=b.frame; b.frame=rect;
    [self.actionRows exchangeObjectAtIndex:i withObjectAtIndex:i-1];
}
- (void)configureActions:(id)sender {
    (void)sender;
    NSAlert *alert=[NSAlert new];
    alert.messageText=bloodsnap_ui(@"选择动作并调整顺序",@"選擇動作並調整順序",@"Choose and reorder actions");
    NSView *list=[[NSView alloc] initWithFrame:NSMakeRect(0,0,268,308)];
    NSArray *names=[bloodsnap_ui(@"翻译 词典 朗读 原地替换 搜索 打开 复制 追加复制 单行复制 暂存 贴图",@"翻譯 詞典 朗讀 原地替換 搜尋 開啟 複製 追加複製 單行複製 暫存 貼圖",@"Translate Define Speak Replace Search Open Copy Append Single-line Shelf Pin") componentsSeparatedByString:@" "];
    NSMutableOrderedSet *order=[NSMutableOrderedSet orderedSetWithArray:self.actions];
    for (NSUInteger i=1;i<=names.count;i++) [order addObject:@(i).stringValue];
    self.actionRows=[NSMutableArray array];
    for (NSString *value in order) {
        NSInteger tag=value.integerValue;
        if (tag<1 || tag>(NSInteger)names.count) continue;
        NSInteger i=self.actionRows.count;
        NSButton *box=[NSButton checkboxWithTitle:names[tag-1] target:nil action:nil];
        box.frame=NSMakeRect(4,281-i*28,194,24); box.tag=tag;
        box.state=[self.actions containsObject:value] ? NSControlStateValueOn:NSControlStateValueOff;
        [list addSubview:box]; [self.actionRows addObject:box];
        if (i) {
            NSButton *up=win_make_button(@"↑",bloodsnap_ui(@"上移",@"上移",@"Move up"),@selector(moveUp:),self,NSMakeRect(211,281-i*28,46,24));
            up.tag=i; [list addSubview:up];
        }
    }
    alert.accessoryView=list;
    [alert addButtonWithTitle:bloodsnap_ui(@"完成",@"完成",@"Done")];
    [alert addButtonWithTitle:bloodsnap_ui(@"取消",@"取消",@"Cancel")];
    [alert beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse response){
        if (response==NSAlertFirstButtonReturn) {
            NSMutableArray *selected=[NSMutableArray array];
            for (NSButton *b in self.actionRows) if (b.state) [selected addObject:@(b.tag).stringValue];
            if (selected.count) self.actions=selected; else NSBeep();
        }
        self.actionRows=nil;
    }];
}
- (void)resetKeys:(id)sender {
    (void)sender;
    [self stopRecording];
    NSArray<NSNumber *> *defaults=bloodsnap_default_keys();
    for (NSUInteger i=0;i<_keys.count;i++) _keys[i].binding=defaults[i].unsignedIntValue;
}
- (void)chooseFolder:(NSButton *)sender {
    NSOpenPanel *panel=NSOpenPanel.openPanel;
    panel.canChooseDirectories=YES;
    panel.canChooseFiles=NO;
    panel.canCreateDirectories=YES;
    panel.directoryURL=[NSURL fileURLWithPath:self.folder];
    [panel beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse result){
        if (result==NSModalResponseOK && panel.URL.isFileURL) {
            self.folder=panel.URL.path;
            sender.title=self.folder.lastPathComponent;
            sender.toolTip=self.folder;
        }
    }];
}
- (void)warn:(NSString *)message {
    NSAlert *alert=[NSAlert new];
    alert.messageText=message;
    [alert beginSheetModalForWindow:self.window completionHandler:nil];
}
- (NSDictionary *)formValues {
    NSMutableDictionary *values=self.portableValues.mutableCopy;
    [values addEntriesFromDictionary:@{@"login":@(self.login.state),@"bubble":@(self.bubble.state),@"engine":@(self.engine.indexOfSelectedItem),
        @"endpoint":self.endpoint.stringValue,@"model":self.model.stringValue,@"password":self.password.stringValue,
        @"feed":self.feed.stringValue,@"folder":self.folder,@"actions":self.actions}];
    return values;
}
- (BOOL)dirty { return ![self.formValues isEqual:self.saved]; }
- (void)didSave:(NSString *)json {
    self.config=json;
    if (self.closesAfterSave) { [self.window close]; return; }
    // Starting over applies a new language or window style, and shows what the
    // system accepted when the login item could not be changed.
    settings_build(self,self.lang);
    self.status.hidden=NO;
    [NSObject cancelPreviousPerformRequestsWithTarget:self selector:@selector(hideStatus) object:nil];
    [self performSelector:@selector(hideStatus) withObject:nil afterDelay:3];
    NSAccessibilityPostNotificationWithUserInfo(self.window,NSAccessibilityAnnouncementRequestedNotification,@{NSAccessibilityAnnouncementKey:self.status.stringValue});
}
- (void)hideStatus { self.status.hidden=YES; }
- (BOOL)windowShouldClose:(NSWindow *)window {
    if (!self.dirty) return YES;
    [self stopRecording];
    NSAlert *alert=[NSAlert new];
    alert.messageText=bloodsnap_ui(@"保存对设置的更改？",@"儲存對設定的變更？",@"Save your changes?");
    [alert addButtonWithTitle:bloodsnap_ui(@"保存",@"儲存",@"Save")];
    [alert addButtonWithTitle:bloodsnap_ui(@"取消",@"取消",@"Cancel")];
    [alert addButtonWithTitle:bloodsnap_ui(@"不保存",@"不儲存",@"Don’t Save")];
    [alert beginSheetModalForWindow:window completionHandler:^(NSModalResponse response){
        if (response==NSAlertThirdButtonReturn) [self.window close];
        if (response!=NSAlertFirstButtonReturn) return;
        self.closesAfterSave=YES;
        // Let this sheet leave first. Validation may need to show its own.
        dispatch_async(dispatch_get_main_queue(),^{ [self save]; });
    }];
    return NO;
}
- (void)onSave:(id)sender { (void)sender; self.closesAfterSave=NO; [self save]; }
- (void)save {
    [self stopRecording];
    NSUserDefaults *d=NSUserDefaults.standardUserDefaults;
    NSString *url=self.endpoint.stringValue, *feed=self.feed.stringValue;
    if ((url.length && !bloodsnap_service_url(url,YES)) || (feed.length && !bloodsnap_service_url(feed,NO)) || ((self.engine.indexOfSelectedItem==1 || self.engine.indexOfSelectedItem==2 || self.password.stringValue.length) && (!url.length || !self.model.stringValue.length))) {
        [self selectPage:4];
        [self warn:bloodsnap_ui(@"检查模型名称和 HTTPS 地址。仅本机模型允许 HTTP。",@"檢查模型名稱和 HTTPS 位址。僅本機模型允許 HTTP。",@"Check model and HTTPS URLs. Only local models allow HTTP.")]; return;
    }
    NSArray *order=self.actions;
    NSSet *valid=[NSSet setWithArray:@[@"1",@"2",@"3",@"4",@"5",@"6",@"7",@"8",@"9",@"10",@"11"]];
    NSSet *chosen=[NSSet setWithArray:order];
    if (chosen.count!=order.count || ![chosen isSubsetOfSet:valid]) {
        [self selectPage:5]; [self warn:bloodsnap_ui(@"请使用不重复的动作编号",@"請使用不重複的動作編號",@"Use unique action numbers")]; return;
    }
    NSArray *old=bloodsnap_saved_keys(), *keys=[self.keys valueForKey:@"binding"];
    BOOL changed=![keys isEqual:old];
    if (changed) {
        NSInteger conflict=bloodsnap_conflict(keys);
        if (conflict<0) {
            conflict=bloodsnap_install_keys(keys);
            if (conflict>=0) bloodsnap_install_keys(old);
        }
        if (conflict>=0) {
            [self selectPage:3];
            BloodSnapKeyButton *button=self.keys[conflict];
            [button scrollRectToVisible:button.bounds];
            [self warn:[NSString stringWithFormat:@"%@ · %@ · %@",bloodsnap_ui(@"快捷键冲突",@"快速鍵衝突",@"Shortcut conflict"),button.accessibilityLabel,button.title]]; return;
        }
    }
    if (self.password.stringValue.length) {
        NSData *account=[bloodsnap_model_account(url) dataUsingEncoding:NSUTF8StringEncoding];
        NSData *key=[self.password.stringValue dataUsingEncoding:NSUTF8StringEncoding];
        if (key.length>4096 || [self.password.stringValue rangeOfCharacterFromSet:NSCharacterSet.controlCharacterSet].location!=NSNotFound || bloodsnap_mac_keychain_set((const uint8_t *)"myss",4,account.bytes,account.length,key.bytes,key.length)!=BLOODSNAP_MAC_OK) {
            if (changed) bloodsnap_install_keys(old);
            [self warn:bloodsnap_ui(@"钥匙串写入失败",@"鑰匙圈寫入失敗",@"Could not save to Keychain")]; return;
        }
        self.password.stringValue=@"";
    }
    if (changed) { [d setObject:keys forKey:@"BloodSnap.hotkeys"]; bloodsnap_sync_menu_keys(); }
    [d setObject:feed forKey:@"BloodSnap.releaseFeed"];
    [d setObject:url forKey:@"BloodSnap.endpoint"];
    [d setObject:self.model.stringValue forKey:@"BloodSnap.model"];
    [d setInteger:self.engine.indexOfSelectedItem forKey:@"BloodSnap.engine"];
    [d setInteger:self.appearance.indexOfSelectedItem forKey:@"BloodSnap.surface"];
    [d setInteger:self.position.indexOfSelectedItem forKey:@"BloodSnap.ocrPosition"];
    [d setObject:self.folder forKey:@"BloodSnapSaveDirectory"];
    [d setBool:self.bubble.state==NSControlStateValueOn forKey:@"BloodSnap.bubble"];
    [d setObject:order forKey:@"BloodSnap.actions"];
    bloodsnap_watch_selection(self.bubble.state==NSControlStateValueOn);
    int64_t flags = 512 | (self.autoCopy.state ? 1 : 0) | (self.login.state ? 2 : 0)
        | (self.preview.state ? 4 : 0) | (self.markdown.state ? 8 : 0)
        | (self.presentation.indexOfSelectedItem << 4) | (self.targetLanguage.indexOfSelectedItem << 6);
    bloodsnap_mac_event_push(BLOODSNAP_EVENT_SETTINGS_SAVED, flags, self.format.indexOfSelectedItem,
                        self.language.indexOfSelectedItem, llround(self.quality.doubleValue), 0, 0);
}
- (void)cancel:(id)sender { (void)sender; [self.window close]; }
- (void)onOpenPermissions:(id)sender {
    (void)sender;
    bloodsnap_mac_event_push(BLOODSNAP_EVENT_MENU_PERMISSIONS, 0, 0, 0, 0, 0, 0);
}
- (void)windowDidBecomeKey:(NSNotification *)note {
    (void)note;
    [self refreshPermission];
}
- (void)refreshPermission {
    BOOL granted = bloodsnap_mac_permission_status(BLOODSNAP_PERM_SCREEN_RECORDING) == BLOODSNAP_PERM_STATUS_GRANTED;
    BOOL en = [self.lang isEqual:@"en"], hant = [self.lang isEqual:@"zh-Hant"];
    self.permissionSummary.stringValue = granted ? (en ? @"Screen recording allowed" : hant ? @"已允許螢幕錄製" : @"已允许屏幕录制") : (en ? @"Screen recording permission required" : hant ? @"截圖需要螢幕錄製權限" : @"截图需要屏幕录制权限");
    self.permissionSummary.accessibilityLabel = self.permissionSummary.stringValue;
}
- (void)windowDidResignKey:(NSNotification *)note {
    (void)note;
    [self stopRecording];
}
- (void)windowWillClose:(NSNotification *)note {
    (void)note;
    [self stopRecording];
    [NSObject cancelPreviousPerformRequestsWithTarget:self];
    if (self == g_settings_ctrl) bloodsnap_mac_event_push(BLOODSNAP_EVENT_SETTINGS_CLOSED, 0, 0, 0, 0, 0, 0);
}
@end

// Fills the window from c.config. Saving comes back here with the new values.
static void settings_build(BloodSnapSettingsWindowController *c, NSString *langTag) {
    NSDictionary *cfg = settings_dictionary(c.config);
    NSDictionary *prefs = [cfg[@"capture_preferences"] isKindOfClass:NSDictionary.class] ? cfg[@"capture_preferences"] : @{};
    if ([cfg[@"interface_language"] isEqual:@"En"]) langTag = @"en";
    if ([cfg[@"interface_language"] isEqual:@"ZhHant"]) langTag = @"zh-Hant";
    if ([cfg[@"interface_language"] isEqual:@"ZhHans"]) langTag = @"zh-Hans";
    BOOL en = [langTag isEqual:@"en"], hant = [langTag isEqual:@"zh-Hant"];
#define ST(c,t,e) (en ? @e : hant ? @t : @c)
    c.lang = langTag;
    NSWindow *w = c.window;
    [c stopRecording];
    [w makeFirstResponder:nil];
    // Save may still be inside its button's click. Keep the old views until the event ends.
    NSArray<NSView *> *old = w.contentView.subviews.copy;
    CFAutorelease(CFBridgingRetain(old));
    for (NSView *view in old) [view removeFromSuperview];
    w.title = ST("BloodSnap 设置","BloodSnap 設定","BloodSnap Settings");
    w.opaque = YES;
    w.backgroundColor = NSColor.windowBackgroundColor;
    // Glass and frosted windows show the desktop. Keep enough of the page color to read labels.
    if ([NSUserDefaults.standardUserDefaults integerForKey:@"BloodSnap.surface"])
        settings_box(w.contentView,NSMakeRect(190,0,550,492),0,[NSColor colorWithName:nil dynamicProvider:^NSColor *(NSAppearance *appearance) {
            BOOL dark = [[appearance bestMatchFromAppearancesWithNames:@[NSAppearanceNameAqua,NSAppearanceNameDarkAqua]] isEqual:NSAppearanceNameDarkAqua];
            return [NSColor colorWithWhite:dark ? .12 : .96 alpha:.72];
        }]);
    NSVisualEffectView *side = [[NSVisualEffectView alloc] initWithFrame:NSMakeRect(0,0,190,492)];
    side.material = NSVisualEffectMaterialSidebar;
    side.blendingMode = NSVisualEffectBlendingModeBehindWindow;
    [w.contentView addSubview:side];
    settings_box(w.contentView, NSMakeRect(189.5,0,0.5,492),0,NSColor.separatorColor);
    NSImageView *logo = [[NSImageView alloc] initWithFrame:NSMakeRect(18,400,42,42)];
    logo.image = [NSBundle.mainBundle.bundleIdentifier length] ? NSApp.applicationIconImage : [NSImage imageWithSystemSymbolName:@"viewfinder" accessibilityDescription:@"BloodSnap"];
    if (logo.image.template) logo.contentTintColor = NSColor.controlAccentColor;
    logo.imageScaling = NSImageScaleProportionallyUpOrDown;
    [side addSubview:logo];
    settings_label(side,@"BloodSnap",NSMakeRect(68,419,106,24),18,NSFontWeightBold,NSColor.labelColor);
    settings_label(side,ST("截图工作台","截圖工作台","Capture Studio"),NSMakeRect(68,402,110,17),11,NSFontWeightMedium,NSColor.secondaryLabelColor);
    NSArray *names = @[ST("通用","一般","General"), ST("截图","截圖","Capture"), ST("识字与翻译","辨識與翻譯","OCR & Translation"), ST("快捷键","快捷鍵","Shortcuts"),ST("模型与服务","模型與服務","Services"),ST("外观与交互","外觀與互動","Appearance")];
    NSArray *symbols = @[@"gearshape",@"viewfinder",@"character.bubble",@"keyboard",@"server.rack",@"paintbrush"];
    NSArray *tints = @[NSColor.systemGrayColor,NSColor.systemBlueColor,NSColor.systemTealColor,NSColor.systemOrangeColor,NSColor.systemIndigoColor,NSColor.systemPinkColor];
    NSMutableArray *pages = [NSMutableArray array], *nav = [NSMutableArray array];
    for (NSInteger i=0; i<(NSInteger)names.count; i++) {
        NSImage *icon = [NSImage imageWithSystemSymbolName:symbols[i] accessibilityDescription:nil];
        BloodSnapSettingsTab *b = [[BloodSnapSettingsTab alloc] initWithFrame:NSMakeRect(10,344-i*41,170,35)];
        b.title = b.accessibilityLabel = names[i];
        b.image = [icon imageWithSymbolConfiguration:[NSImageSymbolConfiguration configurationWithPointSize:14 weight:NSFontWeightMedium]];
        b.tint = tints[i];
        b.target = c;
        b.action = @selector(navigate:);
        b.tag = i;
        b.bordered = NO;
        [side addSubview:b];
        [nav addObject:b];
        NSView *page = [[NSView alloc] initWithFrame:NSMakeRect(190,62,550,430)];
        NSString *title=i==3 ? [NSString stringWithFormat:@"%@ (%lu)",names[i],(unsigned long)bloodsnap_default_keys().count] : names[i];
        settings_label(page,title,NSMakeRect(31,356,470,34),24,NSFontWeightBold,NSColor.labelColor);
        [w.contentView addSubview:page];
        [pages addObject:page];
    }
    c.pages = pages;
    c.navigation = nav;
    NSString *version = [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"] ?: @"0.1.4";
    settings_label(side, [@"BloodSnap  " stringByAppendingString:version], NSMakeRect(22,20,150,18),11,NSFontWeightMedium,NSColor.secondaryLabelColor);
    NSView *g = settings_group(pages[0],ST("使用偏好","使用偏好","Preferences"),336,3);
    c.language = settings_popup(@[@"简体中文",@"繁體中文",@"English"],en ? 2 : hant ? 1 : 0);
    settings_row(g,0,ST("界面语言 · Language","介面語言 · Language","Language"), ST("用于设置和截图工具栏","用於設定與截圖工具列","Settings and capture toolbar"),c.language,148);
    c.login = settings_switch(bloodsnap_mac_login_item_get());
    settings_row(g,1,ST("登录时启动","登入時啟動","Open at login"),ST("登录 Mac 后在菜单栏运行 BloodSnap","登入 Mac 後在選單列執行 BloodSnap","Start BloodSnap in the menu bar when you log in"),c.login,40);
    c.preview = settings_switch(![prefs[@"show_thumbnail"] isEqual:@NO]);
    settings_row(g,2,ST("显示截图缩略图","顯示截圖縮圖","Show a thumbnail"),ST("复制截图后，在屏幕右下角短暂预览","複製截圖後，在螢幕右下角短暫預覽","Briefly preview copied screenshots in the lower right"),c.preview,40);
    g = settings_group(pages[0],ST("隐私与安全","隱私權與安全性","Privacy & Security"),101,1);
    NSButton *permission = win_make_button(ST("管理权限…","管理權限…","Manage…"),ST("管理权限","管理權限","Manage permissions"),@selector(onOpenPermissions:),c,NSZeroRect);
    c.permissionSummary = settings_row(g,0,ST("系统权限","系統權限","System permissions"),@" ",permission,110);
    [c refreshPermission];

    g = settings_group(pages[1],ST("图像导出","影像輸出","Image export"),336,2);
    c.format = settings_popup(@[@"PNG",@"JPEG"],[cfg[@"default_capture_format"] isEqual:@"Jpeg"] ? 1 : 0);
    c.format.target = c;
    c.format.action = @selector(updateQuality:);
    settings_row(g,0,ST("默认格式","預設格式","Default format"),ST("PNG 无损，JPEG 文件更小","PNG 無損，JPEG 檔案較小","PNG is lossless. JPEG uses less space."),c.format,130);
    c.quality = [NSSlider sliderWithValue:[cfg[@"jpeg_quality"] ?: @90 doubleValue] minValue:50 maxValue:100 target:c action:@selector(updateQuality:)];
    c.quality.continuous = YES;
    settings_row(g,1,ST("JPEG 质量","JPEG 品質","JPEG quality"),ST("仅在保存为 JPEG 时使用","僅在儲存為 JPEG 時使用","Applies to JPEG files only"),c.quality,160);
    c.quality.frame = NSOffsetRect(c.quality.frame,-54,0);
    c.percentage = settings_label(g,@"90%",NSMakeRect(426,20,48,20),13,NSFontWeightSemibold,NSColor.labelColor);
    c.percentage.alignment = NSTextAlignmentRight;
    [c updateQuality:nil];
    g = settings_group(pages[1],ST("剪贴板","剪貼簿","Clipboard"),163,1);
    c.autoCopy = settings_switch(![cfg[@"auto_copy_on_capture"] isEqual:@NO]);
    settings_row(g,0,ST("保存后自动复制","儲存後自動複製","Copy after saving"),ST("保存图片时，同时将图像复制到剪贴板","儲存圖片時，同時將影像複製到剪貼簿","Also copy the image to the clipboard when saving a file"),c.autoCopy,40);

    g = settings_group(pages[2],ST("文字识别","文字辨識","Text recognition"),336,2);
    c.presentation = settings_popup(@[ST("自动","自動","Automatic"),ST("仅复制","僅複製","Copy only"),ST("双栏对照","雙欄對照","Side by side")],[prefs[@"ocr_mode"] integerValue]);
    settings_row(g,0,ST("识别结果","辨識結果","After recognition"),ST("自动模式会为长文本打开对照窗口","自動模式會為長文字開啟對照視窗","Automatic opens a window for longer text"),c.presentation,145);
    c.markdown = settings_switch(![prefs[@"markdown_tables"] isEqual:@NO]);
    settings_row(g,1,ST("表格转 Markdown","表格轉 Markdown","Markdown tables"),ST("自动保留识别出的表格行列结构","自動保留辨識出的表格欄列結構","Preserve rows and columns in recognized tables"),c.markdown,40);
    g = settings_group(pages[2],ST("文本翻译","文字翻譯","Translation"),163,1);
    c.targetLanguage = settings_popup(@[ST("自动","自動","Automatic"),@"简体中文",@"繁體中文",@"English",@"日本語"],[prefs[@"translation_target"] integerValue]);
    settings_row(g,0,ST("目标语言","目標語言","Translate into"),ST("自动模式在中文和英文间切换","自動模式在中文和英文間切換","Automatic switches between Chinese and English"),c.targetLanguage,134);

    NSArray *actions = @[ST("区域截图","區域截圖","Capture area"),ST("全屏截图","全螢幕截圖","Capture screen"),ST("长截图","長截圖","Scrolling capture"),ST("剪贴板贴图","剪貼簿貼圖","Pin clipboard"),ST("截图识字","截圖辨識","Recognize text"),ST("录制 MP4","錄製 MP4","Record MP4"),ST("划词翻译","劃詞翻譯","Translate selection"),ST("暂存架","暫存架","Shelf"),ST("延时截图","延時截圖","Delayed capture"),ST("截图翻译","截圖翻譯","Translate image"),ST("原地替换","原地替換","Replace selection"),
                         ST("录制 GIF","錄製 GIF","Record GIF"),ST("拼图工作室","拼圖工作室","Collage Studio"),ST("截图历史","截圖記錄","Capture history"),ST("设置","設定","Settings")];
    NSArray<NSNumber *> *keys=bloodsnap_saved_keys();
    NSMutableArray *buttons=[NSMutableArray array];
    NSString *hint=ST("点按录入 ⌃ / ⌥ / ⌘ 组合或 F1–F20，Esc 取消，Delete 清除。","點按錄入 ⌃ / ⌥ / ⌘ 組合或 F1–F20，Esc 取消，Delete 清除。","Click to record ⌃ / ⌥ / ⌘ + key or F1–F20. Esc cancels. Delete clears.");
    settings_label(pages[3],hint,NSMakeRect(34,328,484,20),12,NSFontWeightRegular,NSColor.secondaryLabelColor);
    g=settings_box(pages[3],NSMakeRect(30,12,490,308),12,NSColor.controlBackgroundColor).contentView;
    NSScrollView *scroll=[[NSScrollView alloc] initWithFrame:NSInsetRect(g.bounds,4,5)];
    scroll.hasVerticalScroller=YES;
    scroll.drawsBackground=NO;
    [g addSubview:scroll];
    NSView *list=[[NSView alloc] initWithFrame:NSMakeRect(0,0,scroll.contentSize.width,actions.count*37)];
    scroll.documentView=list;
    for (NSUInteger i=0; i<actions.count; i++) {
        CGFloat y=NSHeight(list.bounds)-37*(i+1)+5;
        settings_label(list,actions[i],NSMakeRect(12,y+5,210,19),13,NSFontWeightRegular,NSColor.labelColor);
        BloodSnapKeyButton *key=[[BloodSnapKeyButton alloc] initWithFrame:NSMakeRect(226,y,158,27)];
        key.bezelStyle=NSBezelStyleRounded;
        key.target=key; key.action=@selector(record:);
        key.accessibilityLabel=actions[i]; key.accessibilityHelp=hint;
        NSString *clear=ST("清除","清除","Clear");
        NSButton *remove=win_make_button(clear,[NSString stringWithFormat:@"%@ %@",clear,actions[i]],@selector(clearBinding:),key,NSMakeRect(388,y,68,27));
        key.clearButton=remove;
        key.binding=keys[i].unsignedIntValue;
        [list addSubview:key]; [list addSubview:remove]; [buttons addObject:key];
        if (i) settings_box(list,NSMakeRect(12,y+32,440,0.5),0,NSColor.separatorColor);
    }
    [list scrollPoint:NSMakePoint(0,NSHeight(list.bounds)-scroll.contentSize.height)];
    c.keys=buttons;
    [pages[3] addSubview:win_make_button(ST("恢复默认","回復預設","Reset"),ST("恢复默认快捷键","回復預設快速鍵","Reset shortcuts"),@selector(resetKeys:),c,NSMakeRect(402,358,118,28))];
    NSUserDefaults *d=NSUserDefaults.standardUserDefaults;
    c.folder=[d stringForKey:@"BloodSnapSaveDirectory"] ?: [NSFileManager.defaultManager URLsForDirectory:NSDownloadsDirectory inDomains:NSUserDomainMask].firstObject.path;
    NSButton *folder=win_make_button(c.folder.lastPathComponent,@"Folder",@selector(chooseFolder:),c,NSMakeRect(0,0,140,26));
    folder.toolTip=c.folder;
    g=settings_group(pages[4],ST("翻译与公式识别","翻譯與公式辨識","Translation and formula recognition"),346,5);
    NSMutableArray *engines=[@[ST("Apple 离线","Apple 離線","Apple offline"),ST("自定义模型","自訂模型","Custom model"),ST("并排对照","並排對照","Compare both")] mutableCopy];
    BOOL hasProfiles=[cfg[@"translation_profiles"] isKindOfClass:NSArray.class] && [cfg[@"translation_profiles"] count];
    if (hasProfiles) [engines addObject:ST("配置文件服务","設定檔服務","Config profile")];
    c.engine=settings_popup(engines,[d integerForKey:@"BloodSnap.engine"]);
    settings_row(g,0,ST("翻译服务","翻譯服務","Translator"),ST("自定义服务会收到待翻译文字","自訂服務會收到待翻譯文字","Custom services receive source text"),c.engine,178);
    c.endpoint=[NSTextField textFieldWithString:[d stringForKey:@"BloodSnap.endpoint"] ?: @""];
    c.endpoint.placeholderString=@"https://…/v1/chat/completions";
    settings_row(g,1,ST("模型地址","模型位址","Model URL"),@"OpenAI API · Ollama",c.endpoint,284);
    c.model=[NSTextField textFieldWithString:[d stringForKey:@"BloodSnap.model"] ?: @""];
    settings_row(g,2,ST("模型名称","模型名稱","Model"),ST("公式识别需视觉模型","公式辨識需視覺模型","Vision for formulas"),c.model,284);
    c.password=[[NSSecureTextField alloc] initWithFrame:NSMakeRect(0,0,220,24)];
    c.password.placeholderString=ST("留空保留现有密钥","留空保留現有金鑰","Leave blank to keep current key");
    settings_row(g,3,ST("API 密钥","API 金鑰","API key"),ST("仅存入系统钥匙串","僅存入系統鑰匙圈","Stored in Keychain"),c.password,284);
    c.feed=[NSTextField textFieldWithString:[d stringForKey:@"BloodSnap.releaseFeed"] ?: @""];
    c.feed.placeholderString=@"https://…/releases/latest";
    settings_row(g,4,ST("BloodSnap 发布地址","BloodSnap 發布位址","Release feed"),@"HTTPS · JSON",c.feed,284);
    g=settings_group(pages[5],ST("显示与操作","顯示與操作","Display and controls"),346,5);
    c.appearance=settings_popup(@[ST("经典","經典","Classic"),ST("磨砂","磨砂","Frosted"),ST("液态玻璃","液態玻璃","Liquid Glass")],[d integerForKey:@"BloodSnap.surface"]);
    settings_row(g,0,ST("窗口外观","視窗外觀","Appearance"),ST("其他窗口重新打开后应用","其他視窗重新開啟後套用","Other windows change when reopened"),c.appearance,156);
    c.position=settings_popup(@[ST("居中","置中","Center"),ST("记住位置","記住位置","Remember"),ST("跟随鼠标","跟隨滑鼠","Near cursor")],[d integerForKey:@"BloodSnap.ocrPosition"]);
    settings_row(g,1,ST("识字窗口位置","辨識視窗位置","OCR window"),ST("识别后显示结果的位置","辨識後顯示結果的位置","Where results open"),c.position,156);
    settings_row(g,2,ST("默认保存位置","預設儲存位置","Default save folder"),ST("截图和录屏存到这里，按住 Shift 可另选","截圖和錄影存到這裡，按住 Shift 可另選","Captures and recordings. Shift to choose."),folder,156);
    c.bubble=settings_switch([d boolForKey:@"BloodSnap.bubble"]);
    settings_row(g,3,ST("划词动作条","劃詞動作列","Selection bar"),ST("需要辅助功能权限，忽略密码框","需要輔助使用權限，略過密碼欄","Needs Accessibility. Skips secure fields."),c.bubble,40);
    c.actions=[d stringArrayForKey:@"BloodSnap.actions"] ?: [@"1,2,3,4,5,6,7,8,9,10,11" componentsSeparatedByString:@","];
    NSButton *edit=win_make_button(ST("自定义…","自訂…","Customize…"),@"Actions",@selector(configureActions:),c,NSMakeRect(0,0,156,26));
    settings_row(g,4,ST("划词动作","劃詞動作","Selection actions"),ST("选择显示的动作并调整顺序","選擇顯示的動作並調整順序","Choose actions and their order"),edit,156);
    settings_box(w.contentView,NSMakeRect(190,60,550,0.5),0,NSColor.separatorColor);
    NSString *cancel = ST("取消","取消","Cancel"), *save = ST("保存设置","儲存設定","Save Changes");
    NSButton *cancelButton = win_make_button(cancel,cancel,@selector(cancel:),c,NSMakeRect(484,15,92,30));
    cancelButton.keyEquivalent = @"\e";
    [w.contentView addSubview:cancelButton];
    NSPopUpButton *more=[[NSPopUpButton alloc] initWithFrame:NSMakeRect(218,15,146,30) pullsDown:YES];
    more.accessibilityLabel=ST("偏好管理","偏好管理","Preferences");
    [more addItemWithTitle:more.accessibilityLabel];
    more.menu.autoenablesItems=NO;
    NSArray *commands=@[ST("导入设置…","匯入設定…","Import…"),ST("导出设置…","匯出設定…","Export…"),ST("恢复常用默认值","還原常用預設值","Reset preferences"),ST("本地诊断…","本機診斷…","Diagnostics…")];
    SEL methods[]={@selector(importPreferences:),@selector(exportPreferences:),@selector(resetPortable:),@selector(diagnostics:)};
    for (NSUInteger i=0;i<commands.count;i++) {
        if (i==3) [more.menu addItem:NSMenuItem.separatorItem];
        [more.menu addItemWithTitle:commands[i] action:methods[i] keyEquivalent:@""].target=c;
    }
    [w.contentView addSubview:more];
    NSButton *saveButton = win_make_button(save,save,@selector(onSave:),c,NSMakeRect(578,15,136,30));
    saveButton.keyEquivalent = @"\r";
    w.defaultButtonCell = saveButton.cell;
    [w.contentView addSubview:saveButton];
    c.status = settings_label(w.contentView,ST("✓ 已保存","✓ 已儲存","✓ Saved"),NSMakeRect(376,21,100,18),12,NSFontWeightMedium,NSColor.systemGreenColor);
    c.status.hidden = YES;
    [c selectPage:c.page];
    bloodsnap_surface(w);
    c.saved = c.formValues;
#undef ST
}

static BloodSnapSettingsWindowController *win_build_settings_controller(NSString *langTag, NSString *cfgJson) {
    BloodSnapSettingsWindowController *c = [BloodSnapSettingsWindowController new];
    NSWindow *w = [[BloodSnapSettingsWindow alloc] initWithContentRect:NSMakeRect(200,180,740,492) styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskFullSizeContentView backing:NSBackingStoreBuffered defer:NO];
    w.titleVisibility = NSWindowTitleHidden;
    w.titlebarAppearsTransparent = YES;
    w.movableByWindowBackground = YES;
    w.releasedWhenClosed = NO;
    // Opening Settings again brings an open window to the current Space.
    w.collectionBehavior = NSWindowCollectionBehaviorMoveToActiveSpace;
    w.delegate = c;
    c.window = w;
    c.config = cfgJson;
    settings_build(c,langTag);
    return c;
}

// Same order as the language menu. Used once, before any configuration exists.
int32_t bloodsnap_mac_system_language(void) {
    NSString *first=NSLocale.preferredLanguages.firstObject.lowercaseString ?: @"";
    if (![first hasPrefix:@"zh"]) return 2;
    for (NSString *mark in @[@"hant",@"-tw",@"-hk",@"-mo"]) if ([first containsString:mark]) return 1;
    return 0;
}
