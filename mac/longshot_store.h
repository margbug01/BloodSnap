// One live canvas per worker. Only the main thread touches its anonymous files.
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/sysctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

enum { LS_MAX_ROWS = 65000, LS_MAX_WIDTH = 16384, LS_BAND = 16 };

static int32_t ls_io_error(void) {
    int error = errno;
    [ls_exporter() ioError:error];
    return BLOODSNAP_MAC_ERR_FAILED;
}

static bool ls_has_space(int fd, uint64_t bytes) {
    struct statfs fs;
    if (!fstatfs(fd, &fs) && (uint64_t)fs.f_bavail * fs.f_bsize < bytes) {
        errno = ENOSPC;
        return false;
    }
    return true;
}
static FILE *ls_up, *ls_down, *ls_history[16];
static size_t ls_count;

void bloodsnap_mac_longshot_store_close(void) {
    if (ls_up) fclose(ls_up);
    if (ls_down) fclose(ls_down);
    ls_up = ls_down = NULL;
    while (ls_count) fclose(ls_history[--ls_count]);
}

int32_t bloodsnap_mac_longshot_pressure(void) {
    int level = 0;
    size_t size = sizeof(level);
    return sysctlbyname("kern.memorystatus_vm_pressure_level", &level, &size, NULL, 0) == 0 && level > 1;
}

static bool ls_write(int fd, const void *data, size_t n) {
    const uint8_t *p = data;
    while (n) {
        ssize_t wrote = write(fd, p, n);
        if (wrote < 0 && errno == EINTR) continue;
        if (wrote <= 0) return false;
        p += wrote;
        n -= wrote;
    }
    return true;
}

int32_t bloodsnap_mac_longshot_append(const uint8_t *strip, uint64_t bytes, const uint8_t *frame,
                                 uint64_t frame_bytes, uint64_t keep, uint32_t width, int32_t top, int32_t horizontal) {
    size_t stride = (size_t)width * 4;
    size_t end = llabs(top);
    if (!strip || !frame || !stride || width > LS_MAX_WIDTH || !bytes || bytes % stride || bytes > end * stride || end > LS_MAX_ROWS ||
        !frame_bytes || frame_bytes > BLOODSNAP_MAC_MAX_BUF_BYTES || !keep || keep > 16 || keep > ls_count + 1)
        return BLOODSNAP_MAC_ERR_INVALID_ARG;
    FILE **side = top < 0 ? &ls_up : &ls_down;
    if (!*side) *side = tmpfile();
    if (!*side) return ls_io_error();
    int fd = fileno(*side);
    if (!ls_has_space(fd, bytes + frame_bytes)) return ls_io_error();
    size_t rows = bytes / stride;
    // Grow outwards from the first midpoint. Horizontal storage groups columns
    // into bands so exporting each band only faults in the rows it needs.
    size_t band = horizontal ? LS_BAND : width;
    size_t batch = MIN(rows, 1024 * 1024 / (band * 4));
    uint8_t *tile = malloc(band * 4 * batch);
    if (!tile) return BLOODSNAP_MAC_ERR_FAILED;
    bool ok = true;
    for (size_t x = 0; ok && x < width; x += band) {
        size_t pitch = MIN(band, width - x) * 4;
        off_t offset = x * 4 * LS_MAX_ROWS + (end - rows) * pitch;
        ok = lseek(fd, offset, SEEK_SET) >= 0;
        for (size_t start = 0; ok && start < rows; start += batch) {
            size_t count = MIN(batch, rows - start);
            for (size_t i = 0; i < count; ++i) {
                size_t y = top < 0 ? rows - 1 - start - i : start + i;
                memcpy(tile + i * pitch, strip + y * stride + x * 4, pitch);
            }
            ok = ls_write(fd, tile, count * pitch);
        }
    }
    free(tile);
    if (!ok) return ls_io_error();
    FILE *undo = tmpfile();
    if (!undo) return ls_io_error();
    if (!ls_write(fileno(undo), frame, frame_bytes)) {
        int32_t failure = ls_io_error();
        fclose(undo);
        return failure;
    }
    while (ls_count >= keep) {
        fclose(ls_history[0]);
        --ls_count;
        memmove(ls_history, ls_history + 1, ls_count * sizeof(FILE *));
    }
    ls_history[ls_count++] = undo;
    return BLOODSNAP_MAC_OK;
}

int32_t bloodsnap_mac_longshot_pop(uint8_t *frame, uint64_t bytes) {
    if (!frame || !bytes || bytes > BLOODSNAP_MAC_MAX_BUF_BYTES || !ls_count) return BLOODSNAP_MAC_ERR_INVALID_ARG;
    FILE *f = ls_history[ls_count - 1];
    struct stat st;
    if (fstat(fileno(f), &st) || st.st_size != (off_t)bytes) return BLOODSNAP_MAC_ERR_FAILED;
    void *mapped = mmap(NULL, bytes, PROT_READ, MAP_PRIVATE, fileno(f), 0);
    if (mapped == MAP_FAILED) return BLOODSNAP_MAC_ERR_FAILED;
    memcpy(frame, mapped, bytes);
    munmap(mapped, bytes);
    fclose(f);
    --ls_count;
    return BLOODSNAP_MAC_OK;
}

typedef struct {
    const uint8_t *low, *high;
    uint32_t width, height, up, down, before, length;
    bool horizontal;
} LSSelection;

typedef struct {
    FILE *file;
    uint8_t *base;
    size_t offset, size;
} LSWindow;

static void ls_unmap(LSWindow *window) {
    if (window->base) munmap(window->base, window->size);
    *window = (LSWindow){0};
}

static const uint8_t *ls_row(const LSSelection *s, LSWindow *window, uint32_t y, size_t x) {
    size_t stride = (size_t)s->width * 4;
    y += s->before;
    if (y < s->height / 2) return s->low + y * stride + x * 4;
    if (y >= s->height / 2 + s->up + s->down) return s->high + (y - s->up - s->down) * stride + x * 4;
    y -= s->height / 2;
    FILE *file = y < s->up ? ls_up : ls_down;
    if (!file) return NULL;
    size_t index = y < s->up ? s->up - y - 1 : y - s->up;
    size_t pitch = s->horizontal ? MIN(LS_BAND, s->width - x) * 4 : stride;
    size_t offset = x * 4 * LS_MAX_ROWS + index * pitch;
    if (file != window->file || offset < window->offset || offset + pitch > window->offset + window->size) {
        ls_unmap(window);
        size_t block = 4 * 1024 * 1024;
        size_t start = offset / block * block;
        struct stat st;
        if (fstat(fileno(file), &st) || st.st_size < (off_t)(offset + pitch)) return NULL;
        size_t n = MIN(block + pitch, (size_t)st.st_size - start);
        void *base = mmap(NULL, n, PROT_READ, MAP_PRIVATE, fileno(file), start);
        if (base == MAP_FAILED) return NULL;
        *window = (LSWindow){file, base, start, n};
    }
    return window->base + (offset - window->offset);
}

static bool ls_sample(const LSSelection *s, uint32_t step, uint8_t *out) {
    size_t length = (s->length + step - 1) / step, breadth = (s->width + step - 1) / step;
    LSWindow window = {0};
    size_t band = s->horizontal ? LS_BAND : s->width;
    for (size_t i = 0; i < s->width; i += band) {
        size_t first = (i + step - 1) / step;
        if (first * step >= i + band) continue;
        for (size_t y = 0; y < length; ++y) {
            const uint8_t *row = ls_row(s, &window, y * step, i);
            if (!row) { ls_unmap(&window); return false; }
            for (size_t x = first; x < breadth && x * step < i + band; ++x)
                memcpy(out + (s->horizontal ? x * length + y : y * breadth + x) * 4, row + (x * step - i) * 4, 4);
        }
    }
    ls_unmap(&window);
    return true;
}

typedef struct {
    z_stream stream;
    __typeof__(&deflate) pump;
    __typeof__(&crc32) crc;
    uint8_t compressed[65536];
} LSPng;

static bool ls_chunk(LSPng *png, const char tag[4], const void *data, uint32_t n) {
    uint32_t size = htonl(n);
    uLong crc = png->crc(0, (const Bytef *)tag, 4);
    uint32_t sum = htonl(n ? png->crc(crc, data, n) : crc);
    return ls_write(STDOUT_FILENO, &size, 4) && ls_write(STDOUT_FILENO, tag, 4) &&
           ls_write(STDOUT_FILENO, data, n) && ls_write(STDOUT_FILENO, &sum, 4);
}

static bool ls_deflate(LSPng *png, uint8_t *row, uint32_t bytes) {
    z_stream *z = &png->stream;
    z->next_in = row;
    z->avail_in = bytes;
    do {
        z->next_out = png->compressed;
        z->avail_out = sizeof(png->compressed);
        int rc = png->pump(z, bytes ? Z_NO_FLUSH : Z_FINISH);
        if (rc != Z_OK && rc != Z_STREAM_END) return false;
        uint32_t n = sizeof(png->compressed) - z->avail_out;
        if (n && !ls_chunk(png, "IDAT", png->compressed, n)) return false;
        if (rc == Z_STREAM_END) return true;
    } while (z->avail_in || !bytes);
    return true;
}

// Horizontal output needs columns of the stored rows. Transpose bounded bands,
// reading just the contributing section of each row on each pass.
static bool ls_encode(LSPng *png, const LSSelection *s, double scale) {
    uint32_t w = s->horizontal ? s->length : s->width;
    uint32_t h = s->horizontal ? s->width : s->length;
    uint32_t ihdr[] = {htonl(w), htonl(h), htonl(0x08060000), 0};
    uint32_t ppm = htonl((uint32_t)lround(72 * scale / 0.0254));
    uint32_t phys[] = {ppm, ppm, htonl(0x01000000)};
    if (!ls_write(STDOUT_FILENO, "\x89PNG\r\n\x1a\n", 8) || !ls_chunk(png, "IHDR", ihdr, 13) ||
        !ls_chunk(png, "sRGB", "\0", 1) || !ls_chunk(png, "pHYs", phys, 9)) return false;
    NSFileHandle *raw = [ls_exporter() rawFile];
    int jpeg = raw ? raw.fileDescriptor : -1;
    if (jpeg >= 0 && !ls_has_space(jpeg, (uint64_t)w * h * 4)) return false;
    size_t stride = (size_t)w * 4 + 1;
    uint32_t band = s->horizontal ? LS_BAND : 1;
    uint8_t *rows = malloc(stride * band);
    LSWindow window = {0};
    bool ok = rows != NULL;
    for (uint32_t y = 0; ok && y < h; y += band) {
        uint32_t n = MIN(band, h - y);
        if (s->horizontal) {
            for (uint32_t x = 0; x < w; ++x) {
                const uint8_t *src = ls_row(s, &window, x, y);
                if (!src) { ok = false; break; }
                for (uint32_t j = 0; j < n; ++j)
                    memcpy(rows + j * stride + 1 + x * 4, src + j * 4, 4);
            }
        } else {
            const uint8_t *src = ls_row(s, &window, y, 0);
            if (!src) { ok = false; break; }
            memcpy(rows + 1, src, w * 4);
        }
        for (uint32_t j = 0; ok && j < n; ++j) {
            uint8_t *row = rows + j * stride;
            if (jpeg >= 0 && !ls_write(jpeg, row + 1, stride - 1)) { ok = false; break; }
            row[0] = 1; // PNG Sub filter
            for (size_t i = stride - 1; i > 4; --i) row[i] -= row[i - 4];
            ok = ls_deflate(png, row, stride);
        }
    }
    free(rows);
    ls_unmap(&window);
    return ok && ls_deflate(png, NULL, 0) && ls_chunk(png, "IEND", NULL, 0);
}

static bool ls_png(const LSSelection *s, double scale) {
    void *lib = dlopen("/usr/lib/libz.1.dylib", RTLD_LOCAL | RTLD_LAZY);
    if (!lib) return false;
    __typeof__(&deflateInit_) init = dlsym(lib, "deflateInit_");
    __typeof__(&deflateEnd) end = dlsym(lib, "deflateEnd");
    LSPng png = {.pump = dlsym(lib, "deflate"), .crc = dlsym(lib, "crc32")};
    bool ok = init && end && png.pump && png.crc && init(&png.stream, Z_BEST_SPEED, ZLIB_VERSION, sizeof(z_stream)) == Z_OK;
    if (ok) {
        ok = ls_encode(&png, s, scale);
        if (end(&png.stream) != Z_OK) ok = false;
    }
    dlclose(lib);
    return ok;
}

int32_t bloodsnap_mac_longshot_render(const uint8_t *low, uint64_t low_bytes, const uint8_t *high,
                                 uint64_t high_bytes, uint32_t width, uint32_t height, int32_t top,
                                 int32_t bottom, uint32_t before, uint32_t after, int32_t horizontal,
                                 double scale, int32_t action, const uint8_t *status, uint64_t status_len) {
    if (!low || !high || !width || !height || top > 0 || bottom < 0 || (uint64_t)before + after >= height ||
        width > BLOODSNAP_MAC_MAX_BUF_BYTES / 4 / height || low_bytes != (size_t)width * height * 4 || high_bytes != low_bytes ||
        !isfinite(scale) || scale <= 0 || scale > 100) return BLOODSNAP_MAC_ERR_INVALID_ARG;
    uint64_t length = (int64_t)height + bottom - top - before - after;
    if (width > LS_MAX_WIDTH || length + before + after > LS_MAX_ROWS) return BLOODSNAP_MAC_ERR_INVALID_ARG;
    LSSelection s = {low, high, width, height, -(int64_t)top, bottom, before, length, horizontal != 0};
    if (action >= 0) {
        // Wait until capture stops before presenting the picker, so it cannot enter a frame.
        if (ls_save_pending && ![ls_exporter() chooseFile]) return BLOODSNAP_MAC_ERR_FAILED;
        return ls_png(&s, scale) ? BLOODSNAP_MAC_OK : ls_io_error();
    }
    uint32_t step = MAX((width + 511) / 512, (s.length + 599) / 600);
    uint32_t w = (width + step - 1) / step, h = (s.length + step - 1) / step;
    size_t bytes = (size_t)w * h * 4;
    uint8_t *pixels = malloc(bytes);
    int32_t rc = BLOODSNAP_MAC_ERR_FAILED;
    if (pixels && ls_sample(&s, step, pixels))
        rc = bloodsnap_mac_longshot_preview_update(pixels, bytes, horizontal ? h : w, horizontal ? w : h, status, status_len);
    if (!g_ls_sampler) {
        // A failed append leaves only copy, save and stop available. Reclaim the
        // undo files before asking the user to make space for the export.
        while (ls_count) fclose(ls_history[--ls_count]);
        g_ls_preview.axis.enabled = NO;
        g_ls_preview.hint.stringValue = bloodsnap_ui(@"已保留上次成功拼接的画面", @"已保留上次成功拼接的畫面", @"The last complete image is still available");
    }
    g_ls_preview.undoButton.enabled = ls_count > 0;
    free(pixels);
    return rc;
}
