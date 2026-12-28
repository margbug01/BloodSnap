#pragma once
#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#import "save_location.h"

// One child per selection. Its stdin is an unlinked, seekable control file,
// reused for the small preview on success. stdout holds only the finished PNG.
typedef struct {
    uint32_t display;
    pid_t parent;
    CGRect bounds;
    double quality;
    bool jpeg;
} BloodSnapLongshotRequest;
enum { LS_CANCEL=0, LS_ERROR=1, LS_COPY=10, LS_SAVED=11, LS_FULL=12, LS_WRITE_ERROR=13, LS_INTERRUPTED=14 };
static NSURL *ls_save_url;
static NSFileHandle *ls_raw;
@interface BloodSnapLongshotExporter : NSObject
@end
static NSTask *ls_child;
static BloodSnapLongshotRequest ls_request;
static int ls_result=LS_ERROR;
static dispatch_source_t ls_parent_monitor;

static NSFileHandle *ls_exchange_file(void) {
    FILE *f=tmpfile();
    if (!f) return nil;
    int fd=dup(fileno(f));
    fclose(f);
    if (fd<0) return nil;
    fcntl(fd,F_SETFD,FD_CLOEXEC);
    return [[NSFileHandle alloc] initWithFileDescriptor:fd closeOnDealloc:YES];
}
static NSData *ls_map(int fd, size_t limit) {
    struct stat st;
    if (fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_size<=0 || (uint64_t)st.st_size>limit) return nil;
    void *bytes=mmap(NULL,st.st_size,PROT_READ,MAP_PRIVATE,fd,0);
    if (bytes==MAP_FAILED) return nil;
    return [[NSData alloc] initWithBytesNoCopy:bytes length:st.st_size deallocator:^(void *p,NSUInteger n){ munmap(p,n); }];
}
static void bloodsnap_longshot_io_error(int error) {
    ls_result=(error==ENOSPC || error==EDQUOT) ? LS_FULL : LS_WRITE_ERROR;
}
static void ls_report(int status) {
    if (status==LS_FULL) bloodsnap_feedback(bloodsnap_ui(@"磁盘空间不足，请腾出空间后重试",@"磁碟空間不足，請騰出空間後再試",@"Disk full. Free up space and try again."));
    else if (status==LS_WRITE_ERROR) bloodsnap_feedback(bloodsnap_ui(@"无法写入长截图，请检查文件夹权限和可用空间",@"無法寫入長截圖，請檢查資料夾權限和可用空間",@"Could not write the capture. Check folder access and free space."));
    else if (status==LS_INTERRUPTED) bloodsnap_feedback(bloodsnap_ui(@"长截图进程意外退出，请重新框选",@"長截圖程序意外退出，請重新框選",@"Scrolling capture exited unexpectedly. Select the area again."));
    else bloodsnap_feedback(bloodsnap_ui(@"长截图失败，请检查可用空间和录屏权限",@"長截圖失敗，請檢查可用空間和錄製權限",@"Scrolling capture failed. Check disk space and screen recording access."));
}
static void ls_error(void) { ls_report(LS_ERROR); }
static void ls_receive(NSFileHandle *output,NSFileHandle *control,int code,NSPasteboard *board,NSString *bundle) {
    NSData *png=ls_map(output.fileDescriptor,UINT32_MAX);
    NSData *small=ls_map(control.fileDescriptor,2*1024*1024);
    NSImage *thumb=small ? [[NSImage alloc] initWithData:small] : nil;
    if (!thumb || png.length<33 || memcmp(png.bytes,"\x89PNG\r\n\x1a\n",8)) { ls_error(); return; }
    BloodSnapCapture *item=nil;
    if (capture_limit) {
        CGImageRef image=[thumb CGImageForProposedRect:NULL context:nil hints:nil];
        if (image) item=[BloodSnapCapture capture:png mappedPreview:win_thumbnail_from_cgimage(image,240) ?: thumb];
    }
    BOOL copy=code==LS_COPY || bloodsnap_mac_copy_after_save();
    if (copy) {
        int32_t result;
        if (bloodsnap_projection(bundle)==3) {
            [board clearContents];
            result=bloodsnap_promise_png(board,png,nil,NO);
        } else result=bloodsnap_write_projection(board,bundle,png.bytes,png.length,NULL,0,3);
        if (result!=BLOODSNAP_MAC_OK) {
            bloodsnap_feedback(bloodsnap_ui(@"复制失败",@"複製失敗",@"Copy failed"));
            if (code==LS_COPY) return;
        }
    }
    if (capture_limit && item) {
        [capture_history insertObject:item atIndex:0];
        [capture_shelf insertObject:item atIndex:0];
        capture_refresh();
    }
    if (code==LS_COPY) {
        if (bloodsnap_mac_show_thumbnail()) win_quick_access_show_image(thumb,@"BloodSnap");
        const uint8_t *bytes=png.bytes;
        uint32_t w=0,h=0;
        memcpy(&w,bytes+16,4); memcpy(&h,bytes+20,4);
        bloodsnap_mac_event_push(BLOODSNAP_EVENT_OVERLAY_COPIED_META,ntohl(w),ntohl(h),0,0,0,0);
    } else bloodsnap_feedback(bloodsnap_ui(@"已保存长截图",@"已儲存長截圖",@"Scrolling capture saved"));
    bloodsnap_mac_reclaim_memory();
}
void bloodsnap_mac_longshot_shutdown(void) {
    NSTask *task=ls_child;
    ls_child=nil;
    if (task.running) [task terminate];
}
void bloodsnap_mac_longshot_launch(uint32_t display,CGRect bounds) {
    if (ls_child) { NSBeep(); return; }
    @autoreleasepool {
    NSFileHandle *control=ls_exchange_file(), *output=ls_exchange_file();
    NSString *bundle=NSWorkspace.sharedWorkspace.frontmostApplication.bundleIdentifier ?: @"";
    BloodSnapLongshotRequest request={display,getpid(),bounds,bloodsnap_mac_jpeg_quality(),bloodsnap_mac_save_as_jpeg()};
    if (!control || !output || pwrite(control.fileDescriptor,&request,sizeof(request),0)!=sizeof(request)) { ls_report(errno==ENOSPC || errno==EDQUOT ? LS_FULL : LS_WRITE_ERROR);return; }
    NSTask *task=[NSTask new];
    task.executableURL=NSBundle.mainBundle.executableURL;
    task.arguments=@[@"--longshot-worker"];
    task.standardInput=control; task.standardOutput=output;
    task.terminationHandler=^(NSTask *ended){
        dispatch_async(dispatch_get_main_queue(),^{ @autoreleasepool {
            ended.terminationHandler=nil;
            if (ls_child!=ended) return;
            ls_child=nil;
            int status=ended.terminationReason==NSTaskTerminationReasonExit ? ended.terminationStatus : LS_INTERRUPTED;
            if (status==LS_COPY || status==LS_SAVED) ls_receive(output,control,status,NSPasteboard.generalPasteboard,bundle);
            else if (status!=LS_CANCEL) ls_report(status);
        }});
    };
    ls_child=task;
    if (![task launchAndReturnError:nil]) { ls_child=nil; ls_error(); }
    }
}

int32_t bloodsnap_mac_longshot_worker_init(void) {
    @autoreleasepool {
        struct stat st;
        if (fstat(STDIN_FILENO,&st) || !S_ISREG(st.st_mode) || st.st_nlink || st.st_size!=sizeof(ls_request) ||
            fstat(STDOUT_FILENO,&st) || !S_ISREG(st.st_mode) || st.st_nlink || st.st_size ||
            pread(STDIN_FILENO,&ls_request,sizeof(ls_request),0)!=sizeof(ls_request)) return -1;
        CGRect r=ls_request.bounds;
        if (!ls_request.display || !CGDisplayIsActive(ls_request.display) || ls_request.parent<=1 || getppid()!=ls_request.parent ||
            !CGRectContainsRect(CGRectInset(CGDisplayBounds(ls_request.display),-1,-1),r) || r.size.width<32 || r.size.height<32) return -1;
        ls_parent_monitor=dispatch_source_create(DISPATCH_SOURCE_TYPE_PROC,ls_request.parent,DISPATCH_PROC_EXIT,dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0));
        if (!ls_parent_monitor) return -1;
        dispatch_source_set_event_handler(ls_parent_monitor,^{ _exit(LS_CANCEL); });
        dispatch_resume(ls_parent_monitor);
        if (getppid()!=ls_request.parent || !CGPreflightScreenCaptureAccess()) return -1;
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        [NSApp finishLaunching];
        NSData *idBytes=[@(ls_request.display).stringValue dataUsingEncoding:NSUTF8StringEncoding];
        return bloodsnap_mac_event_push_bytes(BLOODSNAP_EVENT_MENU_LONG_SHOT,llround(r.origin.x),llround(r.origin.y),llround(r.size.width),llround(r.size.height),idBytes.bytes,idBytes.length);
    }
}
@implementation BloodSnapLongshotExporter
+ (NSFileHandle *)rawFile { return ls_raw; }
+ (void)ioError:(int)error { bloodsnap_longshot_io_error(error); }
+ (BOOL)chooseFile {
    ls_save_url=bloodsnap_quick_save_url(ls_request.jpeg ? @"jpg" : @"png");
    if (!ls_save_url) {
        NSSavePanel *panel=NSSavePanel.savePanel;
        panel.directoryURL=bloodsnap_save_directory();
        panel.allowedContentTypes=ls_request.jpeg ? @[UTTypeJPEG,UTTypePNG] : @[UTTypePNG,UTTypeJPEG];
        panel.nameFieldStringValue=ls_request.jpeg ? @"BloodSnap.jpg" : @"BloodSnap.png";
        bloodsnap_activate();
        if ([panel runModal]!=NSModalResponseOK) { ls_result=LS_CANCEL; return NO; }
        ls_save_url=panel.URL;
    }
    ls_raw=nil;
    if (![ls_save_url.pathExtension.lowercaseString isEqual:@"png"]) {
        ls_raw=ls_exchange_file();
        if (!ls_raw) { bloodsnap_longshot_io_error(errno); return NO; }
    }
    return YES;
}
@end

static bool ls_save_jpeg(NSData *png,NSURL *url) {
    CGImageSourceRef source=CGImageSourceCreateWithData((__bridge CFDataRef)png,NULL);
    if (!source) return false;
    CGImageRef image=NULL;
    if (ls_raw) {
        NSDictionary *props=CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(source,0,NULL));
        size_t w=[props[(id)kCGImagePropertyPixelWidth] unsignedIntegerValue];
        size_t h=[props[(id)kCGImagePropertyPixelHeight] unsignedIntegerValue];
        NSData *pixels=ls_map(ls_raw.fileDescriptor,UINT32_MAX);
        if (w && h && w<=65000 && h<=65000 && pixels.length==w*h*4) {
            CGDataProviderRef provider=CGDataProviderCreateWithCFData((__bridge CFDataRef)pixels);
            CGColorSpaceRef cs=CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
            image=CGImageCreate(w,h,8,32,w*4,cs,(CGBitmapInfo)kCGImageAlphaNoneSkipLast,provider,NULL,false,kCGRenderingIntentDefault);
            CGColorSpaceRelease(cs);
            CGDataProviderRelease(provider);
        }
        if (!image) { CFRelease(source); return false; }
    }
    NSURL *temp=[[url URLByDeletingLastPathComponent] URLByAppendingPathComponent:NSUUID.UUID.UUIDString];
    CGImageDestinationRef target=CGImageDestinationCreateWithURL((__bridge CFURLRef)temp,CFSTR("public.jpeg"),1,NULL);
    bool ok=false;
    if (target) {
        NSDictionary *options=@{(id)kCGImageDestinationLossyCompressionQuality:@(ls_request.quality)};
        if (image) CGImageDestinationAddImage(target,image,(__bridge CFDictionaryRef)options);
        else CGImageDestinationAddImageFromSource(target,source,0,(__bridge CFDictionaryRef)options);
        ok=CGImageDestinationFinalize(target);
        CFRelease(target);
    }
    if (image) CGImageRelease(image);
    CFRelease(source);
    if (ok && !rename(temp.fileSystemRepresentation,url.fileSystemRepresentation)) return true;
    bloodsnap_longshot_io_error(errno);
    unlink(temp.fileSystemRepresentation);
    return false;
}
void bloodsnap_mac_longshot_committed(int32_t save) {
    @autoreleasepool {
        CGImageRef image=bloodsnap_mac_longshot_take_thumbnail();
        if (!image) return;
        NSBitmapImageRep *rep=[[NSBitmapImageRep alloc] initWithCGImage:image];
        CGImageRelease(image);
        NSData *thumb=[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
        if (!thumb.length) return;
        if (ftruncate(STDIN_FILENO,0) || pwrite(STDIN_FILENO,thumb.bytes,thumb.length,0)!=(ssize_t)thumb.length) {
            bloodsnap_longshot_io_error(errno);
            return;
        }
        if (!save) { ls_result=LS_COPY;return; }
        NSData *png=ls_map(STDOUT_FILENO,UINT32_MAX);
        if (!png || !ls_save_url) return;
        NSError *error=nil;
        if (ls_raw) {
            if (ls_save_jpeg(png,ls_save_url)) ls_result=LS_SAVED;
            ls_raw=nil;
        } else if ([png writeToURL:ls_save_url options:NSDataWritingAtomic error:&error]) ls_result=LS_SAVED;
        else ls_result=error.code==NSFileWriteOutOfSpaceError ? LS_FULL : LS_WRITE_ERROR;
    }
}
int32_t bloodsnap_mac_longshot_worker_result(void) { return ls_result; }
