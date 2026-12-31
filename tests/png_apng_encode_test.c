/*
 * APNG writer tests.  Outputs are validated by the independent APNG parser
 * and by qwpng_decode; the two-frame RGBA case is also compared with the
 * independently generated fixture tests/data/png/apng/two-frame-rgba.apng.
 */

#include "png_test_support.h"

static uint8_t *read_fixture(const char *relative, size_t *out_size)
{
    const char *directory = getenv("QW_PNG_DATA_DIR");
    char path[1024];
    FILE *file;
    long length;
    uint8_t *data;

    *out_size = 0u;
    if (directory == NULL || directory[0] == '\0') return NULL;
    if (snprintf(path, sizeof(path), "%s/%s", directory, relative) < 0) {
        return NULL;
    }
    file = fopen(path, "rb");
    if (file == NULL) return NULL;
    if (fseek(file, 0L, SEEK_END) != 0) { fclose(file); return NULL; }
    length = ftell(file);
    if (length <= 0 || fseek(file, 0L, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }
    data = (uint8_t *)malloc((size_t)length);
    if (data == NULL) { fclose(file); return NULL; }
    if (fread(data, 1u, (size_t)length, file) != (size_t)length) {
        free(data); fclose(file); return NULL;
    }
    fclose(file);
    *out_size = (size_t)length;
    return data;
}

static void init_frame(QwPngApngEncodeFrame *frame, uint32_t width,
                       uint32_t height, uint32_t x, uint32_t y,
                       const uint8_t *pixels, size_t pixels_size,
                       uint16_t delay_num, uint16_t delay_den,
                       uint8_t dispose_op, uint8_t blend_op)
{
    memset(frame, 0, sizeof(*frame));
    frame->width = width;
    frame->height = height;
    frame->x_offset = x;
    frame->y_offset = y;
    frame->delay_num = delay_num;
    frame->delay_den = delay_den;
    frame->dispose_op = dispose_op;
    frame->blend_op = blend_op;
    frame->pixels = pixels;
    frame->pixels_size = pixels_size;
}

static void init_options(QwPngApngEncodeOptions *options, uint32_t width,
                         uint32_t height, uint32_t loop_count,
                         uint8_t color_type, uint8_t default_in_animation,
                         const QwPngApngEncodeFrame *frames,
                         size_t frame_count)
{
    memset(options, 0, sizeof(*options));
    options->struct_size = sizeof(*options);
    options->width = width;
    options->height = height;
    options->loop_count = loop_count;
    options->color_type = color_type;
    options->bit_depth = 8u;
    options->default_image_in_animation = default_in_animation;
    options->frames = frames;
    options->frame_count = frame_count;
}

static uint8_t *encode_ok(const QwPngApngEncodeOptions *options,
                          size_t *out_size)
{
    size_t bound = qwpng_apng_encode_bound(options);
    uint8_t *out;
    size_t actual = 0u;
    QwStatus status;
    if (bound == 0u) {
        failures++;
        fprintf(stderr, "FAIL: APNG encode bound returned 0\n");
        return NULL;
    }
    out = (uint8_t *)malloc(bound);
    if (out == NULL) {
        failures++;
        return NULL;
    }
    status = qwpng_apng_encode(options, out, bound, &actual);
    CHECK(status == QW_STATUS_OK, "APNG encode succeeds");
    CHECK(actual > 0u && actual <= bound, "APNG encoded size within bound");
    CHECK(qwpng_apng_probe(out, actual) == 1, "encoded APNG probe");
    *out_size = actual;
    return out;
}

static void expect_frame_pixels(const QwPngApng *apng, size_t index,
                                uint32_t width, uint32_t height,
                                QwPngPixelFormat format,
                                const uint8_t *expected, size_t expected_size,
                                const char *label)
{
    uint8_t *png = NULL;
    size_t png_size = 0u;
    QwPngImage image;
    memset(&image, 0, sizeof(image));
    CHECK(qwpng_apng_frame_png(apng, index, &png, &png_size) ==
              QW_STATUS_OK && png != NULL,
          label);
    if (png != NULL) {
        CHECK(qwpng_decode(png, png_size, &image) == QW_STATUS_OK,
              "encoded frame PNG decodes");
        expect_image(&image, width, height, format, expected, expected_size,
                     label);
        qwpng_image_release(&image);
        qwpng_free(png);
    }
}

static void test_two_frame_rgba_and_fixture(void)
{
    static const uint8_t red[16] = {
        255u, 0u, 0u, 255u, 255u, 0u, 0u, 255u,
        255u, 0u, 0u, 255u, 255u, 0u, 0u, 255u
    };
    static const uint8_t green[4] = {0u, 255u, 0u, 255u};
    QwPngApngEncodeFrame frames[2];
    QwPngApngEncodeOptions options;
    uint8_t *out = NULL, *out2 = NULL;
    size_t out_size = 0u, out2_size = 0u;
    QwPngApng *apng = NULL;
    QwPngApngInfo info;
    QwPngApngFrameInfo f0, f1;
    QwPngImage image;
    uint8_t *fixture = NULL;
    size_t fixture_size = 0u;
    QwPngApng *reference = NULL;

    init_frame(&frames[0], 2u, 2u, 0u, 0u, red, sizeof(red), 1u, 10u,
               0u, 0u);
    init_frame(&frames[1], 1u, 1u, 1u, 1u, green, sizeof(green), 3u, 0u,
               1u, 1u);
    init_options(&options, 2u, 2u, 3u, 6u, 1u, frames, 2u);
    out = encode_ok(&options, &out_size);
    out2 = encode_ok(&options, &out2_size);
    CHECK(out != NULL && out2 != NULL && out_size == out2_size &&
              memcmp(out, out2, out_size) == 0,
          "APNG encoding is deterministic");
    CHECK(qwpng_apng_open(out, out_size, &apng) == QW_STATUS_OK &&
              apng != NULL, "encoded APNG opens");
    if (apng != NULL) {
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(qwpng_apng_info(apng, &info) == QW_STATUS_OK &&
                  info.width == 2u && info.height == 2u &&
                  info.num_frames == 2u && info.num_plays == 3u &&
                  info.color_type == 6u && info.bit_depth == 8u &&
                  info.interlace == 0u &&
                  info.default_image_in_animation == 1u,
              "encoded APNG metadata");
        memset(&f0, 0, sizeof(f0));
        f0.struct_size = sizeof(f0);
        CHECK(qwpng_apng_frame_info(apng, 0u, &f0) == QW_STATUS_OK &&
                  f0.from_idat == 1u && f0.delay_num == 1u &&
                  f0.delay_den == 10u && f0.dispose_op == 0u &&
                  f0.blend_op == 0u,
              "encoded frame 0 metadata");
        memset(&f1, 0, sizeof(f1));
        f1.struct_size = sizeof(f1);
        CHECK(qwpng_apng_frame_info(apng, 1u, &f1) == QW_STATUS_OK &&
                  f1.from_idat == 0u && f1.delay_num == 3u &&
                  f1.delay_den == 0u && f1.dispose_op == 1u &&
                  f1.blend_op == 1u && f1.x_offset == 1u &&
                  f1.y_offset == 1u,
              "encoded frame 1 metadata");
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode(out, out_size, &image) == QW_STATUS_OK,
              "static decoder reads encoded default image");
        expect_image(&image, 2u, 2u, QW_PNG_PIXEL_RGBA32, red,
                     sizeof(red), "encoded default image");
        qwpng_image_release(&image);
        expect_frame_pixels(apng, 0u, 2u, 2u, QW_PNG_PIXEL_RGBA32, red,
                            sizeof(red), "encoded frame 0");
        expect_frame_pixels(apng, 1u, 1u, 1u, QW_PNG_PIXEL_RGBA32, green,
                            sizeof(green), "encoded frame 1");
        qwpng_apng_close(apng);
    }
    fixture = read_fixture("apng/two-frame-rgba.apng", &fixture_size);
    CHECK(fixture != NULL, "read independent RGBA APNG fixture");
    if (fixture != NULL) {
        CHECK(qwpng_apng_open(fixture, fixture_size, &reference) ==
                  QW_STATUS_OK && reference != NULL,
              "independent fixture opens");
        if (reference != NULL) {
            QwPngApngInfo ri;
            QwPngApngFrameInfo rf;
            memset(&ri, 0, sizeof(ri));
            ri.struct_size = sizeof(ri);
            CHECK(qwpng_apng_info(reference, &ri) == QW_STATUS_OK &&
                      ri.num_frames == 2u && ri.num_plays == 3u &&
                      ri.default_image_in_animation == 1u,
                  "independent fixture metadata matches encoded policy");
            memset(&rf, 0, sizeof(rf));
            rf.struct_size = sizeof(rf);
            CHECK(qwpng_apng_frame_info(reference, 1u, &rf) ==
                      QW_STATUS_OK && rf.width == 1u && rf.height == 1u &&
                      rf.x_offset == 1u && rf.y_offset == 1u &&
                      rf.delay_num == 3u && rf.delay_den == 0u &&
                      rf.dispose_op == 1u && rf.blend_op == 1u,
                  "independent fixture frame policy matches encoded output");
            expect_frame_pixels(reference, 1u, 1u, 1u,
                                QW_PNG_PIXEL_RGBA32, green,
                                sizeof(green), "fixture frame 1");
            qwpng_apng_close(reference);
        }
        free(fixture);
    }
    free(out);
    free(out2);
}

static void test_default_static_and_colour_types(void)
{
    static const uint8_t blue[16] = {
        0u, 0u, 255u, 255u, 0u, 0u, 255u, 255u,
        0u, 0u, 255u, 255u, 0u, 0u, 255u, 255u
    };
    static const uint8_t red[16] = {
        255u, 0u, 0u, 255u, 255u, 0u, 0u, 255u,
        255u, 0u, 0u, 255u, 255u, 0u, 0u, 255u
    };
    static const uint8_t green[4] = {0u, 255u, 0u, 255u};
    static const uint8_t gray[2] = {10u, 20u};
    static const uint8_t gray_alpha[4] = {10u, 255u, 20u, 128u};
    static const uint8_t rgb[6] = {1u, 2u, 3u, 4u, 5u, 6u};
    static const uint8_t rgba[8] = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u};
    static const uint8_t ga_expected[8] = {
        10u, 10u, 10u, 255u, 20u, 20u, 20u, 128u
    };
    static const struct {
        uint8_t color_type;
        const uint8_t *pixels;
        size_t pixels_size;
        QwPngPixelFormat format;
        const uint8_t *expected;
        size_t expected_size;
    } cases[] = {
        {0u, gray, sizeof(gray), QW_PNG_PIXEL_GRAY8, gray, sizeof(gray)},
        {4u, gray_alpha, sizeof(gray_alpha), QW_PNG_PIXEL_RGBA32,
         ga_expected, sizeof(ga_expected)},
        {2u, rgb, sizeof(rgb), QW_PNG_PIXEL_RGB24, rgb, sizeof(rgb)},
        {6u, rgba, sizeof(rgba), QW_PNG_PIXEL_RGBA32, rgba, sizeof(rgba)}
    };
    QwPngApngEncodeFrame frames[2];
    QwPngApngEncodeOptions options;
    uint8_t *out = NULL;
    size_t out_size = 0u;
    size_t i;

    init_frame(&frames[0], 2u, 2u, 0u, 0u, red, sizeof(red), 1u, 2u,
               0u, 0u);
    init_frame(&frames[1], 1u, 1u, 1u, 1u, green, sizeof(green), 1u, 100u,
               0u, 1u);
    init_options(&options, 2u, 2u, 0u, 6u, 0u, frames, 2u);
    options.default_pixels = blue;
    options.default_pixels_size = sizeof(blue);
    out = encode_ok(&options, &out_size);
    if (out != NULL) {
        QwPngApng *apng = NULL;
        QwPngApngInfo info;
        QwPngImage image;
        CHECK(qwpng_apng_open(out, out_size, &apng) == QW_STATUS_OK &&
                  apng != NULL, "default-static APNG opens");
        if (apng != NULL) {
            memset(&info, 0, sizeof(info));
            info.struct_size = sizeof(info);
            CHECK(qwpng_apng_info(apng, &info) == QW_STATUS_OK &&
                      info.default_image_in_animation == 0u &&
                      info.num_plays == 0u,
                  "default-static APNG metadata");
            memset(&image, 0, sizeof(image));
            CHECK(qwpng_decode(out, out_size, &image) == QW_STATUS_OK,
                  "default-static static decode");
            expect_image(&image, 2u, 2u, QW_PNG_PIXEL_RGBA32, blue,
                         sizeof(blue), "default-static default image");
            qwpng_image_release(&image);
            expect_frame_pixels(apng, 0u, 2u, 2u, QW_PNG_PIXEL_RGBA32,
                                red, sizeof(red), "default-static frame 0");
            expect_frame_pixels(apng, 1u, 1u, 1u, QW_PNG_PIXEL_RGBA32,
                                green, sizeof(green),
                                "default-static frame 1");
            qwpng_apng_close(apng);
        }
        free(out);
    }

    for (i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        init_frame(&frames[0], 2u, 1u, 0u, 0u, cases[i].pixels,
                   cases[i].pixels_size, 1u, 1u, 0u, 0u);
        init_options(&options, 2u, 1u, 1u, cases[i].color_type, 1u,
                     frames, 1u);
        out = encode_ok(&options, &out_size);
        if (out != NULL) {
            QwPngApng *apng = NULL;
            QwPngImage image;
            CHECK(qwpng_apng_open(out, out_size, &apng) == QW_STATUS_OK &&
                      apng != NULL, "colour-type APNG opens");
            if (apng != NULL) {
                memset(&image, 0, sizeof(image));
                CHECK(qwpng_decode(out, out_size, &image) == QW_STATUS_OK,
                      "colour-type static decode");
                expect_image(&image, 2u, 1u, cases[i].format,
                             cases[i].expected, cases[i].expected_size,
                             "colour-type default image");
                qwpng_image_release(&image);
                expect_frame_pixels(apng, 0u, 2u, 1u, cases[i].format,
                                    cases[i].expected,
                                    cases[i].expected_size,
                                    "colour-type frame 0");
                qwpng_apng_close(apng);
            }
            free(out);
        }
    }
}

static void test_encode_errors(void)
{
    static const uint8_t pixels[8] = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u};
    QwPngApngEncodeFrame frames[2];
    QwPngApngEncodeOptions options;
    uint8_t buffer[64];
    size_t size = 99u;
    size_t bound;
    QwStatus status;

    init_frame(&frames[0], 2u, 1u, 0u, 0u, pixels, 8u, 1u, 1u, 0u, 0u);
    init_options(&options, 2u, 1u, 1u, 6u, 1u, frames, 1u);
    bound = qwpng_apng_encode_bound(&options);
    CHECK(bound > 0u, "valid options have a bound");
    CHECK(qwpng_apng_encode(NULL, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT && size == 0u,
          "NULL options rejected");
    CHECK(qwpng_apng_encode(&options, NULL, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT && size == 0u,
          "NULL output rejected");
    CHECK(qwpng_apng_encode(&options, buffer, sizeof(buffer), NULL) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "NULL size output rejected");
    options.struct_size = 1u;
    CHECK(qwpng_apng_encode(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "bad struct_size rejected");
    options.struct_size = sizeof(options);
    options.bit_depth = 16u;
    CHECK(qwpng_apng_encode(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "16-bit encode rejected explicitly");
    options.bit_depth = 8u;
    options.color_type = 3u;
    CHECK(qwpng_apng_encode(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "palette encode rejected explicitly");
    options.color_type = 6u;
    options.frame_count = 0u;
    CHECK(qwpng_apng_encode(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "zero frame count rejected");
    options.frame_count = 1u;
    options.frames = NULL;
    CHECK(qwpng_apng_encode(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "NULL frames rejected");
    options.frames = frames;
    options.width = 0u;
    CHECK(qwpng_apng_encode(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "zero canvas rejected");
    options.width = 2u;
    options.height = 0u;
    CHECK(qwpng_apng_encode(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "zero canvas height rejected");
    options.height = 1u;
    options.max_fdat_payload = QW_PNG_APNG_MAX_FDAT_PAYLOAD + 1u;
    CHECK(qwpng_apng_encode(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "oversized fdAT payload limit rejected");
    options.max_fdat_payload = 0u;
    frames[0].pixels_size = 7u;
    CHECK(qwpng_apng_encode(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "short frame pixels rejected");
    frames[0].pixels_size = 8u;
    frames[0].x_offset = 1u;
    CHECK(qwpng_apng_encode(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "frame outside canvas rejected");
    frames[0].x_offset = 0u;
    frames[0].dispose_op = 3u;
    CHECK(qwpng_apng_encode(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "invalid dispose rejected");
    frames[0].dispose_op = 0u;
    frames[0].blend_op = 2u;
    CHECK(qwpng_apng_encode(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "invalid blend rejected");
    frames[0].blend_op = 0u;
    options.default_image_in_animation = 0u;
    CHECK(qwpng_apng_encode(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "default pixels required when default not in animation");
    options.default_image_in_animation = 1u;
    options.frame_count = QW_PNG_APNG_MAX_FRAMES + 1u;
    CHECK(qwpng_apng_encode(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_RESOURCE_LIMIT,
          "frame count ceiling enforced");
    options.frame_count = 1u;
    memset(buffer, 0xA5, sizeof(buffer));
    status = qwpng_apng_encode(&options, buffer, 1u, &size);
    CHECK(status == QW_STATUS_ERR_RESOURCE_LIMIT && size == 0u,
          "too-small output rejected");
    {
        size_t i;
        int unchanged = 1;
        for (i = 0u; i < sizeof(buffer); i++) {
            if (buffer[i] != 0xA5u) unchanged = 0;
        }
        CHECK(unchanged, "too-small output leaves caller buffer untouched");
    }
    CHECK(qwpng_apng_encode_bound(&options) > 0u,
          "valid options still have a bound");
}

static void test_multi_fdat(void)
{
    static const uint8_t red[16] = {
        255u, 0u, 0u, 255u, 255u, 0u, 0u, 255u,
        255u, 0u, 0u, 255u, 255u, 0u, 0u, 255u
    };
    static const uint8_t green[4] = {0u, 255u, 0u, 255u};
    QwPngApngEncodeFrame frames[2];
    QwPngApngEncodeOptions options;
    uint8_t *out = NULL;
    size_t out_size = 0u;
    QwPngApng *apng = NULL;
    QwPngApngFrameInfo f0, f1;

    init_frame(&frames[0], 2u, 2u, 0u, 0u, red, sizeof(red), 1u, 10u,
               0u, 0u);
    init_frame(&frames[1], 1u, 1u, 1u, 1u, green, sizeof(green), 3u, 0u,
               1u, 1u);
    init_options(&options, 2u, 2u, 3u, 6u, 1u, frames, 2u);
    options.max_fdat_payload = 4u;
    out = encode_ok(&options, &out_size);
    if (out != NULL) {
        CHECK(qwpng_apng_open(out, out_size, &apng) == QW_STATUS_OK &&
                  apng != NULL, "multi-fdAT APNG opens");
        if (apng != NULL) {
            memset(&f0, 0, sizeof(f0));
            f0.struct_size = sizeof(f0);
            CHECK(qwpng_apng_frame_info(apng, 0u, &f0) == QW_STATUS_OK &&
                      f0.from_idat == 1u && f0.data_chunks == 1u,
                  "frame 0 stays one IDAT");
            memset(&f1, 0, sizeof(f1));
            f1.struct_size = sizeof(f1);
            CHECK(qwpng_apng_frame_info(apng, 1u, &f1) == QW_STATUS_OK &&
                      f1.from_idat == 0u && f1.data_chunks > 1u,
                  "frame 1 split across multiple fdAT chunks");
            expect_frame_pixels(apng, 1u, 1u, 1u, QW_PNG_PIXEL_RGBA32,
                                green, sizeof(green), "multi-fdAT frame 1");
            qwpng_apng_close(apng);
        }
        free(out);
    }
}

int main(void)
{
    test_two_frame_rgba_and_fixture();
    test_default_static_and_colour_types();
    test_multi_fdat();
    test_encode_errors();
    if (failures != 0) {
        fprintf(stderr, "png APNG encode test: %d check(s) failed\n",
                failures);
        return 1;
    }
    puts("png APNG encode test: ok");
    return 0;
}
