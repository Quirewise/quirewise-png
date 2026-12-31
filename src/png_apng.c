/* APNG (animated PNG) chunk parsing, frame control and per-frame PNG
 * assembly.  This file deliberately does not composite frames or decode
 * pixels: Image keeps sequence scheduling/composition semantics, while this
 * package owns the APNG chunk rules and the per-frame PNG stream. */

#include "quirewise/png/png.h"

#include "quirewise/deflate/deflate.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define PNG_SIGNATURE_SIZE 8u
#define PNG_CHUNK_OVERHEAD 12u
#define PNG_APNG_ACTL_SIZE 8u
#define PNG_APNG_FCTL_SIZE 26u
#define PNG_APNG_FDAT_MIN_SIZE 5u

static const uint8_t png_signature[PNG_SIGNATURE_SIZE] = {
    0x89u, 'P', 'N', 'G', 0x0Du, 0x0Au, 0x1Au, 0x0Au
};

typedef struct ApngSpan {
    size_t offset;
    size_t length;
} ApngSpan;

typedef struct ApngFrame {
    uint32_t width;
    uint32_t height;
    uint32_t x_offset;
    uint32_t y_offset;
    uint16_t delay_num;
    uint16_t delay_den;
    uint8_t dispose_op;
    uint8_t blend_op;
    uint8_t from_idat;
    uint8_t reserved;
    uint32_t reserved2;
    uint64_t data_size;
    uint32_t data_chunks;
    uint32_t reserved3;
    ApngSpan *spans;
    size_t span_count;
    size_t span_capacity;
} ApngFrame;

struct QwPngApng {
    const uint8_t *data;
    size_t size;
    uint8_t ihdr[13];
    uint32_t width;
    uint32_t height;
    uint32_t num_frames;
    uint32_t num_plays;
    uint8_t bit_depth;
    uint8_t color_type;
    uint8_t interlace;
    uint8_t default_image_in_animation;
    uint8_t has_palette;
    uint8_t has_transparency;
    const uint8_t *plte;
    size_t plte_size;
    const uint8_t *trns;
    size_t trns_size;
    ApngFrame *frames;
    size_t frame_count;
    size_t frame_capacity;
    int have_actl;
};

static uint32_t apng_read_u32(const uint8_t *bytes)
{
    return ((uint32_t)bytes[0] << 24) | ((uint32_t)bytes[1] << 16) |
           ((uint32_t)bytes[2] << 8) | (uint32_t)bytes[3];
}

static uint16_t apng_read_u16(const uint8_t *bytes)
{
    return (uint16_t)(((uint16_t)bytes[0] << 8) | (uint16_t)bytes[1]);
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

static void apng_free_contents(QwPngApng *apng)
{
    size_t index;
    if (apng == NULL) {
        return;
    }
    for (index = 0u; index < apng->frame_count; ++index) {
        free(apng->frames[index].spans);
    }
    free(apng->frames);
    apng->frames = NULL;
    apng->frame_count = 0u;
    apng->frame_capacity = 0u;
}

void qwpng_apng_close(QwPngApng *apng)
{
    if (apng == NULL) {
        return;
    }
    apng_free_contents(apng);
    free(apng);
}

int qwpng_apng_probe(const void *data, size_t size)
{
    const uint8_t *bytes = (const uint8_t *)data;
    size_t position = PNG_SIGNATURE_SIZE;

    if (data == NULL || size < PNG_SIGNATURE_SIZE ||
        memcmp(bytes, png_signature, PNG_SIGNATURE_SIZE) != 0) {
        return 0;
    }
    while (position + PNG_CHUNK_OVERHEAD <= size) {
        uint32_t length = apng_read_u32(bytes + position);
        const uint8_t *type = bytes + position + 4u;
        size_t chunk_size = (size_t)length;
        if (chunk_size > size - position - PNG_CHUNK_OVERHEAD) {
            return 0;
        }
        if (memcmp(type, "IDAT", 4u) == 0 ||
            memcmp(type, "IEND", 4u) == 0) {
            return 0;
        }
        if (memcmp(type, "acTL", 4u) == 0) {
            return 1;
        }
        position += PNG_CHUNK_OVERHEAD + chunk_size;
    }
    return 0;
}

static QwStatus apng_frame_append(QwPngApng *apng)
{
    ApngFrame *grown;
    size_t capacity;

    if (apng->frame_count >= QW_PNG_APNG_MAX_FRAMES) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (apng->frame_count == apng->frame_capacity) {
        capacity = apng->frame_capacity == 0u ? 8u
                                               : apng->frame_capacity * 2u;
        if (capacity > QW_PNG_APNG_MAX_FRAMES) {
            capacity = QW_PNG_APNG_MAX_FRAMES;
        }
        if (capacity > SIZE_MAX / sizeof(*grown)) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        grown = (ApngFrame *)realloc(apng->frames,
                                     capacity * sizeof(*grown));
        if (grown == NULL) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        apng->frames = grown;
        apng->frame_capacity = capacity;
    }
    memset(&apng->frames[apng->frame_count], 0, sizeof(ApngFrame));
    apng->frame_count += 1u;
    return QW_STATUS_OK;
}

static QwStatus apng_frame_add_span(ApngFrame *frame, size_t offset,
                                    size_t length)
{
    ApngSpan *grown;
    size_t capacity;

    if (length == 0u) {
        return QW_STATUS_OK;
    }
    if ((uint64_t)length > UINT64_MAX - frame->data_size ||
        frame->data_chunks == UINT32_MAX) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (frame->span_count == frame->span_capacity) {
        capacity = frame->span_capacity == 0u ? 4u
                                              : frame->span_capacity * 2u;
        if (capacity > SIZE_MAX / sizeof(*grown)) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        grown = (ApngSpan *)realloc(frame->spans,
                                    capacity * sizeof(*grown));
        if (grown == NULL) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        frame->spans = grown;
        frame->span_capacity = capacity;
    }
    frame->spans[frame->span_count].offset = offset;
    frame->spans[frame->span_count].length = length;
    frame->span_count += 1u;
    frame->data_chunks += 1u;
    frame->data_size += (uint64_t)length;
    return QW_STATUS_OK;
}

static QwStatus apng_parse(const uint8_t *data, size_t size,
                           QwPngApng *apng)
{
    size_t position = PNG_SIGNATURE_SIZE;
    uint32_t next_sequence = 0u;
    int saw_idat = 0;
    int saw_fdat = 0;
    int have_iend = 0;
    uint64_t total_frame_pixels = 0u;

    while (position + PNG_CHUNK_OVERHEAD <= size) {
        uint32_t length = apng_read_u32(data + position);
        const uint8_t *type = data + position + 4u;
        const uint8_t *payload = data + position + 8u;
        size_t chunk_size = (size_t)length;

        if (chunk_size > size - position - PNG_CHUNK_OVERHEAD) {
            return QW_STATUS_ERR_FORMAT;
        }
        if (memcmp(type, "acTL", 4u) == 0) {
            if (apng->have_actl || saw_idat ||
                chunk_size != PNG_APNG_ACTL_SIZE) {
                return QW_STATUS_ERR_FORMAT;
            }
            apng->num_frames = apng_read_u32(payload);
            apng->num_plays = apng_read_u32(payload + 4u);
            if (apng->num_frames == 0u) {
                return QW_STATUS_ERR_FORMAT;
            }
            if (apng->num_frames > QW_PNG_APNG_MAX_FRAMES) {
                return QW_STATUS_ERR_RESOURCE_LIMIT;
            }
            apng->have_actl = 1;
        } else if (memcmp(type, "fcTL", 4u) == 0) {
            ApngFrame *frame;
            uint32_t frame_width;
            uint32_t frame_height;
            uint32_t frame_x;
            uint32_t frame_y;
            uint64_t frame_pixels;
            QwStatus status;

            if (!apng->have_actl || chunk_size != PNG_APNG_FCTL_SIZE ||
                apng_read_u32(payload) != next_sequence) {
                return QW_STATUS_ERR_FORMAT;
            }
            next_sequence += 1u;
            frame_width = apng_read_u32(payload + 4u);
            frame_height = apng_read_u32(payload + 8u);
            frame_x = apng_read_u32(payload + 12u);
            frame_y = apng_read_u32(payload + 16u);
            if (frame_width == 0u || frame_height == 0u ||
                frame_width > QW_PNG_APNG_MAX_DIMENSION ||
                frame_height > QW_PNG_APNG_MAX_DIMENSION ||
                frame_x > apng->width || frame_y > apng->height ||
                frame_width > apng->width - frame_x ||
                frame_height > apng->height - frame_y ||
                payload[24] > QW_PNG_APNG_DISPOSE_PREVIOUS ||
                payload[25] > QW_PNG_APNG_BLEND_OVER) {
                return QW_STATUS_ERR_FORMAT;
            }
            /* APNG: when the default image is part of the animation (the
             * first fcTL precedes IDAT), its frame control must describe the
             * whole default image at the canvas origin.  Otherwise the
             * assembled frame would combine a frame-sized IHDR with the
             * full-canvas IDAT payload. */
            if (apng->frame_count == 0u && !saw_idat &&
                (frame_width != apng->width ||
                 frame_height != apng->height ||
                 frame_x != 0u || frame_y != 0u)) {
                return QW_STATUS_ERR_FORMAT;
            }
            frame_pixels = (uint64_t)frame_width * (uint64_t)frame_height;
            if (frame_pixels >
                    QW_PNG_APNG_MAX_TOTAL_FRAME_PIXELS -
                        total_frame_pixels) {
                return QW_STATUS_ERR_RESOURCE_LIMIT;
            }
            total_frame_pixels += frame_pixels;
            if (apng->frame_count >= (size_t)apng->num_frames) {
                return QW_STATUS_ERR_FORMAT;
            }
            if (apng->frame_count == 0u) {
                apng->default_image_in_animation = (uint8_t)!saw_idat;
            }
            status = apng_frame_append(apng);
            if (status != QW_STATUS_OK) {
                return status;
            }
            frame = &apng->frames[apng->frame_count - 1u];
            frame->width = frame_width;
            frame->height = frame_height;
            frame->x_offset = frame_x;
            frame->y_offset = frame_y;
            frame->delay_num = apng_read_u16(payload + 20u);
            frame->delay_den = apng_read_u16(payload + 22u);
            frame->dispose_op = payload[24];
            frame->blend_op = payload[25];
        } else if (memcmp(type, "IDAT", 4u) == 0) {
            if (!apng->have_actl) {
                saw_idat = 1;
            } else if (saw_fdat) {
                return QW_STATUS_ERR_FORMAT;
            } else if (apng->frame_count == 0u) {
                /* The default image is not part of the animation. */
                saw_idat = 1;
            } else if (apng->frame_count == 1u &&
                       apng->default_image_in_animation) {
                QwStatus status;
                if (chunk_size > 0u) {
                    status = apng_frame_add_span(&apng->frames[0],
                                                 position + 8u,
                                                 chunk_size);
                    if (status != QW_STATUS_OK) {
                        return status;
                    }
                }
                apng->frames[0].from_idat = 1;
                saw_idat = 1;
            } else {
                return QW_STATUS_ERR_FORMAT;
            }
        } else if (memcmp(type, "fdAT", 4u) == 0) {
            ApngFrame *frame;
            QwStatus status;
            if (!apng->have_actl || apng->frame_count == 0u ||
                chunk_size < PNG_APNG_FDAT_MIN_SIZE ||
                apng_read_u32(payload) != next_sequence) {
                return QW_STATUS_ERR_FORMAT;
            }
            next_sequence += 1u;
            if (apng->frame_count == 1u &&
                apng->default_image_in_animation) {
                return QW_STATUS_ERR_FORMAT;
            }
            frame = &apng->frames[apng->frame_count - 1u];
            status = apng_frame_add_span(frame, position + 12u,
                                         chunk_size - 4u);
            if (status != QW_STATUS_OK) {
                return status;
            }
            saw_fdat = 1;
        } else if (memcmp(type, "PLTE", 4u) == 0) {
            if (!saw_idat && apng->plte == NULL) {
                apng->plte = payload;
                apng->plte_size = chunk_size;
                apng->has_palette = 1;
            }
        } else if (memcmp(type, "tRNS", 4u) == 0) {
            if (!saw_idat && apng->trns == NULL) {
                apng->trns = payload;
                apng->trns_size = chunk_size;
                apng->has_transparency = 1;
            }
        } else if (memcmp(type, "IEND", 4u) == 0) {
            have_iend = 1;
            break;
        }
        position += PNG_CHUNK_OVERHEAD + chunk_size;
    }

    if (!apng->have_actl) {
        /* A valid static PNG (already validated by qwpng_peek_dimensions) is
         * not an APNG.  Any fcTL/fdAT before acTL already failed above. */
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    if (!have_iend || !saw_idat ||
        apng->frame_count != (size_t)apng->num_frames) {
        return QW_STATUS_ERR_FORMAT;
    }
    {
        size_t index;
        for (index = 0u; index < apng->frame_count; ++index) {
            ApngFrame *frame = &apng->frames[index];
            if (frame->data_size == 0u || frame->span_count == 0u) {
                return QW_STATUS_ERR_FORMAT;
            }
            if (index == 0u &&
                frame->from_idat != apng->default_image_in_animation) {
                return QW_STATUS_ERR_FORMAT;
            }
        }
    }
    return QW_STATUS_OK;
}

QwStatus qwpng_apng_open(const uint8_t *data, size_t size,
                         QwPngApng **out_apng)
{
    QwPngApng *apng;
    QwStatus status;
    uint32_t width = 0u;
    uint32_t height = 0u;

    if (out_apng == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_apng = NULL;
    if (data == NULL || size == 0u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    status = qwpng_peek_dimensions(data, size, &width, &height);
    if (status != QW_STATUS_OK) {
        return status;
    }
    if (width > QW_PNG_APNG_MAX_DIMENSION ||
        height > QW_PNG_APNG_MAX_DIMENSION ||
        (uint64_t)width * (uint64_t)height > QW_PNG_APNG_MAX_PIXELS ||
        (uint64_t)width * (uint64_t)height * 4u >
            QW_PNG_APNG_MAX_BYTES) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    apng = (QwPngApng *)calloc(1u, sizeof(*apng));
    if (apng == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    apng->data = data;
    apng->size = size;
    apng->width = width;
    apng->height = height;
    memcpy(apng->ihdr, data + 16u, sizeof(apng->ihdr));
    apng->bit_depth = apng->ihdr[8];
    apng->color_type = apng->ihdr[9];
    apng->interlace = apng->ihdr[12];
    status = apng_parse(data, size, apng);
    if (status != QW_STATUS_OK) {
        apng_free_contents(apng);
        free(apng);
        return status;
    }
    *out_apng = apng;
    return QW_STATUS_OK;
}

QwStatus qwpng_apng_info(const QwPngApng *apng,
                         QwPngApngInfo *out_info)
{
    size_t given;
    if (out_info == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    given = out_info->struct_size;
    if (given != 0u && given != sizeof(*out_info)) {
        memset(out_info, 0, sizeof(*out_info));
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    memset(out_info, 0, sizeof(*out_info));
    if (apng == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    out_info->struct_size = sizeof(*out_info);
    out_info->width = apng->width;
    out_info->height = apng->height;
    out_info->num_frames = apng->num_frames;
    out_info->num_plays = apng->num_plays;
    out_info->bit_depth = apng->bit_depth;
    out_info->color_type = apng->color_type;
    out_info->interlace = apng->interlace;
    out_info->default_image_in_animation =
        apng->default_image_in_animation;
    out_info->has_palette = apng->has_palette;
    out_info->has_transparency = apng->has_transparency;
    return QW_STATUS_OK;
}

QwStatus qwpng_apng_frame_info(const QwPngApng *apng, size_t frame_index,
                               QwPngApngFrameInfo *out_frame)
{
    size_t given;
    const ApngFrame *frame;

    if (out_frame == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    given = out_frame->struct_size;
    if (given != 0u && given != sizeof(*out_frame)) {
        memset(out_frame, 0, sizeof(*out_frame));
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    memset(out_frame, 0, sizeof(*out_frame));
    if (apng == NULL || frame_index >= apng->frame_count) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    frame = &apng->frames[frame_index];
    out_frame->struct_size = sizeof(*out_frame);
    out_frame->width = frame->width;
    out_frame->height = frame->height;
    out_frame->x_offset = frame->x_offset;
    out_frame->y_offset = frame->y_offset;
    out_frame->delay_num = frame->delay_num;
    out_frame->delay_den = frame->delay_den;
    out_frame->dispose_op = frame->dispose_op;
    out_frame->blend_op = frame->blend_op;
    out_frame->from_idat = frame->from_idat;
    out_frame->data_size = frame->data_size;
    out_frame->data_chunks = frame->data_chunks;
    return QW_STATUS_OK;
}

QwStatus qwpng_apng_timing(const QwPngApng *apng, size_t frame_index,
                           uint32_t *out_delay_ms, uint32_t *out_loop_count,
                           int *out_has_loop)
{
    const ApngFrame *frame;
    uint32_t denominator;

    if (out_delay_ms != NULL) {
        *out_delay_ms = 0u;
    }
    if (out_loop_count != NULL) {
        *out_loop_count = 0u;
    }
    if (out_has_loop != NULL) {
        *out_has_loop = 0;
    }
    if (apng == NULL || out_delay_ms == NULL || out_loop_count == NULL ||
        out_has_loop == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (frame_index >= apng->frame_count) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    frame = &apng->frames[frame_index];
    denominator = frame->delay_den != 0u
                      ? (uint32_t)frame->delay_den
                      : 100u;
    *out_delay_ms = (uint32_t)((uint64_t)frame->delay_num * 1000u /
                               denominator);
    *out_loop_count = apng->num_plays;
    *out_has_loop = 1;
    return QW_STATUS_OK;
}

QwStatus qwpng_apng_frame_png(const QwPngApng *apng, size_t frame_index,
                              uint8_t **out_png, size_t *out_size)
{
    const ApngFrame *frame;
    uint8_t *png = NULL;
    uint8_t *data = NULL;
    uint8_t ihdr[13];
    size_t total;
    size_t position;
    size_t copied;
    size_t index;
    size_t data_size;

    if (out_png != NULL) {
        *out_png = NULL;
    }
    if (out_size != NULL) {
        *out_size = 0u;
    }
    if (out_png == NULL || out_size == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (apng == NULL || frame_index >= apng->frame_count) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    frame = &apng->frames[frame_index];
    if (frame->data_size == 0u || frame->span_count == 0u ||
        frame->data_size > (uint64_t)SIZE_MAX) {
        return QW_STATUS_ERR_FORMAT;
    }
    data_size = (size_t)frame->data_size;
    total = PNG_SIGNATURE_SIZE + PNG_CHUNK_OVERHEAD + 13u +
            PNG_CHUNK_OVERHEAD;
    if (apng->plte_size > SIZE_MAX - total - PNG_CHUNK_OVERHEAD) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    total += PNG_CHUNK_OVERHEAD + apng->plte_size;
    if (apng->trns_size > SIZE_MAX - total - PNG_CHUNK_OVERHEAD) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    total += PNG_CHUNK_OVERHEAD + apng->trns_size;
    if (data_size > SIZE_MAX - total - PNG_CHUNK_OVERHEAD) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    total += PNG_CHUNK_OVERHEAD + data_size;

    png = (uint8_t *)malloc(total);
    if (png == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    data = (uint8_t *)malloc(data_size);
    if (data == NULL) {
        free(png);
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    copied = 0u;
    for (index = 0u; index < frame->span_count; ++index) {
        size_t offset = frame->spans[index].offset;
        size_t length = frame->spans[index].length;
        if (offset > apng->size || length > apng->size - offset ||
            length > data_size - copied) {
            free(data);
            free(png);
            return QW_STATUS_ERR_FORMAT;
        }
        memcpy(data + copied, apng->data + offset, length);
        copied += length;
    }
    if (copied != data_size) {
        free(data);
        free(png);
        return QW_STATUS_ERR_FORMAT;
    }

    memcpy(png, png_signature, PNG_SIGNATURE_SIZE);
    position = PNG_SIGNATURE_SIZE;
    memcpy(ihdr, apng->ihdr, sizeof(ihdr));
    apng_write_u32(ihdr, frame->width);
    apng_write_u32(ihdr + 4u, frame->height);
    apng_put_chunk(png, &position, "IHDR", ihdr, sizeof(ihdr));
    if (apng->plte_size > 0u) {
        apng_put_chunk(png, &position, "PLTE", apng->plte,
                       apng->plte_size);
    }
    if (apng->trns_size > 0u) {
        apng_put_chunk(png, &position, "tRNS", apng->trns,
                       apng->trns_size);
    }
    apng_put_chunk(png, &position, "IDAT", data, data_size);
    apng_put_chunk(png, &position, "IEND", NULL, 0u);
    free(data);
    *out_png = png;
    *out_size = position;
    return QW_STATUS_OK;
}

static size_t apng_encode_channels(uint8_t color_type)
{
    switch (color_type) {
    case 0u:
        return 1u;
    case 2u:
        return 3u;
    case 4u:
        return 2u;
    case 6u:
        return 4u;
    default:
        return 0u;
    }
}

static QwStatus apng_pixel_bytes(uint32_t width, uint32_t height,
                                 size_t channels, size_t *out_size)
{
    uint64_t pixels = (uint64_t)width * (uint64_t)height;
    if (channels == 0u || pixels > (uint64_t)SIZE_MAX / channels) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    *out_size = (size_t)pixels * channels;
    return QW_STATUS_OK;
}

static QwStatus apng_image_zlib_bound(uint32_t width, uint32_t height,
                                      size_t channels, size_t *out_bound)
{
    uint64_t row;
    uint64_t raw;
    size_t bound;

    if (width == 0u || height == 0u || channels == 0u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if ((uint64_t)width > (UINT64_MAX - 1u) / channels) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    row = (uint64_t)width * channels + 1u;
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

static QwStatus apng_bound_add(size_t *total, size_t add)
{
    if (add > SIZE_MAX - *total) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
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

static size_t apng_fdat_chunks(size_t data_size, uint32_t max_payload)
{
    if (max_payload == 0u || data_size == 0u) {
        return 1u;
    }
    return data_size / (size_t)max_payload +
           (data_size % (size_t)max_payload != 0u ? 1u : 0u);
}

static QwStatus apng_add_fdat_bound(size_t *total, size_t data_size,
                                    uint32_t max_payload)
{
    size_t chunks = apng_fdat_chunks(data_size, max_payload);
    if (chunks > SIZE_MAX / 16u) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (apng_bound_add(total, chunks * 16u) != QW_STATUS_OK) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    return apng_bound_add(total, data_size);
}

static void apng_put_fdat(uint8_t *out, size_t *position, uint32_t sequence,
                          const uint8_t *data, size_t data_size);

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
        if (chunk > (size_t)max_payload) {
            chunk = (size_t)max_payload;
        }
        apng_put_fdat(out, position, (*sequence)++, data + offset, chunk);
        offset += chunk;
    }
}

static QwStatus apng_validate_encode_options(
    const QwPngApngEncodeOptions *options, size_t *out_bound)
{
    size_t channels;
    size_t total = 8u + (12u + 13u) + (12u + 8u) + 12u;
    size_t image_size = 0u;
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
    if (channels == 0u || options->bit_depth != 8u ||
        options->default_image_in_animation > 1u) {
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
        if ((options->color_type == 0u &&
             options->transparent_gray > 255u) ||
            (options->color_type == 2u &&
             (options->transparent_rgb[0] > 255u ||
              options->transparent_rgb[1] > 255u ||
              options->transparent_rgb[2] > 255u))) {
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
        status = apng_pixel_bytes(options->width, options->height,
                                  channels, &image_size);
        if (status != QW_STATUS_OK) {
            return status;
        }
        if (options->default_pixels == NULL ||
            options->default_pixels_size != image_size) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        status = apng_image_zlib_bound(options->width, options->height,
                                       channels, &zbound);
        if (status != QW_STATUS_OK) {
            return status;
        }
        if (apng_bound_add(&total, 12u + zbound) != QW_STATUS_OK) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
    }
    for (index = 0u; index < options->frame_count; ++index) {
        const QwPngApngEncodeFrame *frame = &options->frames[index];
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
        status = apng_pixel_bytes(frame->width, frame->height, channels,
                                  &image_size);
        if (status != QW_STATUS_OK) {
            return status;
        }
        if (frame->pixels == NULL || frame->pixels_size != image_size) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        if (apng_bound_add(&total, 12u + 26u) != QW_STATUS_OK) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        if (index == 0u && options->default_image_in_animation) {
            /* frame 0 uses the IDAT stream counted below. */
            status = apng_image_zlib_bound(frame->width, frame->height,
                                           channels, &zbound);
            if (status != QW_STATUS_OK) {
                return status;
            }
            if (apng_bound_add(&total, 12u + zbound) != QW_STATUS_OK) {
                return QW_STATUS_ERR_RESOURCE_LIMIT;
            }
        } else {
            status = apng_image_zlib_bound(frame->width, frame->height,
                                           channels, &zbound);
            if (status != QW_STATUS_OK) {
                return status;
            }
            if (apng_add_fdat_bound(&total, zbound,
                                    options->max_fdat_payload) !=
                QW_STATUS_OK) {
                return QW_STATUS_ERR_RESOURCE_LIMIT;
            }
        }
    }
    *out_bound = total;
    return QW_STATUS_OK;
}

size_t qwpng_apng_encode_bound(const QwPngApngEncodeOptions *options)
{
    size_t bound = 0u;
    if (apng_validate_encode_options(options, &bound) != QW_STATUS_OK) {
        return 0u;
    }
    return bound;
}

static QwStatus apng_encode_image_data(uint32_t width, uint32_t height,
                                       uint8_t color_type,
                                       const uint8_t *pixels,
                                       size_t pixels_size,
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
    status = apng_pixel_bytes(width, height, channels, &expected);
    if (status != QW_STATUS_OK) {
        return status;
    }
    if (pixels == NULL || pixels_size != expected) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    switch (color_type) {
    case 0u:
        bound = qwpng_gray8_bound(width, height);
        break;
    case 2u:
        bound = qwpng_rgb8_bound(width, height);
        break;
    case 4u:
        bound = qwpng_gray_alpha8_bound(width, height);
        break;
    case 6u:
        bound = qwpng_rgba8_bound(width, height);
        break;
    default:
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (bound == 0u) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    png = (uint8_t *)malloc(bound);
    if (png == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    switch (color_type) {
    case 0u:
        status = qwpng_encode_gray8(pixels, width, height, png, bound,
                                    &png_size);
        break;
    case 2u:
        status = qwpng_encode_rgb8(pixels, width, height, png, bound,
                                   &png_size);
        break;
    case 4u:
        status = qwpng_encode_gray_alpha8(pixels, width, height, png, bound,
                                          &png_size);
        break;
    default:
        status = qwpng_encode_rgba8(pixels, width, height, png, bound,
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
    if (data_size > 0u) {
        memcpy(chunk + 12u, data, data_size);
    }
    apng_write_u32(chunk + 12u + data_size,
                   qwdeflate_crc32(chunk + 4u, 4u + 4u + data_size));
    *position += 12u + 4u + data_size;
}

QwStatus qwpng_apng_encode(const QwPngApngEncodeOptions *options,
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
    size_t channels;
    size_t bound = 0u;
    uint8_t ihdr[13];
    uint8_t actl[8];
    uint32_t sequence = 0u;
    QwStatus status;

    if (out_size != NULL) {
        *out_size = 0u;
    }
    if (out_size == NULL || out == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    status = apng_validate_encode_options(options, &bound);
    if (status != QW_STATUS_OK) {
        return status;
    }
    channels = apng_encode_channels(options->color_type);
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
        status = apng_encode_image_data(
            options->frames[0].width, options->frames[0].height,
            options->color_type, options->frames[0].pixels,
            options->frames[0].pixels_size, &default_data, &default_size);
    } else {
        status = apng_encode_image_data(
            options->width, options->height, options->color_type,
            options->default_pixels, options->default_pixels_size,
            &default_data, &default_size);
    }
    if (status != QW_STATUS_OK) {
        goto cleanup;
    }
    for (index = 0u; index < options->frame_count; ++index) {
        if (index == 0u && options->default_image_in_animation) {
            continue;
        }
        status = apng_encode_image_data(
            options->frames[index].width, options->frames[index].height,
            options->color_type, options->frames[index].pixels,
            options->frames[index].pixels_size, &frame_data[index],
            &frame_sizes[index]);
        if (status != QW_STATUS_OK) {
            goto cleanup;
        }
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
    ihdr[8] = 8u;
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
    if (options->default_image_in_animation) {
        apng_put_fctl(out, &position, sequence++, &options->frames[0]);
        apng_put_chunk(out, &position, "IDAT", default_data, default_size);
    } else {
        apng_put_chunk(out, &position, "IDAT", default_data, default_size);
    }
    for (index = 0u; index < options->frame_count; ++index) {
        if (index == 0u && options->default_image_in_animation) {
            continue;
        }
        apng_put_fctl(out, &position, sequence++, &options->frames[index]);
        apng_write_fdat_chunks(out, &position, &sequence, frame_data[index],
                               frame_sizes[index],
                               options->max_fdat_payload);
    }
    apng_put_chunk(out, &position, "IEND", NULL, 0u);
    if (position != total) {
        status = QW_STATUS_ERR_INTERNAL;
        goto cleanup;
    }
    *out_size = total;
    status = QW_STATUS_OK;

cleanup:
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
    (void)channels;
    (void)bound;
    return status;
}
