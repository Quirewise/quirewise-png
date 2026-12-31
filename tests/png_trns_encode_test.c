/*
 * tRNS writer tests for static 8/16-bit gray/RGB encoders and 8/16-bit
 * APNG writers.  Verifies the literal tRNS chunk bytes and decode-side alpha.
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

static int find_trns(const uint8_t *png, size_t size, uint8_t *payload,
                     size_t *payload_size)
{
    size_t position = 8u;
    while (position + 12u <= size) {
        uint32_t length = read_u32be(png + position);
        if ((size_t)length > size - position - 12u) return 0;
        if (memcmp(png + position + 4u, "tRNS", 4u) == 0) {
            if (payload != NULL && payload_size != NULL) {
                if ((size_t)length > *payload_size) return 0;
                memcpy(payload, png + position + 8u, (size_t)length);
                *payload_size = (size_t)length;
            }
            return 1;
        }
        position += 12u + (size_t)length;
    }
    return 0;
}

static void test_static_trns(void)
{
    static const uint8_t gray8[2] = {0x12u, 0x34u};
    static const uint8_t rgb8[6] = {1u, 2u, 3u, 4u, 5u, 6u};
    static const uint16_t gray16[2] = {0x1234u, 0xABCDu};
    static const uint16_t rgb16[6] = {
        0x1234u, 0x5678u, 0x9ABCu, 0x1111u, 0x2222u, 0x3333u
    };
    static const uint16_t rgb16_trns[3] = {0x1234u, 0x5678u, 0x9ABCu};
    static const uint16_t rgb8_trns[3] = {1u, 2u, 3u};
    static const uint8_t gray8_expected[8] = {
        0x12u, 0x12u, 0x12u, 0u, 0x34u, 0x34u, 0x34u, 255u
    };
    static const uint8_t rgb8_expected[8] = {
        1u, 2u, 3u, 0u, 4u, 5u, 6u, 255u
    };
    static const uint16_t gray16_expected[8] = {
        0x1234u, 0x1234u, 0x1234u, 0u,
        0xABCDu, 0xABCDu, 0xABCDu, 0xFFFFu
    };
    static const uint16_t rgb16_expected[8] = {
        0x1234u, 0x5678u, 0x9ABCu, 0u,
        0x1111u, 0x2222u, 0x3333u, 0xFFFFu
    };
    size_t bound, size = 0u;
    uint8_t *out;
    uint8_t trns[6];
    size_t trns_size;
    QwPngImage image;
    QwPngImage16 image16;

    bound = qwpng_gray8_trns_bound(2u, 1u);
    CHECK(bound > 0u, "gray8 tRNS bound");
    out = (uint8_t *)malloc(bound);
    CHECK(out != NULL, "allocate gray8 tRNS output");
    if (out != NULL) {
        CHECK(qwpng_encode_gray8_trns(gray8, 2u, 1u, 0x12u, out, bound,
                                      &size) == QW_STATUS_OK,
              "encode gray8 tRNS");
        trns_size = sizeof(trns);
        CHECK(find_trns(out, size, trns, &trns_size) &&
                  trns_size == 2u && trns[0] == 0u && trns[1] == 0x12u,
              "gray8 tRNS chunk bytes");
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode(out, size, &image) == QW_STATUS_OK &&
                  image.format == QW_PNG_PIXEL_RGBA32 &&
                  image.size == sizeof(gray8_expected) &&
                  memcmp(image.pixels, gray8_expected,
                         sizeof(gray8_expected)) == 0,
              "gray8 tRNS alpha decode");
        qwpng_image_release(&image);
        free(out);
    }

    bound = qwpng_rgb8_trns_bound(2u, 1u);
    out = (uint8_t *)malloc(bound);
    CHECK(out != NULL, "allocate rgb8 tRNS output");
    if (out != NULL) {
        CHECK(qwpng_encode_rgb8_trns(rgb8, 2u, 1u, rgb8_trns, out, bound,
                                     &size) == QW_STATUS_OK,
              "encode rgb8 tRNS");
        trns_size = sizeof(trns);
        CHECK(find_trns(out, size, trns, &trns_size) && trns_size == 6u &&
                  trns[0] == 0u && trns[1] == 1u &&
                  trns[2] == 0u && trns[3] == 2u &&
                  trns[4] == 0u && trns[5] == 3u,
              "rgb8 tRNS chunk bytes");
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode(out, size, &image) == QW_STATUS_OK &&
                  image.size == sizeof(rgb8_expected) &&
                  memcmp(image.pixels, rgb8_expected,
                         sizeof(rgb8_expected)) == 0,
              "rgb8 tRNS alpha decode");
        qwpng_image_release(&image);
        free(out);
    }

    bound = qwpng_gray16_trns_bound(2u, 1u);
    out = (uint8_t *)malloc(bound);
    CHECK(out != NULL, "allocate gray16 tRNS output");
    if (out != NULL) {
        CHECK(qwpng_encode_gray16_trns(gray16, 2u, 1u, 0x1234u, out, bound,
                                       &size) == QW_STATUS_OK,
              "encode gray16 tRNS");
        trns_size = sizeof(trns);
        CHECK(find_trns(out, size, trns, &trns_size) && trns_size == 2u &&
                  trns[0] == 0x12u && trns[1] == 0x34u,
              "gray16 tRNS chunk bytes");
        memset(&image16, 0, sizeof(image16));
        CHECK(qwpng_decode16(out, size, &image16) == QW_STATUS_OK &&
                  image16.format == QW_PNG_PIXEL_RGBA64 &&
                  image16.count == 8u &&
                  memcmp(image16.samples, gray16_expected,
                         sizeof(gray16_expected)) == 0,
              "gray16 tRNS alpha decode");
        qwpng_image16_release(&image16);
        free(out);
    }

    bound = qwpng_rgb16_trns_bound(2u, 1u);
    out = (uint8_t *)malloc(bound);
    CHECK(out != NULL, "allocate rgb16 tRNS output");
    if (out != NULL) {
        CHECK(qwpng_encode_rgb16_trns(rgb16, 2u, 1u, rgb16_trns, out, bound,
                                      &size) == QW_STATUS_OK,
              "encode rgb16 tRNS");
        trns_size = sizeof(trns);
        CHECK(find_trns(out, size, trns, &trns_size) && trns_size == 6u &&
                  trns[0] == 0x12u && trns[1] == 0x34u &&
                  trns[2] == 0x56u && trns[3] == 0x78u &&
                  trns[4] == 0x9Au && trns[5] == 0xBCu,
              "rgb16 tRNS chunk bytes");
        memset(&image16, 0, sizeof(image16));
        CHECK(qwpng_decode16(out, size, &image16) == QW_STATUS_OK &&
                  image16.count == 8u &&
                  memcmp(image16.samples, rgb16_expected,
                         sizeof(rgb16_expected)) == 0,
              "rgb16 tRNS alpha decode");
        qwpng_image16_release(&image16);
        free(out);
    }
}

static void test_apng_trns(void)
{
    static const uint16_t gray16_f0[2] = {0x1234u, 0xABCDu};
    static const uint16_t gray16_f1[1] = {0x1234u};
    static const uint16_t expected16[8] = {
        0x1234u, 0x1234u, 0x1234u, 0u,
        0xABCDu, 0xABCDu, 0xABCDu, 0xFFFFu
    };
    static const uint8_t gray8_f0[2] = {0x12u, 0x34u};
    static const uint8_t gray8_f1[1] = {0x12u};
    static const uint8_t expected8[8] = {
        0x12u, 0x12u, 0x12u, 0u, 0x34u, 0x34u, 0x34u, 255u
    };
    QwPngApngEncodeOptions options8;
    QwPngApngEncodeFrame frames8[2];
    QwPngApngEncode16Options options16;
    QwPngApngEncode16Frame frames16[2];
    uint8_t *out8 = NULL, *out16 = NULL;
    size_t size8 = 0u, size16 = 0u;
    size_t bound8, bound16;
    QwPngApng *apng = NULL;
    QwPngApngInfo info;
    QwPngImage image;
    QwPngImage16 image16;

    memset(&frames8, 0, sizeof(frames8));
    frames8[0].width = 2u; frames8[0].height = 1u;
    frames8[0].pixels = gray8_f0; frames8[0].pixels_size = 2u;
    frames8[0].delay_num = 1u; frames8[0].delay_den = 1u;
    frames8[1].width = 1u; frames8[1].height = 1u;
    frames8[1].x_offset = 1u; frames8[1].pixels = gray8_f1;
    frames8[1].pixels_size = 1u; frames8[1].delay_num = 1u;
    frames8[1].delay_den = 1u; frames8[1].dispose_op = 0u;
    memset(&options8, 0, sizeof(options8));
    options8.struct_size = sizeof(options8);
    options8.width = 2u; options8.height = 1u; options8.loop_count = 1u;
    options8.color_type = 0u; options8.default_image_in_animation = 1u;
    options8.bit_depth = 8u;
    options8.frames = frames8; options8.frame_count = 2u;
    options8.has_transparency = 1u; options8.transparent_gray = 0x12u;
    bound8 = qwpng_apng_encode_bound(&options8);
    out8 = (uint8_t *)malloc(bound8);
    CHECK(out8 != NULL, "allocate APNG8 tRNS output");
    if (out8 != NULL) {
        CHECK(qwpng_apng_encode(&options8, out8, bound8, &size8) ==
                  QW_STATUS_OK, "encode APNG8 tRNS");
        CHECK(qwpng_apng_open(out8, size8, &apng) == QW_STATUS_OK &&
                  apng != NULL, "open APNG8 tRNS");
        if (apng != NULL) {
            memset(&info, 0, sizeof(info));
            info.struct_size = sizeof(info);
            CHECK(qwpng_apng_info(apng, &info) == QW_STATUS_OK &&
                      info.has_transparency == 1u,
                  "APNG8 tRNS info");
            memset(&image, 0, sizeof(image));
            CHECK(qwpng_decode(out8, size8, &image) == QW_STATUS_OK &&
                      image.size == sizeof(expected8) &&
                      memcmp(image.pixels, expected8,
                             sizeof(expected8)) == 0,
                  "APNG8 tRNS default alpha");
            qwpng_image_release(&image);
            {
                uint8_t *fpng = NULL;
                size_t fsize = 0u;
                CHECK(qwpng_apng_frame_png(apng, 1u, &fpng, &fsize) ==
                          QW_STATUS_OK, "APNG8 tRNS frame PNG");
                if (fpng != NULL) {
                    memset(&image, 0, sizeof(image));
                    CHECK(qwpng_decode(fpng, fsize, &image) ==
                              QW_STATUS_OK &&
                              image.format == QW_PNG_PIXEL_RGBA32 &&
                              image.size == 4u &&
                              image.pixels[3] == 0u,
                          "APNG8 tRNS frame alpha");
                    qwpng_image_release(&image);
                    qwpng_free(fpng);
                }
            }
            qwpng_apng_close(apng);
        }
        free(out8);
    }

    memset(&frames16, 0, sizeof(frames16));
    frames16[0].width = 2u; frames16[0].height = 1u;
    frames16[0].samples = gray16_f0; frames16[0].samples_count = 2u;
    frames16[0].delay_num = 1u; frames16[0].delay_den = 1u;
    frames16[1].width = 1u; frames16[1].height = 1u;
    frames16[1].x_offset = 1u; frames16[1].samples = gray16_f1;
    frames16[1].samples_count = 1u; frames16[1].delay_num = 1u;
    frames16[1].delay_den = 1u;
    memset(&options16, 0, sizeof(options16));
    options16.struct_size = sizeof(options16);
    options16.width = 2u; options16.height = 1u; options16.loop_count = 1u;
    options16.color_type = 0u; options16.default_image_in_animation = 1u;
    options16.frames = frames16; options16.frame_count = 2u;
    options16.has_transparency = 1u; options16.transparent_gray = 0x1234u;
    bound16 = qwpng_apng_encode16_bound(&options16);
    out16 = (uint8_t *)malloc(bound16);
    CHECK(out16 != NULL, "allocate APNG16 tRNS output");
    if (out16 != NULL) {
        CHECK(qwpng_apng_encode16(&options16, out16, bound16, &size16) ==
                  QW_STATUS_OK, "encode APNG16 tRNS");
        CHECK(qwpng_apng_open(out16, size16, &apng) == QW_STATUS_OK &&
                  apng != NULL, "open APNG16 tRNS");
        if (apng != NULL) {
            memset(&info, 0, sizeof(info));
            info.struct_size = sizeof(info);
            CHECK(qwpng_apng_info(apng, &info) == QW_STATUS_OK &&
                      info.has_transparency == 1u && info.bit_depth == 16u,
                  "APNG16 tRNS info");
            memset(&image16, 0, sizeof(image16));
            CHECK(qwpng_decode16(out16, size16, &image16) == QW_STATUS_OK &&
                      image16.format == QW_PNG_PIXEL_RGBA64 &&
                      image16.count == 8u &&
                      memcmp(image16.samples, expected16,
                             sizeof(expected16)) == 0,
                  "APNG16 tRNS default alpha");
            qwpng_image16_release(&image16);
            {
                uint8_t *fpng = NULL;
                size_t fsize = 0u;
                CHECK(qwpng_apng_frame_png(apng, 1u, &fpng, &fsize) ==
                          QW_STATUS_OK, "APNG16 tRNS frame PNG");
                if (fpng != NULL) {
                    memset(&image16, 0, sizeof(image16));
                    CHECK(qwpng_decode16(fpng, fsize, &image16) ==
                              QW_STATUS_OK &&
                              image16.format == QW_PNG_PIXEL_RGBA64 &&
                              image16.count == 4u &&
                              image16.samples[3] == 0u,
                          "APNG16 tRNS frame alpha");
                    qwpng_image16_release(&image16);
                    qwpng_free(fpng);
                }
            }
            qwpng_apng_close(apng);
        }
        free(out16);
    }
}

static void test_fixture_trns_roundtrip(void)
{
    size_t size = 0u;
    uint8_t *fixture;
    QwPngImage16 image;
    uint16_t *source;
    size_t bound, out_size = 0u;
    uint8_t *out;
    QwPngImage16 redecoded;
    size_t pixel;

    fixture = read_fixture("native16/gray16-trns-2x2.png", &size);
    CHECK(fixture != NULL, "read gray16 tRNS fixture for writer");
    if (fixture != NULL) {
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode16(fixture, size, &image) == QW_STATUS_OK,
              "decode gray16 tRNS fixture");
        source = image.samples != NULL
                     ? (uint16_t *)malloc(4u * sizeof(uint16_t))
                     : NULL;
        CHECK(source != NULL, "allocate gray16 fixture source");
        if (source != NULL && image.samples != NULL) {
            for (pixel = 0u; pixel < 4u; pixel++) {
                source[pixel] = image.samples[pixel * 4u];
            }
            bound = qwpng_gray16_trns_bound(2u, 2u);
            out = (uint8_t *)malloc(bound);
            CHECK(out != NULL, "allocate gray16 fixture output");
            if (out != NULL) {
                CHECK(qwpng_encode_gray16_trns(
                          source, 2u, 2u, 0x1234u, out, bound,
                          &out_size) == QW_STATUS_OK,
                      "re-encode gray16 tRNS fixture");
                memset(&redecoded, 0, sizeof(redecoded));
                CHECK(qwpng_decode16(out, out_size, &redecoded) ==
                          QW_STATUS_OK &&
                          redecoded.count == image.count &&
                          memcmp(redecoded.samples, image.samples,
                                 image.count * sizeof(uint16_t)) == 0,
                      "gray16 tRNS fixture writer round-trip");
                qwpng_image16_release(&redecoded);
                free(out);
            }
            free(source);
        }
        qwpng_image16_release(&image);
        free(fixture);
    }

    fixture = read_fixture("native16/rgb16-trns-2x1.png", &size);
    CHECK(fixture != NULL, "read rgb16 tRNS fixture for writer");
    if (fixture != NULL) {
        static const uint16_t rgb_trns[3] = {0x1234u, 0x5678u, 0x9ABCu};
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode16(fixture, size, &image) == QW_STATUS_OK,
              "decode rgb16 tRNS fixture");
        source = image.samples != NULL
                     ? (uint16_t *)malloc(2u * 3u * sizeof(uint16_t))
                     : NULL;
        CHECK(source != NULL, "allocate rgb16 fixture source");
        if (source != NULL && image.samples != NULL) {
            for (pixel = 0u; pixel < 2u; pixel++) {
                source[pixel * 3u] = image.samples[pixel * 4u];
                source[pixel * 3u + 1u] = image.samples[pixel * 4u + 1u];
                source[pixel * 3u + 2u] = image.samples[pixel * 4u + 2u];
            }
            bound = qwpng_rgb16_trns_bound(2u, 1u);
            out = (uint8_t *)malloc(bound);
            CHECK(out != NULL, "allocate rgb16 fixture output");
            if (out != NULL) {
                CHECK(qwpng_encode_rgb16_trns(
                          source, 2u, 1u, rgb_trns, out, bound,
                          &out_size) == QW_STATUS_OK,
                      "re-encode rgb16 tRNS fixture");
                memset(&redecoded, 0, sizeof(redecoded));
                CHECK(qwpng_decode16(out, out_size, &redecoded) ==
                          QW_STATUS_OK &&
                          redecoded.count == image.count &&
                          memcmp(redecoded.samples, image.samples,
                                 image.count * sizeof(uint16_t)) == 0,
                      "rgb16 tRNS fixture writer round-trip");
                qwpng_image16_release(&redecoded);
                free(out);
            }
            free(source);
        }
        qwpng_image16_release(&image);
        free(fixture);
    }
}

static void test_trns_errors(void)
{
    static const uint8_t gray[2] = {1u, 2u};
    static const uint16_t gray16[2] = {1u, 2u};
    static const uint16_t bad_rgb[3] = {1u, 256u, 3u};
    static const uint8_t rgb[3] = {1u, 2u, 3u};
    uint8_t buffer[128];
    size_t size = 99u;
    QwPngApngEncodeFrame frame;
    QwPngApngEncodeOptions options;
    QwPngApngEncode16Frame frame16;
    QwPngApngEncode16Options options16;
    uint16_t samples16[2] = {1u, 2u};

    CHECK(qwpng_encode_gray8_trns(gray, 1u, 1u, 256u, buffer,
                                  sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT && size == 0u,
          "gray8 tRNS value >255 rejected");
    CHECK(qwpng_encode_rgb8_trns(rgb, 1u, 1u, bad_rgb, buffer,
                                 sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "rgb8 tRNS value >255 rejected");
    CHECK(qwpng_gray8_trns_bound(0u, 1u) == 0u &&
              qwpng_rgb16_trns_bound(1u, 0u) == 0u,
          "tRNS bounds reject invalid dimensions");
    CHECK(qwpng_encode_gray16_trns(gray16, 1u, 1u, 1u, buffer, 1u, &size) ==
              QW_STATUS_ERR_RESOURCE_LIMIT && size == 0u,
          "gray16 tRNS too-small capacity");

    memset(&frame, 0, sizeof(frame));
    frame.width = 1u; frame.height = 1u; frame.pixels = gray;
    frame.pixels_size = 1u;
    memset(&options, 0, sizeof(options));
    options.struct_size = sizeof(options);
    options.width = 1u; options.height = 1u; options.loop_count = 1u;
    options.color_type = 6u; options.default_image_in_animation = 1u;
    options.bit_depth = 8u;
    options.frames = &frame; options.frame_count = 1u;
    options.has_transparency = 1u;
    CHECK(qwpng_apng_encode(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "APNG8 tRNS with RGBA rejected");
    options.color_type = 0u; options.transparent_gray = 256u;
    CHECK(qwpng_apng_encode(&options, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "APNG8 tRNS value >255 rejected");

    memset(&frame16, 0, sizeof(frame16));
    frame16.width = 1u; frame16.height = 1u; frame16.samples = samples16;
    frame16.samples_count = 1u;
    memset(&options16, 0, sizeof(options16));
    options16.struct_size = sizeof(options16);
    options16.width = 1u; options16.height = 1u; options16.loop_count = 1u;
    options16.color_type = 4u; options16.default_image_in_animation = 1u;
    options16.frames = &frame16; options16.frame_count = 1u;
    options16.has_transparency = 1u;
    CHECK(qwpng_apng_encode16(&options16, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "APNG16 tRNS with gray+alpha rejected");
}

int main(void)
{
    test_static_trns();
    test_apng_trns();
    test_fixture_trns_roundtrip();
    test_trns_errors();
    if (failures != 0) {
        fprintf(stderr, "png tRNS encode test: %d check(s) failed\n",
                failures);
        return 1;
    }
    puts("png tRNS encode test: ok");
    return 0;
}
