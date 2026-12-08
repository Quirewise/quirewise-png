#ifndef QUIREWISE_PNG_H
#define QUIREWISE_PNG_H

/*
 * PNG codec, first-party implementation.
 *
 * Zero third-party dependencies. The only dependency is the sibling
 * Quirewise::Deflate package (RFC 1951/1950), so PNG streams are compressed
 * and decompressed by our own code.
 *
 * Encoder: non-interlaced grayscale (8-bit) and RGB (8-bit), filter type 0,
 * one IDAT chunk, zlib-wrapped DEFLATE. This is the subset the document
 * pipeline needs when it has to carry a raster as a self-describing payload.
 *
 * Decoder: colour types 0/2/3/4/6, bit depths 1/2/4/8/16, Adam7 interlace,
 * tRNS and palette handling, into a newly allocated RGB24 buffer.
 */

#include "quirewise/types/status.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Bumped only for ABI-incompatible changes to the declarations below. */
#define QUIREWISE_PNG_ABI_VERSION 1u

uint32_t qwpng_abi_version(void);

/* Upper bounds for the encoders below. */
size_t qwpng_gray8_bound(uint32_t width, uint32_t height);
size_t qwpng_rgb8_bound(uint32_t width, uint32_t height);

/* Encodes width*height gray samples (row-major, no padding) as a PNG.
 * Returns 1 on success and writes the byte length through out_size. */
QwStatus qwpng_encode_gray8(const uint8_t *pixels, uint32_t width, uint32_t height,
                       uint8_t *out, size_t out_capacity, size_t *out_size);

/* Encodes width*height RGB triples (row-major, no padding) as a PNG.
 * Returns 1 on success and writes the byte length through out_size. */
QwStatus qwpng_encode_rgb8(const uint8_t *pixels, uint32_t width, uint32_t height,
                      uint8_t *out, size_t out_capacity, size_t *out_size);

/*
 * Decodes a PNG into a newly allocated RGB24 buffer (width * height * 3,
 * row-major, no padding). On success *out_pixels is malloc-owned and must be
 * released with qwpng_free(); the dimension pointers may be NULL.
 * Returns 1 on success, 0 on malformed or unsupported input.
 */
QwStatus qwpng_decode_rgb8(const uint8_t *data, size_t size, uint8_t **out_pixels,
                      uint32_t *out_width, uint32_t *out_height);

/* Releases a buffer returned by qwpng_decode_rgb8. NULL is accepted. */
void qwpng_free(void *pixels);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PNG_H */
