// Build with scripts/check-longshot.sh. No desktop, pasteboard or UI access.
#import "../mac/mac_windows.m"
#include <assert.h>
#include <sys/resource.h>

static void checkExport(BOOL horizontal, uint32_t width, uint32_t length, BOOL legacy) {
    const size_t height=64, stride=width*4, bytes=stride*height;
    uint8_t *frame=malloc(bytes);
    assert(frame);
    for (size_t y=0; y<height; y++) for (size_t x=0; x<width; x++) {
        uint8_t *p=frame+y*stride+x*4;
        p[0]=x<width/2 ? 230 : 20; p[1]=y<32 ? 20 : 180; p[2]=30; p[3]=255;
    }
    for (uint32_t pos=height; pos<length;) {
        uint32_t add=MIN(height,length-pos);
        pos+=add;
        assert(!bloodsnap_mac_longshot_append(frame,stride*add,frame,bytes,1,width,pos-height,horizontal));
    }
    ls_raw=legacy ? nil : ls_exchange_file();
    ls_request.quality=.9;
    NSFileHandle *output=ls_exchange_file();
    int saved=dup(STDOUT_FILENO);
    assert(output && (legacy || ls_raw) && saved>=0 && dup2(output.fileDescriptor,STDOUT_FILENO)>=0);
    assert(!bloodsnap_mac_longshot_render(frame,bytes,frame,bytes,width,height,0,length-height,0,0,horizontal,2.0,0,NULL,0));
    assert(dup2(saved,STDOUT_FILENO)>=0);
    close(saved);
    free(frame);
    bloodsnap_mac_longshot_store_close();
    NSData *png=ls_map(output.fileDescriptor,UINT32_MAX);
    if (ls_raw) assert([ls_raw seekToEndOfFile]==(uint64_t)stride*length);
    NSURL *url=[NSURL fileURLWithPath:[NSTemporaryDirectory() stringByAppendingPathComponent:NSUUID.UUID.UUIDString]];
    assert(ls_save_jpeg(png,url));
    ls_raw=nil;
    CGImageSourceRef source=CGImageSourceCreateWithURL((__bridge CFURLRef)url,NULL);
    assert(source);
    CGImageRef image=CGImageSourceCreateImageAtIndex(source,0,NULL);
    assert(image && CGImageGetWidth(image)==(horizontal ? length : width) && CGImageGetHeight(image)==(horizontal ? width : length));
    if (width<=128) {
        NSBitmapImageRep *rep=[[NSBitmapImageRep alloc] initWithCGImage:image];
        assert([rep colorAtX:8 y:8].redComponent>.8);
        assert([rep colorAtX:horizontal ? 8 : width-8 y:horizontal ? width-8 : 8].redComponent<.2);
        assert([rep colorAtX:horizontal ? length-8 : 8 y:horizontal ? 8 : length-8].greenComponent>.6);
    }
    CGImageRelease(image);
    CFRelease(source);
    assert(!unlink(url.fileSystemRepresentation));
    fprintf(stderr,"verified %s JPEG %u x %u\n",legacy ? "ImageIO" : "mapped",horizontal ? length : width,horizontal ? width : length);
}

static void checkShortWrite(void) {
    uint8_t first[64*64*4], next[sizeof(first)], restored[sizeof(first)];
    memset(first,75,sizeof(first));
    memset(next,180,sizeof(next));
    assert(!bloodsnap_mac_longshot_append(first,sizeof(first),first,sizeof(first),1,64,64,0));
    struct rlimit original;
    assert(!getrlimit(RLIMIT_FSIZE,&original));
    struct rlimit small={sizeof(first)+1024,original.rlim_max};
    void (*previous)(int)=signal(SIGXFSZ,SIG_IGN);
    assert(previous!=SIG_ERR && !setrlimit(RLIMIT_FSIZE,&small));
    int status=bloodsnap_mac_longshot_append(next,sizeof(next),next,sizeof(next),2,64,128,0);
    assert(!setrlimit(RLIMIT_FSIZE,&original));
    signal(SIGXFSZ,previous);
    assert(status==BLOODSNAP_MAC_ERR_FAILED && bloodsnap_mac_longshot_worker_result()==LS_WRITE_ERROR);
    assert(!bloodsnap_mac_longshot_pop(restored,sizeof(restored)) && !memcmp(restored,first,sizeof(first)));
    bloodsnap_mac_longshot_store_close();
    fprintf(stderr,"verified failed append preserves prior undo frame\n");
}

int main(int argc,char **argv) { @autoreleasepool {
    if (argc>1) { checkExport(NO,1024,26000,!strcmp(argv[1],"legacy")); return 0; }
    checkExport(YES,97,65000,NO);
    checkExport(NO,97,65000,NO);
    checkShortWrite();
    [BloodSnapLongshotExporter ioError:ENOSPC];
    assert(bloodsnap_mac_longshot_worker_result()==LS_FULL);
    [BloodSnapLongshotExporter ioError:EACCES];
    assert(bloodsnap_mac_longshot_worker_result()==LS_WRITE_ERROR);
    return 0;
}}
