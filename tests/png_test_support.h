#ifndef QUIREWISE_PNG_TEST_SUPPORT_H
#define QUIREWISE_PNG_TEST_SUPPORT_H

/*
 * PNG codec conformance and negative-path tests.
 *
 * Builds PNG streams in memory with the package's own Deflate codec so every
 * positive and negative case is deterministic and self-contained.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/deflate/deflate.h"
#include "quirewise/png/png.h"

static int failures = 0;

#define CHECK(cond, message)                                                 \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL: %s (%s:%d)\n", (message), __FILE__,       \
                    __LINE__);                                               \
            failures++;                                                      \
        }                                                                    \
    } while (0)

/* Evidence samples from I00: 3x1 RGBA, 2x1 RGB+tRNS, and the same stream with
 * the IHDR CRC byte corrupted. */
static const uint8_t png_sample_rgba3x1[] = {
    0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D,
    0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x01,
    0x08, 0x06, 0x00, 0x00, 0x00, 0x1B, 0xE0, 0x14, 0xB4, 0x00, 0x00, 0x00,
    0x18, 0x49, 0x44, 0x41, 0x54, 0x78, 0x01, 0x01, 0x0D, 0x00, 0xF2, 0xFF,
    0x00, 0xFF, 0x00, 0x00, 0xFF, 0x00, 0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF,
    0x80, 0x1E, 0x6F, 0x04, 0x7D, 0x89, 0x55, 0x65, 0x58, 0x00, 0x00, 0x00,
    0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82,
};
static const uint8_t png_sample_trns_rgb2x1[] = {
    0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D,
    0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01,
    0x08, 0x02, 0x00, 0x00, 0x00, 0x7B, 0x40, 0xE8, 0xDD, 0x00, 0x00, 0x00,
    0x06, 0x74, 0x52, 0x4E, 0x53, 0x00, 0xFF, 0x00, 0x00, 0x00, 0x00, 0xA4,
    0xC2, 0xC0, 0x1D, 0x00, 0x00, 0x00, 0x12, 0x49, 0x44, 0x41, 0x54, 0x78,
    0x01, 0x01, 0x07, 0x00, 0xF8, 0xFF, 0x00, 0xFF, 0x00, 0x00, 0x00, 0xFF,
    0x00, 0x07, 0xFF, 0x01, 0xFF, 0xC5, 0x0E, 0xE2, 0x6A, 0x00, 0x00, 0x00,
    0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82,
};
static const uint8_t png_sample_trns_rgb2x1_badcrc[] = {
    0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D,
    0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01,
    0x08, 0x02, 0x00, 0x00, 0x00, 0x7B, 0x40, 0xE8, 0x22, 0x00, 0x00, 0x00,
    0x06, 0x74, 0x52, 0x4E, 0x53, 0x00, 0xFF, 0x00, 0x00, 0x00, 0x00, 0xA4,
    0xC2, 0xC0, 0x1D, 0x00, 0x00, 0x00, 0x12, 0x49, 0x44, 0x41, 0x54, 0x78,
    0x01, 0x01, 0x07, 0x00, 0xF8, 0xFF, 0x00, 0xFF, 0x00, 0x00, 0x00, 0xFF,
    0x00, 0x07, 0xFF, 0x01, 0xFF, 0xC5, 0x0E, 0xE2, 0x6A, 0x00, 0x00, 0x00,
    0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82, 0x00,
};

/* ------------------------------------------------------------------------- */
/* Stream builder                                                            */
/* ------------------------------------------------------------------------- */

typedef struct TestBuf {
    uint8_t *data;
    size_t size;
    size_t capacity;
    int failed;
} TestBuf;

static const uint8_t test_signature[8] = {
    0x89u, 'P', 'N', 'G', 0x0Du, 0x0Au, 0x1Au, 0x0Au
};

static inline void tb_init(TestBuf *buf)
{
    memset(buf, 0, sizeof(*buf));
}

static inline void tb_free(TestBuf *buf)
{
    free(buf->data);
    memset(buf, 0, sizeof(*buf));
}

static inline void tb_append(TestBuf *buf, const void *data, size_t size)
{
    size_t needed;
    uint8_t *grown;

    if (buf->failed || size == 0u) {
        return;
    }
    if (size > SIZE_MAX - buf->size) {
        buf->failed = 1;
        return;
    }
    needed = buf->size + size;
    if (needed > buf->capacity) {
        size_t capacity = buf->capacity != 0u ? buf->capacity : 128u;
        while (capacity < needed) {
            if (capacity > SIZE_MAX / 2u) {
                capacity = needed;
                break;
            }
            capacity *= 2u;
        }
        grown = (uint8_t *)realloc(buf->data, capacity);
        if (grown == NULL) {
            buf->failed = 1;
            return;
        }
        buf->data = grown;
        buf->capacity = capacity;
    }
    memcpy(buf->data + buf->size, data, size);
    buf->size += size;
}

static inline void put_u32be(uint8_t *out, uint32_t value)
{
    out[0] = (uint8_t)(value >> 24);
    out[1] = (uint8_t)(value >> 16);
    out[2] = (uint8_t)(value >> 8);
    out[3] = (uint8_t)value;
}

static inline uint32_t read_u32be(const uint8_t *in)
{
    return ((uint32_t)in[0] << 24) | ((uint32_t)in[1] << 16) |
           ((uint32_t)in[2] << 8) | (uint32_t)in[3];
}

static inline void put_u16be(uint8_t *out, uint16_t value)
{
    out[0] = (uint8_t)(value >> 8);
    out[1] = (uint8_t)value;
}

static inline void add_chunk(TestBuf *buf, const char type[4], const uint8_t *payload,
                      size_t size)
{
    size_t start = buf->size;
    uint8_t length[4];
    uint8_t crc[4];
    uint32_t value;

    put_u32be(length, (uint32_t)size);
    tb_append(buf, length, 4u);
    tb_append(buf, type, 4u);
    if (size > 0u && payload != NULL) {
        tb_append(buf, payload, size);
    }
    if (buf->failed) {
        return;
    }
    value = qwdeflate_crc32(buf->data + start + 4u, 4u + size);
    put_u32be(crc, value);
    tb_append(buf, crc, 4u);
}

static inline void png_begin(TestBuf *buf)
{
    tb_init(buf);
    tb_append(buf, test_signature, sizeof(test_signature));
}

static inline void add_ihdr_fields(TestBuf *buf, uint32_t width, uint32_t height,
                            uint8_t depth, uint8_t color_type,
                            uint8_t compression, uint8_t filter,
                            uint8_t interlace)
{
    uint8_t payload[13];
    put_u32be(payload, width);
    put_u32be(payload + 4u, height);
    payload[8] = depth;
    payload[9] = color_type;
    payload[10] = compression;
    payload[11] = filter;
    payload[12] = interlace;
    add_chunk(buf, "IHDR", payload, sizeof(payload));
}

static inline void add_ihdr(TestBuf *buf, uint32_t width, uint32_t height,
                     uint8_t depth, uint8_t color_type, uint8_t interlace)
{
    add_ihdr_fields(buf, width, height, depth, color_type, 0u, 0u, interlace);
}

static inline void add_iend(TestBuf *buf)
{
    add_chunk(buf, "IEND", NULL, 0u);
}

static inline uint8_t *compress_zlib(const uint8_t *raw, size_t raw_size,
                              size_t *out_size)
{
    size_t capacity = qwdeflate_zlib_bound(raw_size);
    uint8_t *compressed;
    size_t compressed_size = 0u;

    if (capacity == SIZE_MAX) {
        return NULL;
    }
    compressed = (uint8_t *)malloc(capacity);
    if (compressed == NULL) {
        return NULL;
    }
    if (qwdeflate_deflate_zlib(raw, raw_size, compressed, capacity,
                               &compressed_size) != QW_STATUS_OK) {
        free(compressed);
        return NULL;
    }
    *out_size = compressed_size;
    return compressed;
}

static inline void add_idat_raw(TestBuf *buf, const uint8_t *raw, size_t raw_size)
{
    size_t zsize = 0u;
    uint8_t *zlib = compress_zlib(raw, raw_size, &zsize);
    if (zlib == NULL) {
        buf->failed = 1;
        return;
    }
    add_chunk(buf, "IDAT", zlib, zsize);
    free(zlib);
}

static inline uint8_t *make_rows(const uint8_t *pixels, uint32_t height,
                          size_t row_bytes)
{
    size_t raw_size = (row_bytes + 1u) * (size_t)height;
    uint8_t *raw = (uint8_t *)malloc(raw_size);
    size_t row;
    if (raw == NULL) {
        return NULL;
    }
    for (row = 0u; row < (size_t)height; ++row) {
        raw[row * (row_bytes + 1u)] = 0u;
        if (row_bytes > 0u) {
            memcpy(raw + row * (row_bytes + 1u) + 1u,
                   pixels + row * row_bytes, row_bytes);
        }
    }
    return raw;
}

/* Builds a non-interlaced PNG with filter type 0 rows. */
static inline void build_pixels_png(TestBuf *buf, uint32_t width, uint32_t height,
                             uint8_t depth, uint8_t color_type,
                             const uint8_t *pixels, size_t row_bytes)
{
    uint8_t *raw;
    png_begin(buf);
    add_ihdr(buf, width, height, depth, color_type, 0u);
    raw = make_rows(pixels, height, row_bytes);
    if (raw == NULL) {
        buf->failed = 1;
        return;
    }
    add_idat_raw(buf, raw, (row_bytes + 1u) * (size_t)height);
    free(raw);
    add_iend(buf);
}

static inline void build_rgba8(TestBuf *buf, uint32_t width, uint32_t height,
                        const uint8_t *rgba)
{
    build_pixels_png(buf, width, height, 8u, 6u, rgba, (size_t)width * 4u);
}

static inline void build_rgb8(TestBuf *buf, uint32_t width, uint32_t height,
                       const uint8_t *rgb)
{
    build_pixels_png(buf, width, height, 8u, 2u, rgb, (size_t)width * 3u);
}

static inline int tb_copy(TestBuf *dst, const TestBuf *src)
{
    tb_init(dst);
    if (src->failed) {
        return 0;
    }
    tb_append(dst, src->data, src->size);
    return !dst->failed;
}

static inline int find_chunk(const TestBuf *buf, const char type[4], size_t *out_pos)
{
    size_t position = 8u;
    while (position + 12u <= buf->size) {
        uint32_t length = read_u32be(buf->data + position);
        if ((size_t)length > buf->size - position - 12u) {
            return 0;
        }
        if (memcmp(buf->data + position + 4u, type, 4u) == 0) {
            if (out_pos != NULL) {
                *out_pos = position;
            }
            return 1;
        }
        position += 12u + (size_t)length;
    }
    return 0;
}

static inline int flip_chunk_crc(TestBuf *buf, const char type[4])
{
    size_t position = 0u;
    uint32_t length;
    if (!find_chunk(buf, type, &position)) {
        return 0;
    }
    length = read_u32be(buf->data + position);
    buf->data[position + 8u + (size_t)length + 3u] ^= 0x5Au;
    return 1;
}

static inline int mutate_chunk_crc_covered_byte(TestBuf *buf, const char type[4],
                                         size_t offset, uint8_t mask)
{
    size_t position = 0u;
    uint32_t length;
    uint32_t crc;
    if (!find_chunk(buf, type, &position)) {
        return 0;
    }
    length = read_u32be(buf->data + position);
    if (offset >= (size_t)length) {
        return 0;
    }
    buf->data[position + 8u + offset] ^= mask;
    crc = qwdeflate_crc32(buf->data + position + 4u, 4u + (size_t)length);
    put_u32be(buf->data + position + 8u + (size_t)length, crc);
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Expectation helpers                                                       */
/* ------------------------------------------------------------------------- */

static inline void expect_image(const QwPngImage *image, uint32_t width,
                         uint32_t height, QwPngPixelFormat format,
                         const uint8_t *pixels, size_t size,
                         const char *label)
{
    size_t channels = format == QW_PNG_PIXEL_GRAY8
                          ? 1u
                          : (format == QW_PNG_PIXEL_RGB24 ? 3u : 4u);
    if (image->width != width || image->height != height ||
        image->format != format || image->stride != (size_t)width * channels ||
        image->size != size || image->pixels == NULL) {
        fprintf(stderr,
                "FAIL: %s metadata (got %ux%u fmt=%d stride=%zu size=%zu)\n",
                label, image->width, image->height, (int)image->format,
                image->stride, image->size);
        failures++;
        return;
    }
    if (memcmp(image->pixels, pixels, size) != 0) {
        fprintf(stderr, "FAIL: %s pixels differ\n", label);
        failures++;
    }
}

static inline void expect_fail(const uint8_t *data, size_t size, QwStatus expected,
                        const char *label)
{
    QwPngImage image;
    QwStatus status;
    memset(&image, 0x5A, sizeof(image));
    status = qwpng_decode(data, size, &image);
    if (status != expected) {
        fprintf(stderr, "FAIL: %s expected status %d got %d\n", label,
                (int)expected, (int)status);
        failures++;
    }
    if (image.pixels != NULL || image.size != 0u || image.width != 0u ||
        image.height != 0u || image.stride != 0u || image.format != 0) {
        fprintf(stderr, "FAIL: %s did not reset the output\n", label);
        failures++;
        qwpng_image_release(&image);
    }
}

static inline void expect_ex_fail(const uint8_t *data, size_t size,
                           const QwPngDecodeLimits *limits,
                           QwStatus expected, const char *label)
{
    QwPngImage image;
    QwStatus status;
    memset(&image, 0x5A, sizeof(image));
    status = qwpng_decode_ex(data, size, &image, limits);
    if (status != expected) {
        fprintf(stderr, "FAIL: %s expected status %d got %d\n", label,
                (int)expected, (int)status);
        failures++;
    }
    if (image.pixels != NULL || image.size != 0u) {
        fprintf(stderr, "FAIL: %s did not reset the output\n", label);
        failures++;
        qwpng_image_release(&image);
    }
}

#endif /* QUIREWISE_PNG_TEST_SUPPORT_H */
