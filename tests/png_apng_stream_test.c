/* APNG frame-level streaming tests: selected animation frame decoded as a
 * standalone image through the streaming engine, two+ frames, default image
 * participating and not participating, frames split across multiple fdAT
 * chunks, 8-bit/indexed/16-bit sources, region/scaled windows, budgets,
 * cancellation + retry, corruption diagnostics and argument errors.
 *
 * Expected frames come from the independent fixtures (Python stdlib
 * generation, see tests/data/PROVENANCE.md) or the fixture generators'
 * documented pixel values, not from the library. */

#include "png_test_support.h"

static uint8_t *read_fixture(const char *relative, size_t *out_size)
{
    const char *directory = getenv("QW_PNG_DATA_DIR");
    char path[1024];
    FILE *file;
    long length;
    uint8_t *data;

    *out_size = 0u;
    if (directory == NULL || directory[0] == '\0' ||
        snprintf(path, sizeof(path), "%s/%s", directory, relative) < 0) {
        return NULL;
    }
    file = fopen(path, "rb");
    if (file == NULL) {
        return NULL;
    }
    if (fseek(file, 0L, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    length = ftell(file);
    if (length <= 0 || fseek(file, 0L, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }
    data = (uint8_t *)malloc((size_t)length);
    if (data == NULL) {
        fclose(file);
        return NULL;
    }
    if (fread(data, 1u, (size_t)length, file) != (size_t)length) {
        free(data);
        fclose(file);
        return NULL;
    }
    fclose(file);
    *out_size = (size_t)length;
    return data;
}

static int cancel_flag = 0;

static int cancel_callback(void *user)
{
    (void)user;
    return cancel_flag;
}

static QwStatus dummy_read_at(void *user, uint64_t offset, uint8_t *dst,
                              size_t size, size_t *out_read)
{
    (void)user;
    (void)offset;
    (void)dst;
    (void)size;
    if (out_read != NULL) {
        *out_read = 0u;
    }
    return QW_STATUS_ERR_IO;
}

static void decode_options_init(QwPngStreamOptions *o, uint32_t x, uint32_t y,
                                uint32_t width, uint32_t height,
                                uint32_t out_width, uint32_t out_height,
                                uint32_t sampling)
{
    memset(o, 0, sizeof(*o));
    o->struct_size = sizeof(*o);
    o->x = x;
    o->y = y;
    o->width = width;
    o->height = height;
    o->out_width = out_width;
    o->out_height = out_height;
    o->sampling = sampling;
}

static void expect_frame_decode(const QwPngApngFrameStream *stream,
                                const QwPngStreamOptions *options,
                                const uint8_t *expected, size_t expected_size,
                                const char *label)
{
    uint8_t *out = (uint8_t *)malloc(expected_size);
    QwPngStreamStats stats;
    QwStatus status;
    CHECK(out != NULL, "decode buffer");
    if (out == NULL) {
        return;
    }
    memset(out, 0x5A, expected_size);
    memset(&stats, 0x5A, sizeof(stats));
    status = qwpng_apng_frame_stream_decode(
        (QwPngApngFrameStream *)stream, options, out, expected_size, &stats);
    CHECK(status == QW_STATUS_OK, label);
    if (status == QW_STATUS_OK) {
        CHECK(memcmp(out, expected, expected_size) == 0, label);
        CHECK(stats.struct_size == sizeof(stats) &&
                  stats.output_bytes == expected_size,
              "stats filled");
    }
    free(out);
}

static void test_two_frame_default_participating(void)
{
    static const uint8_t red[16] = {
        255u, 0u, 0u, 255u, 255u, 0u, 0u, 255u,
        255u, 0u, 0u, 255u, 255u, 0u, 0u, 255u
    };
    static const uint8_t green[4] = {0u, 255u, 0u, 255u};
    size_t size = 0u;
    uint8_t *data = read_fixture("apng/two-frame-rgba.apng", &size);
    QwPngApngFrameStream *stream = NULL;
    QwPngApngFrameInfo frame;
    QwPngStreamOptions options;
    QwPngStreamStats stats;
    uint32_t delay = 0u, loops = 0u;
    int has_loop = 0;
    QwStatus status;

    CHECK(data != NULL, "two-frame fixture exists");
    if (data == NULL) {
        return;
    }
    /* Frame 0 is the IDAT default image and participates in the animation. */
    CHECK(qwpng_apng_frame_stream_create(data, size, 0u, &stream) ==
                  QW_STATUS_OK &&
              stream != NULL,
          "frame 0 stream create");
    if (stream != NULL) {
        memset(&frame, 0, sizeof(frame));
        frame.struct_size = sizeof(frame);
        CHECK(qwpng_apng_frame_stream_info(stream, &frame) == QW_STATUS_OK,
              "frame 0 info");
        CHECK(frame.width == 2u && frame.height == 2u &&
                  frame.x_offset == 0u && frame.y_offset == 0u &&
                  frame.delay_num == 1u && frame.delay_den == 10u &&
                  frame.dispose_op == 0u && frame.blend_op == 0u &&
                  frame.from_idat == 1u,
              "frame 0 descriptor");
        CHECK(qwpng_apng_frame_stream_timing(stream, &delay, &loops,
                                              &has_loop) == QW_STATUS_OK &&
                  delay == 100u && loops == 3u && has_loop == 1,
              "frame 0 timing");
        decode_options_init(&options, 0u, 0u, 2u, 2u, 2u, 2u, 1u);
        /* Caller read_at/user/total_size are ignored and replaced. */
        options.read_at = dummy_read_at;
        options.user = (void *)&options;
        options.total_size = 12345u;
        expect_frame_decode(stream, &options, red, sizeof(red),
                            "frame 0 default image pixels");
        qwpng_apng_frame_stream_close(stream);
        stream = NULL;
    }
    /* Frame 1 comes from fdAT split across two chunks, 1x1 green at (1,1). */
    CHECK(qwpng_apng_frame_stream_create(data, size, 1u, &stream) ==
                  QW_STATUS_OK &&
              stream != NULL,
          "frame 1 stream create");
    if (stream != NULL) {
        memset(&frame, 0, sizeof(frame));
        CHECK(qwpng_apng_frame_stream_info(stream, &frame) == QW_STATUS_OK &&
                  frame.width == 1u && frame.height == 1u &&
                  frame.x_offset == 1u && frame.y_offset == 1u &&
                  frame.delay_num == 3u && frame.delay_den == 0u &&
                  frame.dispose_op == 1u && frame.blend_op == 1u &&
                  frame.from_idat == 0u,
              "frame 1 descriptor");
        CHECK(qwpng_apng_frame_stream_timing(stream, &delay, &loops,
                                              &has_loop) == QW_STATUS_OK &&
                  delay == 30u && loops == 3u && has_loop == 1,
              "frame 1 timing (denominator 0 -> 100)");
        decode_options_init(&options, 0u, 0u, 1u, 1u, 1u, 1u, 1u);
        expect_frame_decode(stream, &options, green, sizeof(green),
                            "frame 1 fdAT pixels");
        {
            uint8_t repeated[4];
            memset(&stats, 0x5A, sizeof(stats));
            CHECK(qwpng_apng_frame_stream_decode(stream, &options,
                                                  repeated,
                                                  sizeof(repeated),
                                                  &stats) == QW_STATUS_OK &&
                      memcmp(repeated, green, sizeof(green)) == 0,
                  "repeat decode on same frame stream");
        }
        qwpng_apng_frame_stream_close(stream);
        stream = NULL;
    }
    /* Out-of-range frame index. */
    CHECK(qwpng_apng_frame_stream_create(data, size, 2u, &stream) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT &&
              stream == NULL,
          "frame index out of range rejected");
    /* Stateless convenience wrapper + stats zeroing on invalid frame. */
    {
        uint8_t out[16];
        memset(out, 0x5A, sizeof(out));
        memset(&stats, 0x5A, sizeof(stats));
        decode_options_init(&options, 0u, 0u, 2u, 2u, 2u, 2u, 1u);
        CHECK(qwpng_apng_decode_frame_region(data, size, 1u, &options, out,
                                              sizeof(out), &stats) !=
                  QW_STATUS_OK,
              "stateless wrapper window mismatch fails");
        memset(out, 0x5A, sizeof(out));
        memset(&stats, 0x5A, sizeof(stats));
        CHECK(qwpng_apng_decode_frame_region(data, size, 0u, &options, out,
                                              sizeof(out), &stats) ==
                  QW_STATUS_OK,
              "stateless wrapper frame 0 decode");
        CHECK(memcmp(out, red, sizeof(red)) == 0,
              "stateless wrapper frame 0 pixels");
        memset(&stats, 0x5A, sizeof(stats));
        CHECK(qwpng_apng_decode_frame_region(data, size, 9u, &options, out,
                                              sizeof(out), &stats) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "stateless wrapper invalid frame");
        CHECK(stats.struct_size == sizeof(stats) && stats.output_bytes == 0u,
              "stateless wrapper zeroes stats on create failure");
    }
    free(data);
}

static void test_default_not_participating_indexed(void)
{
    static const uint8_t frame0[8] = {255u, 0u, 0u, 0u, 0u, 255u, 0u, 128u};
    static const uint8_t frame1[4] = {0u, 255u, 0u, 128u};
    size_t size = 0u;
    uint8_t *data = read_fixture("apng/default-static-indexed.apng", &size);
    QwPngApngFrameStream *stream = NULL;
    QwPngApngFrameInfo frame;
    QwPngStreamOptions options;
    uint32_t delay = 0u, loops = 99u;
    int has_loop = 0;

    CHECK(data != NULL, "default-static-indexed fixture exists");
    if (data == NULL) {
        return;
    }
    CHECK(qwpng_apng_frame_stream_create(data, size, 0u, &stream) ==
                  QW_STATUS_OK &&
              stream != NULL,
          "indexed frame 0 stream create");
    if (stream != NULL) {
        memset(&frame, 0, sizeof(frame));
        CHECK(qwpng_apng_frame_stream_info(stream, &frame) == QW_STATUS_OK &&
                  frame.width == 2u && frame.height == 1u &&
                  frame.from_idat == 0u && frame.delay_num == 1u &&
                  frame.delay_den == 2u && frame.dispose_op == 0u &&
                  frame.blend_op == 0u,
              "indexed frame 0 comes from fdAT, not the default IDAT");
        CHECK(qwpng_apng_frame_stream_timing(stream, &delay, &loops,
                                              &has_loop) == QW_STATUS_OK &&
                  delay == 500u && loops == 0u && has_loop == 1,
              "indexed frame 0 timing / infinite loop");
        decode_options_init(&options, 0u, 0u, 2u, 1u, 2u, 1u, 1u);
        expect_frame_decode(stream, &options, frame0, sizeof(frame0),
                            "indexed frame 0 palette/tRNS pixels");
        qwpng_apng_frame_stream_close(stream);
        stream = NULL;
    }
    CHECK(qwpng_apng_frame_stream_create(data, size, 1u, &stream) ==
                  QW_STATUS_OK &&
              stream != NULL,
          "indexed frame 1 stream create");
    if (stream != NULL) {
        memset(&frame, 0, sizeof(frame));
        CHECK(qwpng_apng_frame_stream_info(stream, &frame) == QW_STATUS_OK &&
                  frame.width == 1u && frame.height == 1u &&
                  frame.x_offset == 1u && frame.y_offset == 0u &&
                  frame.from_idat == 0u && frame.delay_num == 1u &&
                  frame.delay_den == 100u && frame.blend_op == 1u,
              "indexed frame 1 descriptor");
        decode_options_init(&options, 0u, 0u, 1u, 1u, 1u, 1u, 1u);
        expect_frame_decode(stream, &options, frame1, sizeof(frame1),
                            "indexed frame 1 palette/tRNS pixels");
        qwpng_apng_frame_stream_close(stream);
        stream = NULL;
    }
    free(data);
}

static void test_three_frame_multi_fdat(void)
{
    static const uint8_t frame0[48] = {
        255u, 0u, 0u, 255u, 0u, 255u, 0u, 255u, 0u, 0u, 255u, 255u,
        255u, 255u, 0u, 255u,
        0u, 255u, 255u, 255u, 255u, 0u, 255u, 255u, 128u, 128u, 128u, 255u,
        10u, 20u, 30u, 255u,
        1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u, 16u
    };
    static const uint8_t frame1[16] = {
        100u, 150u, 200u, 128u, 50u, 60u, 70u, 255u,
        200u, 100u, 50u, 0u, 255u, 255u, 255u, 1u
    };
    static const uint8_t frame2[4] = {9u, 8u, 7u, 6u};
    static const uint8_t region[16] = {
        255u, 0u, 255u, 255u, 128u, 128u, 128u, 255u,
        5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u
    };
    static const uint8_t scaled[16] = {
        0u, 255u, 0u, 255u, 255u, 255u, 0u, 255u,
        5u, 6u, 7u, 8u, 13u, 14u, 15u, 16u
    };
    static const struct {
        size_t index;
        uint32_t width, height, x, y;
        uint16_t delay_num, delay_den;
        uint8_t dispose, blend;
        uint32_t delay_ms;
        const uint8_t *expected;
        size_t expected_size;
    } frames[] = {
        {0u, 4u, 3u, 0u, 0u, 1u, 10u, 0u, 0u, 100u, frame0, 48u},
        {1u, 2u, 2u, 2u, 1u, 2u, 0u, 1u, 1u, 20u, frame1, 16u},
        {2u, 1u, 1u, 0u, 0u, 3u, 20u, 2u, 0u, 150u, frame2, 4u}
    };
    size_t size = 0u;
    uint8_t *data = read_fixture("apng/three-frame-fdat.apng", &size);
    size_t item;

    CHECK(data != NULL, "three-frame fixture exists");
    if (data == NULL) {
        return;
    }
    for (item = 0u; item < sizeof(frames) / sizeof(frames[0]); ++item) {
        QwPngApngFrameStream *stream = NULL;
        QwPngApngFrameInfo frame;
        QwPngStreamOptions options;
        QwPngStreamStats stats;
        uint32_t delay = 0u, loops = 0u;
        int has_loop = 0;
        char label[64];

        snprintf(label, sizeof(label), "three-frame item %u",
                 (unsigned)item);
        CHECK(qwpng_apng_frame_stream_create(data, size, frames[item].index,
                                              &stream) == QW_STATUS_OK &&
                  stream != NULL,
              label);
        if (stream == NULL) {
            continue;
        }
        memset(&frame, 0, sizeof(frame));
        CHECK(qwpng_apng_frame_stream_info(stream, &frame) == QW_STATUS_OK &&
                  frame.width == frames[item].width &&
                  frame.height == frames[item].height &&
                  frame.x_offset == frames[item].x &&
                  frame.y_offset == frames[item].y &&
                  frame.delay_num == frames[item].delay_num &&
                  frame.delay_den == frames[item].delay_den &&
                  frame.dispose_op == frames[item].dispose &&
                  frame.blend_op == frames[item].blend &&
                  frame.from_idat == 0u,
              "three-frame descriptor (fdAT only)");
        CHECK(qwpng_apng_frame_stream_timing(stream, &delay, &loops,
                                              &has_loop) == QW_STATUS_OK &&
                  delay == frames[item].delay_ms && loops == 2u &&
                  has_loop == 1,
              "three-frame timing");
        decode_options_init(&options, 0u, 0u, frames[item].width,
                            frames[item].height, frames[item].width,
                            frames[item].height, 1u);
        memset(&stats, 0, sizeof(stats));
        {
            uint8_t *out = (uint8_t *)malloc(frames[item].expected_size);
            CHECK(out != NULL, "three-frame out buffer");
            if (out != NULL) {
                CHECK(qwpng_apng_frame_stream_decode(stream, &options, out,
                                                      frames[item].expected_size,
                                                      &stats) ==
                              QW_STATUS_OK &&
                          memcmp(out, frames[item].expected,
                                 frames[item].expected_size) == 0,
                      "three-frame pixels from split fdAT");
                CHECK(stats.source_width == frames[item].width &&
                          stats.source_height == frames[item].height &&
                          stats.output_pixels ==
                              (uint64_t)frames[item].width *
                                  frames[item].height &&
                          stats.output_bytes == frames[item].expected_size,
                      "three-frame stats use frame geometry");
                free(out);
            }
        }
        qwpng_apng_frame_stream_close(stream);
    }

    /* Region window inside the first 4x3 frame. */
    {
        QwPngApngFrameStream *stream = NULL;
        QwPngStreamOptions options;
        CHECK(qwpng_apng_frame_stream_create(data, size, 0u, &stream) ==
                  QW_STATUS_OK &&
                  stream != NULL,
              "three-frame frame 0 for region");
        if (stream != NULL) {
            decode_options_init(&options, 1u, 1u, 2u, 2u, 2u, 2u, 1u);
            expect_frame_decode(stream, &options, region, sizeof(region),
                                "frame 0 region window");
            /* Scaled sampling 2: source 4x3 at 1/2 -> 2x2, nearest mapping. */
            decode_options_init(&options, 0u, 0u, 4u, 3u, 2u, 2u, 2u);
            options.scale_num = 1u;
            options.scale_den = 2u;
            options.scale_origin_x = 0;
            options.scale_origin_y = 0;
            expect_frame_decode(stream, &options, scaled, sizeof(scaled),
                                "frame 0 scaled sampling");
            /* Budgets. */
            {
                uint8_t out[48];
                QwPngStreamStats stats;
                decode_options_init(&options, 0u, 0u, 4u, 3u, 4u, 3u, 1u);
                options.max_working_bytes = 1u;
                memset(out, 0, sizeof(out));
                CHECK(qwpng_apng_frame_stream_decode(
                          stream, &options, out, sizeof(out), &stats) ==
                          QW_STATUS_ERR_RESOURCE_LIMIT,
                      "working budget rejected");
                options.max_working_bytes = 0u;
                options.max_output_bytes = 47u;
                CHECK(qwpng_apng_frame_stream_decode(
                          stream, &options, out, sizeof(out), &stats) ==
                          QW_STATUS_ERR_RESOURCE_LIMIT,
                      "output budget rejected");
                options.max_output_bytes = 48u;
                CHECK(qwpng_apng_frame_stream_decode(
                          stream, &options, out, sizeof(out), &stats) ==
                          QW_STATUS_OK &&
                          memcmp(out, frame0, sizeof(frame0)) == 0,
                      "exact output budget accepted");
                options.max_output_bytes = 0u;
            }
            /* Cancel, then retry the same stream successfully. */
            {
                uint8_t out[48];
                QwPngStreamStats stats;
                decode_options_init(&options, 0u, 0u, 4u, 3u, 4u, 3u, 1u);
                options.cancel = cancel_callback;
                options.cancel_user = NULL;
                cancel_flag = 1;
                memset(out, 0x5A, sizeof(out));
                CHECK(qwpng_apng_frame_stream_decode(
                          stream, &options, out, sizeof(out), &stats) ==
                          QW_STATUS_ERR_CANCELLED,
                      "cancel observed on frame stream");
                cancel_flag = 0;
                CHECK(qwpng_apng_frame_stream_decode(
                          stream, &options, out, sizeof(out), &stats) ==
                          QW_STATUS_OK &&
                          memcmp(out, frame0, sizeof(frame0)) == 0,
                      "retry after cancel on same frame stream");
                cancel_flag = 0;
            }
            qwpng_apng_frame_stream_close(stream);
        }
    }
    free(data);
}

static void test_sixteen_bit_frames(void)
{
    static const uint8_t red[16] = {
        255u, 0u, 0u, 255u, 255u, 0u, 0u, 255u,
        255u, 0u, 0u, 255u, 255u, 0u, 0u, 255u
    };
    static const uint8_t green[4] = {0u, 255u, 0u, 255u};
    size_t size = 0u;
    uint8_t *data = read_fixture("native16/apng-two-frame-rgba16.apng", &size);
    QwPngApngFrameStream *stream = NULL;
    QwPngApngFrameInfo frame;
    QwPngStreamOptions options;

    CHECK(data != NULL, "16-bit APNG fixture exists");
    if (data == NULL) {
        return;
    }
    CHECK(qwpng_apng_frame_stream_create(data, size, 0u, &stream) ==
                  QW_STATUS_OK &&
              stream != NULL,
          "16-bit frame 0 stream create");
    if (stream != NULL) {
        memset(&frame, 0, sizeof(frame));
        CHECK(qwpng_apng_frame_stream_info(stream, &frame) == QW_STATUS_OK &&
                  frame.width == 2u && frame.height == 2u &&
                  frame.from_idat == 1u,
              "16-bit frame 0 descriptor");
        decode_options_init(&options, 0u, 0u, 2u, 2u, 2u, 2u, 1u);
        expect_frame_decode(stream, &options, red, sizeof(red),
                            "16-bit frame 0 rounded to RGBA8");
        qwpng_apng_frame_stream_close(stream);
        stream = NULL;
    }
    CHECK(qwpng_apng_frame_stream_create(data, size, 1u, &stream) ==
                  QW_STATUS_OK &&
              stream != NULL,
          "16-bit frame 1 stream create");
    if (stream != NULL) {
        memset(&frame, 0, sizeof(frame));
        CHECK(qwpng_apng_frame_stream_info(stream, &frame) == QW_STATUS_OK &&
                  frame.width == 1u && frame.height == 1u &&
                  frame.from_idat == 0u,
              "16-bit frame 1 descriptor");
        decode_options_init(&options, 0u, 0u, 1u, 1u, 1u, 1u, 1u);
        expect_frame_decode(stream, &options, green, sizeof(green),
                            "16-bit frame 1 rounded to RGBA8");
        qwpng_apng_frame_stream_close(stream);
        stream = NULL;
    }
    free(data);
}

static uint8_t *find_chunk_bytes(uint8_t *data, size_t size,
                                 const char type[4], size_t *out_length)
{
    size_t position = 8u;
    while (position + 12u <= size) {
        uint32_t length = read_u32be(data + position);
        if ((size_t)length > size - position - 12u) {
            return NULL;
        }
        if (memcmp(data + position + 4u, type, 4u) == 0) {
            if (out_length != NULL) {
                *out_length = (size_t)length;
            }
            return data + position + 4u;
        }
        position += 12u + (size_t)length;
    }
    return NULL;
}

static void expect_create_status(const uint8_t *data, size_t size,
                                 size_t index, QwStatus expected,
                                 const char *label)
{
    QwPngApngFrameStream *stream = (QwPngApngFrameStream *)0x1;
    QwStatus status = qwpng_apng_frame_stream_create(data, size, index,
                                                     &stream);
    if (status != expected || stream != NULL) {
        fprintf(stderr, "FAIL: %s expected %d got %d (stream=%p)\n", label,
                (int)expected, (int)status, (void *)stream);
        failures++;
    }
}

static void test_errors_and_corruption(void)
{
    size_t size = 0u;
    uint8_t *data = read_fixture("apng/two-frame-rgba.apng", &size);
    uint8_t *copy;
    QwPngApngFrameStream *stream = NULL;
    QwPngApngFrameInfo frame;
    QwPngStreamOptions options;
    QwPngStreamStats stats;
    uint32_t delay = 0u, loops = 0u;
    int has_loop = 0;
    size_t position = 0u, length = 0u;

    CHECK(data != NULL, "two-frame fixture for corruption tests");
    if (data == NULL) {
        return;
    }
    /* Argument errors. */
    expect_create_status(NULL, size, 0u, QW_STATUS_ERR_INVALID_ARGUMENT,
                         "NULL data");
    expect_create_status(data, 0u, 0u, QW_STATUS_ERR_INVALID_ARGUMENT,
                         "zero size");
    CHECK(qwpng_apng_frame_stream_create(data, size, 0u, NULL) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "NULL out_stream");
    {
        size_t sample_size = 0u;
        uint8_t *sample = read_fixture("sample.png", &sample_size);
        CHECK(sample != NULL, "static sample exists");
        if (sample != NULL) {
            expect_create_status(sample, sample_size, 0u,
                                 QW_STATUS_ERR_UNSUPPORTED,
                                 "static PNG is not an APNG");
            free(sample);
        }
    }

    /* Corrupt the first fdAT payload (CRC mismatch) and its CRC. */
    copy = (uint8_t *)malloc(size);
    CHECK(copy != NULL, "corruption copy");
    if (copy != NULL) {
        uint8_t *type;
        memcpy(copy, data, size);
        type = find_chunk_bytes(copy, size, "fdAT", &length);
        CHECK(type != NULL, "fdAT present");
        if (type != NULL) {
            position = (size_t)(type - copy);
            copy[position + 4u + 8u] ^= 0x01u;
            expect_create_status(copy, size, 0u, QW_STATUS_ERR_FORMAT,
                                 "bad fdAT payload CRC rejected");
        }
        memcpy(copy, data, size);
        type = find_chunk_bytes(copy, size, "fdAT", &length);
        if (type != NULL) {
            position = (size_t)(type - copy);
            copy[position + 4u + length + 3u] ^= 0x5Au;
            expect_create_status(copy, size, 0u, QW_STATUS_ERR_FORMAT,
                                 "bad fdAT CRC rejected");
        }
        /* Corrupt the IDAT default-image payload (still a valid APNG
         * structure; frame 0's assembled frame data must fail). */
        memcpy(copy, data, size);
        type = find_chunk_bytes(copy, size, "IDAT", &length);
        if (type != NULL) {
            position = (size_t)(type - copy);
            copy[position + 4u + 4u] ^= 0x3Cu;
            expect_create_status(copy, size, 0u, QW_STATUS_ERR_FORMAT,
                                 "bad IDAT payload CRC rejected");
        }
        /* Truncated stream. */
        memcpy(copy, data, size);
        expect_create_status(copy, size - 4u, 0u, QW_STATUS_ERR_FORMAT,
                             "truncated APNG rejected");
        free(copy);
    }

    /* Decode argument errors and stats zeroing. */
    CHECK(qwpng_apng_frame_stream_create(data, size, 0u, &stream) ==
                  QW_STATUS_OK &&
              stream != NULL,
          "stream for error tests");
    if (stream != NULL) {
        uint8_t out[16];
        memset(out, 0, sizeof(out));
        decode_options_init(&options, 0u, 0u, 2u, 2u, 2u, 2u, 1u);
        memset(&stats, 0x5A, sizeof(stats));
        CHECK(qwpng_apng_frame_stream_decode(NULL, &options, out,
                                              sizeof(out), &stats) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "NULL stream decode");
        CHECK(stats.struct_size == sizeof(stats) && stats.output_bytes == 0u,
              "NULL stream zeroes stats");
        memset(&stats, 0x5A, sizeof(stats));
        CHECK(qwpng_apng_frame_stream_decode(stream, NULL, out,
                                              sizeof(out), &stats) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT &&
                  stats.struct_size == sizeof(stats),
              "NULL options decode");
        memset(&stats, 0x5A, sizeof(stats));
        CHECK(qwpng_apng_frame_stream_decode(stream, &options, NULL,
                                              sizeof(out), &stats) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT &&
                  stats.struct_size == sizeof(stats),
              "NULL output decode");
        options.struct_size = 1u;
        CHECK(qwpng_apng_frame_stream_decode(stream, &options, out,
                                              sizeof(out), &stats) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "bad options struct_size");
        decode_options_init(&options, 0u, 0u, 2u, 2u, 2u, 2u, 1u);
        CHECK(qwpng_apng_frame_stream_decode(stream, &options, out, 15u,
                                              &stats) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "out_size mismatch");
        decode_options_init(&options, 2u, 0u, 1u, 1u, 1u, 1u, 1u);
        CHECK(qwpng_apng_frame_stream_decode(stream, &options, out,
                                              sizeof(out), &stats) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "region outside frame rejected");
        decode_options_init(&options, 0u, 0u, 2u, 2u, 2u, 2u, 1u);
        options.flags = 1u;
        CHECK(qwpng_apng_frame_stream_decode(stream, &options, out,
                                              sizeof(out), &stats) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "non-zero options flags rejected");
        /* Info/timing argument errors. */
        memset(&frame, 0, sizeof(frame));
        frame.struct_size = 3u;
        CHECK(qwpng_apng_frame_stream_info(stream, &frame) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT &&
                  frame.struct_size == 0u,
              "info bad struct_size zeroed");
        CHECK(qwpng_apng_frame_stream_info(stream, NULL) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "info NULL output");
        CHECK(qwpng_apng_frame_stream_info(NULL, &frame) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "info NULL stream");
        delay = 99u;
        loops = 99u;
        has_loop = 9;
        CHECK(qwpng_apng_frame_stream_timing(stream, NULL, &loops,
                                              &has_loop) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT &&
                  loops == 0u && has_loop == 0,
              "timing NULL output zeroes others");
        CHECK(qwpng_apng_frame_stream_timing(NULL, &delay, &loops,
                                              &has_loop) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT &&
                  delay == 0u && loops == 0u && has_loop == 0,
              "timing NULL stream zeroes outputs");
        qwpng_apng_frame_stream_close(stream);
        stream = NULL;
    }
    qwpng_apng_frame_stream_close(NULL);
    free(data);
}

int main(void)
{
    test_two_frame_default_participating();
    test_default_not_participating_indexed();
    test_three_frame_multi_fdat();
    test_sixteen_bit_frames();
    test_errors_and_corruption();
    if (failures != 0) {
        fprintf(stderr, "png APNG frame stream: %d check(s) failed\n",
                failures);
        return 1;
    }
    puts("png APNG frame stream: ok");
    return 0;
}
