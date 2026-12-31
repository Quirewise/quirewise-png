/* APNG frame-level streaming decode.  One selected animation frame is
 * assembled into its standalone frame PNG (compressed bytes only) and decoded
 * region-by-region through the static streaming session engine.  No
 * compositing or frame scheduling happens here.  See quirewise/png/png.h. */

#include "quirewise/png/png.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct PngFrameMemReader {
    const uint8_t *data;
    size_t size;
} PngFrameMemReader;

struct QwPngApngFrameStream {
    QwPngApng *apng;
    uint8_t *frame_png;
    size_t frame_png_size;
    PngFrameMemReader reader;
    QwPngStreamOptions base;
    QwPngStreamSession *session;
    QwPngApngFrameInfo frame;
    QwPngApngInfo apng_info;
};

static QwStatus png_frame_mem_read_at(void *user, uint64_t offset,
                                      uint8_t *dst, size_t size,
                                      size_t *out_read)
{
    PngFrameMemReader *reader = (PngFrameMemReader *)user;
    size_t want;

    *out_read = 0u;
    if (reader == NULL || dst == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (offset > (uint64_t)reader->size) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    want = reader->size - (size_t)offset;
    if (want > size) {
        want = size;
    }
    if (want > 0u) {
        memcpy(dst, reader->data + (size_t)offset, want);
    }
    *out_read = want;
    return QW_STATUS_OK;
}

static void png_frame_stream_free(QwPngApngFrameStream *stream)
{
    if (stream == NULL) {
        return;
    }
    if (stream->session != NULL) {
        qwpng_stream_session_close(stream->session);
    }
    if (stream->frame_png != NULL) {
        qwpng_free(stream->frame_png);
    }
    if (stream->apng != NULL) {
        qwpng_apng_close(stream->apng);
    }
    free(stream);
}

QwStatus qwpng_apng_frame_stream_create(const uint8_t *data, size_t size,
                                        size_t frame_index,
                                        QwPngApngFrameStream **out_stream)
{
    QwPngApng *apng = NULL;
    QwPngApngInfo info;
    QwPngApngFrameStream *stream;
    uint8_t *frame_png = NULL;
    size_t frame_png_size = 0u;
    QwStatus status;

    if (out_stream == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_stream = NULL;
    if (data == NULL || size == 0u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    status = qwpng_apng_open(data, size, &apng);
    if (status != QW_STATUS_OK) {
        return status;
    }
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    status = qwpng_apng_info(apng, &info);
    if (status != QW_STATUS_OK) {
        qwpng_apng_close(apng);
        return status;
    }
    if (frame_index >= (size_t)info.num_frames) {
        qwpng_apng_close(apng);
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    status = qwpng_apng_frame_png(apng, frame_index, &frame_png,
                                  &frame_png_size);
    if (status != QW_STATUS_OK) {
        qwpng_apng_close(apng);
        return status;
    }
    stream = (QwPngApngFrameStream *)calloc(1u, sizeof(*stream));
    if (stream == NULL) {
        qwpng_free(frame_png);
        qwpng_apng_close(apng);
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    stream->apng = apng;
    stream->apng_info = info;
    stream->frame_png = frame_png;
    stream->frame_png_size = frame_png_size;
    stream->reader.data = frame_png;
    stream->reader.size = frame_png_size;
    stream->base.struct_size = sizeof(stream->base);
    stream->base.read_at = png_frame_mem_read_at;
    stream->base.user = &stream->reader;
    stream->base.total_size = frame_png_size;
    status = qwpng_stream_session_create(&stream->base, &stream->session);
    if (status != QW_STATUS_OK) {
        png_frame_stream_free(stream);
        return status;
    }
    stream->frame.struct_size = sizeof(stream->frame);
    status = qwpng_apng_frame_info(apng, frame_index, &stream->frame);
    if (status != QW_STATUS_OK) {
        png_frame_stream_free(stream);
        return status;
    }
    *out_stream = stream;
    return QW_STATUS_OK;
}

void qwpng_apng_frame_stream_close(QwPngApngFrameStream *stream)
{
    png_frame_stream_free(stream);
}

QwStatus qwpng_apng_frame_stream_info(const QwPngApngFrameStream *stream,
                                      QwPngApngFrameInfo *out_frame)
{
    size_t requested;

    if (out_frame == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    requested = out_frame->struct_size;
    memset(out_frame, 0, sizeof(*out_frame));
    if (stream == NULL || (requested != 0u && requested != sizeof(*out_frame))) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_frame = stream->frame;
    out_frame->struct_size = sizeof(*out_frame);
    return QW_STATUS_OK;
}

QwStatus qwpng_apng_frame_stream_timing(const QwPngApngFrameStream *stream,
                                        uint32_t *out_delay_ms,
                                        uint32_t *out_loop_count,
                                        int *out_has_loop)
{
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
    if (stream == NULL || out_delay_ms == NULL || out_loop_count == NULL ||
        out_has_loop == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    denominator = stream->frame.delay_den != 0u
                      ? (uint32_t)stream->frame.delay_den
                      : 100u;
    *out_delay_ms = (uint32_t)((uint64_t)stream->frame.delay_num * 1000u /
                               denominator);
    *out_loop_count = stream->apng_info.num_plays;
    *out_has_loop = 1;
    return QW_STATUS_OK;
}

QwStatus qwpng_apng_frame_stream_decode(QwPngApngFrameStream *stream,
                                        const QwPngStreamOptions *options,
                                        uint8_t *out_rgba, size_t out_size,
                                        QwPngStreamStats *out_stats)
{
    QwPngStreamOptions effective;

    if (out_stats != NULL) {
        memset(out_stats, 0, sizeof(*out_stats));
        out_stats->struct_size = sizeof(*out_stats);
    }
    if (stream == NULL || options == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    effective = *options;
    effective.read_at = png_frame_mem_read_at;
    effective.user = &stream->reader;
    effective.total_size = stream->frame_png_size;
    return qwpng_stream_session_decode(stream->session, &effective, out_rgba,
                                       out_size, out_stats);
}

QwStatus qwpng_apng_decode_frame_region(const uint8_t *data, size_t size,
                                        size_t frame_index,
                                        const QwPngStreamOptions *options,
                                        uint8_t *out_rgba, size_t out_size,
                                        QwPngStreamStats *out_stats)
{
    QwPngApngFrameStream *stream = NULL;
    QwStatus status;

    status = qwpng_apng_frame_stream_create(data, size, frame_index, &stream);
    if (status != QW_STATUS_OK) {
        if (out_stats != NULL) {
            memset(out_stats, 0, sizeof(*out_stats));
            out_stats->struct_size = sizeof(*out_stats);
        }
        return status;
    }
    status = qwpng_apng_frame_stream_decode(stream, options, out_rgba,
                                            out_size, out_stats);
    qwpng_apng_frame_stream_close(stream);
    return status;
}
