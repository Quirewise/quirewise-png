/*
 * PNG codec limits, encoder and opaque-RGB convenience tests (part 2 of 2).
 */

#include "png_test_support.h"

static void test_resource_limits(void)
{
    TestBuf buf;
    QwPngImage image;
    QwPngDecodeLimits limits;

    /* Default dimension limit (32768). */
    png_begin(&buf);
    add_ihdr(&buf, 32769u, 1u, 8u, 6u, 0u);
    add_idat_raw(&buf, (const uint8_t[]){0u, 1u, 2u, 3u, 4u}, 5u);
    add_iend(&buf);
    expect_fail(buf.data, buf.size, QW_STATUS_ERR_RESOURCE_LIMIT,
                "default max dimension");
    tb_free(&buf);

    /* Default pixel limit (20,000,000). */
    png_begin(&buf);
    add_ihdr(&buf, 5000u, 5000u, 8u, 0u, 0u);
    add_idat_raw(&buf, (const uint8_t[]){0u, 0u}, 2u);
    add_iend(&buf);
    expect_fail(buf.data, buf.size, QW_STATUS_ERR_RESOURCE_LIMIT,
                "default max pixels");
    tb_free(&buf);

    /* Custom limits on a small 2x2 RGBA image. */
    {
        static const uint8_t rgba[] = {
            1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u,
            16u
        };
        build_rgba8(&buf, 2u, 2u, rgba);
        CHECK(!buf.failed, "2x2 RGBA fixture built");

        qwpng_decode_limits_init(&limits);
        CHECK(limits.struct_size == sizeof(limits) &&
                  limits.max_width == 0u && limits.max_height == 0u &&
                  limits.max_pixels == 0u && limits.max_decoded_bytes == 0u &&
                  limits.max_inflated_bytes == 0u,
              "decode_limits_init sets defaults");
        qwpng_decode_limits_init(NULL);

        limits.max_width = 1u;
        expect_ex_fail(buf.data, buf.size, &limits, QW_STATUS_ERR_RESOURCE_LIMIT,
                       "custom max_width");
        qwpng_decode_limits_init(&limits);
        limits.max_height = 1u;
        expect_ex_fail(buf.data, buf.size, &limits, QW_STATUS_ERR_RESOURCE_LIMIT,
                       "custom max_height");
        qwpng_decode_limits_init(&limits);
        limits.max_pixels = 3u;
        expect_ex_fail(buf.data, buf.size, &limits, QW_STATUS_ERR_RESOURCE_LIMIT,
                       "custom max_pixels");
        qwpng_decode_limits_init(&limits);
        limits.max_decoded_bytes = 15u;
        expect_ex_fail(buf.data, buf.size, &limits, QW_STATUS_ERR_RESOURCE_LIMIT,
                       "custom max_decoded_bytes");
        qwpng_decode_limits_init(&limits);
        limits.max_inflated_bytes = 17u;
        expect_ex_fail(buf.data, buf.size, &limits, QW_STATUS_ERR_RESOURCE_LIMIT,
                       "custom max_inflated_bytes");
        qwpng_decode_limits_init(&limits);
        limits.struct_size = 1u;
        expect_ex_fail(buf.data, buf.size, &limits,
                       QW_STATUS_ERR_INVALID_ARGUMENT, "bad limits struct_size");

        /* struct_size 0 selects defaults. */
        memset(&limits, 0, sizeof(limits));
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode_ex(buf.data, buf.size, &image, &limits) ==
                  QW_STATUS_OK,
              "zeroed limits use defaults");
        expect_image(&image, 2u, 2u, QW_PNG_PIXEL_RGBA32, rgba, sizeof(rgba),
                     "zeroed limits");
        qwpng_image_release(&image);

        /* NULL limits use defaults. */
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode_ex(buf.data, buf.size, &image, NULL) ==
                  QW_STATUS_OK,
              "NULL limits use defaults");
        qwpng_image_release(&image);
        tb_free(&buf);
    }
}

static void test_encode_roundtrip(void)
{
    static const uint8_t gray[] = {0u, 85u, 170u, 255u};
    static const uint8_t ga[] = {10u, 255u, 20u, 128u};
    static const uint8_t rgb[] = {
        255u, 0u, 0u, 0u, 255u, 0u, 0u, 0u, 255u, 255u, 255u, 255u
    };
    static const uint8_t rgba[] = {
        255u, 0u, 0u, 255u, 0u, 255u, 0u, 0u, 0u, 0u, 255u, 128u
    };
    static const uint8_t expected_ga[] = {
        10u, 10u, 10u, 255u, 20u, 20u, 20u, 128u
    };
    struct EncodeCase {
        const char *label;
        const uint8_t *pixels;
        uint32_t width;
        uint32_t height;
        uint8_t color_type;
        size_t bound;
        const uint8_t *expected;
        size_t expected_size;
        QwPngPixelFormat format;
        int kind;
    };
    struct EncodeCase cases[4];
    size_t index;

    cases[0].label = "gray8";
    cases[0].pixels = gray;
    cases[0].width = 2u;
    cases[0].height = 2u;
    cases[0].color_type = 0u;
    cases[0].bound = qwpng_gray8_bound(2u, 2u);
    cases[0].expected = gray;
    cases[0].expected_size = sizeof(gray);
    cases[0].format = QW_PNG_PIXEL_GRAY8;
    cases[0].kind = 0;

    cases[1].label = "gray_alpha8";
    cases[1].pixels = ga;
    cases[1].width = 2u;
    cases[1].height = 1u;
    cases[1].color_type = 4u;
    cases[1].bound = qwpng_gray_alpha8_bound(2u, 1u);
    cases[1].expected = expected_ga;
    cases[1].expected_size = sizeof(expected_ga);
    cases[1].format = QW_PNG_PIXEL_RGBA32;
    cases[1].kind = 1;

    cases[2].label = "rgb8";
    cases[2].pixels = rgb;
    cases[2].width = 2u;
    cases[2].height = 2u;
    cases[2].color_type = 2u;
    cases[2].bound = qwpng_rgb8_bound(2u, 2u);
    cases[2].expected = rgb;
    cases[2].expected_size = sizeof(rgb);
    cases[2].format = QW_PNG_PIXEL_RGB24;
    cases[2].kind = 2;

    cases[3].label = "rgba8";
    cases[3].pixels = rgba;
    cases[3].width = 3u;
    cases[3].height = 1u;
    cases[3].color_type = 6u;
    cases[3].bound = qwpng_rgba8_bound(3u, 1u);
    cases[3].expected = rgba;
    cases[3].expected_size = sizeof(rgba);
    cases[3].format = QW_PNG_PIXEL_RGBA32;
    cases[3].kind = 3;

    for (index = 0u; index < 4u; ++index) {
        const struct EncodeCase *c = &cases[index];
        uint8_t *out;
        size_t out_size = 0u;
        QwPngImage image;
        char label[80];
        uint32_t width = 0u;
        uint32_t height = 0u;
        QwStatus status;

        snprintf(label, sizeof(label), "encode %s", c->label);
        CHECK(c->bound > 0u, label);
        out = (uint8_t *)malloc(c->bound);
        CHECK(out != NULL, "encode buffer allocated");
        if (out == NULL) {
            continue;
        }
        if (c->kind == 0) {
            status = qwpng_encode_gray8(c->pixels, c->width, c->height, out,
                                        c->bound, &out_size);
        } else if (c->kind == 1) {
            status = qwpng_encode_gray_alpha8(c->pixels, c->width, c->height,
                                              out, c->bound, &out_size);
        } else if (c->kind == 2) {
            status = qwpng_encode_rgb8(c->pixels, c->width, c->height, out,
                                       c->bound, &out_size);
        } else {
            status = qwpng_encode_rgba8(c->pixels, c->width, c->height, out,
                                        c->bound, &out_size);
        }
        CHECK(status == QW_STATUS_OK, label);
        if (status == QW_STATUS_OK) {
            CHECK(out_size > 0u && out_size <= c->bound, "encoded size");
            CHECK(out[0] == 0x89u && out[1] == 'P' && out[2] == 'N' &&
                      out[3] == 'G',
                  "encoded PNG signature");
            CHECK(out[24] == 8u && out[25] == c->color_type,
                  "encoded IHDR bit depth and colour type");
            CHECK(qwpng_peek_dimensions(out, out_size, &width, &height) ==
                      QW_STATUS_OK &&
                      width == c->width && height == c->height,
                  "encoded PNG peeks back");
            memset(&image, 0, sizeof(image));
            CHECK(qwpng_decode(out, out_size, &image) == QW_STATUS_OK,
                  "encoded PNG decodes");
            expect_image(&image, c->width, c->height, c->format, c->expected,
                         c->expected_size, label);
            qwpng_image_release(&image);
        }
        free(out);
    }

    /* Encoder resource errors. */
    {
        uint8_t out[64];
        size_t out_size = 99u;
        CHECK(qwpng_rgba8_bound(0u, 1u) == 0u, "bound zero width");
        CHECK(qwpng_rgba8_bound(1u, 0u) == 0u, "bound zero height");
        CHECK(qwpng_rgba8_bound(32769u, 1u) == 0u, "bound over max dimension");
        CHECK(qwpng_rgba8_bound(10000u, 10000u) == 0u,
              "bound over max pixels");
        CHECK(qwpng_encode_rgba8(rgba, 32769u, 1u, out, sizeof(out),
                                 &out_size) == QW_STATUS_ERR_RESOURCE_LIMIT,
              "encode over max dimension");
        CHECK(out_size == 0u, "failed encode resets out_size");
        CHECK(qwpng_encode_rgba8(rgba, 10000u, 10000u, out, sizeof(out),
                                 &out_size) == QW_STATUS_ERR_RESOURCE_LIMIT,
              "encode over max pixels");
    }
}

static void test_rgb8_convenience(void)
{
    uint8_t *pixels = NULL;
    uint32_t width = 0u;
    uint32_t height = 0u;
    TestBuf buf;
    static const uint8_t rgb[] = {
        255u, 0u, 0u, 0u, 255u, 0u, 0u, 0u, 255u, 255u, 255u, 255u
    };
    static const uint8_t expected_rgb[] = {
        255u, 0u, 0u, 0u, 255u, 0u, 0u, 0u, 255u, 255u, 255u, 255u
    };
    static const uint8_t expected_gray_rgb[] = {
        0u, 0u, 0u, 85u, 85u, 85u, 170u, 170u, 170u, 255u, 255u, 255u
    };

    build_rgb8(&buf, 2u, 2u, rgb);
    CHECK(!buf.failed, "RGB fixture for convenience decoder");
    CHECK(qwpng_decode_rgb8(buf.data, buf.size, &pixels, &width, &height) ==
              QW_STATUS_OK,
          "decode_rgb8 decodes opaque RGB");
    CHECK(pixels != NULL && width == 2u && height == 2u &&
              memcmp(pixels, expected_rgb, sizeof(expected_rgb)) == 0,
          "decode_rgb8 returns RGB24 pixels");
    qwpng_free(pixels);
    pixels = NULL;
    tb_free(&buf);

    /* Gray expands to R == G == B. */
    png_begin(&buf);
    add_ihdr(&buf, 2u, 2u, 8u, 0u, 0u);
    add_idat_raw(&buf, (const uint8_t[]){0u, 0u, 85u, 0u, 170u, 255u}, 6u);
    add_iend(&buf);
    CHECK(qwpng_decode_rgb8(buf.data, buf.size, &pixels, &width, &height) ==
              QW_STATUS_OK,
          "decode_rgb8 decodes opaque gray");
    CHECK(pixels != NULL && width == 2u && height == 2u &&
              memcmp(pixels, expected_gray_rgb, sizeof(expected_gray_rgb)) == 0,
          "decode_rgb8 replicates gray into RGB24");
    qwpng_free(pixels);
    pixels = NULL;
    tb_free(&buf);

    /* Alpha-bearing input is rejected, never flattened. */
    pixels = (uint8_t *)0x1;
    width = 77u;
    height = 88u;
    CHECK(qwpng_decode_rgb8(png_sample_rgba3x1, sizeof(png_sample_rgba3x1),
                            &pixels, &width, &height) ==
              QW_STATUS_ERR_UNSUPPORTED,
          "decode_rgb8 rejects RGBA input");
    CHECK(pixels == NULL && width == 0u && height == 0u,
          "decode_rgb8 resets outputs on unsupported alpha");

    pixels = (uint8_t *)0x1;
    width = 77u;
    height = 88u;
    CHECK(qwpng_decode_rgb8(png_sample_trns_rgb2x1,
                            sizeof(png_sample_trns_rgb2x1), &pixels, &width,
                            &height) == QW_STATUS_ERR_UNSUPPORTED,
          "decode_rgb8 rejects tRNS input");
    CHECK(pixels == NULL && width == 0u && height == 0u,
          "decode_rgb8 resets outputs on tRNS");

    /* Malformed input returns the unified QwStatus code (FORMAT = -4). */
    pixels = (uint8_t *)0x1;
    width = 77u;
    height = 88u;
    CHECK(qwpng_decode_rgb8(png_sample_trns_rgb2x1_badcrc,
                            sizeof(png_sample_trns_rgb2x1_badcrc), &pixels,
                            &width, &height) == QW_STATUS_ERR_FORMAT,
          "decode_rgb8 rejects bad CRC with FORMAT");
    CHECK(pixels == NULL && width == 0u && height == 0u,
          "decode_rgb8 resets outputs on bad CRC");

    CHECK(qwpng_decode_rgb8(NULL, 0u, &pixels, &width, &height) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "decode_rgb8 rejects NULL data");
    CHECK(qwpng_decode_rgb8(test_signature, sizeof(test_signature), NULL,
                            &width, &height) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "decode_rgb8 rejects NULL pixels output");
    qwpng_free(NULL);
}

int main(void)
{
    test_resource_limits();
    test_encode_roundtrip();
    test_rgb8_convenience();
    if (failures != 0) {
        fprintf(stderr, "png codec limits/encode: %d check(s) failed\n", failures);
        return 1;
    }
    puts("png codec limits/encode: ok");
    return 0;
}
