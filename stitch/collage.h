#pragma once
#include <stddef.h>
#include <stdint.h>

// C ABI of stitch/collage.blood.
#ifdef __cplusplus
extern "C" {
#endif

typedef struct { uint32_t width, height, exportWidth, exportHeight; } BSCollageSize;
// mode: 0 row of equal height, 1 column of equal width, 2 grid, 3 masonry. `sizes` holds width and
// height per image, `cells` receives x, y, width and height per image. An image is centered and
// fitted in its cell. Zero size for invalid input.
BSCollageSize bs_collage_layout(int32_t mode, uint32_t gap, uint32_t pad, const uint32_t *sizes, size_t sizeCount,
                                int32_t *cells, size_t cellCount);

#ifdef __cplusplus
}
#endif
