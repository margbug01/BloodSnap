#include "media.h"
#include <cassert>
#include <gdiplus.h>
#include <cstdio>
using namespace bloodsnap::win;
int main() {
    assert(SUCCEEDED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)));
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token=0;
    assert(Gdiplus::GdiplusStartup(&token,&input,nullptr)==Gdiplus::Ok);
    BITMAPINFO bi{};
    bi.bmiHeader={sizeof(BITMAPINFOHEADER),320,-192,1,32,BI_RGB,0,0,0,0,0};
    void* bits=nullptr;
    auto frame=CreateDIBSection(nullptr,&bi,DIB_RGB_COLORS,&bits,nullptr,0);
    assert(frame);
    auto fill=[&](int dx,int dy){
        for(int y=0;y<192;y++) for(int x=0;x<320;x++)
            static_cast<DWORD*>(bits)[320*y+x]=((y+dy)<<12)+(x+dx);
    };
    for(bool horizontal:{false,true}) {
        LongshotSession shot(horizontal);
        fill(0,0);
        assert(shot.add_frame(frame)==(horizontal?320:192));
        assert(shot.add_frame(frame)==0);
        for(int shift:{47,102,163}) {
            fill(horizontal?shift:0,horizontal?0:shift);
            assert(shot.add_frame(frame)>0);
        }
        fill(1000,1000);
        assert(shot.add_frame(frame)==-1);
        auto image=shot.image(); BITMAP b{}; assert(GetObjectW(image,sizeof b,&b));
        assert(b.bmWidth==(horizontal?483:320) && b.bmHeight==(horizontal?192:355));
        for(int y=0;y<b.bmHeight;y++) for(int x=0;x<b.bmWidth;x++)
            assert((static_cast<DWORD*>(b.bmBits)[b.bmWidth*y+x]&0xffffff)==DWORD((y<<12)+x));
        DeleteObject(image);
        auto thumb = shot.image(90,70);
        assert(thumb && GetObjectW(thumb,sizeof b,&b));
        assert(b.bmWidth>0 && b.bmWidth<=90 && b.bmHeight>0 && b.bmHeight<=70);
        DeleteObject(thumb);
        assert(shot.canUndo() && shot.undo() && !shot.canUndo());
        assert(shot.width()==(horizontal?422:320) && shot.height()==(horizontal?192:294));
        image=shot.image(); assert(GetObjectW(image,sizeof b,&b));
        for(int y=0;y<b.bmHeight;y++) for(int x=0;x<b.bmWidth;x++)
            assert((static_cast<DWORD*>(b.bmBits)[b.bmWidth*y+x]&0xffffff)==DWORD((y<<12)+x));
        DeleteObject(image);
        fill(horizontal?163:0,horizontal?0:163);
        assert(shot.add_frame(frame)==0); // Do not immediately reappend a rejected frame.
    }
    for(auto format:{MediaFormat::GIF,MediaFormat::MP4}) {
        RecordingSession session;
        std::wstring error;
        assert(session.start({{0,0,320,192},10,format,format==MediaFormat::MP4},format==MediaFormat::GIF?L"test.gif":L"test.mp4",&error));
        ULONGLONG start=GetTickCount64();
        for(int i=0;i<10;i++) {
            auto now=GetTickCount64();
            if(now<start+i*100) Sleep(DWORD(start+i*100-now));
            for(int j=0;j<320*192;j++) static_cast<DWORD*>(bits)[j]=(j<320*96?0xff0000:0x0000ff)|(i*20<<8);
            assert(session.push_frame(frame,&error));
            if(format==MediaFormat::MP4) {
                short pcm[9600];
                for(int j=0;j<9600;++j) pcm[j]=(j/48)%2 ? -4000 : 4000;
                assert(session.push_audio(pcm,4800));
            }
        }
        assert(session.stop(&error));
    }
    DeleteObject(frame);
    Gdiplus::GdiplusShutdown(token);
    CoUninitialize();
    puts("PASS vertical + horizontal pixel comparison, duplicate and lost overlap, GIF + MP4");
}
