#pragma once
#import <AppKit/AppKit.h>
#import "ui_language.h"

typedef NS_ENUM(NSInteger, BloodSnapInkTool) {
    InkOff, InkPen, InkMarker, InkArrow, InkBox, InkEllipse, InkStep, InkText, InkSpotlight
};

@interface BloodSnapInkStroke : NSObject
@property(nonatomic) BloodSnapInkTool tool;
@property NSPoint start, end;
@property(nonatomic,strong) NSBezierPath *path;
@property(nonatomic,copy) NSString *label;
@property double fadeAt;
@end

@implementation BloodSnapInkStroke
- (void)paint:(NSRect)bounds opacity:(CGFloat)alpha {
    NSRect rect = NSMakeRect(MIN(_start.x,_end.x), MIN(_start.y,_end.y), fabs(_start.x-_end.x), fabs(_start.y-_end.y));
    NSBezierPath *shape = _path;
    NSColor *red = [NSColor.systemRedColor colorWithAlphaComponent:alpha];
    [red set];
    CGFloat width = 4;
    switch (_tool) {
        case InkOff: return;
        case InkMarker:
            width = 18;
            [[NSColor.systemYellowColor colorWithAlphaComponent:alpha * 0.45] set];
            break;
        case InkPen: break;
        case InkArrow: {
            shape = NSBezierPath.bezierPath;
            [shape moveToPoint:_start];
            [shape lineToPoint:_end];
            CGFloat angle = atan2(_start.y-_end.y, _start.x-_end.x);
            for (int i = -1; i <= 1; i += 2) {
                [shape moveToPoint:_end];
                [shape lineToPoint:NSMakePoint(_end.x + 15*cos(angle+i*0.5), _end.y + 15*sin(angle+i*0.5))];
            }
            break;
        }
        case InkBox: shape = [NSBezierPath bezierPathWithRect:rect]; break;
        case InkEllipse: shape = [NSBezierPath bezierPathWithOvalInRect:rect]; break;
        case InkStep: case InkText: {
            BOOL step = _tool == InkStep;
            NSDictionary *attrs = @{NSFontAttributeName:[NSFont boldSystemFontOfSize:step ? 16 : 22],
                NSForegroundColorAttributeName:step ? [NSColor.whiteColor colorWithAlphaComponent:alpha] : red};
            NSSize size = [_label sizeWithAttributes:attrs];
            if (step) {
                CGFloat radius = MAX(15, size.width/2+5);
                [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(_end.x-radius,_end.y-radius,2*radius,2*radius)] fill];
            }
            [_label drawAtPoint:NSMakePoint(_end.x-(step ? size.width/2 : 0),_end.y-size.height/2) withAttributes:attrs];
            return;
        }
        case InkSpotlight:
            shape = [NSBezierPath bezierPathWithRect:bounds];
            [shape appendBezierPathWithOvalInRect:rect];
            shape.windingRule = NSWindingRuleEvenOdd;
            [[NSColor.blackColor colorWithAlphaComponent:alpha * 0.55] set];
            [shape fill];
            return;
    }
    shape.lineWidth = width;
    shape.lineJoinStyle = NSLineJoinStyleRound;
    shape.lineCapStyle = NSLineCapStyleRound;
    [shape stroke];
}
@end

@interface BloodSnapRecordingInk : NSView
@property(nonatomic,strong) NSMutableArray<BloodSnapInkStroke *> *strokes;
@property(nonatomic,strong) BloodSnapInkStroke *draft;
@property(nonatomic,strong) NSTextField *text;
@property BOOL fade;
@property(nonatomic,copy) void (^changed)(void);
@property(nonatomic,strong) NSTimer *animation;
@property(nonatomic) BloodSnapInkTool tool;
@end

@implementation BloodSnapRecordingInk
- (BOOL)acceptsFirstMouse:(NSEvent *)event { (void)event; return YES; }
- (void)setTool:(BloodSnapInkTool)tool {
    _draft = nil;
    _tool = tool;
    self.window.ignoresMouseEvents = tool == InkOff;
    self.needsDisplay = YES;
    _text.hidden = tool != InkText;
}
- (void)undo:(id)sender {
    (void)sender;
    if (!_strokes.count) return;
    [_strokes removeLastObject];
    if (_changed) _changed();
    self.needsDisplay = YES;
}
- (void)clear:(id)sender {
    (void)sender;
    [_strokes removeAllObjects];
    if (_changed) _changed();
    _draft = nil;
    [_animation invalidate];
    _animation = nil;
    self.needsDisplay = YES;
}
- (void)mouseDown:(NSEvent *)event {
    if (_tool == InkOff || (_tool == InkText && !_text.stringValue.length)) return;
    if (!_strokes) _strokes = [NSMutableArray array];
    _draft = [BloodSnapInkStroke new];
    _draft.tool = _tool;
    _draft.start = _draft.end = [self convertPoint:event.locationInWindow fromView:nil];
    if (_tool == InkStep) {
        NSInteger index = 1;
        for (BloodSnapInkStroke *s in _strokes) if (s.tool == InkStep) index = s.label.integerValue + 1;
        _draft.label = @(index).stringValue;
    } else if (_tool == InkText) _draft.label = _text.stringValue;
    else if (_tool == InkPen || _tool == InkMarker) {
        _draft.path = NSBezierPath.bezierPath;
        [_draft.path moveToPoint:_draft.start];
    }
    self.needsDisplay = YES;
}
- (void)mouseDragged:(NSEvent *)event {
    if (!_draft) return;
    NSPoint previous = _draft.end;
    _draft.end = [self convertPoint:event.locationInWindow fromView:nil];
    if (_draft.path) {
        [_draft.path lineToPoint:_draft.end];
        NSRect segment = NSMakeRect(MIN(previous.x,_draft.end.x), MIN(previous.y,_draft.end.y),
                                    fabs(previous.x-_draft.end.x), fabs(previous.y-_draft.end.y));
        [self setNeedsDisplayInRect:NSInsetRect(segment,-11,-11)];
    } else self.needsDisplay = YES;
}
- (void)mouseUp:(NSEvent *)event {
    if (!_draft) return;
    [self mouseDragged:event];
    [_strokes addObject:_draft];
    if (_changed) _changed();
    if (_fade) {
        _draft.fadeAt = CACurrentMediaTime() + 2.6;
        if (!_animation) {
            __weak BloodSnapRecordingInk *weak = self;
            _animation = [NSTimer timerWithTimeInterval:1.0/30 repeats:YES block:^(NSTimer *timer) {
                BloodSnapRecordingInk *ink = weak;
                BOOL pending = NO;
                NSUInteger before = ink.strokes.count;
                double now = CACurrentMediaTime();
                for (NSInteger i = ink.strokes.count; i > 0; --i) {
                    double end = ink.strokes[i-1].fadeAt;
                    if (!end) continue;
                    if (now >= end) [ink.strokes removeObjectAtIndex:i-1];
                    else pending = YES;
                    if (now >= end-0.5) ink.needsDisplay = YES;
                }
                if (before != ink.strokes.count && ink.changed) ink.changed();
                if (!pending) { [timer invalidate]; ink.animation = nil; }
            }];
            [NSRunLoop.mainRunLoop addTimer:_animation forMode:NSRunLoopCommonModes];
        }
    }
    _draft = nil;
}
- (void)drawRect:(NSRect)dirty {
    NSRectFillUsingOperation(dirty, NSCompositingOperationClear);
    // WindowServer passes clicks through pixels with zero alpha.
    if (_tool != InkOff) {
        [[NSColor colorWithWhite:0 alpha:1.0/255] setFill];
        NSRectFill(dirty);
    }
    double now = CACurrentMediaTime();
    for (BloodSnapInkStroke *s in _strokes) {
        if (s.path && !NSIntersectsRect(NSInsetRect(s.path.bounds,-11,-11),dirty)) continue;
        CGFloat alpha = s.fadeAt ? MIN(1, MAX(0, (s.fadeAt-now)*2)) : 1;
        [s paint:self.bounds opacity:alpha];
    }
    [_draft paint:self.bounds opacity:1];
}
@end
