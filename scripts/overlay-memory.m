// Exercise the native export path with deterministic synthetic 4K pixels.
#import "mac_overlay.m"
#import <libproc.h>
#import <sys/resource.h>

static void report(const char *phase) {
    struct rusage_info_v4 info = {0};
    assert(proc_pid_rusage(getpid(),RUSAGE_INFO_V4,(rusage_info_t *)&info)==0);
    printf("%s %.2f %.2f\n",phase,info.ri_phys_footprint/1048576.,info.ri_lifetime_max_phys_footprint/1048576.);
}
int main(void) { @autoreleasepool {
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
    report("idle");
    int rounds=getenv("BLOODSNAP_CAPTURE_STRESS") && !getenv("BLOODSNAP_MEMORY_STROKES") ? atoi(getenv("BLOODSNAP_CAPTURE_STRESS")) : 1;
    assert(rounds>=1 && rounds<=100);
    for (int round=1;round<=rounds;round++) {
    @autoreleasepool {
        CGColorSpaceRef cs=CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGContextRef c=CGBitmapContextCreate(NULL,3840,2160,8,3840*4,cs,(CGBitmapInfo)kCGImageAlphaPremultipliedLast);
        CGColorSpaceRelease(cs);
        for (int x=0;x<3840;x++) {
            CGContextSetRGBFillColor(c,x%256/255.,.4,.5,1);
            CGContextFillRect(c,CGRectMake(x,0,1,2160));
        }
        CGImageRef image=CGBitmapContextCreateImage(c);
        CGContextRelease(c);
        NSRect bounds=NSMakeRect(0,0,1920,1080);
        BloodSnapOverlayView *v=[[BloodSnapOverlayView alloc] initWithFrame:bounds cgImage:image scale:2 colorSpace:BLOODSNAP_CS_SRGB lang:BloodSnapLangZhHans snapRects:@[]];
        CGImageRelease(image);
        [v setValue:@YES forKey:@"hasSelection"];
        [v setValue:[NSValue valueWithRect:bounds] forKey:@"selectionRect"];
        [v syncSelectionChrome];
        report("selected");
        NSMutableArray *marks=[v valueForKey:@"annotations"];
        if (getenv("BLOODSNAP_MEMORY_STROKES")) {
            for (int i=0;i<100;i++) @autoreleasepool {
                [v checkpointAnnotations];
                BloodSnapOverlayAnnotation *stroke=[BloodSnapOverlayAnnotation new];
                stroke.tool=BloodSnapOverlayToolPen;
                NSMutableArray *points=[NSMutableArray array];
                for (int x=0;x<1000;x++) [points addObject:[NSValue valueWithPoint:NSMakePoint(x,i*10)]];
                stroke.points=points;
                [marks addObject:stroke];
            }
            report("history");
            [v restoreAnnotations:NO]; assert(marks.count==99);
            [v restoreAnnotations:YES]; assert(marks.count==100 && [[marks.lastObject points] count]==1000);
            [v releaseMediaResources];
            return 0;
        }
        for (int i=0;i<3;i++) {
            BloodSnapOverlayAnnotation *a=[BloodSnapOverlayAnnotation new];
            a.tool=i==0?BloodSnapOverlayToolMosaic:i==1?BloodSnapOverlayToolBlur:BloodSnapOverlayToolArrow;
            a.startPt=NSMakePoint(30,50+i*300); a.endPt=NSMakePoint(1600,290+i*300);
            [marks addObject:a];
        }
        [v refreshAnnotations];
        CGImageRef out=[v newFinishedImage];
        assert(out && CGImageGetWidth(out)==3840 && CGImageGetHeight(out)==2160);
        report("export");

        NSData *png=bloodsnap_overlay_encode_png_data(out,2);
        assert(png.length>0);
        if (getenv("BLOODSNAP_MEMORY_IMAGE")) assert([png writeToFile:@(getenv("BLOODSNAP_MEMORY_IMAGE")) atomically:YES]);
        CGImageRelease(out);
        [v releaseMediaResources];
    }
    [CATransaction flush];
    bloodsnap_mac_reclaim_memory();
    if (rounds>1) bloodsnap_mac_pump_events(5);
    report("released");
    if (rounds>1) {
        struct rusage_info_v4 info={0};
        assert(!proc_pid_rusage(getpid(),RUSAGE_INFO_V4,(rusage_info_t *)&info));
        assert(info.ri_phys_footprint<35*1048576ULL);
    }
    }
} }
