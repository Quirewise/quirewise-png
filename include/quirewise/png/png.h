#ifndef QUIREWISE_PNG_H
#define QUIREWISE_PNG_H

/*
 * PNG codec, first-party implementation (ISO/IEC 15948).
 *
 * Zero third-party dependencies. The only dependency is the sibling
 * Quirewise::Deflate package (RFC 1951/1950), so PNG streams are compressed
 * and decompressed by our own code.
 *
 * Decoder scope:
 *   - colour types 0 (gray), 2 (RGB), 3 (indexed), 4 (gray+alpha), 6 (RGBA);
 *   - bit depths 1/2/4/8/16 for gray, 1/2/4/8 for indexed, 8/16 for
 *     RGB, gray+alpha and RGBA;
 *   - Adam7 interlace;
 *   - tRNS for gray, RGB and indexed colour, with alpha preserved;
 *   - CRC validation of every chunk, strict chunk ordering (IHDR first,
 *     PLTE/tRNS before IDAT, consecutive IDAT chunks, IEND last with no
 *     trailing bytes) and rejection of unknown critical chunks;
 *   - finite resource limits, see QwPngDecodeLimits.
 *
 * Decoded pixels use 8-bit channels, row-major top-down order and
 * stride == width * channels. Alpha is straight (unassociated) and is never
 * composited onto a background by this package. The output format follows
 * the source:
 *   - gray without tRNS                       -> QW_PNG_PIXEL_GRAY8
 *   - RGB or indexed colour without tRNS      -> QW_PNG_PIXEL_RGB24
 *   - gray/RGB with tRNS, indexed with tRNS,
 *     gray+alpha, RGBA                        -> QW_PNG_PIXEL_RGBA32
 * Gray samples with 1/2/4 bits are expanded to 8 bits with exact scaling;
 * 16-bit samples are reduced to 8 bits by rounding to nearest (matching the
 * reduction rule Image used before PNG decoding moved into this package). A
 * palette index outside PLTE is rejected as malformed input.
 *
 * Encoder scope: 8-bit, non-interlaced gray, gray+alpha, RGB and RGBA with
 * filter type 0 and one IDAT chunk. Alpha is written straight.
 *
 * Status convention: every function that returns QwStatus returns
 * QW_STATUS_OK (0) on success and a negative QwStatus value on failure.
 * Success is never reported as 1. qwpng_probe is a boolean predicate.
 */

#include "quirewise/types/status.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Bumped only for ABI-incompatible changes to the declarations below. */
#define QUIREWISE_PNG_ABI_VERSION 2u

/* Default decode limits; a zero field in QwPngDecodeLimits selects these. */
#define QW_PNG_DEFAULT_MAX_DIMENSION ((uint32_t)32768u)
#define QW_PNG_DEFAULT_MAX_PIXELS ((size_t)20000000u)
#define QW_PNG_DEFAULT_MAX_DECODED_BYTES ((size_t)80000000u)

/* Upper bound for the 8-bit encoders below. */
#define QW_PNG_MAX_ENCODE_PIXELS ((size_t)67108864u)

uint32_t qwpng_abi_version(void);

/* Returns 1 when data starts with the 8-byte PNG signature, 0 otherwise.
 * This is a predicate, not a status code; it does not validate chunks. */
int qwpng_probe(const void *data, size_t size);

/* Validates the chunk structure and CRC of every chunk and reports the IHDR
 * dimensions without inflating IDAT. Resource limits are not applied here.
 * On failure the dimension outputs are set to 0. */
QwStatus qwpng_peek_dimensions(const uint8_t *data, size_t size,
                               uint32_t *out_width, uint32_t *out_height);

/* Pixel layout of a decoded PNG image. */
typedef enum QwPngPixelFormat {
    QW_PNG_PIXEL_GRAY8 = 1,  /* one 8-bit gray sample per pixel */
    QW_PNG_PIXEL_RGB24 = 3,  /* R, G, B bytes per pixel */
    QW_PNG_PIXEL_RGBA32 = 4  /* R, G, B, A bytes per pixel, straight alpha */
} QwPngPixelFormat;

/* A decoded image. pixels is owned by the caller after a successful decode
 * and is released with qwpng_image_release(). stride == width * channels and
 * size == stride * height. */
typedef struct QwPngImage {
    uint8_t *pixels;
    size_t size;
    size_t stride;
    uint32_t width;
    uint32_t height;
    QwPngPixelFormat format;
} QwPngImage;

/* Resource bounds for one decode. A zero field selects the documented
 * default. Pass NULL to qwpng_decode_ex() to use all defaults. struct_size
 * must be 0 or sizeof(QwPngDecodeLimits). */
typedef struct QwPngDecodeLimits {
    size_t struct_size;
    uint32_t max_width;        /* 0 -> QW_PNG_DEFAULT_MAX_DIMENSION */
    uint32_t max_height;       /* 0 -> QW_PNG_DEFAULT_MAX_DIMENSION */
    size_t max_pixels;         /* 0 -> QW_PNG_DEFAULT_MAX_PIXELS */
    size_t max_decoded_bytes;  /* 0 -> QW_PNG_DEFAULT_MAX_DECODED_BYTES */
    size_t max_inflated_bytes; /* 0 -> 2 * max_decoded_bytes + 65536 */
} QwPngDecodeLimits;

/* Fills limits with zero fields and struct_size == sizeof(QwPngDecodeLimits).
 * NULL is accepted. */
void qwpng_decode_limits_init(QwPngDecodeLimits *limits);

/* Decodes a PNG using the default limits.
 *
 * On success out_image owns its pixels; release it with
 * qwpng_image_release(). On failure out_image is reset to zero and no buffer
 * is returned.
 *
 * Failure codes:
 *   QW_STATUS_ERR_INVALID_ARGUMENT  NULL data/output or zero input size, or
 *                                   an unsupported limits->struct_size.
 *   QW_STATUS_ERR_FORMAT            bad signature, truncated stream, CRC
 *                                   mismatch, malformed chunk ordering or
 *                                   header field, bad zlib stream, invalid
 *                                   filter, or a palette index outside PLTE.
 *   QW_STATUS_ERR_UNSUPPORTED       unknown critical chunk or an unsupported
 *                                   compression/filter/interlace method.
 *   QW_STATUS_ERR_RESOURCE_LIMIT    dimensions, pixels, decoded bytes or
 *                                   inflated bytes exceed the effective
 *                                   limits.
 *   QW_STATUS_ERR_OUT_OF_MEMORY     allocation failure. */
QwStatus qwpng_decode(const uint8_t *data, size_t size, QwPngImage *out_image);
QwStatus qwpng_decode_ex(const uint8_t *data, size_t size, QwPngImage *out_image,
                         const QwPngDecodeLimits *limits);

/* Convenience decoder for opaque images. It returns a newly allocated RGB24
 * buffer (width * height * 3, row-major, no padding) released with
 * qwpng_free(); gray samples are replicated to R == G == B.
 *
 * Alpha-bearing input (colour types 4/6, or tRNS on gray/RGB/indexed) is
 * rejected with QW_STATUS_ERR_UNSUPPORTED: this entry point never composites
 * transparency onto a background and never drops alpha. Use qwpng_decode()
 * when alpha must be retained.
 *
 * Return codes follow QwStatus (0 success, negative error; success is never
 * documented as 1). On failure *out_pixels is NULL and both dimensions are 0.
 * The dimension outputs may not be NULL. */
QwStatus qwpng_decode_rgb8(const uint8_t *data, size_t size,
                           uint8_t **out_pixels, uint32_t *out_width,
                           uint32_t *out_height);

/* Releases a buffer returned by qwpng_decode_rgb8. NULL is accepted. */
void qwpng_free(void *pixels);

/* Releases pixels owned by a QwPngImage and resets the value to zero. NULL,
 * a zeroed value and an already released value are accepted. */
void qwpng_image_release(QwPngImage *image);

/* Upper bounds for the encoders below. A zero dimension, a dimension above
 * QW_PNG_DEFAULT_MAX_DIMENSION, a pixel count above QW_PNG_MAX_ENCODE_PIXELS
 * or an overflowing bound yields 0. */
size_t qwpng_gray8_bound(uint32_t width, uint32_t height);
size_t qwpng_gray_alpha8_bound(uint32_t width, uint32_t height);
size_t qwpng_rgb8_bound(uint32_t width, uint32_t height);
size_t qwpng_rgba8_bound(uint32_t width, uint32_t height);

/* Encode width*height 8-bit samples, row-major with no padding, into a PNG
 * written to out[0..out_capacity). The byte length is written through
 * out_size (set to 0 on failure). The caller owns out; this package only
 * writes into it.
 *
 *   qwpng_encode_gray8       one gray sample per pixel (colour type 0)
 *   qwpng_encode_gray_alpha8 gray then alpha per pixel (colour type 4)
 *   qwpng_encode_rgb8        R, G, B per pixel (colour type 2)
 *   qwpng_encode_rgba8       R, G, B, A per pixel, straight alpha (type 6)
 *
 * Failure codes: QW_STATUS_ERR_INVALID_ARGUMENT (NULL argument or zero
 * dimension), QW_STATUS_ERR_RESOURCE_LIMIT (dimension/pixel/output budget
 * exceeded), QW_STATUS_ERR_OUT_OF_MEMORY, QW_STATUS_ERR_INTERNAL
 * (unexpected deflate failure). */
QwStatus qwpng_encode_gray8(const uint8_t *pixels, uint32_t width,
                            uint32_t height, uint8_t *out,
                            size_t out_capacity, size_t *out_size);
QwStatus qwpng_encode_gray_alpha8(const uint8_t *pixels, uint32_t width,
                                  uint32_t height, uint8_t *out,
                                  size_t out_capacity, size_t *out_size);
QwStatus qwpng_encode_rgb8(const uint8_t *pixels, uint32_t width,
                           uint32_t height, uint8_t *out,
                           size_t out_capacity, size_t *out_size);
QwStatus qwpng_encode_rgba8(const uint8_t *pixels, uint32_t width,
                            uint32_t height, uint8_t *out,
                            size_t out_capacity, size_t *out_size);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PNG_H */
