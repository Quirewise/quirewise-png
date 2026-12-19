/*
 * PNG codec decode/CRC conformance tests (part 1 of 2).
 *
 * Builds PNG streams in memory with the package's own Deflate codec so every
 * positive and negative case is deterministic and self-contained.
 */

#include "png_test_support.h"

/* ------------------------------------------------------------------------- */
/* Tests                                                                     */
/* ------------------------------------------------------------------------- */

static void test_probe_and_release(void)
{
    QwPngImage image;
    static const uint8_t garbage[16] = {0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u,
                                        8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u};

    CHECK(qwpng_abi_version() == QUIREWISE_PNG_ABI_VERSION, "abi version");
    CHECK(qwpng_probe(test_signature, sizeof(test_signature)) == 1,
          "probe accepts the PNG signature");
    CHECK(qwpng_probe(test_signature, 7u) == 0, "probe rejects short data");
    CHECK(qwpng_probe(NULL, 8u) == 0, "probe rejects NULL");
    CHECK(qwpng_probe(garbage, sizeof(garbage)) == 0, "probe rejects garbage");

    qwpng_image_release(NULL);
    memset(&image, 0, sizeof(image));
    qwpng_image_release(&image);
    CHECK(image.pixels == NULL && image.size == 0u && image.width == 0u &&
              image.height == 0u && image.stride == 0u && image.format == 0,
          "release resets every field");
    qwpng_image_release(&image);
    CHECK(image.pixels == NULL, "second release is safe");

    memset(&image, 0x5A, sizeof(image));
    CHECK(qwpng_decode(NULL, 0u, &image) == QW_STATUS_ERR_INVALID_ARGUMENT,
          "decode rejects NULL data");
    CHECK(image.pixels == NULL && image.size == 0u,
          "NULL data resets the output");
    CHECK(qwpng_decode(test_signature, sizeof(test_signature), NULL) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "decode rejects NULL output");
    CHECK(qwpng_decode(test_signature, 0u, &image) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "decode rejects empty input");

    memset(&image, 0, sizeof(image));
    CHECK(qwpng_peek_dimensions(NULL, 0u, &image.width, &image.height) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "peek rejects NULL data");
    CHECK(qwpng_peek_dimensions(test_signature, sizeof(test_signature), NULL,
                                &image.height) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "peek rejects NULL width output");
    CHECK(qwpng_peek_dimensions(test_signature, sizeof(test_signature),
                                &image.width, NULL) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "peek rejects NULL height output");
}

static void test_evidence_samples(void)
{
    QwPngImage image;
    static const uint8_t expected_rgba[] = {
        255u, 0u, 0u, 255u, 0u, 255u, 0u, 0u, 0u, 0u, 255u, 128u
    };
    static const uint8_t expected_trns[] = {
        255u, 0u, 0u, 0u, 0u, 255u, 0u, 255u
    };

    memset(&image, 0, sizeof(image));
    CHECK(qwpng_decode(png_sample_rgba3x1, sizeof(png_sample_rgba3x1),
                       &image) == QW_STATUS_OK,
          "I00 RGBA sample decodes");
    expect_image(&image, 3u, 1u, QW_PNG_PIXEL_RGBA32, expected_rgba,
                 sizeof(expected_rgba), "I00 RGBA sample");
    qwpng_image_release(&image);

    memset(&image, 0, sizeof(image));
    CHECK(qwpng_decode(png_sample_trns_rgb2x1,
                       sizeof(png_sample_trns_rgb2x1), &image) ==
              QW_STATUS_OK,
          "I00 RGB+tRNS sample decodes");
    expect_image(&image, 2u, 1u, QW_PNG_PIXEL_RGBA32, expected_trns,
                 sizeof(expected_trns), "I00 RGB+tRNS sample");
    qwpng_image_release(&image);

    expect_fail(png_sample_trns_rgb2x1_badcrc,
                sizeof(png_sample_trns_rgb2x1_badcrc), QW_STATUS_ERR_FORMAT,
                "I00 bad-CRC sample");
}

static void test_gray_alpha_and_trns(void)
{
    QwPngImage image;
    TestBuf buf;

    /* Gray+alpha 8-bit. */
    {
        static const uint8_t ga[] = {100u, 255u, 50u, 128u};
        static const uint8_t expected[] = {
            100u, 100u, 100u, 255u, 50u, 50u, 50u, 128u
        };
        build_pixels_png(&buf, 2u, 1u, 8u, 4u, ga, 4u);
        CHECK(!buf.failed, "GA8 fixture built");
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode(buf.data, buf.size, &image) == QW_STATUS_OK,
              "GA8 decodes");
        expect_image(&image, 2u, 1u, QW_PNG_PIXEL_RGBA32, expected,
                     sizeof(expected), "GA8");
        qwpng_image_release(&image);
        tb_free(&buf);
    }

    /* Gray 8-bit with tRNS. */
    {
        static const uint8_t expected[] = {
            0u, 0u, 0u, 255u, 128u, 128u, 128u, 0u, 255u, 255u, 255u, 255u
        };
        uint8_t trns[2] = {0u, 128u};
        png_begin(&buf);
        add_ihdr(&buf, 3u, 1u, 8u, 0u, 0u);
        add_chunk(&buf, "tRNS", trns, sizeof(trns));
        add_idat_raw(&buf, (const uint8_t[]){0u, 0u, 128u, 255u}, 4u);
        add_iend(&buf);
        CHECK(!buf.failed, "gray+tRNS fixture built");
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode(buf.data, buf.size, &image) == QW_STATUS_OK,
              "gray+tRNS decodes");
        expect_image(&image, 3u, 1u, QW_PNG_PIXEL_RGBA32, expected,
                     sizeof(expected), "gray+tRNS");
        qwpng_image_release(&image);
        tb_free(&buf);
    }

    /* 2-bit gray with tRNS: raw indices 0,1,2,3; tRNS value 1. */
    {
        static const uint8_t packed[] = {0x1Bu};
        static const uint8_t expected[] = {
            0u, 0u, 0u, 255u, 85u, 85u, 85u, 0u,
            170u, 170u, 170u, 255u, 255u, 255u, 255u, 255u
        };
        uint8_t trns[2] = {0u, 1u};
        png_begin(&buf);
        add_ihdr(&buf, 4u, 1u, 2u, 0u, 0u);
        add_chunk(&buf, "tRNS", trns, sizeof(trns));
        add_idat_raw(&buf, (const uint8_t[]){0u, packed[0]}, 2u);
        add_iend(&buf);
        CHECK(!buf.failed, "2-bit gray+tRNS fixture built");
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode(buf.data, buf.size, &image) == QW_STATUS_OK,
              "2-bit gray+tRNS decodes");
        expect_image(&image, 4u, 1u, QW_PNG_PIXEL_RGBA32, expected,
                     sizeof(expected), "2-bit gray+tRNS");
        qwpng_image_release(&image);
        tb_free(&buf);
        (void)packed;
    }

    /* Invalid tRNS usage. */
    {
        uint8_t trns_gray[] = {0x01u, 0x00u}; /* 256 out of range for 8-bit */
        uint8_t trns_small[] = {0x00u};
        uint8_t trns_rgba[] = {0u, 0u, 0u, 0u, 0u, 0u};
        static const uint8_t pixel[] = {0u, 0u, 0u, 0u};
        static const uint8_t raw_rgba[] = {0u, 1u, 2u, 3u, 4u};

        png_begin(&buf);
        add_ihdr(&buf, 1u, 1u, 8u, 0u, 0u);
        add_chunk(&buf, "tRNS", trns_gray, sizeof(trns_gray));
        add_idat_raw(&buf, pixel, 2u);
        add_iend(&buf);
        expect_fail(buf.data, buf.size, QW_STATUS_ERR_FORMAT,
                    "out-of-range gray tRNS");
        tb_free(&buf);

        png_begin(&buf);
        add_ihdr(&buf, 1u, 1u, 8u, 0u, 0u);
        add_chunk(&buf, "tRNS", trns_small, sizeof(trns_small));
        add_idat_raw(&buf, pixel, 2u);
        add_iend(&buf);
        expect_fail(buf.data, buf.size, QW_STATUS_ERR_FORMAT,
                    "short gray tRNS");
        tb_free(&buf);

        png_begin(&buf);
        add_ihdr(&buf, 1u, 1u, 8u, 6u, 0u);
        add_chunk(&buf, "tRNS", trns_rgba, sizeof(trns_rgba));
        add_idat_raw(&buf, raw_rgba, sizeof(raw_rgba));
        add_iend(&buf);
        expect_fail(buf.data, buf.size, QW_STATUS_ERR_FORMAT,
                    "tRNS on RGBA");
        tb_free(&buf);

        /* Duplicate tRNS before IDAT. */
        {
            uint8_t trns[2] = {0u, 0u};
            png_begin(&buf);
            add_ihdr(&buf, 1u, 1u, 8u, 0u, 0u);
            add_chunk(&buf, "tRNS", trns, sizeof(trns));
            add_chunk(&buf, "tRNS", trns, sizeof(trns));
            add_idat_raw(&buf, (const uint8_t[]){0u, 0u}, 2u);
            add_iend(&buf);
            expect_fail(buf.data, buf.size, QW_STATUS_ERR_FORMAT,
                        "duplicate tRNS");
            tb_free(&buf);
        }
    }
}

static void test_palette(void)
{
    QwPngImage image;
    TestBuf buf;
    static const uint8_t palette[] = {
        10u, 20u, 30u, 40u, 50u, 60u, 70u, 80u, 90u
    };

    /* 2-bit palette, 4 pixels (indices 0,1,2,0), tRNS length 3. */
    {
        static const uint8_t packed[] = {0x18u};
        uint8_t trns[] = {255u, 0u, 128u};
        static const uint8_t expected_rgba[] = {
            10u, 20u, 30u, 255u, 40u, 50u, 60u, 0u,
            70u, 80u, 90u, 128u, 10u, 20u, 30u, 255u
        };
        static const uint8_t expected_rgb[] = {
            10u, 20u, 30u, 40u, 50u, 60u, 70u, 80u, 90u, 10u, 20u, 30u
        };

        png_begin(&buf);
        add_ihdr(&buf, 4u, 1u, 2u, 3u, 0u);
        add_chunk(&buf, "PLTE", palette, sizeof(palette));
        add_chunk(&buf, "tRNS", trns, sizeof(trns));
        add_idat_raw(&buf, (const uint8_t[]){0u, packed[0]}, 2u);
        add_iend(&buf);
        CHECK(!buf.failed, "palette+tRNS fixture built");
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode(buf.data, buf.size, &image) == QW_STATUS_OK,
              "palette+tRNS decodes");
        expect_image(&image, 4u, 1u, QW_PNG_PIXEL_RGBA32, expected_rgba,
                     sizeof(expected_rgba), "palette+tRNS");
        qwpng_image_release(&image);
        tb_free(&buf);

        /* Same palette without tRNS decodes as RGB24. */
        png_begin(&buf);
        add_ihdr(&buf, 4u, 1u, 2u, 3u, 0u);
        add_chunk(&buf, "PLTE", palette, sizeof(palette));
        add_idat_raw(&buf, (const uint8_t[]){0u, packed[0]}, 2u);
        add_iend(&buf);
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode(buf.data, buf.size, &image) == QW_STATUS_OK,
              "palette without tRNS decodes");
        expect_image(&image, 4u, 1u, QW_PNG_PIXEL_RGB24, expected_rgb,
                     sizeof(expected_rgb), "palette without tRNS");
        qwpng_image_release(&image);
        tb_free(&buf);
    }

    /* 8-bit palette with tRNS shorter than PLTE: missing entries stay opaque. */
    {
        uint8_t palette4[] = {
            1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u
        };
        uint8_t trns[] = {0u, 255u};
        static const uint8_t expected[] = {
            1u, 2u, 3u, 0u, 4u, 5u, 6u, 255u,
            7u, 8u, 9u, 255u, 10u, 11u, 12u, 255u
        };
        png_begin(&buf);
        add_ihdr(&buf, 4u, 1u, 8u, 3u, 0u);
        add_chunk(&buf, "PLTE", palette4, sizeof(palette4));
        add_chunk(&buf, "tRNS", trns, sizeof(trns));
        add_idat_raw(&buf, (const uint8_t[]){0u, 0u, 1u, 2u, 3u}, 5u);
        add_iend(&buf);
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode(buf.data, buf.size, &image) == QW_STATUS_OK,
              "8-bit palette decodes");
        expect_image(&image, 4u, 1u, QW_PNG_PIXEL_RGBA32, expected,
                     sizeof(expected), "8-bit palette");
        qwpng_image_release(&image);
        tb_free(&buf);
    }

    /* Palette error cases. */
    {
        uint8_t one_entry[] = {1u, 2u, 3u};

        /* Index 1 with only one palette entry. */
        png_begin(&buf);
        add_ihdr(&buf, 1u, 1u, 1u, 3u, 0u);
        add_chunk(&buf, "PLTE", one_entry, sizeof(one_entry));
        add_idat_raw(&buf, (const uint8_t[]){0u, 0x80u}, 2u);
        add_iend(&buf);
        expect_fail(buf.data, buf.size, QW_STATUS_ERR_FORMAT,
                    "palette index out of range");
        tb_free(&buf);

        /* Palette image without PLTE. */
        png_begin(&buf);
        add_ihdr(&buf, 1u, 1u, 8u, 3u, 0u);
        add_idat_raw(&buf, (const uint8_t[]){0u, 0u}, 2u);
        add_iend(&buf);
        expect_fail(buf.data, buf.size, QW_STATUS_ERR_FORMAT,
                    "palette image without PLTE");
        tb_free(&buf);

        /* PLTE too large for a 1-bit palette. */
        png_begin(&buf);
        add_ihdr(&buf, 1u, 1u, 1u, 3u, 0u);
        add_chunk(&buf, "PLTE", palette, sizeof(palette));
        add_idat_raw(&buf, (const uint8_t[]){0u, 0u}, 2u);
        add_iend(&buf);
        expect_fail(buf.data, buf.size, QW_STATUS_ERR_FORMAT,
                    "PLTE too large for bit depth");
        tb_free(&buf);

        /* tRNS before PLTE for palette colour. */
        {
            uint8_t trns[] = {0u};
            png_begin(&buf);
            add_ihdr(&buf, 1u, 1u, 8u, 3u, 0u);
            add_chunk(&buf, "tRNS", trns, sizeof(trns));
            add_chunk(&buf, "PLTE", palette, sizeof(palette));
            add_idat_raw(&buf, (const uint8_t[]){0u, 0u}, 2u);
            add_iend(&buf);
            expect_fail(buf.data, buf.size, QW_STATUS_ERR_FORMAT,
                        "tRNS before PLTE");
            tb_free(&buf);
        }

        /* PLTE after IDAT. */
        {
            png_begin(&buf);
            add_ihdr(&buf, 1u, 1u, 8u, 3u, 0u);
            add_chunk(&buf, "PLTE", palette, sizeof(palette));
            add_idat_raw(&buf, (const uint8_t[]){0u, 0u}, 2u);
            add_chunk(&buf, "PLTE", palette, sizeof(palette));
            add_iend(&buf);
            expect_fail(buf.data, buf.size, QW_STATUS_ERR_FORMAT,
                        "duplicate PLTE");
            tb_free(&buf);
        }

        /* PLTE on grayscale colour. */
        png_begin(&buf);
        add_ihdr(&buf, 1u, 1u, 8u, 0u, 0u);
        add_chunk(&buf, "PLTE", palette, sizeof(palette));
        add_idat_raw(&buf, (const uint8_t[]){0u, 0u}, 2u);
        add_iend(&buf);
        expect_fail(buf.data, buf.size, QW_STATUS_ERR_FORMAT,
                    "PLTE on grayscale");
        tb_free(&buf);

        /* PLTE length not a multiple of three. */
        png_begin(&buf);
        add_ihdr(&buf, 1u, 1u, 8u, 3u, 0u);
        add_chunk(&buf, "PLTE", palette, 4u);
        add_idat_raw(&buf, (const uint8_t[]){0u, 0u}, 2u);
        add_iend(&buf);
        expect_fail(buf.data, buf.size, QW_STATUS_ERR_FORMAT,
                    "PLTE bad length");
        tb_free(&buf);
    }
}

static void test_low_bit_and_16bit(void)
{
    QwPngImage image;
    TestBuf buf;

    /* 1-bit gray: 0,1,1,0,1,0,0,1 -> 0x69. */
    {
        static const uint8_t expected[] = {
            0u, 255u, 255u, 0u, 255u, 0u, 0u, 255u
        };
        png_begin(&buf);
        add_ihdr(&buf, 8u, 1u, 1u, 0u, 0u);
        add_idat_raw(&buf, (const uint8_t[]){0u, 0x69u}, 2u);
        add_iend(&buf);
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode(buf.data, buf.size, &image) == QW_STATUS_OK,
              "1-bit gray decodes");
        expect_image(&image, 8u, 1u, QW_PNG_PIXEL_GRAY8, expected,
                     sizeof(expected), "1-bit gray");
        qwpng_image_release(&image);
        tb_free(&buf);
    }

    /* 4-bit gray: values 0 and 15. */
    {
        static const uint8_t expected[] = {0u, 255u};
        png_begin(&buf);
        add_ihdr(&buf, 2u, 1u, 4u, 0u, 0u);
        add_idat_raw(&buf, (const uint8_t[]){0u, 0x0Fu}, 2u);
        add_iend(&buf);
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode(buf.data, buf.size, &image) == QW_STATUS_OK,
              "4-bit gray decodes");
        expect_image(&image, 2u, 1u, QW_PNG_PIXEL_GRAY8, expected,
                     sizeof(expected), "4-bit gray");
        qwpng_image_release(&image);
        tb_free(&buf);
    }

    /* 16-bit RGB: samples are rounded to 8 bits (0xFF00 -> 254, 0x00FF -> 1,
     * 0x0001 -> 0), matching Image's historical reduction rule. */
    {
        static const uint8_t expected[] = {
            0x12u, 0x56u, 0x9Au, 0xFEu, 0x01u, 0x00u
        };
        png_begin(&buf);
        add_ihdr(&buf, 2u, 1u, 16u, 2u, 0u);
        add_idat_raw(&buf,
                     (const uint8_t[]){0u,
                                       0x12u, 0x34u, 0x56u, 0x78u, 0x9Au, 0xBCu,
                                       0xFFu, 0x00u, 0x00u, 0xFFu, 0x00u, 0x01u},
                     13u);
        add_iend(&buf);
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode(buf.data, buf.size, &image) == QW_STATUS_OK,
              "16-bit RGB decodes");
        expect_image(&image, 2u, 1u, QW_PNG_PIXEL_RGB24, expected,
                     sizeof(expected), "16-bit RGB");
        qwpng_image_release(&image);
        tb_free(&buf);
    }

    /* 16-bit RGBA and 16-bit gray+alpha. */
    {
        static const uint8_t expected_rgba[] = {0x11u, 0x33u, 0x55u, 0x77u};
        png_begin(&buf);
        add_ihdr(&buf, 1u, 1u, 16u, 6u, 0u);
        add_idat_raw(&buf,
                     (const uint8_t[]){0u,
                                       0x11u, 0x22u, 0x33u, 0x44u, 0x55u, 0x66u,
                                       0x77u, 0x88u},
                     9u);
        add_iend(&buf);
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode(buf.data, buf.size, &image) == QW_STATUS_OK,
              "16-bit RGBA decodes");
        expect_image(&image, 1u, 1u, QW_PNG_PIXEL_RGBA32, expected_rgba,
                     sizeof(expected_rgba), "16-bit RGBA");
        qwpng_image_release(&image);
        tb_free(&buf);

        {
            static const uint8_t expected_ga[] = {
                0xABu, 0xABu, 0xABu, 0x80u
            };
            png_begin(&buf);
            add_ihdr(&buf, 1u, 1u, 16u, 4u, 0u);
            add_idat_raw(&buf,
                         (const uint8_t[]){0u, 0xABu, 0xCDu, 0x80u, 0x80u},
                         5u);
            add_iend(&buf);
            memset(&image, 0, sizeof(image));
            CHECK(qwpng_decode(buf.data, buf.size, &image) == QW_STATUS_OK,
                  "16-bit gray+alpha decodes");
            expect_image(&image, 1u, 1u, QW_PNG_PIXEL_RGBA32, expected_ga,
                         sizeof(expected_ga), "16-bit gray+alpha");
            qwpng_image_release(&image);
            tb_free(&buf);
        }
    }

    /* 16-bit RGB tRNS matching on full samples. */
    {
        static const uint8_t expected[] = {
            0x12u, 0x56u, 0x9Au, 0u, 0x12u, 0x56u, 0x9Au, 255u
        };
        uint8_t trns[6];
        put_u16be(trns, 0x1234u);
        put_u16be(trns + 2u, 0x5678u);
        put_u16be(trns + 4u, 0x9ABCu);
        png_begin(&buf);
        add_ihdr(&buf, 2u, 1u, 16u, 2u, 0u);
        add_chunk(&buf, "tRNS", trns, sizeof(trns));
        add_idat_raw(&buf,
                     (const uint8_t[]){0u,
                                       0x12u, 0x34u, 0x56u, 0x78u, 0x9Au, 0xBCu,
                                       0x12u, 0x34u, 0x56u, 0x78u, 0x9Au, 0xBEu},
                     13u);
        add_iend(&buf);
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode(buf.data, buf.size, &image) == QW_STATUS_OK,
              "16-bit RGB+tRNS decodes");
        expect_image(&image, 2u, 1u, QW_PNG_PIXEL_RGBA32, expected,
                     sizeof(expected), "16-bit RGB+tRNS");
        qwpng_image_release(&image);
        tb_free(&buf);
    }
}

static void pack_samples(uint8_t *row, const uint8_t *samples, size_t count,
                         unsigned bit_depth)
{
    size_t bytes = (count * bit_depth + 7u) / 8u;
    size_t index;
    memset(row, 0, bytes);
    for (index = 0u; index < count; ++index) {
        size_t bit = index * bit_depth;
        unsigned shift = 8u - bit_depth - (unsigned)(bit % 8u);
        row[bit / 8u] |= (uint8_t)(samples[index] << shift);
    }
}

static uint8_t *make_adam7_rgba_raw(const uint8_t *rgba, uint32_t width,
                                    uint32_t height, size_t *out_size)
{
    static const uint32_t x_start[7] = {0u, 4u, 0u, 2u, 0u, 1u, 0u};
    static const uint32_t y_start[7] = {0u, 0u, 4u, 0u, 2u, 0u, 1u};
    static const uint32_t x_step[7] = {8u, 8u, 4u, 4u, 2u, 2u, 1u};
    static const uint32_t y_step[7] = {8u, 8u, 8u, 4u, 4u, 2u, 2u};
    size_t total = 0u;
    size_t position = 0u;
    unsigned pass;
    uint8_t *raw;

    for (pass = 0u; pass < 7u; ++pass) {
        uint32_t pw = width > x_start[pass]
                          ? (width - x_start[pass] + x_step[pass] - 1u) /
                                x_step[pass]
                          : 0u;
        uint32_t ph = height > y_start[pass]
                          ? (height - y_start[pass] + y_step[pass] - 1u) /
                                y_step[pass]
                          : 0u;
        if (pw != 0u && ph != 0u) {
            total += ((size_t)pw * 4u + 1u) * (size_t)ph;
        }
    }
    raw = (uint8_t *)malloc(total);
    if (raw == NULL) {
        return NULL;
    }
    for (pass = 0u; pass < 7u; ++pass) {
        uint32_t pw = width > x_start[pass]
                          ? (width - x_start[pass] + x_step[pass] - 1u) /
                                x_step[pass]
                          : 0u;
        uint32_t ph = height > y_start[pass]
                          ? (height - y_start[pass] + y_step[pass] - 1u) /
                                y_step[pass]
                          : 0u;
        uint32_t py;
        if (pw == 0u || ph == 0u) {
            continue;
        }
        for (py = 0u; py < ph; ++py) {
            uint32_t px;
            raw[position++] = 0u;
            for (px = 0u; px < pw; ++px) {
                uint32_t sx = x_start[pass] + px * x_step[pass];
                uint32_t sy = y_start[pass] + py * y_step[pass];
                memcpy(raw + position,
                       rgba + ((size_t)sy * width + sx) * 4u, 4u);
                position += 4u;
            }
        }
    }
    *out_size = total;
    return raw;
}

static void test_adam7(void)
{
    QwPngImage image;
    TestBuf buf;

    /* 5x5 RGBA, Adam7 interlaced end to end. */
    {
        uint8_t pixels[5u * 5u * 4u];
        uint32_t x;
        uint32_t y;
        uint8_t *raw;
        size_t raw_size = 0u;
        for (y = 0u; y < 5u; ++y) {
            for (x = 0u; x < 5u; ++x) {
                uint8_t *p = pixels + ((size_t)y * 5u + x) * 4u;
                p[0] = (uint8_t)(x * 40u);
                p[1] = (uint8_t)(y * 50u);
                p[2] = (uint8_t)((x + y) * 20u);
                p[3] = (uint8_t)(x * 7u + y * 11u);
            }
        }
        raw = make_adam7_rgba_raw(pixels, 5u, 5u, &raw_size);
        CHECK(raw != NULL, "Adam7 raw built");
        if (raw != NULL) {
            png_begin(&buf);
            add_ihdr(&buf, 5u, 5u, 8u, 6u, 1u);
            add_idat_raw(&buf, raw, raw_size);
            add_iend(&buf);
            free(raw);
            CHECK(!buf.failed, "Adam7 RGBA fixture built");
            memset(&image, 0, sizeof(image));
            CHECK(qwpng_decode(buf.data, buf.size, &image) == QW_STATUS_OK,
                  "Adam7 RGBA decodes");
            expect_image(&image, 5u, 5u, QW_PNG_PIXEL_RGBA32, pixels,
                         sizeof(pixels), "Adam7 RGBA");
            qwpng_image_release(&image);
            tb_free(&buf);
        }
    }

    /* 3x3 4-bit gray, Adam7 interlaced. */
    {
        static const uint8_t values[9] = {0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u};
        static const uint32_t x_start[7] = {0u, 4u, 0u, 2u, 0u, 1u, 0u};
        static const uint32_t y_start[7] = {0u, 0u, 4u, 0u, 2u, 0u, 1u};
        static const uint32_t x_step[7] = {8u, 8u, 4u, 4u, 2u, 2u, 1u};
        static const uint32_t y_step[7] = {8u, 8u, 8u, 4u, 4u, 2u, 2u};
        uint8_t expected[9];
        TestBuf rawbuf;
        unsigned pass;
        size_t index;

        for (index = 0u; index < 9u; ++index) {
            expected[index] = (uint8_t)(values[index] * 17u);
        }
        tb_init(&rawbuf);
        for (pass = 0u; pass < 7u; ++pass) {
            uint32_t pw = 3u > x_start[pass]
                              ? (3u - x_start[pass] + x_step[pass] - 1u) /
                                    x_step[pass]
                              : 0u;
            uint32_t ph = 3u > y_start[pass]
                              ? (3u - y_start[pass] + y_step[pass] - 1u) /
                                    y_step[pass]
                              : 0u;
            uint32_t py;
            if (pw == 0u || ph == 0u) {
                continue;
            }
            for (py = 0u; py < ph; ++py) {
                uint8_t samples[3];
                uint8_t packed[3];
                uint32_t px;
                size_t row_bytes = ((size_t)pw * 4u + 7u) / 8u;
                for (px = 0u; px < pw; ++px) {
                    uint32_t sx = x_start[pass] + px * x_step[pass];
                    uint32_t sy = y_start[pass] + py * y_step[pass];
                    samples[px] = values[(size_t)sy * 3u + sx];
                }
                pack_samples(packed, samples, pw, 4u);
                {
                    uint8_t filter = 0u;
                    tb_append(&rawbuf, &filter, 1u);
                    tb_append(&rawbuf, packed, row_bytes);
                }
            }
        }
        png_begin(&buf);
        add_ihdr(&buf, 3u, 3u, 4u, 0u, 1u);
        add_idat_raw(&buf, rawbuf.data, rawbuf.size);
        add_iend(&buf);
        tb_free(&rawbuf);
        CHECK(!buf.failed, "Adam7 gray4 fixture built");
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode(buf.data, buf.size, &image) == QW_STATUS_OK,
              "Adam7 4-bit gray decodes");
        expect_image(&image, 3u, 3u, QW_PNG_PIXEL_GRAY8, expected,
                     sizeof(expected), "Adam7 4-bit gray");
        qwpng_image_release(&image);
        tb_free(&buf);
    }
}

static void test_crc_and_chunk_validation(void)
{
    TestBuf valid;
    TestBuf buf;
    static const uint8_t rgba[] = {255u, 0u, 0u, 255u, 0u, 255u, 0u, 0u};

    build_rgba8(&valid, 2u, 1u, rgba);
    CHECK(!valid.failed, "valid RGBA fixture built");

    /* CRC mismatch is rejected for every chunk type. */
    {
        static const char *const types[] = {"IHDR", "IDAT", "IEND"};
        size_t index;
        for (index = 0u; index < sizeof(types) / sizeof(types[0]); ++index) {
            TestBuf copy;
            char label[64];
            if (!tb_copy(&copy, &valid)) {
                CHECK(0, "copy fixture");
                continue;
            }
            CHECK(flip_chunk_crc(&copy, types[index]),
                  "found chunk to corrupt");
            snprintf(label, sizeof(label), "CRC mismatch on %s", types[index]);
            expect_fail(copy.data, copy.size, QW_STATUS_ERR_FORMAT, label);
            tb_free(&copy);
        }
    }

    /* Unknown ancillary chunk with a bad CRC is still rejected. */
    {
        png_begin(&buf);
        add_ihdr(&buf, 2u, 1u, 8u, 6u, 0u);
        add_chunk(&buf, "teSt", (const uint8_t *)"abc", 3u);
        CHECK(flip_chunk_crc(&buf, "teSt"), "found ancillary chunk");
        add_idat_raw(&buf, (const uint8_t[]){0u, 255u, 0u, 0u, 255u,
                                             0u, 255u, 0u, 0u}, 9u);
        add_iend(&buf);
        expect_fail(buf.data, buf.size, QW_STATUS_ERR_FORMAT,
                    "bad CRC on unknown ancillary chunk");
        tb_free(&buf);
    }

    /* Unknown ancillary chunk with a valid CRC is skipped. */
    {
        QwPngImage image;
        png_begin(&buf);
        add_ihdr(&buf, 2u, 1u, 8u, 6u, 0u);
        add_chunk(&buf, "teSt", (const uint8_t *)"abc", 3u);
        add_idat_raw(&buf, (const uint8_t[]){0u, 255u, 0u, 0u, 255u,
                                             0u, 255u, 0u, 0u}, 9u);
        add_iend(&buf);
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode(buf.data, buf.size, &image) == QW_STATUS_OK,
              "unknown ancillary chunk accepted");
        expect_image(&image, 2u, 1u, QW_PNG_PIXEL_RGBA32, rgba,
                     sizeof(rgba), "unknown ancillary chunk");
        qwpng_image_release(&image);
        tb_free(&buf);
    }

    /* Unknown critical chunk, invalid chunk type, ordering errors. */
    {
        png_begin(&buf);
        add_ihdr(&buf, 1u, 1u, 8u, 0u, 0u);
        add_chunk(&buf, "TeSt", NULL, 0u);
        add_idat_raw(&buf, (const uint8_t[]){0u, 0u}, 2u);
        add_iend(&buf);
        expect_fail(buf.data, buf.size, QW_STATUS_ERR_UNSUPPORTED,
                    "unknown critical chunk");
        tb_free(&buf);

        png_begin(&buf);
        add_ihdr(&buf, 1u, 1u, 8u, 0u, 0u);
        add_chunk(&buf, "tEst", NULL, 0u);
        add_idat_raw(&buf, (const uint8_t[]){0u, 0u}, 2u);
        add_iend(&buf);
        expect_fail(buf.data, buf.size, QW_STATUS_ERR_FORMAT,
                    "invalid reserved chunk-type bit");
        tb_free(&buf);

        png_begin(&buf);
        add_chunk(&buf, "teSt", NULL, 0u);
        add_ihdr(&buf, 1u, 1u, 8u, 0u, 0u);
        add_idat_raw(&buf, (const uint8_t[]){0u, 0u}, 2u);
        add_iend(&buf);
        expect_fail(buf.data, buf.size, QW_STATUS_ERR_FORMAT,
                    "IHDR not first");
        tb_free(&buf);

        png_begin(&buf);
        add_ihdr(&buf, 1u, 1u, 8u, 0u, 0u);
        add_ihdr(&buf, 1u, 1u, 8u, 0u, 0u);
        add_idat_raw(&buf, (const uint8_t[]){0u, 0u}, 2u);
        add_iend(&buf);
        expect_fail(buf.data, buf.size, QW_STATUS_ERR_FORMAT,
                    "duplicate IHDR");
        tb_free(&buf);

        png_begin(&buf);
        add_ihdr(&buf, 1u, 1u, 8u, 0u, 0u);
        add_idat_raw(&buf, (const uint8_t[]){0u, 0u}, 2u);
        expect_fail(buf.data, buf.size, QW_STATUS_ERR_FORMAT,
                    "missing IEND");
        tb_free(&buf);

        png_begin(&buf);
        add_ihdr(&buf, 1u, 1u, 8u, 0u, 0u);
        add_idat_raw(&buf, (const uint8_t[]){0u, 0u}, 2u);
        add_chunk(&buf, "IEND", (const uint8_t[]){0u}, 1u);
        expect_fail(buf.data, buf.size, QW_STATUS_ERR_FORMAT,
                    "non-empty IEND");
        tb_free(&buf);

        png_begin(&buf);
        add_ihdr(&buf, 1u, 1u, 8u, 0u, 0u);
        add_idat_raw(&buf, (const uint8_t[]){0u, 0u}, 2u);
        add_iend(&buf);
        tb_append(&buf, (const uint8_t[]){0u}, 1u);
        expect_fail(buf.data, buf.size, QW_STATUS_ERR_FORMAT,
                    "trailing bytes after IEND");
        tb_free(&buf);

        png_begin(&buf);
        add_chunk(&buf, "IDAT", (const uint8_t[]){0u}, 1u);
        add_ihdr(&buf, 1u, 1u, 8u, 0u, 0u);
        add_iend(&buf);
        expect_fail(buf.data, buf.size, QW_STATUS_ERR_FORMAT,
                    "IDAT before IHDR");
        tb_free(&buf);

        /* Non-consecutive IDAT chunks. */
        {
            uint8_t *zlib;
            size_t zsize = 0u;
            zlib = compress_zlib((const uint8_t[]){0u, 0u}, 2u, &zsize);
            CHECK(zlib != NULL && zsize >= 2u, "compressed split stream");
            if (zlib != NULL && zsize >= 2u) {
                png_begin(&buf);
                add_ihdr(&buf, 1u, 1u, 8u, 0u, 0u);
                add_chunk(&buf, "IDAT", zlib, zsize / 2u);
                add_chunk(&buf, "teSt", NULL, 0u);
                add_chunk(&buf, "IDAT", zlib + zsize / 2u, zsize - zsize / 2u);
                add_iend(&buf);
                expect_fail(buf.data, buf.size, QW_STATUS_ERR_FORMAT,
                            "non-consecutive IDAT chunks");
                tb_free(&buf);
            }
            free(zlib);
        }

        /* No IDAT at all. */
        png_begin(&buf);
        add_ihdr(&buf, 1u, 1u, 8u, 0u, 0u);
        add_chunk(&buf, "IDAT", NULL, 0u);
        add_iend(&buf);
        expect_fail(buf.data, buf.size, QW_STATUS_ERR_FORMAT,
                    "empty IDAT stream");
        tb_free(&buf);

        /* tRNS after IDAT. */
        {
            uint8_t trns[2] = {0u, 0u};
            png_begin(&buf);
            add_ihdr(&buf, 1u, 1u, 8u, 0u, 0u);
            add_idat_raw(&buf, (const uint8_t[]){0u, 0u}, 2u);
            add_chunk(&buf, "tRNS", trns, sizeof(trns));
            add_iend(&buf);
            expect_fail(buf.data, buf.size, QW_STATUS_ERR_FORMAT,
                        "tRNS after IDAT");
            tb_free(&buf);
        }
    }

    /* Invalid IHDR fields. */
    {
        static const uint32_t dims[][2] = {{0u, 1u}, {1u, 0u}};
        static const uint8_t bad_combos[][2] = {
            {8u, 1u}, {8u, 5u}, {8u, 7u}, {4u, 2u}, {16u, 3u}, {3u, 0u}
        };
        size_t index;
        for (index = 0u; index < sizeof(dims) / sizeof(dims[0]); ++index) {
            png_begin(&buf);
            add_ihdr(&buf, dims[index][0], dims[index][1], 8u, 0u, 0u);
            add_idat_raw(&buf, (const uint8_t[]){0u, 0u}, 2u);
            add_iend(&buf);
            expect_fail(buf.data, buf.size, QW_STATUS_ERR_FORMAT,
                        "zero IHDR dimension");
            tb_free(&buf);
        }
        for (index = 0u; index < sizeof(bad_combos) / sizeof(bad_combos[0]);
             ++index) {
            png_begin(&buf);
            add_ihdr(&buf, 1u, 1u, bad_combos[index][0],
                     bad_combos[index][1], 0u);
            add_idat_raw(&buf, (const uint8_t[]){0u, 0u}, 2u);
            add_iend(&buf);
            expect_fail(buf.data, buf.size, QW_STATUS_ERR_FORMAT,
                        "invalid colour type / bit depth");
            tb_free(&buf);
        }
        png_begin(&buf);
        add_ihdr_fields(&buf, 1u, 1u, 8u, 0u, 1u, 0u, 0u);
        add_idat_raw(&buf, (const uint8_t[]){0u, 0u}, 2u);
        add_iend(&buf);
        expect_fail(buf.data, buf.size, QW_STATUS_ERR_UNSUPPORTED,
                    "unsupported compression method");
        tb_free(&buf);

        png_begin(&buf);
        add_ihdr_fields(&buf, 1u, 1u, 8u, 0u, 0u, 1u, 0u);
        add_idat_raw(&buf, (const uint8_t[]){0u, 0u}, 2u);
        add_iend(&buf);
        expect_fail(buf.data, buf.size, QW_STATUS_ERR_UNSUPPORTED,
                    "unsupported filter method");
        tb_free(&buf);

        png_begin(&buf);
        add_ihdr_fields(&buf, 1u, 1u, 8u, 0u, 0u, 0u, 2u);
        add_idat_raw(&buf, (const uint8_t[]){0u, 0u}, 2u);
        add_iend(&buf);
        expect_fail(buf.data, buf.size, QW_STATUS_ERR_UNSUPPORTED,
                    "unsupported interlace method");
        tb_free(&buf);
    }

    /* Bad zlib streams and bad scanline filter. */
    {
        TestBuf copy;

        /* Corrupt the zlib header and still fix the IDAT CRC. */
        CHECK(tb_copy(&copy, &valid), "copy valid fixture");
        CHECK(mutate_chunk_crc_covered_byte(&copy, "IDAT", 0u, 0xFFu),
              "corrupt zlib header");
        expect_fail(copy.data, copy.size, QW_STATUS_ERR_FORMAT,
                    "corrupt zlib header");
        tb_free(&copy);

        /* Corrupt the Adler-32 trailer and still fix the IDAT CRC. */
        {
            size_t position = 0u;
            uint32_t length;
            CHECK(tb_copy(&copy, &valid), "copy valid fixture");
            CHECK(find_chunk(&copy, "IDAT", &position), "find IDAT");
            length = read_u32be(copy.data + position);
            CHECK(mutate_chunk_crc_covered_byte(&copy, "IDAT",
                                                (size_t)length - 1u, 0xFFu),
                  "corrupt Adler-32");
            expect_fail(copy.data, copy.size, QW_STATUS_ERR_FORMAT,
                        "corrupt Adler-32");
            tb_free(&copy);
        }

        /* Valid zlib stream that inflates to fewer bytes than IHDR requires. */
        png_begin(&buf);
        add_ihdr(&buf, 2u, 2u, 8u, 0u, 0u);
        add_idat_raw(&buf, (const uint8_t[]){0u, 0u}, 2u);
        add_iend(&buf);
        expect_fail(buf.data, buf.size, QW_STATUS_ERR_FORMAT,
                    "inflated size mismatch");
        tb_free(&buf);

        /* Invalid scanline filter type. */
        png_begin(&buf);
        add_ihdr(&buf, 1u, 1u, 8u, 0u, 0u);
        add_idat_raw(&buf, (const uint8_t[]){5u, 0u}, 2u);
        add_iend(&buf);
        expect_fail(buf.data, buf.size, QW_STATUS_ERR_FORMAT,
                    "invalid scanline filter");
        tb_free(&buf);
    }

    /* Truncation at every cut point must fail cleanly. */
    {
        size_t cut;
        for (cut = 1u; cut < valid.size; ++cut) {
            QwPngImage image;
            QwStatus status;
            memset(&image, 0, sizeof(image));
            status = qwpng_decode(valid.data, cut, &image);
            if (status == QW_STATUS_OK) {
                fprintf(stderr, "FAIL: truncated RGBA stream decoded at %zu\n",
                        cut);
                failures++;
                qwpng_image_release(&image);
            } else if (image.pixels != NULL || image.size != 0u) {
                fprintf(stderr, "FAIL: truncated stream left output at %zu\n",
                        cut);
                failures++;
                qwpng_image_release(&image);
            }
        }
    }

    /* peek_dimensions mirrors structural validation. */
    {
        uint32_t width = 0u;
        uint32_t height = 0u;
        TestBuf copy;
        CHECK(qwpng_peek_dimensions(valid.data, valid.size, &width, &height) ==
                  QW_STATUS_OK,
              "peek valid dimensions");
        CHECK(width == 2u && height == 1u, "peek returns IHDR size");
        CHECK(tb_copy(&copy, &valid), "copy for peek");
        CHECK(flip_chunk_crc(&copy, "IHDR"), "corrupt IHDR CRC for peek");
        width = 99u;
        height = 99u;
        CHECK(qwpng_peek_dimensions(copy.data, copy.size, &width, &height) ==
                  QW_STATUS_ERR_FORMAT,
              "peek rejects bad CRC");
        CHECK(width == 0u && height == 0u, "peek resets dimensions on error");
        tb_free(&copy);
    }

    tb_free(&valid);
}

int main(void)
{
    test_probe_and_release();
    test_evidence_samples();
    test_gray_alpha_and_trns();
    test_palette();
    test_low_bit_and_16bit();
    test_adam7();
    test_crc_and_chunk_validation();
    if (failures != 0) {
        fprintf(stderr, "png codec decode: %d check(s) failed\n", failures);
        return 1;
    }
    puts("png codec decode: ok");
    return 0;
}
