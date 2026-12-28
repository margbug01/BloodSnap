// Included in BloodSnapOverlayView.
static NSURL *bloodsnap_save_directory(void) {
    NSString *path=[NSUserDefaults.standardUserDefaults stringForKey:@"BloodSnapSaveDirectory"];
    if (path.isAbsolutePath) return [NSURL fileURLWithPath:path isDirectory:YES];
    return [NSFileManager.defaultManager URLsForDirectory:NSDownloadsDirectory inDomains:NSUserDomainMask].firstObject;
}

- (void)chooseSaveFolder:(NSMenuItem *)item {
    NSURL *folder=item.representedObject;
    if (!folder) {
        NSOpenPanel *panel=[NSOpenPanel openPanel];
        panel.canChooseFiles=NO;
        panel.canChooseDirectories=YES;
        panel.canCreateDirectories=YES;
        panel.directoryURL=bloodsnap_save_directory();
        panel.level=self.window.level+1;
        if ([panel runModal]!=NSModalResponseOK || !_backdropImage) return;
        folder=panel.URL;
    }
    if (!folder.isFileURL) return;
    if (item.tag==1) {
        [NSUserDefaults.standardUserDefaults setObject:folder.path forKey:@"BloodSnapSaveDirectory"];
        [self showRedactionStatus:[bloodsnap_ui(@"默认目录已切换到 ",@"預設目錄已切換至 ",@"Default folder changed to ") stringByAppendingString:folder.lastPathComponent]];
    } else {
        _quickSave=YES;
        _saveFolder=folder;
        [self finishWithEventKind:BLOODSNAP_EVENT_OVERLAY_SAVE];
    }
}

- (void)saveAs:(__unused id)sender {
    _quickSave=NO;
    [self finishWithEventKind:BLOODSNAP_EVENT_OVERLAY_SAVE];
}

- (NSMenu *)saveMenu {
    NSMenu *menu=[NSMenu new];
    NSMenu *defaults=[NSMenu new];
    NSURL *current=bloodsnap_save_directory();
    NSMutableOrderedSet *folders=[NSMutableOrderedSet orderedSetWithObject:current];
    for (NSNumber *key in @[@(NSDownloadsDirectory),@(NSDesktopDirectory),@(NSDocumentDirectory),@(NSPicturesDirectory)]) {
        NSURL *url=[NSFileManager.defaultManager URLsForDirectory:key.unsignedIntegerValue inDomains:NSUserDomainMask].firstObject;
        if (url) [folders addObject:url];
    }
    for (NSMenu *list in @[menu,defaults]) {
        for (NSURL *folder in folders) {
            NSString *name=[NSFileManager.defaultManager displayNameAtPath:folder.path];
            NSMenuItem *item=[list addItemWithTitle:name action:@selector(chooseSaveFolder:) keyEquivalent:@""];
            item.toolTip=folder.path;
            item.target=self;
            item.representedObject=folder;
            item.tag=list==defaults;
            item.state=[folder.path isEqual:current.path]?NSControlStateValueOn:NSControlStateValueOff;
        }
        NSMenuItem *other=[list addItemWithTitle:bloodsnap_ui(@"其他目录…",@"其他目錄…",@"Other folder…") action:@selector(chooseSaveFolder:) keyEquivalent:@""];
        other.target=self;
        other.tag=list==defaults;
    }
    [menu addItem:NSMenuItem.separatorItem];
    [menu addItemWithTitle:bloodsnap_ui(@"设置默认目录",@"設定預設目錄",@"Set default folder") action:NULL keyEquivalent:@""].submenu=defaults;
    [menu addItemWithTitle:bloodsnap_ui(@"另存为…",@"另存為…",@"Save as…") action:@selector(saveAs:) keyEquivalent:@"s"].target=self;
    return menu;
}
