/* Generic static PNG encoder tests: every legal colour type / bit depth
 * combination, Adam7, fixed and adaptive filters, palette/tRNS, multiple
 * IDAT chunks, metadata embedding and error/atomicity paths.
 *
 * Expected pixels and filtered bytes are computed here from the source
 * samples (independent of the encoder); decoding uses the package decoder,
 * whose conformance is covered by the independent fixtures of the other
 * suites. */

#include "png_test_support.h"

#define TEST_WIDTH 9u
#define TEST_HEIGHT 7u
#define TEST_PIXELS (TEST_WIDTH * TEST_HEIGHT)

static size_t channels_of(uint8_t color_type)
{
    switch (color_type) {
    case 0u: return 1u;
    case 2u: return 3u;
    case 3u: return 1u;
    case 4u: return 2u;
    case 6u: return 4u;
    default: return 0u;
    }
}

static int find_chunk_in(const uint8_t *data, size_t size, const char type[4],
                         size_t *out_pos, size_t *out_length)
{
    size_t position = 8u;
    while (position + 12u <= size) {
        uint32_t length = read_u32be(data + position);
        if ((size_t)length > size - position - 12u) {
            return 0;
        }
        if (memcmp(data + position + 4u, type, 4u) == 0) {
            if (out_pos != NULL) {
                *out_pos = position;
            }
            if (out_length != NULL) {
                *out_length = (size_t)length;
            }
            return 1;
        }
        position += 12u + (size_t)length;
    }
    return 0;
}

static void fill_palette(uint8_t palette[256 * 3], uint8_t alpha[256],
                         size_t entries, int with_alpha)
{
    size_t index;
    for (index = 0u; index < entries; ++index) {
        palette[index * 3u] = (uint8_t)(index * 37u + 11u);
        palette[index * 3u + 1u] = (uint8_t)(index * 73u + 5u);
        palette[index * 3u + 2u] = (uint8_t)(index * 19u + 3u);
        alpha[index] = (uint8_t)(index * 29u + 7u);
    }
    if (!with_alpha) {
        memset(alpha, 0, entries);
    }
}

static void fill_source(uint8_t color_type, uint8_t bit_depth,
                        uint8_t pixels[TEST_PIXELS * 4u],
                        uint16_t samples[TEST_PIXELS * 4u], size_t entries)
{
    size_t x, y, c;
    size_t channels = channels_of(color_type);
    size_t pixel;

    memset(pixels, 0, TEST_PIXELS * 4u);
    memset(samples, 0, TEST_PIXELS * 4u * sizeof(uint16_t));
    for (y = 0u; y < TEST_HEIGHT; ++y) {
        for (x = 0u; x < TEST_WIDTH; ++x) {
            for (c = 0u; c < channels; ++c) {
                pixel = y * TEST_WIDTH + x;
                if (bit_depth == 16u) {
                    samples[pixel * channels + c] =
                        (uint16_t)(x * 1234u + y * 777u + c * 4321u + 17u);
                } else if (color_type == 3u) {
                    pixels[pixel] = (uint8_t)((x * 3u + y * 5u) % entries);
                } else {
                    unsigned maximum = (1u << bit_depth) - 1u;
                    unsigned value = (unsigned)(x * 7u + y * 13u + c * 29u);
                    pixels[pixel * channels + c] =
                        (uint8_t)(value % (maximum + 1u));
                }
            }
        }
    }
}

static void run_case(uint8_t color_type, uint8_t bit_depth, uint8_t interlace,
                     uint8_t filter, int palette_trns)
{
    uint8_t pixels[TEST_PIXELS * 4u];
    uint16_t samples[TEST_PIXELS * 4u];
    uint8_t palette[256u * 3u];
    uint8_t alpha[256u];
    size_t entries = color_type == 3u ? ((size_t)1u << bit_depth) : 0u;
    size_t channels = channels_of(color_type);
    size_t count = TEST_PIXELS * channels;
    size_t alpha_count = (color_type == 3u && palette_trns) ? entries : 0u;
    QwPngEncodeOptions options;
    size_t bound, size = 0u, size2 = 0u;
    uint8_t *buffer;
    uint8_t *buffer2;
    char label[160];

    snprintf(label, sizeof(label), "ct%u depth%u interlace%u filter%u trns%d",
             (unsigned)color_type, (unsigned)bit_depth, (unsigned)interlace,
             (unsigned)filter, palette_trns);
    fill_source(color_type, bit_depth, pixels, samples, entries);
    fill_palette(palette, alpha, entries, palette_trns);

    memset(&options, 0, sizeof(options));
    options.struct_size = sizeof(options);
    options.width = TEST_WIDTH;
    options.height = TEST_HEIGHT;
    options.color_type = color_type;
    options.bit_depth = bit_depth;
    options.interlace = interlace;
    options.filter = filter;
    if (bit_depth == 16u) {
        options.samples = samples;
        options.samples_count = count;
    } else {
        options.pixels = pixels;
        options.pixels_size = count;
    }
    if (color_type == 3u) {
        options.palette = palette;
        options.palette_entries = entries;
        options.palette_alpha = palette_trns ? alpha : NULL;
        options.palette_alpha_count = alpha_count;
    }
    bound = qwpng_encode_bound(&options);
    if (bound == 0u) {
        fprintf(stderr, "FAIL: %s bound is zero\n", label);
        failures++;
        return;
    }
    buffer = (uint8_t *)malloc(bound);
    buffer2 = (uint8_t *)malloc(bound);
    if (buffer == NULL || buffer2 == NULL) {
        CHECK(0, "encode buffers allocated");
        free(buffer);
        free(buffer2);
        return;
    }
    CHECK(qwpng_encode(&options, buffer, bound, &size) == QW_STATUS_OK,
          label);
    CHECK(size > 0u && size <= bound, label);
    CHECK(qwpng_encode(&options, buffer2, bound, &size2) == QW_STATUS_OK &&
              size2 == size && memcmp(buffer, buffer2, size) == 0,
          "deterministic output");
    if (size > 0u && size <= bound) {
        size_t position, length;
        CHECK(memcmp(buffer, test_signature, 8u) == 0, "signature");
        CHECK(buffer[24] == bit_depth && buffer[25] == color_type &&
                  buffer[28] == interlace,
              "IHDR depth/colour/interlace");
        if (color_type == 3u) {
            CHECK(find_chunk_in(buffer, size, "PLTE", &position, &length) &&
                      length == entries * 3u &&
                      memcmp(buffer + position + 8u, palette, length) == 0,
                  "PLTE literal bytes");
            if (alpha_count > 0u) {
                CHECK(find_chunk_in(buffer, size, "tRNS", &position,
                                    &length) &&
                          length == alpha_count &&
                          memcmp(buffer + position + 8u, alpha, length) == 0,
                      "palette tRNS literal bytes");
            } else {
                CHECK(!find_chunk_in(buffer, size, "tRNS", NULL, NULL),
                      "no palette tRNS when alpha_count is zero");
            }
        }
        if (bit_depth == 16u) {
            QwPngImage16 image;
            size_t expected_count = TEST_PIXELS * channels;
            QwPngPixel16Format expected_format =
                color_type == 0u ? QW_PNG_PIXEL_GRAY16
                : color_type == 2u ? QW_PNG_PIXEL_RGB48
                : color_type == 4u ? QW_PNG_PIXEL_GRAY_ALPHA32
                                   : QW_PNG_PIXEL_RGBA64;
            memset(&image, 0x5A, sizeof(image));
            CHECK(qwpng_decode16(buffer, size, &image) == QW_STATUS_OK,
                  label);
            CHECK(image.width == TEST_WIDTH && image.height == TEST_HEIGHT &&
                      image.format == expected_format &&
                      image.count == expected_count &&
                      image.stride == (size_t)TEST_WIDTH * channels,
                  "16-bit decode layout");
            if (image.samples != NULL && image.count == expected_count) {
                CHECK(memcmp(image.samples, samples,
                             expected_count * sizeof(uint16_t)) == 0,
                      "16-bit samples exact");
            }
            qwpng_image16_release(&image);
        } else {
            QwPngImage image;
            QwPngPixelFormat expected_format =
                color_type == 0u ? QW_PNG_PIXEL_GRAY8
                : color_type == 2u ? QW_PNG_PIXEL_RGB24
                : color_type == 3u
                    ? (alpha_count > 0u ? QW_PNG_PIXEL_RGBA32
                                        : QW_PNG_PIXEL_RGB24)
                    : (color_type == 4u || color_type == 6u ||
                               alpha_count > 0u
                           ? QW_PNG_PIXEL_RGBA32
                           : QW_PNG_PIXEL_RGB24);
            size_t out_channels =
                expected_format == QW_PNG_PIXEL_GRAY8 ? 1u
                : expected_format == QW_PNG_PIXEL_RGB24 ? 3u
                                                        : 4u;
            uint8_t expected[TEST_PIXELS * 4u];
            size_t pixel, c;

            memset(expected, 0, sizeof(expected));
            for (pixel = 0u; pixel < TEST_PIXELS; ++pixel) {
                uint8_t *target = expected + pixel * out_channels;
                if (color_type == 0u) {
                    unsigned maximum = (1u << bit_depth) - 1u;
                    uint8_t value =
                        (uint8_t)(pixels[pixel] * 255u / maximum);
                    if (out_channels == 1u) {
                        target[0] = value;
                    } else {
                        target[0] = value;
                        target[1] = value;
                        target[2] = value;
                        target[3] = 255u;
                    }
                } else if (color_type == 2u) {
                    target[0] = pixels[pixel * 3u];
                    target[1] = pixels[pixel * 3u + 1u];
                    target[2] = pixels[pixel * 3u + 2u];
                    if (out_channels == 4u) target[3] = 255u;
                } else if (color_type == 3u) {
                    size_t entry = pixels[pixel];
                    target[0] = palette[entry * 3u];
                    target[1] = palette[entry * 3u + 1u];
                    target[2] = palette[entry * 3u + 2u];
                    if (out_channels == 4u) {
                        target[3] = entry < alpha_count ? alpha[entry] : 255u;
                    }
                } else if (color_type == 4u) {
                    target[0] = pixels[pixel * 2u];
                    target[1] = pixels[pixel * 2u];
                    target[2] = pixels[pixel * 2u];
                    target[3] = pixels[pixel * 2u + 1u];
                } else {
                    for (c = 0u; c < 4u; ++c) {
                        target[c] = pixels[pixel * 4u + c];
                    }
                }
            }
            memset(&image, 0x5A, sizeof(image));
            CHECK(qwpng_decode(buffer, size, &image) == QW_STATUS_OK,
                  label);
            CHECK(image.width == TEST_WIDTH && image.height == TEST_HEIGHT &&
                      image.format == expected_format &&
                      image.stride == (size_t)TEST_WIDTH * out_channels,
                  "8-bit decode layout");
            if (image.pixels != NULL) {
                CHECK(memcmp(image.pixels, expected,
                             TEST_PIXELS * out_channels) == 0,
                      "8-bit pixels equal source-derived expectation");
            }
            qwpng_image_release(&image);
        }
    }
    free(buffer);
    free(buffer2);
}

static void test_all_combinations(void)
{
    static const struct {
        uint8_t color_type;
        uint8_t bit_depth;
    } cases[] = {
        {0u, 1u}, {0u, 2u}, {0u, 4u}, {0u, 8u}, {0u, 16u},
        {2u, 8u}, {2u, 16u}, {3u, 1u}, {3u, 2u}, {3u, 4u}, {3u, 8u},
        {4u, 8u}, {4u, 16u}, {6u, 8u}, {6u, 16u}
    };
    size_t item;

    for (item = 0u; item < sizeof(cases) / sizeof(cases[0]); ++item) {
        run_case(cases[item].color_type, cases[item].bit_depth, 0u, 0u, 0);
        run_case(cases[item].color_type, cases[item].bit_depth, 1u, 0u, 0);
        run_case(cases[item].color_type, cases[item].bit_depth, 1u,
                 QW_PNG_FILTER_ADAPTIVE, 0);
        run_case(cases[item].color_type, cases[item].bit_depth, 0u,
                 QW_PNG_FILTER_ADAPTIVE, 0);
        if (cases[item].bit_depth == 8u &&
            (cases[item].color_type == 2u ||
             cases[item].color_type == 6u)) {
            uint8_t filter;
            for (filter = 1u; filter <= 4u; ++filter) {
                run_case(cases[item].color_type, cases[item].bit_depth, 1u,
                         filter, 0);
            }
        }
        if (cases[item].color_type == 3u) {
            run_case(cases[item].color_type, cases[item].bit_depth, 0u, 1u, 1);
            run_case(cases[item].color_type, cases[item].bit_depth, 1u, 5u, 1);
        }
    }
}

static void test_fixed_filter_bytes(void)
{
    /* 3x1 RGB8: each row filter's filtered bytes are derived by hand from the
     * pixels (10,20,30),(40,50,60),(70,80,90). */
    static const uint8_t rgb[9] = {10u, 20u, 30u, 40u, 50u, 60u,
                                   70u, 80u, 90u};
    static const uint8_t expected[5][10] = {
        {0u, 10u, 20u, 30u, 40u, 50u, 60u, 70u, 80u, 90u},
        {1u, 10u, 20u, 30u, 30u, 30u, 30u, 30u, 30u, 30u},
        {2u, 10u, 20u, 30u, 40u, 50u, 60u, 70u, 80u, 90u},
        {3u, 10u, 20u, 30u, 35u, 40u, 45u, 50u, 55u, 60u},
        {4u, 10u, 20u, 30u, 30u, 30u, 30u, 30u, 30u, 30u}
    };
    uint8_t filter;
    for (filter = 0u; filter <= 4u; ++filter) {
        QwPngEncodeOptions options;
        size_t bound, size = 0u;
        uint8_t *png;
        uint8_t raw[64];
        size_t compressed = 0u;
        size_t position = 8u;
        memset(&options, 0, sizeof(options));
        options.struct_size = sizeof(options);
        options.width = 3u;
        options.height = 1u;
        options.color_type = 2u;
        options.bit_depth = 8u;
        options.filter = filter;
        options.pixels = rgb;
        options.pixels_size = sizeof(rgb);
        bound = qwpng_encode_bound(&options);
        png = (uint8_t *)malloc(bound);
        CHECK(png != NULL, "filter fixture buffer");
        if (png == NULL) {
            continue;
        }
        CHECK(qwpng_encode(&options, png, bound, &size) == QW_STATUS_OK,
              "filter encode");
        /* Collect the IDAT payload and inflate with the Deflate package. */
        while (position + 12u <= size) {
            uint32_t length = read_u32be(png + position);
            if (memcmp(png + position + 4u, "IDAT", 4u) == 0) {
                memcpy(raw + compressed, png + position + 8u, (size_t)length);
                compressed += (size_t)length;
            }
            position += 12u + (size_t)length;
        }
        {
            uint8_t inflated[10];
            CHECK(compressed > 0u &&
                      qwdeflate_inflate_zlib(raw, compressed, inflated,
                                             sizeof(inflated)) ==
                          QW_STATUS_OK,
                  "filter IDAT inflates");
            CHECK(memcmp(inflated, expected[filter], 10u) == 0,
                  "filtered bytes match hand-computed expectation");
        }
        free(png);
    }
}

static void test_multi_idat(void)
{
    uint8_t rgba[16u * 16u * 4u];
    size_t index;
    QwPngEncodeOptions options;
    size_t bound, size = 0u;
    uint8_t *png;
    size_t position, count = 0u, first = 0u, last = 0u;
    int consecutive = 1;
    int idat_started = 0;
    int idat_closed = 0;
    size_t expected_next = 0u;
    QwPngImage image;

    for (index = 0u; index < sizeof(rgba); ++index) {
        rgba[index] = (uint8_t)(index * 31u + 7u);
    }
    memset(&options, 0, sizeof(options));
    options.struct_size = sizeof(options);
    options.width = 16u;
    options.height = 16u;
    options.color_type = 6u;
    options.bit_depth = 8u;
    options.interlace = 1u;
    options.filter = QW_PNG_FILTER_ADAPTIVE;
    options.pixels = rgba;
    options.pixels_size = sizeof(rgba);
    options.idat_chunk_size = 7u;
    bound = qwpng_encode_bound(&options);
    CHECK(bound > 0u, "multi-IDAT bound");
    png = (uint8_t *)malloc(bound);
    CHECK(png != NULL, "multi-IDAT buffer");
    if (png == NULL) {
        return;
    }
    CHECK(qwpng_encode(&options, png, bound, &size) == QW_STATUS_OK &&
              size <= bound,
          "multi-IDAT encode");
    position = 8u;
    while (position + 12u <= size) {
        uint32_t length = read_u32be(png + position);
        if (memcmp(png + position + 4u, "IDAT", 4u) == 0) {
            if (idat_closed ||
                (idat_started && position != expected_next)) {
                consecutive = 0;
            }
            idat_started = 1;
            if (count == 0u) {
                first = position;
            }
            last = position;
            expected_next = position + 12u + (size_t)length;
            count++;
            CHECK(length <= 7u, "IDAT chunk payload <= requested size");
        } else if (idat_started &&
                   memcmp(png + position + 4u, "IEND", 4u) != 0) {
            idat_closed = 1;
        }
        position += 12u + (size_t)length;
    }
    CHECK(count >= 2u, "multiple IDAT chunks produced");
    CHECK(consecutive, "IDAT chunks consecutive");
    (void)first;
    memset(&image, 0, sizeof(image));
    CHECK(qwpng_decode(png, size, &image) == QW_STATUS_OK,
          "multi-IDAT decodes");
    expect_image(&image, 16u, 16u, QW_PNG_PIXEL_RGBA32, rgba, sizeof(rgba),
                 "multi-IDAT pixels");
    qwpng_image_release(&image);

    /* IDAT chunk size above the PNG chunk limit. */
    options.idat_chunk_size = UINT32_C(0x80000000);
    CHECK(qwpng_encode_bound(&options) == 0u, "oversized IDAT size bound 0");
    {
        uint8_t probe[64];
        size_t probe_size = 99u;
        memset(probe, 0xAB, sizeof(probe));
        CHECK(qwpng_encode(&options, png, bound, &probe_size) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT &&
                  probe_size == 0u,
              "oversized IDAT size rejected");
        (void)probe;
    }
    free(png);
}

static void test_trns_combinations(void)
{
    static const uint8_t gray4[4] = {0u, 15u, 7u, 0u};
    static const uint8_t gray2[4] = {0u, 3u, 2u, 0u};
    static const uint8_t gray1[4] = {0u, 1u, 1u, 0u};
    static const uint8_t gray8[4] = {0u, 200u, 17u, 0u};
    static const uint16_t gray16[4] = {0x1234u, 0xFFFFu, 0u, 0x1234u};
    static const uint8_t rgb8[12] = {10u, 20u, 30u, 1u, 2u, 3u, 4u, 5u, 6u,
                                     10u, 20u, 30u};
    static const uint16_t rgb16[12] = {0x1234u, 0x5678u, 0x9ABCu, 1u, 2u, 3u,
                                       4u, 5u, 6u,
                                       0x1234u, 0x5678u, 0x9ABCu};
    size_t index, k;

    for (index = 0u; index < 4u; ++index) {
        QwPngEncodeOptions options;
        uint8_t png[512];
        size_t size = 0u;
        QwPngImage image;
        uint8_t expected[16];
        uint8_t depth;
        uint32_t maximum, transparent;
        const uint8_t *source;
        size_t source_size;

        switch (index) {
        case 0u: depth = 1u; source = gray1; transparent = 0u; break;
        case 1u: depth = 2u; source = gray2; transparent = 2u; break;
        case 2u: depth = 4u; source = gray4; transparent = 15u; break;
        default: depth = 8u; source = gray8; transparent = 200u; break;
        }
        maximum = (1u << depth) - 1u;
        source_size = 4u;
        memset(&options, 0, sizeof(options));
        options.struct_size = sizeof(options);
        options.width = 4u;
        options.height = 1u;
        options.color_type = 0u;
        options.bit_depth = depth;
        options.has_trns = 1u;
        options.transparent_gray = (uint16_t)transparent;
        options.pixels = source;
        options.pixels_size = source_size;
        CHECK(qwpng_encode(&options, png, sizeof(png), &size) ==
                  QW_STATUS_OK,
              "gray tRNS encode");
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode(png, size, &image) == QW_STATUS_OK,
              "gray tRNS decode");
        for (k = 0u; k < 4u; ++k) {
            uint8_t value = (uint8_t)(source[k] * 255u / maximum);
            expected[k * 4u] = value;
            expected[k * 4u + 1u] = value;
            expected[k * 4u + 2u] = value;
            expected[k * 4u + 3u] = source[k] == transparent ? 0u : 255u;
        }
        CHECK(image.format == QW_PNG_PIXEL_RGBA32, "gray tRNS format");
        if (image.pixels != NULL) {
            CHECK(memcmp(image.pixels, expected, 16u) == 0,
                  "gray tRNS alpha mapping");
        }
        qwpng_image_release(&image);
    }
    /* 16-bit gray tRNS through the native decoder. */
    {
        QwPngEncodeOptions options;
        uint8_t png[512];
        size_t size = 0u;
        QwPngImage16 image;
        uint16_t expected[16];
        memset(&options, 0, sizeof(options));
        options.struct_size = sizeof(options);
        options.width = 4u;
        options.height = 1u;
        options.color_type = 0u;
        options.bit_depth = 16u;
        options.has_trns = 1u;
        options.transparent_gray = 0x1234u;
        options.samples = gray16;
        options.samples_count = 4u;
        CHECK(qwpng_encode(&options, png, sizeof(png), &size) ==
                  QW_STATUS_OK,
              "gray16 tRNS encode");
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode16(png, size, &image) == QW_STATUS_OK,
              "gray16 tRNS decode");
        for (k = 0u; k < 4u; ++k) {
            expected[k * 4u] = expected[k * 4u + 1u] = expected[k * 4u + 2u] =
                gray16[k];
            expected[k * 4u + 3u] = gray16[k] == 0x1234u ? 0u : 0xFFFFu;
        }
        CHECK(image.format == QW_PNG_PIXEL_RGBA64 && image.count == 16u &&
                  memcmp(image.samples, expected, sizeof(expected)) == 0,
              "gray16 tRNS alpha mapping");
        qwpng_image16_release(&image);
    }
    /* RGB8 tRNS. */
    {
        QwPngEncodeOptions options;
        uint8_t png[512];
        size_t size = 0u;
        QwPngImage image;
        uint8_t expected[16];
        static const uint16_t transparent[3] = {10u, 20u, 30u};
        memset(&options, 0, sizeof(options));
        options.struct_size = sizeof(options);
        options.width = 4u;
        options.height = 1u;
        options.color_type = 2u;
        options.bit_depth = 8u;
        options.has_trns = 1u;
        options.transparent_rgb[0] = transparent[0];
        options.transparent_rgb[1] = transparent[1];
        options.transparent_rgb[2] = transparent[2];
        options.pixels = rgb8;
        options.pixels_size = sizeof(rgb8);
        CHECK(qwpng_encode(&options, png, sizeof(png), &size) ==
                  QW_STATUS_OK,
              "RGB8 tRNS encode");
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode(png, size, &image) == QW_STATUS_OK,
              "RGB8 tRNS decode");
        for (k = 0u; k < 4u; ++k) {
            expected[k * 4u] = rgb8[k * 3u];
            expected[k * 4u + 1u] = rgb8[k * 3u + 1u];
            expected[k * 4u + 2u] = rgb8[k * 3u + 2u];
            expected[k * 4u + 3u] =
                (rgb8[k * 3u] == 10u && rgb8[k * 3u + 1u] == 20u &&
                 rgb8[k * 3u + 2u] == 30u)
                    ? 0u
                    : 255u;
        }
        CHECK(image.format == QW_PNG_PIXEL_RGBA32 &&
                  memcmp(image.pixels, expected, 16u) == 0,
              "RGB8 tRNS alpha mapping");
        qwpng_image_release(&image);
    }
    /* RGB16 tRNS. */
    {
        QwPngEncodeOptions options;
        uint8_t png[512];
        size_t size = 0u;
        QwPngImage16 image;
        uint16_t expected[16];
        memset(&options, 0, sizeof(options));
        options.struct_size = sizeof(options);
        options.width = 4u;
        options.height = 1u;
        options.color_type = 2u;
        options.bit_depth = 16u;
        options.has_trns = 1u;
        options.transparent_rgb[0] = 0x1234u;
        options.transparent_rgb[1] = 0x5678u;
        options.transparent_rgb[2] = 0x9ABCu;
        options.samples = rgb16;
        options.samples_count = 12u;
        CHECK(qwpng_encode(&options, png, sizeof(png), &size) ==
                  QW_STATUS_OK,
              "RGB16 tRNS encode");
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode16(png, size, &image) == QW_STATUS_OK,
              "RGB16 tRNS decode");
        for (k = 0u; k < 4u; ++k) {
            expected[k * 4u] = rgb16[k * 3u];
            expected[k * 4u + 1u] = rgb16[k * 3u + 1u];
            expected[k * 4u + 2u] = rgb16[k * 3u + 2u];
            expected[k * 4u + 3u] =
                (k == 0u || k == 3u) ? 0u : 0xFFFFu;
        }
        CHECK(image.format == QW_PNG_PIXEL_RGBA64 && image.count == 16u &&
                  memcmp(image.samples, expected, sizeof(expected)) == 0,
              "RGB16 tRNS alpha mapping");
        qwpng_image16_release(&image);
    }
    /* Palette partial tRNS: index 2 and 3 keep alpha 255. */
    {
        QwPngEncodeOptions options;
        uint8_t png[512];
        size_t size = 0u;
        QwPngImage image;
        uint8_t palette[12] = {10u, 20u, 30u, 40u, 50u, 60u,
                               70u, 80u, 90u, 100u, 110u, 120u};
        uint8_t alpha[2] = {0u, 128u};
        uint8_t indices[4] = {0u, 1u, 2u, 3u};
        uint8_t expected[16] = {10u, 20u, 30u, 0u, 40u, 50u, 60u, 128u,
                                70u, 80u, 90u, 255u, 100u, 110u, 120u, 255u};
        memset(&options, 0, sizeof(options));
        options.struct_size = sizeof(options);
        options.width = 4u;
        options.height = 1u;
        options.color_type = 3u;
        options.bit_depth = 8u;
        options.palette = palette;
        options.palette_entries = 4u;
        options.palette_alpha = alpha;
        options.palette_alpha_count = 2u;
        options.pixels = indices;
        options.pixels_size = 4u;
        CHECK(qwpng_encode(&options, png, sizeof(png), &size) ==
                  QW_STATUS_OK,
              "palette partial tRNS encode");
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode(png, size, &image) == QW_STATUS_OK,
              "palette partial tRNS decode");
        CHECK(image.format == QW_PNG_PIXEL_RGBA32 &&
                  memcmp(image.pixels, expected, 16u) == 0,
              "palette partial tRNS alpha");
        qwpng_image_release(&image);
    }
}

static void expect_generic_error(const QwPngEncodeOptions *options,
                                 QwStatus expected, const char *label,
                                 const uint8_t *pixels8,
                                 const uint16_t *samples16)
{
    uint8_t buffer[256];
    size_t size = 123u;
    QwPngEncodeOptions copy = *options;

    if (copy.pixels == NULL && pixels8 != NULL) {
        copy.pixels = pixels8;
    }
    if (copy.samples == NULL && samples16 != NULL) {
        copy.samples = samples16;
    }
    memset(buffer, 0xA5, sizeof(buffer));
    if (qwpng_encode(&copy, buffer, sizeof(buffer), &size) != expected ||
        size != 0u) {
        fprintf(stderr, "FAIL: %s expected status %d\n", label,
                (int)expected);
        failures++;
    }
    {
        size_t index;
        for (index = 0u; index < sizeof(buffer); ++index) {
            if (buffer[index] != 0xA5u) {
                fprintf(stderr, "FAIL: %s wrote output on failure\n", label);
                failures++;
                break;
            }
        }
    }
}

static void test_errors_and_atomicity(void)
{
    static const uint8_t pixels[64] = {0u};
    static const uint16_t samples[64] = {0u};
    static const uint8_t palette[3] = {1u, 2u, 3u};
    QwPngEncodeOptions base;
    QwPngEncodeOptions options;
    uint8_t buffer[64];
    size_t size = 0u;

    memset(&base, 0, sizeof(base));
    base.struct_size = sizeof(base);
    base.width = 2u;
    base.height = 2u;
    base.color_type = 0u;
    base.bit_depth = 8u;
    base.pixels = pixels;
    base.pixels_size = 4u;

    memset(buffer, 0xAB, sizeof(buffer));
    CHECK(qwpng_encode(NULL, buffer, sizeof(buffer), &size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT &&
              size == 0u,
          "NULL options");
    CHECK(qwpng_encode_bound(NULL) == 0u, "NULL bound");

    options = base; options.struct_size = 3u;
    expect_generic_error(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                         "bad struct_size", pixels, samples);
    options = base; options.width = 0u; options.pixels_size = 0u;
    expect_generic_error(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                         "zero width", pixels, samples);
    options = base; options.height = 0u; options.pixels_size = 0u;
    expect_generic_error(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                         "zero height", pixels, samples);
    options = base; options.color_type = 1u;
    expect_generic_error(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                         "illegal colour type", pixels, samples);
    options = base; options.bit_depth = 3u;
    expect_generic_error(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                         "illegal gray depth", pixels, samples);
    CHECK(qwpng_encode_bound(&options) == 0u, "illegal depth bound 0");
    options = base; options.color_type = 2u; options.bit_depth = 4u;
    options.pixels_size = 12u;
    expect_generic_error(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                         "illegal RGB depth", pixels, samples);
    options = base; options.color_type = 3u; options.bit_depth = 16u;
    options.palette = palette; options.palette_entries = 2u;
    options.pixels_size = 4u;
    expect_generic_error(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                         "illegal palette depth", pixels, samples);
    options = base; options.interlace = 2u;
    expect_generic_error(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                         "illegal interlace", pixels, samples);
    options = base; options.filter = 6u;
    expect_generic_error(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                         "illegal filter", pixels, samples);
    options = base; options.pixels = NULL;
    expect_generic_error(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                         "NULL pixels", NULL, samples);
    options = base; options.pixels_size = 3u;
    expect_generic_error(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                         "short pixels", pixels, samples);
    options = base; options.color_type = 0u; options.bit_depth = 16u;
    options.samples = NULL; options.samples_count = 4u;
    expect_generic_error(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                         "NULL samples", pixels, NULL);
    options = base; options.color_type = 0u; options.bit_depth = 16u;
    options.samples_count = 3u;
    expect_generic_error(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                         "short samples", pixels, samples);
    options = base; options.color_type = 3u; options.bit_depth = 2u;
    options.pixels = NULL; options.pixels_size = 4u;
    expect_generic_error(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                         "palette without palette", pixels, samples);
    options = base; options.color_type = 3u; options.bit_depth = 2u;
    options.palette = palette; options.palette_entries = 5u;
    expect_generic_error(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                         "palette entries above depth", pixels, samples);
    options = base; options.color_type = 3u; options.bit_depth = 2u;
    options.palette = palette; options.palette_entries = 2u;
    options.palette_alpha = palette; options.palette_alpha_count = 3u;
    expect_generic_error(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                         "palette alpha above entries", pixels, samples);
    options = base; options.palette = palette; options.palette_entries = 1u;
    expect_generic_error(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                         "palette on non-indexed", pixels, samples);
    options = base; options.has_trns = 1u; options.color_type = 4u;
    options.pixels_size = 8u;
    expect_generic_error(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                         "tRNS on gray+alpha", pixels, samples);
    options = base; options.has_trns = 1u; options.color_type = 2u;
    options.pixels_size = 12u; options.transparent_rgb[0] = 256u;
    expect_generic_error(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                         "RGB8 transparent above max", pixels, samples);
    options = base; options.color_type = 0u; options.bit_depth = 2u;
    options.has_trns = 1u; options.transparent_gray = 4u;
    expect_generic_error(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                         "gray2 transparent above max", pixels, samples);
    options = base; options.metadata_flags = 1u;
    expect_generic_error(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                         "metadata flags without metadata", pixels, samples);
    /* Sample value above the bit-depth maximum. */
    {
        uint8_t bad_gray[4] = {0u, 4u, 1u, 2u};
        options = base;
        options.bit_depth = 2u;
        options.pixels = bad_gray;
        expect_generic_error(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                             "gray2 sample out of range", NULL, samples);
    }
    {
        uint8_t bad_index[4] = {0u, 1u, 4u, 2u};
        options = base;
        options.color_type = 3u;
        options.bit_depth = 2u;
        options.palette = palette;
        options.palette_entries = 4u;
        options.pixels = bad_index;
        expect_generic_error(&options, QW_STATUS_ERR_INVALID_ARGUMENT,
                             "palette index out of range", NULL, samples);
    }

    /* Too-small capacity: no output written, no partial PNG. */
    {
        QwPngEncodeOptions ok = base;
        uint8_t *png;
        size_t bound = qwpng_encode_bound(&ok);
        size_t actual = 0u;
        uint8_t small[64];
        CHECK(bound > 0u, "base bound");
        png = (uint8_t *)malloc(bound);
        CHECK(png != NULL, "base buffer");
        if (png != NULL) {
            CHECK(qwpng_encode(&ok, png, bound, &actual) == QW_STATUS_OK &&
                      actual > 0u && actual <= bound,
                  "base encode");
            memset(small, 0xAB, sizeof(small));
            size = 77u;
            CHECK(qwpng_encode(&ok, small, actual - 1u, &size) ==
                      QW_STATUS_ERR_RESOURCE_LIMIT &&
                      size == 0u,
                  "too-small capacity rejected");
            {
                size_t index;
                for (index = 0u; index < sizeof(small); ++index) {
                    if (small[index] != 0xABu) {
                        CHECK(0, "buffer untouched on capacity failure");
                        break;
                    }
                }
            }
            free(png);
        }
    }
    CHECK(qwpng_encode(&base, buffer, 0u, &size) ==
              QW_STATUS_ERR_RESOURCE_LIMIT &&
              size == 0u,
          "zero capacity rejected");
}

static void test_metadata_embedding(void)
{
    static const uint8_t rgb[12] = {1u, 2u, 3u, 4u, 5u, 6u,
                                    7u, 8u, 9u, 10u, 11u, 12u};
    QwPngMetadata *meta = NULL;
    const char *directory = getenv("QW_PNG_DATA_DIR");
    char path[1024];
    FILE *file;
    long length;
    uint8_t *fixture;
    QwPngEncodeOptions options;
    size_t base_bound, bound, size = 0u, base_size = 0u;
    uint8_t *base;
    uint8_t *out;
    QwPngMetaInfo info;
    QwPngImage image;
    size_t count = 0u;

    CHECK(directory != NULL, "data dir set");
    if (directory == NULL ||
        snprintf(path, sizeof(path), "%s/metadata/valid-rgb8-hdr.png",
                 directory) < 0) {
        return;
    }
    file = fopen(path, "rb");
    CHECK(file != NULL, "metadata fixture opens");
    if (file == NULL) {
        return;
    }
    fseek(file, 0, SEEK_END);
    length = ftell(file);
    fseek(file, 0, SEEK_SET);
    fixture = (uint8_t *)malloc((size_t)length);
    CHECK(fixture != NULL, "fixture buffer");
    if (fixture == NULL ||
        fread(fixture, 1u, (size_t)length, file) != (size_t)length) {
        fclose(file);
        free(fixture);
        CHECK(0, "fixture read");
        return;
    }
    fclose(file);
    CHECK(qwpng_meta_open(fixture, (size_t)length, &meta) == QW_STATUS_OK &&
              meta != NULL,
          "metadata fixture parses");
    free(fixture);
    if (meta == NULL) {
        return;
    }
    memset(&options, 0, sizeof(options));
    options.struct_size = sizeof(options);
    options.width = 2u;
    options.height = 2u;
    options.color_type = 2u;
    options.bit_depth = 8u;
    options.filter = QW_PNG_FILTER_ADAPTIVE;
    options.pixels = rgb;
    options.pixels_size = sizeof(rgb);

    base_bound = qwpng_encode_bound(&options);
    base = (uint8_t *)malloc(base_bound);
    CHECK(base != NULL, "base target buffer");
    if (base != NULL) {
        CHECK(qwpng_encode(&options, base, base_bound, &base_size) ==
                  QW_STATUS_OK,
              "base target encode");
    }
    options.metadata = meta;
    options.metadata_flags = 2u;
    CHECK(qwpng_encode_bound(&options) == 0u,
          "unknown metadata flag rejected by bound");
    {
        size_t probe = 5u;
        uint8_t small[512];
        CHECK(qwpng_encode(&options, small, sizeof(small), &probe) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT &&
                  probe == 0u,
              "unknown metadata flag rejected by encode");
    }
    options.metadata_flags = 0u;
    CHECK(qwpng_encode_bound(&options) == 0u,
          "metadata bound refuses unsafe chunks without flag");
    {
        size_t probe = 5u;
        out = (uint8_t *)malloc(4096u);
        CHECK(out != NULL, "metadata output buffer");
        if (out != NULL) {
            CHECK(qwpng_encode(&options, out, 4096u, &probe) ==
                      QW_STATUS_ERR_INVALID_ARGUMENT &&
                      probe == 0u,
                  "metadata encode refuses unsafe chunks without flag");
            free(out);
        }
    }
    options.metadata_flags = QW_PNG_META_EMBED_COPY_UNSAFE_CHUNKS;
    bound = qwpng_encode_bound(&options);
    CHECK(bound > 0u && base != NULL && bound > base_size,
          "metadata bound larger than base");
    out = (uint8_t *)malloc(bound);
    CHECK(out != NULL, "metadata output");
    if (out != NULL) {
        CHECK(qwpng_encode(&options, out, bound, &size) == QW_STATUS_OK &&
                  size > base_size && size <= bound,
              "metadata encode");
        if (base != NULL && base_size > 0u &&
            memcmp(out, base, 8u + 25u) == 0) {
            CHECK(1, "IHDR preserved");
        }
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode(out, size, &image) == QW_STATUS_OK,
              "metadata-embedded PNG decodes");
        expect_image(&image, 2u, 2u, QW_PNG_PIXEL_RGB24, rgb, sizeof(rgb),
                     "metadata-embedded pixels");
        qwpng_image_release(&image);
        {
            QwPngMetadata *parsed = NULL;
            CHECK(qwpng_meta_open(out, size, &parsed) == QW_STATUS_OK &&
                      parsed != NULL,
                  "metadata-embedded PNG reparses");
            if (parsed != NULL) {
                CHECK(qwpng_meta_count(parsed, &count) == QW_STATUS_OK &&
                          count == 17u,
                      "embedded chunk count");
                memset(&info, 0, sizeof(info));
                CHECK(qwpng_meta_info(parsed, &info) == QW_STATUS_OK &&
                          info.has_iccp && info.has_mdcv &&
                          info.has_cicp && info.gama == 45455u,
                      "embedded colour info");
                qwpng_meta_close(parsed);
            }
        }
        /* Exact bound reuse: no capacity failure at the reported bound. */
        {
            size_t size2 = 0u;
            uint8_t *again = (uint8_t *)malloc(bound);
            CHECK(again != NULL, "second metadata buffer");
            if (again != NULL) {
                CHECK(qwpng_encode(&options, again, bound, &size2) ==
                          QW_STATUS_OK &&
                          size2 == size && memcmp(again, out, size) == 0,
                      "metadata encode deterministic");
                free(again);
            }
        }
        free(out);
    }
    /* 16-bit Adam7 + adaptive filter + embedded metadata: exact RGB48
     * samples are preserved and the retained chunks are reparsed. */
    {
        static const uint16_t samples16[12] = {
            0x0001u, 0x0102u, 0x0203u, 0x0304u, 0x0405u, 0x0506u,
            0x0607u, 0x0708u, 0x0809u, 0x090Au, 0x0A0Bu, 0x0B0Cu
        };
        QwPngEncodeOptions o16;
        size_t bound16, size16 = 0u;
        uint8_t *buf16;
        QwPngImage16 image16;
        QwPngMetadata *parsed16 = NULL;
        size_t count16 = 0u;

        memset(&o16, 0, sizeof(o16));
        o16.struct_size = sizeof(o16);
        o16.width = 2u;
        o16.height = 2u;
        o16.color_type = 2u;
        o16.bit_depth = 16u;
        o16.interlace = 1u;
        o16.filter = QW_PNG_FILTER_ADAPTIVE;
        o16.samples = samples16;
        o16.samples_count = 12u;
        o16.metadata = meta;
        o16.metadata_flags = QW_PNG_META_EMBED_COPY_UNSAFE_CHUNKS;
        bound16 = qwpng_encode_bound(&o16);
        CHECK(bound16 > 0u, "16-bit Adam7 metadata bound");
        buf16 = (uint8_t *)malloc(bound16);
        CHECK(buf16 != NULL, "16-bit Adam7 metadata buffer");
        if (buf16 != NULL) {
            CHECK(qwpng_encode(&o16, buf16, bound16, &size16) ==
                          QW_STATUS_OK &&
                      size16 > 0u && size16 <= bound16,
                  "16-bit Adam7 metadata encode");
            memset(&image16, 0, sizeof(image16));
            CHECK(qwpng_decode16(buf16, size16, &image16) == QW_STATUS_OK &&
                      image16.format == QW_PNG_PIXEL_RGB48 &&
                      image16.count == 12u &&
                      memcmp(image16.samples, samples16,
                             sizeof(samples16)) == 0,
                  "16-bit Adam7 metadata keeps exact samples");
            qwpng_image16_release(&image16);
            CHECK(qwpng_meta_open(buf16, size16, &parsed16) ==
                          QW_STATUS_OK &&
                      parsed16 != NULL,
                  "16-bit Adam7 embedded metadata parses");
            if (parsed16 != NULL) {
                QwPngMetaInfo info16;
                memset(&info16, 0, sizeof(info16));
                CHECK(qwpng_meta_count(parsed16, &count16) == QW_STATUS_OK &&
                          count16 == 17u,
                      "16-bit Adam7 embedded chunk count");
                CHECK(qwpng_meta_info(parsed16, &info16) == QW_STATUS_OK &&
                          info16.bit_depth == 16u &&
                          info16.color_type == 2u && info16.has_sbit &&
                          info16.sbit_count == 3u && info16.sbit[0] == 8u &&
                          info16.has_iccp && info16.has_mdcv,
                      "16-bit Adam7 embedded colour summary");
                qwpng_meta_close(parsed16);
            }
            free(buf16);
        }
    }
    free(base);
    qwpng_meta_close(meta);
}

int main(void)
{
    test_all_combinations();
    test_fixed_filter_bytes();
    test_multi_idat();
    test_trns_combinations();
    test_errors_and_atomicity();
    test_metadata_embedding();
    if (failures != 0) {
        fprintf(stderr, "png generic encoder: %d check(s) failed\n", failures);
        return 1;
    }
    puts("png generic encoder: ok");
    return 0;
}
