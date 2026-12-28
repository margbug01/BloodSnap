#pragma once
#import <ApplicationServices/ApplicationServices.h>

static id bloodsnap_ax_attribute(AXUIElementRef element, CFStringRef key) {
    CFTypeRef result = NULL;
    if (AXUIElementCopyAttributeValue(element, key, &result) != kAXErrorSuccess) return nil;
    return CFBridgingRelease(result);
}

static void bloodsnap_index_element(AXUIElementRef element, CGPoint origin, CGRect window, NSMutableOrderedSet *index) {
    if (CFGetTypeID(element) != AXUIElementGetTypeID()) return;
    AXUIElementSetMessagingTimeout(element, 0.04f);
    CFArrayRef values = NULL;
    NSArray *keys = @[(__bridge id)kAXPositionAttribute, (__bridge id)kAXSizeAttribute];
    if (AXUIElementCopyMultipleAttributeValues(element, (__bridge CFArrayRef)keys, 0, &values) != kAXErrorSuccess) return;
    NSArray *pair = CFBridgingRelease(values);
    if (pair.count != 2) return;
    CGRect rect;
    if (CFGetTypeID((__bridge CFTypeRef)pair[0]) == AXValueGetTypeID() &&
        CFGetTypeID((__bridge CFTypeRef)pair[1]) == AXValueGetTypeID() &&
        AXValueGetValue((__bridge AXValueRef)pair[0], kAXValueCGPointType, &rect.origin) &&
        AXValueGetValue((__bridge AXValueRef)pair[1], kAXValueCGSizeType, &rect.size)) {
        rect = CGRectIntersection(window, CGRectOffset(rect, -origin.x, -origin.y));
        if (rect.size.width >= 8 && rect.size.height >= 8 &&
            rect.size.width * rect.size.height < window.size.width * window.size.height * .98)
            [index addObject:[NSValue valueWithRect:rect]];
    }
}

static NSArray<NSValue *> *bloodsnap_ax_index(pid_t pid, CGPoint point, CGPoint origin, CGRect window, BOOL prefetch) {
    if (!pid || !AXIsProcessTrusted()) return @[];
    AXUIElementRef app = AXUIElementCreateApplication(pid);
    if (!app) return @[];
    AXUIElementSetMessagingTimeout(app, 0.08f);
    AXUIElementRef hit = NULL;
    AXUIElementCopyElementAtPosition(app, point.x + origin.x, point.y + origin.y, &hit);
    CFRelease(app);
    id current = CFBridgingRelease(hit);
    NSMutableOrderedSet *index = [NSMutableOrderedSet orderedSet];
    NSMutableArray *parents = [NSMutableArray array];
    CFTimeInterval deadline = CACurrentMediaTime() + .055;
    for (int depth = 0; current && depth < 10 && CACurrentMediaTime() < deadline; depth++) {
        AXUIElementRef element = (__bridge AXUIElementRef)current;
        if (CFGetTypeID(element) != AXUIElementGetTypeID()) break;
        bloodsnap_index_element(element, origin, window, index);
        if (prefetch && depth > 0 && depth <= 3) [parents addObject:current];
        current = bloodsnap_ax_attribute(element, kAXParentAttribute);
    }
    // Resolve the hit's ancestors before spending any remaining time on neighboring controls.
    for (id parent in parents) {
        if (CACurrentMediaTime() >= deadline) break;
        CFArrayRef children = NULL;
        if (AXUIElementCopyAttributeValues((__bridge AXUIElementRef)parent, kAXChildrenAttribute, 0, 32, &children) != kAXErrorSuccess) continue;
        for (id child in CFBridgingRelease(children)) {
            if (CACurrentMediaTime() >= deadline) break;
            bloodsnap_index_element((__bridge AXUIElementRef)child, origin, window, index);
        }
    }
    return index.array;
}

static NSArray<NSValue *> *bloodsnap_local_snaps(NSArray<NSValue *> *snaps, CGPoint origin) {
    NSMutableArray *local = [NSMutableArray arrayWithCapacity:snaps.count];
    for (NSValue *v in snaps) [local addObject:[NSValue valueWithRect:NSOffsetRect(v.rectValue,-origin.x,-origin.y)]];
    return local;
}

static NSArray<NSValue *> *bloodsnap_snap_stack(NSArray<NSValue *> *index, NSPoint point, NSRect window) {
    NSMutableArray *stack = [NSMutableArray array];
    for (NSValue *item in index) if (NSPointInRect(point,item.rectValue)) [stack addObject:item];
    [stack sortUsingComparator:^NSComparisonResult(NSValue *a, NSValue *b) {
        CGFloat diff = NSWidth(a.rectValue)*NSHeight(a.rectValue)-NSWidth(b.rectValue)*NSHeight(b.rectValue);
        return diff < 0 ? NSOrderedAscending : diff > 0 ? NSOrderedDescending : NSOrderedSame;
    }];
    NSRect inner = NSZeroRect;
    NSUInteger count = 0;
    for (NSUInteger i = 0; i < stack.count; i++) {
        NSRect box = [stack[i] rectValue];
        if (NSEqualRects(box,window) || (count && (NSEqualRects(inner,box) || !NSContainsRect(box,inner)))) continue;
        stack[count++] = stack[i];
        inner = box;
    }
    [stack removeObjectsInRange:NSMakeRange(count,stack.count-count)];
    [stack addObject:[NSValue valueWithRect:window]];
    return stack;
}

// Require the same edge in neighboring scan lines so isolated text strokes do not become panels.
static int bloodsnap_scan_edge(const uint8_t *center, int stride, int cross, int maxDistance) {
    for (int distance = 1; distance <= maxDistance; distance++) {
        int votes = 0;
        for (int j = -4; j <= 4; j += 2) {
            const uint8_t *p = center + distance * stride + j * cross;
            int contrast = 0;
            for (int channel = 0; channel < 3; channel++) contrast += abs(p[channel] - p[channel - stride]);
            if (contrast > 48) votes++;
        }
        if (votes >= 4) return distance;
    }
    return 0;
}

static CGRect bloodsnap_visual_target(CGImageRef image, CGFloat scale, CGPoint point, CGRect scope) {
    CGRect sample = CGRectIntersection(CGRectMake(floor(point.x)-480, floor(point.y)-360, 960, 720), scope);
    int w = floor(sample.size.width), h = floor(sample.size.height);
    int x = floor(point.x - sample.origin.x), y = floor(point.y - sample.origin.y);
    if (x < 5 || y < 5 || x >= w-5 || y >= h-5) return CGRectZero;
    CGRect crop = CGRectMake(sample.origin.x * scale, sample.origin.y * scale, w * scale, h * scale);
    CGImageRef patch = CGImageCreateWithImageInRect(image, crop);
    if (!patch) return CGRectZero;
    CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
    CGContextRef ctx = CGBitmapContextCreate(NULL, w, h, 8, w*4, space, (CGBitmapInfo)kCGImageAlphaNoneSkipLast);
    CGColorSpaceRelease(space);
    if (!ctx) { CGImageRelease(patch); return CGRectZero; }
    CGContextSetInterpolationQuality(ctx, kCGInterpolationNone);
    CGContextDrawImage(ctx, CGRectMake(0,0,w,h), patch);
    CGImageRelease(patch);
    const uint8_t *center = (const uint8_t *)CGBitmapContextGetData(ctx) + (y*w+x)*4;
    int left = bloodsnap_scan_edge(center,-4,w*4,x), right = bloodsnap_scan_edge(center,4,w*4,w-x-1);
    int top = bloodsnap_scan_edge(center,-w*4,4,y), bottom = bloodsnap_scan_edge(center,w*4,4,h-y-1);
    CGContextRelease(ctx);
    if (!left || !right || !top || !bottom || left+right < 25 || top+bottom < 17) return CGRectZero;
    return CGRectMake(sample.origin.x+x-left+1, sample.origin.y+y-top+1, left+right-1, top+bottom-1);
}
