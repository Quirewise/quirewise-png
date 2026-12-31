/* PNG decoder (ISO/IEC 15948).  See quirewise/png/png.h for the public
 * contract.  All parsing, CRC validation, zlib inflation, unfiltering and
 * colour conversion happen here; the only external dependency is the sibling
 * Quirewise::Deflate package. */

#include "quirewise/png/png.h"

#include "quirewise/deflate/deflate.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define PNG_SIGNATURE_SIZE 8u
#define PNG_MAX_PALETTE_ENTRIES 256u
#define PNG_CHUNK_OVERHEAD 12u

static const uint8_t png_signature[PNG_SIGNATURE_SIZE] = {
    0x89u, 'P', 'N', 'G', 0x0Du, 0x0Au, 0x1Au, 0x0Au
};

typedef struct PngInfo {
    uint32_t width;
    uint32_t height;
    uint8_t bit_depth;
    uint8_t color_type;
    uint8_t interlace;
    uint8_t palette[PNG_MAX_PALETTE_ENTRIES * 3u];
    uint8_t palette_alpha[PNG_MAX_PALETTE_ENTRIES];
    uint32_t palette_entries;
    int have_palette;
    int have_transparency;
    uint16_t transparent_gray;
    uint16_t transparent_rgb[3];
    size_t idat_size;
} PngInfo;

typedef struct PngLimits {
    uint32_t max_width;
    uint32_t max_height;
    size_t max_pixels;
    size_t max_decoded_bytes;
    size_t max_inflated_bytes;
} PngLimits;

static uint32_t png_read_u32(const uint8_t *bytes)
{
    return ((uint32_t)bytes[0] << 24) | ((uint32_t)bytes[1] << 16) |
           ((uint32_t)bytes[2] << 8) | (uint32_t)bytes[3];
}

static uint32_t png_read_u16(const uint8_t *bytes)
{
    return ((uint32_t)bytes[0] << 8) | (uint32_t)bytes[1];
}

static size_t png_channels(uint8_t color_type)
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

static int png_bit_depth_valid(uint8_t color_type, uint8_t bit_depth)
{
    switch (color_type) {
    case 0u:
        return bit_depth == 1u || bit_depth == 2u || bit_depth == 4u ||
               bit_depth == 8u || bit_depth == 16u;
    case 2u:
        return bit_depth == 8u || bit_depth == 16u;
    case 3u:
        return bit_depth == 1u || bit_depth == 2u || bit_depth == 4u ||
               bit_depth == 8u;
    case 4u:
    case 6u:
        return bit_depth == 8u || bit_depth == 16u;
    default:
        return 0;
    }
}

static uint32_t png_sample_max(uint8_t bit_depth)
{
    return bit_depth >= 16u ? 65535u : ((1u << bit_depth) - 1u);
}

/* A chunk type is four ASCII letters; the third byte (the reserved bit) must
 * be uppercase, as required by the PNG specification. */
static int png_chunk_type_valid(const uint8_t *type)
{
    size_t index;
    for (index = 0u; index < 4u; ++index) {
        if (!((type[index] >= 'A' && type[index] <= 'Z') ||
              (type[index] >= 'a' && type[index] <= 'z'))) {
            return 0;
        }
    }
    return type[2] >= 'A' && type[2] <= 'Z';
}

/* Validates the signature, every chunk CRC and the chunk ordering rules, and
 * fills info.  Does not apply resource limits. */
static QwStatus png_parse_chunks(const uint8_t *data, size_t size, PngInfo *info)
{
    size_t position = PNG_SIGNATURE_SIZE;
    int have_ihdr = 0;
    int have_data = 0;
    int data_ended = 0;
    int have_end = 0;

    if (data == NULL || info == NULL || size < PNG_SIGNATURE_SIZE ||
        memcmp(data, png_signature, PNG_SIGNATURE_SIZE) != 0) {
        return QW_STATUS_ERR_FORMAT;
    }
    memset(info, 0, sizeof(*info));
    memset(info->palette_alpha, 0xFF, sizeof(info->palette_alpha));

    while (position < size) {
        uint32_t length;
        const uint8_t *type;
        const uint8_t *payload;
        size_t chunk_size;
        uint32_t expected_crc;

        if (size - position < PNG_CHUNK_OVERHEAD) {
            return QW_STATUS_ERR_FORMAT;
        }
        length = png_read_u32(data + position);
        type = data + position + 4u;
        payload = data + position + 8u;
        if ((size_t)length > size - position - PNG_CHUNK_OVERHEAD) {
            return QW_STATUS_ERR_FORMAT;
        }
        if (!png_chunk_type_valid(type)) {
            return QW_STATUS_ERR_FORMAT;
        }
        expected_crc = png_read_u32(payload + (size_t)length);
        if (qwdeflate_crc32(type, 4u + (size_t)length) != expected_crc) {
            return QW_STATUS_ERR_FORMAT;
        }
        chunk_size = PNG_CHUNK_OVERHEAD + (size_t)length;

        if (memcmp(type, "IHDR", 4u) == 0) {
            if (have_ihdr || position != PNG_SIGNATURE_SIZE || length != 13u) {
                return QW_STATUS_ERR_FORMAT;
            }
            info->width = png_read_u32(payload);
            info->height = png_read_u32(payload + 4u);
            info->bit_depth = payload[8];
            info->color_type = payload[9];
            info->interlace = payload[12];
            if (info->width == 0u || info->height == 0u ||
                !png_bit_depth_valid(info->color_type, info->bit_depth)) {
                return QW_STATUS_ERR_FORMAT;
            }
            if (payload[10] != 0u || payload[11] != 0u ||
                info->interlace > 1u) {
                return QW_STATUS_ERR_UNSUPPORTED;
            }
            have_ihdr = 1;
        } else if (!have_ihdr) {
            /* IHDR must be the first chunk. */
            return QW_STATUS_ERR_FORMAT;
        } else if (memcmp(type, "PLTE", 4u) == 0) {
            size_t entries;
            if (have_data || info->have_palette) {
                return QW_STATUS_ERR_FORMAT;
            }
            if (info->color_type == 0u || info->color_type == 4u) {
                return QW_STATUS_ERR_FORMAT;
            }
            if (length == 0u || length > PNG_MAX_PALETTE_ENTRIES * 3u ||
                length % 3u != 0u) {
                return QW_STATUS_ERR_FORMAT;
            }
            entries = (size_t)length / 3u;
            if (info->color_type == 3u &&
                entries > ((size_t)1u << info->bit_depth)) {
                return QW_STATUS_ERR_FORMAT;
            }
            memcpy(info->palette, payload, (size_t)length);
            info->palette_entries = (uint32_t)entries;
            info->have_palette = 1;
        } else if (memcmp(type, "tRNS", 4u) == 0) {
            if (have_data || info->have_transparency) {
                return QW_STATUS_ERR_FORMAT;
            }
            if (info->color_type == 0u) {
                uint32_t value;
                if (length != 2u) {
                    return QW_STATUS_ERR_FORMAT;
                }
                value = png_read_u16(payload);
                if (value > png_sample_max(info->bit_depth)) {
                    return QW_STATUS_ERR_FORMAT;
                }
                info->transparent_gray = (uint16_t)value;
            } else if (info->color_type == 2u) {
                uint32_t maximum = png_sample_max(info->bit_depth);
                size_t channel;
                if (length != 6u) {
                    return QW_STATUS_ERR_FORMAT;
                }
                for (channel = 0u; channel < 3u; ++channel) {
                    uint32_t value = png_read_u16(payload + channel * 2u);
                    if (value > maximum) {
                        return QW_STATUS_ERR_FORMAT;
                    }
                    info->transparent_rgb[channel] = (uint16_t)value;
                }
            } else if (info->color_type == 3u) {
                if (!info->have_palette || length == 0u ||
                    (size_t)length > (size_t)info->palette_entries) {
                    return QW_STATUS_ERR_FORMAT;
                }
                memcpy(info->palette_alpha, payload, (size_t)length);
            } else {
                return QW_STATUS_ERR_FORMAT;
            }
            info->have_transparency = 1;
        } else if (memcmp(type, "IDAT", 4u) == 0) {
            if (data_ended ||
                (info->color_type == 3u && !info->have_palette)) {
                return QW_STATUS_ERR_FORMAT;
            }
            if (info->idat_size > SIZE_MAX - (size_t)length) {
                return QW_STATUS_ERR_FORMAT;
            }
            info->idat_size += (size_t)length;
            have_data = 1;
        } else if (memcmp(type, "IEND", 4u) == 0) {
            if (length != 0u || !have_data) {
                return QW_STATUS_ERR_FORMAT;
            }
            /* IEND must be the last chunk: reject trailing bytes. */
            if (chunk_size != size - position) {
                return QW_STATUS_ERR_FORMAT;
            }
            have_end = 1;
            position = size;
            break;
        } else {
            /* Unknown chunk: ancillary chunks are skipped (their CRC was
             * already checked); unknown critical chunks are rejected. */
            if (!(type[0] >= 'a' && type[0] <= 'z')) {
                return QW_STATUS_ERR_UNSUPPORTED;
            }
        }

        if (have_data && memcmp(type, "IDAT", 4u) != 0) {
            data_ended = 1;
        }
        position += chunk_size;
    }

    if (!have_ihdr || !have_data || info->idat_size == 0u || !have_end) {
        return QW_STATUS_ERR_FORMAT;
    }
    return QW_STATUS_OK;
}

int qwpng_probe(const void *data, size_t size)
{
    if (data == NULL || size < PNG_SIGNATURE_SIZE) {
        return 0;
    }
    return memcmp(data, png_signature, PNG_SIGNATURE_SIZE) == 0;
}

QwStatus qwpng_peek_dimensions(const uint8_t *data, size_t size,
                               uint32_t *out_width, uint32_t *out_height)
{
    PngInfo info;
    QwStatus status;

    if (out_width == NULL || out_height == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_width = 0u;
    *out_height = 0u;
    if (data == NULL || size == 0u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    status = png_parse_chunks(data, size, &info);
    if (status != QW_STATUS_OK) {
        return status;
    }
    *out_width = info.width;
    *out_height = info.height;
    return QW_STATUS_OK;
}

static QwStatus png_resolve_limits(const QwPngDecodeLimits *limits,
                                   PngLimits *out)
{
    size_t max_bytes;

    out->max_width = QW_PNG_DEFAULT_MAX_DIMENSION;
    out->max_height = QW_PNG_DEFAULT_MAX_DIMENSION;
    out->max_pixels = QW_PNG_DEFAULT_MAX_PIXELS;
    out->max_decoded_bytes = QW_PNG_DEFAULT_MAX_DECODED_BYTES;
    out->max_inflated_bytes = 0u;
    if (limits != NULL) {
        if (limits->struct_size != 0u && limits->struct_size != sizeof(*limits)) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        if (limits->max_width != 0u) {
            out->max_width = limits->max_width;
        }
        if (limits->max_height != 0u) {
            out->max_height = limits->max_height;
        }
        if (limits->max_pixels != 0u) {
            out->max_pixels = limits->max_pixels;
        }
        if (limits->max_decoded_bytes != 0u) {
            out->max_decoded_bytes = limits->max_decoded_bytes;
        }
        out->max_inflated_bytes = limits->max_inflated_bytes;
    }
    if (out->max_inflated_bytes == 0u) {
        max_bytes = out->max_decoded_bytes;
        out->max_inflated_bytes = max_bytes <= (SIZE_MAX - 65536u) / 2u
                                      ? max_bytes * 2u + 65536u
                                      : SIZE_MAX;
    }
    return QW_STATUS_OK;
}

static int png_output_format(const PngInfo *info,
                             QwPngPixelFormat *out_format,
                             size_t *out_channels)
{
    switch (info->color_type) {
    case 0u:
        *out_format = info->have_transparency ? QW_PNG_PIXEL_RGBA32
                                              : QW_PNG_PIXEL_GRAY8;
        *out_channels = info->have_transparency ? 4u : 1u;
        return 1;
    case 2u:
    case 3u:
        *out_format = info->have_transparency ? QW_PNG_PIXEL_RGBA32
                                              : QW_PNG_PIXEL_RGB24;
        *out_channels = info->have_transparency ? 4u : 3u;
        return 1;
    case 4u:
    case 6u:
        *out_format = QW_PNG_PIXEL_RGBA32;
        *out_channels = 4u;
        return 1;
    default:
        return 0;
    }
}

static int png_pass_geometry(const PngInfo *info, unsigned pass,
                             uint32_t *out_start_x, uint32_t *out_start_y,
                             uint32_t *out_step_x, uint32_t *out_step_y,
                             size_t *out_width, size_t *out_height)
{
    static const uint32_t start_x[7] = {0u, 4u, 0u, 2u, 0u, 1u, 0u};
    static const uint32_t start_y[7] = {0u, 0u, 4u, 0u, 2u, 0u, 1u};
    static const uint32_t step_x[7] = {8u, 8u, 4u, 4u, 2u, 2u, 1u};
    static const uint32_t step_y[7] = {8u, 8u, 8u, 4u, 4u, 2u, 2u};

    *out_step_x = 1u;
    *out_step_y = 1u;
    *out_start_x = 0u;
    *out_start_y = 0u;
    if (!info->interlace) {
        if (pass != 0u) {
            return 0;
        }
        *out_width = info->width;
        *out_height = info->height;
        return 1;
    }
    if (pass >= 7u) {
        return 0;
    }
    *out_start_x = start_x[pass];
    *out_start_y = start_y[pass];
    *out_step_x = step_x[pass];
    *out_step_y = step_y[pass];
    *out_width = info->width > start_x[pass]
                     ? ((size_t)info->width - start_x[pass] + step_x[pass] - 1u) /
                           step_x[pass]
                     : 0u;
    *out_height = info->height > start_y[pass]
                      ? ((size_t)info->height - start_y[pass] + step_y[pass] - 1u) /
                            step_y[pass]
                      : 0u;
    return 1;
}

static QwStatus png_layout(const PngInfo *info, const PngLimits *limits,
                           size_t *out_raw_size, size_t *out_output_size,
                           size_t *out_channels, QwPngPixelFormat *out_format)
{
    size_t source_channels = png_channels(info->color_type);
    size_t pixel_count;
    size_t output_size;
    size_t raw_size = 0u;
    size_t channels;
    QwPngPixelFormat format;
    unsigned pass_count = info->interlace ? 7u : 1u;
    unsigned pass;

    if (info->width > limits->max_width || info->height > limits->max_height) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    pixel_count = (size_t)info->width * (size_t)info->height;
    if (pixel_count > limits->max_pixels) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (!png_output_format(info, &format, &channels)) {
        return QW_STATUS_ERR_FORMAT;
    }
    if (pixel_count > SIZE_MAX / channels) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    output_size = pixel_count * channels;
    if (output_size > limits->max_decoded_bytes) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    for (pass = 0u; pass < pass_count; ++pass) {
        uint32_t start_x, start_y, step_x, step_y;
        size_t pass_width, pass_height, row_bits, row_bytes, pass_size;
        if (!png_pass_geometry(info, pass, &start_x, &start_y, &step_x,
                               &step_y, &pass_width, &pass_height) ||
            source_channels == 0u) {
            return QW_STATUS_ERR_FORMAT;
        }
        (void)start_x;
        (void)start_y;
        (void)step_x;
        (void)step_y;
        if (pass_width == 0u || pass_height == 0u) {
            continue;
        }
        if (pass_width > SIZE_MAX / (source_channels * info->bit_depth)) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        row_bits = pass_width * source_channels * info->bit_depth;
        row_bytes = row_bits / 8u + (row_bits % 8u != 0u ? 1u : 0u);
        if (row_bytes == SIZE_MAX ||
            row_bytes + 1u > SIZE_MAX / pass_height) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        pass_size = (row_bytes + 1u) * pass_height;
        if (raw_size > SIZE_MAX - pass_size) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        raw_size += pass_size;
    }
    if (raw_size > limits->max_inflated_bytes || raw_size == 0u) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    *out_raw_size = raw_size;
    *out_output_size = output_size;
    *out_channels = channels;
    *out_format = format;
    return QW_STATUS_OK;
}

static int png_copy_idat(const uint8_t *data, size_t size, uint8_t *out,
                         size_t out_size)
{
    size_t position = PNG_SIGNATURE_SIZE;
    size_t copied = 0u;

    while (position < size) {
        uint32_t length = png_read_u32(data + position);
        const uint8_t *type = data + position + 4u;
        if (memcmp(type, "IDAT", 4u) == 0) {
            if (copied > out_size || (size_t)length > out_size - copied) {
                return 0;
            }
            if (length > 0u) {
                memcpy(out + copied, data + position + 8u, (size_t)length);
            }
            copied += (size_t)length;
        } else if (memcmp(type, "IEND", 4u) == 0) {
            break;
        }
        position += PNG_CHUNK_OVERHEAD + (size_t)length;
    }
    return copied == out_size;
}

static unsigned png_paeth(unsigned left, unsigned up, unsigned up_left)
{
    int prediction = (int)left + (int)up - (int)up_left;
    int left_distance = abs(prediction - (int)left);
    int up_distance = abs(prediction - (int)up);
    int up_left_distance = abs(prediction - (int)up_left);
    if (left_distance <= up_distance && left_distance <= up_left_distance) {
        return left;
    }
    if (up_distance <= up_left_distance) {
        return up;
    }
    return up_left;
}

static int png_unfilter_row(uint8_t *row, const uint8_t *previous,
                            size_t row_bytes, size_t bytes_per_pixel,
                            uint8_t filter)
{
    size_t index;

    if (row == NULL || bytes_per_pixel == 0u || filter > 4u) {
        return 0;
    }
    if (filter == 0u) {
        return 1;
    }
    for (index = 0u; index < row_bytes; ++index) {
        unsigned left = index >= bytes_per_pixel ? row[index - bytes_per_pixel]
                                                 : 0u;
        unsigned up = previous != NULL ? previous[index] : 0u;
        unsigned up_left = previous != NULL && index >= bytes_per_pixel
                               ? previous[index - bytes_per_pixel]
                               : 0u;
        unsigned predictor;
        if (filter == 1u) {
            predictor = left;
        } else if (filter == 2u) {
            predictor = up;
        } else if (filter == 3u) {
            predictor = (left + up) / 2u;
        } else {
            predictor = png_paeth(left, up, up_left);
        }
        row[index] = (uint8_t)(row[index] + predictor);
    }
    return 1;
}

static uint32_t png_sample_at(const uint8_t *row, size_t column,
                              uint8_t bit_depth, size_t channels,
                              size_t channel)
{
    size_t index = column * channels + channel;

    if (bit_depth == 8u) {
        return row[index];
    }
    if (bit_depth == 16u) {
        return ((uint32_t)row[index * 2u] << 8) | row[index * 2u + 1u];
    }
    {
        size_t bit = index * (size_t)bit_depth;
        unsigned shift = 8u - (unsigned)bit_depth - (unsigned)(bit % 8u);
        return ((unsigned)row[bit / 8u] >> shift) &
               ((1u << (unsigned)bit_depth) - 1u);
    }
}

static uint8_t png_to_byte(uint32_t sample, uint8_t bit_depth)
{
    uint32_t maximum;
    if (bit_depth == 8u) {
        return (uint8_t)sample;
    }
    maximum = bit_depth == 16u ? 65535u : ((1u << (unsigned)bit_depth) - 1u);
    /* Round to nearest; matches the reduction rule Image used before PNG
     * decoding moved to this package. */
    return (uint8_t)((sample * 255u + maximum / 2u) / maximum);
}

static int png_decode_pixel(const PngInfo *info, const uint32_t samples[4],
                            size_t out_channels, uint8_t *target)
{
    uint8_t red = 0u;
    uint8_t green = 0u;
    uint8_t blue = 0u;
    uint8_t alpha = 255u;

    switch (info->color_type) {
    case 0u: {
        uint8_t value = png_to_byte(samples[0], info->bit_depth);
        if (info->have_transparency &&
            samples[0] == (uint32_t)info->transparent_gray) {
            alpha = 0u;
        }
        if (out_channels == 1u) {
            target[0] = value;
            return 1;
        }
        red = green = blue = value;
        break;
    }
    case 2u:
        red = png_to_byte(samples[0], info->bit_depth);
        green = png_to_byte(samples[1], info->bit_depth);
        blue = png_to_byte(samples[2], info->bit_depth);
        if (info->have_transparency &&
            samples[0] == (uint32_t)info->transparent_rgb[0] &&
            samples[1] == (uint32_t)info->transparent_rgb[1] &&
            samples[2] == (uint32_t)info->transparent_rgb[2]) {
            alpha = 0u;
        }
        break;
    case 3u: {
        uint32_t entry = samples[0];
        if (entry >= info->palette_entries) {
            return 0;
        }
        red = info->palette[entry * 3u];
        green = info->palette[entry * 3u + 1u];
        blue = info->palette[entry * 3u + 2u];
        if (info->have_transparency) {
            alpha = info->palette_alpha[entry];
        }
        break;
    }
    case 4u: {
        uint8_t value = png_to_byte(samples[0], info->bit_depth);
        alpha = png_to_byte(samples[1], info->bit_depth);
        red = green = blue = value;
        break;
    }
    case 6u:
        red = png_to_byte(samples[0], info->bit_depth);
        green = png_to_byte(samples[1], info->bit_depth);
        blue = png_to_byte(samples[2], info->bit_depth);
        alpha = png_to_byte(samples[3], info->bit_depth);
        break;
    default:
        return 0;
    }

    if (out_channels == 1u) {
        return 0;
    }
    target[0] = red;
    target[1] = green;
    target[2] = blue;
    if (out_channels == 4u) {
        target[3] = alpha;
    }
    return 1;
}

static int png_decode_pass(const PngInfo *info, unsigned pass, uint8_t *raw,
                           size_t raw_size, size_t *raw_position,
                           size_t source_channels, size_t out_channels,
                           uint8_t *pixels)
{
    uint32_t start_x, start_y, step_x, step_y;
    size_t pass_width, pass_height, row_bits, bytes_per_pixel, row_bytes;
    size_t row_span;
    size_t row;

    if (!png_pass_geometry(info, pass, &start_x, &start_y, &step_x, &step_y,
                           &pass_width, &pass_height)) {
        return 0;
    }
    if (pass_width == 0u || pass_height == 0u) {
        return 1;
    }
    row_bits = pass_width * source_channels * info->bit_depth;
    row_bytes = row_bits / 8u + (row_bits % 8u != 0u ? 1u : 0u);
    bytes_per_pixel = (source_channels * info->bit_depth + 7u) / 8u;
    row_span = row_bytes + 1u;
    if (*raw_position > raw_size ||
        pass_height > (raw_size - *raw_position) / row_span) {
        return 0;
    }
    for (row = 0u; row < pass_height; ++row) {
        uint8_t *row_start = raw + *raw_position;
        uint8_t filter = row_start[0];
        uint8_t *current = row_start + 1u;
        uint8_t *previous = row > 0u ? raw + *raw_position - row_span + 1u
                                     : NULL;
        size_t column;
        if (!png_unfilter_row(current, previous, row_bytes, bytes_per_pixel,
                              filter)) {
            return 0;
        }
        for (column = 0u; column < pass_width; ++column) {
            uint32_t samples[4] = {0u, 0u, 0u, 0u};
            size_t channel;
            size_t target_x = (size_t)start_x + column * (size_t)step_x;
            size_t target_y = (size_t)start_y + row * (size_t)step_y;
            size_t pixel_index;
            for (channel = 0u; channel < source_channels; ++channel) {
                samples[channel] = png_sample_at(
                    current, column, info->bit_depth, source_channels, channel);
            }
            pixel_index = target_y * (size_t)info->width + target_x;
            if (!png_decode_pixel(info, samples, out_channels,
                                  pixels + pixel_index * out_channels)) {
                return 0;
            }
        }
        *raw_position += row_span;
    }
    return 1;
}

static QwStatus png_decode_impl(const uint8_t *data, size_t size,
                                QwPngImage *out_image,
                                const QwPngDecodeLimits *limits)
{
    PngInfo info;
    PngLimits effective;
    QwStatus status;
    size_t raw_size = 0u;
    size_t output_size = 0u;
    size_t out_channels = 0u;
    QwPngPixelFormat format = QW_PNG_PIXEL_GRAY8;
    size_t source_channels;
    size_t raw_position = 0u;
    unsigned passes;
    unsigned pass;
    uint8_t *idat = NULL;
    uint8_t *raw = NULL;
    uint8_t *pixels = NULL;

    if (out_image == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    memset(out_image, 0, sizeof(*out_image));
    if (data == NULL || size == 0u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    status = png_resolve_limits(limits, &effective);
    if (status != QW_STATUS_OK) {
        return status;
    }
    status = png_parse_chunks(data, size, &info);
    if (status != QW_STATUS_OK) {
        return status;
    }
    status = png_layout(&info, &effective, &raw_size, &output_size,
                        &out_channels, &format);
    if (status != QW_STATUS_OK) {
        return status;
    }
    source_channels = png_channels(info.color_type);
    idat = (uint8_t *)malloc(info.idat_size);
    raw = (uint8_t *)malloc(raw_size);
    pixels = (uint8_t *)malloc(output_size);
    if (idat == NULL || raw == NULL || pixels == NULL) {
        status = QW_STATUS_ERR_OUT_OF_MEMORY;
        goto cleanup;
    }
    if (!png_copy_idat(data, size, idat, info.idat_size)) {
        status = QW_STATUS_ERR_FORMAT;
        goto cleanup;
    }
    if (qwdeflate_inflate_zlib(idat, info.idat_size, raw, raw_size) !=
        QW_STATUS_OK) {
        status = QW_STATUS_ERR_FORMAT;
        goto cleanup;
    }
    passes = info.interlace ? 7u : 1u;
    for (pass = 0u; pass < passes; ++pass) {
        if (!png_decode_pass(&info, pass, raw, raw_size, &raw_position,
                             source_channels, out_channels, pixels)) {
            status = QW_STATUS_ERR_FORMAT;
            goto cleanup;
        }
    }
    if (raw_position != raw_size) {
        status = QW_STATUS_ERR_FORMAT;
        goto cleanup;
    }
    out_image->pixels = pixels;
    out_image->size = output_size;
    out_image->stride = (size_t)info.width * out_channels;
    out_image->width = info.width;
    out_image->height = info.height;
    out_image->format = format;
    pixels = NULL;
    status = QW_STATUS_OK;

cleanup:
    free(idat);
    free(raw);
    free(pixels);
    return status;
}

static int png_output_format16(const PngInfo *info,
                               QwPngPixel16Format *out_format,
                               size_t *out_channels)
{
    switch (info->color_type) {
    case 0u:
        *out_format = info->have_transparency ? QW_PNG_PIXEL_RGBA64
                                              : QW_PNG_PIXEL_GRAY16;
        *out_channels = info->have_transparency ? 4u : 1u;
        return 1;
    case 2u:
        *out_format = info->have_transparency ? QW_PNG_PIXEL_RGBA64
                                              : QW_PNG_PIXEL_RGB48;
        *out_channels = info->have_transparency ? 4u : 3u;
        return 1;
    case 4u:
        *out_format = QW_PNG_PIXEL_GRAY_ALPHA32;
        *out_channels = 2u;
        return 1;
    case 6u:
        *out_format = QW_PNG_PIXEL_RGBA64;
        *out_channels = 4u;
        return 1;
    default:
        return 0;
    }
}

static QwStatus png_layout16(const PngInfo *info, const PngLimits *limits,
                             size_t *out_raw_size, size_t *out_count,
                             size_t *out_channels,
                             QwPngPixel16Format *out_format)
{
    size_t source_channels = png_channels(info->color_type);
    size_t pixel_count;
    size_t output_count;
    size_t output_bytes;
    size_t raw_size = 0u;
    size_t channels;
    QwPngPixel16Format format;
    unsigned pass_count = info->interlace ? 7u : 1u;
    unsigned pass;

    if (info->bit_depth != 16u) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    if (info->width > limits->max_width || info->height > limits->max_height) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    pixel_count = (size_t)info->width * (size_t)info->height;
    if (pixel_count > limits->max_pixels) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (!png_output_format16(info, &format, &channels)) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    if (pixel_count > SIZE_MAX / channels) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    output_count = pixel_count * channels;
    if (output_count > SIZE_MAX / sizeof(uint16_t)) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    output_bytes = output_count * sizeof(uint16_t);
    if (output_bytes > limits->max_decoded_bytes) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    for (pass = 0u; pass < pass_count; ++pass) {
        uint32_t start_x, start_y, step_x, step_y;
        size_t pass_width, pass_height, row_bits, row_bytes, pass_size;
        if (!png_pass_geometry(info, pass, &start_x, &start_y, &step_x,
                               &step_y, &pass_width, &pass_height) ||
            source_channels == 0u) {
            return QW_STATUS_ERR_FORMAT;
        }
        (void)start_x;
        (void)start_y;
        (void)step_x;
        (void)step_y;
        if (pass_width == 0u || pass_height == 0u) {
            continue;
        }
        if (pass_width > SIZE_MAX / (source_channels * info->bit_depth)) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        row_bits = pass_width * source_channels * info->bit_depth;
        row_bytes = row_bits / 8u + (row_bits % 8u != 0u ? 1u : 0u);
        if (row_bytes == SIZE_MAX ||
            row_bytes + 1u > SIZE_MAX / pass_height) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        pass_size = (row_bytes + 1u) * pass_height;
        if (raw_size > SIZE_MAX - pass_size) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        raw_size += pass_size;
    }
    if (raw_size > limits->max_inflated_bytes || raw_size == 0u) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    *out_raw_size = raw_size;
    *out_count = output_count;
    *out_channels = channels;
    *out_format = format;
    return QW_STATUS_OK;
}

static int png_decode16_pixel(const PngInfo *info, const uint32_t samples[4],
                              size_t out_channels, uint16_t *target)
{
    uint16_t red = 0u;
    uint16_t green = 0u;
    uint16_t blue = 0u;
    uint16_t alpha = 65535u;

    switch (info->color_type) {
    case 0u: {
        uint16_t value = (uint16_t)samples[0];
        if (info->have_transparency &&
            samples[0] == (uint32_t)info->transparent_gray) {
            alpha = 0u;
        }
        if (out_channels == 1u) {
            target[0] = value;
            return 1;
        }
        red = green = blue = value;
        break;
    }
    case 2u:
        red = (uint16_t)samples[0];
        green = (uint16_t)samples[1];
        blue = (uint16_t)samples[2];
        if (info->have_transparency &&
            samples[0] == (uint32_t)info->transparent_rgb[0] &&
            samples[1] == (uint32_t)info->transparent_rgb[1] &&
            samples[2] == (uint32_t)info->transparent_rgb[2]) {
            alpha = 0u;
        }
        break;
    case 4u:
        red = green = blue = (uint16_t)samples[0];
        alpha = (uint16_t)samples[1];
        break;
    case 6u:
        red = (uint16_t)samples[0];
        green = (uint16_t)samples[1];
        blue = (uint16_t)samples[2];
        alpha = (uint16_t)samples[3];
        break;
    default:
        return 0;
    }
    if (out_channels == 2u) {
        target[0] = red;
        target[1] = alpha;
        return 1;
    }
    if (out_channels == 3u) {
        target[0] = red;
        target[1] = green;
        target[2] = blue;
        return 1;
    }
    target[0] = red;
    target[1] = green;
    target[2] = blue;
    target[3] = alpha;
    return 1;
}

static int png_decode16_pass(const PngInfo *info, unsigned pass, uint8_t *raw,
                             size_t raw_size, size_t *raw_position,
                             size_t source_channels, size_t out_channels,
                             uint16_t *samples)
{
    uint32_t start_x, start_y, step_x, step_y;
    size_t pass_width, pass_height, row_bits, bytes_per_pixel, row_bytes;
    size_t row_span;
    size_t row;

    if (!png_pass_geometry(info, pass, &start_x, &start_y, &step_x, &step_y,
                           &pass_width, &pass_height)) {
        return 0;
    }
    if (pass_width == 0u || pass_height == 0u) {
        return 1;
    }
    row_bits = pass_width * source_channels * info->bit_depth;
    row_bytes = row_bits / 8u + (row_bits % 8u != 0u ? 1u : 0u);
    bytes_per_pixel = (source_channels * info->bit_depth + 7u) / 8u;
    row_span = row_bytes + 1u;
    if (*raw_position > raw_size ||
        pass_height > (raw_size - *raw_position) / row_span) {
        return 0;
    }
    for (row = 0u; row < pass_height; ++row) {
        uint8_t *row_start = raw + *raw_position;
        uint8_t filter = row_start[0];
        uint8_t *current = row_start + 1u;
        uint8_t *previous = row > 0u ? raw + *raw_position - row_span + 1u
                                     : NULL;
        size_t column;
        if (!png_unfilter_row(current, previous, row_bytes, bytes_per_pixel,
                              filter)) {
            return 0;
        }
        for (column = 0u; column < pass_width; ++column) {
            uint32_t pixel_samples[4] = {0u, 0u, 0u, 0u};
            size_t channel;
            size_t target_x = (size_t)start_x + column * (size_t)step_x;
            size_t target_y = (size_t)start_y + row * (size_t)step_y;
            size_t pixel_index = target_y * (size_t)info->width + target_x;
            for (channel = 0u; channel < source_channels; ++channel) {
                pixel_samples[channel] = png_sample_at(
                    current, column, info->bit_depth, source_channels,
                    channel);
            }
            if (!png_decode16_pixel(info, pixel_samples, out_channels,
                                    samples + pixel_index * out_channels)) {
                return 0;
            }
        }
        *raw_position += row_span;
    }
    return 1;
}

static QwStatus png_decode16_impl(const uint8_t *data, size_t size,
                                  QwPngImage16 *out_image,
                                  const QwPngDecodeLimits *limits)
{
    PngInfo info;
    PngLimits effective;
    QwStatus status;
    size_t raw_size = 0u;
    size_t output_count = 0u;
    size_t out_channels = 0u;
    QwPngPixel16Format format = QW_PNG_PIXEL_GRAY16;
    size_t source_channels;
    size_t raw_position = 0u;
    unsigned passes;
    unsigned pass;
    uint8_t *idat = NULL;
    uint8_t *raw = NULL;
    uint16_t *samples = NULL;

    if (out_image == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    memset(out_image, 0, sizeof(*out_image));
    if (data == NULL || size == 0u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    status = png_resolve_limits(limits, &effective);
    if (status != QW_STATUS_OK) {
        return status;
    }
    status = png_parse_chunks(data, size, &info);
    if (status != QW_STATUS_OK) {
        return status;
    }
    status = png_layout16(&info, &effective, &raw_size, &output_count,
                          &out_channels, &format);
    if (status != QW_STATUS_OK) {
        return status;
    }
    source_channels = png_channels(info.color_type);
    idat = (uint8_t *)malloc(info.idat_size);
    raw = (uint8_t *)malloc(raw_size);
    samples = (uint16_t *)malloc(output_count * sizeof(uint16_t));
    if (idat == NULL || raw == NULL || samples == NULL) {
        status = QW_STATUS_ERR_OUT_OF_MEMORY;
        goto cleanup;
    }
    if (!png_copy_idat(data, size, idat, info.idat_size)) {
        status = QW_STATUS_ERR_FORMAT;
        goto cleanup;
    }
    if (qwdeflate_inflate_zlib(idat, info.idat_size, raw, raw_size) !=
        QW_STATUS_OK) {
        status = QW_STATUS_ERR_FORMAT;
        goto cleanup;
    }
    passes = info.interlace ? 7u : 1u;
    for (pass = 0u; pass < passes; ++pass) {
        if (!png_decode16_pass(&info, pass, raw, raw_size, &raw_position,
                               source_channels, out_channels, samples)) {
            status = QW_STATUS_ERR_FORMAT;
            goto cleanup;
        }
    }
    if (raw_position != raw_size) {
        status = QW_STATUS_ERR_FORMAT;
        goto cleanup;
    }
    out_image->samples = samples;
    out_image->count = output_count;
    out_image->stride = (size_t)info.width * out_channels;
    out_image->width = info.width;
    out_image->height = info.height;
    out_image->format = format;
    samples = NULL;
    status = QW_STATUS_OK;

cleanup:
    free(idat);
    free(raw);
    free(samples);
    return status;
}

QwStatus qwpng_decode(const uint8_t *data, size_t size, QwPngImage *out_image)
{
    return png_decode_impl(data, size, out_image, NULL);
}

QwStatus qwpng_decode_ex(const uint8_t *data, size_t size,
                         QwPngImage *out_image,
                         const QwPngDecodeLimits *limits)
{
    return png_decode_impl(data, size, out_image, limits);
}

QwStatus qwpng_decode16(const uint8_t *data, size_t size,
                        QwPngImage16 *out_image)
{
    return png_decode16_impl(data, size, out_image, NULL);
}

QwStatus qwpng_decode16_ex(const uint8_t *data, size_t size,
                           QwPngImage16 *out_image,
                           const QwPngDecodeLimits *limits)
{
    return png_decode16_impl(data, size, out_image, limits);
}

QwStatus qwpng_decode_rgb8(const uint8_t *data, size_t size,
                           uint8_t **out_pixels, uint32_t *out_width,
                           uint32_t *out_height)
{
    QwPngImage image;
    QwStatus status;
    size_t count;
    size_t index;
    uint8_t *rgb;

    if (out_pixels == NULL || out_width == NULL || out_height == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_pixels = NULL;
    *out_width = 0u;
    *out_height = 0u;
    status = qwpng_decode(data, size, &image);
    if (status != QW_STATUS_OK) {
        return status;
    }
    if (image.format == QW_PNG_PIXEL_RGBA32) {
        qwpng_image_release(&image);
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    if (image.format == QW_PNG_PIXEL_RGB24) {
        *out_pixels = image.pixels;
        *out_width = image.width;
        *out_height = image.height;
        image.pixels = NULL;
        qwpng_image_release(&image);
        return QW_STATUS_OK;
    }
    /* GRAY8: replicate the sample to R == G == B. */
    count = (size_t)image.width * (size_t)image.height;
    if (count > SIZE_MAX / 3u) {
        qwpng_image_release(&image);
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    rgb = (uint8_t *)malloc(count * 3u);
    if (rgb == NULL) {
        qwpng_image_release(&image);
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    for (index = 0u; index < count; ++index) {
        rgb[index * 3u] = image.pixels[index];
        rgb[index * 3u + 1u] = image.pixels[index];
        rgb[index * 3u + 2u] = image.pixels[index];
    }
    *out_pixels = rgb;
    *out_width = image.width;
    *out_height = image.height;
    qwpng_image_release(&image);
    return QW_STATUS_OK;
}

void qwpng_free(void *pixels)
{
    free(pixels);
}

void qwpng_decode_limits_init(QwPngDecodeLimits *limits)
{
    if (limits == NULL) {
        return;
    }
    memset(limits, 0, sizeof(*limits));
    limits->struct_size = sizeof(*limits);
}

void qwpng_image_release(QwPngImage *image)
{
    if (image == NULL) {
        return;
    }
    free(image->pixels);
    memset(image, 0, sizeof(*image));
}

void qwpng_image16_release(QwPngImage16 *image)
{
    if (image == NULL) {
        return;
    }
    free(image->samples);
    memset(image, 0, sizeof(*image));
}
