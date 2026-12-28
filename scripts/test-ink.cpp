#include "../ui/annotation_geometry.h"
#include <cassert>
#include <cstdio>
#include <cmath>

int main() {
    static_assert(sizeof(BSInkBox) == 32 && sizeof(BSInkArrow) == 48);
    assert(bs_annotation_check() == 0);
    auto delta = bs_annotation_constrain(BSInkEllipse, -7, 9);
    assert(delta.x == -9 && delta.y == 9);
    assert(!bs_annotation_keep(BSInkRect, 0, 1) && bs_annotation_keep(BSInkStep, 0, 0));
    auto b = bs_annotation_rect(7.5, -6, -1.5, 8);
    assert(b.x == -1.5 && b.y == -6 && b.w == 9 && b.h == 14);
    const int handles[3][3] = {{0,1,2}, {7,8,3}, {6,5,4}};
    for (int y=0; y<3; ++y) for (int x=0; x<3; ++x) {
        int handle = bs_annotation_handle(20,20,60,60,40*x,40*y);
        assert(handle == handles[y][x]);
        auto crossed = bs_annotation_resize(handle,20,20,60,60,100*(1-x),100*(1-y),90,90);
        assert(crossed.x == (x==0 ? 60 : x==1 ? 20 : 0));
        assert(crossed.y == (y==0 ? 60 : y==1 ? 20 : 0));
        assert(crossed.w == (x==0 ? 30 : x==1 ? 40 : 20));
        assert(crossed.h == (y==0 ? 30 : y==1 ? 40 : 20));
    }
    auto pinch = bs_annotation_resize(0,20,20,60,60,40,40,90,90);
    assert(pinch.x==59 && pinch.y==59 && pinch.w==1 && pinch.h==1);
    auto move = bs_annotation_resize(8,20,20,60,60,-50,120,90,90);
    assert(move.x==0 && move.y==50 && move.w==40 && move.h==40);
    auto h = bs_annotation_arrow(10, 4, 10, 64, 4);
    assert(h.ax > 18 && h.bx < 2 && h.ay == 46 && h.by == 46 && h.nx == 10 && std::abs(h.ny - 52.3) < 1e-12);
    assert(bs_annotation_steps(3, 4) == 2 && bs_annotation_sample(9, -3, 1, 2) == 3);
    assert(bs_annotation_badge_radius(5) == 16 && bs_annotation_font_size(3) == 19);
    assert(bs_annotation_blur_radius(1) == 18 && bs_annotation_blur_radius(3) == 22);
    assert(std::abs(bs_annotation_highlight_width(3) - 14) < 1e-12 && bs_annotation_midpoint(2, 4) == 3);
    assert(bs_annotation_palette(2) == 0xffcc00 && bs_annotation_dark_text(1, .8, 0));
    const int digits[] = {BSInkText, BSInkRect, BSInkEllipse, BSInkArrowTool, BSInkLine,
                          BSInkPen, BSInkHighlight, BSInkStep, BSInkMosaic, BSInkBlur};
    for (int i = 0; i < 10; ++i) assert(bs_annotation_tool('0' + i, 0) == digits[i]);
    assert(bs_annotation_tool('D', 1) == BSInkHighlight && bs_annotation_tool('R', 1) == BSInkEllipse);
    assert(bs_annotation_tool('V', 0) == BSInkSelect && bs_annotation_tool('?', 0) < 0);
    std::puts("PASS Blood ink C ABI, bounds, arrow, stroke, style and shortcuts");
}
