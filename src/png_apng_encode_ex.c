/* Extended APNG writer: all legal colour types / bit depths, palette, Adam7,
 * fixed/adaptive filters, split IDAT and fdAT chunks, optional metadata.
 * Additive to the existing 8/16-bit APNG writers (unchanged).  See
 * quirewise/png/png.h for the contract. */

#include "quirewise/png/png.h"

#include "quirewise/deflate/deflate.h"
#include "png_encode_internal.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define EX_SIGNATURE_SIZE 8u
#define EX_CHUNK_OVERHEAD 12u
#define EX_FCTL_SIZE 26u
#define EX_IDAT_MAX UINT32_C(0x7FFFFFFF)

static const uint8_t png_ex_signature[EX_SIGNATURE_SIZE] = {
    0x89u, 'P', 'N', 'G', 0x0Du, 0x0Au, 0x1Au, 0x0Au
};

static void ex_write_u32(uint8_t *out, uint32_t value)
{
    out[0] = (uint8_t)(value >> 24);
    out[1] = (uint8_t)(value >> 16);
    out[2] = (uint8_t)(value >> 8);
    out[3] = (uint8_t)value;
}

static void ex_put_chunk(uint8_t *out, size_t *position, const char type[4],
                         const uint8_t *payload, size_t payload_size)
{
    uint8_t *chunk = out + *position;
    ex_write_u32(chunk, (uint32_t)payload_size);
    memcpy(chunk + 4u, type, 4u);
    if (payload_size > 0u) {
        memcpy(chunk + 8u, payload, payload_size);
    }
    ex_write_u32(chunk + 8u + payload_size,
                 qwdeflate_crc32(chunk + 4u, 4u + payload_size));
    *position += EX_CHUNK_OVERHEAD + payload_size;
}

static void ex_put_fctl(uint8_t *out, size_t *position, uint32_t sequence,
                        const QwPngApngEncodeFrameEx *frame)
{
    uint8_t payload[EX_FCTL_SIZE];
    ex_write_u32(payload, sequence);
    ex_write_u32(payload + 4u, frame->width);
    ex_write_u32(payload + 8u, frame->height);
    ex_write_u32(payload + 12u, frame->x_offset);
    ex_write_u32(payload + 16u, frame->y_offset);
    payload[20] = (uint8_t)(frame->delay_num >> 8);
    payload[21] = (uint8_t)frame->delay_num;
    payload[22] = (uint8_t)(frame->delay_den >> 8);
    payload[23] = (uint8_t)frame->delay_den;
    payload[24] = frame->dispose_op;
    payload[25] = frame->blend_op;
    ex_put_chunk(out, position, "fcTL", payload, sizeof(payload));
}

static void ex_put_idat(uint8_t *out, size_t *position, const uint8_t *data,
                        size_t size, uint32_t limit)
{
    size_t offset = 0u;
    do {
        size_t take = size - offset;
        if (limit != 0u && take > (size_t)limit) {
            take = (size_t)limit;
        }
        ex_put_chunk(out, position, "IDAT", data + offset, take);
        offset += take;
    } while (offset < size);
}

static void ex_put_fdat(uint8_t *out, size_t *position, uint32_t *sequence,
                        const uint8_t *data, size_t size, uint32_t limit)
{
    size_t offset = 0u;
    do {
        size_t take = size - offset;
        uint8_t *chunk;
        if (limit != 0u && take > (size_t)limit) {
            take = (size_t)limit;
        }
        chunk = out + *position;
        ex_write_u32(chunk, (uint32_t)(take + 4u));
        memcpy(chunk + 4u, "fdAT", 4u);
        ex_write_u32(chunk + 8u, *sequence);
        if (take > 0u) {
            memcpy(chunk + 12u, data + offset, take);
        }
        ex_write_u32(chunk + 12u + take,
                     qwdeflate_crc32(chunk + 4u, 8u + take));
        *position += EX_CHUNK_OVERHEAD + 4u + take;
        (*sequence)++;
        offset += take;
    } while (offset < size);
}

static size_t ex_channels(uint8_t color_type)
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

static int ex_depth_valid(uint8_t color_type, uint8_t bit_depth)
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

static uint32_t ex_sample_max(uint8_t bit_depth)
{
    if (bit_depth >= 16u) {
        return 65535u;
    }
    return (1u << (unsigned)bit_depth) - 1u;
}

static size_t ex_trns_size(const QwPngApngEncodeOptionsEx *options)
{
    if (options->color_type == 3u) {
        return options->palette_alpha_count;
    }
    if (!options->has_transparency) {
        return 0u;
    }
    return options->color_type == 0u ? 2u : 6u;
}

static QwStatus ex_add(size_t *total, size_t add)
{
    if (add > SIZE_MAX - *total) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    *total += add;
    return QW_STATUS_OK;
}

/* Number of chunks when splitting total bytes with at most limit bytes per
 * chunk (limit 0 = one chunk). */
static size_t ex_split_count(size_t total, uint32_t limit)
{
    if (limit == 0u) {
        return 1u;
    }
    return (total + (size_t)limit - 1u) / (size_t)limit;
}

static QwStatus ex_frame_zbound(uint32_t width, uint32_t height,
                                uint8_t color_type, uint8_t bit_depth,
                                uint8_t interlace, size_t *out_raw,
                                size_t *out_zbound)
{
    size_t raw = qwpng_priv_raw_stream_size(width, height, color_type,
                                            bit_depth, interlace);
    size_t zbound;

    if (raw == 0u) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    zbound = qwdeflate_zlib_bound(raw);
    if (zbound == SIZE_MAX) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (out_zbound != NULL) {
        *out_zbound = zbound;
    }
    if (out_raw != NULL) {
        *out_raw = raw;
    }
    return QW_STATUS_OK;
}

static QwStatus ex_validate(const QwPngApngEncodeOptionsEx *options,
                            size_t *out_bound)
{
    size_t channels;
    size_t total;
    size_t index;
    size_t trns_size = 0u;
    size_t metadata_extra = 0u;
    uint64_t total_frame_pixels = 0u;
    uint64_t sequence_units;
    QwStatus status;

    if (options == NULL || out_bound == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (options->struct_size != 0u &&
        options->struct_size != sizeof(*options)) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (options->width == 0u || options->height == 0u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    channels = ex_channels(options->color_type);
    if (channels == 0u ||
        !ex_depth_valid(options->color_type, options->bit_depth) ||
        options->interlace > 1u ||
        options->filter > QW_PNG_FILTER_ADAPTIVE ||
        options->default_image_in_animation > 1u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (options->width > QW_PNG_APNG_MAX_DIMENSION ||
        options->height > QW_PNG_APNG_MAX_DIMENSION ||
        (uint64_t)options->width * (uint64_t)options->height >
            QW_PNG_APNG_MAX_PIXELS ||
        (uint64_t)options->width * (uint64_t)options->height * 4u >
            QW_PNG_APNG_MAX_BYTES) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (options->max_idat_payload > EX_IDAT_MAX) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (options->max_fdat_payload > QW_PNG_APNG_MAX_FDAT_PAYLOAD) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (options->frame_count == 0u || options->frames == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (options->frame_count > QW_PNG_APNG_MAX_FRAMES) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (options->color_type == 3u) {
        size_t limit = (size_t)1u << (unsigned)options->bit_depth;
        if (limit > 256u) {
            limit = 256u;
        }
        if (options->palette == NULL || options->palette_entries == 0u ||
            options->palette_entries > limit ||
            options->palette_alpha_count > options->palette_entries ||
            (options->palette_alpha_count > 0u &&
             options->palette_alpha == NULL) ||
            options->has_transparency != 0u) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        trns_size = options->palette_alpha_count;
    } else {
        if (options->palette != NULL || options->palette_entries != 0u ||
            options->palette_alpha != NULL ||
            options->palette_alpha_count != 0u) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        if (options->has_transparency) {
            if (options->color_type == 0u) {
                if ((uint32_t)options->transparent_gray >
                    ex_sample_max(options->bit_depth)) {
                    return QW_STATUS_ERR_INVALID_ARGUMENT;
                }
            } else if (options->color_type == 2u) {
                for (index = 0u; index < 3u; ++index) {
                    if ((uint32_t)options->transparent_rgb[index] >
                        ex_sample_max(options->bit_depth)) {
                        return QW_STATUS_ERR_INVALID_ARGUMENT;
                    }
                }
            } else {
                return QW_STATUS_ERR_INVALID_ARGUMENT;
            }
            trns_size = ex_trns_size(options);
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
        if (qwpng_meta_count(options->metadata, &count) != QW_STATUS_OK) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        for (index = 0u; index < count; ++index) {
            QwPngMetaChunk chunk;
            memset(&chunk, 0, sizeof(chunk));
            if (qwpng_meta_chunk(options->metadata, index, &chunk) !=
                QW_STATUS_OK) {
                return QW_STATUS_ERR_INVALID_ARGUMENT;
            }
            if (!(chunk.type[3] >= 'a' && chunk.type[3] <= 'z') &&
                (options->metadata_flags &
                 QW_PNG_META_EMBED_COPY_UNSAFE_CHUNKS) == 0u) {
                return QW_STATUS_ERR_INVALID_ARGUMENT;
            }
            if (chunk.payload_size > EX_IDAT_MAX ||
                EX_CHUNK_OVERHEAD + chunk.payload_size >
                    SIZE_MAX - metadata_extra) {
                return QW_STATUS_ERR_RESOURCE_LIMIT;
            }
            metadata_extra += EX_CHUNK_OVERHEAD + chunk.payload_size;
        }
    }
    /* Default image input validation. */
    if (!options->default_image_in_animation) {
        size_t count = (size_t)options->width * (size_t)options->height *
                       channels;
        if (options->bit_depth == 16u) {
            if (options->default_samples == NULL ||
                options->default_samples_count != count) {
                return QW_STATUS_ERR_INVALID_ARGUMENT;
            }
        } else if (options->default_pixels == NULL ||
                   options->default_pixels_size != count) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
    }
    sequence_units = (uint64_t)options->frame_count;
    for (index = 0u; index < options->frame_count; ++index) {
        const QwPngApngEncodeFrameEx *frame = &options->frames[index];
        uint64_t frame_pixels;
        uint64_t count;
        if (frame->width == 0u || frame->height == 0u ||
            frame->width > QW_PNG_APNG_MAX_DIMENSION ||
            frame->height > QW_PNG_APNG_MAX_DIMENSION ||
            frame->x_offset > options->width ||
            frame->y_offset > options->height ||
            frame->width > options->width - frame->x_offset ||
            frame->height > options->height - frame->y_offset ||
            frame->dispose_op > QW_PNG_APNG_DISPOSE_PREVIOUS ||
            frame->blend_op > QW_PNG_APNG_BLEND_OVER) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        if (index == 0u && options->default_image_in_animation &&
            (frame->x_offset != 0u || frame->y_offset != 0u ||
             frame->width != options->width ||
             frame->height != options->height)) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        frame_pixels = (uint64_t)frame->width * (uint64_t)frame->height;
        if (frame_pixels >
            QW_PNG_APNG_MAX_TOTAL_FRAME_PIXELS - total_frame_pixels) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        total_frame_pixels += frame_pixels;
        count = frame_pixels * (uint64_t)channels;
        if (options->bit_depth == 16u) {
            if (frame->samples == NULL ||
                (uint64_t)frame->samples_count != count) {
                return QW_STATUS_ERR_INVALID_ARGUMENT;
            }
        } else if (frame->pixels == NULL ||
                   (uint64_t)frame->pixels_size != count) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        if ((index != 0u || !options->default_image_in_animation)) {
            size_t zbound = 0u;
            status = ex_frame_zbound(frame->width, frame->height,
                                     options->color_type, options->bit_depth,
                                     options->interlace, NULL, &zbound);
            if (status != QW_STATUS_OK) {
                return status;
            }
            if (zbound > QW_PNG_APNG_MAX_FDAT_PAYLOAD) {
                return QW_STATUS_ERR_RESOURCE_LIMIT;
            }
            sequence_units +=
                (uint64_t)ex_split_count(zbound, options->max_fdat_payload);
        }
    }
    if (sequence_units > UINT32_MAX) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }

    /* Upper bound. */
    total = EX_SIGNATURE_SIZE + (12u + 13u) + (12u + 8u) + 12u;
    if (options->color_type == 3u) {
        status = ex_add(&total, 12u + 3u * options->palette_entries);
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
    if (trns_size > 0u) {
        status = ex_add(&total, 12u + trns_size);
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
    status = ex_add(&total, (size_t)options->frame_count *
                                (12u + EX_FCTL_SIZE));
    if (status != QW_STATUS_OK) {
        return status;
    }
    {
        uint32_t def_w = options->default_image_in_animation
                             ? options->frames[0].width
                             : options->width;
        uint32_t def_h = options->default_image_in_animation
                             ? options->frames[0].height
                             : options->height;
        size_t zbound = 0u;
        size_t count;
        status = ex_frame_zbound(def_w, def_h, options->color_type,
                                 options->bit_depth, options->interlace, NULL,
                                 &zbound);
        if (status != QW_STATUS_OK) {
            return status;
        }
        count = ex_split_count(zbound, options->max_idat_payload);
        status = ex_add(&total, zbound);
        if (status == QW_STATUS_OK) {
            status = ex_add(&total, count * EX_CHUNK_OVERHEAD);
        }
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
    for (index = 0u; index < options->frame_count; ++index) {
        const QwPngApngEncodeFrameEx *frame = &options->frames[index];
        size_t zbound = 0u;
        size_t count;
        if (index == 0u && options->default_image_in_animation) {
            continue;
        }
        status = ex_frame_zbound(frame->width, frame->height,
                                 options->color_type, options->bit_depth,
                                 options->interlace, NULL, &zbound);
        if (status != QW_STATUS_OK) {
            return status;
        }
        count = ex_split_count(zbound, options->max_fdat_payload);
        status = ex_add(&total, zbound);
        if (status == QW_STATUS_OK) {
            status = ex_add(&total, count * (EX_CHUNK_OVERHEAD + 4u));
        }
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
    if (metadata_extra > SIZE_MAX - total) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    *out_bound = total + metadata_extra;
    return QW_STATUS_OK;
}

size_t qwpng_apng_encode_ex_bound(const QwPngApngEncodeOptionsEx *options)
{
    size_t bound = 0u;
    if (ex_validate(options, &bound) != QW_STATUS_OK) {
        return 0u;
    }
    return bound;
}

static QwStatus ex_compress_frame(const QwPngApngEncodeOptionsEx *options,
                                  uint32_t width, uint32_t height,
                                  const uint8_t *pixels, size_t pixels_size,
                                  const uint16_t *samples,
                                  size_t samples_count, uint8_t **out_data,
                                  size_t *out_size)
{
    size_t channels = ex_channels(options->color_type);
    size_t count = (size_t)width * (size_t)height * channels;
    size_t raw_size = 0u;
    size_t zbound = 0u;
    size_t zsize = 0u;
    size_t stride;
    size_t index;
    uint8_t *raw = NULL;
    uint8_t *compressed = NULL;
    uint8_t *scratch = NULL;
    QwStatus status;

    *out_data = NULL;
    *out_size = 0u;
    if (options->bit_depth == 16u) {
        if (samples == NULL || samples_count != count) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
    } else {
        if (pixels == NULL || pixels_size != count) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        if (options->color_type == 3u) {
            for (index = 0u; index < count; ++index) {
                if ((size_t)pixels[index] >= options->palette_entries) {
                    return QW_STATUS_ERR_INVALID_ARGUMENT;
                }
            }
        } else if (options->bit_depth < 8u) {
            uint32_t maximum = ex_sample_max(options->bit_depth);
            for (index = 0u; index < count; ++index) {
                if ((uint32_t)pixels[index] > maximum) {
                    return QW_STATUS_ERR_INVALID_ARGUMENT;
                }
            }
        }
    }
    status = ex_frame_zbound(width, height, options->color_type,
                             options->bit_depth, options->interlace,
                             &raw_size, &zbound);
    if (status != QW_STATUS_OK) {
        return status;
    }
    stride = qwpng_priv_row_bytes((size_t)width, options->color_type,
                                  options->bit_depth) +
             1u;
    raw = (uint8_t *)malloc(raw_size);
    compressed = (uint8_t *)malloc(zbound);
    scratch = (uint8_t *)malloc(4u * stride);
    if (raw == NULL || compressed == NULL || scratch == NULL) {
        status = QW_STATUS_ERR_OUT_OF_MEMORY;
        goto cleanup;
    }
    if (!qwpng_priv_build_raw(width, height, options->color_type,
                              options->bit_depth, options->interlace,
                              options->filter, pixels, samples, raw, raw_size,
                              scratch)) {
        status = QW_STATUS_ERR_INTERNAL;
        goto cleanup;
    }
    if (qwdeflate_deflate_zlib(raw, raw_size, compressed, zbound, &zsize) !=
        QW_STATUS_OK) {
        status = QW_STATUS_ERR_INTERNAL;
        goto cleanup;
    }
    *out_data = compressed;
    *out_size = zsize;
    compressed = NULL;
    status = QW_STATUS_OK;

cleanup:
    free(raw);
    free(scratch);
    free(compressed);
    return status;
}

static QwStatus ex_size(const QwPngApngEncodeOptionsEx *options,
                        size_t default_size, const size_t *frame_sizes,
                        size_t *out_size)
{
    size_t total = EX_SIGNATURE_SIZE + (12u + 13u) + (12u + 8u) + 12u;
    size_t index;
    size_t trns_size = ex_trns_size(options);
    QwStatus status;

    if (options->color_type == 3u) {
        status = ex_add(&total, 12u + 3u * options->palette_entries);
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
    if (trns_size > 0u) {
        status = ex_add(&total, 12u + trns_size);
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
    status = ex_add(&total, (size_t)options->frame_count *
                                (12u + EX_FCTL_SIZE));
    if (status != QW_STATUS_OK) {
        return status;
    }
    status = ex_add(&total, default_size);
    if (status == QW_STATUS_OK) {
        status = ex_add(&total, ex_split_count(default_size,
                                               options->max_idat_payload) *
                                   EX_CHUNK_OVERHEAD);
    }
    if (status != QW_STATUS_OK) {
        return status;
    }
    for (index = 0u; index < options->frame_count; ++index) {
        if (index == 0u && options->default_image_in_animation) {
            continue;
        }
        status = ex_add(&total, frame_sizes[index]);
        if (status == QW_STATUS_OK) {
            status = ex_add(&total, ex_split_count(
                                        frame_sizes[index],
                                        options->max_fdat_payload) *
                                        (EX_CHUNK_OVERHEAD + 4u));
        }
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
    *out_size = total;
    return QW_STATUS_OK;
}

QwStatus qwpng_apng_encode_ex(const QwPngApngEncodeOptionsEx *options,
                              uint8_t *out, size_t out_capacity,
                              size_t *out_size)
{
    uint8_t **frame_data = NULL;
    size_t *frame_sizes = NULL;
    uint8_t *default_data = NULL;
    size_t default_size = 0u;
    uint8_t *base = NULL;
    size_t base_size = 0u;
    size_t bound = 0u;
    size_t position = 0u;
    size_t index;
    uint32_t sequence = 0u;
    uint8_t ihdr[13];
    uint8_t actl[8];
    uint8_t trns[6];
    QwStatus status;

    if (out_size != NULL) {
        *out_size = 0u;
    }
    if (out == NULL || out_size == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    status = ex_validate(options, &bound);
    if (status != QW_STATUS_OK) {
        return status;
    }
    (void)bound;
    frame_data = (uint8_t **)calloc(options->frame_count,
                                    sizeof(*frame_data));
    frame_sizes = (size_t *)calloc(options->frame_count,
                                   sizeof(*frame_sizes));
    if (frame_data == NULL || frame_sizes == NULL) {
        free(frame_data);
        free(frame_sizes);
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (options->default_image_in_animation) {
        status = ex_compress_frame(
            options, options->frames[0].width, options->frames[0].height,
            options->frames[0].pixels, options->frames[0].pixels_size,
            options->frames[0].samples, options->frames[0].samples_count,
            &default_data, &default_size);
    } else {
        status = ex_compress_frame(
            options, options->width, options->height, options->default_pixels,
            options->default_pixels_size, options->default_samples,
            options->default_samples_count, &default_data, &default_size);
    }
    if (status != QW_STATUS_OK) {
        goto cleanup;
    }
    for (index = 0u; index < options->frame_count; ++index) {
        if (index == 0u && options->default_image_in_animation) {
            continue;
        }
        status = ex_compress_frame(
            options, options->frames[index].width,
            options->frames[index].height, options->frames[index].pixels,
            options->frames[index].pixels_size,
            options->frames[index].samples,
            options->frames[index].samples_count, &frame_data[index],
            &frame_sizes[index]);
        if (status != QW_STATUS_OK) {
            goto cleanup;
        }
    }
    status = ex_size(options, default_size, frame_sizes, &base_size);
    if (status != QW_STATUS_OK) {
        goto cleanup;
    }
    if (options->metadata == NULL) {
        if (base_size > out_capacity) {
            status = QW_STATUS_ERR_RESOURCE_LIMIT;
            goto cleanup;
        }
        base = out;
    } else {
        base = (uint8_t *)malloc(base_size);
        if (base == NULL) {
            status = QW_STATUS_ERR_OUT_OF_MEMORY;
            goto cleanup;
        }
    }
    memcpy(base, png_ex_signature, EX_SIGNATURE_SIZE);
    position = EX_SIGNATURE_SIZE;
    ex_write_u32(ihdr, options->width);
    ex_write_u32(ihdr + 4u, options->height);
    ihdr[8] = options->bit_depth;
    ihdr[9] = options->color_type;
    ihdr[10] = 0u;
    ihdr[11] = 0u;
    ihdr[12] = options->interlace;
    ex_put_chunk(base, &position, "IHDR", ihdr, sizeof(ihdr));
    ex_write_u32(actl, (uint32_t)options->frame_count);
    ex_write_u32(actl + 4u, options->loop_count);
    ex_put_chunk(base, &position, "acTL", actl, sizeof(actl));
    if (options->color_type == 3u) {
        ex_put_chunk(base, &position, "PLTE", options->palette,
                     3u * options->palette_entries);
    }
    if (ex_trns_size(options) > 0u) {
        if (options->color_type == 3u) {
            ex_put_chunk(base, &position, "tRNS", options->palette_alpha,
                         options->palette_alpha_count);
        } else if (options->color_type == 0u) {
            trns[0] = (uint8_t)(options->transparent_gray >> 8);
            trns[1] = (uint8_t)options->transparent_gray;
            ex_put_chunk(base, &position, "tRNS", trns, 2u);
        } else {
            size_t channel;
            for (channel = 0u; channel < 3u; ++channel) {
                trns[channel * 2u] =
                    (uint8_t)(options->transparent_rgb[channel] >> 8);
                trns[channel * 2u + 1u] =
                    (uint8_t)options->transparent_rgb[channel];
            }
            ex_put_chunk(base, &position, "tRNS", trns, 6u);
        }
    }
    if (options->default_image_in_animation) {
        ex_put_fctl(base, &position, sequence++, &options->frames[0]);
        ex_put_idat(base, &position, default_data, default_size,
                    options->max_idat_payload);
    } else {
        ex_put_idat(base, &position, default_data, default_size,
                    options->max_idat_payload);
    }
    for (index = 0u; index < options->frame_count; ++index) {
        if (index == 0u && options->default_image_in_animation) {
            continue;
        }
        ex_put_fctl(base, &position, sequence++, &options->frames[index]);
        ex_put_fdat(base, &position, &sequence, frame_data[index],
                    frame_sizes[index], options->max_fdat_payload);
    }
    ex_put_chunk(base, &position, "IEND", NULL, 0u);
    if (position != base_size) {
        status = QW_STATUS_ERR_INTERNAL;
        goto cleanup;
    }
    if (options->metadata != NULL) {
        status = qwpng_meta_embed(base, base_size, options->metadata,
                                  options->metadata_flags, out, out_capacity,
                                  out_size);
        if (status != QW_STATUS_OK) {
            *out_size = 0u;
        }
    } else {
        *out_size = base_size;
        status = QW_STATUS_OK;
    }

cleanup:
    if (options != NULL && options->metadata != NULL) {
        free(base);
    }
    if (default_data != NULL) {
        free(default_data);
    }
    if (frame_data != NULL) {
        for (index = 0u; index < options->frame_count; ++index) {
            free(frame_data[index]);
        }
        free(frame_data);
    }
    free(frame_sizes);
    if (status != QW_STATUS_OK) {
        *out_size = 0u;
    }
    return status;
}
