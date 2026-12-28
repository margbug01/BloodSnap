#include "media.h"
#include <algorithm>

namespace bloodsnap::win {
namespace {
int difference(DWORD a, DWORD b) {
    return std::max(abs(GetRValue(a)-GetRValue(b)),
                    std::max(abs(GetGValue(a)-GetGValue(b)), abs(GetBValue(a)-GetBValue(b))));
}

bool textured(const DWORD* p, int w) {
    return (((*p ^ p[-2*w]) | (*p ^ p[2*w])) & 0xffffff) != 0;
}

struct SampleRow {
    int y;
    std::vector<int> columns;
};

// Use changed, vertically textured pixels as landmarks. A fixed sidebar has no
// motion, and matching a margin of plain paper says nothing about displacement.
int displacement(const DWORD* prev, const DWORD* next, int w, int h, int& seam) {
    const int stride = std::max(1,h/200), edge = w/24;
    const int dx = std::max(1,w/112);
    std::vector<SampleRow> rows;
    int top=h, bottom=0, left=w, right=0, changes=0;
    for (int y=2; y<h-2; y+=stride) {
        SampleRow row{y,{}};
        int moved=0;
        for (int x=edge; x<w-edge; x+=dx) {
            int p=y*w+x;
            if (difference(prev[p],next[p])<=6) continue;
            ++moved;
            left=std::min(left,x);
            right=std::max(right,x);
            if (textured(next+p,w)) row.columns.push_back(x);
        }
        changes+=moved;
        if (moved<2) continue;
        top=std::min(top,y);
        bottom=y;
        if (row.columns.size()>16) {
            for (size_t i=0; i<16; ++i) row.columns[i]=row.columns[i*row.columns.size()/16];
            row.columns.resize(16);
        }
        if (row.columns.size()>=2) rows.push_back(std::move(row));
    }
    if (changes<std::max(8,(w/dx)*(h/stride)/300)) return 0;
    // A blinking caret, hover effect or small animated tile on an otherwise
    // stationary page must not disable automatic scrolling.
    if (bottom-top<h/3 && right-left<w/3) return 0;
    if (rows.size()<4) return -1;

    // Verify the local vertical pattern as well as the color. Cap each row's
    // votes so a changing video tile cannot outweigh an entire page of text.
    const int span=bottom-top+1;
    const int minOverlap=std::max(6,span/8);
    double best=0, runner=0;
    int shift=0;
    for (int d=1; d<=span-minOverlap; ++d) {
        int count=0, hits=0, middle=0;
        double quality=0;
        for (const auto& row:rows) {
            if (row.y+d>bottom) break;
            int votes=0, samples=int(row.columns.size());
            for (int x:row.columns) {
                const DWORD* b=next+row.y*w+x;
                const DWORD* a=prev+(row.y+d)*w+x;
                int error=difference(*a,*b);
                if (error>6) continue;
                error=std::max({error,difference(a[-2*w],b[-2*w]),difference(a[2*w],b[2*w])});
                if (error<=6) votes+=8-error;
            }
            ++count;
            quality+=double(votes)/(8*samples);
            if (votes>=4*samples) {
                ++hits;
                if (!middle || abs(2*row.y-top-bottom+d)<abs(2*middle-top-bottom+d)) middle=row.y;
            }
        }
        if (hits<4 || hits*3<count*2) continue;
        double score=quality/count;
        if (score>best) {
            runner=best;
            best=score;
            shift=d;
            seam=middle;
        } else runner=std::max(runner,score);
    }
    if (!shift || best-runner<=0.015) return -1;

    // Similar lines of text can agree on spacing while the words differ. Check
    // the winner on a denser grid, including strokes not used in the search.
    int verified=0, total=0;
    for (int y=top; y+shift<=bottom; y+=std::max(1,h/600)) {
        for (int x=edge; x<w-edge; x+=std::max(1,w/480)) {
            int p=y*w+x;
            if (difference(prev[p],next[p])<=6) continue;
            if (!textured(next+p,w)) continue;
            ++total;
            if (difference(prev[p+shift*w],next[p])<=6) ++verified;
        }
    }
    return total>=8 && verified*10>=total*9 ? shift : -1;
}
} // namespace

int LongshotSession::add_frame(HBITMAP frame) {
    BITMAP bm{};
    if (!GetObjectW(frame,sizeof bm,&bm)) return -3;
    int w=horizontal_ ? bm.bmHeight : bm.bmWidth;
    int h=horizontal_ ? bm.bmWidth : bm.bmHeight;
    if (w<16 || h<16 || (width_ && (w!=width_ || h!=height_))) return -3;
    if (h>32768 || 1LL*w*h>32000000) return -2;
    BITMAPINFO info{};
    info.bmiHeader={sizeof(BITMAPINFOHEADER),bm.bmWidth,-bm.bmHeight,1,32,BI_RGB,0,0,0,0,0};
    std::vector<DWORD> next(w*h);
    HDC dc=GetDC(nullptr);
    int rows=GetDIBits(dc,frame,0,bm.bmHeight,next.data(),&info,DIB_RGB_COLORS);
    ReleaseDC(nullptr,dc);
    if (rows!=bm.bmHeight) return -3;
    if (horizontal_) {
        auto src=next;
        for(int y=0;y<h;++y) for(int x=0;x<w;++x) next[y*w+x]=src[x*h+y];
    }
    if (!width_) {
        width_=w; height_=h; pixels_=next; reference_.swap(next); return h;
    }
    if (!canUndo() && !alternate_.empty()) {
        if (std::equal(next.begin(), next.end(), alternate_.begin(), [](DWORD a, DWORD b) {
            return difference(a,b)<=6;
        })) return 0;
        alternate_.clear();
    }
    const int base=length()-h;
    int seam=0;
    int shift=displacement(reference_.data(),next.data(),w,h,seam);
    if (shift<=0) return shift;
    if(length()+shift>32768 || pixels_.size()+size_t(shift)*w>32000000) return -2;
    // The stitch replaces part of the last viewport as well as appending rows.
    // A single undo checkpoint only needs the overwritten tail, not the canvas.
    const int cut=(base+shift+seam)*w;
    overwritten_.assign(pixels_.begin()+cut,pixels_.end());
    pixels_.resize(pixels_.size()+shift*w);
    std::copy(next.begin()+seam*w,next.end(),pixels_.begin()+cut);
    alternate_.swap(reference_);
    reference_.swap(next);
    lastShift_=shift;
    return shift;
}

bool LongshotSession::undo() {
    if (!canUndo()) return false;
    pixels_.resize(pixels_.size()-lastShift_*width_);
    std::copy(overwritten_.begin(),overwritten_.end(),pixels_.end()-overwritten_.size());
    alternate_.swap(reference_);
    lastShift_=0;
    return true;
}

HBITMAP LongshotSession::image(int maxWidth, int maxHeight) const {
    if(!width_) return nullptr;
    int w=width(), h=height();
    if(maxWidth>0 && maxHeight>0) {
        double scale=std::min({1., double(maxWidth)/w, double(maxHeight)/h});
        w=std::max(1,int(w*scale+.5));
        h=std::max(1,int(h*scale+.5));
    }
    BITMAPINFO info{};
    info.bmiHeader={sizeof(BITMAPINFOHEADER),w,-h,1,32,BI_RGB,0,0,0,0,0};
    void* bits=nullptr;
    HBITMAP out=CreateDIBSection(nullptr,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    if(!out) return nullptr;
    auto dst=static_cast<DWORD*>(bits);
    // Sample directly in the canvas orientation. A preview must never allocate
    // a second full-length image or transpose the entire horizontal canvas.
    if (w!=width() || h!=height()) {
        for (int y=0;y<h;++y) {
            int sy=int((2LL*y+1)*height()/(2*h));
            for (int x=0;x<w;++x) {
                int sx=int((2LL*x+1)*width()/(2*w));
                dst[y*w+x]=pixels_[horizontal_ ? sx*width_+sy : sy*width_+sx];
            }
        }
    } else if(horizontal_) {
        for(int y=0;y<h;++y) for(int x=0;x<w;++x) dst[y*w+x]=pixels_[x*h+y];
    } else std::copy(pixels_.begin(),pixels_.end(),dst);
    return out;
}
}
