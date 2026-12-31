/* Adam7 streaming tests: constant-memory seven-pass decode, window/fit
 * mapping, per-pass filtering, gray4 packing, budgets and cancellation. */
#include "png_test_support.h"

typedef struct MemReader {
    const uint8_t *data;
    size_t size;
    size_t calls;
    size_t served;
    size_t cancel_after;
    int cancel;
} MemReader;

static QwStatus mem_read_at(void *user, uint64_t offset, uint8_t *dst,
                            size_t size, size_t *out_read)
{
    MemReader *r = (MemReader *)user;
    size_t want;
    *out_read = 0u;
    if (r->cancel) {
        return QW_STATUS_ERR_CANCELLED;
    }
    if (offset > r->size) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    want = r->size - (size_t)offset;
    if (want > size) {
        want = size;
    }
    memcpy(dst, r->data + (size_t)offset, want);
    *out_read = want;
    r->calls++;
    r->served += want;
    if (r->cancel_after != 0u && r->served >= r->cancel_after) {
        r->cancel = 1;
    }
    return QW_STATUS_OK;
}

static int mem_cancel(void *user)
{
    return ((MemReader *)user)->cancel;
}

static void stream_options_init(QwPngStreamOptions *o, MemReader *r,
                                size_t size)
{
    memset(o, 0, sizeof(*o));
    o->struct_size = sizeof(*o);
    o->read_at = mem_read_at;
    o->user = r;
    o->cancel = mem_cancel;
    o->cancel_user = r;
    o->total_size = size;
}

static uint32_t nearest_map(uint32_t index, uint32_t source, uint32_t target)
{
    uint64_t product = ((uint64_t)2u * index + 1u) * (uint64_t)source;
    uint64_t value = product / ((uint64_t)2u * target);
    return value >= source ? source - 1u : (uint32_t)value;
}

static uint32_t window_map(uint32_t index, uint32_t window, uint32_t target,
                           uint32_t origin)
{
    return origin + nearest_map(index, window, target);
}

static uint32_t rational_map(int64_t scaled, uint32_t source_len,
                             uint32_t scaled_limit)
{
    uint64_t value =
        ((uint64_t)2u * (uint64_t)scaled + 1u) * (uint64_t)source_len /
        ((uint64_t)2u * (uint64_t)scaled_limit);
    if (value >= source_len) {
        value = source_len - 1u;
    }
    return (uint32_t)value;
}

static uint32_t scaled_dim(uint32_t source, uint32_t num, uint32_t den)
{
    uint64_t value = ((uint64_t)source * num + den / 2u) / den;
    return value == 0u ? 1u : (uint32_t)value;
}

static void pattern_pixel(uint8_t out[4], uint32_t x, uint32_t y)
{
    out[0] = (uint8_t)((3u * x + 5u * y + 17u) & 0xffu);
    out[1] = (uint8_t)((7u * x - 3u * y + 41u) & 0xffu);
    out[2] = (uint8_t)(((x ^ y) + 97u) & 0xffu);
    out[3] = (uint8_t)((x * 11u + y * 7u + 29u) & 0xffu);
}

static void fill_pattern(uint8_t *pixels, uint32_t w, uint32_t h,
                         uint32_t channels)
{
    uint32_t x, y;
    for (y = 0u; y < h; ++y) {
        for (x = 0u; x < w; ++x) {
            uint8_t p[4];
            pattern_pixel(p, x, y);
            memcpy(pixels + ((size_t)y * w + x) * channels, p, channels);
        }
    }
}

static unsigned paeth_byte(unsigned left, unsigned up, unsigned up_left)
{
    int prediction = (int)left + (int)up - (int)up_left;
    int dl = abs(prediction - (int)left);
    int du = abs(prediction - (int)up);
    int dul = abs(prediction - (int)up_left);
    if (dl <= du && dl <= dul) return left;
    if (du <= dul) return up;
    return up_left;
}

static void encode_filter(uint8_t *dst, const uint8_t *row,
                          const uint8_t *prev, size_t count, size_t bpp,
                          uint8_t filter)
{
    size_t i;
    for (i = 0u; i < count; ++i) {
        unsigned left = i >= bpp ? row[i - bpp] : 0u;
        unsigned up = prev[i];
        unsigned up_left = i >= bpp ? prev[i - bpp] : 0u;
        unsigned predictor;
        if (filter == 1u) predictor = left;
        else if (filter == 2u) predictor = up;
        else if (filter == 3u) predictor = (left + up) / 2u;
        else if (filter == 4u) predictor = paeth_byte(left, up, up_left);
        else predictor = 0u;
        dst[i] = (uint8_t)(row[i] - predictor);
    }
}

/* Build an 8-bit RGB/RGBA Adam7 raw stream with all five PNG filter types
 * rotated across pass rows (including non-zero filters on first rows). */
static uint8_t *make_adam7_raw8(const uint8_t *pixels, uint32_t w, uint32_t h,
                                uint32_t channels, size_t *out_size)
{
    static const uint32_t sx[7] = {0u, 4u, 0u, 2u, 0u, 1u, 0u};
    static const uint32_t sy[7] = {0u, 0u, 4u, 0u, 2u, 0u, 1u};
    static const uint32_t dx[7] = {8u, 8u, 4u, 4u, 2u, 2u, 1u};
    static const uint32_t dy[7] = {8u, 8u, 8u, 4u, 4u, 2u, 2u};
    TestBuf raw;
    uint8_t *prev = NULL, *cur = NULL, *enc = NULL;
    size_t max_row = (size_t)w * channels;
    unsigned pass;
    tb_init(&raw);
    prev = (uint8_t *)calloc(max_row, 1u);
    cur = (uint8_t *)malloc(max_row);
    enc = (uint8_t *)malloc(max_row);
    if (prev == NULL || cur == NULL || enc == NULL) {
        free(prev); free(cur); free(enc);
        return NULL;
    }
    for (pass = 0u; pass < 7u; ++pass) {
        uint32_t pw = w > sx[pass]
                          ? (w - sx[pass] + dx[pass] - 1u) / dx[pass] : 0u;
        uint32_t ph = h > sy[pass]
                          ? (h - sy[pass] + dy[pass] - 1u) / dy[pass] : 0u;
        uint32_t py;
        if (pw == 0u || ph == 0u) continue;
        memset(prev, 0, (size_t)pw * channels);
        for (py = 0u; py < ph; ++py) {
            uint32_t px;
            uint8_t filter = (uint8_t)((pass * 2u + py) % 5u);
            for (px = 0u; px < pw; ++px) {
                uint32_t x = sx[pass] + px * dx[pass];
                uint32_t y = sy[pass] + py * dy[pass];
                memcpy(cur + (size_t)px * channels,
                       pixels + ((size_t)y * w + x) * channels, channels);
            }
            encode_filter(enc, cur, prev, (size_t)pw * channels, channels,
                          filter);
            tb_append(&raw, &filter, 1u);
            tb_append(&raw, enc, (size_t)pw * channels);
            memcpy(prev, cur, (size_t)pw * channels);
        }
    }
    free(prev); free(cur); free(enc);
    if (raw.failed) {
        tb_free(&raw);
        return NULL;
    }
    *out_size = raw.size;
    return raw.data;
}

static void build_adam7_png(TestBuf *buf, uint32_t w, uint32_t h,
                            uint8_t depth, uint8_t color_type,
                            const uint8_t *raw, size_t raw_size)
{
    png_begin(buf);
    add_ihdr(buf, w, h, depth, color_type, 1u);
    add_idat_raw(buf, raw, raw_size);
    add_iend(buf);
}

static uint64_t total_pass_rows(uint32_t w, uint32_t h)
{
    static const uint32_t sx[7] = {0u, 4u, 0u, 2u, 0u, 1u, 0u};
    static const uint32_t sy[7] = {0u, 0u, 4u, 0u, 2u, 0u, 1u};
    static const uint32_t dx[7] = {8u, 8u, 4u, 4u, 2u, 2u, 1u};
    static const uint32_t dy[7] = {8u, 8u, 8u, 4u, 4u, 2u, 2u};
    uint64_t rows = 0u;
    unsigned pass;
    for (pass = 0u; pass < 7u; ++pass) {
        uint32_t pw = w > sx[pass]
                          ? (w - sx[pass] + dx[pass] - 1u) / dx[pass] : 0u;
        uint32_t ph = h > sy[pass] ? (h - sy[pass] + dy[pass] - 1u) / dy[pass]
                                   : 0u;
        if (pw != 0u && ph != 0u) {
            rows += ph;
        }
    }
    return rows;
}

static int check_window(const uint8_t *src, uint32_t w, uint32_t h,
                        uint32_t channels, uint32_t x, uint32_t y,
                        uint32_t ww, uint32_t hh, uint32_t ow, uint32_t oh,
                        const uint8_t *got)
{
    uint32_t ox, oy;
    (void)h;
    for (oy = 0u; oy < oh; ++oy) {
        uint32_t sy = window_map(oy, hh, oh, y);
        for (ox = 0u; ox < ow; ++ox) {
            uint32_t sx = window_map(ox, ww, ow, x);
            uint8_t exp[4];
            uint8_t *g = (uint8_t *)got + ((size_t)oy * ow + ox) * 4u;
            memcpy(exp, src + ((size_t)sy * w + sx) * channels, channels);
            if (channels == 3u) exp[3] = 255u;
            if (memcmp(g, exp, 4u) != 0) {
                fprintf(stderr, "window mismatch at (%u,%u): got %u,%u,%u,%u exp %u,%u,%u,%u\n",
                        ox, oy, g[0], g[1], g[2], g[3],
                        exp[0], exp[1], exp[2], exp[3]);
                return 0;
            }
        }
    }
    return 1;
}

static int check_fit(const uint8_t *src, uint32_t w, uint32_t h,
                     uint32_t channels, uint32_t num, uint32_t den,
                     int64_t origin_x, int64_t origin_y, uint32_t ow,
                     uint32_t oh, const uint8_t *got)
{
    uint32_t sw = scaled_dim(w, num, den), sh = scaled_dim(h, num, den);
    uint32_t ox, oy;
    for (oy = 0u; oy < oh; ++oy) {
        int64_t scaled_y = origin_y + (int64_t)oy;
        for (ox = 0u; ox < ow; ++ox) {
            int64_t scaled_x = origin_x + (int64_t)ox;
            uint8_t exp[4] = {0u, 0u, 0u, 0u};
            const uint8_t *g = got + ((size_t)oy * ow + ox) * 4u;
            if (scaled_x >= 0 && (uint64_t)scaled_x < sw &&
                scaled_y >= 0 && (uint64_t)scaled_y < sh) {
                uint32_t sx = rational_map(scaled_x, w, sw);
                uint32_t sy = rational_map(scaled_y, h, sh);
                memcpy(exp, src + ((size_t)sy * w + sx) * channels, channels);
                if (channels == 3u) exp[3] = 255u;
            }
            if (memcmp(g, exp, 4u) != 0) {
                fprintf(stderr, "fit mismatch at (%u,%u): got %u,%u,%u,%u exp %u,%u,%u,%u\n",
                        ox, oy, g[0], g[1], g[2], g[3],
                        exp[0], exp[1], exp[2], exp[3]);
                return 0;
            }
        }
    }
    return 1;
}

static void test_rgba_five(void)
{
    const uint32_t w = 5u, h = 5u;
    uint8_t pixels[5u * 5u * 4u];
    uint8_t out[5u * 5u * 4u], small[4u * 4u * 4u], fitbuf[5u * 5u * 4u];
    size_t raw_size = 0u;
    uint8_t *raw;
    TestBuf png;
    MemReader r;
    QwPngStreamOptions o;
    QwPngStreamProbe probe;
    QwPngStreamStats stats;
    QwPngStreamSession *s = NULL;
    uint64_t cold = 0u, warm = 0u;
    uint64_t rows = total_pass_rows(w, h);
    fill_pattern(pixels, w, h, 4u);
    raw = make_adam7_raw8(pixels, w, h, 4u, &raw_size);
    CHECK(raw != NULL, "5x5 Adam7 RGBA raw built");
    if (raw == NULL) return;
    build_adam7_png(&png, w, h, 8u, 6u, raw, raw_size);
    free(raw);
    CHECK(!png.failed, "5x5 Adam7 RGBA PNG built");
    if (png.failed) { tb_free(&png); return; }
    memset(&r, 0, sizeof(r)); r.data = png.data; r.size = png.size;
    stream_options_init(&o, &r, png.size);
    memset(&probe, 0, sizeof(probe));
    CHECK(qwpng_stream_probe(&o, &probe) == QW_STATUS_OK &&
              probe.width == w && probe.height == h &&
              probe.interlace == 1u && probe.channels == 4u,
          "5x5 probe reports Adam7");
    CHECK(probe.working_bytes == qwpng_stream_working_bytes(w, h, 4u, 8u),
          "5x5 working estimate");
    CHECK(qwpng_stream_session_create(&o, &s) == QW_STATUS_OK && s != NULL,
          "Adam7 session opens");
    if (s == NULL) { tb_free(&png); return; }

    o.x = 0u; o.y = 0u; o.width = w; o.height = h;
    o.out_width = w; o.out_height = h; o.sampling = 1u;
    memset(out, 0xaa, sizeof(out));
    memset(&stats, 0, sizeof(stats));
    CHECK(qwpng_stream_session_decode(s, &o, out, sizeof(out), &stats) ==
              QW_STATUS_OK && memcmp(out, pixels, sizeof(out)) == 0,
          "5x5 full Adam7 pixels");
    CHECK(stats.source_rows_scanned == rows &&
              stats.source_pixels_scanned == (uint64_t)w * h &&
              stats.output_pixels == (uint64_t)w * h,
          "5x5 full scan stats");
    CHECK(stats.resumed == 0u && stats.checkpoints == 0u &&
              (stats.flags & QW_PNG_STREAM_FLAG_EARLY_STOP) == 0u,
          "5x5 full scan has no checkpoint/early stop");
    CHECK(stats.peak_work_bytes == probe.working_bytes &&
              stats.index_bytes <= stats.index_limit_bytes,
          "5x5 full scan cost bounds");

    o.x = 1u; o.y = 1u; o.width = 3u; o.height = 3u;
    o.out_width = 4u; o.out_height = 4u; o.sampling = 1u;
    memset(small, 0, sizeof(small));
    CHECK(qwpng_stream_session_decode(s, &o, small, sizeof(small), &stats) ==
              QW_STATUS_OK && check_window(pixels, w, h, 4u, 1u, 1u, 3u, 3u, 4u, 4u, small),
          "5x5 window nearest scaling");
    CHECK(stats.source_rows_scanned == rows &&
              stats.source_pixels_scanned == (uint64_t)w * h &&
              stats.output_pixels == 16u,
          "5x5 window still scans all passes");

    /* Non-integer rational fit with negative origin margins. */
    o.x = 0u; o.y = 0u; o.width = w; o.height = h;
    o.out_width = 5u; o.out_height = 5u; o.sampling = 2u;
    o.scale_num = 1u; o.scale_den = 2u;
    o.scale_origin_x = -1; o.scale_origin_y = -1;
    memset(fitbuf, 0x5a, sizeof(fitbuf));
    CHECK(qwpng_stream_session_decode(s, &o, fitbuf, sizeof(fitbuf), &stats) ==
              QW_STATUS_OK &&
              check_fit(pixels, w, h, 4u, 1u, 2u, -1, -1, 5u, 5u, fitbuf),
          "5x5 rational fit with zero margins");

    o.out_width = 3u; o.out_height = 3u;
    o.scale_origin_x = 0; o.scale_origin_y = 0;
    memset(fitbuf, 0x33, 3u * 3u * 4u);
    CHECK(qwpng_stream_session_decode(s, &o, fitbuf, 3u * 3u * 4u, &stats) ==
              QW_STATUS_OK &&
              check_fit(pixels, w, h, 4u, 1u, 2u, 0, 0, 3u, 3u, fitbuf),
          "5x5 exact rational fit");

    CHECK(qwpng_stream_session_plan(s, &o, &cold, &warm) == QW_STATUS_OK &&
              cold == rows && warm == rows,
          "5x5 plan reports all pass rows cold/warm");
    CHECK(qwpng_stream_session_index_bytes(s) <=
              qwpng_stream_index_limit_bytes(),
          "5x5 index bounded");
    qwpng_stream_session_close(s);
    tb_free(&png);
}

static void test_rgb_filters(void)
{
    const uint32_t w = 13u, h = 11u;
    uint8_t *pixels = (uint8_t *)malloc((size_t)w * h * 3u);
    uint8_t *out = (uint8_t *)malloc((size_t)w * h * 4u);
    uint8_t *small = (uint8_t *)malloc(6u * 5u * 4u);
    uint8_t *raw;
    size_t raw_size = 0u;
    TestBuf png;
    MemReader r;
    QwPngStreamOptions o;
    QwPngStreamStats stats;
    QwPngStreamSession *s = NULL;
    uint64_t rows = total_pass_rows(w, h);
    CHECK(pixels != NULL && out != NULL && small != NULL,
          "RGB filter test allocations");
    if (pixels == NULL || out == NULL || small == NULL) {
        free(pixels); free(out); free(small);
        return;
    }
    fill_pattern(pixels, w, h, 3u);
    raw = make_adam7_raw8(pixels, w, h, 3u, &raw_size);
    CHECK(raw != NULL, "13x11 Adam7 RGB raw built");
    if (raw == NULL) {
        free(pixels); free(out); free(small);
        return;
    }
    build_adam7_png(&png, w, h, 8u, 2u, raw, raw_size);
    free(raw);
    CHECK(!png.failed, "13x11 Adam7 RGB PNG built");
    if (png.failed) {
        free(pixels); free(out); free(small); tb_free(&png);
        return;
    }
    memset(&r, 0, sizeof(r)); r.data = png.data; r.size = png.size;
    stream_options_init(&o, &r, png.size);
    CHECK(qwpng_stream_session_create(&o, &s) == QW_STATUS_OK && s != NULL,
          "13x11 filtered Adam7 session opens");
    if (s == NULL) {
        free(pixels); free(out); free(small); tb_free(&png);
        return;
    }
    o.x = 0u; o.y = 0u; o.width = w; o.height = h;
    o.out_width = w; o.out_height = h; o.sampling = 1u;
    memset(out, 0, (size_t)w * h * 4u);
    CHECK(qwpng_stream_session_decode(s, &o, out, (size_t)w * h * 4u, &stats) ==
              QW_STATUS_OK &&
              check_window(pixels, w, h, 3u, 0u, 0u, w, h, w, h, out),
          "13x11 filtered Adam7 full pixels");
    CHECK(stats.source_rows_scanned == rows &&
              stats.source_pixels_scanned == (uint64_t)w * h &&
              stats.output_pixels == (uint64_t)w * h,
          "13x11 filtered Adam7 stats");
    o.x = 3u; o.y = 2u; o.width = 7u; o.height = 6u;
    o.out_width = 6u; o.out_height = 5u; o.sampling = 1u;
    memset(small, 0, 6u * 5u * 4u);
    CHECK(qwpng_stream_session_decode(s, &o, small, 6u * 5u * 4u, &stats) ==
              QW_STATUS_OK &&
              check_window(pixels, w, h, 3u, 3u, 2u, 7u, 6u, 6u, 5u, small),
          "13x11 filtered Adam7 window");
    qwpng_stream_session_close(s);
    tb_free(&png);
    free(pixels); free(out); free(small);
}

static void test_gray4(void)
{
    static const uint8_t vals[9] = {0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u};
    static const uint32_t sx[7] = {0u, 4u, 0u, 2u, 0u, 1u, 0u};
    static const uint32_t sy[7] = {0u, 0u, 4u, 0u, 2u, 0u, 1u};
    static const uint32_t dx[7] = {8u, 8u, 4u, 4u, 2u, 2u, 1u};
    static const uint32_t dy[7] = {8u, 8u, 8u, 4u, 4u, 2u, 2u};
    TestBuf raw, png;
    MemReader r;
    QwPngStreamOptions o;
    QwPngStreamStats stats;
    QwPngStreamSession *s = NULL;
    uint8_t out[3u * 3u * 4u];
    unsigned pass;
    tb_init(&raw);
    for (pass = 0u; pass < 7u; ++pass) {
        uint32_t pw = 3u > sx[pass]
                          ? (3u - sx[pass] + dx[pass] - 1u) / dx[pass] : 0u;
        uint32_t ph = 3u > sy[pass]
                          ? (3u - sy[pass] + dy[pass] - 1u) / dy[pass] : 0u;
        uint32_t py;
        if (pw == 0u || ph == 0u) continue;
        for (py = 0u; py < ph; ++py) {
            uint8_t row[2] = {0u, 0u};
            uint8_t filter = 0u;
            uint32_t px;
            for (px = 0u; px < pw; ++px) {
                uint32_t x = sx[pass] + px * dx[pass];
                uint32_t y = sy[pass] + py * dy[pass];
                uint8_t v = vals[(size_t)y * 3u + x];
                unsigned shift = 4u - (px % 2u) * 4u;
                row[px / 2u] |= (uint8_t)(v << shift);
            }
            tb_append(&raw, &filter, 1u);
            tb_append(&raw, row, (size_t)((pw + 1u) / 2u));
        }
    }
    CHECK(!raw.failed, "3x3 gray4 Adam7 raw built");
    if (raw.failed) { tb_free(&raw); return; }
    build_adam7_png(&png, 3u, 3u, 4u, 0u, raw.data, raw.size);
    tb_free(&raw);
    CHECK(!png.failed, "3x3 gray4 Adam7 PNG built");
    if (png.failed) { tb_free(&png); return; }
    memset(&r, 0, sizeof(r)); r.data = png.data; r.size = png.size;
    stream_options_init(&o, &r, png.size);
    CHECK(qwpng_stream_session_create(&o, &s) == QW_STATUS_OK && s != NULL,
          "3x3 gray4 Adam7 session opens");
    if (s != NULL) {
        uint32_t i;
        o.x = 0u; o.y = 0u; o.width = 3u; o.height = 3u;
        o.out_width = 3u; o.out_height = 3u; o.sampling = 1u;
        memset(out, 0, sizeof(out));
        CHECK(qwpng_stream_session_decode(s, &o, out, sizeof(out), &stats) ==
                  QW_STATUS_OK, "3x3 gray4 Adam7 decodes");
        for (i = 0u; i < 9u; ++i) {
            uint8_t expected = (uint8_t)(vals[i] * 17u);
            uint8_t *p = out + (size_t)i * 4u;
            CHECK(p[0] == expected && p[1] == expected &&
                      p[2] == expected && p[3] == 255u,
                  "3x3 gray4 Adam7 pixel");
        }
        CHECK(stats.source_pixels_scanned == 9u &&
                  stats.source_rows_scanned == total_pass_rows(3u, 3u),
              "3x3 gray4 Adam7 stats");
        qwpng_stream_session_close(s);
    }
    tb_free(&png);
}

static void test_budget_cancel_format(void)
{
    const uint32_t w = 256u, h = 192u;
    uint8_t *pixels = (uint8_t *)malloc((size_t)w * h * 3u);
    uint8_t *rgb = NULL;
    uint8_t *out = (uint8_t *)malloc((size_t)w * h * 4u);
    uint8_t *raw;
    size_t raw_size = 0u;
    TestBuf png;
    MemReader r;
    QwPngStreamOptions o;
    QwPngStreamStats stats;
    QwPngStreamSession *s = NULL;
    CHECK(pixels != NULL && out != NULL, "budget/cancel test allocations");
    if (pixels == NULL || out == NULL) {
        free(pixels); free(out);
        return;
    }
    fill_pattern(pixels, w, h, 3u);
    raw = make_adam7_raw8(pixels, w, h, 3u, &raw_size);
    CHECK(raw != NULL, "256x192 Adam7 raw built");
    if (raw == NULL) {
        free(pixels); free(out);
        return;
    }
    build_adam7_png(&png, w, h, 8u, 2u, raw, raw_size);
    free(raw);
    CHECK(!png.failed, "256x192 Adam7 PNG built");
    if (png.failed) {
        free(pixels); free(out); tb_free(&png);
        return;
    }
    memset(&r, 0, sizeof(r)); r.data = png.data; r.size = png.size;
    stream_options_init(&o, &r, png.size);
    CHECK(qwpng_stream_session_create(&o, &s) == QW_STATUS_OK && s != NULL,
          "256x192 Adam7 session opens");
    if (s == NULL) {
        free(pixels); free(out); tb_free(&png);
        return;
    }
    o.x = 0u; o.y = 0u; o.width = w; o.height = h;
    o.out_width = w; o.out_height = h; o.sampling = 1u;
    o.max_working_bytes = qwpng_stream_working_bytes(w, h, 3u, 8u) - 1u;
    CHECK(qwpng_stream_session_decode(s, &o, out, (size_t)w * h * 4u, &stats) ==
              QW_STATUS_ERR_RESOURCE_LIMIT,
          "Adam7 working budget refused");
    o.max_working_bytes = qwpng_stream_working_bytes(w, h, 3u, 8u);
    o.max_output_bytes = (uint64_t)w * h * 4u - 1u;
    CHECK(qwpng_stream_session_decode(s, &o, out, (size_t)w * h * 4u, &stats) ==
              QW_STATUS_ERR_RESOURCE_LIMIT,
          "Adam7 output budget refused");
    o.max_output_bytes = (uint64_t)w * h * 4u;
    CHECK(qwpng_stream_session_decode(s, &o, out, (size_t)w * h * 4u - 1u, &stats) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "Adam7 wrong output size refused");
    CHECK(qwpng_stream_session_decode(s, &o, out, (size_t)w * h * 4u, &stats) ==
              QW_STATUS_OK &&
              check_window(pixels, w, h, 3u, 0u, 0u, w, h, w, h, out),
          "Adam7 accepts exact working/output budget");

    /* A corrupted IDAT byte fails cleanly. */
    rgb = (uint8_t *)malloc(png.size);
    CHECK(rgb != NULL, "copy for corrupt-IDAT test");
    if (rgb == NULL) {
        qwpng_stream_session_close(s);
        tb_free(&png); free(pixels); free(out);
        return;
    }
    memcpy(rgb, png.data, png.size);
    qwpng_stream_session_close(s);
    s = NULL;
    r.data = rgb; r.size = png.size;
    {
        size_t pos = 0u;
        if (find_chunk(&png, "IDAT", &pos)) {
            rgb[pos + 8u + 8u] ^= 0x5au;
        }
    }
    o.max_working_bytes = 0u; o.max_output_bytes = 0u;
    CHECK(qwpng_stream_session_create(&o, &s) == QW_STATUS_OK && s != NULL,
          "Adam7 corrupted-IDAT session opens");
    if (s != NULL) {
        {
            QwStatus cst = qwpng_stream_session_decode(s, &o, out,
                                                       (size_t)w * h * 4u, &stats);
            if (cst != QW_STATUS_ERR_FORMAT) {
                fprintf(stderr, "corrupt IDAT status=%d\n", (int)cst);
            }
            CHECK(cst == QW_STATUS_ERR_FORMAT,
                  "Adam7 corrupted IDAT is FORMAT");
        }
        qwpng_stream_session_close(s);
        s = NULL;
    }

    /* Mid-scan cancellation. */
    memset(&r, 0, sizeof(r)); r.data = png.data; r.size = png.size;
    r.cancel_after = 512u;
    stream_options_init(&o, &r, png.size);
    o.x = 0u; o.y = 0u; o.width = w; o.height = h;
    o.out_width = w; o.out_height = h; o.sampling = 1u;
    CHECK(qwpng_decode_region_stream(&o, out, (size_t)w * h * 4u, &stats) ==
              QW_STATUS_ERR_CANCELLED,
          "Adam7 mid-scan cancel");
    tb_free(&png);
    free(pixels); free(rgb); free(out);
}

int main(void)
{
    test_rgba_five();
    test_rgb_filters();
    test_gray4();
    test_budget_cancel_format();
    if (failures != 0) {
        fprintf(stderr, "png_stream_interlaced_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("png_stream_interlaced_test passed\n");
    return 0;
}
