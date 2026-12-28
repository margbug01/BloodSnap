#pragma once
#include <stdint.h>
#include <stdlib.h>

// Shared by both capture overlays. Pixels are 32-bit with color in the first
// three bytes. Boxes are half-open and use top-down coordinates.
typedef struct { int left, top, right, bottom; } BSSnapBox;

// A block is worth capturing on its own: a card, panel, image or dialog.
// Buttons, icons, labels and single rows are fragments of one. They stay
// available as a deeper level. Sizes are logical points.
static inline int bs_snap_is_block(double w, double h, double windowArea) {
    double least = windowArea * .01;
    if (least > 40000) least = 40000;
    return w >= 120 && h >= 64 && w * h >= least;
}

static inline int bs_snap_differs(const uint8_t *a, const uint8_t *b) {
    return abs(a[0]-b[0]) + abs(a[1]-b[1]) + abs(a[2]-b[2]) >= 42;
}

// Contrast across one side at a single sample. dx, dy point out of the box and
// x, y is the first pixel outside. The longer baseline finds soft borders.
static inline int bs_snap_crossing(const uint8_t *data, int stride, int x, int y, int dx, int dy) {
    const uint8_t *p = data + (long)y*stride + x*4;
    long in = -((long)dy*stride + dx*4);
    return bs_snap_differs(p, p+in) || bs_snap_differs(p, p+3*in);
}

// Grow from inner to the nearest rectangle whose four sides are continuous.
// A side found on a neighboring button or a line of text lacks support along
// the rest of its length, so only that side moves on to the next edge.
static inline int bs_snap_enclose(const uint8_t *data, int stride, int w, int h, int x, int y,
                                  int gap, BSSnapBox inner, BSSnapBox *result) {
    static const int dirs[4][2] = {{-1,0},{0,-1},{1,0},{0,1}};
    // The first pixel outside each side, starting clear of the inner border.
    int side[4] = {inner.left-5, inner.top-5, inner.right+4, inner.bottom+4};
    int moving[4] = {1,1,1,1};
    for (int pass = 0; pass < 96; ++pass) {
        for (int s = 0; s < 4; ++s) {
            if (!moving[s]) continue;
            int dx = dirs[s][0], dy = dirs[s][1], limit = dx ? w : h;
            for (;; side[s] += dx + dy) {
                if (side[s] < 0 || side[s] >= limit) return 0;
                int votes = 0;
                for (int j = -2; j <= 2; ++j) {
                    int px = dx ? side[s] : x + j*gap, py = dx ? y + j*gap : side[s];
                    if (px >= 0 && py >= 0 && px < w && py < h) votes += bs_snap_crossing(data,stride,px,py,dx,dy);
                }
                if (votes >= 4) break;
            }
        }
        int left = side[0]+1, top = side[1]+1, right = side[2], bottom = side[3], settled = 1;
        for (int s = 0; s < 4; ++s) {
            int dx = dirs[s][0], dy = dirs[s][1], support = 0;
            for (int k = 1; k <= 7; ++k) {
                int px = dx ? side[s] : left + (right-left)*k/8;
                int py = dx ? top + (bottom-top)*k/8 : side[s];
                support += bs_snap_crossing(data,stride,px,py,dx,dy);
            }
            moving[s] = support < 6;
            if (moving[s]) { side[s] += dx + dy; settled = 0; }
        }
        if (settled) {
            BSSnapBox box = {left,top,right,bottom};
            *result = box;
            return 1;
        }
    }
    return 0;
}
