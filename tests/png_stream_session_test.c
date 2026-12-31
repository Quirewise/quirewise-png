/* Streaming PNG session tests: bounded open reads, multi-block stored zlib
 * streams with IDAT chunk splitting, checkpoint creation on a full scan,
 * checkpoint-resumed region reads, early stop, cancellation, budget negatives
 * and interlaced-open/animated diagnostics (Adam7 pixels are covered by
 * png_stream_interlaced_test). */
#include <quirewise/png/png.h>
#include <quirewise/deflate/deflate.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_WIDTH 1200u
#define TEST_HEIGHT 3000u
#define TEST_ROW_SPAN (TEST_WIDTH * 3u + 1u)
#define TEST_IDAT_CHUNK 60000u
#define TEST_STORED_BLOCK 60000u

typedef struct MemoryReader {
    const uint8_t *data;
    size_t size;
    size_t calls;
    size_t served;
    size_t cancel_after;
    int cancel;
} MemoryReader;

static QwStatus mem_read_at(void *user, uint64_t offset, uint8_t *dst,
                            size_t size, size_t *out_read)
{
    MemoryReader *reader = (MemoryReader *)user;
    size_t want = 0u;
    *out_read = 0u;
    if (reader->cancel) {
        return QW_STATUS_ERR_CANCELLED;
    }
    if (offset > reader->size) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    want = reader->size - (size_t)offset;
    if (want > size) {
        want = size;
    }
    memcpy(dst, reader->data + (size_t)offset, want);
    *out_read = want;
    reader->calls++;
    reader->served += want;
    if (reader->cancel_after != 0u && reader->served >= reader->cancel_after) {
        reader->cancel = 1;
    }
    return QW_STATUS_OK;
}

static int mem_cancel(void *user)
{
    return ((MemoryReader *)user)->cancel;
}

/* Reader for the failed-fill cache regression: a request crossing `cutoff`
 * either writes the prefix then reports ERR_IO, or reports OK with that short
 * progress exactly once. */
typedef struct FaultReader {
    const uint8_t *data;
    size_t size;
    uint64_t cutoff;
    int fail;
    int ok_short_once;
    size_t calls;
    size_t served;
    size_t failed_calls;
    size_t ok_short_hits;
} FaultReader;

static QwStatus fault_read_at(void *user, uint64_t offset, uint8_t *dst,
                              size_t size, size_t *out_read)
{
    FaultReader *r = (FaultReader *)user;
    size_t want;
    *out_read = 0u;
    r->calls++;
    if (offset > (uint64_t)r->size) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    want = r->size - (size_t)offset;
    if (want > size) {
        want = size;
    }
    if (r->fail && offset < r->cutoff &&
        offset + (uint64_t)size > r->cutoff) {
        size_t partial = (size_t)(r->cutoff - offset);
        if (partial > want) {
            partial = want;
        }
        if (partial != 0u) {
            memcpy(dst, r->data + (size_t)offset, partial);
        }
        *out_read = partial;
        r->served += partial;
        r->failed_calls++;
        return QW_STATUS_ERR_IO;
    }
    if (r->ok_short_once && offset < r->cutoff &&
        offset + (uint64_t)size > r->cutoff) {
        size_t partial = (size_t)(r->cutoff - offset);
        if (partial > want) {
            partial = want;
        }
        want = partial;
        r->ok_short_once = 0;
        r->ok_short_hits++;
    }
    if (want != 0u) {
        memcpy(dst, r->data + (size_t)offset, want);
    }
    *out_read = want;
    r->served += want;
    return QW_STATUS_OK;
}

static uint8_t pattern_r(unsigned x, unsigned y)
{
    return (uint8_t)((x * 7u + y * 13u) & 0xffu);
}

static uint8_t pattern_g(unsigned x, unsigned y)
{
    return (uint8_t)((x * 3u + y * 5u + 1u) & 0xffu);
}

static uint8_t pattern_b(unsigned x, unsigned y)
{
    return (uint8_t)((x ^ y) & 0xffu);
}

static void put_be32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)(value >> 24);
    p[1] = (uint8_t)(value >> 16);
    p[2] = (uint8_t)(value >> 8);
    p[3] = (uint8_t)value;
}

typedef struct Writer {
    uint8_t *data;
    size_t size;
    size_t cap;
    int failed;
} Writer;

static void put_bytes(Writer *w, const void *data, size_t size)
{
    if (w->failed || w->size > w->cap || size > w->cap - w->size) {
        w->failed = 1;
        return;
    }
    memcpy(w->data + w->size, data, size);
    w->size += size;
}

static void put_chunk(Writer *w, const char *type, const uint8_t *data,
                      size_t size)
{
    uint8_t *combined;
    uint32_t crc;
    uint8_t be[4];
    if (w->failed) {
        return;
    }
    combined = (uint8_t *)malloc(size + 4u);
    if (combined == NULL) {
        w->failed = 1;
        return;
    }
    memcpy(combined, type, 4u);
    if (size > 0u) {
        memcpy(combined + 4u, data, size);
    }
    crc = qwdeflate_crc32(combined, size + 4u);
    free(combined);
    put_be32(be, (uint32_t)size);
    put_bytes(w, be, 4u);
    put_bytes(w, type, 4u);
    put_bytes(w, data, size);
    put_be32(be, crc);
    put_bytes(w, be, 4u);
}

/* Build a PNG whose zlib stream consists of stored blocks of at most
 * TEST_STORED_BLOCK raw bytes, split across IDAT chunks of TEST_IDAT_CHUNK
 * bytes.  The extra_acTL flag adds an acTL chunk before IDAT; the interlace
 * flag sets the IHDR interlace byte.  Neither is a valid decodable image. */
static uint8_t *build_png(size_t *out_size, int extra_acTL, int interlace,
                          size_t *out_zlib_size)
{
    size_t raw_bytes = (size_t)TEST_ROW_SPAN * TEST_HEIGHT;
    size_t block_count = (raw_bytes + TEST_STORED_BLOCK - 1u) /
                         TEST_STORED_BLOCK;
    size_t zlib_size = 2u + block_count * 5u + raw_bytes + 4u;
    size_t png_cap = zlib_size + raw_bytes + 8192u +
                     (zlib_size / TEST_IDAT_CHUNK + 4u) * 20u;
    uint8_t *zlib = (uint8_t *)malloc(zlib_size);
    uint8_t *png = (uint8_t *)malloc(png_cap);
    Writer w;
    size_t pos = 0u, raw = 0u;
    uint32_t adler;
    uint8_t ihdr[13];
    size_t i;

    if (zlib == NULL || png == NULL) {
        free(zlib);
        free(png);
        return NULL;
    }
    zlib[pos++] = 0x78u;
    zlib[pos++] = 0x01u;
    while (raw < raw_bytes) {
        size_t take = raw_bytes - raw;
        uint8_t header[5];
        uint16_t len;
        if (take > TEST_STORED_BLOCK) {
            take = TEST_STORED_BLOCK;
        }
        header[0] = raw + take == raw_bytes ? 0x01u : 0x00u;
        len = (uint16_t)take;
        header[1] = (uint8_t)(len & 0xffu);
        header[2] = (uint8_t)(len >> 8);
        header[3] = (uint8_t)(~len & 0xffu);
        header[4] = (uint8_t)((~len >> 8) & 0xffu);
        memcpy(zlib + pos, header, 5u);
        pos += 5u;
        /* Raw rows: filter byte 0 followed by RGB pixels. */
        {
            size_t produced = 0u;
            while (produced < take) {
                size_t row_offset = raw + produced;
                size_t y = row_offset / TEST_ROW_SPAN;
                size_t x_byte = row_offset % TEST_ROW_SPAN;
                size_t row_take = TEST_ROW_SPAN - x_byte;
                if (row_take > take - produced) {
                    row_take = take - produced;
                }
                if (x_byte == 0u) {
                    zlib[pos++] = 0u;
                    x_byte = 1u;
                    produced++;
                    row_take--;
                }
                {
                    size_t count = 0u;
                    while (count < row_take) {
                        size_t pixel_index = x_byte - 1u + count;
                        unsigned x = (unsigned)(pixel_index / 3u);
                        unsigned c = (unsigned)(pixel_index % 3u);
                        uint8_t v = c == 0u ? pattern_r(x, (unsigned)y)
                                    : c == 1u ? pattern_g(x, (unsigned)y)
                                              : pattern_b(x, (unsigned)y);
                        zlib[pos++] = v;
                        count++;
                    }
                    produced += row_take;
                }
            }
        }
        raw += take;
    }
    adler = qwdeflate_adler32(NULL, 0u);
    {
        /* Compute Adler-32 over the raw image bytes.  The rows are rebuilt
         * here into a contiguous buffer because the stored payload already
         * holds them; this keeps the fixture independent of the decoder. */
        uint8_t *plain = (uint8_t *)malloc(raw_bytes);
        if (plain == NULL) {
            free(zlib);
            free(png);
            return NULL;
        }
        for (i = 0u; i < raw_bytes; ++i) {
            size_t y = i / TEST_ROW_SPAN;
            size_t x_byte = i % TEST_ROW_SPAN;
            if (x_byte == 0u) {
                plain[i] = 0u;
            } else {
                size_t pixel_index = x_byte - 1u;
                unsigned x = (unsigned)(pixel_index / 3u);
                unsigned c = (unsigned)(pixel_index % 3u);
                plain[i] = c == 0u ? pattern_r(x, (unsigned)y)
                           : c == 1u ? pattern_g(x, (unsigned)y)
                                     : pattern_b(x, (unsigned)y);
            }
        }
        adler = qwdeflate_adler32(plain, raw_bytes);
        free(plain);
    }
    zlib[pos++] = (uint8_t)(adler >> 24);
    zlib[pos++] = (uint8_t)(adler >> 16);
    zlib[pos++] = (uint8_t)(adler >> 8);
    zlib[pos++] = (uint8_t)adler;
    if (pos != zlib_size) {
        free(zlib);
        free(png);
        return NULL;
    }

    memset(&w, 0, sizeof(w));
    w.data = png;
    w.cap = png_cap;
    put_bytes(&w, "\x89PNG\r\n\x1a\n", 8u);
    put_be32(ihdr, TEST_WIDTH);
    put_be32(ihdr + 4u, TEST_HEIGHT);
    ihdr[8] = 8u;
    ihdr[9] = 2u;
    ihdr[10] = 0u;
    ihdr[11] = 0u;
    ihdr[12] = (uint8_t)(interlace ? 1 : 0);
    put_chunk(&w, "IHDR", ihdr, sizeof(ihdr));
    if (extra_acTL) {
        uint8_t actl[8] = {0, 0, 0, 1, 0, 0, 0, 0};
        put_chunk(&w, "acTL", actl, sizeof(actl));
    }
    pos = 0u;
    while (pos < zlib_size) {
        size_t take = zlib_size - pos;
        if (take > TEST_IDAT_CHUNK) {
            take = TEST_IDAT_CHUNK;
        }
        put_chunk(&w, "IDAT", zlib + pos, take);
        pos += take;
    }
    put_chunk(&w, "IEND", NULL, 0u);
    free(zlib);
    if (w.failed) {
        free(png);
        return NULL;
    }
    *out_size = w.size;
    if (out_zlib_size != NULL) {
        *out_zlib_size = zlib_size;
    }
    return png;
}

static int check_pixel(const uint8_t *out, uint32_t out_w, uint32_t ox,
                       uint32_t oy, uint32_t sx, uint32_t sy)
{
    const uint8_t *p = out + ((size_t)oy * out_w + ox) * 4u;
    return p[0] == pattern_r(sx, sy) && p[1] == pattern_g(sx, sy) &&
           p[2] == pattern_b(sx, sy) && p[3] == 255u;
}

static uint8_t *read_stream_fixture(const char *relative, size_t *out_size)
{
    const char *directory = getenv("QW_PNG_DATA_DIR");
    char path[1024];
    FILE *file;
    long length;
    uint8_t *data;

    *out_size = 0u;
    if (directory == NULL || directory[0] == '\0' ||
        snprintf(path, sizeof(path), "%s/%s", directory, relative) < 0) {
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

static void options_init(QwPngStreamOptions *o, MemoryReader *reader,
                         size_t total)
{
    memset(o, 0, sizeof(*o));
    o->struct_size = sizeof(*o);
    o->read_at = mem_read_at;
    o->user = reader;
    o->total_size = total;
}

static void fault_options_init(QwPngStreamOptions *o, FaultReader *reader,
                               size_t total)
{
    memset(o, 0, sizeof(*o));
    o->struct_size = sizeof(*o);
    o->read_at = fault_read_at;
    o->user = reader;
    o->total_size = total;
}

int main(void)
{
    size_t png_size = 0u;
    size_t zlib_size = 0u;
    uint8_t *png = build_png(&png_size, 0, 0, &zlib_size);
    MemoryReader reader;
    QwPngStreamSession *session = NULL;
    QwPngStreamOptions opts;
    QwPngStreamStats stats;
    uint8_t *out = NULL;
    uint32_t out_w, out_h;
    int ok = 1;

    if (png == NULL) {
        fprintf(stderr, "fixture build failed\n");
        return 2;
    }
    out = (uint8_t *)malloc((size_t)TEST_WIDTH * TEST_HEIGHT * 4u);
    if (out == NULL) {
        free(png);
        return 2;
    }
    memset(&reader, 0, sizeof(reader));
    reader.data = png;
    reader.size = png_size;
    options_init(&opts, &reader, png_size);

    /* Open reads only bounded header bytes, not the IDAT payload. */
    if (qwpng_stream_session_create(&opts, &session) != QW_STATUS_OK ||
        session == NULL) {
        fprintf(stderr, "session create failed\n");
        free(png);
        free(out);
        return 1;
    }
    if (reader.served > 256u * 1024u || reader.calls > 4u) {
        fprintf(stderr, "open not bounded: calls=%zu served=%zu\n",
                reader.calls, reader.served);
        ok = 0;
    }
    if (qwpng_stream_probe(&opts, &(QwPngStreamProbe){0}) != QW_STATUS_OK) {
        fprintf(stderr, "probe failed\n");
        ok = 0;
    }

    /* Fit-style scan at 1/4 scale: scans the whole image once and builds
     * checkpoints. */
    options_init(&opts, &reader, png_size);
    opts.sampling = 2u;
    opts.width = TEST_WIDTH;
    opts.height = TEST_HEIGHT;
    opts.scale_num = 1u;
    opts.scale_den = 4u;
    opts.out_width = 300u;
    opts.out_height = 750u;
    out_w = opts.out_width;
    out_h = opts.out_height;
    reader.calls = 0u;
    reader.served = 0u;
    if (qwpng_stream_session_decode(session, &opts, out,
                                    (size_t)out_w * out_h * 4u, &stats) !=
            QW_STATUS_OK ||
        stats.source_rows_scanned < TEST_HEIGHT - 4u ||
        stats.source_rows_scanned > TEST_HEIGHT ||
        stats.output_pixels != (uint64_t)out_w * out_h ||
        stats.resumed != 0u || stats.checkpoints == 0u ||
        stats.index_bytes > stats.index_limit_bytes) {
        fprintf(stderr, "fit scan failed: rows=%llu cps=%u index=%llu\n",
                (unsigned long long)stats.source_rows_scanned,
                stats.checkpoints, (unsigned long long)stats.index_bytes);
        ok = 0;
    }
    /* Read-ahead must coalesce the sequential scan into large reads. */
    if (reader.calls > 400u) {
        fprintf(stderr, "scan read amplification: calls=%zu\n", reader.calls);
        ok = 0;
    }
    {
        uint32_t sx, sy;
        for (sy = 0u; sy < 4u; ++sy) {
            for (sx = 0u; sx < 4u; ++sx) {
                uint32_t ox = sx * 71u + 3u;
                uint32_t oy = sy * 177u + 5u;
                if (!check_pixel(out, out_w, ox, oy, ox * 4u + 2u,
                                 oy * 4u + 2u)) {
                    fprintf(stderr, "fit pixel mismatch at %u,%u\n", ox, oy);
                    ok = 0;
                }
            }
        }
    }

    /* A region near the bottom resumes from the nearest checkpoint. */
    {
        uint32_t x = 300u, y = 2800u, w = 256u, h = 200u;
        uint32_t oy, ox;
        options_init(&opts, &reader, png_size);
        opts.x = x;
        opts.y = y;
        opts.width = w;
        opts.height = h;
        opts.out_width = w;
        opts.out_height = h;
        reader.calls = 0u;
        reader.served = 0u;
        if (qwpng_stream_session_decode(session, &opts, out,
                                        (size_t)w * h * 4u, &stats) !=
                QW_STATUS_OK ||
            stats.resumed != 1u || stats.resume_first_row <= 1000u ||
            stats.source_rows_scanned >= 1500u ||
            stats.source_rows_scanned * TEST_WIDTH !=
                stats.source_pixels_scanned ||
            (stats.flags & QW_PNG_STREAM_FLAG_CHECKPOINT_RESUMED) == 0u) {
            fprintf(stderr, "resumed tile failed: resumed=%u first=%llu "
                            "rows=%llu flags=%u\n",
                    stats.resumed,
                    (unsigned long long)stats.resume_first_row,
                    (unsigned long long)stats.source_rows_scanned,
                    stats.flags);
            ok = 0;
        }
        for (oy = 0u; oy < h; ++oy) {
            for (ox = 0u; ox < w; ++ox) {
                if (!check_pixel(out, w, ox, oy, x + ox, y + oy)) {
                    fprintf(stderr, "tile pixel mismatch %u,%u\n", ox, oy);
                    ok = 0;
                    break;
                }
            }
            if (!ok) break;
        }
        if (reader.served > 4u * 1024u * 1024u) {
            fprintf(stderr, "resumed tile read too much: %zu\n", reader.served);
            ok = 0;
        }
    }

    /* A tile at the top has no earlier checkpoint and early-stops after the
     * target rows; it must not scan the whole image. */
    {
        uint32_t x = 100u, y = 0u, w = 128u, h = 64u;
        uint32_t oy, ox;
        options_init(&opts, &reader, png_size);
        opts.x = x;
        opts.y = y;
        opts.width = w;
        opts.height = h;
        reader.calls = 0u;
        reader.served = 0u;
        if (qwpng_stream_session_decode(session, &opts, out,
                                        (size_t)w * h * 4u, &stats) !=
                QW_STATUS_OK ||
            stats.source_rows_scanned >= 300u ||
            stats.resumed != 0u) {
            fprintf(stderr, "top tile failed: rows=%llu resumed=%u\n",
                    (unsigned long long)stats.source_rows_scanned,
                    stats.resumed);
            ok = 0;
        }
        for (oy = 0u; oy < h; ++oy) {
            for (ox = 0u; ox < w; ++ox) {
                if (!check_pixel(out, w, ox, oy, x + ox, y + oy)) {
                    fprintf(stderr, "top tile pixel mismatch\n");
                    ok = 0;
                    break;
                }
            }
            if (!ok) break;
        }
    }

    /* Budget negatives are rejected before row buffers are allocated: the
     * reader must not be touched by the rejected call. */
    {
        size_t calls_before;
        options_init(&opts, &reader, png_size);
        opts.x = 0u;
        opts.y = 0u;
        opts.width = 100u;
        opts.height = 100u;
        opts.max_working_bytes = 1024u;
        calls_before = reader.calls;
        if (qwpng_stream_session_decode(session, &opts, out,
                                        (size_t)100u * 100u * 4u, &stats) !=
                QW_STATUS_ERR_RESOURCE_LIMIT ||
            reader.calls != calls_before) {
            fprintf(stderr, "working budget negative not rejected early\n");
            ok = 0;
        }
        options_init(&opts, &reader, png_size);
        opts.x = 0u;
        opts.y = 0u;
        opts.width = 100u;
        opts.height = 100u;
        opts.max_output_bytes = (uint64_t)100u * 100u * 4u - 1u;
        if (qwpng_stream_session_decode(session, &opts, out,
                                        (size_t)100u * 100u * 4u, &stats) !=
                QW_STATUS_ERR_RESOURCE_LIMIT) {
            fprintf(stderr, "output budget negative not rejected\n");
            ok = 0;
        }
    }
    qwpng_stream_session_close(session);
    session = NULL;

    /* Cancellation mid-scan. */
    {
        MemoryReader cancel;
        memset(&cancel, 0, sizeof(cancel));
        cancel.data = png;
        cancel.size = png_size;
        cancel.cancel_after = 1024u * 1024u;
        options_init(&opts, &cancel, png_size);
        opts.width = TEST_WIDTH;
        opts.height = TEST_HEIGHT;
        opts.cancel = mem_cancel;
        opts.cancel_user = &cancel;
        if (qwpng_decode_region_stream(&opts, out,
                                       (size_t)TEST_WIDTH * TEST_HEIGHT * 4u,
                                       &stats) != QW_STATUS_ERR_CANCELLED) {
            fprintf(stderr, "mid-scan cancel not observed\n");
            ok = 0;
        }
    }

    /* Adam7 opens as a streaming session (detailed pixel tests live in
     * png_stream_interlaced_test).  Animated APNG sources are accepted and
     * stream their default image (IDAT); the probe reports both flags. */
    {
        uint8_t *bad;
        size_t bad_size = 0u;
        QwPngStreamProbe probe;
        MemoryReader r;
        if (ok) {
            bad = build_png(&bad_size, 0, 1, NULL);
            if (bad == NULL) {
                ok = 0;
            } else {
                memset(&r, 0, sizeof(r));
                r.data = bad;
                r.size = bad_size;
                options_init(&opts, &r, bad_size);
                memset(&probe, 0, sizeof(probe));
                if (qwpng_stream_probe(&opts, &probe) != QW_STATUS_OK ||
                    probe.interlace != 1u ||
                    qwpng_stream_session_create(&opts, &session) !=
                        QW_STATUS_OK ||
                    session == NULL) {
                    fprintf(stderr, "interlaced diagnostics failed\n");
                    ok = 0;
                }
                if (session != NULL) {
                    qwpng_stream_session_close(session);
                    session = NULL;
                }
                free(bad);
            }
        }
        if (ok) {
            bad = build_png(&bad_size, 1, 0, NULL);
            if (bad == NULL) {
                ok = 0;
            } else {
                size_t full_bytes = (size_t)TEST_WIDTH * TEST_HEIGHT * 4u;
                memset(&r, 0, sizeof(r));
                r.data = bad;
                r.size = bad_size;
                options_init(&opts, &r, bad_size);
                memset(&probe, 0, sizeof(probe));
                if (qwpng_stream_probe(&opts, &probe) != QW_STATUS_OK ||
                    probe.animated != 1u ||
                    qwpng_stream_session_create(&opts, &session) !=
                        QW_STATUS_OK ||
                    session == NULL) {
                    fprintf(stderr,
                            "animated default-image session not accepted\n");
                    ok = 0;
                }
                if (session != NULL) {
                    opts.x = 0u;
                    opts.y = 0u;
                    opts.width = TEST_WIDTH;
                    opts.height = TEST_HEIGHT;
                    opts.out_width = TEST_WIDTH;
                    opts.out_height = TEST_HEIGHT;
                    opts.sampling = 1u;
                    memset(out, 0, full_bytes);
                    memset(&stats, 0, sizeof(stats));
                    if (qwpng_stream_session_decode(session, &opts, out,
                                                    full_bytes,
                                                    &stats) !=
                            QW_STATUS_OK ||
                        !check_pixel(out, TEST_WIDTH, 0u, 0u, 0u, 0u) ||
                        !check_pixel(out, TEST_WIDTH, TEST_WIDTH - 1u,
                                     TEST_HEIGHT - 1u, TEST_WIDTH - 1u,
                                     TEST_HEIGHT - 1u)) {
                        fprintf(stderr,
                                "animated default-image stream failed\n");
                        ok = 0;
                    }
                    qwpng_stream_session_close(session);
                    session = NULL;
                }
                free(bad);
            }
        }
    }

    /* Independent APNG fixture (two-frame-rgba.apng): the 2x2 default image
     * is carried by IDAT and fcTL/fdAT chunks follow it.  Streaming decodes
     * the default image, skips the post-IDAT animation chunks after CRC
     * validation, and supports cancel + retry and budget rejection. */
    {
        static const uint8_t expected[16] = {
            255u, 0u, 0u, 255u, 255u, 0u, 0u, 255u,
            255u, 0u, 0u, 255u, 255u, 0u, 0u, 255u
        };
        size_t fixture_size = 0u;
        uint8_t *fixture = read_stream_fixture("apng/two-frame-rgba.apng",
                                               &fixture_size);
        if (fixture == NULL) {
            fprintf(stderr, "apng stream fixture missing\n");
            ok = 0;
        } else {
            MemoryReader ar;
            QwPngStreamSession *as = NULL;
            QwPngStreamProbe probe;
            memset(&ar, 0, sizeof(ar));
            ar.data = fixture;
            ar.size = fixture_size;
            options_init(&opts, &ar, fixture_size);
            memset(&probe, 0, sizeof(probe));
            if (qwpng_stream_probe(&opts, &probe) != QW_STATUS_OK ||
                probe.animated != 1u || probe.width != 2u ||
                probe.height != 2u ||
                qwpng_stream_session_create(&opts, &as) != QW_STATUS_OK ||
                as == NULL) {
                fprintf(stderr, "apng stream fixture open failed\n");
                ok = 0;
            }
            if (as != NULL) {
                size_t full_bytes = 16u;
                opts.x = 0u;
                opts.y = 0u;
                opts.width = 2u;
                opts.height = 2u;
                opts.out_width = 2u;
                opts.out_height = 2u;
                opts.sampling = 1u;
                opts.cancel = mem_cancel;
                opts.cancel_user = &ar;
                ar.cancel = 1;
                memset(out, 0, full_bytes);
                if (qwpng_stream_session_decode(as, &opts, out, full_bytes,
                                                &stats) !=
                    QW_STATUS_ERR_CANCELLED) {
                    fprintf(stderr, "apng default-image cancel not observed\n");
                    ok = 0;
                }
                /* Retry on the same session after clearing the cancel. */
                ar.cancel = 0;
                opts.cancel = NULL;
                opts.cancel_user = NULL;
                memset(out, 0, full_bytes);
                memset(&stats, 0, sizeof(stats));
                if (qwpng_stream_session_decode(as, &opts, out, full_bytes,
                                                &stats) != QW_STATUS_OK ||
                    memcmp(out, expected, sizeof(expected)) != 0) {
                    fprintf(stderr,
                            "apng default-image retry/stream mismatch\n");
                    ok = 0;
                }
                /* Working budget below the required set is rejected. */
                opts.max_working_bytes = 16u;
                if (qwpng_stream_session_decode(as, &opts, out, full_bytes,
                                                &stats) !=
                    QW_STATUS_ERR_RESOURCE_LIMIT) {
                    fprintf(stderr,
                            "apng default-image budget not rejected\n");
                    ok = 0;
                }
                qwpng_stream_session_close(as);
            }
            free(fixture);
        }
    }

    /* Truncated declared size and a corrupted IDAT byte fail cleanly. */
    {
        MemoryReader r;
        memset(&r, 0, sizeof(r));
        r.data = png;
        r.size = png_size - 1u;
        options_init(&opts, &r, png_size - 1u);
        opts.x = 0u;
        opts.y = 0u;
        opts.width = TEST_WIDTH;
        opts.height = TEST_HEIGHT;
        if (qwpng_decode_region_stream(
                &opts, out, (size_t)TEST_WIDTH * TEST_HEIGHT * 4u, NULL) !=
            QW_STATUS_ERR_FORMAT) {
            fprintf(stderr, "truncated source not FORMAT\n");
            ok = 0;
        }
        memset(&r, 0, sizeof(r));
        r.data = png;
        r.size = png_size;
        options_init(&opts, &r, png_size);
        opts.x = 0u;
        opts.y = 0u;
        opts.width = TEST_WIDTH;
        opts.height = TEST_HEIGHT;
        png[zlib_size / 2u + 200u] ^= 1u;
        if (qwpng_decode_region_stream(
                &opts, out, (size_t)TEST_WIDTH * TEST_HEIGHT * 4u, NULL) !=
            QW_STATUS_ERR_FORMAT) {
            fprintf(stderr, "corrupted IDAT not FORMAT\n");
            ok = 0;
        }
        png[zlib_size / 2u + 200u] ^= 1u;
    }

    /* A failed read-ahead fill must not leave its partial bytes visible under
     * the previous cache offset.  The same session's retry must perform real
     * I/O and report IO again, not a stale-buffer FORMAT; a fresh session and
     * an OK with positive short progress must still decode normally. */
    {
        FaultReader fr;
        QwPngStreamSession *fsession = NULL;
        const size_t full_bytes =
            (size_t)TEST_WIDTH * (size_t)TEST_HEIGHT * 4u;
        size_t calls_after_first;

        memset(&fr, 0, sizeof(fr));
        fr.data = png;
        fr.size = png_size;
        fr.cutoff = (uint64_t)256u * 1024u + 4096u;
        fr.fail = 1;
        fault_options_init(&opts, &fr, png_size);
        if (qwpng_stream_session_create(&opts, &fsession) != QW_STATUS_OK ||
            fsession == NULL) {
            fprintf(stderr, "failed-fill: session create failed\n");
            ok = 0;
        }
        if (fsession != NULL) {
            opts.x = 0u;
            opts.y = 0u;
            opts.width = TEST_WIDTH;
            opts.height = TEST_HEIGHT;
            opts.out_width = TEST_WIDTH;
            opts.out_height = TEST_HEIGHT;
            opts.sampling = 1u;
            memset(out, 0, full_bytes);
            memset(&stats, 0, sizeof(stats));
            if (qwpng_stream_session_decode(fsession, &opts, out, full_bytes,
                                            &stats) != QW_STATUS_ERR_IO ||
                fr.failed_calls != 1u) {
                fprintf(stderr, "failed-fill: first decode not IO "
                                "(failed_calls=%zu)\n",
                        fr.failed_calls);
                ok = 0;
            }
            calls_after_first = fr.calls;
            memset(out, 0, full_bytes);
            memset(&stats, 0, sizeof(stats));
            if (qwpng_stream_session_decode(fsession, &opts, out, full_bytes,
                                            &stats) != QW_STATUS_ERR_IO ||
                fr.calls <= calls_after_first || fr.failed_calls != 2u) {
                fprintf(stderr, "failed-fill: same-session retry not a real "
                                "IO (calls=%zu failed=%zu)\n",
                        fr.calls, fr.failed_calls);
                ok = 0;
            }
            qwpng_stream_session_close(fsession);
            fsession = NULL;
        }

        /* Clear the I/O fault: a new session must decode the whole image. */
        fr.fail = 0;
        fr.ok_short_once = 0;
        fr.calls = 0u;
        fr.served = 0u;
        fr.failed_calls = 0u;
        fault_options_init(&opts, &fr, png_size);
        if (qwpng_stream_session_create(&opts, &fsession) != QW_STATUS_OK ||
            fsession == NULL) {
            fprintf(stderr, "failed-fill: fresh session create failed\n");
            ok = 0;
        }
        if (fsession != NULL) {
            opts.x = 0u;
            opts.y = 0u;
            opts.width = TEST_WIDTH;
            opts.height = TEST_HEIGHT;
            opts.out_width = TEST_WIDTH;
            opts.out_height = TEST_HEIGHT;
            opts.sampling = 1u;
            memset(out, 0, full_bytes);
            memset(&stats, 0, sizeof(stats));
            if (qwpng_stream_session_decode(fsession, &opts, out, full_bytes,
                                            &stats) != QW_STATUS_OK ||
                !check_pixel(out, TEST_WIDTH, 0u, 0u, 0u, 0u) ||
                !check_pixel(out, TEST_WIDTH, 17u, 100u, 17u, 100u) ||
                !check_pixel(out, TEST_WIDTH, TEST_WIDTH - 1u,
                             TEST_HEIGHT - 1u, TEST_WIDTH - 1u,
                             TEST_HEIGHT - 1u)) {
                fprintf(stderr, "failed-fill: fresh session decode failed\n");
                ok = 0;
            }
            qwpng_stream_session_close(fsession);
            fsession = NULL;
        }

        /* A reader that reports short progress as OK must still be retried
         * internally by pngs_io_fill until the full request is satisfied. */
        fr.ok_short_once = 1;
        fr.ok_short_hits = 0u;
        fr.calls = 0u;
        fr.served = 0u;
        fault_options_init(&opts, &fr, png_size);
        if (qwpng_stream_session_create(&opts, &fsession) != QW_STATUS_OK ||
            fsession == NULL) {
            fprintf(stderr, "failed-fill: OK-short session create failed\n");
            ok = 0;
        }
        if (fsession != NULL) {
            opts.x = 0u;
            opts.y = 0u;
            opts.width = TEST_WIDTH;
            opts.height = TEST_HEIGHT;
            opts.out_width = TEST_WIDTH;
            opts.out_height = TEST_HEIGHT;
            opts.sampling = 1u;
            memset(out, 0, full_bytes);
            memset(&stats, 0, sizeof(stats));
            if (qwpng_stream_session_decode(fsession, &opts, out, full_bytes,
                                            &stats) != QW_STATUS_OK ||
                fr.ok_short_hits != 1u ||
                !check_pixel(out, TEST_WIDTH, 0u, 0u, 0u, 0u) ||
                !check_pixel(out, TEST_WIDTH, TEST_WIDTH - 1u,
                             TEST_HEIGHT - 1u, TEST_WIDTH - 1u,
                             TEST_HEIGHT - 1u)) {
                fprintf(stderr, "failed-fill: OK-short retry failed\n");
                ok = 0;
            }
            qwpng_stream_session_close(fsession);
            fsession = NULL;
        }
    }

    free(out);
    free(png);
    if (!ok) {
        fprintf(stderr, "png_stream_session_test failed\n");
        return 1;
    }
    printf("png_stream_session_test passed (png=%zu zlib=%zu)\n", png_size,
           zlib_size);
    return 0;
}
