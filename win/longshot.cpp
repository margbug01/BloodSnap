#include "media.h"
#include "../stitch/session.h"
#include <algorithm>
#include <utility>

// GDI bitmaps in and out of the shared stitcher in core/scroll_session.blood.
namespace bloodsnap::win {
LongshotSession::LongshotSession(bool horizontal): session_(bs_stitch_new(horizontal)), horizontal_(horizontal) {}
LongshotSession::~LongshotSession() { if (session_) bs_stitch_free(session_); }
LongshotSession::LongshotSession(LongshotSession&& other) noexcept
    : session_(std::exchange(other.session_,0)), horizontal_(other.horizontal_), breadth_(other.breadth_) {}
LongshotSession& LongshotSession::operator=(LongshotSession&& other) noexcept {
    std::swap(session_,other.session_);
    std::swap(horizontal_,other.horizontal_);
    std::swap(breadth_,other.breadth_);
    return *this;
}

int LongshotSession::add_frame(HBITMAP frame) {
    BITMAP bm{};
    if (!GetObjectW(frame,sizeof bm,&bm)) return -3;
    BITMAPINFO info{};
    info.bmiHeader={sizeof(BITMAPINFOHEADER),bm.bmWidth,-bm.bmHeight,1,32,BI_RGB,0,0,0,0,0};
    std::vector<DWORD> pixels(size_t(bm.bmWidth)*bm.bmHeight);
    HDC dc=GetDC(nullptr);
    int rows=GetDIBits(dc,frame,0,bm.bmHeight,pixels.data(),&info,DIB_RGB_COLORS);
    ReleaseDC(nullptr,dc);
    if (rows!=bm.bmHeight) return -3;
    int added=bs_stitch_push(session_,reinterpret_cast<const uint8_t*>(pixels.data()),pixels.size()*4,bm.bmWidth,bm.bmHeight);
    if (!breadth_ && added>0) breadth_=horizontal_ ? bm.bmHeight : bm.bmWidth;
    return added;
}

int LongshotSession::length() const { return int(bs_stitch_length(session_)); }
bool LongshotSession::canUndo() const { return bs_stitch_can_undo(session_); }
bool LongshotSession::undo() { return bs_stitch_undo(session_); }

HBITMAP LongshotSession::image(int maxWidth, int maxHeight) const {
    if (!breadth_) return nullptr;
    int step=1;
    if (maxWidth>0 && maxHeight>0)
        step=std::max({1,(width()+maxWidth-1)/maxWidth,(height()+maxHeight-1)/maxHeight});
    const int w=(width()+step-1)/step, h=(height()+step-1)/step;
    BITMAPINFO info{};
    info.bmiHeader={sizeof(BITMAPINFOHEADER),w,-h,1,32,BI_RGB,0,0,0,0,0};
    void* bits=nullptr;
    HBITMAP out=CreateDIBSection(nullptr,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    if (!out) return nullptr;
    if (bs_stitch_render(session_,step,static_cast<uint8_t*>(bits),size_t(w)*h*4)) return out;
    DeleteObject(out);
    return nullptr;
}
}
