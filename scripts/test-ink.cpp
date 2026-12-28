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
    auto h = bs_annotation_arrow(10, 4, 10, 64, 4);
    assert(h.ax > 18 && h.bx < 2 && h.ay == 46 && h.by == 46 && h.nx == 10 && std::abs(h.ny - 52.3) < 1e-12);
    assert(bs_annotation_steps(3, 4) == 2 && bs_annotation_sample(9, -3, 1, 2) == 3);
    assert(bs_annotation_badge_radius(5) == 16 && bs_annotation_font_size(3) == 19);
    assert(std::abs(bs_annotation_highlight_width(3) - 14) < 1e-12 && bs_annotation_midpoint(2, 4) == 3);
    assert(bs_annotation_palette(2) == 0xffcc00 && bs_annotation_dark_text(1, .8, 0));
    const int digits[] = {BSInkText, BSInkRect, BSInkEllipse, BSInkArrowTool, BSInkLine,
                          BSInkPen, BSInkHighlight, BSInkStep, BSInkMosaic, BSInkBlur};
    for (int i = 0; i < 10; ++i) assert(bs_annotation_tool('0' + i, 0) == digits[i]);
    assert(bs_annotation_tool('D', 1) == BSInkHighlight && bs_annotation_tool('R', 1) == BSInkEllipse);
    assert(bs_annotation_tool('V', 0) == BSInkSelect && bs_annotation_tool('?', 0) < 0);
    std::puts("PASS Blood ink C ABI, bounds, arrow, stroke, style and shortcuts");
}
