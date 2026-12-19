/*
 * pngcmd: decode a PNG to PPM (opaque) or PAM (alpha preserved), or encode a
 * PGM/PPM/PAM raster to PNG.
 *
 *   pngcmd decode <in.png> <out.ppm|out.pam>
 *   pngcmd encode gray <in.pgm> <out.png>
 *   pngcmd encode rgb <in.ppm> <out.png>
 *   pngcmd encode rgba <in.pam> <out.png>
 *   pngcmd --version
 *
 * Decode output format follows the decoded pixels: GRAY8/RGB24 become a P6
 * PPM (gray is replicated to RGB); RGBA32 becomes a P7 PAM with DEPTH 4 so
 * transparency is preserved and never flattened onto a background.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/png/png.h"

enum {
    PNG_EXIT_OK = 0,
    PNG_EXIT_USAGE = 2,
    PNG_EXIT_FORMAT = 4,
    PNG_EXIT_IO = 5,
    PNG_EXIT_RESOURCE = 6
};

static int exit_for_status(QwStatus status)
{
    if (status == QW_STATUS_ERR_INVALID_ARGUMENT) {
        return PNG_EXIT_USAGE;
    }
    if (status == QW_STATUS_ERR_RESOURCE_LIMIT ||
        status == QW_STATUS_ERR_OUT_OF_MEMORY) {
        return PNG_EXIT_RESOURCE;
    }
    return PNG_EXIT_FORMAT;
}

static unsigned char *read_all(const char *path, size_t *out_size)
{
    FILE *file = fopen(path, "rb");
    unsigned char *data;
    long length;
    if (file == NULL) {
        return NULL;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    length = ftell(file);
    if (length < 0 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }
    data = (unsigned char *)malloc((size_t)length + 1u);
    if (data != NULL && length > 0 &&
        fread(data, 1, (size_t)length, file) != (size_t)length) {
        free(data);
        data = NULL;
    }
    if (data != NULL) {
        data[length > 0 ? (size_t)length : 0u] = 0u;
    }
    fclose(file);
    if (data != NULL) {
        *out_size = (size_t)length;
    }
    return data;
}

/* Parses a binary PGM/PPM header and returns the raster offset. */
static int parse_netpbm(const unsigned char *data, size_t size, int channels,
                        uint32_t *width, uint32_t *height, size_t *offset)
{
    size_t index = 0;
    int token = 0;
    uint32_t values[3] = {0u, 0u, 0u};
    while (token < 4 && index < size) {
        while (index < size && (data[index] == ' ' || data[index] == '\t' ||
                                data[index] == '\n' || data[index] == '\r')) {
            index++;
        }
        if (index < size && data[index] == '#') {
            while (index < size && data[index] != '\n') {
                index++;
            }
            continue;
        }
        if (index >= size) {
            break;
        }
        if (token == 0) {
            if (channels == 1 && data[index] != 'P') {
                return 0;
            }
            if (channels == 3 && data[index] != 'P') {
                return 0;
            }
            index++;
            if (index >= size || (channels == 1 && data[index] != '5') ||
                (channels == 3 && data[index] != '6')) {
                return 0;
            }
            index++;
            token++;
            continue;
        }
        {
            uint32_t value = 0u;
            int digits = 0;
            while (index < size && data[index] >= '0' && data[index] <= '9') {
                value = value * 10u + (uint32_t)(data[index] - '0');
                index++;
                digits++;
            }
            if (digits == 0) {
                return 0;
            }
            values[token - 1] = value;
            token++;
        }
    }
    if (token != 4 || index >= size) {
        return 0;
    }
    if (values[2] != 255u) {
        return 0;
    }
    index++; /* single whitespace byte before the raster */
    *width = values[0];
    *height = values[1];
    *offset = index;
    return 1;
}

/* Parses a P7 PAM header with DEPTH 4, MAXVAL 255 and returns the raster
 * offset. TUPLTYPE, if present, must be RGB_ALPHA. */
static int parse_pam_rgba(const unsigned char *data, size_t size,
                          uint32_t *width, uint32_t *height, size_t *offset)
{
    size_t index = 0;
    uint32_t values[2] = {0u, 0u};
    int have_width = 0;
    int have_height = 0;
    int have_depth = 0;
    int have_maxval = 0;
    int have_tupltype = 0;
    int end_seen = 0;

    if (size < 3u || data[0] != 'P' || data[1] != '7' ||
        !(data[2] == '\n' || data[2] == '\r' || data[2] == ' ' ||
          data[2] == '\t')) {
        return 0;
    }
    while (!end_seen && index < size) {
        size_t line_start = index;
        size_t line_end;
        size_t cursor;
        while (index < size && data[index] != '\n') {
            index++;
        }
        line_end = index;
        if (index < size && data[index] == '\n') {
            index++;
        }
        while (line_end > line_start &&
               (data[line_end - 1u] == '\r' || data[line_end - 1u] == ' ' ||
                data[line_end - 1u] == '\t')) {
            line_end--;
        }
        cursor = line_start;
        while (cursor < line_end &&
               (data[cursor] == ' ' || data[cursor] == '\t')) {
            cursor++;
        }
        if (cursor >= line_end || data[cursor] == '#') {
            continue;
        }
        if (line_end - cursor >= 6u &&
            memcmp(data + cursor, "ENDHDR", 6u) == 0 &&
            (line_end - cursor == 6u || data[cursor + 6u] == ' ' ||
             data[cursor + 6u] == '\t')) {
            end_seen = 1;
            break;
        }
        if (line_end - cursor > 6u &&
            memcmp(data + cursor, "WIDTH ", 6u) == 0) {
            values[0] = (uint32_t)strtoul((const char *)data + cursor + 6u,
                                          NULL, 10);
            have_width = 1;
        } else if (line_end - cursor > 7u &&
                   memcmp(data + cursor, "HEIGHT ", 7u) == 0) {
            values[1] = (uint32_t)strtoul((const char *)data + cursor + 7u,
                                          NULL, 10);
            have_height = 1;
        } else if (line_end - cursor > 6u &&
                   memcmp(data + cursor, "DEPTH ", 6u) == 0) {
            if (strtoul((const char *)data + cursor + 6u, NULL, 10) != 4u) {
                return 0;
            }
            have_depth = 1;
        } else if (line_end - cursor > 7u &&
                   memcmp(data + cursor, "MAXVAL ", 7u) == 0) {
            if (strtoul((const char *)data + cursor + 7u, NULL, 10) != 255u) {
                return 0;
            }
            have_maxval = 1;
        } else if (line_end - cursor > 9u &&
                   memcmp(data + cursor, "TUPLTYPE ", 9u) == 0) {
            const char *value = (const char *)data + cursor + 9u;
            size_t length = line_end - (cursor + 9u);
            if (length != 9u || memcmp(value, "RGB_ALPHA", 9u) != 0) {
                return 0;
            }
            have_tupltype = 1;
        }
    }
    if (!end_seen || !have_width || !have_height || !have_depth ||
        !have_maxval || !have_tupltype) {
        return 0;
    }
    if (values[0] == 0u || values[1] == 0u) {
        return 0;
    }
    *width = values[0];
    *height = values[1];
    *offset = index;
    return 1;
}

static int write_decode_output(const char *path, const QwPngImage *image)
{
    FILE *out = fopen(path, "wb");
    if (out == NULL) {
        return PNG_EXIT_IO;
    }
    if (image->format == QW_PNG_PIXEL_RGBA32) {
        char header[160];
        size_t header_size = (size_t)snprintf(
            header, sizeof(header),
            "P7\nWIDTH %u\nHEIGHT %u\nDEPTH 4\nMAXVAL 255\n"
            "TUPLTYPE RGB_ALPHA\nENDHDR\n",
            image->width, image->height);
        if (fwrite(header, 1, header_size, out) != header_size ||
            fwrite(image->pixels, 1, image->size, out) != image->size ||
            fclose(out) != 0) {
            return PNG_EXIT_IO;
        }
        return PNG_EXIT_OK;
    }
    if (image->format == QW_PNG_PIXEL_RGB24) {
        char header[64];
        size_t header_size = (size_t)snprintf(
            header, sizeof(header), "P6\n%u %u\n255\n", image->width,
            image->height);
        if (fwrite(header, 1, header_size, out) != header_size ||
            fwrite(image->pixels, 1, image->size, out) != image->size ||
            fclose(out) != 0) {
            return PNG_EXIT_IO;
        }
        return PNG_EXIT_OK;
    }
    /* GRAY8: emit a P6 PPM with the gray value replicated across RGB. */
    {
        char header[64];
        size_t header_size = (size_t)snprintf(
            header, sizeof(header), "P6\n%u %u\n255\n", image->width,
            image->height);
        size_t pixels = (size_t)image->width * (size_t)image->height;
        size_t index;
        if (fwrite(header, 1, header_size, out) != header_size) {
            fclose(out);
            return PNG_EXIT_IO;
        }
        for (index = 0u; index < pixels; ++index) {
            unsigned char value = image->pixels[index];
            unsigned char rgb[3] = {value, value, value};
            if (fwrite(rgb, 1, sizeof(rgb), out) != sizeof(rgb)) {
                fclose(out);
                return PNG_EXIT_IO;
            }
        }
        if (fclose(out) != 0) {
            return PNG_EXIT_IO;
        }
        return PNG_EXIT_OK;
    }
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        printf("pngcmd 0.10.0 (abi %u)\n", (unsigned)qwpng_abi_version());
        return PNG_EXIT_OK;
    }
    if (argc == 4 && strcmp(argv[1], "decode") == 0) {
        size_t size = 0;
        unsigned char *data = read_all(argv[2], &size);
        QwPngImage image;
        QwStatus status;
        int exit_code;
        if (data == NULL) {
            fprintf(stderr, "pngcmd: cannot read %s\n", argv[2]);
            return PNG_EXIT_IO;
        }
        memset(&image, 0, sizeof(image));
        status = qwpng_decode(data, size, &image);
        free(data);
        if (status != QW_STATUS_OK) {
            fprintf(stderr, "pngcmd: cannot decode %s (%s)\n", argv[2],
                    qw_status_name(status));
            return exit_for_status(status);
        }
        exit_code = write_decode_output(argv[3], &image);
        if (exit_code != PNG_EXIT_OK) {
            fprintf(stderr, "pngcmd: write failed\n");
        }
        qwpng_image_release(&image);
        return exit_code;
    }
    if (argc == 5 && strcmp(argv[1], "encode") == 0) {
        int gray = strcmp(argv[2], "gray") == 0;
        int rgb = strcmp(argv[2], "rgb") == 0;
        int rgba = strcmp(argv[2], "rgba") == 0;
        size_t size = 0;
        unsigned char *data;
        uint32_t width = 0;
        uint32_t height = 0;
        size_t offset = 0;
        size_t channels;
        size_t capacity;
        unsigned char *encoded;
        size_t encoded_size = 0;
        FILE *out;
        QwStatus status;
        if (!gray && !rgb && !rgba) {
            fprintf(stderr, "pngcmd: encode expects gray, rgb or rgba\n");
            return PNG_EXIT_USAGE;
        }
        data = read_all(argv[3], &size);
        if (data == NULL) {
            return PNG_EXIT_IO;
        }
        if (rgba) {
            if (!parse_pam_rgba(data, size, &width, &height, &offset)) {
                free(data);
                fprintf(stderr, "pngcmd: cannot parse %s\n", argv[3]);
                return PNG_EXIT_FORMAT;
            }
            channels = 4u;
        } else {
            channels = gray ? 1u : 3u;
            if (!parse_netpbm(data, size, gray ? 1 : 3, &width, &height,
                              &offset)) {
                free(data);
                fprintf(stderr, "pngcmd: cannot parse %s\n", argv[3]);
                return PNG_EXIT_FORMAT;
            }
        }
        if (offset > size || (size_t)width > SIZE_MAX / channels ||
            (size_t)height > SIZE_MAX / ((size_t)width * channels) ||
            size - offset < (size_t)width * (size_t)height * channels) {
            free(data);
            fprintf(stderr, "pngcmd: raster is shorter than the header says\n");
            return PNG_EXIT_FORMAT;
        }
        capacity = gray    ? qwpng_gray8_bound(width, height)
                   : rgb   ? qwpng_rgb8_bound(width, height)
                           : qwpng_rgba8_bound(width, height);
        encoded = capacity != 0u ? (unsigned char *)malloc(capacity) : NULL;
        if (encoded == NULL) {
            free(data);
            return PNG_EXIT_RESOURCE;
        }
        if (gray) {
            status = qwpng_encode_gray8(data + offset, width, height, encoded,
                                        capacity, &encoded_size);
        } else if (rgb) {
            status = qwpng_encode_rgb8(data + offset, width, height, encoded,
                                       capacity, &encoded_size);
        } else {
            status = qwpng_encode_rgba8(data + offset, width, height, encoded,
                                        capacity, &encoded_size);
        }
        free(data);
        if (status != QW_STATUS_OK) {
            free(encoded);
            fprintf(stderr, "pngcmd: cannot encode %s\n", argv[4]);
            return exit_for_status(status);
        }
        out = fopen(argv[4], "wb");
        if (out == NULL) {
            free(encoded);
            return PNG_EXIT_IO;
        }
        if (fwrite(encoded, 1, encoded_size, out) != encoded_size ||
            fclose(out) != 0) {
            free(encoded);
            return PNG_EXIT_IO;
        }
        free(encoded);
        return PNG_EXIT_OK;
    }
    fprintf(stderr,
            "usage: pngcmd decode <in.png> <out.ppm|out.pam>\n"
            "       pngcmd encode gray|rgb|rgba <in.pgm|in.ppm|in.pam> <out.png>\n"
            "       pngcmd --version\n");
    return PNG_EXIT_USAGE;
}
