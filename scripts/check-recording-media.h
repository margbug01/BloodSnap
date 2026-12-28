#import <mach/mach.h>

static double recordingFootprint(void) {
    task_vm_info_data_t info;
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    assert(task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&info, &count) == KERN_SUCCESS);
    return info.phys_footprint / 1048576.0;
}

static void waitForInput(AVAssetWriterInput *input) {
    double deadline = CACurrentMediaTime() + 5;
    while (!input.readyForMoreMediaData) {
        assert(CACurrentMediaTime() < deadline);
        usleep(200);
    }
}

static void sendSilentAudio(double host) {
    AudioStreamBasicDescription format = {48000, kAudioFormatLinearPCM, kLinearPCMFormatFlagIsSignedInteger | kLinearPCMFormatFlagIsPacked, 4, 1, 4, 2, 16, 0};
    CMAudioFormatDescriptionRef desc;
    assert(!CMAudioFormatDescriptionCreate(NULL,&format,0,NULL,0,NULL,NULL,&desc));
    CMBlockBufferRef data;
    static int16_t silence[1600][2];
    assert(!CMBlockBufferCreateWithMemoryBlock(NULL,silence,sizeof(silence),kCFAllocatorNull,NULL,0,sizeof(silence),0,&data));
    CMSampleBufferRef sample;
    assert(!CMAudioSampleBufferCreateReadyWithPacketDescriptions(NULL,data,desc,1600,CMTimeMakeWithSeconds(host,48000),NULL,&sample));
    waitForInput(g_recorder.micAudioInput);
    [g_recorder captureOutput:(id)NSNull.null didOutputSampleBuffer:sample fromConnection:(id)NSNull.null];
    waitForInput(g_recorder.sysAudioInput);
    [g_recorder stream:(id)NSNull.null didOutputSampleBuffer:sample ofType:SCStreamOutputTypeAudio];
    CFRelease(sample); CFRelease(data); CFRelease(desc);
}

static NSArray *mediaTracks(AVAsset *asset, AVMediaType type) {
    dispatch_semaphore_t loaded = dispatch_semaphore_create(0);
    __block NSArray *result;
    [asset loadTracksWithMediaType:type completionHandler:^(NSArray *tracks, NSError *err) {
        assert(!err); result = tracks; dispatch_semaphore_signal(loaded);
    }];
    assert(!dispatch_semaphore_wait(loaded, dispatch_time(DISPATCH_TIME_NOW, 5*NSEC_PER_SEC)));
    return result;
}

static void checkLargeInk(NSString *dir) {
    BloodSnapLiveRecorder *rec = [BloodSnapLiveRecorder new];
    rec.outputPath = [dir stringByAppendingPathComponent:@"ink.mp4"];
    rec->_fps = 120;
    assert(rec_open_writer(rec,3840,2160,NO,NO));
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    for (int i = 0; i < 120; ++i) @autoreleasepool {
        waitForInput(rec.videoInput);
        CVPixelBufferRef pb;
        assert(!CVPixelBufferPoolCreatePixelBuffer(NULL,rec.adaptor.pixelBufferPool,&pb));
        CVPixelBufferLockBaseAddress(pb,0);
        CGContextRef ctx = CGBitmapContextCreate(CVPixelBufferGetBaseAddress(pb),3840,2160,8,CVPixelBufferGetBytesPerRow(pb),space,
            (CGBitmapInfo)kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);
        [NSGraphicsContext saveGraphicsState];
        NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithCGContext:ctx flipped:NO];
        [NSColor.blackColor set];
        NSRectFill(NSMakeRect(0,0,3840,2160));
        BloodSnapInkStroke *stroke = [BloodSnapInkStroke new];
        stroke.tool = InkBox;
        stroke.start = NSMakePoint(600+i,750);
        stroke.end = NSMakePoint(2500,1540);
        [stroke paint:NSMakeRect(0,0,3840,2160) opacity:1];
        [NSGraphicsContext restoreGraphicsState];
        CGContextRelease(ctx);
        CVPixelBufferUnlockBaseAddress(pb,0);
        assert([rec.adaptor appendPixelBuffer:pb withPresentationTime:CMTimeMake(i,120)]);
        CVPixelBufferRelease(pb);
    }
    CGColorSpaceRelease(space);
    [rec.videoInput markAsFinished];
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    [rec.writer finishWritingWithCompletionHandler:^{ dispatch_semaphore_signal(done); }];
    assert(!dispatch_semaphore_wait(done,dispatch_time(DISPATCH_TIME_NOW,30*NSEC_PER_SEC)));
    assert(rec.writer.status == AVAssetWriterStatusCompleted && fabs(duration(rec.outputPath)-1) < 0.02);
    AVAsset *asset = [AVURLAsset URLAssetWithURL:[NSURL fileURLWithPath:rec.outputPath] options:nil];
    AVAssetReader *reader = [AVAssetReader assetReaderWithAsset:asset error:NULL];
    AVAssetTrack *video = mediaTracks(asset,AVMediaTypeVideo).firstObject;
    AVAssetReaderTrackOutput *output = [AVAssetReaderTrackOutput assetReaderTrackOutputWithTrack:video outputSettings:@{(id)kCVPixelBufferPixelFormatTypeKey:@(kCVPixelFormatType_32BGRA)}];
    [reader addOutput:output];
    assert([reader startReading]);
    int frames = 0;
    CMSampleBufferRef sample;
    while ((sample = [output copyNextSampleBuffer])) {
        CVPixelBufferRef pb = CMSampleBufferGetImageBuffer(sample);
        CVPixelBufferLockBaseAddress(pb,kCVPixelBufferLock_ReadOnly);
        uint8_t *row = (uint8_t *)CVPixelBufferGetBaseAddress(pb) + 1080*CVPixelBufferGetBytesPerRow(pb);
        assert(row[4*(600+frames)+2] > 140 && row[4*(610+frames)+2] < 60);
        CVPixelBufferUnlockBaseAddress(pb,kCVPixelBufferLock_ReadOnly);
        CFRelease(sample);
        frames++;
    }
    assert(frames == 120);
    printf("decoded 3840x2160 ink at 120 fps, %d frames\n",frames);
}

static void checkLargeGIF(NSString *dir) {
    NSString *path = [dir stringByAppendingPathComponent:@"large.mp4"];
    NSString *gif = [dir stringByAppendingPathComponent:@"large.gif"];
    BloodSnapLiveRecorder *rec = [BloodSnapLiveRecorder new];
    rec.outputPath = path;
    rec->_fps = 1;
    assert(rec_open_writer(rec,1920,1080,NO,NO));
    for (int i = 0; i <= 20; i++) @autoreleasepool {
        waitForInput(rec.videoInput);
        CVPixelBufferRef pb;
        assert(!CVPixelBufferPoolCreatePixelBuffer(NULL,rec.adaptor.pixelBufferPool,&pb));
        CVPixelBufferLockBaseAddress(pb,0);
        uint32_t *pixels = CVPixelBufferGetBaseAddress(pb);
        for (size_t y = 0; y < 1080; ++y) for (size_t x = 0; x < 1920; x++)
            pixels[y * CVPixelBufferGetBytesPerRow(pb)/4 + x] = x < 960 ? 0xffff0000 : (0xff000000 | (i*12));
        CVPixelBufferUnlockBaseAddress(pb,0);
        assert([rec.adaptor appendPixelBuffer:pb withPresentationTime:CMTimeMake(i,1)]);
        CVPixelBufferRelease(pb);
    }
    [rec.videoInput markAsFinished];
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    [rec.writer finishWritingWithCompletionHandler:^{ dispatch_semaphore_signal(done); }];
    assert(!dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 30*NSEC_PER_SEC)));
    assert(rec.writer.status == AVAssetWriterStatusCompleted);
    double base = recordingFootprint();
    __block double peak = base;
    dispatch_queue_t monitor = dispatch_queue_create("check.gif",DISPATCH_QUEUE_SERIAL);
    dispatch_source_t timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER,0,0,monitor);
    dispatch_source_set_timer(timer,DISPATCH_TIME_NOW,20*NSEC_PER_MSEC,0);
    dispatch_source_set_event_handler(timer,^{ peak = MAX(peak,recordingFootprint()); });
    dispatch_resume(timer);
    double start = CACurrentMediaTime();
    assert(!bloodsnap_mac_rec_export_clip(PATH_ARGS(path),PATH_ARGS(gif),0,20,1,0,0,0,0,1));
    dispatch_source_cancel(timer);
    dispatch_sync(monitor,^{});
    printf("1920x1080 GIF 240 frames %.2fs, base/peak %.2f/%.2f MiB\n",CACurrentMediaTime()-start,base,peak);
    CGImageSourceRef images = CGImageSourceCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:gif],NULL);
    assert(images && CGImageSourceGetCount(images) == 240);
    CGImageRef image = CGImageSourceCreateImageAtIndex(images,239,NULL);
    assert(image && CGImageGetWidth(image)==1920 && CGImageGetHeight(image)==1080);
    uint8_t rgb[8*4] = {0};
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = CGBitmapContextCreate(rgb,8,1,8,sizeof(rgb),space,(CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGContextDrawImage(ctx,CGRectMake(0,0,8,1),image);
    assert(rgb[0] > 220 && rgb[2] < 25 && rgb[28] < 30 && rgb[30] > 190);
    CGContextRelease(ctx); CGColorSpaceRelease(space); CGImageRelease(image); CFRelease(images);
    assert(peak-base < 384);
}

static void checkSyntheticSession(NSString *dir, BOOL longRun) {
    NSString *path = [dir stringByAppendingPathComponent:longRun ? @"hour.mp4" : @"audio.mp4"];
    NSString *snapshot = [dir stringByAppendingPathComponent:@"interrupted.mp4"];
    BloodSnapLiveRecorder *rec = g_recorder = [BloodSnapLiveRecorder new];
    rec.outputPath = path;
    rec->_fps = 30;
    assert(rec_open_writer(rec, 160, 90, !longRun, !longRun));
    int count = 30 * (longRun ? 3600 : 16);
    double host = ceil(CACurrentMediaTime()) + 1;
    double warm = 0, half = 0;
    for (int i = 0; i < count; ++i) @autoreleasepool {
        double now = host + i / 30.0;
        if (i == 90 || i == 150 || i == 300) {
            assert(rec_toggle_at(now) == 1);
            if (!longRun) sendSilentAudio(now + 0.2);
            host += 5;
            now += 5;
            assert(rec_toggle_at(now) == 0);
            if (!longRun) sendSilentAudio(now - 1);
        }
        waitForInput(rec.videoInput);
        CVPixelBufferRef pb;
        assert(!CVPixelBufferPoolCreatePixelBuffer(NULL,rec.adaptor.pixelBufferPool,&pb));
        CVPixelBufferLockBaseAddress(pb,0);
        memset(CVPixelBufferGetBaseAddress(pb), i % 255, CVPixelBufferGetBytesPerRow(pb)*90);
        CVPixelBufferUnlockBaseAddress(pb,0);
        CMVideoFormatDescriptionRef desc;
        assert(!CMVideoFormatDescriptionCreateForImageBuffer(NULL,pb,&desc));
        CMSampleBufferRef sample;
        CMSampleTimingInfo timing = {CMTimeMake(1,30), CMTimeMakeWithSeconds(now,60000), kCMTimeInvalid};
        assert(!CMSampleBufferCreateReadyWithImageBuffer(NULL,pb,desc,&timing,&sample));
        [rec stream:(id)NSNull.null didOutputSampleBuffer:sample ofType:SCStreamOutputTypeScreen];
        CFRelease(sample); CFRelease(desc); CVPixelBufferRelease(pb);
        if (!longRun) {
            rec->_micMuted = i>=120 && i<180;
            rec->_systemMuted = i>=210 && i<270;
            sendSilentAudio(now);
            if (i==150) assert(rec->_micEnd>4.99);
            if (i==240) assert(rec->_systemEnd>7.99);
        }
        if (i == 360 && !longRun) assert([NSFileManager.defaultManager copyItemAtPath:path toPath:snapshot error:NULL]);
        if (i == 1800) warm = recordingFootprint();
        if (i == count/2) half = recordingFootprint();
    }
    double end = recordingFootprint();
    uint32_t frames; double seconds; uint64_t token, bytes;
    assert(bloodsnap_mac_rec_stop_live(&frames,&seconds,&token,&bytes) == BLOODSNAP_MAC_OK);
    assert(frames == (uint32_t)count && fabs(seconds - count/30.0) < 0.01);
    assert(fabs(duration(path) - seconds) < 0.05);
    AVURLAsset *asset = [AVURLAsset URLAssetWithURL:[NSURL fileURLWithPath:path] options:nil];
    NSArray *audio = mediaTracks(asset,AVMediaTypeAudio);
    assert(audio.count == (longRun ? 0 : 2));
    for (AVAssetTrack *track in audio) {
        assert(fabs(CMTimeGetSeconds(track.timeRange.start)) < 0.05);
        assert(fabs(CMTimeGetSeconds(CMTimeRangeGetEnd(track.timeRange))-seconds) < 0.05);
    }
    if (longRun) {
        printf("synthetic %.1fs, %u frames, footprint 1/30/60 min %.2f/%.2f/%.2f MiB\n", seconds, frames, warm, half, end);
        assert(end - warm < 64 && end - half < 32);
        NSString *tail = [dir stringByAppendingPathComponent:@"tail.mp4"];
        assert(!bloodsnap_mac_rec_export_clip(PATH_ARGS(path), PATH_ARGS(tail), 3595,3599,2,0,0,0,0,0));
        assert(fabs(duration(tail)-2) < 0.05);
    } else {
        printf("synthetic %.1fs, %u frames, %lu audio tracks, recovered %.3fs\n",seconds,frames,audio.count,duration(snapshot));
        assert(duration(snapshot) > 0 && duration(snapshot) <= 12.1);
        NSString *mix = [dir stringByAppendingPathComponent:@"mix.mp4"];
        assert(!bloodsnap_mac_rec_export_clip(PATH_ARGS(path),PATH_ARGS(mix),1,15,2,0,0,0,0,0));
        printf("mix duration %.6f\n", duration(mix));
        assert(fabs(duration(mix)-7) < 0.05);
        AVURLAsset *mixed = [AVURLAsset URLAssetWithURL:[NSURL fileURLWithPath:mix] options:nil];
        assert(mediaTracks(mixed,AVMediaTypeAudio).count == 1);
    }
}
