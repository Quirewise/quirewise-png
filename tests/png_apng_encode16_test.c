/*
 * Native 16-bit APNG writer tests: parser/decode16 readback, default-image
 * participation, timing/dispose/blend, all four 16-bit colour types, an
 * independent 16-bit APNG fixture, determinism and error/capacity paths.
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

static void init_frame16(QwPngApngEncode16Frame *frame, uint32_t width,
                         uint32_t height, uint32_t x, uint32_t y,
                         const uint16_t *samples, size_t samples_count,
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
    frame->samples = samples;
    frame->samples_count = samples_count;
}

static void init_options16(QwPngApngEncode16Options *options, uint32_t width,
                           uint32_t height, uint32_t loop_count,
                           uint8_t color_type, uint8_t default_in_animation,
                           const QwPngApngEncode16Frame *frames,
                           size_t frame_count)
{
    memset(options, 0, sizeof(*options));
    options->struct_size = sizeof(*options);
    options->width = width;
    options->height = height;
    options->loop_count = loop_count;
    options->color_type = color_type;
    options->default_image_in_animation = default_in_animation;
    options->frames = frames;
    options->frame_count = frame_count;
}

static uint8_t *encode16_ok(const QwPngApngEncode16Options *options,
                            size_t *out_size)
{
    size_t bound = qwpng_apng_encode16_bound(options);
    uint8_t *out;
    size_t actual = 0u;
    QwStatus status;
    if (bound == 0u) {
        failures++;
        fprintf(stderr, "FAIL: APNG encode16 bound returned 0\n");
        return NULL;
    }
    out = (uint8_t *)malloc(bound);
    if (out == NULL) { failures++; return NULL; }
    status = qwpng_apng_encode16(options, out, bound, &actual);
    CHECK(status == QW_STATUS_OK, "APNG encode16 succeeds");
    CHECK(actual > 0u && actual <= bound, "APNG encode16 size within bound");
    CHECK(qwpng_apng_probe(out, actual) == 1, "encoded 16-bit APNG probe");
    *out_size = actual;
    return out;
}

static void expect_frame16(const QwPngApng *apng, size_t index,
                           uint32_t width, uint32_t height,
                           QwPngPixel16Format format,
                           const uint16_t *expected, size_t expected_count,
                           const char *label)
{
    uint8_t *png = NULL;
    size_t png_size = 0u;
    QwPngImage16 image;
    memset(&image, 0, sizeof(image));
    CHECK(qwpng_apng_frame_png(apng, index, &png, &png_size) ==
              QW_STATUS_OK && png != NULL, label);
    if (png != NULL) {
        CHECK(qwpng_decode16(png, png_size, &image) == QW_STATUS_OK,
              "16-bit APNG frame decodes");
        CHECK(image.width == width && image.height == height &&
                  image.format == format &&
                  image.count == expected_count &&
                  image.samples != NULL &&
                  memcmp(image.samples, expected,
                         expected_count * sizeof(uint16_t)) == 0,
              label);
        qwpng_image16_release(&image);
        qwpng_free(png);
    }
}

static void test_two_frame_rgba16_and_fixture(void)
{
    static const uint16_t red[16] = {
        0xFFFFu, 0u, 0u, 0xFFFFu, 0xFFFFu, 0u, 0u, 0xFFFFu,
        0xFFFFu, 0u, 0u, 0xFFFFu, 0xFFFFu, 0u, 0u, 0xFFFFu
    };
    static const uint16_t green[4] = {0u, 0xFFFFu, 0u, 0xFFFFu};
    QwPngApngEncode16Frame frames[2];
    QwPngApngEncode16Options options;
    uint8_t *out = NULL, *out2 = NULL;
    size_t out_size = 0u, out2_size = 0u;
    QwPngApng *apng = NULL;
    QwPngApngInfo info;
    QwPngApngFrameInfo f0, f1;
    QwPngImage16 image;
    uint8_t *fixture = NULL;
    size_t fixture_size = 0u;

    init_frame16(&frames[0], 2u, 2u, 0u, 0u, red, 16u, 1u, 10u, 0u, 0u);
    init_frame16(&frames[1], 1u, 1u, 1u, 1u, green, 4u, 3u, 0u, 1u, 1u);
    init_options16(&options, 2u, 2u, 3u, 6u, 1u, frames, 2u);
    out = encode16_ok(&options, &out_size);
    out2 = encode16_ok(&options, &out2_size);
    CHECK(out != NULL && out2 != NULL && out_size == out2_size &&
              memcmp(out, out2, out_size) == 0,
          "16-bit APNG encoding is deterministic");
    CHECK(qwpng_apng_open(out, out_size, &apng) == QW_STATUS_OK &&
              apng != NULL, "encoded 16-bit APNG opens");
    if (apng != NULL) {
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(qwpng_apng_info(apng, &info) == QW_STATUS_OK &&
                  info.width == 2u && info.height == 2u &&
                  info.num_frames == 2u && info.num_plays == 3u &&
                  info.color_type == 6u && info.bit_depth == 16u &&
                  info.default_image_in_animation == 1u,
              "16-bit APNG metadata");
        memset(&f0, 0, sizeof(f0));
        f0.struct_size = sizeof(f0);
        CHECK(qwpng_apng_frame_info(apng, 0u, &f0) == QW_STATUS_OK &&
                  f0.from_idat == 1u && f0.delay_num == 1u &&
                  f0.delay_den == 10u,
              "16-bit APNG frame 0 metadata");
        memset(&f1, 0, sizeof(f1));
        f1.struct_size = sizeof(f1);
        CHECK(qwpng_apng_frame_info(apng, 1u, &f1) == QW_STATUS_OK &&
                  f1.from_idat == 0u && f1.delay_num == 3u &&
                  f1.delay_den == 0u && f1.dispose_op == 1u &&
                  f1.blend_op == 1u,
              "16-bit APNG frame 1 metadata");
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode16(out, out_size, &image) == QW_STATUS_OK,
              "static 16-bit decode of encoded APNG");
        CHECK(image.width == 2u && image.height == 2u &&
                  image.format == QW_PNG_PIXEL_RGBA64 &&
                  image.count == 16u &&
                  memcmp(image.samples, red, sizeof(red)) == 0,
              "encoded 16-bit default image");
        qwpng_image16_release(&image);
        expect_frame16(apng, 0u, 2u, 2u, QW_PNG_PIXEL_RGBA64, red, 16u,
                       "encoded 16-bit frame 0");
        expect_frame16(apng, 1u, 1u, 1u, QW_PNG_PIXEL_RGBA64, green, 4u,
                       "encoded 16-bit frame 1");
        qwpng_apng_close(apng);
    }
    fixture = read_fixture("native16/apng-two-frame-rgba16.apng",
                           &fixture_size);
    CHECK(fixture != NULL, "read independent 16-bit APNG fixture");
    if (fixture != NULL) {
        QwPngApng *reference = NULL;
        QwPngApngInfo ri;
        CHECK(qwpng_apng_open(fixture, fixture_size, &reference) ==
                  QW_STATUS_OK && reference != NULL,
              "independent 16-bit APNG fixture opens");
        if (reference != NULL) {
            memset(&ri, 0, sizeof(ri));
            ri.struct_size = sizeof(ri);
            CHECK(qwpng_apng_info(reference, &ri) == QW_STATUS_OK &&
                      ri.bit_depth == 16u && ri.color_type == 6u &&
                      ri.num_frames == 2u && ri.num_plays == 3u &&
                      ri.default_image_in_animation == 1u,
                  "independent 16-bit APNG metadata");
            expect_frame16(reference, 0u, 2u, 2u,
                           QW_PNG_PIXEL_RGBA64, red, 16u,
                           "fixture 16-bit frame 0");
            expect_frame16(reference, 1u, 1u, 1u,
                           QW_PNG_PIXEL_RGBA64, green, 4u,
                           "fixture 16-bit frame 1");
            qwpng_apng_close(reference);
        }
        free(fixture);
    }
    free(out);
    free(out2);
}

static void test_default_static_and_colours16(void)
{
    static const uint16_t blue[16] = {
        0u, 0u, 0xFFFFu, 0xFFFFu, 0u, 0u, 0xFFFFu, 0xFFFFu,
        0u, 0u, 0xFFFFu, 0xFFFFu, 0u, 0u, 0xFFFFu, 0xFFFFu
    };
    static const uint16_t red[16] = {
        0xFFFFu, 0u, 0u, 0xFFFFu, 0xFFFFu, 0u, 0u, 0xFFFFu,
        0xFFFFu, 0u, 0u, 0xFFFFu, 0xFFFFu, 0u, 0u, 0xFFFFu
    };
    static const uint16_t green[4] = {0u, 0xFFFFu, 0u, 0xFFFFu};
    static const uint16_t gray[2] = {0x1234u, 0xABCDu};
    static const uint16_t gray_alpha[4] = {
        0x1234u, 0x8000u, 0xABCDu, 0xFFFFu
    };
    static const uint16_t rgb[6] = {
        0x0001u, 0x0002u, 0x0003u, 0xFFFFu, 0x8000u, 0x7FFFu
    };
    static const uint16_t rgba[8] = {
        0x0001u, 0x0002u, 0x0003u, 0x0004u,
        0xFFFFu, 0x8000u, 0x7FFFu, 0x0000u
    };
    static const struct {
        uint8_t color_type;
        const uint16_t *samples;
        size_t samples_count;
        QwPngPixel16Format format;
    } cases[] = {
        {0u, gray, 2u, QW_PNG_PIXEL_GRAY16},
        {4u, gray_alpha, 4u, QW_PNG_PIXEL_GRAY_ALPHA32},
        {2u, rgb, 6u, QW_PNG_PIXEL_RGB48},
        {6u, rgba, 8u, QW_PNG_PIXEL_RGBA64}
    };
    QwPngApngEncode16Frame frames[2];
    QwPngApngEncode16Options options;
    uint8_t *out = NULL;
    size_t out_size = 0u;
    size_t i;

    init_frame16(&frames[0], 2u, 2u, 0u, 0u, red, 16u, 1u, 2u, 0u, 0u);
    init_frame16(&frames[1], 1u, 1u, 1u, 1u, green, 4u, 1u, 100u, 0u, 1u);
    init_options16(&options, 2u, 2u, 0u, 6u, 0u, frames, 2u);
    options.default_samples = blue;
    options.default_samples_count = 16u;
    out = encode16_ok(&options, &out_size);
    if (out != NULL) {
        QwPngApng *apng = NULL;
        QwPngApngInfo info;
        QwPngImage16 image;
        CHECK(qwpng_apng_open(out, out_size, &apng) == QW_STATUS_OK &&
                  apng != NULL, "default-static 16-bit APNG opens");
        if (apng != NULL) {
            memset(&info, 0, sizeof(info));
            info.struct_size = sizeof(info);
            CHECK(qwpng_apng_info(apng, &info) == QW_STATUS_OK &&
                      info.default_image_in_animation == 0u &&
                      info.bit_depth == 16u,
                  "default-static 16-bit APNG metadata");
            memset(&image, 0, sizeof(image));
            CHECK(qwpng_decode16(out, out_size, &image) == QW_STATUS_OK,
                  "default-static 16-bit static decode");
            CHECK(image.format == QW_PNG_PIXEL_RGBA64 && image.count == 16u &&
                      memcmp(image.samples, blue, sizeof(blue)) == 0,
                  "default-static 16-bit default image");
            qwpng_image16_release(&image);
            expect_frame16(apng, 0u, 2u, 2u, QW_PNG_PIXEL_RGBA64, red,
                           16u, "default-static 16-bit frame 0");
            expect_frame16(apng, 1u, 1u, 1u, QW_PNG_PIXEL_RGBA64, green,
                           4u, "default-static 16-bit frame 1");
            qwpng_apng_close(apng);
        }
        free(out);
    }

    for (i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        init_frame16(&frames[0], 2u, 1u, 0u, 0u, cases[i].samples,
                     cases[i].samples_count, 1u, 1u, 0u, 0u);
        init_options16(&options, 2u, 1u, 1u, cases[i].color_type, 1u,
                       frames, 1u);
        out = encode16_ok(&options, &out_size);
        if (out != NULL) {
            QwPngApng *apng = NULL;
            CHECK(qwpng_apng_open(out, out_size, &apng) == QW_STATUS_OK &&
                      apng != NULL, "16-bit colour-type APNG opens");
            if (apng != NULL) {
                expect_frame16(apng, 0u, 2u, 1u, cases[i].format,
                               cases[i].samples, cases[i].samples_count,
                               "16-bit colour-type frame 0");
                qwpng_apng_close(apng);
            }
            free(out);
        }
    }
}

static void test_encode16_errors(void)
{
    static const uint16_t samples[8] = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u};
    QwPngApngEncode16Frame frames[2];
    QwPngApngEncode16Options options;
    uint8_t buffer[64];
    size_t size = 99u;
    size_t i;
    int unchanged = 1;

    init_frame16(&frames[0], 2u, 1u, 0u, 0u, samples, 8u, 1u, 1u, 0u, 0u);
    init_options16(&options, 2u, 1u, 1u, 6u, 1u, frames, 1u);
    CHECK(qwpng_apng_encode16_bound(&options) > 0u,
          "valid 16-bit APNG options have a bound");
    CHECK(qwpng_apng_encode16(NULL, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT && size == 0u,
          "16-bit APNG NULL options");
    CHECK(qwpng_apng_encode16(&options, NULL, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "16-bit APNG NULL output");
    options.struct_size = 1u;
    CHECK(qwpng_apng_encode16(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "16-bit APNG bad struct_size");
    options.struct_size = sizeof(options);
    options.color_type = 3u;
    CHECK(qwpng_apng_encode16(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "16-bit APNG palette rejected");
    options.color_type = 6u;
    options.frame_count = 0u;
    CHECK(qwpng_apng_encode16(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "16-bit APNG zero frames rejected");
    options.frame_count = 1u;
    options.frames = NULL;
    CHECK(qwpng_apng_encode16(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "16-bit APNG NULL frames");
    options.frames = frames;
    options.width = 0u;
    CHECK(qwpng_apng_encode16(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "16-bit APNG zero canvas rejected");
    options.width = 2u;
    options.height = 0u;
    CHECK(qwpng_apng_encode16(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "16-bit APNG zero canvas height rejected");
    options.height = 1u;
    options.max_fdat_payload = QW_PNG_APNG_MAX_FDAT_PAYLOAD + 1u;
    CHECK(qwpng_apng_encode16(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "16-bit APNG oversized fdAT payload limit rejected");
    options.max_fdat_payload = 0u;
    frames[0].samples_count = 7u;
    CHECK(qwpng_apng_encode16(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "16-bit APNG short samples rejected");
    frames[0].samples_count = 8u;
    frames[0].x_offset = 1u;
    CHECK(qwpng_apng_encode16(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "16-bit APNG frame outside canvas");
    frames[0].x_offset = 0u;
    frames[0].dispose_op = 3u;
    CHECK(qwpng_apng_encode16(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "16-bit APNG invalid dispose");
    frames[0].dispose_op = 0u;
    frames[0].blend_op = 2u;
    CHECK(qwpng_apng_encode16(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "16-bit APNG invalid blend");
    frames[0].blend_op = 0u;
    options.default_image_in_animation = 0u;
    CHECK(qwpng_apng_encode16(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "16-bit APNG default samples required");
    options.default_image_in_animation = 1u;
    options.frame_count = QW_PNG_APNG_MAX_FRAMES + 1u;
    CHECK(qwpng_apng_encode16(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_RESOURCE_LIMIT,
          "16-bit APNG frame ceiling");
    options.frame_count = 1u;
    memset(buffer, 0xA5, sizeof(buffer));
    CHECK(qwpng_apng_encode16(&options, buffer, 1u, &size) ==
              QW_STATUS_ERR_RESOURCE_LIMIT && size == 0u,
          "16-bit APNG too-small capacity");
    for (i = 0u; i < sizeof(buffer); i++) {
        if (buffer[i] != 0xA5u) unchanged = 0;
    }
    CHECK(unchanged, "16-bit APNG too-small capacity leaves buffer untouched");
}

static void test_multi_fdat16(void)
{
    static const uint16_t red[16] = {
        0xFFFFu, 0u, 0u, 0xFFFFu, 0xFFFFu, 0u, 0u, 0xFFFFu,
        0xFFFFu, 0u, 0u, 0xFFFFu, 0xFFFFu, 0u, 0u, 0xFFFFu
    };
    static const uint16_t green[4] = {0u, 0xFFFFu, 0u, 0xFFFFu};
    QwPngApngEncode16Frame frames[2];
    QwPngApngEncode16Options options;
    uint8_t *out = NULL;
    size_t out_size = 0u;
    QwPngApng *apng = NULL;
    QwPngApngFrameInfo f0, f1;

    init_frame16(&frames[0], 2u, 2u, 0u, 0u, red, 16u, 1u, 10u, 0u, 0u);
    init_frame16(&frames[1], 1u, 1u, 1u, 1u, green, 4u, 3u, 0u, 1u, 1u);
    init_options16(&options, 2u, 2u, 3u, 6u, 1u, frames, 2u);
    options.max_fdat_payload = 4u;
    out = encode16_ok(&options, &out_size);
    if (out != NULL) {
        CHECK(qwpng_apng_open(out, out_size, &apng) == QW_STATUS_OK &&
                  apng != NULL, "multi-fdAT 16-bit APNG opens");
        if (apng != NULL) {
            memset(&f0, 0, sizeof(f0));
            f0.struct_size = sizeof(f0);
            CHECK(qwpng_apng_frame_info(apng, 0u, &f0) == QW_STATUS_OK &&
                      f0.from_idat == 1u && f0.data_chunks == 1u,
                  "16-bit frame 0 stays one IDAT");
            memset(&f1, 0, sizeof(f1));
            f1.struct_size = sizeof(f1);
            CHECK(qwpng_apng_frame_info(apng, 1u, &f1) == QW_STATUS_OK &&
                      f1.from_idat == 0u && f1.data_chunks > 1u,
                  "16-bit frame 1 split across multiple fdAT chunks");
            expect_frame16(apng, 1u, 1u, 1u, QW_PNG_PIXEL_RGBA64, green, 4u,
                           "multi-fdAT 16-bit frame 1");
            qwpng_apng_close(apng);
        }
        free(out);
    }
}

int main(void)
{
    test_two_frame_rgba16_and_fixture();
    test_default_static_and_colours16();
    test_multi_fdat16();
    test_encode16_errors();
    if (failures != 0) {
        fprintf(stderr, "png APNG encode16 test: %d check(s) failed\n",
                failures);
        return 1;
    }
    puts("png APNG encode16 test: ok");
    return 0;
}
