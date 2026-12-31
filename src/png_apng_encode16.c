/* Native 16-bit APNG writer.  Kept in a separate translation unit so the
 * 8-bit APNG parser/writer source stays within the package file-size limit. */

#include "quirewise/png/png.h"

#include "quirewise/deflate/deflate.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define PNG_SIGNATURE_SIZE 8u
#define PNG_CHUNK_OVERHEAD 12u

static const uint8_t png_signature[PNG_SIGNATURE_SIZE] = {
    0x89u, 'P', 'N', 'G', 0x0Du, 0x0Au, 0x1Au, 0x0Au
};

static uint32_t apng_read_u32(const uint8_t *bytes)
{
    return ((uint32_t)bytes[0] << 24) | ((uint32_t)bytes[1] << 16) |
           ((uint32_t)bytes[2] << 8) | (uint32_t)bytes[3];
}

static void apng_write_u32(uint8_t *bytes, uint32_t value)
{
    bytes[0] = (uint8_t)(value >> 24);
    bytes[1] = (uint8_t)(value >> 16);
    bytes[2] = (uint8_t)(value >> 8);
    bytes[3] = (uint8_t)value;
}

static void apng_put_chunk(uint8_t *out, size_t *position,
                           const char type[4], const uint8_t *payload,
                           size_t payload_size)
{
    uint8_t *chunk = out + *position;
    apng_write_u32(chunk, (uint32_t)payload_size);
    memcpy(chunk + 4u, type, 4u);
    if (payload_size > 0u && payload != NULL) {
        memcpy(chunk + 8u, payload, payload_size);
    }
    apng_write_u32(chunk + 8u + payload_size,
                   qwdeflate_crc32(chunk + 4u, 4u + payload_size));
    *position += PNG_CHUNK_OVERHEAD + payload_size;
}

static size_t apng_encode_channels(uint8_t color_type)
{
    switch (color_type) {
    case 0u: return 1u;
    case 2u: return 3u;
    case 4u: return 2u;
    case 6u: return 4u;
    default: return 0u;
    }
}

static QwStatus apng_bound_add(size_t *total, size_t add)
{
    if (add > SIZE_MAX - *total) return QW_STATUS_ERR_RESOURCE_LIMIT;
    *total += add;
    return QW_STATUS_OK;
}

static size_t apng_trns_size(uint8_t color_type)
{
    return color_type == 0u ? 2u : 6u;
}

static void apng_put_trns(uint8_t *out, size_t *position,
                          uint8_t color_type, uint16_t transparent_gray,
                          const uint16_t transparent_rgb[3])
{
    uint8_t payload[6];
    size_t channel;
    if (color_type == 0u) {
        payload[0] = (uint8_t)(transparent_gray >> 8);
        payload[1] = (uint8_t)transparent_gray;
        apng_put_chunk(out, position, "tRNS", payload, 2u);
        return;
    }
    for (channel = 0u; channel < 3u; channel++) {
        payload[channel * 2u] = (uint8_t)(transparent_rgb[channel] >> 8);
        payload[channel * 2u + 1u] = (uint8_t)transparent_rgb[channel];
    }
    apng_put_chunk(out, position, "tRNS", payload, 6u);
}

static void apng_put_fctl(uint8_t *out, size_t *position, uint32_t sequence,
                          const QwPngApngEncodeFrame *frame)
{
    uint8_t payload[26];
    apng_write_u32(payload, sequence);
    apng_write_u32(payload + 4u, frame->width);
    apng_write_u32(payload + 8u, frame->height);
    apng_write_u32(payload + 12u, frame->x_offset);
    apng_write_u32(payload + 16u, frame->y_offset);
    payload[20] = (uint8_t)(frame->delay_num >> 8);
    payload[21] = (uint8_t)frame->delay_num;
    payload[22] = (uint8_t)(frame->delay_den >> 8);
    payload[23] = (uint8_t)frame->delay_den;
    payload[24] = frame->dispose_op;
    payload[25] = frame->blend_op;
    apng_put_chunk(out, position, "fcTL", payload, sizeof(payload));
}

static void apng_put_fdat(uint8_t *out, size_t *position, uint32_t sequence,
                          const uint8_t *data, size_t data_size)
{
    uint8_t *chunk = out + *position;
    apng_write_u32(chunk, (uint32_t)(data_size + 4u));
    memcpy(chunk + 4u, "fdAT", 4u);
    apng_write_u32(chunk + 8u, sequence);
    if (data_size > 0u) memcpy(chunk + 12u, data, data_size);
    apng_write_u32(chunk + 12u + data_size,
                   qwdeflate_crc32(chunk + 4u, 4u + 4u + data_size));
    *position += 12u + 4u + data_size;
}

static size_t apng_fdat_chunks(size_t data_size, uint32_t max_payload)
{
    if (max_payload == 0u || data_size == 0u) return 1u;
    return data_size / (size_t)max_payload +
           (data_size % (size_t)max_payload != 0u ? 1u : 0u);
}

static QwStatus apng_add_fdat_bound(size_t *total, size_t data_size,
                                    uint32_t max_payload)
{
    size_t chunks = apng_fdat_chunks(data_size, max_payload);
    if (chunks > SIZE_MAX / 16u) return QW_STATUS_ERR_RESOURCE_LIMIT;
    if (apng_bound_add(total, chunks * 16u) != QW_STATUS_OK) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    return apng_bound_add(total, data_size);
}

static void apng_write_fdat_chunks(uint8_t *out, size_t *position,
                                   uint32_t *sequence, const uint8_t *data,
                                   size_t data_size, uint32_t max_payload)
{
    size_t offset = 0u;
    if (max_payload == 0u || data_size <= (size_t)max_payload) {
        apng_put_fdat(out, position, (*sequence)++, data, data_size);
        return;
    }
    while (offset < data_size) {
        size_t chunk = data_size - offset;
        if (chunk > (size_t)max_payload) chunk = (size_t)max_payload;
        apng_put_fdat(out, position, (*sequence)++, data + offset, chunk);
        offset += chunk;
    }
}

static QwStatus apng_sample_count(uint32_t width, uint32_t height,
                                  size_t channels, size_t *out_count)
{
    uint64_t pixels = (uint64_t)width * (uint64_t)height;
    if (channels == 0u || pixels > (uint64_t)SIZE_MAX / channels) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    *out_count = (size_t)pixels * channels;
    return QW_STATUS_OK;
}

static QwStatus apng_image16_zlib_bound(uint32_t width, uint32_t height,
                                        size_t channels, size_t *out_bound)
{
    uint64_t row;
    uint64_t raw;
    size_t bound;

    if (width == 0u || height == 0u || channels == 0u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if ((uint64_t)width > (UINT64_MAX - 1u) / (channels * 2u)) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    row = (uint64_t)width * channels * 2u + 1u;
    if (row > UINT64_MAX / height) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    raw = row * height;
    if (raw > (uint64_t)SIZE_MAX) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    bound = qwdeflate_zlib_bound((size_t)raw);
    if (bound == SIZE_MAX) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    *out_bound = bound;
    return QW_STATUS_OK;
}

static QwStatus apng_validate_encode16_options(
    const QwPngApngEncode16Options *options, size_t *out_bound)
{
    size_t channels;
    size_t total = 8u + (12u + 13u) + (12u + 8u) + 12u;
    size_t image_samples = 0u;
    size_t zbound = 0u;
    uint64_t total_frame_pixels = 0u;
    size_t index;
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
    if (options->width > QW_PNG_APNG_MAX_DIMENSION ||
        options->height > QW_PNG_APNG_MAX_DIMENSION ||
        (uint64_t)options->width * (uint64_t)options->height >
            QW_PNG_APNG_MAX_PIXELS ||
        (uint64_t)options->width * (uint64_t)options->height * 4u >
            QW_PNG_APNG_MAX_BYTES) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    channels = apng_encode_channels(options->color_type);
    if (channels == 0u || options->default_image_in_animation > 1u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (options->max_fdat_payload > QW_PNG_APNG_MAX_FDAT_PAYLOAD) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (options->has_transparency > 1u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (options->has_transparency) {
        if (options->color_type != 0u && options->color_type != 2u) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        if (apng_bound_add(&total, 12u + apng_trns_size(options->color_type)) !=
            QW_STATUS_OK) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
    }
    if (options->frame_count == 0u ||
        options->frame_count > QW_PNG_APNG_MAX_FRAMES ||
        options->frames == NULL) {
        return options->frame_count > QW_PNG_APNG_MAX_FRAMES
                   ? QW_STATUS_ERR_RESOURCE_LIMIT
                   : QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (!options->default_image_in_animation) {
        status = apng_sample_count(options->width, options->height,
                                   channels, &image_samples);
        if (status != QW_STATUS_OK) return status;
        if (options->default_samples == NULL ||
            options->default_samples_count != image_samples) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        status = apng_image16_zlib_bound(options->width, options->height,
                                         channels, &zbound);
        if (status != QW_STATUS_OK) return status;
        if (apng_bound_add(&total, 12u + zbound) != QW_STATUS_OK) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
    }
    for (index = 0u; index < options->frame_count; ++index) {
        const QwPngApngEncode16Frame *frame = &options->frames[index];
        uint64_t frame_pixels;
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
        frame_pixels = (uint64_t)frame->width * (uint64_t)frame->height;
        if (frame_pixels >
            QW_PNG_APNG_MAX_TOTAL_FRAME_PIXELS - total_frame_pixels) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        total_frame_pixels += frame_pixels;
        if (index == 0u && options->default_image_in_animation &&
            (frame->x_offset != 0u || frame->y_offset != 0u ||
             frame->width != options->width ||
             frame->height != options->height)) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        status = apng_sample_count(frame->width, frame->height, channels,
                                   &image_samples);
        if (status != QW_STATUS_OK) return status;
        if (frame->samples == NULL ||
            frame->samples_count != image_samples) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        if (apng_bound_add(&total, 12u + 26u) != QW_STATUS_OK) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        status = apng_image16_zlib_bound(frame->width, frame->height,
                                         channels, &zbound);
        if (status != QW_STATUS_OK) return status;
        if (index == 0u && options->default_image_in_animation) {
            if (apng_bound_add(&total, 12u + zbound) != QW_STATUS_OK) {
                return QW_STATUS_ERR_RESOURCE_LIMIT;
            }
        } else if (apng_add_fdat_bound(&total, zbound,
                                       options->max_fdat_payload) !=
                   QW_STATUS_OK) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
    }
    *out_bound = total;
    return QW_STATUS_OK;
}

size_t qwpng_apng_encode16_bound(const QwPngApngEncode16Options *options)
{
    size_t bound = 0u;
    if (apng_validate_encode16_options(options, &bound) != QW_STATUS_OK) {
        return 0u;
    }
    return bound;
}

static QwStatus apng_encode_image_data16(uint32_t width, uint32_t height,
                                         uint8_t color_type,
                                         const uint16_t *samples,
                                         size_t samples_count,
                                         uint8_t **out_data,
                                         size_t *out_size)
{
    uint8_t *png = NULL;
    size_t bound = 0u;
    size_t png_size = 0u;
    size_t position = 8u;
    size_t channels = apng_encode_channels(color_type);
    size_t expected = 0u;
    QwStatus status;

    *out_data = NULL;
    *out_size = 0u;
    status = apng_sample_count(width, height, channels, &expected);
    if (status != QW_STATUS_OK) return status;
    if (samples == NULL || samples_count != expected) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    switch (color_type) {
    case 0u:
        bound = qwpng_gray16_bound(width, height);
        break;
    case 2u:
        bound = qwpng_rgb16_bound(width, height);
        break;
    case 4u:
        bound = qwpng_gray_alpha16_bound(width, height);
        break;
    case 6u:
        bound = qwpng_rgba16_bound(width, height);
        break;
    default:
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (bound == 0u) return QW_STATUS_ERR_RESOURCE_LIMIT;
    png = (uint8_t *)malloc(bound);
    if (png == NULL) return QW_STATUS_ERR_OUT_OF_MEMORY;
    switch (color_type) {
    case 0u:
        status = qwpng_encode_gray16(samples, width, height, png, bound,
                                     &png_size);
        break;
    case 2u:
        status = qwpng_encode_rgb16(samples, width, height, png, bound,
                                    &png_size);
        break;
    case 4u:
        status = qwpng_encode_gray_alpha16(samples, width, height, png,
                                           bound, &png_size);
        break;
    default:
        status = qwpng_encode_rgba16(samples, width, height, png, bound,
                                     &png_size);
        break;
    }
    if (status != QW_STATUS_OK || png_size < 8u) {
        free(png);
        return status != QW_STATUS_OK ? status : QW_STATUS_ERR_INTERNAL;
    }
    while (position + 12u <= png_size) {
        uint32_t length = apng_read_u32(png + position);
        size_t chunk_size = (size_t)length;
        if (chunk_size > png_size - position - 12u) {
            free(png);
            return QW_STATUS_ERR_INTERNAL;
        }
        if (memcmp(png + position + 4u, "IDAT", 4u) == 0) {
            uint8_t *copy;
            if (chunk_size == 0u || chunk_size > 0x7FFFFFFFu) {
                free(png);
                return QW_STATUS_ERR_RESOURCE_LIMIT;
            }
            copy = (uint8_t *)malloc(chunk_size);
            if (copy == NULL) {
                free(png);
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            memcpy(copy, png + position + 8u, chunk_size);
            free(png);
            *out_data = copy;
            *out_size = chunk_size;
            return QW_STATUS_OK;
        }
        position += 12u + chunk_size;
    }
    free(png);
    return QW_STATUS_ERR_INTERNAL;
}

QwStatus qwpng_apng_encode16(const QwPngApngEncode16Options *options,
                             uint8_t *out, size_t out_capacity,
                             size_t *out_size)
{
    uint8_t **frame_data = NULL;
    size_t *frame_sizes = NULL;
    uint8_t *default_data = NULL;
    size_t default_size = 0u;
    size_t total = 0u;
    size_t position = 0u;
    size_t index;
    size_t bound = 0u;
    uint8_t ihdr[13];
    uint8_t actl[8];
    uint32_t sequence = 0u;
    QwStatus status;

    if (out_size != NULL) *out_size = 0u;
    if (out_size == NULL || out == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    status = apng_validate_encode16_options(options, &bound);
    if (status != QW_STATUS_OK) return status;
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
        status = apng_encode_image_data16(
            options->frames[0].width, options->frames[0].height,
            options->color_type, options->frames[0].samples,
            options->frames[0].samples_count, &default_data,
            &default_size);
    } else {
        status = apng_encode_image_data16(
            options->width, options->height, options->color_type,
            options->default_samples, options->default_samples_count,
            &default_data, &default_size);
    }
    if (status != QW_STATUS_OK) goto cleanup;
    for (index = 0u; index < options->frame_count; ++index) {
        if (index == 0u && options->default_image_in_animation) continue;
        status = apng_encode_image_data16(
            options->frames[index].width, options->frames[index].height,
            options->color_type, options->frames[index].samples,
            options->frames[index].samples_count, &frame_data[index],
            &frame_sizes[index]);
        if (status != QW_STATUS_OK) goto cleanup;
    }
    if (default_size > 0x7FFFFFFFu) {
        status = QW_STATUS_ERR_RESOURCE_LIMIT;
        goto cleanup;
    }
    total = 8u + (12u + 13u) + (12u + 8u) + (12u + default_size) + 12u;
    if (options->has_transparency &&
        apng_bound_add(&total, 12u + apng_trns_size(options->color_type)) !=
            QW_STATUS_OK) {
        status = QW_STATUS_ERR_RESOURCE_LIMIT;
        goto cleanup;
    }
    for (index = 0u; index < options->frame_count; ++index) {
        if (index == 0u && options->default_image_in_animation) {
            if (apng_bound_add(&total, 12u + 26u) != QW_STATUS_OK) {
                status = QW_STATUS_ERR_RESOURCE_LIMIT;
                goto cleanup;
            }
            continue;
        }
        if (frame_sizes[index] > QW_PNG_APNG_MAX_FDAT_PAYLOAD ||
            apng_bound_add(&total, 12u + 26u) != QW_STATUS_OK ||
            apng_add_fdat_bound(&total, frame_sizes[index],
                                options->max_fdat_payload) != QW_STATUS_OK) {
            status = QW_STATUS_ERR_RESOURCE_LIMIT;
            goto cleanup;
        }
    }
    if (total > out_capacity) {
        status = QW_STATUS_ERR_RESOURCE_LIMIT;
        goto cleanup;
    }
    memcpy(out, png_signature, PNG_SIGNATURE_SIZE);
    position = PNG_SIGNATURE_SIZE;
    apng_write_u32(ihdr, options->width);
    apng_write_u32(ihdr + 4u, options->height);
    ihdr[8] = 16u;
    ihdr[9] = options->color_type;
    ihdr[10] = 0u;
    ihdr[11] = 0u;
    ihdr[12] = 0u;
    apng_put_chunk(out, &position, "IHDR", ihdr, sizeof(ihdr));
    apng_write_u32(actl, (uint32_t)options->frame_count);
    apng_write_u32(actl + 4u, options->loop_count);
    apng_put_chunk(out, &position, "acTL", actl, sizeof(actl));
    if (options->has_transparency) {
        apng_put_trns(out, &position, options->color_type,
                      options->transparent_gray,
                      options->transparent_rgb);
    }
    {
        QwPngApngEncodeFrame meta;
        if (options->default_image_in_animation) {
            memset(&meta, 0, sizeof(meta));
            meta.width = options->frames[0].width;
            meta.height = options->frames[0].height;
            meta.x_offset = options->frames[0].x_offset;
            meta.y_offset = options->frames[0].y_offset;
            meta.delay_num = options->frames[0].delay_num;
            meta.delay_den = options->frames[0].delay_den;
            meta.dispose_op = options->frames[0].dispose_op;
            meta.blend_op = options->frames[0].blend_op;
            apng_put_fctl(out, &position, sequence++, &meta);
            apng_put_chunk(out, &position, "IDAT", default_data,
                           default_size);
        } else {
            apng_put_chunk(out, &position, "IDAT", default_data,
                           default_size);
        }
        for (index = 0u; index < options->frame_count; ++index) {
            if (index == 0u && options->default_image_in_animation) continue;
            memset(&meta, 0, sizeof(meta));
            meta.width = options->frames[index].width;
            meta.height = options->frames[index].height;
            meta.x_offset = options->frames[index].x_offset;
            meta.y_offset = options->frames[index].y_offset;
            meta.delay_num = options->frames[index].delay_num;
            meta.delay_den = options->frames[index].delay_den;
            meta.dispose_op = options->frames[index].dispose_op;
            meta.blend_op = options->frames[index].blend_op;
            apng_put_fctl(out, &position, sequence++, &meta);
            apng_write_fdat_chunks(out, &position, &sequence,
                                   frame_data[index], frame_sizes[index],
                                   options->max_fdat_payload);
        }
    }
    apng_put_chunk(out, &position, "IEND", NULL, 0u);
    if (position != total) {
        status = QW_STATUS_ERR_INTERNAL;
        goto cleanup;
    }
    *out_size = total;
    status = QW_STATUS_OK;

cleanup:
    if (default_data != NULL) free(default_data);
    if (frame_data != NULL) {
        for (index = 0u; index < options->frame_count; ++index) {
            free(frame_data[index]);
        }
        free(frame_data);
    }
    free(frame_sizes);
    if (status != QW_STATUS_OK) *out_size = 0u;
    (void)bound;
    return status;
}
