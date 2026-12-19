#include <stdio.h>
#include <string.h>

#include "quirewise/deflate/deflate.h"
#include "quirewise/png/png.h"

static int fail(const char *message) {
    fprintf(stderr, "png_test: %s\n", message);
    return 1;
}

static int find_idat(const unsigned char *png, size_t size,
                     const unsigned char **payload, size_t *payload_size) {
    size_t position = 8u; /* signature */
    while (position + 8u <= size) {
        uint32_t length = ((uint32_t)png[position] << 24) |
                          ((uint32_t)png[position + 1] << 16) |
                          ((uint32_t)png[position + 2] << 8) |
                          (uint32_t)png[position + 3];
        const unsigned char *type = png + position + 4u;
        if (position + 12u + length > size) return 0;
        if (memcmp(type, "IDAT", 4u) == 0) {
            *payload = png + position + 8u;
            *payload_size = length;
            return 1;
        }
        if (memcmp(type, "IEND", 4u) == 0) return 0;
        position += 12u + length;
    }
    return 0;
}

static int check_png(const char *label, const unsigned char *png,
                     size_t png_size, uint32_t width, uint32_t height,
                     unsigned char color_type, const unsigned char *expected,
                     size_t expected_size) {
    unsigned char decoded[256];
    size_t decoded_size = 0;

    if (png_size < 8u || png[0] != 0x89u || png[1] != 'P' || png[2] != 'N' ||
        png[3] != 'G') {
        return fail(label);
    }
    {
        uint32_t width_read = ((uint32_t)png[16] << 24) |
                              ((uint32_t)png[17] << 16) |
                              ((uint32_t)png[18] << 8) | (uint32_t)png[19];
        uint32_t height_read = ((uint32_t)png[20] << 24) |
                               ((uint32_t)png[21] << 16) |
                               ((uint32_t)png[22] << 8) | (uint32_t)png[23];
        if (width_read != width) {
            return fail("IHDR width");
        }
        if (height_read != height) {
            return fail("IHDR height");
        }
    }
    if (png[24] != 8u) {
        return fail("IHDR bit depth");
    }
    if (png[25] != color_type) {
        return fail("IHDR color type");
    }
    {
        const unsigned char *idat = NULL;
        size_t idat_size = 0;
        QwStatus status;
        if (!find_idat(png, png_size, &idat, &idat_size)) {
            return fail("IDAT chunk");
        }
        status = qwdeflate_inflate_zlib_bounded(
            idat, idat_size, decoded, sizeof(decoded), &decoded_size);
        if (status != QW_STATUS_OK) {
            return fail("IDAT inflate");
        }
    }
    if (decoded_size != expected_size ||
        memcmp(decoded, expected, expected_size) != 0) {
        return fail("decoded rows differ");
    }
    (void)height;
    return 0;
}

int main(void) {
    unsigned char gray[16];
    unsigned char gray_rows[16];
    unsigned char rgb[24];
    unsigned char rgb_rows[32];
    unsigned char ga[4] = {10u, 255u, 20u, 128u};
    unsigned char ga_rows[5] = {0u, 10u, 255u, 20u, 128u};
    unsigned char rgba[8] = {255u, 0u, 0u, 255u, 0u, 255u, 0u, 0u};
    unsigned char rgba_rows[9] = {0u, 255u, 0u, 0u, 255u, 0u, 255u, 0u, 0u};
    unsigned char out[512];
    size_t out_size = 0;
    size_t gray_size = 0;
    size_t rgb_size = 0;
    size_t ga_size = 0;
    size_t rgba_size = 0;
    size_t i;

    for (i = 0; i < sizeof(gray); i++) gray[i] = (unsigned char)(i * 7u);
    for (i = 0; i < sizeof(rgb); i++) rgb[i] = (unsigned char)(i * 5u);

    /* 4x2 image: filter byte 0 then one row of pixels. */
    for (i = 0; i < 2u; i++) {
        gray_rows[i * 5u] = 0u;
        memcpy(gray_rows + i * 5u + 1u, gray + i * 4u, 4u);
    }
    for (i = 0; i < 2u; i++) {
        rgb_rows[i * 13u] = 0u;
        memcpy(rgb_rows + i * 13u + 1u, rgb + i * 12u, 12u);
    }

    if (qwpng_encode_gray8(gray, 4u, 2u, out, sizeof(out), &out_size) != QW_STATUS_OK) {
        return fail("gray encode");
    }
    gray_size = out_size;
    if (check_png("gray signature", out, out_size, 4u, 2u, 0u, gray_rows,
                  10u) != 0) {
        return 1;
    }

    if (qwpng_encode_rgb8(rgb, 4u, 2u, out, sizeof(out), &out_size) != QW_STATUS_OK) {
        return fail("rgb encode");
    }
    rgb_size = out_size;
    if (check_png("rgb signature", out, out_size, 4u, 2u, 2u, rgb_rows,
                  26u) != 0) {
        return 1;
    }

    if (qwpng_encode_gray_alpha8(ga, 2u, 1u, out, sizeof(out), &out_size) !=
        QW_STATUS_OK) {
        return fail("gray+alpha encode");
    }
    ga_size = out_size;
    if (check_png("gray+alpha signature", out, out_size, 2u, 1u, 4u, ga_rows,
                  5u) != 0) {
        return 1;
    }

    if (qwpng_encode_rgba8(rgba, 2u, 1u, out, sizeof(out), &out_size) !=
        QW_STATUS_OK) {
        return fail("rgba encode");
    }
    rgba_size = out_size;
    if (check_png("rgba signature", out, out_size, 2u, 1u, 6u, rgba_rows,
                  9u) != 0) {
        return 1;
    }

    if (qwpng_gray8_bound(4u, 2u) < gray_size ||
        qwpng_rgb8_bound(4u, 2u) < rgb_size ||
        qwpng_rgba8_bound(2u, 1u) < rgba_size ||
        qwpng_gray_alpha8_bound(2u, 1u) < ga_size) {
        return fail("bounds are too small");
    }
    if (qwpng_gray8_bound(0u, 2u) != 0u || qwpng_rgba8_bound(2u, 0u) != 0u ||
        qwpng_rgba8_bound(32769u, 1u) != 0u ||
        qwpng_rgba8_bound(10000u, 10000u) != 0u) {
        return fail("bounds accepted an invalid size");
    }
    /* Buffer too small: explicit error, out_size reset. */
    out_size = 123u;
    if (qwpng_encode_rgba8(rgba, 2u, 1u, out, 4u, &out_size) !=
            QW_STATUS_ERR_RESOURCE_LIMIT || out_size != 0u) {
        return fail("small output buffer");
    }
    if (qwpng_encode_rgb8(NULL, 2u, 1u, out, sizeof(out), &out_size) !=
            QW_STATUS_ERR_INVALID_ARGUMENT ||
        qwpng_encode_rgb8(rgb, 0u, 1u, out, sizeof(out), &out_size) !=
            QW_STATUS_ERR_INVALID_ARGUMENT ||
        qwpng_encode_rgb8(rgb, 2u, 1u, NULL, sizeof(out), &out_size) !=
            QW_STATUS_ERR_INVALID_ARGUMENT ||
        qwpng_encode_rgb8(rgb, 2u, 1u, out, sizeof(out), NULL) !=
            QW_STATUS_ERR_INVALID_ARGUMENT) {
        return fail("invalid encode arguments");
    }
    puts("png_test: ok");
    return 0;
}
