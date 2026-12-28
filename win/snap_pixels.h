#pragma once
#include <windows.h>
#include <algorithm>
#include <cstdlib>
#include <vector>
#include "../ui/snap_blocks.h"

namespace windowSnap {
// A bounded, reusable patch of the frozen screenshot. The desktop bitmap is
// usually device-dependent. Copy in bulk instead of calling GetPixel per sample.
class Pixels {
    HDC dc{};
    HBITMAP bitmap{};
    HGDIOBJ old{};
    const BYTE* data{};
    RECT tile{};
    int stride{};

    bool load(HDC source, RECT bounds, POINT p) {
        if (!source || !PtInRect(&bounds, p)) return false;
        if (!dc) {
            int w = std::min<LONG>(1536, bounds.right - bounds.left);
            int h = std::min<LONG>(1152, bounds.bottom - bounds.top);
            BITMAPINFO info{};
            info.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
            void* bits = nullptr;
            dc = CreateCompatibleDC(source);
            bitmap = CreateDIBSection(source, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
            old = dc && bitmap ? SelectObject(dc, bitmap) : nullptr;
            if (!old) return false;
            stride = w * 4;
            data = static_cast<BYTE*>(bits);
        }
        if (!data) return false;
        LONG w = stride / 4, h = std::min<LONG>(1152, bounds.bottom - bounds.top);
        LONG x = std::clamp(p.x - w/2, bounds.left, bounds.right - w);
        LONG y = std::clamp(p.y - h/2, bounds.top, bounds.bottom - h);
        if (IsRectEmpty(&tile) || std::abs(x - tile.left) > w/6 || std::abs(y - tile.top) > h/6) {
            if (!BitBlt(dc, 0, 0, w, h, source, x, y, SRCCOPY)) return false;
            GdiFlush();
            tile = {x, y, x+w, y+h};
        }
        return true;
    }
    const BYTE* pixel(int x, int y) const { return data + (y-tile.top)*stride + (x-tile.left)*4; }
    static bool differs(const BYTE* a, const BYTE* b) {
        return std::abs(a[0]-b[0]) + std::abs(a[1]-b[1]) + std::abs(a[2]-b[2]) >= 42;
    }
    // Vote across parallel scan lines. Use the immediately adjacent pixel for
    // a crisp edge and a short baseline for antialiased borders and shadows.
    static int edge(const BYTE* center, int step, int across, int limit) {
        for (int i = 1; i <= limit; ++i) {
            const BYTE* q = center + i*step;
            int votes = 0;
            for (int j = -2; j <= 2; ++j) {
                auto v = q + j*across;
                if (differs(v, v-step) || (i > 2 && differs(v, v-3*step))) ++votes;
            }
            if (votes >= 4) return i;
        }
        return 0;
    }
    // Text and photographs also have strong local edges. Require the proposed
    // boundaries to continue away from the pointer on all four sides.
    bool supported(RECT r) const {
        int left = 0, right = 0, top = 0, bottom = 0;
        for (int k = 1; k <= 7; ++k) {
            int x = r.left + (r.right-r.left)*k/8, y = r.top + (r.bottom-r.top)*k/8;
            const BYTE *l = pixel(r.left-1,y), *b = pixel(x,r.bottom);
            const BYTE *t = pixel(x,r.top-1), *v = pixel(r.right,y);
            left += differs(l,l+4) || differs(l,l+12);
            right += differs(v,v-4) || differs(v,v-12);
            top += differs(t,t+stride) || differs(t,t+3*stride);
            bottom += differs(b,b-stride) || differs(b,b-3*stride);
        }
        return left >= 5 && right >= 5 && top >= 5 && bottom >= 5; // A row of buttons can cover half a side.
    }
public:
    Pixels() = default;
    Pixels(const Pixels&) = delete;
    Pixels& operator=(const Pixels&) = delete;
    ~Pixels() {
        if (old) SelectObject(dc,old);
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
    }
    RECT find(HDC source, RECT bounds, POINT p, RECT scope, UINT dpi) {
        if (IsRectEmpty(&scope) || !load(source,bounds,p) || !IntersectRect(&scope,&scope,&tile)) return {};
        int gap = std::clamp(MulDiv(2,dpi,96),2,5);
        int x = p.x, y = p.y;
        // Offset rays can pass around the label in a button or a card title.
        for (int shift : {0, 5*gap, -5*gap, 10*gap, -10*gap}) {
            int row = y + shift, column = x + shift;
            if (row < scope.top+2*gap || row >= scope.bottom-2*gap || column < scope.left+2*gap || column >= scope.right-2*gap) continue;
            auto hx = pixel(x,row), vy = pixel(column,y);
            int left = edge(hx,-4,gap*stride,x-scope.left);
            if (!left) continue;
            int right = edge(hx,4,gap*stride,scope.right-x-1);
            if (!right || left+right < 25) continue;
            int top = edge(vy,-stride,gap*4,y-scope.top);
            if (!top) continue;
            int bottom = edge(vy,stride,gap*4,scope.bottom-y-1);
            if (!bottom || top+bottom < 17) continue;
            RECT r{x-left+1,y-top+1,x+right,y+bottom};
            if (PtInRect(&r,{column,row}) && supported(r)) return r;
        }
        return {};
    }
    // Rectangles around inner, or around the pointer when nothing was found.
    // Stop at the first block. Uses the patch loaded by find.
    void enclosing(POINT p, RECT inner, RECT scope, UINT dpi, double windowArea, std::vector<RECT>& blocks) const {
        if (!data || !IntersectRect(&scope,&scope,&tile) || !PtInRect(&scope,p)) return;
        const int gap = std::clamp(MulDiv(2,dpi,96),2,5);
        const double scale = dpi / 96.0;
        const int w = scope.right-scope.left, h = scope.bottom-scope.top;
        if (IsRectEmpty(&inner)) inner = {p.x,p.y,p.x+1,p.y+1};
        OffsetRect(&inner,-scope.left,-scope.top);
        BSSnapBox box{int(inner.left),int(inner.top),int(inner.right),int(inner.bottom)};
        for (int i = 0; i < 6; ++i) {
            if (!bs_snap_enclose(pixel(scope.left,scope.top),stride,w,h,p.x-scope.left,p.y-scope.top,gap,box,&box)) return;
            if (!bs_snap_is_block((box.right-box.left)/scale,(box.bottom-box.top)/scale,windowArea)) continue;
            blocks.push_back({box.left+scope.left,box.top+scope.top,box.right+scope.left,box.bottom+scope.top});
            return;
        }
    }
};
} // namespace windowSnap
