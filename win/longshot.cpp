#include "media.h"
#include <algorithm>

namespace bloodsnap::win {
int LongshotSession::add_frame(HBITMAP frame) {
    BITMAP bm{};
    if (!GetObjectW(frame,sizeof bm,&bm)) return -1;
    int w=horizontal_ ? bm.bmHeight : bm.bmWidth;
    int h=horizontal_ ? bm.bmWidth : bm.bmHeight;
    if (w<16 || h<16 || (width_ && (w!=width_ || h!=height_))) return -1;
    if (1LL*w*h>32000000) return -2;
    BITMAPINFO info{};
    info.bmiHeader={sizeof(BITMAPINFOHEADER),bm.bmWidth,-bm.bmHeight,1,32,BI_RGB,0,0,0,0,0};
    std::vector<DWORD> next(w*h);
    HDC dc=GetDC(nullptr);
    int rows=GetDIBits(dc,frame,0,bm.bmHeight,next.data(),&info,DIB_RGB_COLORS);
    ReleaseDC(nullptr,dc);
    if (rows!=bm.bmHeight) return -1;
    if (horizontal_) {
        auto src=next;
        for(int y=0;y<h;++y) for(int x=0;x<w;++x) next[y*w+x]=src[x*h+y];
    }
    if (!width_) {
        width_=w; height_=h; pixels_.swap(next); return h;
    }
    const int base=length()-h;
    const DWORD* prev=pixels_.data()+base*w;
    // Ignore the edges (scrollbars) and the unused alpha byte in GDI captures.
    auto same=[&](int a,int b) {
        int misses=0;
        for(int x=w/20;x<w-w/20;x+=std::max(1,w/96))
            if (((prev[a*w+x]^next[b*w+x])&0xffffff) && ++misses>1) return false;
        return true;
    };
    std::vector<int> changed;
    const int step=std::max(1,h/240);
    for(int i=0;i<h;i+=step) if(!same(i,i)) changed.push_back(i);
    if(int(changed.size())<=h/step/100) return 0;
    // Score only rows that changed, so blank space and sticky bars cannot win alone.
    int best=0, shift=0, seam=0;
    for(int d=1;d<=h-h/5;++d) {
        int hits=0, misses=0, middle=0;
        for(int i:changed) {
            if(i>=h-d) break;
            if(same(i+d,i)) {
                ++hits;
                if(!middle || abs(2*i-h+d)<abs(2*middle-h+d)) middle=i;
            } else ++misses;
        }
        if(hits>best && hits>=4 && hits>=misses*3) { best=hits; shift=d; seam=middle; }
    }
    if(!shift) return -1;
    if(length()+shift>32768 || pixels_.size()+size_t(shift)*w>32000000) return -2;
    pixels_.resize(pixels_.size()+shift*w);
    std::copy(next.begin()+seam*w,next.end(),pixels_.begin()+(base+shift+seam)*w);
    return shift;
}

HBITMAP LongshotSession::image() const {
    if(!width_) return nullptr;
    int w=horizontal_ ? length() : width_, h=horizontal_ ? width_ : length();
    BITMAPINFO info{};
    info.bmiHeader={sizeof(BITMAPINFOHEADER),w,-h,1,32,BI_RGB,0,0,0,0,0};
    void* bits=nullptr;
    HBITMAP out=CreateDIBSection(nullptr,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    if(!out) return nullptr;
    auto dst=static_cast<DWORD*>(bits);
    if(horizontal_) {
        for(int y=0;y<h;++y) for(int x=0;x<w;++x) dst[y*w+x]=pixels_[x*h+y];
    } else std::copy(pixels_.begin(),pixels_.end(),dst);
    return out;
}
}
