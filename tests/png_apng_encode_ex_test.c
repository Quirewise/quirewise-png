/* Extended APNG writer tests: palette/bit depths, Adam7, filters, split
 * IDAT/fdAT, tRNS, metadata embedding and error paths.  Expected pixels and
 * chunk layouts are derived from the source samples here; the APNG/frame
 * structure is verified through the independent parser tests. */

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

static void init_frame(QwPngApngEncodeFrameEx *frame, uint32_t width,
                       uint32_t height, uint32_t x, uint32_t y,
                       uint16_t delay_num, uint16_t delay_den, uint8_t dispose,
                       uint8_t blend, const uint8_t *pixels,
                       size_t pixels_size, const uint16_t *samples,
                       size_t samples_count)
{
    memset(frame, 0, sizeof(*frame));
    frame->width = width;
    frame->height = height;
    frame->x_offset = x;
    frame->y_offset = y;
    frame->delay_num = delay_num;
    frame->delay_den = delay_den;
    frame->dispose_op = dispose;
    frame->blend_op = blend;
    frame->pixels = pixels;
    frame->pixels_size = pixels_size;
    frame->samples = samples;
    frame->samples_count = samples_count;
}

/* Counts chunks of one type and reports the largest payload. */
static size_t scan_chunks(const uint8_t *png, size_t size, const char type[4],
                          size_t *out_max_payload, int *out_invalid)
{
    size_t position = 8u;
    size_t count = 0u;
    size_t maximum = 0u;
    if (out_invalid != NULL) {
        *out_invalid = 0;
    }
    while (position + 12u <= size) {
        uint32_t length = read_u32be(png + position);
        if ((size_t)length > size - position - 12u) {
            if (out_invalid != NULL) {
                *out_invalid = 1;
            }
            break;
        }
        if (memcmp(png + position + 4u, type, 4u) == 0) {
            count++;
            if ((size_t)length > maximum) {
                maximum = (size_t)length;
            }
        }
        position += 12u + (size_t)length;
    }
    if (out_max_payload != NULL) {
        *out_max_payload = maximum;
    }
    return count;
}

static QwPngApng *open_encoded(const uint8_t *png, size_t size)
{
    QwPngApng *apng = NULL;
    QwStatus status = qwpng_apng_open(png, size, &apng);
    if (status != QW_STATUS_OK || apng == NULL) {
        fprintf(stderr, "FAIL: encoded APNG does not open (status %d)\n",
                (int)status);
        failures++;
        return NULL;
    }
    return apng;
}

static void decode_frame_expect(const QwPngApng *apng, size_t frame_index,
                                uint32_t width, uint32_t height,
                                QwPngPixelFormat format,
                                const uint8_t *expected, size_t expected_size,
                                const char *label)
{
    uint8_t *png = NULL;
    size_t png_size = 0u;
    QwPngImage image;
    QwStatus status = qwpng_apng_frame_png(apng, frame_index, &png, &png_size);
    if (status != QW_STATUS_OK) {
        fprintf(stderr, "FAIL: %s frame_png status %d\n", label, (int)status);
        failures++;
        return;
    }
    memset(&image, 0, sizeof(image));
    status = qwpng_decode(png, png_size, &image);
    if (status != QW_STATUS_OK) {
        fprintf(stderr, "FAIL: %s frame decode status %d\n", label,
                (int)status);
        failures++;
    } else {
        expect_image(&image, width, height, format, expected, expected_size,
                     label);
    }
    qwpng_image_release(&image);
    qwpng_free(png);
}

static void decode_frame16_expect(const QwPngApng *apng, size_t frame_index,
                                  uint32_t width, uint32_t height,
                                  QwPngPixel16Format format,
                                  const uint16_t *expected,
                                  size_t expected_count, const char *label)
{
    uint8_t *png = NULL;
    size_t png_size = 0u;
    QwPngImage16 image;
    QwStatus status = qwpng_apng_frame_png(apng, frame_index, &png, &png_size);
    if (status != QW_STATUS_OK) {
        fprintf(stderr, "FAIL: %s frame_png status %d\n", label, (int)status);
        failures++;
        return;
    }
    memset(&image, 0, sizeof(image));
    status = qwpng_decode16(png, png_size, &image);
    if (status != QW_STATUS_OK) {
        fprintf(stderr, "FAIL: %s decode16 status %d\n", label, (int)status);
        failures++;
    } else if (image.width != width || image.height != height ||
               image.format != format || image.count != expected_count ||
               memcmp(image.samples, expected,
                      expected_count * sizeof(uint16_t)) != 0) {
        fprintf(stderr, "FAIL: %s 16-bit frame pixels\n", label);
        failures++;
    }
    qwpng_image16_release(&image);
    qwpng_free(png);
}

static void test_rgba8_default_in_animation(void)
{
    static const uint8_t pixels[16] = {
        255u, 0u, 0u, 255u, 0u, 255u, 0u, 255u,
        0u, 0u, 255u, 255u, 255u, 255u, 0u, 255u
    };
    static const uint8_t green[4] = {0u, 255u, 0u, 255u};
    QwPngApngEncodeFrameEx frames[2];
    QwPngApngEncodeOptionsEx options;
    uint8_t *out;
    uint8_t *out2;
    size_t bound, size = 0u, size2 = 0u;
    size_t max_payload = 0u;
    int invalid = 0;
    QwPngApng *apng;
    QwPngApngInfo info;
    QwPngApngFrameInfo frame;
    QwPngImage image;
    uint32_t delay = 0u, loops = 0u;
    int has_loop = 0;
    QwStatus status;

    init_frame(&frames[0], 2u, 2u, 0u, 0u, 1u, 10u, 0u, 0u, pixels,
               sizeof(pixels), NULL, 0u);
    init_frame(&frames[1], 1u, 1u, 1u, 1u, 2u, 25u, 1u, 1u, green,
               sizeof(green), NULL, 0u);
    memset(&options, 0, sizeof(options));
    options.struct_size = sizeof(options);
    options.width = 2u;
    options.height = 2u;
    options.loop_count = 5u;
    options.color_type = 6u;
    options.bit_depth = 8u;
    options.filter = QW_PNG_FILTER_ADAPTIVE;
    options.default_image_in_animation = 1u;
    options.frames = frames;
    options.frame_count = 2u;
    options.max_fdat_payload = 4u;
    bound = qwpng_apng_encode_ex_bound(&options);
    CHECK(bound > 0u, "rgba8 bound");
    out = (uint8_t *)malloc(bound);
    out2 = (uint8_t *)malloc(bound);
    CHECK(out != NULL && out2 != NULL, "rgba8 buffers");
    if (out == NULL || out2 == NULL) {
        free(out);
        free(out2);
        return;
    }
    status = qwpng_apng_encode_ex(&options, out, bound, &size);
    CHECK(status == QW_STATUS_OK && size > 0u && size <= bound,
          "rgba8 encode");
    CHECK(qwpng_apng_encode_ex(&options, out2, bound, &size2) ==
              QW_STATUS_OK &&
              size2 == size && memcmp(out, out2, size) == 0,
          "rgba8 deterministic");
    apng = open_encoded(out, size);
    if (apng != NULL) {
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(qwpng_apng_info(apng, &info) == QW_STATUS_OK &&
                  info.width == 2u && info.height == 2u &&
                  info.num_frames == 2u && info.num_plays == 5u &&
                  info.bit_depth == 8u && info.color_type == 6u &&
                  info.interlace == 0u &&
                  info.default_image_in_animation == 1u &&
                  info.has_palette == 0u && info.has_transparency == 0u,
              "rgba8 APNG info");
        memset(&frame, 0, sizeof(frame));
        CHECK(qwpng_apng_frame_info(apng, 0u, &frame) == QW_STATUS_OK &&
                  frame.from_idat == 1u && frame.delay_num == 1u &&
                  frame.delay_den == 10u,
              "rgba8 frame 0 descriptor");
        memset(&frame, 0, sizeof(frame));
        CHECK(qwpng_apng_frame_info(apng, 1u, &frame) == QW_STATUS_OK &&
                  frame.from_idat == 0u && frame.width == 1u &&
                  frame.x_offset == 1u && frame.y_offset == 1u &&
                  frame.data_chunks >= 2u,
              "rgba8 frame 1 split across multiple fdAT chunks");
        CHECK(qwpng_apng_timing(apng, 1u, &delay, &loops, &has_loop) ==
                  QW_STATUS_OK &&
                  delay == 80u && loops == 5u && has_loop == 1,
              "rgba8 frame 1 timing");
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode(out, size, &image) == QW_STATUS_OK,
              "rgba8 default image decodes");
        expect_image(&image, 2u, 2u, QW_PNG_PIXEL_RGBA32, pixels,
                     sizeof(pixels), "rgba8 default image pixels");
        qwpng_image_release(&image);
        decode_frame_expect(apng, 0u, 2u, 2u, QW_PNG_PIXEL_RGBA32, pixels,
                            sizeof(pixels), "rgba8 frame 0");
        decode_frame_expect(apng, 1u, 1u, 1u, QW_PNG_PIXEL_RGBA32, green,
                            sizeof(green), "rgba8 frame 1");
        qwpng_apng_close(apng);
    }
    CHECK(scan_chunks(out, size, "IDAT", &max_payload, &invalid) == 1u &&
              !invalid && max_payload > 0u,
          "rgba8 single IDAT");
    CHECK(scan_chunks(out, size, "fdAT", &max_payload, &invalid) >= 2u &&
              !invalid && max_payload <= 4u + 4u,
          "rgba8 fdAT chunks respect max_fdat_payload");
    free(out);
    free(out2);
}

static void test_indexed_adam7_default_not_in_animation(void)
{
    static const uint8_t palette[18] = {
        0u, 0u, 0u, 255u, 0u, 0u, 0u, 255u, 0u,
        0u, 0u, 255u, 255u, 255u, 0u, 0u, 255u, 255u
    };
    static const uint8_t alpha[4] = {10u, 128u, 255u, 0u};
    uint8_t default_pixels[63];
    uint8_t frame0_pixels[63];
    uint8_t frame1_pixels[20];
    uint8_t default_rgba[63 * 4];
    uint8_t frame0_rgba[63 * 4];
    uint8_t frame1_rgba[20 * 4];
    QwPngApngEncodeFrameEx frames[2];
    QwPngApngEncodeOptionsEx options;
    uint8_t *out;
    size_t bound, size = 0u;
    size_t x, y, maximum = 0u;
    int invalid = 0;
    QwPngApng *apng;
    QwPngApngInfo info;
    QwPngApngFrameInfo frame;
    QwPngImage image;

    for (y = 0u; y < 7u; ++y) {
        for (x = 0u; x < 9u; ++x) {
            size_t pixel = y * 9u + x;
            default_pixels[pixel] = (uint8_t)((x + y * 2u) % 6u);
            frame0_pixels[pixel] = (uint8_t)((x * 2u + y + 1u) % 6u);
            {
                size_t entry = default_pixels[pixel];
                uint8_t *target = default_rgba + pixel * 4u;
                target[0] = palette[entry * 3u];
                target[1] = palette[entry * 3u + 1u];
                target[2] = palette[entry * 3u + 2u];
                target[3] = entry < 4u ? alpha[entry] : 255u;
            }
            {
                size_t entry = frame0_pixels[pixel];
                uint8_t *target = frame0_rgba + pixel * 4u;
                target[0] = palette[entry * 3u];
                target[1] = palette[entry * 3u + 1u];
                target[2] = palette[entry * 3u + 2u];
                target[3] = entry < 4u ? alpha[entry] : 255u;
            }
        }
    }
    for (y = 0u; y < 4u; ++y) {
        for (x = 0u; x < 5u; ++x) {
            size_t pixel = y * 5u + x;
            size_t entry;
            uint8_t *target;
            frame1_pixels[pixel] = (uint8_t)((x * 3u + y * 2u + 2u) % 6u);
            entry = frame1_pixels[pixel];
            target = frame1_rgba + pixel * 4u;
            target[0] = palette[entry * 3u];
            target[1] = palette[entry * 3u + 1u];
            target[2] = palette[entry * 3u + 2u];
            target[3] = entry < 4u ? alpha[entry] : 255u;
        }
    }
    init_frame(&frames[0], 9u, 7u, 0u, 0u, 1u, 8u, 0u, 0u, frame0_pixels,
               sizeof(frame0_pixels), NULL, 0u);
    init_frame(&frames[1], 5u, 4u, 2u, 1u, 7u, 0u, 2u, 1u, frame1_pixels,
               sizeof(frame1_pixels), NULL, 0u);
    memset(&options, 0, sizeof(options));
    options.struct_size = sizeof(options);
    options.width = 9u;
    options.height = 7u;
    options.color_type = 3u;
    options.bit_depth = 4u;
    options.interlace = 1u;
    options.filter = QW_PNG_FILTER_ADAPTIVE;
    options.default_image_in_animation = 0u;
    options.default_pixels = default_pixels;
    options.default_pixels_size = sizeof(default_pixels);
    options.frames = frames;
    options.frame_count = 2u;
    options.palette = palette;
    options.palette_entries = 6u;
    options.palette_alpha = alpha;
    options.palette_alpha_count = 4u;
    options.max_fdat_payload = 5u;
    options.max_idat_payload = 8u;
    bound = qwpng_apng_encode_ex_bound(&options);
    CHECK(bound > 0u, "indexed bound");
    out = (uint8_t *)malloc(bound);
    CHECK(out != NULL, "indexed buffer");
    if (out == NULL) {
        return;
    }
    CHECK(qwpng_apng_encode_ex(&options, out, bound, &size) ==
              QW_STATUS_OK,
          "indexed Adam7 encode");
    apng = open_encoded(out, size);
    if (apng != NULL) {
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(qwpng_apng_info(apng, &info) == QW_STATUS_OK &&
                  info.width == 9u && info.height == 7u &&
                  info.num_frames == 2u && info.bit_depth == 4u &&
                  info.color_type == 3u && info.interlace == 1u &&
                  info.default_image_in_animation == 0u &&
                  info.has_palette == 1u && info.has_transparency == 1u,
              "indexed APNG info");
        memset(&frame, 0, sizeof(frame));
        CHECK(qwpng_apng_frame_info(apng, 0u, &frame) == QW_STATUS_OK &&
                  frame.from_idat == 0u && frame.data_chunks >= 2u,
              "indexed frame 0 fdAT chunks");
        memset(&frame, 0, sizeof(frame));
        CHECK(qwpng_apng_frame_info(apng, 1u, &frame) == QW_STATUS_OK &&
                  frame.from_idat == 0u && frame.width == 5u &&
                  frame.height == 4u && frame.x_offset == 2u &&
                  frame.y_offset == 1u,
              "indexed frame 1 geometry");
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode(out, size, &image) == QW_STATUS_OK,
              "indexed default image decodes");
        expect_image(&image, 9u, 7u, QW_PNG_PIXEL_RGBA32, default_rgba,
                     sizeof(default_rgba), "indexed default pixels");
        qwpng_image_release(&image);
        decode_frame_expect(apng, 0u, 9u, 7u, QW_PNG_PIXEL_RGBA32,
                            frame0_rgba, sizeof(frame0_rgba),
                            "indexed frame 0 Adam7 pixels");
        decode_frame_expect(apng, 1u, 5u, 4u, QW_PNG_PIXEL_RGBA32,
                            frame1_rgba, sizeof(frame1_rgba),
                            "indexed frame 1 Adam7 pixels");
        qwpng_apng_close(apng);
    }
    CHECK(scan_chunks(out, size, "PLTE", &maximum, &invalid) == 1u &&
              !invalid && maximum == 18u,
          "indexed PLTE literal size");
    CHECK(scan_chunks(out, size, "tRNS", &maximum, &invalid) == 1u &&
              !invalid && maximum == 4u,
          "indexed tRNS literal size");
    CHECK(scan_chunks(out, size, "IDAT", &maximum, &invalid) >= 2u &&
              !invalid && maximum <= 8u,
          "indexed IDAT split respects max_idat_payload");
    CHECK(scan_chunks(out, size, "fdAT", &maximum, &invalid) >= 2u &&
              !invalid && maximum <= 5u + 4u,
          "indexed fdAT split respects max_fdat_payload");
    free(out);
}

static void test_gray16_adam7_trns(void)
{
    uint16_t canvas[15];
    uint16_t frame1[4] = {0x1234u, 0x0001u, 0x8000u, 0xFFFFu};
    uint16_t expected0[15 * 4];
    uint16_t expected1[4 * 4];
    QwPngApngEncodeFrameEx frames[2];
    QwPngApngEncodeOptionsEx options;
    uint8_t *out;
    size_t bound, size = 0u;
    size_t i;
    QwPngApng *apng;
    QwPngApngInfo info;
    QwPngImage16 image16;

    for (i = 0u; i < 15u; ++i) {
        size_t x = i % 5u, y = i / 5u;
        canvas[i] = (x == 0u && y == 0u)
                        ? 0x1234u
                        : (uint16_t)(x * 0x1111u + y * 0x2222u + 1u);
    }
    for (i = 0u; i < 15u; ++i) {
        expected0[i * 4u] = canvas[i];
        expected0[i * 4u + 1u] = canvas[i];
        expected0[i * 4u + 2u] = canvas[i];
        expected0[i * 4u + 3u] = canvas[i] == 0x1234u ? 0u : 0xFFFFu;
    }
    for (i = 0u; i < 4u; ++i) {
        expected1[i * 4u] = frame1[i];
        expected1[i * 4u + 1u] = frame1[i];
        expected1[i * 4u + 2u] = frame1[i];
        expected1[i * 4u + 3u] = frame1[i] == 0x1234u ? 0u : 0xFFFFu;
    }
    init_frame(&frames[0], 5u, 3u, 0u, 0u, 1u, 10u, 0u, 0u, NULL, 0u,
               canvas, 15u);
    init_frame(&frames[1], 2u, 2u, 1u, 1u, 3u, 20u, 0u, 1u, NULL, 0u,
               frame1, 4u);
    memset(&options, 0, sizeof(options));
    options.struct_size = sizeof(options);
    options.width = 5u;
    options.height = 3u;
    options.color_type = 0u;
    options.bit_depth = 16u;
    options.interlace = 1u;
    options.filter = QW_PNG_FILTER_ADAPTIVE;
    options.default_image_in_animation = 1u;
    options.frames = frames;
    options.frame_count = 2u;
    options.has_transparency = 1u;
    options.transparent_gray = 0x1234u;
    bound = qwpng_apng_encode_ex_bound(&options);
    CHECK(bound > 0u, "gray16 bound");
    out = (uint8_t *)malloc(bound);
    CHECK(out != NULL, "gray16 buffer");
    if (out == NULL) {
        return;
    }
    CHECK(qwpng_apng_encode_ex(&options, out, bound, &size) ==
              QW_STATUS_OK,
          "gray16 Adam7 tRNS encode");
    apng = open_encoded(out, size);
    if (apng != NULL) {
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(qwpng_apng_info(apng, &info) == QW_STATUS_OK &&
                  info.bit_depth == 16u && info.color_type == 0u &&
                  info.interlace == 1u && info.has_transparency == 1u &&
                  info.default_image_in_animation == 1u,
              "gray16 APNG info");
        memset(&image16, 0, sizeof(image16));
        CHECK(qwpng_decode16(out, size, &image16) == QW_STATUS_OK,
              "gray16 default image decodes");
        CHECK(image16.format == QW_PNG_PIXEL_RGBA64 && image16.count == 60u &&
                  memcmp(image16.samples, expected0,
                         sizeof(expected0)) == 0,
              "gray16 default pixels/tRNS");
        qwpng_image16_release(&image16);
        decode_frame16_expect(apng, 0u, 5u, 3u, QW_PNG_PIXEL_RGBA64,
                              expected0, 60u, "gray16 frame 0 Adam7");
        decode_frame16_expect(apng, 1u, 2u, 2u, QW_PNG_PIXEL_RGBA64,
                              expected1, 16u, "gray16 frame 1 Adam7");
        qwpng_apng_close(apng);
    }
    free(out);
}

static void test_filters_and_multi_idat(void)
{
    uint8_t base_pixels[8];
    uint8_t frame1_pixels[2] = {15u, 0u};
    uint8_t expected0[8];
    uint8_t expected1[2] = {255u, 0u};
    QwPngApngEncodeFrameEx frames[2];
    QwPngApngEncodeOptionsEx options;
    size_t i;
    uint8_t filter;

    for (i = 0u; i < 8u; ++i) {
        base_pixels[i] = (uint8_t)((i * 5u + 3u) % 16u);
        expected0[i] = (uint8_t)(base_pixels[i] * 17u);
    }
    for (filter = 0u; filter <= QW_PNG_FILTER_ADAPTIVE; ++filter) {
        uint8_t *out;
        size_t bound, size = 0u;
        QwPngApng *apng;
        init_frame(&frames[0], 4u, 2u, 0u, 0u, 1u, 10u, 0u, 0u, base_pixels,
                   sizeof(base_pixels), NULL, 0u);
        init_frame(&frames[1], 2u, 1u, 1u, 1u, 2u, 10u, 1u, 1u, frame1_pixels,
                   sizeof(frame1_pixels), NULL, 0u);
        memset(&options, 0, sizeof(options));
        options.struct_size = sizeof(options);
        options.width = 4u;
        options.height = 2u;
        options.color_type = 0u;
        options.bit_depth = 4u;
        options.filter = filter;
        options.default_image_in_animation = 1u;
        options.frames = frames;
        options.frame_count = 2u;
        if (filter == 2u) {
            options.max_idat_payload = 4u;
            options.max_fdat_payload = 3u;
        }
        bound = qwpng_apng_encode_ex_bound(&options);
        out = (uint8_t *)malloc(bound);
        CHECK(bound > 0u && out != NULL, "gray4 filter buffers");
        if (out == NULL) {
            continue;
        }
        CHECK(qwpng_apng_encode_ex(&options, out, bound, &size) ==
                  QW_STATUS_OK,
              "gray4 encode for filter");
        apng = open_encoded(out, size);
        if (apng != NULL) {
            QwPngImage image;
            memset(&image, 0, sizeof(image));
            CHECK(qwpng_decode(out, size, &image) == QW_STATUS_OK,
                  "gray4 default decodes");
            expect_image(&image, 4u, 2u, QW_PNG_PIXEL_GRAY8, expected0,
                         sizeof(expected0), "gray4 default pixels");
            qwpng_image_release(&image);
            decode_frame_expect(apng, 0u, 4u, 2u, QW_PNG_PIXEL_GRAY8,
                                expected0, sizeof(expected0),
                                "gray4 frame 0 pixels");
            decode_frame_expect(apng, 1u, 2u, 1u, QW_PNG_PIXEL_GRAY8,
                                expected1, sizeof(expected1),
                                "gray4 frame 1 pixels");
            qwpng_apng_close(apng);
        }
        if (filter == 2u) {
            size_t maximum = 0u;
            int invalid = 0;
            CHECK(scan_chunks(out, size, "IDAT", &maximum, &invalid) >= 2u &&
                      !invalid && maximum <= 4u,
                  "multi-IDAT split respects max_idat_payload");
            CHECK(scan_chunks(out, size, "fdAT", &maximum, &invalid) >= 2u &&
                      !invalid && maximum <= 3u + 4u,
                  "multi-fdAT split respects max_fdat_payload");
        }
        free(out);
    }
}

static void test_metadata_embedding(void)
{
    static const uint8_t rgb0[12] = {10u, 20u, 30u, 40u, 50u, 60u,
                                     70u, 80u, 90u, 100u, 110u, 120u};
    static const uint8_t rgb1[3] = {1u, 2u, 3u};
    size_t fixture_size = 0u;
    uint8_t *fixture = read_fixture("metadata/valid-rgb8-hdr.png",
                                    &fixture_size);
    QwPngMetadata *meta = NULL;
    QwPngApngEncodeFrameEx frames[2];
    QwPngApngEncodeOptionsEx options;
    uint8_t *out;
    size_t bound, base_bound, size = 0u;
    QwPngApng *apng;
    QwPngImage image;
    QwPngMetadata *parsed = NULL;
    size_t count = 0u;

    CHECK(fixture != NULL, "metadata fixture for APNG embedding");
    if (fixture == NULL) {
        return;
    }
    CHECK(qwpng_meta_open(fixture, fixture_size, &meta) == QW_STATUS_OK &&
              meta != NULL,
          "metadata fixture parses");
    free(fixture);
    if (meta == NULL) {
        return;
    }
    init_frame(&frames[0], 2u, 2u, 0u, 0u, 1u, 10u, 0u, 0u, rgb0,
               sizeof(rgb0), NULL, 0u);
    init_frame(&frames[1], 1u, 1u, 1u, 1u, 1u, 10u, 0u, 1u, rgb1,
               sizeof(rgb1), NULL, 0u);
    memset(&options, 0, sizeof(options));
    options.struct_size = sizeof(options);
    options.width = 2u;
    options.height = 2u;
    options.color_type = 2u;
    options.bit_depth = 8u;
    options.filter = 5u;
    options.default_image_in_animation = 1u;
    options.frames = frames;
    options.frame_count = 2u;
    base_bound = qwpng_apng_encode_ex_bound(&options);
    options.metadata = meta;
    options.metadata_flags = 0u;
    CHECK(qwpng_apng_encode_ex_bound(&options) == 0u,
          "unsafe metadata refused without flag");
    {
        uint8_t probe[64];
        size_t probe_size = 9u;
        CHECK(qwpng_apng_encode_ex(&options, probe, sizeof(probe),
                                    &probe_size) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT &&
                  probe_size == 0u,
              "unsafe metadata encode refused without flag");
    }
    options.metadata_flags = QW_PNG_META_EMBED_COPY_UNSAFE_CHUNKS;
    bound = qwpng_apng_encode_ex_bound(&options);
    CHECK(bound > base_bound, "metadata bound larger than base bound");
    out = (uint8_t *)malloc(bound);
    CHECK(out != NULL, "metadata APNG buffer");
    if (out != NULL) {
        CHECK(qwpng_apng_encode_ex(&options, out, bound, &size) ==
                  QW_STATUS_OK &&
                  size <= bound,
              "metadata embedded APNG encodes");
        apng = open_encoded(out, size);
        if (apng != NULL) {
            memset(&image, 0, sizeof(image));
            CHECK(qwpng_decode(out, size, &image) == QW_STATUS_OK,
                  "metadata APNG default decodes");
            expect_image(&image, 2u, 2u, QW_PNG_PIXEL_RGB24, rgb0,
                         sizeof(rgb0), "metadata APNG default pixels");
            qwpng_image_release(&image);
            decode_frame_expect(apng, 1u, 1u, 1u, QW_PNG_PIXEL_RGB24, rgb1,
                                sizeof(rgb1), "metadata APNG frame 1");
            qwpng_apng_close(apng);
        }
        CHECK(qwpng_meta_open(out, size, &parsed) == QW_STATUS_OK &&
                  parsed != NULL &&
                  qwpng_meta_count(parsed, &count) == QW_STATUS_OK &&
                  count == 17u,
              "metadata embedded in APNG reparses");
        if (parsed != NULL) {
            qwpng_meta_close(parsed);
        }
        free(out);
    }
    qwpng_meta_close(meta);
}

static void test_errors_and_atomicity(void)
{
    uint8_t pixels[8] = {0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u};
    static const uint8_t palette[6] = {1u, 2u, 3u, 4u, 5u, 6u};
    QwPngApngEncodeFrameEx frame;
    QwPngApngEncodeOptionsEx base;
    QwPngApngEncodeOptionsEx options;
    size_t size = 0u;

    init_frame(&frame, 2u, 2u, 0u, 0u, 1u, 10u, 0u, 0u, pixels, 4u, NULL, 0u);
    memset(&base, 0, sizeof(base));
    base.struct_size = sizeof(base);
    base.width = 2u;
    base.height = 2u;
    base.color_type = 0u;
    base.bit_depth = 8u;
    base.default_image_in_animation = 1u;
    base.frames = &frame;
    base.frame_count = 1u;

#define EXPECT_EX_ERROR(opt, expected, label)                                 \
    do {                                                                      \
        uint8_t buffer_[256];                                                 \
        size_t size_ = 55u;                                                   \
        memset(buffer_, 0xAB, sizeof(buffer_));                               \
        if (qwpng_apng_encode_ex((opt), buffer_, sizeof(buffer_), &size_) !=  \
                (expected) ||                                                 \
            size_ != 0u) {                                                    \
            fprintf(stderr, "FAIL: %s (line %d)\n", (label), __LINE__);       \
            failures++;                                                       \
        }                                                                     \
    } while (0)

    CHECK(qwpng_apng_encode_ex_bound(NULL) == 0u, "NULL bound");
    CHECK(qwpng_apng_encode_ex(NULL, pixels, sizeof(pixels), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT &&
              size == 0u,
          "NULL options");
    options = base;
    options.struct_size = 3u;
    CHECK(qwpng_apng_encode_ex_bound(&options) == 0u, "bad struct_size bound");
    EXPECT_EX_ERROR(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                    "bad struct_size");
    options = base;
    options.width = 0u;
    EXPECT_EX_ERROR(&options, QW_STATUS_ERR_INVALID_ARGUMENT, "zero width");
    options = base;
    options.color_type = 2u;
    options.bit_depth = 4u;
    EXPECT_EX_ERROR(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                    "illegal RGB depth");
    options = base;
    options.bit_depth = 3u;
    EXPECT_EX_ERROR(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                    "illegal gray depth");
    options = base;
    options.interlace = 2u;
    EXPECT_EX_ERROR(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                    "illegal interlace");
    options = base;
    options.filter = 6u;
    EXPECT_EX_ERROR(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                    "illegal filter");
    options = base;
    options.default_image_in_animation = 2u;
    EXPECT_EX_ERROR(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                    "illegal default-in-animation flag");
    options = base;
    options.frame_count = 0u;
    EXPECT_EX_ERROR(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                    "zero frames");
    options = base;
    options.frames = NULL;
    EXPECT_EX_ERROR(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                    "NULL frames");
    options = base;
    options.frame_count = QW_PNG_APNG_MAX_FRAMES + 1u;
    CHECK(qwpng_apng_encode_ex_bound(&options) == 0u,
          "too many frames bound 0");
    EXPECT_EX_ERROR(&options, QW_STATUS_ERR_RESOURCE_LIMIT,
                    "too many frames");
    options = base;
    options.frame_count = 1u;
    frame.x_offset = 1u;
    EXPECT_EX_ERROR(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                    "frame 0 must cover canvas");
    frame.x_offset = 0u;
    frame.width = 3u;
    EXPECT_EX_ERROR(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                    "frame outside canvas");
    frame.width = 2u;
    frame.dispose_op = 3u;
    EXPECT_EX_ERROR(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                    "illegal dispose");
    frame.dispose_op = 0u;
    frame.blend_op = 2u;
    EXPECT_EX_ERROR(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                    "illegal blend");
    frame.blend_op = 0u;
    frame.pixels_size = 3u;
    EXPECT_EX_ERROR(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                    "frame pixels_size mismatch");
    frame.pixels_size = 4u;
    {
        uint8_t bad_pixels[4] = {0u, 4u, 1u, 2u};
        QwPngApngEncodeFrameEx bad_frame = frame;
        options = base;
        options.bit_depth = 2u;
        bad_frame.pixels = bad_pixels;
        bad_frame.pixels_size = 4u;
        options.frames = &bad_frame;
        EXPECT_EX_ERROR(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                        "gray2 sample out of range");
    }
    {
        uint8_t bad_indices[4] = {0u, 1u, 4u, 2u};
        QwPngApngEncodeFrameEx bad_frame = frame;
        options = base;
        options.color_type = 3u;
        options.bit_depth = 2u;
        options.palette = palette;
        options.palette_entries = 4u;
        bad_frame.pixels = bad_indices;
        options.frames = &bad_frame;
        EXPECT_EX_ERROR(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                        "palette index out of range");
        options.palette_entries = 5u;
        options.palette = palette;
        CHECK(qwpng_apng_encode_ex_bound(&options) == 0u,
              "palette entries above depth bound 0");
        options.palette_entries = 4u;
        options.palette_alpha = palette;
        options.palette_alpha_count = 5u;
        CHECK(qwpng_apng_encode_ex_bound(&options) == 0u,
              "palette alpha above entries bound 0");
        options.palette_alpha = NULL;
        options.palette_alpha_count = 0u;
        options.has_transparency = 1u;
        CHECK(qwpng_apng_encode_ex_bound(&options) == 0u,
              "tRNS flag on indexed bound 0");
    }
    options = base;
    options.has_transparency = 1u;
    options.color_type = 6u;
    CHECK(qwpng_apng_encode_ex_bound(&options) == 0u,
          "tRNS on RGBA bound 0");
    options = base;
    options.has_transparency = 1u;
    options.bit_depth = 2u;
    options.transparent_gray = 4u;
    CHECK(qwpng_apng_encode_ex_bound(&options) == 0u,
          "tRNS value above max bound 0");
    options = base;
    options.max_fdat_payload = QW_PNG_APNG_MAX_FDAT_PAYLOAD + 1u;
    CHECK(qwpng_apng_encode_ex_bound(&options) == 0u,
          "max_fdat_payload above limit bound 0");
    options = base;
    options.max_idat_payload = UINT32_C(0x80000000);
    CHECK(qwpng_apng_encode_ex_bound(&options) == 0u,
          "max_idat_payload above limit bound 0");
    options = base;
    options.metadata_flags = 1u;
    EXPECT_EX_ERROR(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                    "metadata flags without metadata");
    options = base;
    options.color_type = 0u;
    options.bit_depth = 16u;
    frame.samples = NULL;
    frame.samples_count = 4u;
    EXPECT_EX_ERROR(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                    "16-bit frame without samples");
    frame.samples_count = 3u;
    EXPECT_EX_ERROR(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                    "16-bit frame sample count mismatch");

    /* Total frame pixel ceiling: 51 frames of 5000x4000 exceed 1e9 pixels. */
    {
        QwPngApngEncodeFrameEx many[51];
        size_t i;
        options = base;
        options.width = 5000u;
        options.height = 4000u;
        options.color_type = 0u;
        options.bit_depth = 8u;
        options.default_image_in_animation = 0u;
        options.default_pixels = pixels;
        options.default_pixels_size = 20000000u;
        options.frames = many;
        options.frame_count = 51u;
        memset(many, 0, sizeof(many));
        for (i = 0u; i < 51u; ++i) {
            many[i].width = 5000u;
            many[i].height = 4000u;
            many[i].pixels = pixels;
            many[i].pixels_size = 20000000u;
        }
        CHECK(qwpng_apng_encode_ex_bound(&options) == 0u,
              "total frame pixel ceiling bound 0");
        EXPECT_EX_ERROR(&options, QW_STATUS_ERR_RESOURCE_LIMIT,
                        "total frame pixel ceiling");
    }

    /* Too-small capacity: nothing written, out_size 0. */
    {
        uint8_t *out;
        size_t bound = qwpng_apng_encode_ex_bound(&base);
        uint8_t small[256];
        size_t actual = 0u;
        size_t i;
        CHECK(bound > 0u, "base APNG bound");
        out = (uint8_t *)malloc(bound);
        CHECK(out != NULL, "base APNG buffer");
        if (out != NULL) {
            CHECK(qwpng_apng_encode_ex(&base, out, bound, &actual) ==
                      QW_STATUS_OK &&
                      actual > 0u && actual <= bound,
                  "base APNG encode");
            memset(small, 0xAB, sizeof(small));
            size = 9u;
            if (actual > 0u && actual <= sizeof(small)) {
                CHECK(qwpng_apng_encode_ex(&base, small, actual - 1u, &size) ==
                          QW_STATUS_ERR_RESOURCE_LIMIT &&
                          size == 0u,
                      "too-small capacity rejected");
                for (i = 0u; i < sizeof(small); ++i) {
                    if (small[i] != 0xABu) {
                        CHECK(0, "buffer untouched on capacity failure");
                        break;
                    }
                }
            }
            free(out);
        }
    }
#undef EXPECT_EX_ERROR
}

int main(void)
{
    test_rgba8_default_in_animation();
    test_indexed_adam7_default_not_in_animation();
    test_gray16_adam7_trns();
    test_filters_and_multi_idat();
    test_metadata_embedding();
    test_errors_and_atomicity();
    if (failures != 0) {
        fprintf(stderr, "png extended APNG writer: %d check(s) failed\n",
                failures);
        return 1;
    }
    puts("png extended APNG writer: ok");
    return 0;
}
