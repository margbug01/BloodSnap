// Synthetic OCR. Use the real persistent worker, without reading the user's screen or pasteboard.
#import "../mac/mac_vision_net.m"
#import <libproc.h>
#include <assert.h>
static double footprint(pid_t pid) {
    struct rusage_info_v4 info={0};
    return proc_pid_rusage(pid,RUSAGE_INFO_V4,(rusage_info_t *)&info) ? 0 : info.ri_phys_footprint/1048576.;
}
int main(void) { @autoreleasepool {
    [NSApplication sharedApplication];
    NSImage *image=[[NSImage alloc] initWithSize:NSMakeSize(720,320)];
    [image lockFocus]; [NSColor.whiteColor setFill]; NSRectFill(NSMakeRect(0,0,720,320));
    for (int i=0;i<8;i++) [@"BloodSnap 2026  Sample page  Printed Text" drawAtPoint:NSMakePoint(16,10+38*i) withAttributes:@{NSFontAttributeName:[NSFont systemFontOfSize:23],NSForegroundColorAttributeName:NSColor.blackColor}];
    [image unlockFocus];
    CGImageRef cg=[image CGImageForProposedRect:NULL context:nil hints:nil];
    CGColorSpaceRef cs=CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx=CGBitmapContextCreate(NULL,720,320,8,2880,cs,(CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(cs); CGContextDrawImage(ctx,CGRectMake(0,0,720,320),cg);
    uint8_t *pixels=CGBitmapContextGetData(ctx);
    pid_t child=-1;
    double warm=0;
    for (int i=1;i<=100;i++) {
        @autoreleasepool {
            uint64_t token=0,len=0;
            assert(!bloodsnap_mac_vision_ocr_persistent_rgba(pixels,720*320*4,720,320,1,&token,&len));
            NSArray *lines=bloodsnap_take_lines(token,len);
            assert(lines.count>=6);
            NSData *text=[[[lines valueForKey:@"text"] componentsJoinedByString:@"\n"] dataUsingEncoding:NSUTF8StringEncoding];
            assert(!bloodsnap_mac_ocr_window_show(pixels,720*320*4,720,320,NULL,0,text.bytes,text.length,text.bytes,text.length));
            bloodsnap_mac_ocr_window_close(); bloodsnap_mac_event_clear();
            pthread_mutex_lock(&g_vw_mu); child=g_vw_pid; pthread_mutex_unlock(&g_vw_mu);
            assert(child>0);
        }
        @autoreleasepool { bloodsnap_mac_pump_events(5); }
        if (i==1 || i%10==0) {
            bloodsnap_mac_reclaim_memory();
            double parent=footprint(getpid()),worker=footprint(child);
            assert(parent>0 && worker>0);
            printf("%d parent=%.2f worker=%.2f combined=%.2f MiB\n",i,parent,worker,parent+worker);
            if (i==20) warm=parent+worker;
            if (i==100) assert(parent+worker<warm+30);
        }
    }
    CGContextRelease(ctx);
    // Wait for the parent's reaper, not a racing second process-exit notification.
    pthread_mutex_lock(&g_vw_mu);
    assert(g_vw_exit && g_vw_pid==child);
    dispatch_group_t group=g_vw_exit;
    pthread_mutex_unlock(&g_vw_mu);
    CFTimeInterval start=CFAbsoluteTimeGetCurrent();
    assert(!dispatch_group_wait(group,dispatch_time(DISPATCH_TIME_NOW,8*NSEC_PER_SEC)));
    assert(waitpid(child,NULL,WNOHANG)==-1 && errno==ECHILD);
    printf("idle=%.2f s\n",CFAbsoluteTimeGetCurrent()-start);
    bloodsnap_mac_pump_events(200);
    pthread_mutex_lock(&g_vw_mu); assert(g_vw_pid==-1); pthread_mutex_unlock(&g_vw_mu);
    printf("Worker reaped, parent=%.2f MiB\n",footprint(getpid()));
} }
