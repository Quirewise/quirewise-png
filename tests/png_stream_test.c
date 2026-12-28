#include <quirewise/png/png.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct MemoryReader {
    const uint8_t *data;
    size_t size;
    size_t chunk;
    size_t served;
    size_t cancel_after;
    int cancel;
} MemoryReader;

static QwStatus mem_read_at(void *user, uint64_t offset, uint8_t *dst,
                            size_t size, size_t *out_read)
{
    MemoryReader *reader = (MemoryReader *)user;
    size_t want;
    *out_read = 0u;
    if (reader->cancel) {
        return QW_STATUS_ERR_CANCELLED;
    }
    if (offset > reader->size) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    want = reader->size - (size_t)offset;
    if (want > size) {
        want = size;
    }
    memcpy(dst, reader->data + (size_t)offset, want);
    *out_read = want;
    reader->served += want;
    if (reader->cancel_after != 0u && reader->served >= reader->cancel_after) {
        reader->cancel = 1;
    }
    return QW_STATUS_OK;
}

static int mem_cancel(void *user)
{
    return ((MemoryReader *)user)->cancel;
}

static uint8_t pattern(unsigned x, unsigned y)
{
    return (uint8_t)((x * 13u + y * 29u + (x ^ y) * 7u) & 0xffu);
}

static int to_rgba_ref(const QwPngImage *img, uint8_t *rgba)
{
    size_t count = (size_t)img->width * img->height;
    size_t i;
    for (i = 0u; i < count; ++i) {
        if (img->format == QW_PNG_PIXEL_RGBA32) {
            memcpy(rgba + i * 4u, img->pixels + i * 4u, 4u);
        } else if (img->format == QW_PNG_PIXEL_RGB24) {
            rgba[i * 4u] = img->pixels[i * 3u];
            rgba[i * 4u + 1u] = img->pixels[i * 3u + 1u];
            rgba[i * 4u + 2u] = img->pixels[i * 3u + 2u];
            rgba[i * 4u + 3u] = 255u;
        } else if (img->format == QW_PNG_PIXEL_GRAY8) {
            rgba[i * 4u] = img->pixels[i];
            rgba[i * 4u + 1u] = img->pixels[i];
            rgba[i * 4u + 2u] = img->pixels[i];
            rgba[i * 4u + 3u] = 255u;
        } else {
            return 0;
        }
    }
    return 1;
}

static uint32_t map_nearest(uint32_t index, uint32_t source, uint32_t target)
{
    uint64_t product = ((uint64_t)2u * index + 1u) * (uint64_t)source;
    uint64_t value = product / ((uint64_t)2u * target);
    return value >= source ? source - 1u : (uint32_t)value;
}

static int check_case(const uint8_t *png, size_t png_size, uint32_t width,
                      uint32_t height)
{
    QwPngImage native;
    uint8_t *ref;
    uint32_t x, y, rw, rh, ow, oh;
    size_t served_limit;
    QwStatus status;

    memset(&native, 0, sizeof(native));
    status = qwpng_decode(png, png_size, &native);
    if (status != QW_STATUS_OK) {
        fprintf(stderr, "reference decode failed %d\n", (int)status);
        return 0;
    }
    ref = (uint8_t *)malloc((size_t)width * height * 4u);
    if (ref == NULL || !to_rgba_ref(&native, ref)) {
        qwpng_image_release(&native);
        free(ref);
        return 0;
    }
    qwpng_image_release(&native);
    for (served_limit = 0u; served_limit < 3u; ++served_limit) {
        static const struct { uint32_t x, y, w, h, ow, oh; } cases[] = {
            {0u, 0u, 37u, 23u, 37u, 23u},
            {0u, 0u, 37u, 23u, 37u, 23u},
            {5u, 3u, 13u, 9u, 13u, 9u},
            {2u, 4u, 31u, 17u, 11u, 7u},
            {36u, 22u, 1u, 1u, 1u, 1u},
            {0u, 0u, 37u, 23u, 19u, 11u}
        };
        size_t c;
        for (c = 1u; c < sizeof(cases) / sizeof(cases[0]); ++c) {
            MemoryReader reader;
            QwPngStreamOptions options;
            QwPngStreamStats stats;
            uint8_t *out;
            uint32_t oy, ox;
            size_t i;
            x = cases[c].x; y = cases[c].y;
            rw = cases[c].w; rh = cases[c].h;
            ow = cases[c].ow; oh = cases[c].oh;
            out = (uint8_t *)malloc((size_t)ow * oh * 4u);
            if (out == NULL) {
                free(ref);
                return 0;
            }
            memset(&reader, 0, sizeof(reader));
            reader.data = png;
            reader.size = png_size;
            reader.chunk = 0u;
            memset(&options, 0, sizeof(options));
            options.struct_size = sizeof(options);
            options.read_at = mem_read_at;
            options.user = &reader;
            options.total_size = png_size;
            options.x = x; options.y = y;
            options.width = rw; options.height = rh;
            options.out_width = ow; options.out_height = oh;
            status = qwpng_decode_region_stream(&options, out,
                                                (size_t)ow * oh * 4u, &stats);
            if (status != QW_STATUS_OK) {
                fprintf(stderr, "stream case %zu failed status %d\n", c,
                        (int)status);
                free(out);
                free(ref);
                return 0;
            }
            for (oy = 0u; oy < oh; ++oy) {
                uint32_t sy = y + map_nearest(oy, rh, oh);
                for (ox = 0u; ox < ow; ++ox) {
                    uint32_t sx = x + map_nearest(ox, rw, ow);
                    size_t di = ((size_t)oy * ow + ox) * 4u;
                    size_t si = ((size_t)sy * width + sx) * 4u;
                    if (memcmp(out + di, ref + si, 4u) != 0) {
                        fprintf(stderr,
                                "pixel mismatch case %zu (%u,%u) got %u,%u,%u,%u want %u,%u,%u,%u\n",
                                c, ox, oy, out[di], out[di + 1u], out[di + 2u],
                                out[di + 3u], ref[si], ref[si + 1u],
                                ref[si + 2u], ref[si + 3u]);
                        free(out);
                        free(ref);
                        return 0;
                    }
                }
            }
            if (stats.source_width != width || stats.source_height != height ||
                stats.out_width != ow || stats.out_height != oh ||
                stats.source_rows_scanned != height ||
                stats.bytes_read > png_size) {
                fprintf(stderr, "stats mismatch case %zu\n", c);
                free(out);
                free(ref);
                return 0;
            }
            /* Cancellation is observed at a bounded cadence. */
            memset(&reader, 0, sizeof(reader));
            reader.data = png;
            reader.size = png_size;
            reader.cancel_after = 64u;
            options.cancel = mem_cancel;
            options.cancel_user = &reader;
            status = qwpng_decode_region_stream(&options, out,
                                                (size_t)ow * oh * 4u, NULL);
            if (status == QW_STATUS_OK && png_size > 256u) {
                fprintf(stderr, "cancel not observed\n");
                free(out);
                free(ref);
                return 0;
            }
            if (status != QW_STATUS_OK && status != QW_STATUS_ERR_CANCELLED) {
                fprintf(stderr, "unexpected cancel status %d\n", (int)status);
                free(out);
                free(ref);
                return 0;
            }
            free(out);
        }
    }
    free(ref);
    return 1;
}

static int test_one(uint32_t width, uint32_t height, int kind)
{
    size_t count = (size_t)width * height;
    size_t cap;
    uint8_t *pixels;
    uint8_t *png;
    size_t png_size = 0u;
    uint32_t x, y;
    QwStatus status;
    int ok;

    pixels = (uint8_t *)malloc(count * 4u);
    if (pixels == NULL) {
        return 0;
    }
    for (y = 0u; y < height; ++y) {
        for (x = 0u; x < width; ++x) {
            size_t i = ((size_t)y * width + x);
            uint8_t p = pattern(x, y);
            pixels[i * 4u] = p;
            pixels[i * 4u + 1u] = (uint8_t)(p * 3u + x);
            pixels[i * 4u + 2u] = (uint8_t)(p * 5u + y);
            pixels[i * 4u + 3u] = (uint8_t)(p ^ (uint8_t)(x + y));
        }
    }
    cap = count * 4u + 4096u;
    png = (uint8_t *)malloc(cap);
    if (png == NULL) {
        free(pixels);
        return 0;
    }
    if (kind == 0) {
        status = qwpng_encode_rgba8(pixels, width, height, png, cap, &png_size);
    } else if (kind == 1) {
        status = qwpng_encode_rgb8(pixels, width, height, png, cap, &png_size);
    } else if (kind == 2) {
        status = qwpng_encode_gray_alpha8(pixels, width, height, png, cap,
                                          &png_size);
    } else {
        status = qwpng_encode_gray8(pixels, width, height, png, cap, &png_size);
    }
    if (status != QW_STATUS_OK) {
        fprintf(stderr, "encode kind %d failed %d\n", kind, (int)status);
        free(png);
        free(pixels);
        return 0;
    }
    ok = check_case(png, png_size, width, height);
    if (ok) {
        MemoryReader reader;
        QwPngStreamOptions options;
        uint8_t *out = (uint8_t *)malloc((size_t)width * height * 4u);
        QwStatus bad;
        if (out == NULL) {
            ok = 0;
        } else {
            memset(&reader, 0, sizeof(reader));
            reader.data = png; reader.size = png_size;
            memset(&options, 0, sizeof(options));
            options.struct_size = sizeof(options);
            options.read_at = mem_read_at;
            options.user = &reader;
            options.total_size = png_size - 1u;
            options.width = width; options.height = height;
            bad = qwpng_decode_region_stream(&options, out,
                                             (size_t)width * height * 4u, NULL);
            if (bad != QW_STATUS_ERR_FORMAT) {
                fprintf(stderr, "truncation returned %d\n", (int)bad);
                ok = 0;
            }
            options.total_size = png_size;
            png[png_size / 2u] ^= 1u;
            bad = qwpng_decode_region_stream(&options, out,
                                             (size_t)width * height * 4u, NULL);
            if (bad != QW_STATUS_ERR_FORMAT) {
                fprintf(stderr, "corruption returned %d\n", (int)bad);
                ok = 0;
            }
            png[png_size / 2u] ^= 1u;
            free(out);
        }
    }
    free(png);
    free(pixels);
    return ok;
}

int main(void)
{
    int kind;
    int ok = 1;
    for (kind = 0; kind < 4; ++kind) {
        if (!test_one(37u, 23u, kind)) {
            fprintf(stderr, "png_stream_test kind %d failed\n", kind);
            ok = 0;
        }
    }
    if (!ok) {
        return 1;
    }
    printf("png_stream_test passed\n");
    return 0;
}
