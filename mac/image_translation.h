#pragma once
#import "formula_preview.h"

@interface BloodSnapTranslatedView : NSView <NSViewToolTipOwner>
@property(nonatomic,strong) NSImage *original;
@property(nonatomic,strong) NSArray<BloodSnapTextLine *> *lines;
@property(nonatomic,strong) NSArray<NSString *> *translations;
@property(nonatomic,strong) NSBitmapImageRep *sample;
@property(nonatomic) BOOL comparing;
@end
@implementation BloodSnapTranslatedView
- (void)setTranslations:(NSArray<NSString *> *)translations {
    _translations=[translations copy];
    [self removeAllToolTips];
    if (self.lines.count!=translations.count) return;
    [self.lines enumerateObjectsUsingBlock:^(BloodSnapTextLine *line,NSUInteger i,__unused BOOL *stop){
        NSRect box=CGRectApplyAffineTransform(line.box,CGAffineTransformMakeScale(NSWidth(self.bounds),NSHeight(self.bounds)));
        [self addToolTipRect:box owner:self userData:(void *)(i+1)];
    }];
}
- (NSString *)view:(NSView *)view stringForToolTip:(NSToolTipTag)tag point:(NSPoint)point userData:(void *)data {
    NSUInteger i=(NSUInteger)data-1;
    return i<_translations.count ? _translations[i] : nil;
}
- (void)mouseDown:(NSEvent *)event { self.comparing=YES; self.needsDisplay=YES; }
- (void)mouseUp:(NSEvent *)event { self.comparing=NO; self.needsDisplay=YES; }
- (void)drawRect:(NSRect)dirty {
    [self.original drawInRect:self.bounds];
    if (self.comparing || self.translations.count!=self.lines.count) return;
    CGFloat w=NSWidth(self.bounds),h=NSHeight(self.bounds);
    for (NSUInteger i=0;i<self.lines.count;i++) {
        BloodSnapTextLine *line=self.lines[i];
        NSString *text=self.translations[i];
        if ([text isEqual:line.text]) continue;
        NSRect r=NSIntersectionRect(self.bounds,NSInsetRect(CGRectApplyAffineTransform(line.box,CGAffineTransformMakeScale(w,h)),-2,-1));
        if (!NSIntersectsRect(r,dirty)) continue;
        NSInteger x=MAX(0,MIN(self.sample.pixelsWide-1,NSMinX(r)/w*self.sample.pixelsWide));
        NSInteger y=MAX(0,MIN(self.sample.pixelsHigh-1,(1-NSMaxY(r)/h)*self.sample.pixelsHigh));
        // Choose the median luminance across the top edge to avoid sampling glyphs.
        NSColor *bg=[NSColor colorWithSRGBRed:1 green:1 blue:1 alpha:1];
        if (self.sample.pixelsWide>0 && self.sample.pixelsHigh>0) {
            CGFloat brightness[5]={0}; NSColor *colors[5];
            for (int j=0;j<5;j++) {
                NSInteger px=MIN(self.sample.pixelsWide-1,x+NSWidth(r)*.25*j*self.sample.pixelsWide/w);
                NSColor *color=[[self.sample colorAtX:px y:y] colorUsingColorSpace:NSColorSpace.sRGBColorSpace] ?: bg;
                CGFloat l=color.redComponent*.299+color.greenComponent*.587+color.blueComponent*.114;
                int k=j;
                while (k && brightness[k-1]>l) { brightness[k]=brightness[k-1]; colors[k]=colors[k-1]; k--; }
                colors[k]=color; brightness[k]=l;
            }
            bg=colors[2];
        }
        [bg setFill]; NSRectFill(r);
        NSColor *ink=bg.redComponent*.299+bg.greenComponent*.587+bg.blueComponent*.114>.52 ? NSColor.blackColor : NSColor.whiteColor;
        CGFloat size=MAX(6,MIN(60,NSHeight(r)*.78));
        CGFloat width=[text sizeWithAttributes:@{NSFontAttributeName:[NSFont systemFontOfSize:size]}].width;
        size=MIN(size,MAX(10,size*NSWidth(r)/MAX(1,width)));
        NSMutableParagraphStyle *style=[NSMutableParagraphStyle new];
        style.lineBreakMode=NSLineBreakByTruncatingTail;
        [NSGraphicsContext saveGraphicsState]; NSRectClip(r);
        [text drawWithRect:r options:NSStringDrawingUsesLineFragmentOrigin|NSStringDrawingTruncatesLastVisibleLine attributes:@{NSFontAttributeName:[NSFont systemFontOfSize:size],NSForegroundColorAttributeName:ink,NSParagraphStyleAttributeName:style}];
        [NSGraphicsContext restoreGraphicsState];
    }
}
@end

@interface BloodSnapImageResult : NSObject <NSWindowDelegate,NSTextViewDelegate>
@property(nonatomic,strong) NSWindow *window;
@property(nonatomic,strong) BloodSnapTranslatedView *preview;
@property(nonatomic,strong) NSTextView *source;
@property(nonatomic,strong) WKWebView *math;
@property(nonatomic,strong) BloodSnapLanguageJob *job;
@property(nonatomic,strong) NSTextField *status;
@property(nonatomic,strong) NSButton *run;
@property(nonatomic) NSInteger mode;
@end
static BloodSnapImageResult *imageResult;
@implementation BloodSnapImageResult
- (void)layoutFormula {
    NSRect bounds=self.window.contentView.bounds;
    CGFloat column=floor((NSWidth(bounds)-36)/2);
    CGFloat height=NSHeight(bounds)-66, editor=floor((height-12)*.425);
    CGFloat x=column+24, width=NSWidth(bounds)-x-12;
    self.preview.frame=AVMakeRectWithAspectRatioInsideRect(self.preview.original.size,NSMakeRect(12,54,column,height));
    self.source.enclosingScrollView.frame=NSMakeRect(x,54,width,editor);
    self.math.frame=NSMakeRect(x,66+editor,width,height-editor-12);
}
- (void)windowDidResize:(NSNotification *)note {
    if (self.math) [self layoutFormula];
}
- (void)showStatus:(NSString *)text {
    self.status.stringValue=text;
    self.status.toolTip=text;
}
- (void)windowWillClose:(NSNotification *)note {
    [self.job cancel]; self.job=nil;
    [self.math stopLoading]; self.math.navigationDelegate=nil; self.math=nil;
    self.preview.original=nil; self.preview.sample=nil; self.preview.lines=nil;
    self.window.delegate=nil; self.window.contentView=nil;
    if (imageResult==self) imageResult=nil;
    bloodsnap_mac_reclaim_memory();
}
- (void)textDidChange:(NSNotification *)note {
    [NSObject cancelPreviousPerformRequestsWithTarget:self selector:@selector(render) object:nil];
    [self performSelector:@selector(render) withObject:nil afterDelay:.2];
}
- (void)render {
    if (self.math) [self.math loadHTMLString:bloodsnap_formula_html(self.source.string) baseURL:nil];
}
- (void)copyResult:(id)sender {
    NSString *s=self.mode==2 ? self.source.string : [self.preview.translations componentsJoinedByString:@"\n"];
    if (!s.length) { NSBeep();return; }
    [NSPasteboard.generalPasteboard clearContents]; [NSPasteboard.generalPasteboard setString:s forType:NSPasteboardTypeString];
}
- (void)openComparison:(id)sender {
    NSString *s=[[self.preview.lines valueForKey:@"text"] componentsJoinedByString:@"\n"];
    if (!s.length) return;
    NSData *d=[s dataUsingEncoding:NSUTF8StringEncoding];
    [self.window close];
    bloodsnap_mac_translate_window_show(d.bytes,d.length,NULL,0);
    bloodsnap_mac_translate_native(d.bytes,d.length,0,0);
}
- (void)runModel:(id)sender {
    BOOL formula=self.mode==2;
    BOOL remote=formula || [NSUserDefaults.standardUserDefaults integerForKey:@"BloodSnap.engine"]==1;
    if (remote && ![[NSUserDefaults.standardUserDefaults stringForKey:@"BloodSnap.endpoint"] length]) {
        [self showStatus:bloodsnap_ui(@"请先配置视觉模型",@"請先設定視覺模型",@"Configure a vision model first")];return;
    }
    NSData *image=nil;
    if (formula) {
        NSAlert *confirm=[NSAlert new];
        confirm.messageText=bloodsnap_ui(@"将选区图片发送至下列模型？",@"將選取圖片傳送至下列模型？",@"Send the selected image to this model?");
        confirm.informativeText=[NSUserDefaults.standardUserDefaults stringForKey:@"BloodSnap.endpoint"];
        [confirm addButtonWithTitle:bloodsnap_ui(@"发送",@"傳送",@"Send")];
        [confirm addButtonWithTitle:bloodsnap_ui(@"取消",@"取消",@"Cancel")];
        if ([confirm runModal]!=NSAlertFirstButtonReturn || self!=imageResult) return;
        CGImageRef img=[self.preview.original CGImageForProposedRect:NULL context:nil hints:nil];
        NSMutableData *data=[NSMutableData data];
        CGImageDestinationRef dest=CGImageDestinationCreateWithData((__bridge CFMutableDataRef)data,CFSTR("public.png"),1,NULL);
        if (!dest || !img) {if (dest) CFRelease(dest);return;}
        CGImageDestinationAddImage(dest,img,NULL);
        BOOL ok=CGImageDestinationFinalize(dest); CFRelease(dest);
        if (!ok) return;
        image=data;
    }
    self.run.enabled=NO;
    [self showStatus:bloodsnap_ui(@"处理中…",@"處理中…",@"Working…")];
    [self.job cancel]; self.job=[BloodSnapLanguageJob new];
    __weak BloodSnapImageResult *weak=self;
    [self.job run:formula ? @[] : [self.preview.lines valueForKey:@"text"] image:image remote:remote completion:^(NSArray *result, NSString *error){
        BloodSnapImageResult *owner=weak;
        if (!owner || owner!=imageResult) return;
        owner.run.enabled=YES;
        [owner showStatus:error ?: (formula ? @"LaTeX" : bloodsnap_ui(@"按住查看原文",@"按住查看原文",@"Hold for original"))];
        if (error) return;
        if (formula) { owner.source.string=result.firstObject; [owner render]; }
        else { owner.preview.translations=result; owner.preview.needsDisplay=YES; }
    }];
}
@end

void bloodsnap_language_image(CGImageRef image, double scale, int mode, CGRect anchor) {
    [imageResult.window close];
    BloodSnapImageResult *c=[BloodSnapImageResult new];
    imageResult=c; c.mode=mode;
    BOOL formula=mode==2;
    NSSize size=NSMakeSize(CGImageGetWidth(image)/scale,CGImageGetHeight(image)/scale);
    NSRect rect=formula ? NSMakeRect(0,0,840,420) : NSMakeRect(anchor.origin.x,anchor.origin.y-42,MAX(340,NSWidth(anchor)),NSHeight(anchor)+42);
    NSWindowStyleMask style=NSWindowStyleMaskTitled|NSWindowStyleMaskClosable;
    if (formula) style|=NSWindowStyleMaskResizable;
    NSWindow *w=[[NSPanel alloc] initWithContentRect:rect styleMask:style backing:NSBackingStoreBuffered defer:NO];
    w.releasedWhenClosed=NO; w.delegate=c; c.window=w; w.level=NSFloatingWindowLevel;
    w.title=formula ? @"BloodSnap · LaTeX" : bloodsnap_ui(@"原位翻译 · 按住图像查看原文",@"原位翻譯 · 按住圖像查看原文",@"Translation · Hold image to compare");
    NSRect area=formula?NSZeroRect:NSMakeRect(0,42,NSWidth(anchor),NSHeight(anchor));
    c.preview=[[BloodSnapTranslatedView alloc] initWithFrame:area];
    c.preview.original=[[NSImage alloc] initWithCGImage:image size:size];
    [w.contentView addSubview:c.preview];
    if (formula) {
        w.contentMinSize=NSMakeSize(620,320);
        NSScrollView *scroll=[[NSScrollView alloc] initWithFrame:NSZeroRect];
        scroll.hasVerticalScroller=YES;
        c.source=[[NSTextView alloc] initWithFrame:scroll.contentView.bounds];
        c.source.autoresizingMask=NSViewWidthSizable;
        c.source.verticallyResizable=YES;
        c.source.textContainer.widthTracksTextView=YES;
        c.source.font=[NSFont monospacedSystemFontOfSize:14 weight:NSFontWeightRegular];
        c.source.richText=NO; c.source.delegate=c; scroll.documentView=c.source;
        [w.contentView addSubview:scroll];
        WKWebViewConfiguration *cfg=[WKWebViewConfiguration new];
        cfg.websiteDataStore=WKWebsiteDataStore.nonPersistentDataStore;
        cfg.defaultWebpagePreferences.allowsContentJavaScript=NO;
        c.math=[[WKWebView alloc] initWithFrame:NSZeroRect configuration:cfg];
        [w.contentView addSubview:c.math];
        [c layoutFormula];
        [w center];
    } else {
        CGFloat ratio=MIN(1,512./MAX(size.width,size.height));
        size_t width=MAX(1,round(size.width*ratio)),height=MAX(1,round(size.height*ratio));
        CGColorSpaceRef cs=CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGContextRef ctx=CGBitmapContextCreate(NULL,width,height,8,width*4,cs,(CGBitmapInfo)kCGImageAlphaPremultipliedLast);
        CGColorSpaceRelease(cs);
        if (ctx) {
            CGContextDrawImage(ctx,CGRectMake(0,0,width,height),image);
            CGImageRef small=CGBitmapContextCreateImage(ctx);
            if (small) { c.preview.sample=[[NSBitmapImageRep alloc] initWithCGImage:small]; CGImageRelease(small); }
            CGContextRelease(ctx);
        }
    }
    c.status=[NSTextField labelWithString:bloodsnap_ui(@"正在识别…",@"正在辨識…",@"Recognizing…")];
    c.status.frame=NSMakeRect(10,10,NSWidth(rect)-210,21); c.status.lineBreakMode=NSLineBreakByTruncatingTail;
    c.status.autoresizingMask=NSViewWidthSizable;
    [w.contentView addSubview:c.status];
    c.run=win_make_button(formula?bloodsnap_ui(@"视觉模型…",@"視覺模型…",@"Model…"):bloodsnap_ui(@"双栏对照",@"雙欄對照",@"Compare"),@"Action",formula?@selector(runModel:):@selector(openComparison:),c,NSMakeRect(NSWidth(rect)-196,7,109,28));
    c.run.enabled=NO; [w.contentView addSubview:c.run];
    NSButton *copy=win_make_button(bloodsnap_ui(@"复制",@"複製",@"Copy"),@"Copy",@selector(copyResult:),c,NSMakeRect(NSWidth(rect)-85,7,78,28));
    copy.autoresizingMask=c.run.autoresizingMask=NSViewMinXMargin;
    [w.contentView addSubview:copy];
    [w makeKeyAndOrderFront:nil];
    if (!formula) {
        CGFloat x=MIN(NSMinX(anchor),NSMaxX(w.screen.visibleFrame)-NSWidth(rect));
        x=MAX(x,NSMaxX(anchor)-NSWidth(rect));
        [w setFrameOrigin:NSMakePoint(x,NSMinY(w.frame))];
        [c.preview setFrameOrigin:NSMakePoint(NSMinX(anchor)-x,42)];
    }
    __weak BloodSnapImageResult *weak=c;
    bloodsnap_read_lines(image,^(NSArray<BloodSnapTextLine *> *lines){
        BloodSnapImageResult *owner=weak;
        if (!owner || owner!=imageResult) return;
        owner.preview.lines=lines;
        owner.run.enabled=formula || lines.count;
        if (!lines.count) {[owner showStatus:bloodsnap_ui(@"未识别到文字",@"未辨識到文字",@"No text found")];return;}
        if (formula) {
            owner.source.string=bloodsnap_math_text([[lines valueForKey:@"text"] componentsJoinedByString:@" "]);
            [owner showStatus:bloodsnap_ui(@"本机识别 · 可编辑源码或选择视觉模型",@"本機辨識 · 可編輯原始碼或選擇視覺模型",@"Local OCR · Edit the source or choose a vision model")];
            [owner render];
        } else if (mode==4) [owner openComparison:nil];
        else [owner runModel:nil];
    });
}
