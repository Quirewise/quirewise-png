/*
 * Robustness smoke test: truncated and mutated PNG streams must never crash,
 * and the decoder must never expose a buffer on failure.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/png/png.h"

static int failures = 0;

#define CHECK(cond, message)                                                 \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL: %s (%s:%d)\n", message, __FILE__,        \
                    __LINE__);                                               \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static unsigned char *slurp(const char *path, size_t *out_size) {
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
    if (length <= 0 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }
    data = (unsigned char *)malloc((size_t)length);
    if (data != NULL && fread(data, 1, (size_t)length, file) != (size_t)length) {
        free(data);
        data = NULL;
    }
    fclose(file);
    if (data != NULL) {
        *out_size = (size_t)length;
    }
    return data;
}

static uint32_t rng_state = 0x85EBCA6Bu;

static uint32_t rng_next(void) {
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return rng_state;
}

static void decode_once(const unsigned char *data, size_t size) {
    uint8_t *pixels = NULL;
    uint32_t width = 0, height = 0;
    if (qwpng_decode_rgb8(data, size, &pixels, &width, &height) == QW_STATUS_OK) {
        CHECK(pixels != NULL, "successful decode returns a buffer");
        CHECK(width > 0u && height > 0u, "successful decode has dimensions");
        qwpng_free(pixels);
    } else {
        CHECK(pixels == NULL, "failed decode returns no buffer");
    }
}

int main(int argc, char **argv) {
    const char *directory = getenv("QW_PNG_DATA_DIR");
    char path[1024];
    const char *names[] = {"sample.png"};
    size_t n;
    uint32_t rounds = argc > 1 ? (uint32_t)strtoul(argv[1], NULL, 10) : 256u;

    if (directory == NULL || directory[0] == '\0') {
        directory = "tests/data/png";
    }
    CHECK(qwpng_abi_version() == QUIREWISE_PNG_ABI_VERSION, "abi version");
    for (n = 0; n < sizeof(names) / sizeof(names[0]); n++) {
        size_t size = 0, truncation;
        unsigned char *data;
        uint32_t round;
        snprintf(path, sizeof(path), "%s/%s", directory, names[n]);
        data = slurp(path, &size);
        CHECK(data != NULL, "fixture readable");
        if (data == NULL) {
            continue;
        }
        for (truncation = 1; truncation < size; truncation++) {
            decode_once(data, truncation);
        }
        for (round = 0; round < rounds; round++) {
            size_t index = (size_t)(rng_next() % (uint32_t)size);
            unsigned char saved = data[index];
            data[index] = (unsigned char)(saved ^ (unsigned char)(rng_next() | 1u));
            decode_once(data, size);
            data[index] = saved;
        }
        free(data);
    }
    if (failures != 0) {
        fprintf(stderr, "%d png robustness check(s) failed\n", failures);
        return 1;
    }
    printf("png robustness checks passed\n");
    return 0;
}
