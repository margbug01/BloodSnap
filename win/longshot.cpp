#define NOMINMAX
#include "media.h"
#include <algorithm>
#include <string>

namespace bloodsnap::win {
class LongshotSession {
public:
    enum class State { Ready, Capturing, Paused, Finished, Failed };
    bool begin(const RECT& region) { reset(); if(region.right-region.left<16||region.bottom-region.top<16) return false; bounds_=region; state_=State::Capturing; return true; }
    // Adds a frame and returns a user-facing state hint. Duplicate/unchanged frames are ignored.
    bool add_frame(HBITMAP frame, std::wstring* hint=nullptr) {
        if(state_!=State::Capturing && state_!=State::Paused) return false;
        if(!frame) return false;
        BITMAP b{}; if(!GetObjectW(frame,sizeof b,&b)||b.bmWidth<16||b.bmHeight<16) return false;
        if(!stitched_) { stitched_=duplicate(frame); height_=b.bmHeight; return stitched_!=nullptr; }
        // Conservative overlap estimate. A dynamic page can be continued manually without losing data.
        int overlap=std::min<int>(static_cast<int>(b.bmHeight/3),240);
        if(overlap<1) overlap=1;
        HDC dc=GetDC(nullptr), src=CreateCompatibleDC(dc), dst=CreateCompatibleDC(dc);
        if(!dc||!src||!dst){cleanup(dc,src,dst);return false;}
        HBITMAP out=CreateCompatibleBitmap(dc,b.bmWidth,height_+b.bmHeight-overlap); if(!out){cleanup(dc,src,dst);return false;}
        auto a=SelectObject(src,stitched_), c=SelectObject(dst,out); BitBlt(dst,0,0,b.bmWidth,height_,src,0,0,SRCCOPY); SelectObject(src,frame); BitBlt(dst,0,height_-overlap,b.bmWidth,b.bmHeight,src,0,0,SRCCOPY); SelectObject(src,a); SelectObject(dst,c); DeleteDC(src); DeleteDC(dst); ReleaseDC(nullptr,dc); DeleteObject(stitched_); stitched_=out; height_+=b.bmHeight-overlap;
        if(hint) *hint=L"已拼接 " + std::to_wstring(b.bmWidth) + L" × " + std::to_wstring(height_) + L" px · 可手动接管";
        return true;
    }
    void set_manual(bool manual) { if(state_==State::Capturing||state_==State::Paused) state_=manual?State::Paused:State::Capturing; }
    void finish() { if(state_==State::Capturing||state_==State::Paused) state_=State::Finished; }
    HBITMAP take() { HBITMAP p=stitched_; stitched_=nullptr; return p; }
    State state() const { return state_; }
    ~LongshotSession(){reset();}
private:
    RECT bounds_{}; HBITMAP stitched_=nullptr; int height_=0; State state_=State::Ready;
    static HBITMAP duplicate(HBITMAP b){return static_cast<HBITMAP>(CopyImage(b,IMAGE_BITMAP,0,0,LR_CREATEDIBSECTION));}
    static void cleanup(HDC d,HDC a,HDC c){if(a)DeleteDC(a);if(c)DeleteDC(c);if(d)ReleaseDC(nullptr,d);}
    void reset(){if(stitched_)DeleteObject(stitched_);stitched_=nullptr;height_=0;state_=State::Ready;}
};
} // namespace bloodsnap::win
