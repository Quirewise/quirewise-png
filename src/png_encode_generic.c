/* Generic static PNG encoder (ISO/IEC 15948).  Covers all legal colour type /
 * bit-depth combinations, Adam7, fixed and adaptive row filters, multiple
 * IDAT chunks, palette/tRNS and optional metadata embedding.  See
 * quirewise/png/png.h for the public contract. */

#include "quirewise/png/png.h"

#include "quirewise/deflate/deflate.h"
#include "png_encode_internal.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define PNG_GEN_SIGNATURE_SIZE 8u
#define PNG_GEN_CHUNK_OVERHEAD 12u
#define PNG_GEN_MAX_PALETTE_ENTRIES 256u
#define PNG_GEN_IDAT_MAX UINT32_C(0x7FFFFFFF)

static const uint8_t png_gen_signature[PNG_GEN_SIGNATURE_SIZE] = {
    0x89u, 'P', 'N', 'G', 0x0Du, 0x0Au, 0x1Au, 0x0Au
};

typedef struct PngGenLayout {
    size_t channels;
    size_t pixel_count;
    size_t raw_size;
    size_t zlib_capacity;
    size_t trns_size;
    size_t idat_count;
    size_t base_overhead;
} PngGenLayout;

static void png_gen_put32(uint8_t *out, uint32_t value)
{
    out[0] = (uint8_t)(value >> 24);
    out[1] = (uint8_t)(value >> 16);
    out[2] = (uint8_t)(value >> 8);
    out[3] = (uint8_t)value;
}

static void png_gen_put_chunk(uint8_t *out, size_t *position,
                              const char type[4], const uint8_t *payload,
                              size_t payload_size)
{
    uint8_t *chunk = out + *position;
    png_gen_put32(chunk, (uint32_t)payload_size);
    memcpy(chunk + 4u, type, 4u);
    if (payload_size > 0u) {
        memcpy(chunk + 8u, payload, payload_size);
    }
    png_gen_put32(chunk + 8u + payload_size,
                  qwdeflate_crc32(chunk + 4u, 4u + payload_size));
    *position += PNG_GEN_CHUNK_OVERHEAD + payload_size;
}

static size_t png_gen_channels(uint8_t color_type)
{
    switch (color_type) {
    case 0u:
        return 1u;
    case 2u:
        return 3u;
    case 3u:
        return 1u;
    case 4u:
        return 2u;
    case 6u:
        return 4u;
    default:
        return 0u;
    }
}

static int png_gen_depth_valid(uint8_t color_type, uint8_t bit_depth)
{
    switch (color_type) {
    case 0u:
        return bit_depth == 1u || bit_depth == 2u || bit_depth == 4u ||
               bit_depth == 8u || bit_depth == 16u;
    case 2u:
    case 4u:
    case 6u:
        return bit_depth == 8u || bit_depth == 16u;
    case 3u:
        return bit_depth == 1u || bit_depth == 2u || bit_depth == 4u ||
               bit_depth == 8u;
    default:
        return 0;
    }
}

static uint32_t png_gen_sample_max(uint8_t bit_depth)
{
    if (bit_depth >= 16u) {
        return 65535u;
    }
    return (1u << (unsigned)bit_depth) - 1u;
}

static int png_gen_pass_geometry(uint8_t interlace, unsigned pass,
                                 uint32_t width, uint32_t height,
                                 size_t *out_start_x, size_t *out_start_y,
                                 size_t *out_step_x, size_t *out_step_y,
                                 size_t *out_width, size_t *out_height)
{
    static const size_t start_x[7] = {0u, 4u, 0u, 2u, 0u, 1u, 0u};
    static const size_t start_y[7] = {0u, 0u, 4u, 0u, 2u, 0u, 1u};
    static const size_t step_x[7] = {8u, 8u, 4u, 4u, 2u, 2u, 1u};
    static const size_t step_y[7] = {8u, 8u, 8u, 4u, 4u, 2u, 2u};

    *out_start_x = 0u;
    *out_start_y = 0u;
    *out_step_x = 1u;
    *out_step_y = 1u;
    if (!interlace) {
        if (pass != 0u) {
            return 0;
        }
        *out_width = (size_t)width;
        *out_height = (size_t)height;
        return 1;
    }
    if (pass >= 7u) {
        return 0;
    }
    *out_start_x = start_x[pass];
    *out_start_y = start_y[pass];
    *out_step_x = step_x[pass];
    *out_step_y = step_y[pass];
    *out_width = (size_t)width > start_x[pass]
                     ? ((size_t)width - start_x[pass] + step_x[pass] - 1u) /
                           step_x[pass]
                     : 0u;
    *out_height = (size_t)height > start_y[pass]
                      ? ((size_t)height - start_y[pass] + step_y[pass] - 1u) /
                            step_y[pass]
                      : 0u;
    return 1;
}

static size_t png_gen_row_bytes(size_t pass_width, size_t channels,
                                uint8_t bit_depth)
{
    size_t bits = pass_width * channels * (size_t)bit_depth;
    return bits / 8u + (bits % 8u != 0u ? 1u : 0u);
}

size_t qwpng_priv_row_bytes(size_t pass_width, uint8_t color_type,
                            uint8_t bit_depth)
{
    return png_gen_row_bytes(pass_width, png_gen_channels(color_type),
                             bit_depth);
}

size_t qwpng_priv_raw_stream_size(uint32_t width, uint32_t height,
                                  uint8_t color_type, uint8_t bit_depth,
                                  uint8_t interlace)
{
    size_t channels = png_gen_channels(color_type);
    size_t raw_size = 0u;
    unsigned passes = interlace ? 7u : 1u;
    unsigned pass;

    if (width == 0u || height == 0u || channels == 0u ||
        !png_gen_depth_valid(color_type, bit_depth) || interlace > 1u) {
        return 0u;
    }
    for (pass = 0u; pass < passes; ++pass) {
        size_t start_x, start_y, step_x, step_y, pass_width, pass_height;
        size_t row_bytes, pass_size;
        if (!png_gen_pass_geometry(interlace, pass, width, height, &start_x,
                                   &start_y, &step_x, &step_y, &pass_width,
                                   &pass_height)) {
            return 0u;
        }
        (void)start_x;
        (void)start_y;
        (void)step_x;
        (void)step_y;
        if (pass_width == 0u || pass_height == 0u) {
            continue;
        }
        if (pass_width > SIZE_MAX / (channels * (size_t)bit_depth)) {
            return 0u;
        }
        row_bytes = png_gen_row_bytes(pass_width, channels, bit_depth);
        if (row_bytes == SIZE_MAX ||
            row_bytes + 1u > SIZE_MAX / pass_height) {
            return 0u;
        }
        pass_size = (row_bytes + 1u) * pass_height;
        if (raw_size > SIZE_MAX - pass_size) {
            return 0u;
        }
        raw_size += pass_size;
    }
    return raw_size;
}

static QwStatus png_gen_validate(const QwPngEncodeOptions *options,
                                 PngGenLayout *layout)
{
    size_t index;
    size_t extra = 0u;
    size_t raw_size = 0u;
    size_t zlib_bound;
    size_t total;
    size_t channels;
    size_t pixel_count;
    uint8_t color_type;
    uint8_t bit_depth;
    QwPngMetadata *metadata;

    if (options == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    metadata = (QwPngMetadata *)options->metadata;
    if (options->struct_size != 0u &&
        options->struct_size != sizeof(*options)) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    color_type = options->color_type;
    bit_depth = options->bit_depth;
    channels = png_gen_channels(color_type);
    if (options->width == 0u || options->height == 0u || channels == 0u ||
        !png_gen_depth_valid(color_type, bit_depth)) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (options->interlace > 1u ||
        options->filter > QW_PNG_FILTER_ADAPTIVE) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (options->idat_chunk_size > PNG_GEN_IDAT_MAX) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (options->width > QW_PNG_DEFAULT_MAX_DIMENSION ||
        options->height > QW_PNG_DEFAULT_MAX_DIMENSION ||
        (size_t)options->width > SIZE_MAX / channels) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    pixel_count = (size_t)options->width * (size_t)options->height;
    if (pixel_count > QW_PNG_MAX_ENCODE_PIXELS) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (pixel_count > SIZE_MAX / channels) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (bit_depth == 16u) {
        if (options->samples == NULL ||
            options->samples_count != pixel_count * channels) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
    } else if (options->pixels == NULL ||
               options->pixels_size != pixel_count * channels) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (color_type == 3u) {
        size_t limit = (size_t)1u << (unsigned)bit_depth;
        if (limit > PNG_GEN_MAX_PALETTE_ENTRIES) {
            limit = PNG_GEN_MAX_PALETTE_ENTRIES;
        }
        if (options->palette == NULL || options->palette_entries == 0u ||
            options->palette_entries > limit ||
            options->palette_alpha_count > options->palette_entries ||
            (options->palette_alpha_count > 0u &&
             options->palette_alpha == NULL) ||
            options->has_trns != 0u) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        layout->trns_size = options->palette_alpha_count;
    } else {
        if (options->palette != NULL || options->palette_entries != 0u ||
            options->palette_alpha != NULL ||
            options->palette_alpha_count != 0u) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        layout->trns_size = 0u;
        if (options->has_trns) {
            if (color_type == 0u) {
                if ((uint32_t)options->transparent_gray >
                    png_gen_sample_max(bit_depth)) {
                    return QW_STATUS_ERR_INVALID_ARGUMENT;
                }
                layout->trns_size = 2u;
            } else if (color_type == 2u) {
                for (index = 0u; index < 3u; ++index) {
                    if ((uint32_t)options->transparent_rgb[index] >
                        png_gen_sample_max(bit_depth)) {
                        return QW_STATUS_ERR_INVALID_ARGUMENT;
                    }
                }
                layout->trns_size = 6u;
            } else {
                return QW_STATUS_ERR_INVALID_ARGUMENT;
            }
        }
    }
    if (options->metadata == NULL) {
        if (options->metadata_flags != 0u) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
    } else {
        size_t count = 0u;
        if ((options->metadata_flags & ~QW_PNG_META_EMBED_COPY_UNSAFE_CHUNKS) !=
            0u) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        if (qwpng_meta_count(metadata, &count) != QW_STATUS_OK) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        for (index = 0u; index < count; ++index) {
            QwPngMetaChunk chunk;
            memset(&chunk, 0, sizeof(chunk));
            if (qwpng_meta_chunk(metadata, index, &chunk) != QW_STATUS_OK) {
                return QW_STATUS_ERR_INVALID_ARGUMENT;
            }
            if (!(chunk.type[3] >= 'a' && chunk.type[3] <= 'z') &&
                (options->metadata_flags &
                 QW_PNG_META_EMBED_COPY_UNSAFE_CHUNKS) == 0u) {
                return QW_STATUS_ERR_INVALID_ARGUMENT;
            }
            if (chunk.payload_size > PNG_GEN_IDAT_MAX ||
                extra > SIZE_MAX - (PNG_GEN_CHUNK_OVERHEAD +
                                    chunk.payload_size)) {
                return QW_STATUS_ERR_RESOURCE_LIMIT;
            }
            extra += PNG_GEN_CHUNK_OVERHEAD + chunk.payload_size;
        }
    }

    raw_size = qwpng_priv_raw_stream_size(options->width, options->height,
                                          color_type, bit_depth,
                                          options->interlace);
    if (raw_size == 0u) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    zlib_bound = qwdeflate_zlib_bound(raw_size);
    if (zlib_bound == SIZE_MAX) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    {
        size_t idat_count;
        if (options->idat_chunk_size == 0u) {
            idat_count = 1u;
        } else {
            size_t chunk = options->idat_chunk_size;
            if (zlib_bound > SIZE_MAX - (chunk - 1u)) {
                return QW_STATUS_ERR_RESOURCE_LIMIT;
            }
            idat_count = (zlib_bound + chunk - 1u) / chunk;
        }
        layout->idat_count = idat_count;
    }
    total = PNG_GEN_SIGNATURE_SIZE + PNG_GEN_CHUNK_OVERHEAD + 13u +
            PNG_GEN_CHUNK_OVERHEAD;
    if (color_type == 3u) {
        if (options->palette_entries > (SIZE_MAX - 12u) / 3u) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        total += 12u + 3u * options->palette_entries;
    }
    if (layout->trns_size > 0u) {
        total += 12u + layout->trns_size;
    }
    if (layout->idat_count > (SIZE_MAX - total) / 12u) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    total += layout->idat_count * 12u;
    if (zlib_bound > SIZE_MAX - total) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    total += zlib_bound;
    if (extra > SIZE_MAX - total) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    total += extra;
    layout->channels = channels;
    layout->pixel_count = pixel_count;
    layout->raw_size = raw_size;
    layout->zlib_capacity = zlib_bound;
    layout->base_overhead =
        total - zlib_bound - layout->idat_count * 12u - extra;
    return QW_STATUS_OK;
}

size_t qwpng_encode_bound(const QwPngEncodeOptions *options)
{
    PngGenLayout layout;
    size_t extra = 0u;
    size_t index;
    size_t count = 0u;
    size_t total;

    if (options == NULL ||
        png_gen_validate(options, &layout) != QW_STATUS_OK) {
        return 0u;
    }
    if (options->metadata != NULL) {
        if (qwpng_meta_count(options->metadata, &count) != QW_STATUS_OK) {
            return 0u;
        }
        for (index = 0u; index < count; ++index) {
            QwPngMetaChunk chunk;
            memset(&chunk, 0, sizeof(chunk));
            if (qwpng_meta_chunk(options->metadata, index, &chunk) !=
                QW_STATUS_OK) {
                return 0u;
            }
            extra += PNG_GEN_CHUNK_OVERHEAD + chunk.payload_size;
        }
    }
    total = layout.base_overhead + layout.idat_count * 12u +
            layout.zlib_capacity;
    if (extra > SIZE_MAX - total) {
        return 0u;
    }
    return total + extra;
}

static QwStatus png_gen_validate_samples(const QwPngEncodeOptions *options,
                                         const PngGenLayout *layout)
{
    size_t index;
    size_t count = layout->pixel_count * layout->channels;

    if (options->bit_depth == 16u) {
        return QW_STATUS_OK;
    }
    if (options->color_type == 3u) {
        for (index = 0u; index < count; ++index) {
            if ((size_t)options->pixels[index] >= options->palette_entries) {
                return QW_STATUS_ERR_INVALID_ARGUMENT;
            }
        }
    } else if (options->bit_depth < 8u) {
        uint32_t maximum = png_gen_sample_max(options->bit_depth);
        for (index = 0u; index < count; ++index) {
            if ((uint32_t)options->pixels[index] > maximum) {
                return QW_STATUS_ERR_INVALID_ARGUMENT;
            }
        }
    }
    return QW_STATUS_OK;
}

static void png_gen_gather_row(uint32_t width, uint32_t height,
                               uint8_t bit_depth, uint8_t interlace,
                               size_t channels, unsigned pass, size_t row,
                               const uint8_t *pixels,
                               const uint16_t *samples, uint8_t *destination)
{
    size_t start_x, start_y, step_x, step_y, pass_width, pass_height;
    size_t row_bytes;
    size_t column;
    size_t channel;

    start_x = 0u;
    start_y = 0u;
    step_x = 1u;
    step_y = 1u;
    pass_width = 0u;
    pass_height = 0u;
    (void)png_gen_pass_geometry(interlace, pass, width, height, &start_x,
                                &start_y, &step_x, &step_y, &pass_width,
                                &pass_height);
    row_bytes = png_gen_row_bytes(pass_width, channels, bit_depth);
    memset(destination, 0, row_bytes);
    for (column = 0u; column < pass_width; ++column) {
        size_t x = start_x + column * step_x;
        size_t y = start_y + row * step_y;
        size_t pixel = y * (size_t)width + x;
        for (channel = 0u; channel < channels; ++channel) {
            size_t sample = pixel * channels + channel;
            if (bit_depth == 16u) {
                uint16_t value = samples[sample];
                destination[(column * channels + channel) * 2u] =
                    (uint8_t)(value >> 8);
                destination[(column * channels + channel) * 2u + 1u] =
                    (uint8_t)value;
            } else {
                uint32_t value = pixels[sample];
                if (bit_depth == 8u) {
                    destination[column * channels + channel] =
                        (uint8_t)value;
                } else {
                    size_t bit = (column * channels + channel) *
                                 (size_t)bit_depth;
                    unsigned shift = 8u - (unsigned)bit_depth -
                                     (unsigned)(bit % 8u);
                    destination[bit / 8u] |= (uint8_t)(
                        (value & ((UINT32_C(1) << bit_depth) - 1u))
                        << shift);
                }
            }
        }
    }
}

static unsigned png_gen_paeth(unsigned left, unsigned up, unsigned up_left)
{
    int prediction = (int)left + (int)up - (int)up_left;
    int left_distance = prediction - (int)left;
    int up_distance = prediction - (int)up;
    int up_left_distance = prediction - (int)up_left;
    if (left_distance < 0) {
        left_distance = -left_distance;
    }
    if (up_distance < 0) {
        up_distance = -up_distance;
    }
    if (up_left_distance < 0) {
        up_left_distance = -up_left_distance;
    }
    if (left_distance <= up_distance && left_distance <= up_left_distance) {
        return left;
    }
    if (up_distance <= up_left_distance) {
        return up;
    }
    return up_left;
}

static void png_gen_filter_row(uint8_t *out, const uint8_t *current,
                               const uint8_t *previous, size_t row_bytes,
                               size_t bytes_per_pixel, unsigned filter)
{
    size_t index;
    out[0] = (uint8_t)filter;
    for (index = 0u; index < row_bytes; ++index) {
        unsigned left = index >= bytes_per_pixel
                            ? current[index - bytes_per_pixel]
                            : 0u;
        unsigned up = previous != NULL ? previous[index] : 0u;
        unsigned up_left =
            previous != NULL && index >= bytes_per_pixel
                ? previous[index - bytes_per_pixel]
                : 0u;
        unsigned predictor;
        if (filter == 1u) {
            predictor = left;
        } else if (filter == 2u) {
            predictor = up;
        } else if (filter == 3u) {
            predictor = (left + up) / 2u;
        } else if (filter == 4u) {
            predictor = png_gen_paeth(left, up, up_left);
        } else {
            predictor = 0u;
        }
        out[1u + index] = (uint8_t)(current[index] - predictor);
    }
}

static size_t png_gen_filter_sum(const uint8_t *filtered, size_t row_bytes)
{
    size_t index;
    size_t sum = 0u;
    for (index = 0u; index < row_bytes; ++index) {
        unsigned value = filtered[1u + index];
        sum += value < 128u ? value : 256u - value;
    }
    return sum;
}

/* Writes the complete filtered raw stream.  Returns 1 when exactly raw_size
 * bytes were written. */
int qwpng_priv_build_raw(uint32_t width, uint32_t height, uint8_t color_type,
                         uint8_t bit_depth, uint8_t interlace, uint8_t filter,
                         const uint8_t *pixels, const uint16_t *samples,
                         uint8_t *raw, size_t raw_size, uint8_t *scratch)
{
    size_t channels = png_gen_channels(color_type);
    size_t stride = png_gen_row_bytes((size_t)width, channels, bit_depth) + 1u;
    uint8_t *current = scratch;
    uint8_t *previous = scratch + stride;
    uint8_t *candidate = scratch + 2u * stride;
    uint8_t *alternative = scratch + 3u * stride;
    size_t raw_position = 0u;
    unsigned passes = interlace ? 7u : 1u;
    unsigned pass;

    for (pass = 0u; pass < passes; ++pass) {
        size_t start_x, start_y, step_x, step_y, pass_width, pass_height;
        size_t row_bytes;
        size_t bytes_per_pixel;
        size_t row;

        if (!png_gen_pass_geometry(interlace, pass, width, height, &start_x,
                                   &start_y, &step_x, &step_y, &pass_width,
                                   &pass_height)) {
            return 0;
        }
        (void)start_x;
        (void)start_y;
        (void)step_x;
        (void)step_y;
        if (pass_width == 0u || pass_height == 0u) {
            continue;
        }
        row_bytes = png_gen_row_bytes(pass_width, channels, bit_depth);
        bytes_per_pixel =
            (channels * (size_t)bit_depth + 7u) / 8u;
        memset(previous, 0, row_bytes);
        for (row = 0u; row < pass_height; ++row) {
            uint8_t *chosen;
            uint8_t *work;
            png_gen_gather_row(width, height, bit_depth, interlace, channels,
                               pass, row, pixels, samples, current);
            if (filter <= 4u) {
                png_gen_filter_row(candidate, current,
                                   row > 0u ? previous : NULL, row_bytes,
                                   bytes_per_pixel, filter);
                chosen = candidate;
            } else {
                unsigned candidate_filter;
                size_t best_sum = SIZE_MAX;
                chosen = candidate;
                work = alternative;
                for (candidate_filter = 0u; candidate_filter <= 4u;
                     ++candidate_filter) {
                    size_t sum;
                    png_gen_filter_row(work, current,
                                       row > 0u ? previous : NULL, row_bytes,
                                       bytes_per_pixel, candidate_filter);
                    sum = png_gen_filter_sum(work, row_bytes);
                    if (sum < best_sum) {
                        uint8_t *swap = chosen;
                        best_sum = sum;
                        chosen = work;
                        work = swap;
                    }
                }
            }
            if (raw_position > raw_size ||
                row_bytes + 1u > raw_size - raw_position) {
                return 0;
            }
            memcpy(raw + raw_position, chosen, row_bytes + 1u);
            raw_position += row_bytes + 1u;
            {
                uint8_t *swap = current;
                current = previous;
                previous = swap;
            }
        }
    }
    return raw_position == raw_size;
}

static size_t png_gen_write_base(const QwPngEncodeOptions *options,
                                 const PngGenLayout *layout,
                                 const uint8_t *compressed, size_t zlib_size,
                                 uint8_t *out)
{
    uint8_t ihdr[13];
    uint8_t trns[6];
    size_t position = 0u;

    memcpy(out, png_gen_signature, PNG_GEN_SIGNATURE_SIZE);
    position = PNG_GEN_SIGNATURE_SIZE;
    png_gen_put32(ihdr, options->width);
    png_gen_put32(ihdr + 4u, options->height);
    ihdr[8] = options->bit_depth;
    ihdr[9] = options->color_type;
    ihdr[10] = 0u;
    ihdr[11] = 0u;
    ihdr[12] = options->interlace;
    png_gen_put_chunk(out, &position, "IHDR", ihdr, sizeof(ihdr));
    if (options->color_type == 3u) {
        png_gen_put_chunk(out, &position, "PLTE", options->palette,
                          3u * options->palette_entries);
    }
    if (layout->trns_size > 0u) {
        if (options->color_type == 3u) {
            png_gen_put_chunk(out, &position, "tRNS", options->palette_alpha,
                              options->palette_alpha_count);
        } else if (options->color_type == 0u) {
            trns[0] = (uint8_t)(options->transparent_gray >> 8);
            trns[1] = (uint8_t)options->transparent_gray;
            png_gen_put_chunk(out, &position, "tRNS", trns, 2u);
        } else {
            size_t channel;
            for (channel = 0u; channel < 3u; ++channel) {
                trns[channel * 2u] =
                    (uint8_t)(options->transparent_rgb[channel] >> 8);
                trns[channel * 2u + 1u] =
                    (uint8_t)options->transparent_rgb[channel];
            }
            png_gen_put_chunk(out, &position, "tRNS", trns, 6u);
        }
    }
    if (options->idat_chunk_size == 0u) {
        png_gen_put_chunk(out, &position, "IDAT", compressed, zlib_size);
    } else {
        size_t offset = 0u;
        while (offset < zlib_size) {
            size_t chunk = (size_t)options->idat_chunk_size;
            size_t remaining = zlib_size - offset;
            if (chunk > remaining) {
                chunk = remaining;
            }
            png_gen_put_chunk(out, &position, "IDAT", compressed + offset,
                              chunk);
            offset += chunk;
        }
    }
    png_gen_put_chunk(out, &position, "IEND", NULL, 0u);
    return position;
}

QwStatus qwpng_encode(const QwPngEncodeOptions *options, uint8_t *out,
                      size_t out_capacity, size_t *out_size)
{
    PngGenLayout layout;
    QwStatus status;
    size_t stride;
    size_t base_bound;
    size_t base_size;
    uint8_t *raw = NULL;
    uint8_t *compressed = NULL;
    uint8_t *scratch = NULL;
    uint8_t *base = NULL;
    size_t zlib_size = 0u;

    if (out_size != NULL) {
        *out_size = 0u;
    }
    if (options == NULL || out == NULL || out_size == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    status = png_gen_validate(options, &layout);
    if (status != QW_STATUS_OK) {
        return status;
    }
    status = png_gen_validate_samples(options, &layout);
    if (status != QW_STATUS_OK) {
        return status;
    }
    base_bound = layout.base_overhead + layout.idat_count * 12u +
                 layout.zlib_capacity;
    stride = png_gen_row_bytes((size_t)options->width, layout.channels,
                               options->bit_depth) + 1u;
    raw = (uint8_t *)malloc(layout.raw_size);
    compressed = (uint8_t *)malloc(layout.zlib_capacity);
    scratch = (uint8_t *)malloc(4u * stride);
    if (raw == NULL || compressed == NULL || scratch == NULL) {
        status = QW_STATUS_ERR_OUT_OF_MEMORY;
        goto cleanup;
    }
    if (!qwpng_priv_build_raw(options->width, options->height,
                              options->color_type, options->bit_depth,
                              options->interlace, options->filter,
                              options->pixels, options->samples, raw,
                              layout.raw_size, scratch)) {
        status = QW_STATUS_ERR_INTERNAL;
        goto cleanup;
    }
    if (qwdeflate_deflate_zlib(raw, layout.raw_size, compressed,
                               layout.zlib_capacity, &zlib_size) !=
        QW_STATUS_OK) {
        status = QW_STATUS_ERR_INTERNAL;
        goto cleanup;
    }
    {
        size_t idat_actual;
        if (options->idat_chunk_size == 0u) {
            idat_actual = 1u;
        } else {
            idat_actual = (zlib_size +
                           (size_t)options->idat_chunk_size - 1u) /
                          (size_t)options->idat_chunk_size;
        }
        base_size = layout.base_overhead + idat_actual * 12u + zlib_size;
    }
    if (options->metadata == NULL) {
        if (base_size > out_capacity) {
            status = QW_STATUS_ERR_RESOURCE_LIMIT;
            goto cleanup;
        }
        base_size = png_gen_write_base(options, &layout, compressed, zlib_size,
                                       out);
        *out_size = base_size;
        status = QW_STATUS_OK;
        goto cleanup;
    }
    base = (uint8_t *)malloc(base_bound);
    if (base == NULL) {
        status = QW_STATUS_ERR_OUT_OF_MEMORY;
        goto cleanup;
    }
    base_size = png_gen_write_base(options, &layout, compressed, zlib_size,
                                   base);
    status = qwpng_meta_embed(base, base_size, options->metadata,
                              options->metadata_flags, out, out_capacity,
                              out_size);
    if (status != QW_STATUS_OK) {
        *out_size = 0u;
    }

cleanup:
    free(raw);
    free(compressed);
    free(scratch);
    free(base);
    return status;
}
