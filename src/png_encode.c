/* PNG encoder (ISO/IEC 15948): 8-bit non-interlaced gray, gray+alpha, RGB
 * and RGBA, filter type 0, one IDAT chunk.  All output is written into the
 * caller-provided buffer; temporary rows and the zlib stream are allocated
 * and released here. */

#include "quirewise/png/png.h"

#include "quirewise/deflate/deflate.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define PNG_SIGNATURE_SIZE 8u
/* 8 signature + (12 + 13) IHDR + (12 + zlib) IDAT + 12 IEND. */
#define PNG_OVERHEAD (PNG_SIGNATURE_SIZE + 12u + 13u + 12u + 12u)

static const uint8_t png_signature[PNG_SIGNATURE_SIZE] = {
    0x89u, 'P', 'N', 'G', 0x0Du, 0x0Au, 0x1Au, 0x0Au
};

static void png_write_be32(uint8_t *out, uint32_t value)
{
    out[0] = (uint8_t)(value >> 24);
    out[1] = (uint8_t)(value >> 16);
    out[2] = (uint8_t)(value >> 8);
    out[3] = (uint8_t)value;
}

static void png_put_chunk(uint8_t *out, size_t *position, const char type[4],
                          const uint8_t *payload, size_t payload_size)
{
    uint8_t *chunk = out + *position;
    png_write_be32(chunk, (uint32_t)payload_size);
    memcpy(chunk + 4u, type, 4u);
    if (payload_size > 0u && payload != NULL) {
        memcpy(chunk + 8u, payload, payload_size);
    }
    png_write_be32(chunk + 8u + payload_size,
                   qwdeflate_crc32(chunk + 4u, 4u + payload_size));
    *position += 12u + payload_size;
}

uint32_t qwpng_abi_version(void)
{
    return QUIREWISE_PNG_ABI_VERSION;
}

static size_t png_bound(uint32_t width, uint32_t height, size_t channels)
{
    size_t raw_size;
    size_t zlib_bound;

    if (width == 0u || height == 0u ||
        width > QW_PNG_DEFAULT_MAX_DIMENSION ||
        height > QW_PNG_DEFAULT_MAX_DIMENSION || channels == 0u) {
        return 0u;
    }
    if ((size_t)width > SIZE_MAX / channels) {
        return 0u;
    }
    if ((size_t)width * (size_t)height > QW_PNG_MAX_ENCODE_PIXELS) {
        return 0u;
    }
    raw_size = ((size_t)width * channels + 1u) * (size_t)height;
    zlib_bound = qwdeflate_zlib_bound(raw_size);
    if (zlib_bound == SIZE_MAX || zlib_bound > SIZE_MAX - PNG_OVERHEAD) {
        return 0u;
    }
    return PNG_OVERHEAD + zlib_bound;
}

static size_t png_bound_trns(uint32_t width, uint32_t height,
                             size_t channels, size_t trns_size)
{
    size_t base = png_bound(width, height, channels);
    if (base == 0u || trns_size > SIZE_MAX - 12u ||
        base > SIZE_MAX - (12u + trns_size)) {
        return 0u;
    }
    return base + 12u + trns_size;
}

size_t qwpng_gray8_bound(uint32_t width, uint32_t height)
{
    return png_bound(width, height, 1u);
}

size_t qwpng_gray_alpha8_bound(uint32_t width, uint32_t height)
{
    return png_bound(width, height, 2u);
}

size_t qwpng_rgb8_bound(uint32_t width, uint32_t height)
{
    return png_bound(width, height, 3u);
}

size_t qwpng_rgba8_bound(uint32_t width, uint32_t height)
{
    return png_bound(width, height, 4u);
}

size_t qwpng_gray8_trns_bound(uint32_t width, uint32_t height)
{
    return png_bound_trns(width, height, 1u, 2u);
}

size_t qwpng_rgb8_trns_bound(uint32_t width, uint32_t height)
{
    return png_bound_trns(width, height, 3u, 6u);
}

static QwStatus png_encode_image(const uint8_t *pixels, uint32_t width,
                                 uint32_t height, size_t channels,
                                 uint8_t color_type, const uint8_t *trns,
                                 size_t trns_size, uint8_t *out,
                                 size_t out_capacity, size_t *out_size)
{
    size_t row_bytes;
    size_t raw_size;
    size_t zlib_capacity;
    size_t zlib_size = 0u;
    size_t total;
    size_t trns_chunk = trns_size != 0u ? 12u + trns_size : 0u;
    size_t position;
    size_t row;
    uint8_t *raw = NULL;
    uint8_t *compressed = NULL;
    uint8_t ihdr[13];

    if (out_size != NULL) {
        *out_size = 0u;
    }
    if (pixels == NULL || out == NULL || out_size == NULL || width == 0u ||
        height == 0u || channels == 0u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if ((trns_size != 0u && trns == NULL) || trns_size > SIZE_MAX - 12u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (width > QW_PNG_DEFAULT_MAX_DIMENSION ||
        height > QW_PNG_DEFAULT_MAX_DIMENSION ||
        (size_t)width > SIZE_MAX / channels) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if ((size_t)width * (size_t)height > QW_PNG_MAX_ENCODE_PIXELS) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    row_bytes = (size_t)width * channels;
    if (row_bytes == SIZE_MAX ||
        height > SIZE_MAX / (row_bytes + 1u)) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    raw_size = (row_bytes + 1u) * (size_t)height;
    zlib_capacity = qwdeflate_zlib_bound(raw_size);
    if (zlib_capacity == SIZE_MAX) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    raw = (uint8_t *)malloc(raw_size);
    compressed = (uint8_t *)malloc(zlib_capacity);
    if (raw == NULL || compressed == NULL) {
        free(raw);
        free(compressed);
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    for (row = 0u; row < (size_t)height; ++row) {
        uint8_t *target = raw + row * (row_bytes + 1u);
        target[0] = 0u; /* filter type 0 (None) */
        memcpy(target + 1u, pixels + row * row_bytes, row_bytes);
    }
    if (qwdeflate_deflate_zlib(raw, raw_size, compressed, zlib_capacity,
                               &zlib_size) != QW_STATUS_OK) {
        free(raw);
        free(compressed);
        return QW_STATUS_ERR_INTERNAL;
    }
    free(raw);
    raw = NULL;
    if (zlib_size > UINT32_MAX ||
        zlib_size > SIZE_MAX - PNG_OVERHEAD - trns_chunk) {
        free(compressed);
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    total = PNG_OVERHEAD + zlib_size + trns_chunk;
    if (total > out_capacity) {
        free(compressed);
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    memcpy(out, png_signature, PNG_SIGNATURE_SIZE);
    position = PNG_SIGNATURE_SIZE;
    png_write_be32(ihdr, width);
    png_write_be32(ihdr + 4u, height);
    ihdr[8] = 8u;         /* bit depth */
    ihdr[9] = color_type; /* 0 gray, 2 RGB, 4 gray+alpha, 6 RGBA */
    ihdr[10] = 0u;        /* compression method: deflate */
    ihdr[11] = 0u;        /* filter method: adaptive */
    ihdr[12] = 0u;        /* interlace method: none */
    png_put_chunk(out, &position, "IHDR", ihdr, sizeof(ihdr));
    if (trns_size != 0u) {
        png_put_chunk(out, &position, "tRNS", trns, trns_size);
    }
    png_put_chunk(out, &position, "IDAT", compressed, zlib_size);
    png_put_chunk(out, &position, "IEND", NULL, 0u);
    free(compressed);
    *out_size = position;
    return QW_STATUS_OK;
}

QwStatus qwpng_encode_gray8(const uint8_t *pixels, uint32_t width,
                            uint32_t height, uint8_t *out,
                            size_t out_capacity, size_t *out_size)
{
    return png_encode_image(pixels, width, height, 1u, 0u, NULL, 0u, out,
                            out_capacity, out_size);
}

QwStatus qwpng_encode_gray_alpha8(const uint8_t *pixels, uint32_t width,
                                  uint32_t height, uint8_t *out,
                                  size_t out_capacity, size_t *out_size)
{
    return png_encode_image(pixels, width, height, 2u, 4u, NULL, 0u, out,
                            out_capacity, out_size);
}

QwStatus qwpng_encode_rgb8(const uint8_t *pixels, uint32_t width,
                           uint32_t height, uint8_t *out,
                           size_t out_capacity, size_t *out_size)
{
    return png_encode_image(pixels, width, height, 3u, 2u, NULL, 0u, out,
                            out_capacity, out_size);
}

QwStatus qwpng_encode_rgba8(const uint8_t *pixels, uint32_t width,
                            uint32_t height, uint8_t *out,
                            size_t out_capacity, size_t *out_size)
{
    return png_encode_image(pixels, width, height, 4u, 6u, NULL, 0u, out,
                            out_capacity, out_size);
}

QwStatus qwpng_encode_gray8_trns(const uint8_t *pixels, uint32_t width,
                                 uint32_t height, uint16_t transparent_gray,
                                 uint8_t *out, size_t out_capacity,
                                 size_t *out_size)
{
    uint8_t trns[2];
    if (transparent_gray > 255u) {
        if (out_size != NULL) *out_size = 0u;
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    trns[0] = (uint8_t)(transparent_gray >> 8);
    trns[1] = (uint8_t)transparent_gray;
    return png_encode_image(pixels, width, height, 1u, 0u, trns,
                            sizeof(trns), out, out_capacity, out_size);
}

QwStatus qwpng_encode_rgb8_trns(const uint8_t *pixels, uint32_t width,
                                uint32_t height,
                                const uint16_t transparent_rgb[3],
                                uint8_t *out, size_t out_capacity,
                                size_t *out_size)
{
    uint8_t trns[6];
    size_t channel;
    if (transparent_rgb == NULL) {
        if (out_size != NULL) *out_size = 0u;
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    for (channel = 0u; channel < 3u; channel++) {
        if (transparent_rgb[channel] > 255u) {
            if (out_size != NULL) *out_size = 0u;
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        trns[channel * 2u] = (uint8_t)(transparent_rgb[channel] >> 8);
        trns[channel * 2u + 1u] = (uint8_t)transparent_rgb[channel];
    }
    return png_encode_image(pixels, width, height, 3u, 2u, trns,
                            sizeof(trns), out, out_capacity, out_size);
}

size_t qwpng_gray16_bound(uint32_t width, uint32_t height)
{
    return png_bound(width, height, 2u);
}

size_t qwpng_gray_alpha16_bound(uint32_t width, uint32_t height)
{
    return png_bound(width, height, 4u);
}

size_t qwpng_rgb16_bound(uint32_t width, uint32_t height)
{
    return png_bound(width, height, 6u);
}

size_t qwpng_rgba16_bound(uint32_t width, uint32_t height)
{
    return png_bound(width, height, 8u);
}

size_t qwpng_gray16_trns_bound(uint32_t width, uint32_t height)
{
    return png_bound_trns(width, height, 2u, 2u);
}

size_t qwpng_rgb16_trns_bound(uint32_t width, uint32_t height)
{
    return png_bound_trns(width, height, 6u, 6u);
}

static QwStatus png_encode_image16(const uint16_t *samples, uint32_t width,
                                   uint32_t height, size_t channels,
                                   uint8_t color_type, const uint8_t *trns,
                                   size_t trns_size, uint8_t *out,
                                   size_t out_capacity, size_t *out_size)
{
    size_t row_samples;
    size_t row_bytes;
    size_t raw_size;
    size_t zlib_capacity;
    size_t zlib_size = 0u;
    size_t total;
    size_t trns_chunk = trns_size != 0u ? 12u + trns_size : 0u;
    size_t position;
    size_t row;
    size_t sample;
    uint8_t *raw = NULL;
    uint8_t *compressed = NULL;
    uint8_t ihdr[13];

    if (out_size != NULL) {
        *out_size = 0u;
    }
    if (samples == NULL || out == NULL || out_size == NULL || width == 0u ||
        height == 0u || channels == 0u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if ((trns_size != 0u && trns == NULL) || trns_size > SIZE_MAX - 12u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (width > QW_PNG_DEFAULT_MAX_DIMENSION ||
        height > QW_PNG_DEFAULT_MAX_DIMENSION ||
        (size_t)width > SIZE_MAX / (channels * 2u)) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if ((size_t)width * (size_t)height > QW_PNG_MAX_ENCODE_PIXELS) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    row_samples = (size_t)width * channels;
    if (row_samples > SIZE_MAX / 2u) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    row_bytes = row_samples * 2u;
    if (row_bytes == SIZE_MAX ||
        height > SIZE_MAX / (row_bytes + 1u)) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    raw_size = (row_bytes + 1u) * (size_t)height;
    zlib_capacity = qwdeflate_zlib_bound(raw_size);
    if (zlib_capacity == SIZE_MAX) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    raw = (uint8_t *)malloc(raw_size);
    compressed = (uint8_t *)malloc(zlib_capacity);
    if (raw == NULL || compressed == NULL) {
        free(raw);
        free(compressed);
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    for (row = 0u; row < (size_t)height; ++row) {
        uint8_t *target = raw + row * (row_bytes + 1u);
        target[0] = 0u;
        for (sample = 0u; sample < row_samples; ++sample) {
            uint16_t value = samples[row * row_samples + sample];
            target[1u + sample * 2u] = (uint8_t)(value >> 8);
            target[1u + sample * 2u + 1u] = (uint8_t)value;
        }
    }
    if (qwdeflate_deflate_zlib(raw, raw_size, compressed, zlib_capacity,
                               &zlib_size) != QW_STATUS_OK) {
        free(raw);
        free(compressed);
        return QW_STATUS_ERR_INTERNAL;
    }
    free(raw);
    raw = NULL;
    if (zlib_size > UINT32_MAX ||
        zlib_size > SIZE_MAX - PNG_OVERHEAD - trns_chunk) {
        free(compressed);
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    total = PNG_OVERHEAD + zlib_size + trns_chunk;
    if (total > out_capacity) {
        free(compressed);
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    memcpy(out, png_signature, PNG_SIGNATURE_SIZE);
    position = PNG_SIGNATURE_SIZE;
    png_write_be32(ihdr, width);
    png_write_be32(ihdr + 4u, height);
    ihdr[8] = 16u;
    ihdr[9] = color_type;
    ihdr[10] = 0u;
    ihdr[11] = 0u;
    ihdr[12] = 0u;
    png_put_chunk(out, &position, "IHDR", ihdr, sizeof(ihdr));
    if (trns_size != 0u) {
        png_put_chunk(out, &position, "tRNS", trns, trns_size);
    }
    png_put_chunk(out, &position, "IDAT", compressed, zlib_size);
    png_put_chunk(out, &position, "IEND", NULL, 0u);
    free(compressed);
    *out_size = position;
    return QW_STATUS_OK;
}

QwStatus qwpng_encode_gray16(const uint16_t *samples, uint32_t width,
                             uint32_t height, uint8_t *out,
                             size_t out_capacity, size_t *out_size)
{
    return png_encode_image16(samples, width, height, 1u, 0u, NULL, 0u, out,
                              out_capacity, out_size);
}

QwStatus qwpng_encode_gray_alpha16(const uint16_t *samples, uint32_t width,
                                   uint32_t height, uint8_t *out,
                                   size_t out_capacity, size_t *out_size)
{
    return png_encode_image16(samples, width, height, 2u, 4u, NULL, 0u, out,
                              out_capacity, out_size);
}

QwStatus qwpng_encode_rgb16(const uint16_t *samples, uint32_t width,
                            uint32_t height, uint8_t *out,
                            size_t out_capacity, size_t *out_size)
{
    return png_encode_image16(samples, width, height, 3u, 2u, NULL, 0u, out,
                              out_capacity, out_size);
}

QwStatus qwpng_encode_rgba16(const uint16_t *samples, uint32_t width,
                             uint32_t height, uint8_t *out,
                             size_t out_capacity, size_t *out_size)
{
    return png_encode_image16(samples, width, height, 4u, 6u, NULL, 0u, out,
                              out_capacity, out_size);
}

QwStatus qwpng_encode_gray16_trns(const uint16_t *samples, uint32_t width,
                                  uint32_t height, uint16_t transparent_gray,
                                  uint8_t *out, size_t out_capacity,
                                  size_t *out_size)
{
    uint8_t trns[2];
    trns[0] = (uint8_t)(transparent_gray >> 8);
    trns[1] = (uint8_t)transparent_gray;
    return png_encode_image16(samples, width, height, 1u, 0u, trns,
                              sizeof(trns), out, out_capacity, out_size);
}

QwStatus qwpng_encode_rgb16_trns(const uint16_t *samples, uint32_t width,
                                 uint32_t height,
                                 const uint16_t transparent_rgb[3],
                                 uint8_t *out, size_t out_capacity,
                                 size_t *out_size)
{
    uint8_t trns[6];
    size_t channel;
    if (transparent_rgb == NULL) {
        if (out_size != NULL) *out_size = 0u;
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    for (channel = 0u; channel < 3u; channel++) {
        trns[channel * 2u] = (uint8_t)(transparent_rgb[channel] >> 8);
        trns[channel * 2u + 1u] = (uint8_t)transparent_rgb[channel];
    }
    return png_encode_image16(samples, width, height, 3u, 2u, trns,
                              sizeof(trns), out, out_capacity, out_size);
}
