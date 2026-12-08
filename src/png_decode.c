#include "quirewise/png/png.h"

#include "quirewise/deflate/deflate.h"

#include <stdlib.h>
#include <string.h>

void qwpng_free(void *pixels) { free(pixels); }

#define PNG_MAX_DIMENSION 16384u

static const int png_adam7_xstart[7] = {0, 4, 0, 2, 0, 1, 0};
static const int png_adam7_ystart[7] = {0, 0, 4, 0, 2, 0, 1};
static const int png_adam7_xstep[7] = {8, 8, 4, 4, 2, 2, 1};
static const int png_adam7_ystep[7] = {8, 8, 8, 4, 4, 2, 2};

static uint32_t png_read_u32(const uint8_t *bytes) {
    return ((uint32_t)bytes[0] << 24) | ((uint32_t)bytes[1] << 16) |
           ((uint32_t)bytes[2] << 8) | (uint32_t)bytes[3];
}

static int png_channels(int color_type) {
    switch (color_type) {
    case 0: return 1;
    case 2: return 3;
    case 3: return 1;
    case 4: return 2;
    case 6: return 4;
    default: return 0;
    }
}

static int png_bit_depth_valid(int color_type, int bit_depth) {
    switch (color_type) {
    case 0: return bit_depth == 1 || bit_depth == 2 || bit_depth == 4 ||
                   bit_depth == 8 || bit_depth == 16;
    case 2: return bit_depth == 8 || bit_depth == 16;
    case 3: return bit_depth == 1 || bit_depth == 2 || bit_depth == 4 ||
                   bit_depth == 8;
    case 4: return bit_depth == 8 || bit_depth == 16;
    case 6: return bit_depth == 8 || bit_depth == 16;
    default: return 0;
    }
}

static unsigned png_paeth(int a, int b, int c) {
    int p = a + b - c;
    int pa = abs(p - a);
    int pb = abs(p - b);
    int pc = abs(p - c);
    if (pa <= pb && pa <= pc) {
        return (unsigned)a;
    }
    if (pb <= pc) {
        return (unsigned)b;
    }
    return (unsigned)c;
}

static int png_unfilter(uint8_t *data, size_t stride, size_t height,
                        size_t bpp) {
    size_t row;
    for (row = 0u; row < height; ++row) {
        uint8_t filter = data[row * (stride + 1u)];
        uint8_t *current = data + row * (stride + 1u) + 1u;
        uint8_t *previous = row > 0u
                                ? data + (row - 1u) * (stride + 1u) + 1u
                                : NULL;
        size_t index;
        for (index = 0u; index < stride; ++index) {
            unsigned left = index >= bpp ? current[index - bpp] : 0u;
            unsigned up = previous != NULL ? previous[index] : 0u;
            unsigned up_left =
                previous != NULL && index >= bpp ? previous[index - bpp]
                                                 : 0u;
            switch (filter) {
            case 0:
                break;
            case 1:
                current[index] = (uint8_t)(current[index] + left);
                break;
            case 2:
                current[index] = (uint8_t)(current[index] + up);
                break;
            case 3:
                current[index] =
                    (uint8_t)(current[index] + ((left + up) / 2u));
                break;
            case 4:
                current[index] =
                    (uint8_t)(current[index] + png_paeth((int)left, (int)up,
                                                         (int)up_left));
                break;
            default:
                return 0;
            }
        }
    }
    return 1;
}

/* Reads one sample (0..max) at (column, row) from an 8/16-bit or sub-byte
 * row buffer. */
static unsigned png_sample_at(const uint8_t *row, size_t column,
                              int bit_depth, int channels, int channel) {
    if (bit_depth == 8) {
        return row[column * channels + channel];
    }
    if (bit_depth == 16) {
        return (unsigned)row[(column * channels + channel) * 2u] << 8 |
               row[(column * channels + channel) * 2u + 1u];
    }
    {
        size_t bit = (column * channels + channel) * (size_t)bit_depth;
        return (unsigned)((row[bit / 8u] >>
                           (8u - (unsigned)bit_depth -
                            (unsigned)(bit % 8u))) &
                          ((1u << (unsigned)bit_depth) - 1u));
    }
}

static void png_store_pixel(uint8_t *pixels, size_t index, unsigned red,
                            unsigned green, unsigned blue) {
    pixels[index * 3u] = (uint8_t)red;
    pixels[index * 3u + 1u] = (uint8_t)green;
    pixels[index * 3u + 2u] = (uint8_t)blue;
}

QwStatus qwpng_decode_rgb8(const uint8_t *data, size_t size,
                           uint8_t **out_pixels, uint32_t *out_width,
                           uint32_t *out_height) {
    static const uint8_t signature[8] = {0x89u, 'P', 'N', 'G', 0x0Du, 0x0Au,
                                         0x1Au, 0x0Au};
    uint32_t width;
    uint32_t height;
    int bit_depth;
    int color_type;
    int interlace;
    int channels;
    uint8_t palette[256][3];
    int palette_entries = 0;
    uint8_t *idat = NULL;
    size_t idat_size = 0u;
    size_t position = 8u;
    uint8_t *raw = NULL;
    uint8_t *pixels = NULL;
    size_t index;

    if (data == NULL || out_pixels == NULL || out_width == NULL ||
        out_height == NULL || size < 8u ||
        memcmp(data, signature, sizeof(signature)) != 0) {
        return QW_STATUS_ERR_FORMAT;
    }
    memset(palette, 0, sizeof(palette));
    width = height = 0u;
    bit_depth = 0;
    color_type = -1;
    interlace = 0;
    while (position + 8u <= size) {
        uint32_t length = png_read_u32(data + position);
        const uint8_t *type = data + position + 4u;
        const uint8_t *chunk = data + position + 8u;
        if (position + 12u + length > size) {
            free(idat);
            return QW_STATUS_ERR_FORMAT;
        }
        if (memcmp(type, "IHDR", 4u) == 0 && length >= 13u) {
            width = png_read_u32(chunk);
            height = png_read_u32(chunk + 4u);
            bit_depth = chunk[8];
            color_type = chunk[9];
            interlace = chunk[12];
        } else if (memcmp(type, "PLTE", 4u) == 0) {
            size_t entries = length / 3u;
            if (entries > 256u) {
                entries = 256u;
            }
            palette_entries = (int)entries;
            for (index = 0u; index < entries; ++index) {
                palette[index][0] = chunk[index * 3u];
                palette[index][1] = chunk[index * 3u + 1u];
                palette[index][2] = chunk[index * 3u + 2u];
            }
        } else if (memcmp(type, "IDAT", 4u) == 0) {
            uint8_t *grown = (uint8_t *)realloc(idat, idat_size + length);
            if (grown == NULL) {
                free(idat);
                return QW_STATUS_ERR_FORMAT;
            }
            idat = grown;
            memcpy(idat + idat_size, chunk, length);
            idat_size += length;
        } else if (memcmp(type, "IEND", 4u) == 0) {
            break;
        }
        position += 12u + length;
    }
    if (width == 0u || height == 0u || width > PNG_MAX_DIMENSION ||
        height > PNG_MAX_DIMENSION) {
        free(idat);
        return QW_STATUS_ERR_FORMAT;
    }
    if (interlace != 0 && interlace != 1) {
        free(idat);
        return QW_STATUS_ERR_FORMAT;
    }
    channels = png_channels(color_type);
    if (channels == 0 || !png_bit_depth_valid(color_type, bit_depth)) {
        free(idat);
        return QW_STATUS_ERR_FORMAT;
    }
    if (color_type == 3 && palette_entries == 0) {
        free(idat);
        return QW_STATUS_ERR_FORMAT;
    }
    {
            size_t expected = 0u;
        int pass;
        int passes = interlace == 1 ? 7 : 1;
        for (pass = 0; pass < passes; ++pass) {
            size_t pass_width;
            size_t pass_height;
            size_t row_bytes;
            if (interlace == 1) {
                size_t start_x = (size_t)png_adam7_xstart[pass];
                size_t start_y = (size_t)png_adam7_ystart[pass];
                size_t step_x = (size_t)png_adam7_xstep[pass];
                size_t step_y = (size_t)png_adam7_ystep[pass];
                pass_width = width > start_x ? (width - start_x + step_x - 1u) /
                                                   step_x
                                             : 0u;
                pass_height =
                    height > start_y ? (height - start_y + step_y - 1u) / step_y
                                     : 0u;
            } else {
                pass_width = width;
                pass_height = height;
            }
            if (pass_width == 0u || pass_height == 0u) {
                continue;
            }
            row_bytes = (pass_width * (size_t)channels *
                             (size_t)bit_depth + 7u) /
                        8u;
            expected += (row_bytes + 1u) * pass_height;
        }
        raw = (uint8_t *)malloc(expected ? expected : 1u);
        if (raw == NULL) {
            free(idat);
            return QW_STATUS_ERR_FORMAT;
        }
        if (qwdeflate_inflate_zlib(idat, idat_size, raw, expected) != QW_STATUS_OK) {
            free(raw);
            free(idat);
            return QW_STATUS_ERR_FORMAT;
        }
    }
    free(idat);
    pixels = (uint8_t *)malloc((size_t)width * (size_t)height * 3u);
    if (pixels == NULL) {
        free(raw);
        return QW_STATUS_ERR_FORMAT;
    }
    memset(pixels, 0, (size_t)width * (size_t)height * 3u);
    {
        size_t cursor = 0u;
        int pass;
        int passes = interlace == 1 ? 7 : 1;
        for (pass = 0; pass < passes; ++pass) {
            size_t pass_width;
            size_t pass_height;
            size_t row_bytes;
            size_t bpp;
            int start_x = 0;
            int start_y = 0;
            int step_x = 1;
            int step_y = 1;
            if (interlace == 1) {
                start_x = png_adam7_xstart[pass];
                start_y = png_adam7_ystart[pass];
                step_x = png_adam7_xstep[pass];
                step_y = png_adam7_ystep[pass];
                pass_width = width > (size_t)start_x
                                 ? (width - (size_t)start_x +
                                    (size_t)step_x - 1u) /
                                       (size_t)step_x
                                 : 0u;
                pass_height = height > (size_t)start_y
                                  ? (height - (size_t)start_y +
                                     (size_t)step_y - 1u) /
                                        (size_t)step_y
                                  : 0u;
            } else {
                pass_width = width;
                pass_height = height;
            }
            if (pass_width == 0u || pass_height == 0u) {
                continue;
            }
            row_bytes = (pass_width * (size_t)channels * (size_t)bit_depth +
                         7u) /
                        8u;
            bpp = ((size_t)channels * (size_t)bit_depth + 7u) / 8u;
            if (!png_unfilter(raw + cursor, row_bytes, pass_height, bpp)) {
                free(raw);
                free(pixels);
                return QW_STATUS_ERR_FORMAT;
            }
            {
                size_t row;
                for (row = 0u; row < pass_height; ++row) {
                    const uint8_t *line =
                        raw + cursor + row * (row_bytes + 1u) + 1u;
                    size_t column;
                    for (column = 0u; column < pass_width; ++column) {
                        unsigned red;
                        unsigned green;
                        unsigned blue;
                        size_t target_x = (size_t)start_x + column *
                                                               (size_t)step_x;
                        size_t target_y = (size_t)start_y + row *
                                                               (size_t)step_y;
                        size_t target_index = target_y * width + target_x;
                        if (color_type == 3) {
                            unsigned entry = png_sample_at(line, column,
                                                           bit_depth, channels,
                                                           0);
                            if ((int)entry >= palette_entries) {
                                entry = 0u;
                            }
                            red = palette[entry][0];
                            green = palette[entry][1];
                            blue = palette[entry][2];
                        } else if (color_type == 0 || color_type == 4) {
                            unsigned sample = png_sample_at(line, column,
                                                           bit_depth, channels,
                                                           0);
                            if (bit_depth == 1 || bit_depth == 2 ||
                                bit_depth == 4) {
                                sample *= 255u / ((1u << bit_depth) - 1u);
                            } else if (bit_depth == 16) {
                                sample >>= 8;
                            }
                            red = green = blue = sample;
                        } else {
                            red = png_sample_at(line, column, bit_depth,
                                                channels, 0);
                            green = png_sample_at(line, column, bit_depth,
                                                  channels, 1);
                            blue = png_sample_at(line, column, bit_depth,
                                                 channels, 2);
                            if (bit_depth == 16) {
                                red >>= 8;
                                green >>= 8;
                                blue >>= 8;
                            }
                        }
                        png_store_pixel(pixels, target_index, red, green,
                                        blue);
                    }
                }
            }
            cursor += (row_bytes + 1u) * pass_height;
        }
    }
    free(raw);
    *out_pixels = pixels;
    *out_width = width;
    *out_height = height;
    return QW_STATUS_OK;
}
