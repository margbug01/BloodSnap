// Window-local choices never change the user's saved translation defaults.
typedef NS_ENUM(NSInteger, BloodSnapEngine) { BloodSnapApple, BloodSnapModel, BloodSnapCompare, BloodSnapProfile };
typedef NS_ENUM(NSInteger, BloodSnapTranslationState) { BloodSnapReady, BloodSnapRunning, BloodSnapStopped, BloodSnapFailed, BloodSnapDone };
static NSArray<NSString *> *workspace_languages(void) {
    return @[@"auto",@"zh-Hans",@"zh-Hant",@"en",@"ja",@"ko",@"fr",@"de",@"es"];
}
@class BloodSnapTextWorkspace;
static void workspace_stop(BloodSnapTextWorkspace *root);
static BOOL workspace_services_requested;
@interface BloodSnapTextWorkspace : NSView <NSTextViewDelegate>
@property(nonatomic,strong) BloodSnapLiveTextImageView *preview;
@property(nonatomic,strong) NSScrollView *source, *result, *other;
@property(nonatomic,strong) NSTextField *imageTitle, *sourceTitle, *resultTitle, *otherTitle, *status;
@property(nonatomic,strong) NSButton *sourceCopy, *translate, *speak, *resultCopy, *collapse, *settings, *swap, *otherCopy, *otherSpeak;
@property(nonatomic,strong) NSArray<NSButton *> *tools;
@property(nonatomic,strong) NSPopUpButton *engine, *from, *to;
@property(nonatomic) BOOL showingResult, comparing;
@property(nonatomic) BloodSnapTranslationState state;
- (void)showResult:(BOOL)show compare:(BOOL)compare;
- (void)display:(NSString *)text secondary:(BOOL)secondary valid:(BOOL)valid;
- (NSString *)sourceCode;
- (NSString *)targetCode;
@end

static NSTextField *workspace_label(NSView *root, NSString *text) {
    NSTextField *label=[NSTextField labelWithString:text];
    label.font=[NSFont systemFontOfSize:13 weight:NSFontWeightSemibold];
    label.accessibilityLabel=text;
    label.lineBreakMode=NSLineBreakByTruncatingTail;
    [root addSubview:label];
    return label;
}
static NSButton *workspace_icon(NSView *root, NSString *symbol, NSString *title, id owner, SEL action) {
    NSButton *b=win_make_button(@"",title,action,owner,NSZeroRect);
    b.image=[NSImage imageWithSystemSymbolName:symbol accessibilityDescription:title];
    b.imagePosition=NSImageOnly;
    b.bordered=NO; b.showsBorderOnlyWhileMouseInside=YES;
    b.contentTintColor=NSColor.systemBlueColor;
    b.toolTip=title;
    [root addSubview:b];
    return b;
}
static NSPopUpButton *workspace_picker(NSView *root, NSString *label, NSArray *titles, NSInteger index) {
    NSPopUpButton *b=[[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    [b addItemsWithTitles:titles];
    [b selectItemAtIndex:index>=0 && index<(NSInteger)titles.count ? index : 0];
    b.accessibilityLabel=b.toolTip=label;
    b.font=[NSFont systemFontOfSize:12 weight:NSFontWeightMedium];
    b.target=root; b.action=@selector(optionsChanged:);
    [root addSubview:b];
    return b;
}
@interface BloodSnapWorkspaceCard : NSScrollView
@property(nonatomic,strong) NSColor *accent;
@end
@implementation BloodSnapWorkspaceCard
- (void)drawRect:(NSRect)dirtyRect {
    NSBezierPath *card=[NSBezierPath bezierPathWithRoundedRect:NSInsetRect(self.bounds,.5,.5) xRadius:12 yRadius:12];
    [NSColor.textBackgroundColor setFill]; [card fill];
    [[self.accent colorWithAlphaComponent:.045] setFill]; [card fill];
    BOOL contrast=NSWorkspace.sharedWorkspace.accessibilityDisplayShouldIncreaseContrast;
    [[(self.accent ?: NSColor.labelColor) colorWithAlphaComponent:contrast ? .72 : .19] setStroke]; [card stroke];
    [super drawRect:dirtyRect];
}
@end
@interface BloodSnapTranslationButton : NSButton
@end
@implementation BloodSnapTranslationButton
- (void)drawRect:(NSRect)dirtyRect {
    NSBezierPath *path=[NSBezierPath bezierPathWithRoundedRect:self.bounds xRadius:14 yRadius:14];
    [[self.bezelColor colorWithAlphaComponent:self.highlighted ? .75 : 1] setFill]; [path fill];
    NSDictionary *attrs=@{NSFontAttributeName:self.font,NSForegroundColorAttributeName:NSColor.whiteColor};
    NSSize size=[self.title sizeWithAttributes:attrs];
    [self.title drawAtPoint:NSMakePoint(round(NSMidX(self.bounds)-size.width/2),round(NSMidY(self.bounds)-size.height/2)) withAttributes:attrs];
}
@end
static NSScrollView *workspace_editor(NSView *root, NSString *title, NSString *value, BOOL editable) {
    NSScrollView *scroll=[[BloodSnapWorkspaceCard alloc] initWithFrame:NSMakeRect(0,0,320,160)];
    scroll.hasVerticalScroller=YES;
    scroll.autohidesScrollers=YES;
    scroll.drawsBackground=NO;
    scroll.wantsLayer=YES;
    scroll.layer.cornerRadius=12;
    scroll.layer.masksToBounds=YES;
    NSTextView *field=[[NSTextView alloc] initWithFrame:scroll.contentView.bounds];
    field.drawsBackground=NO;
    field.richText=NO;
    field.editable=editable;
    field.selectable=YES;
    field.allowsUndo=editable;
    field.font=[NSFont systemFontOfSize:15];
    field.textContainerInset=NSMakeSize(10,12);
    field.accessibilityLabel=title;
    field.minSize=NSZeroSize;
    field.maxSize=NSMakeSize(CGFLOAT_MAX,CGFLOAT_MAX);
    field.verticallyResizable=YES;
    field.horizontallyResizable=NO;
    field.autoresizingMask=NSViewWidthSizable;
    field.textContainer.containerSize=NSMakeSize(NSWidth(field.bounds),CGFLOAT_MAX);
    field.textContainer.widthTracksTextView=YES;
    field.string=value ?: @"";
    scroll.documentView=field;
    [root addSubview:scroll];
    return scroll;
}
@implementation BloodSnapTextWorkspace
- (NSString *)sourceCode { return workspace_languages()[self.from.indexOfSelectedItem]; }
- (NSString *)detectedCode {
    return [NLLanguageRecognizer dominantLanguageForString:[(NSTextView *)self.source.documentView string]] ?: @"en";
}
- (NSString *)targetCode {
    if (self.to.indexOfSelectedItem) return workspace_languages()[self.to.indexOfSelectedItem];
    NSString *from=self.from.indexOfSelectedItem ? self.sourceCode : self.detectedCode;
    return [from hasPrefix:@"zh"] ? @"en" : @"zh-Hans";
}
- (void)swapLanguages:(id)sender {
    NSString *from=self.from.indexOfSelectedItem ? self.sourceCode : self.detectedCode;
    NSUInteger index=[workspace_languages() indexOfObject:from];
    if (index==NSNotFound) {
        self.status.stringValue=bloodsnap_ui(@"请先选择原文语言",@"請先選擇原文語言",@"Choose a source language first"); return;
    }
    [self.from selectItemAtIndex:[workspace_languages() indexOfObject:self.targetCode]];
    [self.to selectItemAtIndex:index];
    [self optionsChanged:sender];
}
- (void)optionsChanged:(id)sender {
    if (self.state==BloodSnapRunning) workspace_stop(self);
    [self display:@"" secondary:NO valid:NO];
    [self display:@"" secondary:YES valid:NO];
    [self showResult:self.showingResult compare:self.engine.indexOfSelectedItem==BloodSnapCompare];
    self.state=BloodSnapReady;
}
- (void)textDidChange:(NSNotification *)notification {
    [self.preview mapText];
    if (self.state!=BloodSnapReady || self.resultCopy.enabled) [self optionsChanged:nil];
}
- (void)textViewDidChangeSelection:(NSNotification *)notification { self.preview.needsDisplay=YES; }
- (void)setState:(BloodSnapTranslationState)state {
    _state=state;
    BOOL local=self.engine.indexOfSelectedItem==BloodSnapApple;
    NSString *ready=local ? bloodsnap_ui(@"本机翻译 · 首次使用可能需要下载语言包",@"本機翻譯 · 首次使用可能需要下載語言套件",@"On device · First use may require a language download") : bloodsnap_ui(@"翻译时会将原文发送给所选服务",@"翻譯時會將原文傳送給所選服務",@"Translating sends the source text to the selected service");
    _status.stringValue=@[ready,bloodsnap_ui(@"正在翻译…",@"翻譯中…",@"Translating…"),bloodsnap_ui(@"已停止",@"已停止",@"Stopped"),bloodsnap_ui(@"翻译未完成，请查看译文栏",@"翻譯未完成，請查看譯文欄",@"Check the result for details"),bloodsnap_ui(@"翻译完成",@"翻譯完成",@"Done")][state];
    _status.toolTip=_status.stringValue;
    _status.textColor=state==BloodSnapFailed ? NSColor.systemRedColor : NSColor.secondaryLabelColor;
    NSString *retry=bloodsnap_ui(@"重试",@"重試",@"Retry");
    _translate.title=@[bloodsnap_ui(@"翻译",@"翻譯",@"Translate"),bloodsnap_ui(@"停止",@"停止",@"Stop"),retry,retry,bloodsnap_ui(@"重新翻译",@"重新翻譯",@"Retranslate")][state];
    _translate.toolTip=[_translate.title stringByAppendingString:@"  ⌘↩"];
    _translate.accessibilityLabel=_translate.title;
    _translate.bezelColor=state==BloodSnapRunning ? NSColor.systemRedColor : NSColor.systemBlueColor;
}
- (void)display:(NSString *)text secondary:(BOOL)secondary valid:(BOOL)valid {
    NSTextView *field=(secondary ? self.other : self.result).documentView;
    field.string=text ?: @"";
    field.textColor=valid ? NSColor.textColor : NSColor.secondaryLabelColor;
    [field scrollRangeToVisible:NSMakeRange(0,0)];
    if (secondary) self.otherCopy.enabled=self.otherSpeak.enabled=valid;
    else self.resultCopy.enabled=self.speak.enabled=valid;
}
- (void)showResult:(BOOL)show compare:(BOOL)compare {
    _showingResult=show;
    _comparing=compare;
    _resultTitle.stringValue=compare ? @"Apple" : bloodsnap_ui(@"译文",@"譯文",@"Translation");
    _resultTitle.accessibilityLabel=_resultTitle.stringValue;
    _resultTitle.hidden=_result.hidden=_resultCopy.hidden=_speak.hidden=_collapse.hidden=!show;
    self.needsDisplay=YES;
    _otherTitle.hidden=_other.hidden=_otherCopy.hidden=_otherSpeak.hidden=!show || !compare;
    self.needsLayout=YES;
    [self layoutSubtreeIfNeeded];
}
- (void)imageTool:(NSButton *)sender {
    switch (sender.tag) {
        case 0: self.preview.hideBoxes=sender.state==NSControlStateValueOn; break;
        case 1: self.preview.handTool=sender.state==NSControlStateValueOn; break;
        default: [self.preview zoomBy:sender.tag==2 ? 1/1.5 : sender.tag==3 ? 0 : 1.5 at:NSMakePoint(NSMidX(_preview.bounds),NSMidY(_preview.bounds))]; break;
    }
    self.preview.needsDisplay=YES;
}
- (void)openServices:(id)sender {
    workspace_services_requested=YES;
    bloodsnap_mac_event_push(BLOODSNAP_EVENT_MENU_SETTINGS,4,0,0,0,0,0);
}
- (void)copySource:(id)sender {
    NSString *text=[(NSTextView *)self.source.documentView string];
    if (!text.length) return;
    NSPasteboard *board=NSPasteboard.generalPasteboard;
    [board clearContents]; [board setString:text forType:NSPasteboardTypeString];
}
- (void)drawRect:(NSRect)dirty {
    [NSColor.windowBackgroundColor setFill]; NSRectFill(dirty);
    [[NSColor.controlBackgroundColor colorWithAlphaComponent:.55] setFill]; NSRectFill(NSMakeRect(0,0,NSWidth(self.bounds),44));
    [NSColor.separatorColor setFill]; NSRectFill(NSMakeRect(0,44,NSWidth(self.bounds),.5));
    NSArray *titles=@[_sourceTitle,_resultTitle,_otherTitle,_imageTitle ?: NSNull.null];
    NSArray *accents=@[NSColor.systemBlueColor,NSColor.systemTealColor,NSColor.systemIndigoColor,NSColor.systemOrangeColor];
    for (NSUInteger i=0;i<titles.count;i++) {
        if (titles[i]==NSNull.null) continue;
        NSTextField *label=titles[i];
        if (label.hidden) continue;
        [accents[i] setFill];
        [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(NSMinX(label.frame)-10,NSMidY(label.frame)-6,4,13) xRadius:2 yRadius:2] fill];
    }
}
- (void)layout {
    [super layout];
    self.needsDisplay=YES;
    CGFloat width=NSWidth(self.bounds),height=NSHeight(self.bounds);
    CGFloat left=_preview ? floor((width-48)*(_showingResult ? .42 : .5)) : 0;
    CGFloat x=_preview ? left+32 : 16, w=width-x-16;
    CGFloat top=height-44, bottom=76;
    if (_preview) {
        _preview.frame=NSMakeRect(16,bottom,left,top-bottom);
        _imageTitle.frame=NSMakeRect(28,top+9,left-166,20);
        for (NSButton *b in _tools) b.frame=NSMakeRect(left+16-30*(5-b.tag),top+7,28,26);
    }
    _sourceTitle.frame=NSMakeRect(x+12,top+9,w-80,20);
    _sourceCopy.frame=NSMakeRect(width-46,top+7,28,26);
    _collapse.frame=NSMakeRect(width-78,top+7,28,26);
    CGFloat split=bottom+floor((top-bottom-40)*.55);
    CGFloat start=_showingResult ? split+40 : bottom;
    _source.frame=NSMakeRect(x,start,w,MAX(1,top-start));
    CGFloat rw=_comparing ? floor((w-12)/2) : w;
    _resultTitle.frame=NSMakeRect(x+12,split+9,rw-74,20);
    _result.frame=NSMakeRect(x,bottom,rw,split-bottom);
    _resultCopy.frame=NSMakeRect(x+rw-30,split+6,28,26);
    _speak.frame=NSMakeRect(x+rw-60,split+6,28,26);
    _otherTitle.frame=NSMakeRect(x+rw+24,split+9,MAX(60,w-rw-86),20);
    _other.frame=NSMakeRect(x+rw+12,bottom,MAX(1,w-rw-12),split-bottom);
    _otherCopy.frame=NSMakeRect(width-46,split+6,28,26);
    _otherSpeak.frame=NSMakeRect(width-76,split+6,28,26);
    _status.frame=NSMakeRect(18,47,width-36,18);
    _engine.frame=NSMakeRect(14,12,138,28);
    CGFloat lang=MIN(158,floor((width-374)/2));
    _from.frame=NSMakeRect(162,12,lang,28);
    _swap.frame=NSMakeRect(164+lang,12,30,28);
    _to.frame=NSMakeRect(196+lang,12,lang,28);
    _settings.frame=NSMakeRect(width-174,12,30,28);
    _translate.frame=NSMakeRect(width-136,11,122,30);
}
@end

static BloodSnapTextWorkspace *workspace_create(NSWindow *window, BloodSnapLiveTextImageView *image, NSString *text, NSString *translation, id owner, NSString *action) {
    BloodSnapTextWorkspace *root=[[BloodSnapTextWorkspace alloc] initWithFrame:window.contentView.bounds];
    window.contentView=root;
    window.backgroundColor=NSColor.windowBackgroundColor;
    window.contentMinSize=image ? NSMakeSize(720,420) : NSMakeSize(650,390);
    root.preview=image;
    if (image) {
        image.wantsLayer=YES;
        image.layer.cornerRadius=12;
        image.layer.masksToBounds=YES;
        image.layerContentsRedrawPolicy=NSViewLayerContentsRedrawDuringViewResize;
        [root addSubview:image];
        root.imageTitle=workspace_label(root,bloodsnap_ui(@"原图",@"原圖",@"Image"));
        NSArray *icons=@[@"viewfinder",@"hand.raised",@"minus.magnifyingglass",@"arrow.down.right.and.arrow.up.left",@"plus.magnifyingglass"];
        NSArray *labels=@[bloodsnap_ui(@"隐藏识别框",@"隱藏辨識框",@"Hide outlines"),bloodsnap_ui(@"拖动原图",@"拖動原圖",@"Pan image"),bloodsnap_ui(@"缩小",@"縮小",@"Zoom out"),bloodsnap_ui(@"适合窗口",@"適合視窗",@"Fit image"),bloodsnap_ui(@"放大",@"放大",@"Zoom in")];
        NSMutableArray *tools=[NSMutableArray array];
        for (NSInteger i=0;i<5;i++) {
            NSButton *button=workspace_icon(root,icons[i],labels[i],root,@selector(imageTool:));
            button.tag=i;
            if (i<2) [button setButtonType:NSButtonTypePushOnPushOff];
            [tools addObject:button];
        }
        root.tools=tools;
        root.collapse=workspace_icon(root,@"chevron.up.circle",bloodsnap_ui(@"收起译文",@"收起譯文",@"Hide result"),owner,@selector(collapse:));
    }
    root.sourceTitle=workspace_label(root,image ? bloodsnap_ui(@"识别文字",@"辨識文字",@"Recognized text") : bloodsnap_ui(@"原文",@"原文",@"Source"));
    root.source=workspace_editor(root,root.sourceTitle.stringValue,text,YES);
    NSTextView *editor=root.source.documentView;
    editor.delegate=root;
    image.editor=editor;
    root.sourceCopy=workspace_icon(root,@"doc.on.doc",bloodsnap_ui(@"复制原文",@"複製原文",@"Copy source"),image ? owner : root,image ? @selector(onCopy:) : @selector(copySource:));
    root.resultTitle=workspace_label(root,bloodsnap_ui(@"译文",@"譯文",@"Translation"));
    root.otherTitle=workspace_label(root,bloodsnap_ui(@"模型",@"模型",@"Model"));
    root.result=workspace_editor(root,root.resultTitle.stringValue,translation,NO);
    root.other=workspace_editor(root,root.otherTitle.stringValue,@"",NO);
    ((BloodSnapWorkspaceCard *)root.result).accent=NSColor.systemTealColor;
    ((BloodSnapWorkspaceCard *)root.other).accent=NSColor.systemIndigoColor;
    root.status=workspace_label(root,@"");
    root.status.font=[NSFont systemFontOfSize:12];
    root.status.accessibilityLabel=bloodsnap_ui(@"翻译状态",@"翻譯狀態",@"Translation status");
    root.translate=[[BloodSnapTranslationButton alloc] initWithFrame:NSZeroRect];
    root.translate.title=action;
    root.translate.target=owner; root.translate.action=@selector(onTranslate:);
    root.translate.font=[NSFont systemFontOfSize:13 weight:NSFontWeightSemibold];
    root.translate.keyEquivalent=@"\r";
    root.translate.keyEquivalentModifierMask=NSEventModifierFlagCommand;
    [root addSubview:root.translate];
    root.speak=workspace_icon(root,@"speaker.wave.2",bloodsnap_ui(@"朗读译文",@"朗讀譯文",@"Speak translation"),owner,@selector(onSpeak:));
    root.resultCopy=workspace_icon(root,@"doc.on.doc",bloodsnap_ui(@"复制译文",@"複製譯文",@"Copy translation"),owner,@selector(onCopyResult:));
    root.otherSpeak=workspace_icon(root,@"speaker.wave.2",bloodsnap_ui(@"朗读模型译文",@"朗讀模型譯文",@"Speak model translation"),owner,@selector(onSpeak:));
    root.otherCopy=workspace_icon(root,@"doc.on.doc",bloodsnap_ui(@"复制模型译文",@"複製模型譯文",@"Copy model translation"),owner,@selector(onCopyResult:));
    root.settings=workspace_icon(root,@"gearshape",bloodsnap_ui(@"模型与服务…",@"模型與服務…",@"Services…"),root,@selector(openServices:));
    NSUserDefaults *d=NSUserDefaults.standardUserDefaults;
    NSArray *engines=@[bloodsnap_ui(@"Apple 本机",@"Apple 本機",@"Apple offline"),bloodsnap_ui(@"自定义模型",@"自訂模型",@"Custom model"),bloodsnap_ui(@"双引擎对照",@"雙引擎對照",@"Compare both"),bloodsnap_ui(@"配置文件服务",@"設定檔服務",@"Config profile")];
    root.engine=workspace_picker(root,bloodsnap_ui(@"翻译引擎",@"翻譯引擎",@"Engine"),engines,[d integerForKey:@"BloodSnap.engine"]);
    NSArray *languages=[bloodsnap_ui(@"自动 简体中文 繁体中文 英语 日语 韩语 法语 德语 西班牙语",@"自動 簡體中文 繁體中文 英語 日語 韓語 法語 德語 西班牙語",@"Auto Simplified Traditional English Japanese Korean French German Spanish") componentsSeparatedByString:@" "];
    root.from=workspace_picker(root,bloodsnap_ui(@"原文语言",@"原文語言",@"Source language"),languages,0);
    root.to=workspace_picker(root,bloodsnap_ui(@"目标语言",@"目標語言",@"Target language"),languages,[d integerForKey:@"BloodSnap.target"]);
    root.swap=workspace_icon(root,@"arrow.left.arrow.right",bloodsnap_ui(@"交换语言",@"交換語言",@"Swap languages"),root,@selector(swapLanguages:));
    [root display:translation secondary:NO valid:translation.length>0];
    [root display:@"" secondary:YES valid:NO];
    root.state=translation.length ? BloodSnapDone : BloodSnapReady;
    [root showResult:!image compare:NO];
    return root;
}
