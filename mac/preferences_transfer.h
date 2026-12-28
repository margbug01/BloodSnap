// This file is included in the settings controller implementation. Import edits
// the form only. Saving still goes through the same validation and hotkey checks.
- (NSDictionary *)portableDefaults {
    return @{@"version":@1,@"language":@0,@"format":@0,@"quality":@90,@"autoCopy":@1,@"preview":@1,
             @"markdown":@1,@"presentation":@0,@"targetLanguage":@0,@"appearance":@0,@"position":@0,
             @"shortcuts":bloodsnap_default_keys()};
}
- (NSDictionary *)portableValues {
    NSMutableDictionary *values=self.portableDefaults.mutableCopy;
    for (NSString *key in self.portableDefaults) {
        if ([key isEqual:@"version"] || [key isEqual:@"shortcuts"]) continue;
        NSControl *control=[self valueForKey:key];
        values[key]=[control isKindOfClass:NSPopUpButton.class] ? @([(NSPopUpButton *)control indexOfSelectedItem]) : @(control.integerValue);
    }
    values[@"shortcuts"]=[self.keys valueForKey:@"binding"];
    return values;
}
- (BOOL)applyPortable:(NSDictionary *)values {
    NSDictionary *schema=self.portableDefaults;
    if (![values isKindOfClass:NSDictionary.class] || values.count!=schema.count || ![values[@"version"] isEqual:@1]) return NO;
    NSArray *keys=values[@"shortcuts"];
    if (![keys isKindOfClass:NSArray.class] || keys.count!=self.keys.count) return NO;
    for (NSNumber *n in keys) {
        if (![n isKindOfClass:NSNumber.class] || n.doubleValue!=n.unsignedIntValue) return NO;
        unsigned k=n.unsignedIntValue;
        if ((k&~(255u|optionKey|shiftKey|cmdKey|controlKey)) || !(k&(cmdKey|controlKey|optionKey)) || !bloodsnap_key_name(k&255)) return NO;
    }
    if ([NSSet setWithArray:keys].count!=keys.count) return NO;
    for (NSString *key in schema) {
        if ([key isEqual:@"version"] || [key isEqual:@"shortcuts"]) continue;
        NSNumber *number=values[key];
        if (![number isKindOfClass:NSNumber.class] || number.doubleValue!=number.integerValue) return NO;
        NSControl *control=[self valueForKey:key];
        NSInteger max=control==self.quality ? 100 : [control isKindOfClass:NSPopUpButton.class] ? [(NSPopUpButton *)control numberOfItems]-1 : 1;
        if (number.integerValue<(control==self.quality ? 50 : 0) || number.integerValue>max) return NO;
    }
    for (NSString *key in schema) {
        if ([key isEqual:@"version"] || [key isEqual:@"shortcuts"]) continue;
        NSControl *control=[self valueForKey:key];
        if ([control isKindOfClass:NSPopUpButton.class]) [(NSPopUpButton *)control selectItemAtIndex:[values[key] integerValue]];
        else control.integerValue=[values[key] integerValue];
    }
    for (NSUInteger i=0;i<keys.count;i++) self.keys[i].binding=[keys[i] unsignedIntValue];
    [self updateQuality:nil];
    return YES;
}
- (void)importPreferences:(id)sender {
    NSOpenPanel *panel=NSOpenPanel.openPanel;
    panel.allowedContentTypes=@[UTTypeJSON];
    panel.message=bloodsnap_ui(@"导入后点保存设置生效。服务、密钥与权限保持不变。",@"匯入後儲存設定才會生效。服務、金鑰與權限保持不變。",@"Review and save to apply. Services, keys and permissions stay unchanged.");
    [panel beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse response){
        if (response!=NSModalResponseOK) return;
        NSFileHandle *handle=[NSFileHandle fileHandleForReadingFromURL:panel.URL error:nil];
        NSData *data=[handle readDataUpToLength:65537 error:nil];
        [handle closeAndReturnError:nil];
        if (!data.length || data.length>65536 || ![self applyPortable:[NSJSONSerialization JSONObjectWithData:data options:0 error:nil]])
            [self warn:bloodsnap_ui(@"无法导入，请检查设置文件及版本",@"無法匯入，請檢查設定檔與版本",@"Invalid or incompatible settings file")];
    }];
}
- (void)exportPreferences:(id)sender {
    NSSavePanel *panel=NSSavePanel.savePanel;
    panel.allowedContentTypes=@[UTTypeJSON]; panel.nameFieldStringValue=@"BloodSnap.json";
    panel.message=bloodsnap_ui(@"仅导出外观、截图、识字、语言和快捷键偏好",@"僅匯出外觀、截圖、辨識、語言和快捷鍵偏好",@"Includes appearance, capture, OCR, language and shortcut preferences only");
    [panel beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse response){
        if (response!=NSModalResponseOK) return;
        NSData *data=[NSJSONSerialization dataWithJSONObject:self.portableValues options:NSJSONWritingPrettyPrinted|NSJSONWritingSortedKeys error:nil];
        if (![data writeToURL:panel.URL options:NSDataWritingAtomic error:nil]) [self warn:bloodsnap_ui(@"导出失败",@"匯出失敗",@"Export failed")];
    }];
}
- (void)resetPortable:(id)sender { [self applyPortable:self.portableDefaults]; }
- (void)diagnostics:(id)sender {
    // Explicit allowlist. Never read user documents, local paths, crash contents or text.
    NSUInteger crashes=0;
    NSURL *library=[NSFileManager.defaultManager URLsForDirectory:NSLibraryDirectory inDomains:NSUserDomainMask].firstObject;
    NSURL *reports=[library URLByAppendingPathComponent:@"Logs/DiagnosticReports"];
    for (NSURL *file in [NSFileManager.defaultManager contentsOfDirectoryAtURL:reports includingPropertiesForKeys:nil options:0 error:nil]) {
        if ([file.lastPathComponent hasPrefix:@"BloodSnap-"] && [file.pathExtension isEqual:@"ips"]) crashes++;
    }
    NSString *report=[NSString stringWithFormat:@"BloodSnap %@\n%@\n%@   %lu\n%@   %lu\n%@   %@",[NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"] ?: @"dev",NSProcessInfo.processInfo.operatingSystemVersionString,bloodsnap_ui(@"窗口数",@"視窗數",@"Windows"),(unsigned long)NSApp.windows.count,bloodsnap_ui(@"本机崩溃报告数",@"本機當機報告數",@"Local crash report count"),(unsigned long)crashes,bloodsnap_ui(@"屏幕录制",@"螢幕錄製",@"Screen recording"),CGPreflightScreenCaptureAccess()?bloodsnap_ui(@"已授权",@"已授權",@"Allowed"):bloodsnap_ui(@"未授权",@"未授權",@"Unavailable")];
    NSAlert *alert=[NSAlert new];
    alert.messageText=bloodsnap_ui(@"本地诊断",@"本機診斷",@"Local diagnostics"); alert.informativeText=report;
    [alert addButtonWithTitle:bloodsnap_ui(@"完成",@"完成",@"Done")];
    [alert addButtonWithTitle:bloodsnap_ui(@"复制报告",@"複製報告",@"Copy report")];
    [alert beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse response){
        if (response!=NSAlertSecondButtonReturn) return;
        [NSPasteboard.generalPasteboard clearContents]; [NSPasteboard.generalPasteboard setString:report forType:NSPasteboardTypeString];
    }];
}
