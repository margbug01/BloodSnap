#import <AppKit/AppKit.h>
#import "ui_language.h"

// WIFI fields allow escaped semicolons, colons and backslashes.
static NSDictionary *myss_wifi_fields(NSString *payload) {
    if (![payload.uppercaseString hasPrefix:@"WIFI:"]) return nil;
    NSMutableDictionary *fields = [NSMutableDictionary dictionary];
    NSMutableString *field = [NSMutableString string];
    for (NSUInteger i=5; i<=payload.length; i++) {
        unichar c = i == payload.length ? ';' : [payload characterAtIndex:i];
        if (c == ';') {
            NSRange colon = [field rangeOfString:@":"];
            if (colon.location != NSNotFound && colon.location > 0) {
                NSString *key = [field substringToIndex:colon.location].uppercaseString;
                fields[key] = [field substringFromIndex:NSMaxRange(colon)];
            }
            [field setString:@""];
        } else {
            if (c == '\\' && i+1 < payload.length) c = [payload characterAtIndex:++i];
            [field appendFormat:@"%C",c];
        }
    }
    return fields;
}

@interface MyssCodeAction : NSObject
@property(nonatomic,copy) NSString *value, *label, *network;
@property(nonatomic,strong) NSURL *url;
@property CGRect box;
@end
@implementation MyssCodeAction
@end

static NSArray<MyssCodeAction *> *myss_qr_parse(NSString *tsv) {
    NSMutableArray *codes = [NSMutableArray array];
    for (NSString *row in [tsv componentsSeparatedByString:@"\n"]) {
        if (![row hasPrefix:@"BARCODE\t"]) continue;
        NSArray<NSString *> *fields = [row componentsSeparatedByString:@"\t"];
        if (fields.count < 3 || !fields[2].length) continue;
        MyssCodeAction *code = [MyssCodeAction new];
        code.value = fields[2];
        code.label = myss_ui(@"条码内容",@"條碼內容",@"Barcode text");
        if (fields.count >= 7) {
            CGRect box = CGRectMake(fields[3].doubleValue,fields[4].doubleValue,fields[5].doubleValue,fields[6].doubleValue);
            if (CGRectContainsRect(CGRectMake(0,0,1,1),box)) code.box = box;
        }
        NSDictionary *wifi = myss_wifi_fields(code.value);
        if (wifi) {
            code.network = wifi[@"S"] ?: @"";
            code.label = code.network.length ? [@"Wi-Fi · " stringByAppendingString:code.network] : @"Wi-Fi";
            code.value = wifi[@"P"];
        } else {
            NSURL *url = [NSURL URLWithString:code.value];
            if (([url.scheme.lowercaseString isEqual:@"https"] || [url.scheme.lowercaseString isEqual:@"http"]) &&
                url.host.length && !url.user && !url.password && [code.value rangeOfCharacterFromSet:NSCharacterSet.whitespaceAndNewlineCharacterSet].location == NSNotFound) {
                code.url = url;
                code.label = url.host;
            }
        }
        [codes addObject:code];
    }
    return codes;
}

@interface MyssCodePanel : NSPanel
@property(nonatomic,strong) MyssCodeAction *code;
@end
static NSMutableArray<MyssCodePanel *> *myss_code_panels;
static NSTimer *myss_code_timeout;
@implementation MyssCodePanel
- (void)close {
    self.code = nil;
    [super close];
    [myss_code_panels removeObject:self];
    if (!myss_code_panels.count) {
        [myss_code_timeout invalidate];
        myss_code_timeout = nil;
    }
}
- (void)dismissCode:(id)sender {
    (void)sender;
    [self close];
}
- (void)openLink:(id)sender {
    (void)sender;
    if (_code.url && [NSWorkspace.sharedWorkspace openURL:_code.url]) [self close];
    else NSBeep();
}
- (void)copyValue:(NSButton *)sender {
    NSString *value = sender.tag == 1 ? _code.network : _code.value;
    if (!value.length) return;
    [self writeValue:value to:NSPasteboard.generalPasteboard sender:sender];
}
- (void)writeValue:(NSString *)value to:(NSPasteboard *)pb sender:(NSButton *)sender {
    NSPasteboardItem *item = [NSPasteboardItem new];
    [item setString:value forType:NSPasteboardTypeString];
    if (_code.network && sender.tag != 1) {
        [item setData:NSData.data forType:@"org.nspasteboard.ConcealedType"];
        [item setData:NSData.data forType:@"org.nspasteboard.TransientType"];
    }
    [pb clearContents];
    if ([pb writeObjects:@[item]]) sender.title = myss_ui(@"已复制",@"已複製",@"Copied");
    else NSBeep();
}
- (void)addButton:(NSString *)title action:(SEL)action index:(NSInteger)index {
    NSButton *button = [NSButton buttonWithTitle:title target:self action:action];
    button.frame = NSMakeRect(8+index*126,6,124,28);
    button.tag = index;
    [self.contentView addSubview:button];
}
@end

static void myss_qr_dismiss(void) {
    for (MyssCodePanel *panel in myss_code_panels.copy) [panel close];
}
static void myss_qr_present(NSArray<MyssCodeAction *> *codes, CGRect source) {
    myss_qr_dismiss();
    if (!codes.count) return;
    myss_code_panels = [NSMutableArray array];
    NSScreen *screen = NSScreen.mainScreen;
    for (NSScreen *candidate in NSScreen.screens) {
        if (NSPointInRect(NSMakePoint(NSMidX(source),NSMidY(source)),candidate.frame)) screen = candidate;
    }
    NSRect bounds = NSInsetRect(screen.visibleFrame,6,6);
    if (NSIsEmptyRect(source)) source = bounds;
    for (MyssCodeAction *code in codes) {
        CGFloat x = CGRectIsEmpty(code.box) ? .5 : NSMidX(code.box);
        CGFloat y = CGRectIsEmpty(code.box) ? .5 : NSMinY(code.box);
        NSRect rect = NSMakeRect(NSMinX(source)+x*NSWidth(source)-134,NSMinY(source)+y*NSHeight(source)-74,268,68);
        rect.origin.x = MAX(NSMinX(bounds),MIN(rect.origin.x,NSMaxX(bounds)-268));
        rect.origin.y = MAX(NSMinY(bounds),MIN(rect.origin.y,NSMaxY(bounds)-68));
        for (NSUInteger attempt=0;attempt<myss_code_panels.count;attempt++) {
            BOOL overlap = NO;
            for (NSPanel *other in myss_code_panels) if (NSIntersectsRect(rect,other.frame)) { overlap = YES; break; }
            if (!overlap) break;
            rect.origin.y -= 74;
            if (NSMinY(rect) < NSMinY(bounds)) {
                rect.origin.y = NSMaxY(bounds)-68;
                if (NSMaxX(rect)+274 <= NSMaxX(bounds)) rect.origin.x += 274;
                else rect.origin.x = NSMinX(bounds);
            }
        }
        MyssCodePanel *panel = [[MyssCodePanel alloc] initWithContentRect:rect styleMask:NSWindowStyleMaskNonactivatingPanel backing:NSBackingStoreBuffered defer:NO];
        panel.code = code;
        panel.releasedWhenClosed = NO;
        panel.hidesOnDeactivate = NO;
        panel.movableByWindowBackground = YES;
        panel.level = NSStatusWindowLevel;
        panel.sharingType = NSWindowSharingNone;
        panel.opaque = NO;
        panel.backgroundColor = NSColor.clearColor;
        panel.hasShadow = YES;
        panel.contentView.wantsLayer = YES;
        panel.contentView.layer.cornerRadius = 12;
        panel.contentView.layer.backgroundColor = NSColor.windowBackgroundColor.CGColor;
        NSTextField *title = [NSTextField labelWithString:[NSString stringWithFormat:@"%lu · %@",(unsigned long)myss_code_panels.count+1,code.label]];
        title.frame = NSMakeRect(14,38,214,20);
        title.lineBreakMode = NSLineBreakByTruncatingMiddle;
        [panel.contentView addSubview:title];
        NSButton *close = [NSButton buttonWithTitle:@"×" target:panel action:@selector(dismissCode:)];
        close.frame = NSMakeRect(230,36,26,24);
        close.bordered = NO;
        close.accessibilityLabel = myss_ui(@"关闭",@"關閉",@"Close");
        [panel.contentView addSubview:close];
        if (code.network) {
            if (code.value.length) [panel addButton:myss_ui(@"复制密码",@"複製密碼",@"Copy password") action:@selector(copyValue:) index:0];
            if (code.network.length) [panel addButton:myss_ui(@"复制网络名",@"複製網路名",@"Copy SSID") action:@selector(copyValue:) index:1];
        } else {
            [panel addButton:myss_ui(@"复制",@"複製",@"Copy") action:@selector(copyValue:) index:0];
            if (code.url) [panel addButton:myss_ui(@"打开链接",@"開啟連結",@"Open Link") action:@selector(openLink:) index:1];
        }
        [myss_code_panels addObject:panel];
        [panel orderFrontRegardless];
    }
    myss_code_timeout = [NSTimer scheduledTimerWithTimeInterval:45 repeats:NO block:^(__unused NSTimer *timer) { myss_qr_dismiss(); }];
}
