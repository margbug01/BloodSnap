#pragma once
#include <stdint.h>

// C ABI of ink/annotation.blood. Coordinates and widths are logical points.
#ifdef __cplusplus
extern "C" {
#endif

typedef struct { double x, y; } BSInkDelta;
typedef struct { double x, y, w, h; } BSInkBox;
typedef struct { double ax, ay, bx, by, nx, ny; } BSInkArrow;

enum BSInkTool {
    BSInkSelect = 0, BSInkRect, BSInkEllipse, BSInkArrowTool, BSInkLine,
    BSInkPen, BSInkMosaic, BSInkBlur, BSInkStep, BSInkText, BSInkHighlight
};
BSInkDelta bs_annotation_constrain(int32_t kind, double dx, double dy);
int32_t bs_annotation_keep(int32_t kind, double dx, double dy);
int32_t bs_annotation_tool(int32_t ascii, int32_t shift);
uint32_t bs_annotation_palette(int32_t index);
int32_t bs_annotation_dark_text(double r, double g, double b);
int32_t bs_annotation_font_size(double width);
double bs_annotation_badge_radius(double width);
double bs_annotation_highlight_width(double width);
double bs_annotation_blur_radius(double width);
double bs_annotation_midpoint(double a, double b);
int32_t bs_annotation_steps(double dx, double dy);
double bs_annotation_sample(double start, double end, int32_t i, int32_t count);
BSInkBox bs_annotation_rect(double x1, double y1, double x2, double y2);
// Clockwise from top left (0..7), or the selection body (8).
int32_t bs_annotation_handle(double l, double t, double r, double b, double x, double y);
BSInkBox bs_annotation_resize(int32_t handle, double l, double t, double r, double b,
                              double dx, double dy, double width, double height);
BSInkArrow bs_annotation_arrow(double cx, double cy, double tx, double ty, double width);
uint8_t bs_annotation_check(void);

#ifdef __cplusplus
}
#endif
