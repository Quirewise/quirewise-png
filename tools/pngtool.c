/*
 * pngcmd: decode a PNG to binary PPM, or encode a PPM to PNG.
 *
 *   pngcmd decode <in.png> <out.ppm>
 *   pngcmd encode gray|rgb <in.pgm|in.ppm> <out.png>
 *   pngcmd --version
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

static unsigned char *read_all(const char *path, size_t *out_size) {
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
    data = (unsigned char *)malloc(length > 0 ? (size_t)length : 1u);
    if (data != NULL && length > 0 &&
        fread(data, 1, (size_t)length, file) != (size_t)length) {
        free(data);
        data = NULL;
    }
    fclose(file);
    if (data != NULL) {
        *out_size = (size_t)length;
    }
    return data;
}

/* Parses a binary PGM/PPM header and returns the raster offset. */
static int parse_netpbm(const unsigned char *data, size_t size, int channels,
                        uint32_t *width, uint32_t *height, size_t *offset) {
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

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        printf("pngcmd 0.9.0 (abi %u)\n", (unsigned)qwpng_abi_version());
        return PNG_EXIT_OK;
    }
    if (argc == 4 && strcmp(argv[1], "decode") == 0) {
        size_t size = 0;
        unsigned char *data = read_all(argv[2], &size);
        uint8_t *pixels = NULL;
        uint32_t width = 0, height = 0;
        char header[64];
        size_t header_size;
        size_t raster;
        FILE *out;
        if (data == NULL) {
            fprintf(stderr, "pngcmd: cannot read %s\n", argv[2]);
            return PNG_EXIT_IO;
        }
        if (qwpng_decode_rgb8(data, size, &pixels, &width, &height) != QW_STATUS_OK) {
            free(data);
            fprintf(stderr, "pngcmd: cannot decode %s\n", argv[2]);
            return PNG_EXIT_FORMAT;
        }
        free(data);
        raster = (size_t)width * (size_t)height * 3u;
        header_size = (size_t)snprintf(header, sizeof(header), "P6\n%u %u\n255\n",
                                       width, height);
        out = fopen(argv[3], "wb");
        if (out == NULL) {
            qwpng_free(pixels);
            return PNG_EXIT_IO;
        }
        if (fwrite(header, 1, header_size, out) != header_size ||
            fwrite(pixels, 1, raster, out) != raster || fclose(out) != 0) {
            qwpng_free(pixels);
            fprintf(stderr, "pngcmd: write failed\n");
            return PNG_EXIT_IO;
        }
        qwpng_free(pixels);
        return PNG_EXIT_OK;
    }
    if (argc == 5 && strcmp(argv[1], "encode") == 0) {
        int gray = strcmp(argv[2], "gray") == 0;
        int rgb = strcmp(argv[2], "rgb") == 0;
        size_t size = 0;
        unsigned char *data;
        uint32_t width = 0, height = 0;
        size_t offset = 0;
        size_t capacity;
        unsigned char *encoded;
        size_t encoded_size = 0;
        FILE *out;
        if (!gray && !rgb) {
            fprintf(stderr, "pngcmd: encode expects gray or rgb\n");
            return PNG_EXIT_USAGE;
        }
        data = read_all(argv[3], &size);
        if (data == NULL) {
            return PNG_EXIT_IO;
        }
        if (!parse_netpbm(data, size, gray ? 1 : 3, &width, &height, &offset)) {
            free(data);
            fprintf(stderr, "pngcmd: cannot parse %s\n", argv[3]);
            return PNG_EXIT_FORMAT;
        }
        if (size - offset < (size_t)width * (size_t)height * (gray ? 1u : 3u)) {
            free(data);
            fprintf(stderr, "pngcmd: raster is shorter than the header says\n");
            return PNG_EXIT_FORMAT;
        }
        capacity = gray ? qwpng_gray8_bound(width, height)
                        : qwpng_rgb8_bound(width, height);
        encoded = (unsigned char *)malloc(capacity);
        if (encoded == NULL) {
            free(data);
            return PNG_EXIT_RESOURCE;
        }
        if (gray) {
            if (qwpng_encode_gray8(data + offset, width, height, encoded,
                                    capacity, &encoded_size) != QW_STATUS_OK) {
                free(encoded);
                free(data);
                return PNG_EXIT_FORMAT;
            }
        } else if (qwpng_encode_rgb8(data + offset, width, height, encoded,
                                      capacity, &encoded_size) != QW_STATUS_OK) {
            free(encoded);
            free(data);
            return PNG_EXIT_FORMAT;
        }
        free(data);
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
            "usage: pngcmd decode <in.png> <out.ppm>\n"
            "       pngcmd encode gray|rgb <in.pgm|in.ppm> <out.png>\n"
            "       pngcmd --version\n");
    return PNG_EXIT_USAGE;
}
