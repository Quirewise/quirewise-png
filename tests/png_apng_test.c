/*
 * APNG chunk parser / frame-control tests.
 *
 * Streams are built in memory with the package's Deflate codec; the
 * independent fixtures under tests/data are also opened.  No Image code is
 * linked: frame PNGs are decoded only through the public qwpng_decode API.
 */

#include "png_test_support.h"

static void add_actl(TestBuf *buf, uint32_t frames, uint32_t plays)
{
    uint8_t payload[8];
    put_u32be(payload, frames);
    put_u32be(payload + 4u, plays);
    add_chunk(buf, "acTL", payload, sizeof(payload));
}

static void add_fctl(TestBuf *buf, uint32_t sequence, uint32_t width,
                     uint32_t height, uint32_t x, uint32_t y,
                     uint16_t delay_num, uint16_t delay_den,
                     uint8_t dispose_op, uint8_t blend_op)
{
    uint8_t payload[26];
    put_u32be(payload, sequence);
    put_u32be(payload + 4u, width);
    put_u32be(payload + 8u, height);
    put_u32be(payload + 12u, x);
    put_u32be(payload + 16u, y);
    put_u16be(payload + 20u, delay_num);
    put_u16be(payload + 22u, delay_den);
    payload[24] = dispose_op;
    payload[25] = blend_op;
    add_chunk(buf, "fcTL", payload, sizeof(payload));
}

static void add_fdat(TestBuf *buf, uint32_t sequence, const uint8_t *data,
                     size_t size)
{
    uint8_t *payload;
    if (size > SIZE_MAX - 4u) {
        buf->failed = 1;
        return;
    }
    payload = (uint8_t *)malloc(size + 4u);
    if (payload == NULL) {
        buf->failed = 1;
        return;
    }
    put_u32be(payload, sequence);
    if (size > 0u) {
        memcpy(payload + 4u, data, size);
    }
    add_chunk(buf, "fdAT", payload, size + 4u);
    free(payload);
}

static uint8_t *zlib_rows(const uint8_t *pixels, uint32_t width,
                          uint32_t height, size_t row_bytes, size_t *out_size)
{
    uint8_t *rows = make_rows(pixels, height, row_bytes);
    uint8_t *compressed;
    if (rows == NULL) {
        return NULL;
    }
    compressed = compress_zlib(rows, (row_bytes + 1u) * (size_t)height,
                               out_size);
    free(rows);
    return compressed;
}

static void add_zlib_idat(TestBuf *buf, const uint8_t *compressed,
                          size_t compressed_size, int split)
{
    if (split && compressed_size > 1u) {
        size_t first = compressed_size / 2u;
        add_chunk(buf, "IDAT", compressed, first);
        add_chunk(buf, "IDAT", compressed + first,
                  compressed_size - first);
    } else {
        add_chunk(buf, "IDAT", compressed, compressed_size);
    }
}

static void add_zlib_fdat(TestBuf *buf, uint32_t sequence,
                          const uint8_t *compressed, size_t compressed_size,
                          int split)
{
    if (split && compressed_size > 1u) {
        size_t first = compressed_size / 2u;
        add_fdat(buf, sequence, compressed, first);
        add_fdat(buf, sequence + 1u, compressed + first,
                 compressed_size - first);
    } else {
        add_fdat(buf, sequence, compressed, compressed_size);
    }
}

static void build_apng_rgba_two_frame(TestBuf *buf, int default_in_animation,
                                      int split_fdat, int split_idat)
{
    static const uint8_t red[16] = {
        255u, 0u, 0u, 255u, 255u, 0u, 0u, 255u,
        255u, 0u, 0u, 255u, 255u, 0u, 0u, 255u
    };
    static const uint8_t blue[16] = {
        0u, 0u, 255u, 255u, 0u, 0u, 255u, 255u,
        0u, 0u, 255u, 255u, 0u, 0u, 255u, 255u
    };
    static const uint8_t green[4] = {0u, 255u, 0u, 255u};
    size_t red_size = 0u, blue_size = 0u, green_size = 0u;
    uint8_t *red_z = zlib_rows(red, 2u, 2u, 8u, &red_size);
    uint8_t *blue_z = zlib_rows(blue, 2u, 2u, 8u, &blue_size);
    uint8_t *green_z = zlib_rows(green, 1u, 1u, 4u, &green_size);
    uint32_t sequence = 0u;

    if (red_z == NULL || blue_z == NULL || green_z == NULL) {
        buf->failed = 1;
        free(red_z);
        free(blue_z);
        free(green_z);
        return;
    }
    png_begin(buf);
    add_ihdr(buf, 2u, 2u, 8u, 6u, 0u);
    add_actl(buf, 2u, 3u);
    if (default_in_animation) {
        add_fctl(buf, sequence++, 2u, 2u, 0u, 0u, 1u, 10u, 0u, 0u);
        add_zlib_idat(buf, red_z, red_size, split_idat);
        add_fctl(buf, sequence++, 1u, 1u, 1u, 1u, 3u, 0u, 1u, 1u);
        add_zlib_fdat(buf, sequence, green_z, green_size, split_fdat);
    } else {
        add_zlib_idat(buf, blue_z, blue_size, 0);
        add_fctl(buf, sequence++, 2u, 2u, 0u, 0u, 2u, 100u, 2u, 0u);
        add_zlib_fdat(buf, sequence, red_z, red_size, 0);
        sequence += 1u;
        add_fctl(buf, sequence++, 1u, 1u, 1u, 1u, 3u, 0u, 0u, 1u);
        add_zlib_fdat(buf, sequence, green_z, green_size, split_fdat);
    }
    add_iend(buf);
    free(red_z);
    free(blue_z);
    free(green_z);
}

static void build_apng_indexed(TestBuf *buf, int default_in_animation)
{
    static const uint8_t plte[6] = {255u, 0u, 0u, 0u, 255u, 0u};
    static const uint8_t trns[2] = {0u, 128u};
    static const uint8_t raw0[3] = {0u, 0u, 1u};
    static const uint8_t raw1[2] = {0u, 1u};
    size_t z0_size = 0u, z1_size = 0u;
    uint8_t *z0 = compress_zlib(raw0, sizeof(raw0), &z0_size);
    uint8_t *z1 = compress_zlib(raw1, sizeof(raw1), &z1_size);
    uint32_t sequence = 0u;
    if (z0 == NULL || z1 == NULL) {
        buf->failed = 1;
        free(z0);
        free(z1);
        return;
    }
    png_begin(buf);
    add_ihdr(buf, 2u, 1u, 8u, 3u, 0u);
    add_actl(buf, 2u, 0u);
    add_chunk(buf, "PLTE", plte, sizeof(plte));
    add_chunk(buf, "tRNS", trns, sizeof(trns));
    if (default_in_animation) {
        add_fctl(buf, sequence++, 2u, 1u, 0u, 0u, 1u, 2u, 0u, 0u);
        add_chunk(buf, "IDAT", z0, z0_size);
        add_fctl(buf, sequence++, 1u, 1u, 1u, 0u, 1u, 100u, 0u, 1u);
        add_fdat(buf, sequence, z1, z1_size);
    } else {
        add_chunk(buf, "IDAT", z0, z0_size);
        add_fctl(buf, sequence++, 2u, 1u, 0u, 0u, 1u, 2u, 0u, 0u);
        add_fdat(buf, sequence++, z0, z0_size);
        add_fctl(buf, sequence++, 1u, 1u, 1u, 0u, 1u, 100u, 0u, 1u);
        add_fdat(buf, sequence, z1, z1_size);
    }
    add_iend(buf);
    free(z0);
    free(z1);
}

static void build_apng_gray16(TestBuf *buf)
{
    static const uint8_t raw[5] = {0u, 0x12u, 0x34u, 0xABu, 0xCDu};
    size_t z_size = 0u;
    uint8_t *z = compress_zlib(raw, sizeof(raw), &z_size);
    if (z == NULL) {
        buf->failed = 1;
        return;
    }
    png_begin(buf);
    add_ihdr(buf, 2u, 1u, 16u, 0u, 0u);
    add_actl(buf, 1u, 0u);
    add_fctl(buf, 0u, 2u, 1u, 0u, 0u, 1u, 1u, 0u, 0u);
    add_chunk(buf, "IDAT", z, z_size);
    add_iend(buf);
    free(z);
}

static void build_apng_interlaced_1x1(TestBuf *buf)
{
    static const uint8_t raw[5] = {0u, 10u, 20u, 30u, 255u};
    size_t z_size = 0u;
    uint8_t *z = compress_zlib(raw, sizeof(raw), &z_size);
    if (z == NULL) {
        buf->failed = 1;
        return;
    }
    png_begin(buf);
    add_ihdr(buf, 1u, 1u, 8u, 6u, 1u);
    add_actl(buf, 1u, 0u);
    add_fctl(buf, 0u, 1u, 1u, 0u, 0u, 1u, 1u, 0u, 0u);
    add_chunk(buf, "IDAT", z, z_size);
    add_iend(buf);
    free(z);
}

static void build_png_header_only(TestBuf *buf, uint32_t width,
                                  uint32_t height, uint8_t depth,
                                  uint8_t color_type)
{
    static const uint8_t one[1] = {0u};
    png_begin(buf);
    add_ihdr(buf, width, height, depth, color_type, 0u);
    add_chunk(buf, "IDAT", one, sizeof(one));
    add_iend(buf);
}

static void build_apng_huge_frame_pixels(TestBuf *buf)
{
    static const uint8_t one[1] = {0u};
    uint32_t sequence = 0u;
    uint32_t frame;
    png_begin(buf);
    add_ihdr(buf, 5000u, 4000u, 8u, 6u, 0u);
    add_actl(buf, 51u, 0u);
    for (frame = 0u; frame < 51u; ++frame) {
        add_fctl(buf, sequence++, 5000u, 4000u, 0u, 0u, 1u, 1u, 0u, 0u);
        if (frame == 0u) {
            add_chunk(buf, "IDAT", one, sizeof(one));
        } else {
            add_fdat(buf, sequence++, one, sizeof(one));
        }
    }
    add_iend(buf);
}

static uint8_t *read_fixture(const char *relative, size_t *out_size)
{
    const char *directory = getenv("QW_PNG_DATA_DIR");
    char path[1024];
    FILE *file;
    long length;
    uint8_t *data;

    *out_size = 0u;
    if (directory == NULL || directory[0] == '\0') {
        return NULL;
    }
    if (snprintf(path, sizeof(path), "%s/%s", directory, relative) < 0) {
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

static QwPngApng *open_apng(const TestBuf *buf)
{
    QwPngApng *apng = NULL;
    CHECK(qwpng_apng_open(buf->data, buf->size, &apng) == QW_STATUS_OK,
          "open APNG");
    return apng;
}

static void expect_frame_rgba(const QwPngApng *apng, size_t index,
                              uint32_t width, uint32_t height,
                              const uint8_t *expected, const char *label)
{
    uint8_t *png = NULL;
    size_t png_size = 0u;
    QwPngImage image;
    memset(&image, 0, sizeof(image));
    CHECK(qwpng_apng_frame_png(apng, index, &png, &png_size) ==
              QW_STATUS_OK,
          label);
    CHECK(png != NULL && png_size > 0u, "frame PNG is nonempty");
    if (png != NULL) {
        CHECK(qwpng_decode(png, png_size, &image) == QW_STATUS_OK,
              "frame PNG decodes");
        expect_image(&image, width, height, QW_PNG_PIXEL_RGBA32, expected,
                     (size_t)width * (size_t)height * 4u, label);
        qwpng_image_release(&image);
        qwpng_free(png);
    }
}

static void test_apng_basic(void)
{
    static const uint8_t red[16] = {
        255u, 0u, 0u, 255u, 255u, 0u, 0u, 255u,
        255u, 0u, 0u, 255u, 255u, 0u, 0u, 255u
    };
    static const uint8_t green[4] = {0u, 255u, 0u, 255u};
    TestBuf buf;
    QwPngApng *apng;
    QwPngApngInfo info;
    QwPngApngFrameInfo frame0, frame1;
    uint32_t delay_ms = 0u, loop_count = 0u;
    int has_loop = 0;
    uint8_t *png = NULL;
    size_t png_size = 0u;

    build_apng_rgba_two_frame(&buf, 1, 1, 1);
    CHECK(!buf.failed, "build basic APNG");
    CHECK(qwpng_apng_probe(buf.data, buf.size) == 1,
          "probe sees acTL before IDAT");
    apng = open_apng(&buf);
    if (apng == NULL) {
        tb_free(&buf);
        return;
    }
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    CHECK(qwpng_apng_info(apng, &info) == QW_STATUS_OK,
          "APNG info");
    CHECK(info.width == 2u && info.height == 2u &&
              info.num_frames == 2u && info.num_plays == 3u &&
              info.bit_depth == 8u && info.color_type == 6u &&
              info.interlace == 0u &&
              info.default_image_in_animation == 1u &&
              info.has_palette == 0u && info.has_transparency == 0u,
          "APNG info fields");
    memset(&frame0, 0, sizeof(frame0));
    frame0.struct_size = sizeof(frame0);
    CHECK(qwpng_apng_frame_info(apng, 0u, &frame0) == QW_STATUS_OK &&
              frame0.width == 2u && frame0.height == 2u &&
              frame0.x_offset == 0u && frame0.y_offset == 0u &&
              frame0.delay_num == 1u && frame0.delay_den == 10u &&
              frame0.dispose_op == 0u && frame0.blend_op == 0u &&
              frame0.from_idat == 1u && frame0.data_chunks == 2u &&
              frame0.data_size > 0u,
          "frame 0 info with multiple IDAT");
    memset(&frame1, 0, sizeof(frame1));
    frame1.struct_size = sizeof(frame1);
    CHECK(qwpng_apng_frame_info(apng, 1u, &frame1) == QW_STATUS_OK &&
              frame1.width == 1u && frame1.height == 1u &&
              frame1.x_offset == 1u && frame1.y_offset == 1u &&
              frame1.delay_num == 3u && frame1.delay_den == 0u &&
              frame1.dispose_op == 1u && frame1.blend_op == 1u &&
              frame1.from_idat == 0u && frame1.data_chunks == 2u &&
              frame1.data_size > 0u,
          "frame 1 info with multiple fdAT");
    CHECK(qwpng_apng_timing(apng, 0u, &delay_ms, &loop_count,
                            &has_loop) == QW_STATUS_OK &&
              delay_ms == 100u && loop_count == 3u && has_loop == 1,
          "frame 0 timing (1/10 s)");
    CHECK(qwpng_apng_timing(apng, 1u, &delay_ms, &loop_count,
                            &has_loop) == QW_STATUS_OK &&
              delay_ms == 30u && loop_count == 3u && has_loop == 1,
          "frame 1 timing with zero denominator");
    expect_frame_rgba(apng, 0u, 2u, 2u, red, "frame 0 PNG");
    expect_frame_rgba(apng, 1u, 1u, 1u, green, "frame 1 PNG");
    CHECK(qwpng_apng_frame_png(apng, 2u, &png, &png_size) ==
              QW_STATUS_ERR_INVALID_ARGUMENT &&
              png == NULL && png_size == 0u,
          "frame index out of range rejected");
    qwpng_apng_close(apng);
    tb_free(&buf);
}

static void test_apng_default_static(void)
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
    TestBuf buf;
    QwPngApng *apng;
    QwPngApngInfo info;
    QwPngApngFrameInfo frame0;
    QwPngImage image;

    build_apng_rgba_two_frame(&buf, 0, 1, 0);
    CHECK(!buf.failed, "build default-static APNG");
    memset(&image, 0, sizeof(image));
    CHECK(qwpng_decode(buf.data, buf.size, &image) == QW_STATUS_OK,
          "static decoder still returns default image");
    expect_image(&image, 2u, 2u, QW_PNG_PIXEL_RGBA32, blue,
                 sizeof(blue), "APNG default image");
    qwpng_image_release(&image);
    apng = open_apng(&buf);
    if (apng != NULL) {
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(qwpng_apng_info(apng, &info) == QW_STATUS_OK &&
                  info.default_image_in_animation == 0u &&
                  info.num_frames == 2u,
              "default image is not in animation");
        memset(&frame0, 0, sizeof(frame0));
        frame0.struct_size = sizeof(frame0);
        CHECK(qwpng_apng_frame_info(apng, 0u, &frame0) == QW_STATUS_OK &&
                  frame0.from_idat == 0u,
              "first animation frame comes from fdAT");
        expect_frame_rgba(apng, 0u, 2u, 2u, red, "static default: frame 0");
        expect_frame_rgba(apng, 1u, 1u, 1u, green,
                          "static default: frame 1");
        qwpng_apng_close(apng);
    }
    tb_free(&buf);
}

static void test_apng_indexed_gray16_interlaced(void)
{
    static const uint8_t indexed_frame0[8] = {
        255u, 0u, 0u, 0u, 0u, 255u, 0u, 128u
    };
    static const uint8_t indexed_frame1[4] = {0u, 255u, 0u, 128u};
    static const uint8_t interlaced[4] = {10u, 20u, 30u, 255u};
    TestBuf buf;
    QwPngApng *apng;
    QwPngApngInfo info;
    QwPngImage image;
    uint8_t *png = NULL;
    size_t png_size = 0u;

    build_apng_indexed(&buf, 1);
    CHECK(!buf.failed, "build indexed APNG");
    apng = open_apng(&buf);
    if (apng != NULL) {
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(qwpng_apng_info(apng, &info) == QW_STATUS_OK &&
                  info.color_type == 3u && info.bit_depth == 8u &&
                  info.has_palette == 1u &&
                  info.has_transparency == 1u,
              "indexed APNG info");
        expect_frame_rgba(apng, 0u, 2u, 1u, indexed_frame0,
                          "indexed frame 0");
        expect_frame_rgba(apng, 1u, 1u, 1u, indexed_frame1,
                          "indexed frame 1");
        qwpng_apng_close(apng);
    }
    tb_free(&buf);

    build_apng_gray16(&buf);
    CHECK(!buf.failed, "build gray16 APNG");
    apng = open_apng(&buf);
    if (apng != NULL) {
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(qwpng_apng_info(apng, &info) == QW_STATUS_OK &&
                  info.bit_depth == 16u && info.color_type == 0u,
              "gray16 APNG info");
        CHECK(qwpng_apng_frame_png(apng, 0u, &png, &png_size) ==
                  QW_STATUS_OK && png != NULL && png_size > 16u,
              "gray16 frame PNG assembled");
        if (png != NULL) {
            CHECK(png[24] == 16u && png[25] == 0u,
                  "gray16 frame PNG preserves bit depth/type");
            memset(&image, 0, sizeof(image));
            CHECK(qwpng_decode(png, png_size, &image) == QW_STATUS_OK &&
                      image.width == 2u && image.height == 1u &&
                      image.format == QW_PNG_PIXEL_GRAY8,
                  "gray16 frame PNG decodes to 8-bit gray");
            qwpng_image_release(&image);
            qwpng_free(png);
            png = NULL;
            png_size = 0u;
        }
        qwpng_apng_close(apng);
    }
    tb_free(&buf);

    build_apng_interlaced_1x1(&buf);
    CHECK(!buf.failed, "build interlaced APNG");
    apng = open_apng(&buf);
    if (apng != NULL) {
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(qwpng_apng_info(apng, &info) == QW_STATUS_OK &&
                  info.interlace == 1u,
              "interlaced APNG info");
        expect_frame_rgba(apng, 0u, 1u, 1u, interlaced,
                          "interlaced 1x1 frame");
        qwpng_apng_close(apng);
    }
    tb_free(&buf);
}

static void test_apng_fixtures(void)
{
    static const char *const fixtures[] = {
        "../ci/image/apng_3frame_16x8.apng",
        "apng/two-frame-rgba.apng",
        "apng/default-static-indexed.apng"
    };
    size_t index;
    for (index = 0u; index < sizeof(fixtures) / sizeof(fixtures[0]); ++index) {
        size_t size = 0u;
        uint8_t *data = read_fixture(fixtures[index], &size);
        QwPngApng *apng = NULL;
        QwPngApngInfo info;
        QwStatus status;
        CHECK(data != NULL, "read APNG fixture");
        if (data == NULL) {
            continue;
        }
        CHECK(qwpng_apng_probe(data, size) == 1,
              "fixture is an APNG");
        status = qwpng_apng_open(data, size, &apng);
        CHECK(status == QW_STATUS_OK && apng != NULL,
              "fixture opens as APNG");
        if (apng != NULL) {
            size_t frame;
            memset(&info, 0, sizeof(info));
            info.struct_size = sizeof(info);
            CHECK(qwpng_apng_info(apng, &info) == QW_STATUS_OK &&
                      info.width > 0u && info.height > 0u &&
                      info.num_frames > 0u,
                  "fixture info");
            for (frame = 0u; frame < info.num_frames; ++frame) {
                QwPngApngFrameInfo frame_info;
                uint8_t *png = NULL;
                size_t png_size = 0u;
                QwPngImage image;
                memset(&frame_info, 0, sizeof(frame_info));
                frame_info.struct_size = sizeof(frame_info);
                CHECK(qwpng_apng_frame_info(apng, frame, &frame_info) ==
                          QW_STATUS_OK,
                      "fixture frame info");
                CHECK(qwpng_apng_frame_png(apng, frame, &png, &png_size) ==
                          QW_STATUS_OK &&
                          png != NULL && png_size > 0u,
                      "fixture frame PNG");
                if (png != NULL) {
                    memset(&image, 0, sizeof(image));
                    CHECK(qwpng_decode(png, png_size, &image) ==
                              QW_STATUS_OK,
                          "fixture frame PNG decodes");
                    qwpng_image_release(&image);
                    qwpng_free(png);
                }
            }
            if (index == 0u) {
                CHECK(info.width == 16u && info.height == 8u &&
                          info.num_frames == 3u &&
                          info.default_image_in_animation == 1u,
                      "existing 3-frame fixture metadata");
            } else if (index == 1u) {
                CHECK(info.width == 2u && info.height == 2u &&
                          info.num_frames == 2u &&
                          info.default_image_in_animation == 1u,
                      "new RGBA fixture metadata");
            } else {
                CHECK(info.width == 2u && info.height == 1u &&
                          info.num_frames == 2u &&
                          info.default_image_in_animation == 0u &&
                          info.has_palette == 1u &&
                          info.has_transparency == 1u,
                      "new indexed default-static fixture metadata");
            }
            qwpng_apng_close(apng);
        }
        free(data);
    }
}

static void test_apng_errors(void)
{
    TestBuf valid, copy;
    QwPngApng *apng = NULL;
    QwPngApngInfo info;
    QwPngApngFrameInfo frame_info;
    uint32_t delay_ms = 1u, loop_count = 1u;
    int has_loop = 1;
    uint8_t *png = (uint8_t *)1;
    size_t png_size = 1u;

    build_apng_rgba_two_frame(&valid, 1, 0, 0);
    CHECK(!valid.failed, "build valid APNG for error tests");
    CHECK(qwpng_apng_open(NULL, valid.size, &apng) ==
              QW_STATUS_ERR_INVALID_ARGUMENT && apng == NULL,
          "open rejects NULL data");
    CHECK(qwpng_apng_open(valid.data, 0u, &apng) ==
              QW_STATUS_ERR_INVALID_ARGUMENT && apng == NULL,
          "open rejects empty data");
    CHECK(qwpng_apng_open(valid.data, valid.size, NULL) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "open rejects NULL out");
    qwpng_apng_close(NULL);
    qwpng_apng_probe(NULL, 0u);

    CHECK(tb_copy(&copy, &valid) && flip_chunk_crc(&copy, "acTL"),
          "corrupt acTL CRC");
    CHECK(qwpng_apng_open(copy.data, copy.size, &apng) ==
              QW_STATUS_ERR_FORMAT && apng == NULL,
          "bad CRC rejected");
    tb_free(&copy);

    CHECK(tb_copy(&copy, &valid) &&
              mutate_chunk_crc_covered_byte(&copy, "acTL", 3u, 1u),
          "acTL count mismatch mutation");
    CHECK(qwpng_apng_open(copy.data, copy.size, &apng) ==
              QW_STATUS_ERR_FORMAT && apng == NULL,
          "acTL/fcTL count mismatch rejected");
    tb_free(&copy);

    CHECK(tb_copy(&copy, &valid) &&
              mutate_chunk_crc_covered_byte(&copy, "acTL", 3u, 2u),
          "acTL zero-frame mutation");
    CHECK(qwpng_apng_open(copy.data, copy.size, &apng) ==
              QW_STATUS_ERR_FORMAT && apng == NULL,
          "acTL zero frames rejected");
    tb_free(&copy);

    CHECK(tb_copy(&copy, &valid) &&
              mutate_chunk_crc_covered_byte(&copy, "acTL", 2u, 0x10u),
          "acTL frame-limit mutation");
    CHECK(qwpng_apng_open(copy.data, copy.size, &apng) ==
              QW_STATUS_ERR_RESOURCE_LIMIT && apng == NULL,
          "acTL > 4096 frames rejected");
    tb_free(&copy);

    CHECK(tb_copy(&copy, &valid) &&
              mutate_chunk_crc_covered_byte(&copy, "fcTL", 7u, 1u),
          "fcTL width out-of-canvas mutation");
    CHECK(qwpng_apng_open(copy.data, copy.size, &apng) ==
              QW_STATUS_ERR_FORMAT && apng == NULL,
          "frame outside canvas rejected");
    tb_free(&copy);

    /* Default image participating in the animation: the first fcTL must be
     * the full canvas at (0,0); both malformed shapes stay within the canvas
     * bounds so only the first-frame geometry rule rejects them. */
    CHECK(tb_copy(&copy, &valid) &&
              mutate_chunk_crc_covered_byte(&copy, "fcTL", 7u, 0x03u),
          "first participating fcTL width mutation");
    CHECK(qwpng_apng_open(copy.data, copy.size, &apng) ==
              QW_STATUS_ERR_FORMAT && apng == NULL,
          "first participating fcTL smaller than canvas rejected");
    tb_free(&copy);

    CHECK(tb_copy(&copy, &valid) &&
              mutate_chunk_crc_covered_byte(&copy, "fcTL", 7u, 0x03u) &&
              mutate_chunk_crc_covered_byte(&copy, "fcTL", 15u, 0x01u),
          "first participating fcTL offset mutation");
    CHECK(qwpng_apng_open(copy.data, copy.size, &apng) ==
              QW_STATUS_ERR_FORMAT && apng == NULL,
          "first participating fcTL non-zero offset rejected");
    tb_free(&copy);

    CHECK(tb_copy(&copy, &valid) &&
              mutate_chunk_crc_covered_byte(&copy, "fcTL", 24u, 4u),
          "fcTL dispose mutation");
    CHECK(qwpng_apng_open(copy.data, copy.size, &apng) ==
              QW_STATUS_ERR_FORMAT && apng == NULL,
          "invalid dispose rejected");
    tb_free(&copy);

    CHECK(tb_copy(&copy, &valid) &&
              mutate_chunk_crc_covered_byte(&copy, "fcTL", 25u, 2u),
          "fcTL blend mutation");
    CHECK(qwpng_apng_open(copy.data, copy.size, &apng) ==
              QW_STATUS_ERR_FORMAT && apng == NULL,
          "invalid blend rejected");
    tb_free(&copy);

    CHECK(tb_copy(&copy, &valid) &&
              mutate_chunk_crc_covered_byte(&copy, "fcTL", 3u, 1u),
          "fcTL sequence mutation");
    CHECK(qwpng_apng_open(copy.data, copy.size, &apng) ==
              QW_STATUS_ERR_FORMAT && apng == NULL,
          "fcTL sequence mismatch rejected");
    tb_free(&copy);

    CHECK(tb_copy(&copy, &valid), "copy truncated");
    copy.size -= 1u;
    CHECK(qwpng_apng_open(copy.data, copy.size, &apng) ==
              QW_STATUS_ERR_FORMAT && apng == NULL,
          "truncated APNG rejected");
    tb_free(&copy);

    build_rgba8(&copy, 2u, 2u, (const uint8_t *)"\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0");
    CHECK(qwpng_apng_open(copy.data, copy.size, &apng) ==
              QW_STATUS_ERR_UNSUPPORTED && apng == NULL,
          "static PNG is not an APNG");
    CHECK(qwpng_apng_probe(copy.data, copy.size) == 0,
          "static PNG probe is false");
    tb_free(&copy);

    apng = open_apng(&valid);
    if (apng != NULL) {
        memset(&info, 0xA5, sizeof(info));
        info.struct_size = 1u;
        CHECK(qwpng_apng_info(apng, &info) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT &&
                  info.width == 0u && info.struct_size == 0u,
              "bad info struct_size rejected and zeroed");
        CHECK(qwpng_apng_info(apng, NULL) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "NULL info rejected");
        CHECK(qwpng_apng_info(NULL, &info) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "NULL handle info rejected");
        memset(&frame_info, 0xA5, sizeof(frame_info));
        frame_info.struct_size = sizeof(frame_info);
        CHECK(qwpng_apng_frame_info(apng, 9u, &frame_info) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT &&
                  frame_info.width == 0u && frame_info.struct_size == 0u,
              "frame info out of range zeroed");
        CHECK(qwpng_apng_timing(apng, 9u, &delay_ms, &loop_count,
                                &has_loop) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT &&
                  delay_ms == 0u && loop_count == 0u && has_loop == 0,
              "timing out of range zeroed");
        CHECK(qwpng_apng_timing(NULL, 0u, &delay_ms, &loop_count,
                                &has_loop) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "timing NULL handle rejected");
        CHECK(qwpng_apng_frame_png(apng, 0u, NULL, &png_size) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT &&
                  png_size == 0u,
              "frame PNG NULL out rejected");
        CHECK(qwpng_apng_frame_png(apng, 0u, &png, NULL) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT && png == NULL,
              "frame PNG NULL size rejected");
        CHECK(qwpng_apng_frame_png(apng, 9u, &png, &png_size) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT &&
                  png == NULL && png_size == 0u,
              "frame PNG out of range rejected");
        qwpng_apng_close(apng);
    }

    build_png_header_only(&copy, 32769u, 1u, 8u, 6u);
    CHECK(qwpng_apng_open(copy.data, copy.size, &apng) ==
              QW_STATUS_ERR_RESOURCE_LIMIT && apng == NULL,
          "canvas dimension limit enforced");
    tb_free(&copy);

    build_png_header_only(&copy, 5000u, 4001u, 8u, 6u);
    CHECK(qwpng_apng_open(copy.data, copy.size, &apng) ==
              QW_STATUS_ERR_RESOURCE_LIMIT && apng == NULL,
          "canvas pixel limit enforced");
    tb_free(&copy);

    build_apng_huge_frame_pixels(&copy);
    CHECK(qwpng_apng_open(copy.data, copy.size, &apng) ==
              QW_STATUS_ERR_RESOURCE_LIMIT && apng == NULL,
          "total frame pixel limit enforced");
    tb_free(&copy);

    tb_free(&valid);
}

static void test_apng_bad_structure(void)
{
    static const uint8_t red[16] = {
        255u, 0u, 0u, 255u, 255u, 0u, 0u, 255u,
        255u, 0u, 0u, 255u, 255u, 0u, 0u, 255u
    };
    size_t red_size = 0u;
    uint8_t *red_z = zlib_rows(red, 2u, 2u, 8u, &red_size);
    TestBuf buf;
    QwPngApng *apng = NULL;
    if (red_z == NULL) {
        failures++;
        return;
    }

    /* acTL after IDAT. */
    png_begin(&buf);
    add_ihdr(&buf, 2u, 2u, 8u, 6u, 0u);
    add_chunk(&buf, "IDAT", red_z, red_size);
    add_actl(&buf, 1u, 0u);
    add_fctl(&buf, 0u, 2u, 2u, 0u, 0u, 1u, 1u, 0u, 0u);
    add_fdat(&buf, 1u, red_z, red_size);
    add_iend(&buf);
    CHECK(qwpng_apng_open(buf.data, buf.size, &apng) ==
              QW_STATUS_ERR_FORMAT && apng == NULL,
          "acTL after IDAT rejected");
    tb_free(&buf);

    /* fcTL before acTL. */
    png_begin(&buf);
    add_ihdr(&buf, 2u, 2u, 8u, 6u, 0u);
    add_fctl(&buf, 0u, 2u, 2u, 0u, 0u, 1u, 1u, 0u, 0u);
    add_actl(&buf, 1u, 0u);
    add_chunk(&buf, "IDAT", red_z, red_size);
    add_iend(&buf);
    CHECK(qwpng_apng_open(buf.data, buf.size, &apng) ==
              QW_STATUS_ERR_FORMAT && apng == NULL,
          "fcTL before acTL rejected");
    tb_free(&buf);

    /* fdAT before any fcTL. */
    png_begin(&buf);
    add_ihdr(&buf, 2u, 2u, 8u, 6u, 0u);
    add_actl(&buf, 1u, 0u);
    add_fdat(&buf, 0u, red_z, red_size);
    add_chunk(&buf, "IDAT", red_z, red_size);
    add_iend(&buf);
    CHECK(qwpng_apng_open(buf.data, buf.size, &apng) ==
              QW_STATUS_ERR_FORMAT && apng == NULL,
          "fdAT before fcTL rejected");
    tb_free(&buf);

    /* acTL says 2 frames but only one fcTL exists. */
    png_begin(&buf);
    add_ihdr(&buf, 2u, 2u, 8u, 6u, 0u);
    add_actl(&buf, 2u, 0u);
    add_chunk(&buf, "IDAT", red_z, red_size);
    add_fctl(&buf, 0u, 2u, 2u, 0u, 0u, 1u, 1u, 0u, 0u);
    add_fdat(&buf, 1u, red_z, red_size);
    add_iend(&buf);
    CHECK(qwpng_apng_open(buf.data, buf.size, &apng) ==
              QW_STATUS_ERR_FORMAT && apng == NULL,
          "acTL/fcTL count mismatch rejected");
    tb_free(&buf);

    /* One frame has no compressed data. */
    png_begin(&buf);
    add_ihdr(&buf, 2u, 2u, 8u, 6u, 0u);
    add_actl(&buf, 1u, 0u);
    add_chunk(&buf, "IDAT", red_z, red_size);
    add_fctl(&buf, 0u, 2u, 2u, 0u, 0u, 1u, 1u, 0u, 0u);
    add_iend(&buf);
    CHECK(qwpng_apng_open(buf.data, buf.size, &apng) ==
              QW_STATUS_ERR_FORMAT && apng == NULL,
          "frame without compressed data rejected");
    tb_free(&buf);

    free(red_z);
}

int main(void)
{
    test_apng_basic();
    test_apng_default_static();
    test_apng_indexed_gray16_interlaced();
    test_apng_fixtures();
    test_apng_errors();
    test_apng_bad_structure();
    if (failures != 0) {
        fprintf(stderr, "png APNG test: %d check(s) failed\n", failures);
        return 1;
    }
    puts("png APNG test: ok");
    return 0;
}
