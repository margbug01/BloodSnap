#pragma once
#import "recording_ink.h"
#import "overlay_symbols.h"
#import "../ui/bloodui_layout.h"

// The capture filter excludes the frame and the control panel. Ink is a separate
// window so ScreenCaptureKit can include it without compositing every frame.
static const CGFloat recBarHeight = BSUI_BUTTON + 2 * BSUI_PAD, recButton = BSUI_BUTTON, recGrip = BSUI_GRIP;
static NSColor *recBlue(void) { return [NSColor colorWithSRGBRed:.20 green:.53 blue:1 alpha:1]; }
static NSColor *recRed(void) { return [NSColor colorWithSRGBRed:1 green:.29 blue:.27 alpha:1]; }

@interface BloodSnapRecBorderView : NSView
@end
@implementation BloodSnapRecBorderView
- (void)drawRect:(NSRect)dirty {
    NSRectFillUsingOperation(dirty,NSCompositingOperationClear);
    [recBlue() setStroke];
    NSBezierPath *frame=[NSBezierPath bezierPathWithRect:NSInsetRect(self.bounds,1.5,1.5)];
    frame.lineWidth=3;
    [frame stroke];
}
@end

@interface BloodSnapRecPanel : NSPanel
@end
@implementation BloodSnapRecPanel
- (BOOL)canBecomeKeyWindow { return YES; }
@end

static NSPoint rec_clamp_origin(NSPoint p, NSSize size, NSRect area) {
    return NSMakePoint(MAX(NSMinX(area),MIN(round(p.x),NSMaxX(area)-size.width)),
                       MAX(NSMinY(area),MIN(round(p.y),NSMaxY(area)-size.height)));
}

static NSPoint rec_bar_origin(NSRect region, NSSize size, NSRect visible) {
    CGFloat y = NSMinY(region)-size.height-8;
    if (y < NSMinY(visible)) {
        y = NSMaxY(region)+8;
        if (y+size.height > NSMaxY(visible)) y = NSMinY(visible)+8;
    }
    return rec_clamp_origin(NSMakePoint(NSMaxX(region)-size.width,y),size,visible);
}

@interface BloodSnapRecBar : NSView
@property NSPoint dragOffset;
@property BOOL moved;
@property(nonatomic,strong) NSArray<NSValue *> *dividers;
@end
@implementation BloodSnapRecBar
- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent *)event { (void)event; return YES; }
- (void)mouseDown:(NSEvent *)event { _dragOffset=event.locationInWindow; }
- (void)mouseDragged:(NSEvent *)event {
    (void)event;
    NSPoint p=NSEvent.mouseLocation;
    p.x-=_dragOffset.x; p.y-=_dragOffset.y;
    [self.window setFrameOrigin:rec_clamp_origin(p,self.window.frame.size,self.window.screen.visibleFrame)];
    _moved=YES;
}
- (void)resetCursorRects { [self addCursorRect:NSMakeRect(0,0,recGrip,NSHeight(self.bounds)) cursor:NSCursor.openHandCursor]; }
- (void)drawRect:(NSRect)dirty {
    NSRectFillUsingOperation(dirty,NSCompositingOperationClear);
    NSBezierPath *body=[NSBezierPath bezierPathWithRoundedRect:NSInsetRect(self.bounds,.5,.5) xRadius:BSUI_RADIUS yRadius:BSUI_RADIUS];
    [[NSColor colorWithSRGBRed:.098 green:.098 blue:.11 alpha:1] setFill]; [body fill];
    [[NSColor colorWithWhite:1 alpha:.12] setStroke]; [body stroke];
    [[NSColor colorWithWhite:1 alpha:.24] setFill];
    for (int x=9;x<=14;x+=5) for (int y=18;y<=28;y+=5)
        [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(x-1,y,2,2)] fill];
    [[NSColor colorWithWhite:1 alpha:.12] setFill];
    for (NSValue *line in _dividers) NSRectFillUsingOperation(line.rectValue,NSCompositingOperationSourceOver);
}
@end

@interface BloodSnapRecButton : NSButton
@property(nonatomic,copy) NSString *symbol;
@property(nonatomic,strong) NSColor *inkColor;
@property BOOL hovered, selected;
@end
@implementation BloodSnapRecButton
- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent *)event { (void)event; return YES; }
- (instancetype)initWithFrame:(NSRect)frame {
    if ((self=[super initWithFrame:frame])) {
        self.bordered=NO;
        self.title=@"";
        self.focusRingType=NSFocusRingTypeNone;
        [self addTrackingArea:[[NSTrackingArea alloc] initWithRect:NSZeroRect options:NSTrackingInVisibleRect|NSTrackingActiveAlways|NSTrackingMouseEnteredAndExited owner:self userInfo:nil]];
    }
    return self;
}
- (void)mouseEntered:(NSEvent *)event { (void)event; _hovered=YES; self.needsDisplay=YES; }
- (void)mouseExited:(NSEvent *)event { (void)event; _hovered=NO; self.needsDisplay=YES; }
- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    NSRect b=self.bounds;
    if (_selected || (self.enabled && (_hovered || self.highlighted))) {
        [(_selected ? [NSColor colorWithSRGBRed:.09 green:.47 blue:.93 alpha:1] : [NSColor colorWithWhite:1 alpha:.13]) setFill];
        [[NSBezierPath bezierPathWithRoundedRect:NSInsetRect(b,1,1) xRadius:6 yRadius:6] fill];
    }
    NSColor *color=_inkColor ?: NSColor.whiteColor;
    if (!self.enabled && _symbol) color=[color colorWithAlphaComponent:.3];
    NSPoint center=NSMakePoint(NSMidX(b),NSMidY(b));
    if (_symbol) {
        CGFloat pt=[_symbol isEqual:@"chevron.down"] ? 10 : [_symbol isEqual:@"xmark"] ? 14.5 : 17;
        bloodsnap_draw_ink(NSGraphicsContext.currentContext.CGContext,_symbol,pt,NSFontWeightMedium,center,color);
    } else {
        NSDictionary *attrs=@{NSForegroundColorAttributeName:color,NSFontAttributeName:[NSFont monospacedDigitSystemFontOfSize:14 weight:NSFontWeightMedium]};
        NSSize text=[self.title sizeWithAttributes:attrs];
        [self.title drawAtPoint:NSMakePoint(round(center.x-text.width/2),round(center.y-text.height/2)) withAttributes:attrs];
    }
}
@end

@interface BloodSnapRecMoveButton : BloodSnapRecButton
@property(nonatomic,copy) void (^moveRegion)(NSPoint delta);
@property NSPoint last;
@end
@implementation BloodSnapRecMoveButton
- (void)mouseDown:(NSEvent *)event { (void)event; _last=NSEvent.mouseLocation; }
- (void)mouseDragged:(NSEvent *)event {
    (void)event;
    NSPoint point=NSEvent.mouseLocation;
    if (_moveRegion) _moveRegion(NSMakePoint(point.x-_last.x,point.y-_last.y));
    _last=point;
}
- (void)resetCursorRects { [self addCursorRect:self.bounds cursor:NSCursor.openHandCursor]; }
@end

typedef NS_ENUM(NSInteger, RecAction) {
    RecFPS=100, RecRecord, RecPause, RecSystem, RecMic, RecDevice, RecFade,
    RecUndo, RecClear, RecMove, RecCancel, RecReselect, RecDiscard, RecKeep
};

@interface BloodSnapRecHudController : NSObject
@property(nonatomic,strong) NSWindow *inkWin, *borderWin;
@property(nonatomic,strong) BloodSnapRecordingInk *ink;
@property(nonatomic,strong) NSPanel *barPanel;
@property(nonatomic,strong) BloodSnapRecBar *bar;
@property(nonatomic,strong) NSTextField *timerLabel, *question;
@property(nonatomic,strong) NSMutableDictionary<NSNumber *,BloodSnapRecButton *> *buttons;
@property(nonatomic,strong) NSTimer *clock;
@property(nonatomic,strong) NSScreen *screen;
@property NSRect region;
@property BOOL gif, mic, system, live, paused, waiting, confirming;
@property uint32_t fps;
- (void)refresh;
- (void)layoutControls;
@end

static BloodSnapRecHudController *g_rec_hud;

@implementation BloodSnapRecHudController
- (BloodSnapRecButton *)add:(NSInteger)tag icon:(NSString *)icon tip:(NSString *)tip {
    Class klass=tag==RecMove ? BloodSnapRecMoveButton.class : BloodSnapRecButton.class;
    BloodSnapRecButton *button=[[klass alloc] initWithFrame:NSMakeRect(0,0,recButton,recButton)];
    button.symbol=icon;
    button.tag=tag;
    button.toolTip=tip;
    button.accessibilityLabel=tip;
    button.target=self;
    button.action=@selector(performAction:);
    _buttons[@(tag)]=button;
    [_bar addSubview:button];
    return button;
}
- (void)buildControls {
    _buttons=[NSMutableDictionary dictionary];
    _timerLabel=[NSTextField labelWithString:@"00:00"];
    _timerLabel.font=[NSFont monospacedDigitSystemFontOfSize:15 weight:NSFontWeightRegular];
    _timerLabel.textColor=NSColor.whiteColor;
    _timerLabel.alignment=NSTextAlignmentCenter;
    [_bar addSubview:_timerLabel];
    [self add:RecFPS icon:nil tip:bloodsnap_ui(@"录制帧率",@"錄影幀率",@"Recording frame rate")];
    [self add:RecRecord icon:@"record.circle" tip:nil].inkColor=recRed();
    [self add:RecPause icon:@"pause.circle" tip:nil];
    [self add:RecSystem icon:@"speaker.wave.2" tip:nil];
    [self add:RecMic icon:@"mic" tip:nil];
    [self add:RecDevice icon:@"chevron.down" tip:bloodsnap_ui(@"选择麦克风（暂停时可切换）",@"選擇麥克風（暫停時可切換）",@"Choose microphone while paused")];
    [self add:InkBox icon:@"rectangle" tip:bloodsnap_ui(@"矩形",@"矩形",@"Rectangle")];
    [self add:InkEllipse icon:@"circle" tip:bloodsnap_ui(@"椭圆",@"橢圓",@"Ellipse")];
    [self add:InkPen icon:@"pencil" tip:bloodsnap_ui(@"画笔",@"畫筆",@"Pen")];
    [self add:InkMarker icon:@"highlighter" tip:bloodsnap_ui(@"荧光笔",@"螢光筆",@"Highlighter")];
    [self add:InkArrow icon:@"arrow.up.right" tip:bloodsnap_ui(@"箭头",@"箭頭",@"Arrow")];
    [self add:InkText icon:@"bloodsnap.text" tip:bloodsnap_ui(@"文字",@"文字",@"Text")];
    [self add:InkSpotlight icon:@"circle.lefthalf.filled" tip:bloodsnap_ui(@"聚光灯",@"聚光燈",@"Spotlight")];
    [self add:InkStep icon:@"1.circle" tip:bloodsnap_ui(@"步骤序号",@"步驟序號",@"Numbered step")];
    [self add:RecFade icon:@"timer" tip:bloodsnap_ui(@"新标注 2.6 秒后消失",@"新標註 2.6 秒後消失",@"Fade new marks after 2.6 seconds")];
    [self add:RecClear icon:@"eraser" tip:bloodsnap_ui(@"清空标注",@"清空標註",@"Clear marks")];
    [self add:RecUndo icon:@"arrow.uturn.backward" tip:bloodsnap_ui(@"撤销标注",@"復原標註",@"Undo mark")];
    [self add:InkOff icon:@"cursorarrow" tip:bloodsnap_ui(@"操作屏幕",@"操作螢幕",@"Interact with screen")];
    BloodSnapRecMoveButton *move=(id)[self add:RecMove icon:@"arrow.up.and.down.and.arrow.left.and.right" tip:bloodsnap_ui(@"拖动录制区域",@"拖動錄影區域",@"Drag capture region")];
    __weak typeof(self) weak=self;
    move.moveRegion=^(NSPoint delta) { [weak moveBy:delta]; };
    [self add:RecCancel icon:@"xmark" tip:bloodsnap_ui(@"取消录制",@"取消錄影",@"Cancel recording")];
    [self add:RecReselect icon:@"arrow.counterclockwise" tip:bloodsnap_ui(@"重新框选",@"重新框選",@"Select another area")];
    _ink.changed=^{ [weak refresh]; };
    _ink.text=[NSTextField textFieldWithString:@""];
    _ink.text.placeholderString=bloodsnap_ui(@"输入文字再点击画面",@"輸入文字再點擊畫面",@"Type, then click video");
    _ink.text.bezelStyle=NSTextFieldRoundedBezel;
    _ink.text.hidden=YES;
    [_bar addSubview:_ink.text];
    _question=[NSTextField labelWithString:bloodsnap_ui(@"放弃本次录制？",@"放棄本次錄影？",@"Discard this recording?")];
    _question.textColor=NSColor.whiteColor;
    [_bar addSubview:_question];
    [self add:RecKeep icon:nil tip:nil].title=bloodsnap_ui(@"返回",@"返回",@"Back");
    BloodSnapRecButton *discard=[self add:RecDiscard icon:nil tip:nil];
    discard.title=bloodsnap_ui(@"放弃",@"放棄",@"Discard");
    discard.inkColor=recRed();
    [self refresh];
    [self layoutControls];
}
- (void)moveBy:(NSPoint)delta {
    if (_live || _waiting) return;
    NSPoint p=NSMakePoint(NSMinX(_region)+delta.x,NSMinY(_region)+delta.y);
    _region.origin=rec_clamp_origin(p,_region.size,_screen.frame);
    [_borderWin setFrame:NSIntersectionRect(NSInsetRect(_region,-3,-3),_screen.frame) display:YES];
    [_inkWin setFrameOrigin:_region.origin];
    if (!_bar.moved) [_barPanel setFrameOrigin:rec_bar_origin(_region,_barPanel.frame.size,_screen.visibleFrame)];
}
- (void)layoutControls {
    NSRect visible=NSInsetRect(_screen.visibleFrame,5,5);
    CGFloat limit=NSWidth(visible);
    CGFloat x=recGrip, y=BSUI_PAD, right=0;
    NSMutableArray *lines=[NSMutableArray array];
    for (NSView *view in _bar.subviews) view.hidden=YES;
    // Keep all interactive UI, including text entry and discard confirmation,
    // inside the one excluded control window.
    NSArray *groups=@[@[@(-1),@(RecFPS),@(RecRecord),@(RecPause),@(RecSystem),@(RecMic),@(RecDevice)],
                       @[@(InkBox),@(InkEllipse),@(InkPen),@(InkMarker),@(InkArrow),@(InkText),@(InkSpotlight),@(InkStep),@(RecFade),@(RecClear),@(RecUndo)],
                       @[@(InkOff),@(RecMove),@(RecCancel),@(RecReselect)]];
    for (NSArray *group in groups) {
        BOOL separate=x>recGrip;
        for (NSNumber *item in group) {
            NSInteger tag=item.integerValue;
            if (tag==RecDevice && !(_live && _mic)) continue;
            if ((tag==RecMove || tag==RecReselect) && _live) continue;
            if (_gif && (tag==RecMic || tag==RecSystem)) continue;
            NSView *v=tag==-1 ? _timerLabel : _buttons[item];
            CGFloat w=tag==-1 ? 76 : tag==RecFPS ? 68 : tag==RecDevice ? 22 : recButton;
            if (x+w+BSUI_PAD+(separate?11:0)>limit) { x=recGrip; y+=recButton+2; separate=NO; }
            if (separate) {
                [lines addObject:[NSValue valueWithRect:NSMakeRect(x+5,y+9,1,20)]];
                separate=NO; x+=11;
            }
            v.hidden=NO;
            v.frame=tag==-1 ? NSMakeRect(x,y+9,w,20) : NSMakeRect(x,y,w,recButton);
            x+=w; right=MAX(right,x);
        }
    }
    CGFloat width=right+BSUI_PAD, height=y+recButton+BSUI_PAD;
    if (_confirming) {
        for (NSView *v in _bar.subviews) v.hidden=YES;
        [lines removeAllObjects];
        CGFloat start=round((width-320)/2);
        _question.hidden=NO;
        _question.frame=NSMakeRect(start,14,170,20);
        _buttons[@(RecKeep)].hidden=_buttons[@(RecDiscard)].hidden=NO;
        _buttons[@(RecKeep)].frame=NSMakeRect(start+170,BSUI_PAD,66,recButton);
        _buttons[@(RecDiscard)].frame=NSMakeRect(start+236,BSUI_PAD,84,recButton);
        height=recBarHeight;
    } else if (_ink.tool==InkText) {
        _ink.text.hidden=NO;
        _ink.text.frame=NSMakeRect(recGrip,height,width-recGrip-10,25);
        height+=32;
    }
    _bar.dividers=lines;
    NSSize size=NSMakeSize(width,height);
    NSPoint origin=_bar.moved ? rec_clamp_origin(_barPanel.frame.origin,size,visible) : rec_bar_origin(_region,size,visible);
    [_barPanel setFrame:(NSRect){origin,size} display:YES];
    _bar.needsDisplay=YES;
}
- (void)refresh {
    for (BloodSnapRecButton *b in _buttons.allValues) {
        NSInteger tag=b.tag;
        b.enabled=!_waiting;
        b.selected=tag<=InkSpotlight && tag!=InkOff && tag==_ink.tool;
        if (tag==RecFPS) {
            b.title=[NSString stringWithFormat:@"%u FPS",_fps];
            b.enabled=!_live && !_waiting;
        } else if (tag==RecRecord) {
            b.symbol=_live ? @"stop.circle" : @"record.circle";
            b.toolTip=_live ? bloodsnap_ui(@"完成并剪辑",@"完成並剪輯",@"Finish and edit") : (_gif ? bloodsnap_ui(@"开始录制 GIF",@"開始錄製 GIF",@"Start GIF recording") : bloodsnap_ui(@"开始录制 MP4",@"開始錄製 MP4",@"Start MP4 recording"));
        } else if (tag==RecPause) {
            b.enabled=_live && !_waiting;
            b.symbol=_paused ? @"play.circle" : @"pause.circle";
            b.toolTip=_paused ? bloodsnap_ui(@"继续",@"繼續",@"Resume") : bloodsnap_ui(@"暂停",@"暫停",@"Pause");
        } else if (tag==RecSystem || tag==RecMic) {
            BOOL mic=tag==RecMic, included=mic ? _mic : _system;
            BOOL muted=_live && g_recorder && (mic ? g_recorder->_micMuted : g_recorder->_systemMuted);
            BOOL on=included && !muted;
            b.enabled=!_waiting && !_gif && (!_live || included);
            b.symbol=mic ? (on ? @"mic" : @"mic.slash") : (on ? @"speaker.wave.2" : @"speaker.slash");
            b.toolTip=mic ? (on ? bloodsnap_ui(@"静音麦克风",@"靜音麥克風",@"Mute microphone") : bloodsnap_ui(@"开启麦克风",@"開啟麥克風",@"Enable microphone")) : (on ? bloodsnap_ui(@"静音系统声音",@"靜音系統聲音",@"Mute system audio") : bloodsnap_ui(@"开启系统声音",@"開啟系統聲音",@"Enable system audio"));
            if (_live && !included) b.toolTip=bloodsnap_ui(@"此音轨未在录制前开启",@"此音軌未在錄影前開啟",@"Track was disabled before recording");
        } else if (tag==RecDevice) b.enabled=_paused && !_waiting;
        else if (tag==RecUndo || tag==RecClear) b.enabled=_ink.strokes.count>0 && !_waiting;
        else if (tag==RecFade) b.selected=_ink.fade;
        b.accessibilityLabel=b.toolTip ?: b.title;
        b.needsDisplay=YES;
    }
}
- (void)selectFPS:(NSMenuItem *)sender {
    if (_live || _waiting) return;
    _fps=(uint32_t)sender.tag;
    [self refresh];
}
- (void)selectMic:(NSMenuItem *)item {
    if (!_paused) return;
    AVCaptureSession *session=g_recorder.micSession;
    AVCaptureDeviceInput *previous=(id)session.inputs.firstObject;
    AVCaptureDevice *device=[AVCaptureDevice deviceWithUniqueID:item.representedObject];
    AVCaptureDeviceInput *next=device ? [AVCaptureDeviceInput deviceInputWithDevice:device error:NULL] : nil;
    [session beginConfiguration];
    if (previous) [session removeInput:previous];
    BOOL ok=next && [session canAddInput:next];
    if (ok) [session addInput:next];
    else if (previous && [session canAddInput:previous]) [session addInput:previous];
    [session commitConfiguration];
    if (!ok) rec_notice(bloodsnap_ui(@"无法切换麦克风",@"無法切換麥克風",@"Cannot switch microphones"));
}
- (void)showMenu:(BloodSnapRecButton *)sender {
    NSMenu *menu=[NSMenu new];
    if (sender.tag==RecFPS) {
        for (NSNumber *n in (_gif ? @[@10,@15,@24,@30] : @[@15,@24,@30,@60])) {
            NSMenuItem *i=[menu addItemWithTitle:[NSString stringWithFormat:@"%@ FPS",n] action:@selector(selectFPS:) keyEquivalent:@""];
            i.target=self; i.tag=n.integerValue; i.state=n.intValue==(int)_fps ? NSControlStateValueOn : NSControlStateValueOff;
        }
    } else {
        AVCaptureDeviceInput *current=(id)g_recorder.micSession.inputs.firstObject;
        AVCaptureDeviceDiscoverySession *devices=[AVCaptureDeviceDiscoverySession discoverySessionWithDeviceTypes:@[AVCaptureDeviceTypeMicrophone,AVCaptureDeviceTypeExternal] mediaType:AVMediaTypeAudio position:AVCaptureDevicePositionUnspecified];
        for (AVCaptureDevice *device in devices.devices) {
            NSMenuItem *i=[menu addItemWithTitle:device.localizedName action:@selector(selectMic:) keyEquivalent:@""];
            i.target=self; i.representedObject=device.uniqueID;
            i.state=[device.uniqueID isEqual:current.device.uniqueID] ? NSControlStateValueOn : NSControlStateValueOff;
        }
    }
    [menu popUpMenuPositioningItem:nil atLocation:NSMakePoint(0,NSHeight(sender.bounds)) inView:sender];
}
- (void)performAction:(BloodSnapRecButton *)sender {
    if (_waiting || !sender.enabled || sender.hidden) return;
    NSInteger tag=sender.tag;
    if (tag<=InkSpotlight) {
        _ink.tool=_ink.tool==tag ? InkOff : tag;
        [self layoutControls];
        if (_ink.tool==InkText) { [_barPanel makeKeyWindow]; [_barPanel makeFirstResponder:_ink.text]; }
    } else if (tag==RecFPS || tag==RecDevice) {
        [self showMenu:sender];
    } else if (tag==RecRecord && !_live) {
        CGFloat top=CGRectGetHeight(CGDisplayBounds(CGMainDisplayID()))-NSMaxY(_region);
        _waiting=bloodsnap_mac_event_push(BLOODSNAP_EVENT_REC_BEGIN,llround(NSMinX(_region)),llround(top),_fps,_system,0,0)==BLOODSNAP_MAC_OK;
    } else if (tag==RecPause) {
        bloodsnap_mac_event_push(BLOODSNAP_EVENT_REC_PAUSE_TOGGLE,0,0,0,0,0,0);
    } else if (tag==RecSystem || tag==RecMic) {
        BOOL mic=tag==RecMic;
        if (!_live) {
            if (mic) _mic=!_mic; else _system=!_system;
        } else if (g_recorder) {
            BloodSnapLiveRecorder *rec=g_recorder;
            pthread_mutex_lock(&rec->_mu);
            if (mic) rec->_micMuted=!rec->_micMuted; else rec->_systemMuted=!rec->_systemMuted;
            pthread_mutex_unlock(&rec->_mu);
        }
    } else if (tag==RecFade) _ink.fade=!_ink.fade;
    else if (tag==RecUndo) [_ink undo:nil];
    else if (tag==RecClear) [_ink clear:nil];
    else if ((tag==RecCancel && _live) || tag==RecKeep) {
        _confirming=tag==RecCancel;
        [self layoutControls];
    } else if (tag==RecReselect && !_live) {
        _waiting=bloodsnap_mac_event_push(BLOODSNAP_EVENT_REC_CANCEL,0,0,0,0,0,0)==BLOODSNAP_MAC_OK;
        if (_waiting) bloodsnap_mac_event_push(_gif ? BLOODSNAP_EVENT_MENU_RECORD_GIF : BLOODSNAP_EVENT_MENU_RECORD_MP4,0,0,0,0,0,0);
    } else if (tag==RecRecord || tag==RecDiscard || tag==RecCancel) {
        uint32_t event=tag==RecRecord ? BLOODSNAP_EVENT_REC_STOP : BLOODSNAP_EVENT_REC_CANCEL;
        _waiting=bloodsnap_mac_event_push(event,0,0,0,0,0,0)==BLOODSNAP_MAC_OK;
    }
    [self refresh];
}
@end

int32_t bloodsnap_mac_rec_mic_enabled(void) {
    return g_rec_hud ? g_rec_hud.mic : [NSUserDefaults.standardUserDefaults boolForKey:@"BloodSnap.mic"];
}

static NSArray<SCWindow *> *rec_excluded_windows(NSArray<SCWindow *> *windows) {
    if (!g_rec_hud) return @[];
    NSMutableArray *excluded = [NSMutableArray array];
    for (SCWindow *window in windows) {
        if (window.windowID == g_rec_hud.barPanel.windowNumber || window.windowID == g_rec_hud.borderWin.windowNumber)
            [excluded addObject:window];
    }
    return excluded.count == 2 ? excluded : nil;
}

static NSString *rec_clock_text(int seconds) {
    if (seconds>=3600) return [NSString stringWithFormat:@"%02d:%02d:%02d",seconds/3600,seconds/60%60,seconds%60];
    return [NSString stringWithFormat:@"%02d:%02d",seconds/60,seconds%60];
}

static void rec_hud_started(void) {
    if (!g_rec_hud || !g_recorder) return;
    g_rec_hud.waiting=NO;
    g_rec_hud.live=YES;
    g_rec_hud.fps=g_recorder->_fps;
    g_rec_hud.mic=g_recorder.micAudioInput!=nil;
    g_rec_hud.system=g_recorder.sysAudioInput!=nil;
    [g_rec_hud refresh];
    [g_rec_hud layoutControls];
    __block double nextCheck = 0;
    g_rec_hud.clock = [NSTimer timerWithTimeInterval:0.25 repeats:YES block:^(NSTimer *timer) {
        BloodSnapLiveRecorder *rec = g_recorder;
        if (!rec) { [timer invalidate]; return; }
        pthread_mutex_lock(&rec->_mu);
        int seconds = rec->_startTime ? (int)((rec->_paused ? rec->_pauseTime : CACurrentMediaTime()) - rec->_startTime) : 0;
        pthread_mutex_unlock(&rec->_mu);
        g_rec_hud.timerLabel.stringValue=rec_clock_text(MAX(0,seconds));
        if (CACurrentMediaTime() < nextCheck) return;
        nextCheck = CACurrentMediaTime() + 2;
        if (rec_low_space(rec.outputPath)) [rec requestStop:bloodsnap_ui(@"磁盘空间不足，已停止录屏并尝试保存", @"磁碟空間不足，已停止錄影並嘗試儲存", @"Low disk space. Stopping and saving recording.")];
        else if (rec.writer.status == AVAssetWriterStatusFailed) [rec requestStop:bloodsnap_ui(@"无法继续写入录屏", @"無法繼續寫入錄影", @"Recording could not be written")];
        else if (rec.micSession && (!rec.micSession.running || ![(AVCaptureDeviceInput *)rec.micSession.inputs.firstObject device].connected))
            [rec requestStop:bloodsnap_ui(@"麦克风已断开，正在保存录屏", @"麥克風已斷開，正在儲存錄影", @"Microphone disconnected. Saving recording.")];
    }];
    [NSRunLoop.mainRunLoop addTimer:g_rec_hud.clock forMode:NSRunLoopCommonModes];
}

static void rec_hud_paused(BOOL paused) {
    g_rec_hud.paused=paused;
    g_rec_hud.timerLabel.textColor=paused ? NSColor.systemOrangeColor : NSColor.whiteColor;
    [g_rec_hud refresh];
}

static int32_t rec_create_hud(double x, double y, double w, double h, BOOL is_gif, BOOL show) {
    @autoreleasepool {
        if (!NSApp) return BLOODSNAP_MAC_ERR_NO_APP;
        if (g_recorder || g_rec_hud || w<32 || h<32) return BLOODSNAP_MAC_ERR_INVALID_ARG;
        CGFloat cocoaY=CGRectGetHeight(CGDisplayBounds(CGMainDisplayID()))-y-h;
        NSRect region=NSMakeRect(x,cocoaY,w,h);
        BloodSnapRecHudController *ctrl=[BloodSnapRecHudController new];
        for (NSScreen *s in NSScreen.screens) {
            if (NSPointInRect(NSMakePoint(NSMidX(region),NSMidY(region)),s.frame)) { ctrl.screen=s; break; }
        }
        if (!ctrl.screen) return BLOODSNAP_MAC_ERR_INVALID_ARG;
        ctrl.region=region;
        ctrl.gif=is_gif!=0;
        ctrl.fps=is_gif ? 15 : 30;
        ctrl.mic=!is_gif && [NSUserDefaults.standardUserDefaults boolForKey:@"BloodSnap.mic"];
        ctrl.system=!is_gif && [NSUserDefaults.standardUserDefaults boolForKey:@"BloodSnap.systemAudio"];
        NSWindow *border=[[NSWindow alloc] initWithContentRect:NSIntersectionRect(NSInsetRect(region,-3,-3),ctrl.screen.frame) styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
        NSWindow *inkWin=[[NSWindow alloc] initWithContentRect:region styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
        NSPanel *bar=[[BloodSnapRecPanel alloc] initWithContentRect:NSMakeRect(x,cocoaY,400,recBarHeight) styleMask:NSWindowStyleMaskBorderless|NSWindowStyleMaskNonactivatingPanel backing:NSBackingStoreBuffered defer:NO];
        for (NSWindow *win in @[bar,border,inkWin]) {
            win.opaque=NO;
            win.releasedWhenClosed=NO;
            win.backgroundColor=NSColor.clearColor;
            win.ignoresMouseEvents=win!=bar;
            win.hasShadow=win==bar;
            win.level=NSFloatingWindowLevel;
            win.collectionBehavior=NSWindowCollectionBehaviorCanJoinAllSpaces|NSWindowCollectionBehaviorFullScreenAuxiliary;
        }
        bar.level=NSFloatingWindowLevel+1;
        bar.hidesOnDeactivate=NO;
        bar.floatingPanel=YES;
        bar.becomesKeyOnlyIfNeeded=YES;
        bar.appearance=[NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
        border.contentView=[[BloodSnapRecBorderView alloc] initWithFrame:border.contentView.bounds];
        ctrl.borderWin=border;
        ctrl.inkWin=inkWin;
        ctrl.ink=[[BloodSnapRecordingInk alloc] initWithFrame:inkWin.contentView.bounds];
        inkWin.contentView=ctrl.ink;
        ctrl.barPanel=bar;
        ctrl.bar=[[BloodSnapRecBar alloc] initWithFrame:bar.contentView.bounds];
        bar.contentView=ctrl.bar;
        [ctrl buildControls];
        g_rec_hud=ctrl;
        if (show) {
            [border orderFrontRegardless];
            [inkWin orderFrontRegardless];
            [bar orderFrontRegardless];
            [CATransaction flush];
        }
        return BLOODSNAP_MAC_OK;
    }
}

int32_t bloodsnap_mac_rec_hud_show(double x, double y, double w, double h, uint32_t is_gif) {
    return rec_create_hud(x,y,w,h,is_gif!=0,YES);
}

void bloodsnap_mac_rec_hud_close(void) {
    @autoreleasepool {
        BloodSnapRecHudController *ctrl = g_rec_hud;
        g_rec_hud = nil;
        if (ctrl != nil) {
            [ctrl.clock invalidate];
            ctrl.ink.changed=nil;
            [ctrl.ink clear:nil];
            [ctrl.inkWin close];
            [ctrl.borderWin orderOut:nil];
            [ctrl.borderWin close];
            [ctrl.barPanel orderOut:nil];
            [ctrl.barPanel close];
        }
    }
}
