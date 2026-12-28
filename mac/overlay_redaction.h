#pragma once
#import <Vision/Vision.h>
#import <Accelerate/Accelerate.h>

static NSArray<NSRegularExpression *> *bloodsnap_sensitive_rules(void) {
    static NSArray *rules;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        NSArray *patterns = @[
            @"([a-zA-Z0-9._%+-]+)\\s?[@＠]\\s?[a-zA-Z0-9-]+(?:\\s?[.．]\\s?[a-zA-Z0-9-]+)*\\s?[.．]\\s?[a-zA-Z]{2,}",
            @"(?i)(?<![a-z0-9._%+-])([a-z0-9._%+-]{2,}?)\\s?[0OQ©®]\\s?(?:gmail|googlemail|outlook|hotmail|yahoo|icloud|qq|foxmail|163|126|yeah|sina|sohu|aliyun|protonmail|proton)\\s?\\.\\s?(?:com|cn|net|me)(?:\\.cn)?\\b",
            @"(?i)\\b(?:sk-[a-z0-9_-]{14,}|gh[pousr]_[a-z0-9]{18,}|AKIA[0-9a-z]{16}|AIza[0-9a-z_-]{28,}|xox[baprs]-[0-9a-z-]{10,}|Bearer\\s+[a-z0-9._-]{16,}|eyJ[a-z0-9_-]{10,}\\.[a-z0-9_-]{10,}\\.[a-z0-9_-]{10,})",
            @"(?<!\\d)[1-9]\\d{5}[\\s-]?(?:19|20)\\d{2}(?:0[1-9]|1[0-2])(?:0[1-9]|[12]\\d|3[01])[\\s-]?\\d{3}[\\dXxＸｘ](?!\\d)",
            @"(?<!\\d)(?:\\d{4}[\\s-]?){3}\\d{4}(?:[\\s-]?\\d{1,3})?(?!\\d)",
            @"(?<!\\d)(?:\\+?86[\\s-]?)?1[3-9]\\d[\\s-]?\\d{4}[\\s-]?\\d{4}(?!\\d)",
            @"(?<![\\d.])(?:(?:25[0-5]|2[0-4]\\d|1\\d\\d|[1-9]?\\d)\\.){3}(?:25[0-5]|2[0-4]\\d|1\\d\\d|[1-9]?\\d)(?![\\d.])"
        ];
        NSMutableArray *compiled = [NSMutableArray array];
        for (NSString *pattern in patterns)
            [compiled addObject:[NSRegularExpression regularExpressionWithPattern:pattern options:0 error:NULL]];
        rules = compiled.copy;
    });
    return rules;
}

static void bloodsnap_merge_sensitive_box(NSMutableArray<NSValue *> *boxes, CGRect box) {
    for (NSUInteger i = 0; i < boxes.count;) {
        CGRect other = boxes[i].rectValue, intersection = CGRectIntersection(box, other);
        CGFloat smaller = MIN(box.size.width * box.size.height, other.size.width * other.size.height);
        if (!CGRectIsNull(intersection) && intersection.size.width * intersection.size.height >= smaller * .4) {
            box = CGRectUnion(other, box);
            [boxes removeObjectAtIndex:i];
            i = 0;
        } else i++;
    }
    [boxes addObject:[NSValue valueWithRect:box]];
}

static NSArray<NSValue *> *bloodsnap_sensitive_boxes(NSArray<VNRecognizedTextObservation *> *observations, NSUInteger enhancedCount, CGRect content, CGFloat w, CGFloat h) {
    NSMutableArray<NSValue *> *boxes = [NSMutableArray array];
    NSMutableSet<NSString *> *names = [NSMutableSet set];
    NSMutableArray<VNRecognizedText *> *lines = [NSMutableArray array];
    NSMutableArray<VNRecognizedTextObservation *> *sources = [NSMutableArray array];
    NSUInteger enhancedLines = 0, index = 0;
    NSMutableArray<NSMutableIndexSet *> *matches = [NSMutableArray array];
    for (VNRecognizedTextObservation *observation in observations) {
        VNRecognizedText *line = [observation topCandidates:1].firstObject;
        NSString *text = line.string;
        BOOL enhanced = index++ < enhancedCount;
        if (!text.length) continue;
        if (enhanced) enhancedLines++;
        [sources addObject:observation];
        [lines addObject:line];
        NSMutableIndexSet *ranges = [NSMutableIndexSet indexSet];
        [matches addObject:ranges];
        for (NSRegularExpression *rule in bloodsnap_sensitive_rules()) {
            for (NSTextCheckingResult *hit in [rule matchesInString:text options:0 range:NSMakeRange(0, text.length)]) {
                NSString *value = [text substringWithRange:hit.range];
                if ([value isEqualToString:@"127.0.0.1"] || [value isEqualToString:@"0.0.0.0"]) continue;
                [ranges addIndexesInRange:hit.range];
                if (hit.numberOfRanges == 2) {
                    NSString *name = [text substringWithRange:[hit rangeAtIndex:1]].lowercaseString;
                    if (name.length >= 8 || (name.length >= 5 && [name rangeOfCharacterFromSet:NSCharacterSet.decimalDigitCharacterSet].location != NSNotFound))
                        [names addObject:name];
                }
            }
        }
    }
    // A second occurrence can have a misread @. Match only the same distinctive mailbox name.
    NSString *word = @"[a-z0-9._%+@＠©®-]";
    for (NSString *name in names) {
        BOOL numeric = [name rangeOfCharacterFromSet:NSCharacterSet.decimalDigitCharacterSet].location != NSNotFound;
        NSString *pattern = [NSString stringWithFormat:@"(?i)(?<!%@)%@(?:%@*\\.[a-z]{2,}%@*)%@(?!%@)", word,
                             [NSRegularExpression escapedPatternForString:name], word, word, numeric ? @"?" : @"", word];
        NSRegularExpression *regex = [NSRegularExpression regularExpressionWithPattern:pattern options:0 error:NULL];
        for (NSUInteger i = 0; i < lines.count; i++) {
            NSString *text = lines[i].string;
            for (NSTextCheckingResult *hit in [regex matchesInString:text options:0 range:NSMakeRange(0, text.length)])
                if (![matches[i] intersectsIndexesInRange:hit.range]) [matches[i] addIndexesInRange:hit.range];
        }
    }
    for (NSUInteger i = 0; i < lines.count; i++) {
        VNRecognizedText *line = lines[i];
        [matches[i] enumerateRangesUsingBlock:^(NSRange range, BOOL *stop) {
            (void)stop;
            VNRectangleObservation *location = [line boundingBoxForRange:range error:NULL];
            CGRect box = (location ?: sources[i]).boundingBox;
            if (i < enhancedLines) {
                box = CGRectMake((box.origin.x-content.origin.x)/content.size.width,
                                 (box.origin.y-content.origin.y)/content.size.height,
                                 box.size.width/content.size.width, box.size.height/content.size.height);
            }
            if (box.size.width <= .002 || box.size.height <= .002) return;
            box.origin.y = 1 - CGRectGetMaxY(box);
            box = CGRectIntersection(CGRectInset(box, -3 / w, -2 / h), CGRectMake(0, 0, 1, 1));
            if (!CGRectIsEmpty(box)) bloodsnap_merge_sensitive_box(boxes, box);
        }];
    }
    return boxes.copy;
}

static CGImageRef bloodsnap_new_ocr_detail(CGImageRef crop, CGRect *content) {
    size_t w = CGImageGetWidth(crop), h = CGImageGetHeight(crop), small = MIN(w,h), large = MAX(w,h);
    if (small < 4 || w*h > 32*1024*1024) return NULL;
    CGFloat scale = small < 90 || large < 420 ? 2.5 : small < 280 || large < 1100 ? 2 : large < 1700 ? 1.5 : 1;
    scale = MIN(scale,MAX(1,2400./large));
    w = lround(w*scale); h = lround(h*scale);
    size_t dy = MIN(32,MAX(16,lround(MIN(w,h)*.08))), dx = scale <= 1.05 && h >= 2*w ? 0 : dy;
    size_t W = w+2*dx, H = h+2*dy;
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef c = CGBitmapContextCreate(NULL,W,H,8,W*4,space,(CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(space);
    if (!c) return NULL;
    CGContextSetInterpolationQuality(c,kCGInterpolationHigh);
    CGContextDrawImage(c,CGRectMake(dx,dy,w,h),crop);
    // Sample the edge median so added margins match both dark and light screenshots.
    uint8_t *start = (uint8_t *)CGBitmapContextGetData(c) + 4*(dy*W+dx);
    CGFloat background[4] = {0,0,0,1};
    for (int channel=0;channel<3;channel++) {
        uint8_t hist[256] = {0};
        for (int i=0;i<8;i++) {
            size_t x=(w-1)*i/7, y=(h-1)*i/7;
            hist[start[4*x+channel]]++;
            hist[start[4*((h-1)*W+x)+channel]]++;
            hist[start[4*y*W+channel]]++;
            hist[start[4*(y*W+w-1)+channel]]++;
        }
        int seen=0;
        for (int k=0;k<256;k++) if ((seen+=hist[k]) > 16) { background[channel]=k/255.; break; }
    }
    CGContextSetBlendMode(c,kCGBlendModeDestinationOver);
    CGContextSetFillColor(c,background);
    CGContextFillRect(c,CGRectMake(0,0,W,H));
    *content = CGRectMake((CGFloat)dx/W,(CGFloat)dy/H,(CGFloat)w/W,(CGFloat)h/H);
    if (scale > 1.05) {
        int16_t kernel[] = {0,-1,0,-1,12,-1,0,-1,0};
        vImage_Buffer src = {CGBitmapContextGetData(c),H,W,W*4}, dst = {malloc(W*H*4),H,W,W*4};
        if (dst.data && vImageConvolve_ARGB8888(&src,&dst,NULL,0,0,kernel,3,3,8,NULL,kvImageEdgeExtend)==kvImageNoError)
            memcpy(src.data,dst.data,W*H*4);
        free(dst.data);
    }
    CGImageRef result = CGBitmapContextCreateImage(c);
    CGContextRelease(c);
    return result;
}

static NSArray<VNRecognizedTextObservation *> *bloodsnap_read_sensitive_lines(CGImageRef image) {
    VNRecognizeTextRequest *request = [VNRecognizeTextRequest new];
    request.recognitionLevel = VNRequestTextRecognitionLevelAccurate;
    request.usesLanguageCorrection = NO;
    request.recognitionLanguages = @[@"zh-Hans", @"en-US", @"zh-Hant"];
    request.minimumTextHeight = MIN(.006,6./CGImageGetHeight(image));
    VNImageRequestHandler *handler = [[VNImageRequestHandler alloc] initWithCGImage:image options:@{}];
    return [handler performRequests:@[request] error:NULL] ? request.results : nil;
}

// Only normalized top-left rectangles leave the local Vision worker.
static NSArray<NSValue *> *bloodsnap_sensitive_regions(CGImageRef crop, CGFloat scale) {
    CGRect content = CGRectMake(0,0,1,1);
    NSArray *enhanced;
    @autoreleasepool {
        CGImageRef detail = bloodsnap_new_ocr_detail(crop,&content);
        enhanced = detail ? bloodsnap_read_sensitive_lines(detail) : nil;
        CGImageRelease(detail);
    }
    NSArray *original = bloodsnap_read_sensitive_lines(crop);
    NSArray *lines = enhanced ? [enhanced arrayByAddingObjectsFromArray:original ?: @[]] : original;
    return lines ? bloodsnap_sensitive_boxes(lines, enhanced.count, content, CGImageGetWidth(crop) / scale, CGImageGetHeight(crop) / scale) : nil;
}
