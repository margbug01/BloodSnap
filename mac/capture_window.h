#pragma once
#import <ScreenCaptureKit/ScreenCaptureKit.h>

// A padded transparent canvas keeps the shadow independent of the wallpaper and nearby windows.
static CGImageRef bloodsnap_shadow_window(CGImageRef source, CGFloat scale) {
    size_t w=CGImageGetWidth(source), h=CGImageGetHeight(source), pad=ceil(scale*40);
    CGColorSpaceRef space=CGImageGetColorSpace(source);
    if (!space || CGColorSpaceGetModel(space)!=kCGColorSpaceModelRGB || w+2*pad>16384 || h+2*pad>16384) return NULL;
    CGContextRef ctx=CGBitmapContextCreate(NULL,w+2*pad,h+2*pad,8,0,space,(CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    if (!ctx) return NULL;
    CGContextSetShadowWithColor(ctx,CGSizeMake(0,-7*scale),20*scale,[NSColor colorWithWhite:0 alpha:.36].CGColor);
    CGContextDrawImage(ctx,CGRectMake(pad,pad,w,h),source);
    CGImageRef result=CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    return result;
}

static void bloodsnap_window_image(pid_t pid, CGRect frame, CGFloat scale, void (^completion)(CGImageRef)) {
    if (@available(macOS 14.0,*)) {
        [SCShareableContent getShareableContentExcludingDesktopWindows:YES onScreenWindowsOnly:YES completionHandler:^(SCShareableContent *content, __unused NSError *error) {
            for (SCWindow *window in content.windows) {
                if (window.owningApplication.processID!=pid || !CGRectEqualToRect(window.frame,frame)) continue;
                SCContentFilter *filter=[[SCContentFilter alloc] initWithDesktopIndependentWindow:window];
                SCStreamConfiguration *config=[SCStreamConfiguration new];
                config.width=round(frame.size.width*scale);
                config.height=round(frame.size.height*scale);
                config.showsCursor=NO;
                config.ignoreGlobalClipSingleWindow=YES;
                config.ignoreShadowsSingleWindow=YES;
                config.shouldBeOpaque=NO;
                config.backgroundColor=NSColor.clearColor.CGColor;
                [SCScreenshotManager captureImageWithFilter:filter configuration:config completionHandler:^(CGImageRef image, __unused NSError *err) {
                    CGImageRef result=image ? bloodsnap_shadow_window(image,scale) : NULL;
                    dispatch_async(dispatch_get_main_queue(), ^{
                        completion(result);
                        if (result) CGImageRelease(result);
                    });
                }];
                return;
            }
            dispatch_async(dispatch_get_main_queue(), ^{ completion(NULL); });
        }];
    } else completion(NULL);
}
