#ifndef QUIREWISE_PNG_ENCODE_INTERNAL_H
#define QUIREWISE_PNG_ENCODE_INTERNAL_H

/*
 * Private helpers shared by the generic static encoder and the extended APNG
 * writer (same library, not installed).
 */

#include "quirewise/png/png.h"

#include <stddef.h>

/* Total filtered raw-stream size for an image/frame, including one filter
 * byte per scanline and all Adam7 passes.  Returns 0 for invalid parameters
 * or size overflow. */
size_t qwpng_priv_raw_stream_size(uint32_t width, uint32_t height,
                                  uint8_t color_type, uint8_t bit_depth,
                                  uint8_t interlace);

/* Byte length of one scanline row for a pass width. */
size_t qwpng_priv_row_bytes(size_t pass_width, uint8_t color_type,
                            uint8_t bit_depth);

/* Builds the completely filtered raw stream (fixed filter 0..4 or adaptive
 * filter 5 at QW_PNG_FILTER_ADAPTIVE) for one image/frame.  pixels is the
 * unpacked 8-bit sample path for bit_depth <= 8 and samples the host-endian
 * path for bit_depth 16.  scratch must hold at least
 * 4 * (qwpng_priv_row_bytes(width, color_type, bit_depth) + 1) bytes.
 * Returns 1 when raw_size bytes were written. */
int qwpng_priv_build_raw(uint32_t width, uint32_t height, uint8_t color_type,
                         uint8_t bit_depth, uint8_t interlace, uint8_t filter,
                         const uint8_t *pixels, const uint16_t *samples,
                         uint8_t *raw, size_t raw_size, uint8_t *scratch);

#endif /* QUIREWISE_PNG_ENCODE_INTERNAL_H */
