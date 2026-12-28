#pragma once
#include <stddef.h>
#include <stdint.h>

// C ABI of stitch/session.blood. Pixels are top-down 4-byte BGRA or RGBA without row
// padding, in screen orientation. Use a session only on the thread that created it.
#ifdef __cplusplus
extern "C" {
#endif

uint64_t bs_stitch_new(int32_t horizontal);
void bs_stitch_free(uint64_t session);
// Added length, zero for nothing new, -1 for lost overlap, -2 for size limit, -3 for invalid input.
int32_t bs_stitch_push(uint64_t session, const uint8_t *pixels, size_t size, uint32_t w, uint32_t h);
uint32_t bs_stitch_length(uint64_t session);
int32_t bs_stitch_can_undo(uint64_t session);
int32_t bs_stitch_undo(uint64_t session);
// Writes every step-th pixel. Both output sides are rounded up.
int32_t bs_stitch_render(uint64_t session, uint32_t step, uint8_t *out, size_t size);
// Zero when the linked runtime stitches a small page and lays out a collage correctly.
uint8_t bs_stitch_check(void);

#ifdef __cplusplus
}
#endif
