/*
 * Native 16-bit PNG tests: decode-only-16-bit API, tRNS, multiple IDAT,
 * Adam7, host-endian samples, explicit big-endian PNG bytes and 16-bit
 * encoder round-trips.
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

static void expect_image16(const QwPngImage16 *image, uint32_t width,
                           uint32_t height, QwPngPixel16Format format,
                           const uint16_t *expected, size_t expected_count,
                           const char *label)
{
    size_t channels = format == QW_PNG_PIXEL_GRAY16 ? 1u
                      : format == QW_PNG_PIXEL_GRAY_ALPHA32 ? 2u
                      : format == QW_PNG_PIXEL_RGB48 ? 3u
                      : 4u;
    CHECK(image->width == width && image->height == height &&
              image->format == format && image->count == expected_count &&
              image->stride == (size_t)width * channels &&
              image->samples != NULL,
          label);
    if (image->samples != NULL && image->count == expected_count) {
        CHECK(memcmp(image->samples, expected,
                     expected_count * sizeof(uint16_t)) == 0, label);
    }
}

static int inflate_first_idat(const uint8_t *png, size_t size,
                              uint8_t *raw, size_t raw_size)
{
    size_t position = 8u;
    while (position + 12u <= size) {
        uint32_t length = read_u32be(png + position);
        if ((size_t)length > size - position - 12u) return 0;
        if (memcmp(png + position + 4u, "IDAT", 4u) == 0) {
            return qwdeflate_inflate_zlib(png + position + 8u,
                                          (size_t)length, raw,
                                          raw_size) == QW_STATUS_OK;
        }
        position += 12u + (size_t)length;
    }
    return 0;
}

static void test_decode_fixtures(void)
{
    static const uint16_t gray_trns_expected[16] = {
        0x1234u, 0x1234u, 0x1234u, 0u,
        0xABCDu, 0xABCDu, 0xABCDu, 0xFFFFu,
        0u, 0u, 0u, 0xFFFFu,
        0xFFFFu, 0xFFFFu, 0xFFFFu, 0xFFFFu
    };
    static const uint16_t rgb_trns_expected[8] = {
        0x1234u, 0x5678u, 0x9ABCu, 0u,
        0x1111u, 0x2222u, 0x3333u, 0xFFFFu
    };
    static const uint16_t rgba_multi_expected[8] = {
        0x0001u, 0x0002u, 0x0003u, 0x0004u,
        0xFFFFu, 0x8000u, 0x7FFFu, 0x0000u
    };
    static const uint16_t ga_expected[4] = {
        0x1234u, 0x8000u, 0xABCDu, 0xFFFFu
    };
    static const uint16_t adam7_expected[9] = {
        0x1000u, 0x2000u, 0x3000u, 0x4000u, 0x5000u,
        0x6000u, 0x7000u, 0x8000u, 0x9000u
    };
    static const struct {
        const char *path;
        uint32_t width;
        uint32_t height;
        QwPngPixel16Format format;
        const uint16_t *expected;
        size_t count;
    } cases[] = {
        {"native16/gray16-trns-2x2.png", 2u, 2u, QW_PNG_PIXEL_RGBA64,
         gray_trns_expected, 16u},
        {"native16/rgb16-trns-2x1.png", 2u, 1u, QW_PNG_PIXEL_RGBA64,
         rgb_trns_expected, 8u},
        {"native16/rgba16-multi-idat-2x1.png", 2u, 1u,
         QW_PNG_PIXEL_RGBA64, rgba_multi_expected, 8u},
        {"native16/gray-alpha16-2x1.png", 2u, 1u,
         QW_PNG_PIXEL_GRAY_ALPHA32, ga_expected, 4u},
        {"native16/gray16-adam7-3x3.png", 3u, 3u, QW_PNG_PIXEL_GRAY16,
         adam7_expected, 9u}
    };
    size_t i;
    for (i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        size_t size = 0u;
        uint8_t *data = read_fixture(cases[i].path, &size);
        QwPngImage16 image;
        memset(&image, 0, sizeof(image));
        CHECK(data != NULL, "read native16 fixture");
        if (data == NULL) continue;
        CHECK(qwpng_decode16(data, size, &image) == QW_STATUS_OK,
              "decode16 fixture");
        expect_image16(&image, cases[i].width, cases[i].height,
                       cases[i].format, cases[i].expected, cases[i].count,
                       cases[i].path);
        qwpng_image16_release(&image);
        free(data);
    }
}

static void test_decode_errors_and_limits(void)
{
    size_t size = 0u;
    uint8_t *data = read_fixture("native16/gray16-trns-2x2.png", &size);
    QwPngImage16 image;
    QwPngDecodeLimits limits;
    QwPngImage16 zeroed;

    CHECK(data != NULL, "read gray16 fixture for errors");
    if (data == NULL) return;
    memset(&image, 0, sizeof(image));
    CHECK(qwpng_decode16(NULL, 0u, &image) ==
              QW_STATUS_ERR_INVALID_ARGUMENT, "decode16 NULL data");
    CHECK(qwpng_decode16(data, size, NULL) ==
              QW_STATUS_ERR_INVALID_ARGUMENT, "decode16 NULL output");
    CHECK(qwpng_decode16(data, 0u, &image) ==
              QW_STATUS_ERR_INVALID_ARGUMENT, "decode16 empty data");
    memset(&zeroed, 0xA5, sizeof(zeroed));
    CHECK(qwpng_decode16(data, size, &zeroed) == QW_STATUS_OK,
          "decode16 valid control");
    qwpng_image16_release(&zeroed);

    memset(&image, 0xA5, sizeof(image));
    CHECK(qwpng_decode16(png_sample_rgba3x1, sizeof(png_sample_rgba3x1),
                         &image) == QW_STATUS_ERR_UNSUPPORTED,
          "decode16 rejects 8-bit input without reduction");
    CHECK(image.samples == NULL && image.count == 0u &&
              image.width == 0u && image.height == 0u,
          "decode16 non-16-bit output zeroed");

    qwpng_decode_limits_init(&limits);
    limits.max_decoded_bytes = 1u;
    memset(&image, 0xA5, sizeof(image));
    CHECK(qwpng_decode16_ex(data, size, &image, &limits) ==
              QW_STATUS_ERR_RESOURCE_LIMIT, "16-bit output byte limit");
    CHECK(image.samples == NULL && image.count == 0u,
          "16-bit byte-limit output zeroed");

    qwpng_decode_limits_init(&limits);
    limits.max_pixels = 1u;
    CHECK(qwpng_decode16_ex(data, size, &image, &limits) ==
              QW_STATUS_ERR_RESOURCE_LIMIT, "16-bit pixel limit");
    qwpng_decode_limits_init(&limits);
    limits.struct_size = 1u;
    CHECK(qwpng_decode16_ex(data, size, &image, &limits) ==
              QW_STATUS_ERR_INVALID_ARGUMENT, "16-bit bad limits size");

    qwpng_image16_release(NULL);
    memset(&image, 0, sizeof(image));
    qwpng_image16_release(&image);
    qwpng_image16_release(&image);
    CHECK(image.samples == NULL && image.count == 0u,
          "image16 release is NULL/zero/double safe");
    free(data);
}

static void test_encode_roundtrips(void)
{
    static const uint16_t gray[4] = {
        0x0000u, 0xFFFFu, 0x1234u, 0xABCDu
    };
    static const uint16_t gray_alpha[8] = {
        0x0000u, 0x8000u, 0xFFFFu, 0x0001u,
        0x1234u, 0xABCDu, 0x5678u, 0xFFFEu
    };
    static const uint16_t rgb[6] = {
        0x0001u, 0x0002u, 0x0003u, 0xFFFFu, 0x8000u, 0x7FFFu
    };
    static const uint16_t rgba[8] = {
        0x0001u, 0x0002u, 0x0003u, 0x0004u,
        0xFFFFu, 0x8000u, 0x7FFFu, 0x0000u
    };
    static const struct {
        const uint16_t *samples;
        uint32_t width;
        uint32_t height;
        size_t channels;
        uint8_t color_type;
        QwPngPixel16Format format;
    } cases[] = {
        {gray, 2u, 2u, 1u, 0u, QW_PNG_PIXEL_GRAY16},
        {gray_alpha, 2u, 2u, 2u, 4u, QW_PNG_PIXEL_GRAY_ALPHA32},
        {rgb, 2u, 1u, 3u, 2u, QW_PNG_PIXEL_RGB48},
        {rgba, 2u, 1u, 4u, 6u, QW_PNG_PIXEL_RGBA64}
    };
    size_t i;

    for (i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        size_t bound;
        size_t size = 0u, size2 = 0u;
        uint8_t *out = NULL, *out2 = NULL;
        QwPngImage16 image;
        QwStatus status;
        if (cases[i].color_type == 0u) {
            bound = qwpng_gray16_bound(cases[i].width, cases[i].height);
        } else if (cases[i].color_type == 4u) {
            bound = qwpng_gray_alpha16_bound(cases[i].width, cases[i].height);
        } else if (cases[i].color_type == 2u) {
            bound = qwpng_rgb16_bound(cases[i].width, cases[i].height);
        } else {
            bound = qwpng_rgba16_bound(cases[i].width, cases[i].height);
        }
        CHECK(bound > 0u, "16-bit encode bound");
        out = (uint8_t *)malloc(bound);
        out2 = (uint8_t *)malloc(bound);
        CHECK(out != NULL && out2 != NULL, "allocate 16-bit output");
        if (out == NULL || out2 == NULL) {
            free(out); free(out2);
            continue;
        }
        if (cases[i].color_type == 0u) {
            status = qwpng_encode_gray16(cases[i].samples, cases[i].width,
                                         cases[i].height, out, bound, &size);
            CHECK(qwpng_encode_gray16(cases[i].samples, cases[i].width,
                                      cases[i].height, out2, bound,
                                      &size2) == QW_STATUS_OK,
                  "gray16 second encode");
        } else if (cases[i].color_type == 4u) {
            status = qwpng_encode_gray_alpha16(
                cases[i].samples, cases[i].width, cases[i].height, out,
                bound, &size);
            CHECK(qwpng_encode_gray_alpha16(
                      cases[i].samples, cases[i].width, cases[i].height,
                      out2, bound, &size2) == QW_STATUS_OK,
                  "gray_alpha16 second encode");
        } else if (cases[i].color_type == 2u) {
            status = qwpng_encode_rgb16(cases[i].samples, cases[i].width,
                                        cases[i].height, out, bound, &size);
            CHECK(qwpng_encode_rgb16(cases[i].samples, cases[i].width,
                                     cases[i].height, out2, bound,
                                     &size2) == QW_STATUS_OK,
                  "rgb16 second encode");
        } else {
            status = qwpng_encode_rgba16(cases[i].samples, cases[i].width,
                                         cases[i].height, out, bound, &size);
            CHECK(qwpng_encode_rgba16(cases[i].samples, cases[i].width,
                                      cases[i].height, out2, bound,
                                      &size2) == QW_STATUS_OK,
                  "rgba16 second encode");
        }
        CHECK(status == QW_STATUS_OK, "16-bit encode succeeds");
        CHECK(size > 0u && size <= bound && size == size2 &&
                  memcmp(out, out2, size) == 0,
              "16-bit encoding deterministic");
        CHECK(size > 26u && out[24] == 16u &&
                  out[25] == cases[i].color_type,
              "16-bit IHDR byte order/bit depth");
        memset(&image, 0, sizeof(image));
        CHECK(qwpng_decode16(out, size, &image) == QW_STATUS_OK,
              "16-bit encoded output decodes");
        expect_image16(&image, cases[i].width, cases[i].height,
                       cases[i].format, cases[i].samples,
                       (size_t)cases[i].width * cases[i].height *
                           cases[i].channels,
                       "16-bit round-trip");
        qwpng_image16_release(&image);
        free(out);
        free(out2);
    }
}

static void test_tRNS_roundtrip_and_byte_order(void)
{
    size_t size = 0u;
    uint8_t *fixture = read_fixture("native16/gray16-trns-2x2.png", &size);
    QwPngImage16 decoded;
    QwPngImage16 redecoded;
    size_t bound;
    uint8_t *out = NULL;
    size_t out_size = 0u;
    uint8_t raw[5];
    static const uint16_t gray[2] = {0x1234u, 0xABCDu};
    size_t gray_bound;
    uint8_t *gray_png = NULL;
    size_t gray_size = 0u;

    CHECK(fixture != NULL, "read gray16 tRNS fixture");
    if (fixture == NULL) return;
    memset(&decoded, 0, sizeof(decoded));
    CHECK(qwpng_decode16(fixture, size, &decoded) == QW_STATUS_OK,
          "decode gray16 tRNS");
    bound = qwpng_rgba16_bound(decoded.width, decoded.height);
    out = (uint8_t *)malloc(bound);
    CHECK(out != NULL, "allocate RGBA64 tRNS round-trip output");
    if (out != NULL) {
        CHECK(qwpng_encode_rgba16(decoded.samples, decoded.width,
                                  decoded.height, out, bound,
                                  &out_size) == QW_STATUS_OK,
              "encode tRNS-decoded samples as RGBA64");
        memset(&redecoded, 0, sizeof(redecoded));
        CHECK(qwpng_decode16(out, out_size, &redecoded) == QW_STATUS_OK,
              "decode RGBA64 tRNS round-trip");
        expect_image16(&redecoded, 2u, 2u, QW_PNG_PIXEL_RGBA64,
                       decoded.samples, decoded.count,
                       "tRNS alpha/value round-trip");
        qwpng_image16_release(&redecoded);
        free(out);
    }
    qwpng_image16_release(&decoded);
    free(fixture);

    /* Explicit big-endian PNG sample bytes: 0x1234, 0xABCD. */
    gray_bound = qwpng_gray16_bound(2u, 1u);
    gray_png = (uint8_t *)malloc(gray_bound);
    CHECK(gray_png != NULL, "allocate gray16 byte-order PNG");
    if (gray_png != NULL) {
        CHECK(qwpng_encode_gray16(gray, 2u, 1u, gray_png, gray_bound,
                                  &gray_size) == QW_STATUS_OK,
              "encode gray16 for byte-order check");
        CHECK(inflate_first_idat(gray_png, gray_size, raw, sizeof(raw)),
              "inflate gray16 IDAT");
        CHECK(raw[0] == 0u && raw[1] == 0x12u && raw[2] == 0x34u &&
                  raw[3] == 0xABu && raw[4] == 0xCDu,
              "PNG sample bytes are big-endian");
        free(gray_png);
    }
}

static void test_encode_errors(void)
{
    static const uint16_t samples[4] = {1u, 2u, 3u, 4u};
    uint8_t buffer[64];
    size_t size = 99u;
    size_t i;
    int unchanged = 1;

    CHECK(qwpng_gray16_bound(0u, 1u) == 0u &&
              qwpng_rgb16_bound(1u, 0u) == 0u &&
              qwpng_rgba16_bound(QW_PNG_DEFAULT_MAX_DIMENSION + 1u, 1u) ==
                  0u,
          "16-bit bounds reject invalid dimensions");
    CHECK(qwpng_encode_gray16(NULL, 2u, 1u, buffer, sizeof(buffer),
                              &size) == QW_STATUS_ERR_INVALID_ARGUMENT &&
              size == 0u, "gray16 NULL samples");
    CHECK(qwpng_encode_rgb16(samples, 2u, 1u, NULL, sizeof(buffer),
                             &size) == QW_STATUS_ERR_INVALID_ARGUMENT,
          "rgb16 NULL output");
    CHECK(qwpng_encode_rgba16(samples, 2u, 1u, buffer, sizeof(buffer),
                              NULL) == QW_STATUS_ERR_INVALID_ARGUMENT,
          "rgba16 NULL size output");
    CHECK(qwpng_encode_gray16(samples, 0u, 1u, buffer, sizeof(buffer),
                              &size) == QW_STATUS_ERR_INVALID_ARGUMENT,
          "gray16 zero width");
    memset(buffer, 0xA5, sizeof(buffer));
    CHECK(qwpng_encode_gray16(samples, 2u, 1u, buffer, 1u, &size) ==
              QW_STATUS_ERR_RESOURCE_LIMIT && size == 0u,
          "gray16 too-small capacity");
    for (i = 0u; i < sizeof(buffer); i++) {
        if (buffer[i] != 0xA5u) unchanged = 0;
    }
    CHECK(unchanged, "16-bit too-small capacity leaves buffer untouched");
}

int main(void)
{
    test_decode_fixtures();
    test_decode_errors_and_limits();
    test_encode_roundtrips();
    test_tRNS_roundtrip_and_byte_order();
    test_encode_errors();
    if (failures != 0) {
        fprintf(stderr, "png 16-bit test: %d check(s) failed\n", failures);
        return 1;
    }
    puts("png 16-bit test: ok");
    return 0;
}
