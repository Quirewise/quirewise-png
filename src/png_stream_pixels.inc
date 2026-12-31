/* ------------------------------------------------------ image helpers ---- */

static unsigned pngs_paeth(unsigned left, unsigned up, unsigned up_left)
{
    int prediction = (int)left + (int)up - (int)up_left;
    int left_distance = abs(prediction - (int)left);
    int up_distance = abs(prediction - (int)up);
    int up_left_distance = abs(prediction - (int)up_left);
    if (left_distance <= up_distance && left_distance <= up_left_distance) {
        return left;
    }
    if (up_distance <= up_left_distance) {
        return up;
    }
    return up_left;
}

static int pngs_unfilter(uint8_t *row, const uint8_t *previous,
                         size_t row_bytes, size_t bpp, uint8_t filter)
{
    size_t i;
    if (filter > 4u) {
        return 0;
    }
    if (filter == 0u) {
        return 1;
    }
    for (i = 0u; i < row_bytes; ++i) {
        unsigned left = i >= bpp ? row[i - bpp] : 0u;
        unsigned up = previous[i];
        unsigned up_left = i >= bpp ? previous[i - bpp] : 0u;
        unsigned predictor;
        if (filter == 1u) {
            predictor = left;
        } else if (filter == 2u) {
            predictor = up;
        } else if (filter == 3u) {
            predictor = (left + up) / 2u;
        } else {
            predictor = pngs_paeth(left, up, up_left);
        }
        row[i] = (uint8_t)(row[i] + predictor);
    }
    return 1;
}

static uint32_t pngs_sample_at(const uint8_t *row, size_t column,
                               uint8_t bit_depth, size_t channels,
                               size_t channel)
{
    size_t index = column * channels + channel;
    if (bit_depth == 8u) {
        return row[index];
    }
    if (bit_depth == 16u) {
        return ((uint32_t)row[index * 2u] << 8) | row[index * 2u + 1u];
    }
    {
        size_t bit = index * (size_t)bit_depth;
        unsigned shift = 8u - (unsigned)bit_depth - (unsigned)(bit % 8u);
        return ((unsigned)row[bit / 8u] >> shift) &
               ((1u << (unsigned)bit_depth) - 1u);
    }
}

static uint8_t pngs_to_byte(uint32_t sample, uint8_t bit_depth)
{
    uint32_t maximum;
    if (bit_depth == 8u) {
        return (uint8_t)sample;
    }
    maximum = bit_depth == 16u ? 65535u : ((1u << (unsigned)bit_depth) - 1u);
    return (uint8_t)((sample * 255u + maximum / 2u) / maximum);
}

static int pngs_pixel_rgba(const PngStreamInfo *info, const uint8_t *row,
                           uint32_t column, uint8_t target[4])
{
    uint32_t samples[4] = {0u, 0u, 0u, 0u};
    uint32_t channel;
    uint8_t red, green, blue, alpha = 255u;

    for (channel = 0u; channel < (uint32_t)pngs_channels(info->color_type);
         ++channel) {
        samples[channel] = pngs_sample_at(row, column, info->bit_depth,
                                          pngs_channels(info->color_type),
                                          channel);
    }
    switch (info->color_type) {
    case 0u:
        red = green = blue = pngs_to_byte(samples[0], info->bit_depth);
        if (info->have_transparency &&
            samples[0] == (uint32_t)info->transparent_gray) {
            alpha = 0u;
        }
        break;
    case 2u:
        red = pngs_to_byte(samples[0], info->bit_depth);
        green = pngs_to_byte(samples[1], info->bit_depth);
        blue = pngs_to_byte(samples[2], info->bit_depth);
        if (info->have_transparency &&
            samples[0] == (uint32_t)info->transparent_rgb[0] &&
            samples[1] == (uint32_t)info->transparent_rgb[1] &&
            samples[2] == (uint32_t)info->transparent_rgb[2]) {
            alpha = 0u;
        }
        break;
    case 3u: {
        uint32_t entry = samples[0];
        if (entry >= info->palette_entries) {
            return 0;
        }
        red = info->palette[entry * 3u];
        green = info->palette[entry * 3u + 1u];
        blue = info->palette[entry * 3u + 2u];
        if (info->have_transparency) {
            alpha = info->palette_alpha[entry];
        }
        break;
    }
    case 4u:
        red = green = blue = pngs_to_byte(samples[0], info->bit_depth);
        alpha = pngs_to_byte(samples[1], info->bit_depth);
        break;
    case 6u:
        red = pngs_to_byte(samples[0], info->bit_depth);
        green = pngs_to_byte(samples[1], info->bit_depth);
        blue = pngs_to_byte(samples[2], info->bit_depth);
        alpha = pngs_to_byte(samples[3], info->bit_depth);
        break;
    default:
        return 0;
    }
    target[0] = red;
    target[1] = green;
    target[2] = blue;
    target[3] = alpha;
    return 1;
}

static uint32_t pngs_map_nearest(uint32_t index, uint32_t source,
                                 uint32_t target)
{
    uint64_t product = ((uint64_t)2u * index + 1u) * (uint64_t)source;
    uint64_t value = product / ((uint64_t)2u * target);
    return value >= source ? source - 1u : (uint32_t)value;
}

static uint32_t pngs_window_index(uint32_t index, uint32_t window,
                                  uint32_t target, uint32_t origin)
{
    return origin + pngs_map_nearest(index, window, target);
}

static int pngs_rational_source(const PngStream *ps, int64_t scaled,
                                uint32_t source_len, uint32_t scaled_limit,
                                uint32_t *out)
{
    uint64_t value;
    if (scaled < 0 || (uint64_t)scaled >= (uint64_t)scaled_limit) {
        return 0;
    }
    (void)ps;
    /* M7 canonical mapping: use the ROUNDED scaled content dimension for the
     * axis in the denominator, not the unrounded scale ratio.  For a source
     * length H and scaled content dh = round(H*num/den), the canonical pixel
     * is floor((2*dr+1)*H / (2*dh)); the two differ when H*num/den is not an
     * integer (e.g. 10000*8/75 = 1066.667 -> dh = 1067). */
    value = ((uint64_t)2u * (uint64_t)scaled + 1u) * (uint64_t)source_len /
            ((uint64_t)2u * (uint64_t)scaled_limit);
    if (value >= source_len) {
        value = source_len - 1u;
    }
    *out = (uint32_t)value;
    return 1;
}

static int pngs_select_pass(PngStream *ps, uint32_t start_pass)
{
    uint32_t limit = ps->info.interlace ? 7u : 1u;
    uint32_t pass = start_pass;
    while (pass < limit) {
        PngPassGeom g;
        if (!pngs_pass_geometry(&ps->info, pass, &g)) {
            return -1;
        }
        if (g.width != 0u && g.height != 0u) {
            ps->pass = pass;
            ps->pass_geom = g;
            ps->pass_rows_seen = 0u;
            ps->row_bytes = g.row_bytes;
            ps->row_span = g.row_span;
            ps->next_out_y = 0u;
            return 1;
        }
        pass++;
    }
    ps->all_done = 1;
    return 0;
}

static int pngs_advance_pass(PngStream *ps)
{
    if (!ps->info.interlace) {
        ps->all_done = 1;
        return 1;
    }
    if (ps->pass + 1u >= 7u) {
        ps->all_done = 1;
        return 1;
    }
    memset(ps->row_prev, 0, ps->session->row_bytes);
    return pngs_select_pass(ps, ps->pass + 1u) >= 0;
}

static int pngs_pass_column_for_x(const PngStream *ps, uint32_t sx,
                                  uint32_t *out_column)
{
    uint32_t delta;
    if (sx < ps->pass_geom.start_x) {
        return 0;
    }
    delta = sx - ps->pass_geom.start_x;
    if (delta % ps->pass_geom.step_x != 0u) {
        return 0;
    }
    delta /= ps->pass_geom.step_x;
    if (delta >= ps->pass_geom.width) {
        return 0;
    }
    *out_column = delta;
    return 1;
}

/* Write only the pixels owned by the current Adam7 pass row.  Every source
 * pixel belongs to exactly one pass, so each output pixel is filled once
 * across the complete seven-pass scan; pixels outside a sampling-2 scaled
 * extent stay pre-zeroed. */
static QwStatus pngs_emit_interlaced_row(PngStream *ps, uint32_t source_y)
{
    const PngStreamInfo *info = &ps->info;
    const QwPngStreamOptions *options = ps->options;
    uint32_t oy = ps->next_out_y;

    if (ps->sampling == 2u) {
        while (oy < ps->out_height) {
            int64_t scaled_y = options->scale_origin_y + (int64_t)oy;
            uint32_t mapped_y, ox;
            uint8_t *out_row;
            if (scaled_y < 0 || (uint64_t)scaled_y >= ps->scaled_height) {
                oy++;
                continue;
            }
            if (!pngs_rational_source(ps, scaled_y, options->height,
                                      ps->scaled_height, &mapped_y)) {
                return QW_STATUS_ERR_INTERNAL;
            }
            if (mapped_y < source_y) {
                oy++;
                continue;
            }
            if (mapped_y != source_y) {
                break;
            }
            out_row = ps->out + (size_t)oy * ps->out_width * 4u;
            for (ox = 0u; ox < ps->out_width; ++ox) {
                int64_t scaled_x = options->scale_origin_x + (int64_t)ox;
                uint32_t sx, column;
                if (scaled_x < 0 ||
                    (uint64_t)scaled_x >= ps->scaled_width) {
                    continue;
                }
                if (!pngs_rational_source(ps, scaled_x, options->width,
                                          ps->scaled_width, &sx)) {
                    return QW_STATUS_ERR_INTERNAL;
                }
                if (!pngs_pass_column_for_x(ps, sx, &column)) {
                    continue;
                }
                if (!pngs_pixel_rgba(info, ps->row_cur, column,
                                     out_row + (size_t)ox * 4u)) {
                    return QW_STATUS_ERR_FORMAT;
                }
                ps->output_pixels++;
            }
            oy++;
        }
        ps->next_out_y = oy;
    } else if (source_y >= options->y &&
               source_y < options->y + options->height) {
        while (oy < ps->out_height) {
            uint32_t mapped_y = pngs_window_index(
                oy, options->height, ps->out_height, options->y);
            uint8_t *out_row;
            uint32_t ox;
            if (mapped_y < source_y) {
                oy++;
                continue;
            }
            if (mapped_y != source_y) {
                break;
            }
            out_row = ps->out + (size_t)oy * ps->out_width * 4u;
            for (ox = 0u; ox < ps->out_width; ++ox) {
                uint32_t sx = pngs_window_index(
                    ox, options->width, ps->out_width, options->x);
                uint32_t column;
                if (!pngs_pass_column_for_x(ps, sx, &column)) {
                    continue;
                }
                if (!pngs_pixel_rgba(info, ps->row_cur, column,
                                     out_row + (size_t)ox * 4u)) {
                    return QW_STATUS_ERR_FORMAT;
                }
                ps->output_pixels++;
            }
            oy++;
        }
        ps->next_out_y = oy;
    }
    return QW_STATUS_OK;
}

static QwStatus pngs_emit_row(PngStream *ps)
{
    const PngStreamInfo *info = &ps->info;
    const QwPngStreamOptions *options = ps->options;
    uint8_t filter = ps->row_raw[0];
    uint32_t source_y = ps->info.interlace
                            ? ps->pass_geom.start_y +
                                  ps->pass_rows_seen * ps->pass_geom.step_y
                            : ps->rows_seen;

    if (pngs_cancelled(ps)) {
        return QW_STATUS_ERR_CANCELLED;
    }
    memcpy(ps->row_cur, ps->row_raw + 1u, ps->row_bytes);
    if (!pngs_unfilter(ps->row_cur, ps->row_prev, ps->row_bytes,
                       ps->bytes_per_pixel, filter)) {
        return QW_STATUS_ERR_FORMAT;
    }
    if (ps->info.interlace) {
        QwStatus ist = pngs_emit_interlaced_row(ps, source_y);
        if (ist != QW_STATUS_OK) {
            return ist;
        }
    } else if (ps->sampling == 2u) {
        while (ps->next_out_y < ps->out_height) {
            int64_t scaled_y = options->scale_origin_y +
                               (int64_t)ps->next_out_y;
            uint32_t mapped_y;
            uint8_t *out_row;
            uint32_t ox;
            if (scaled_y < 0 || (uint64_t)scaled_y >= ps->scaled_height) {
                ps->next_out_y++;
                continue;
            }
            if (!pngs_rational_source(ps, scaled_y, options->height,
                                      ps->scaled_height, &mapped_y)) {
                return QW_STATUS_ERR_INTERNAL;
            }
            if (mapped_y < source_y) {
                return QW_STATUS_ERR_INTERNAL;
            }
            if (mapped_y != source_y) {
                break;
            }
            out_row = ps->out +
                      (size_t)ps->next_out_y * ps->out_width * 4u;
            for (ox = 0u; ox < ps->out_width; ++ox) {
                int64_t scaled_x = options->scale_origin_x + (int64_t)ox;
                uint32_t sx;
                if (scaled_x < 0 ||
                    (uint64_t)scaled_x >= ps->scaled_width) {
                    continue;
                }
                if (!pngs_rational_source(ps, scaled_x, options->width,
                                          ps->scaled_width, &sx)) {
                    return QW_STATUS_ERR_INTERNAL;
                }
                if (!pngs_pixel_rgba(info, ps->row_cur, sx,
                                     out_row + (size_t)ox * 4u)) {
                    return QW_STATUS_ERR_FORMAT;
                }
            }
            ps->output_pixels += ps->out_width;
            ps->next_out_y++;
        }
    } else if (source_y >= options->y &&
               source_y < options->y + options->height) {
        while (ps->next_out_y < ps->out_height) {
            uint32_t mapped_y = pngs_window_index(
                ps->next_out_y, options->height, ps->out_height, options->y);
            uint8_t *out_row;
            uint32_t ox;
            if (mapped_y < source_y) {
                return QW_STATUS_ERR_INTERNAL;
            }
            if (mapped_y != source_y) {
                break;
            }
            out_row = ps->out +
                      (size_t)ps->next_out_y * ps->out_width * 4u;
            if (options->x == 0u && options->width == info->width &&
                ps->out_width == info->width) {
                for (ox = 0u; ox < ps->out_width; ++ox) {
                    if (!pngs_pixel_rgba(info, ps->row_cur, ox,
                                         out_row + (size_t)ox * 4u)) {
                        return QW_STATUS_ERR_FORMAT;
                    }
                }
            } else {
                for (ox = 0u; ox < ps->out_width; ++ox) {
                    uint32_t sx = pngs_window_index(
                        ox, options->width, ps->out_width, options->x);
                    if (!pngs_pixel_rgba(info, ps->row_cur, sx,
                                         out_row + (size_t)ox * 4u)) {
                        return QW_STATUS_ERR_FORMAT;
                    }
                }
            }
            ps->output_pixels += ps->out_width;
            ps->next_out_y++;
        }
    }
    {
        uint8_t *swap = ps->row_prev;
        ps->row_prev = ps->row_cur;
        ps->row_cur = swap;
    }
    ps->rows_seen++;
    if (ps->info.interlace) {
        ps->pass_rows_seen++;
        ps->source_pixels_done += ps->pass_geom.width;
        if (ps->pass_rows_seen >= ps->pass_geom.height &&
            !pngs_advance_pass(ps)) {
            return QW_STATUS_ERR_FORMAT;
        }
    } else {
        if (ps->rows_seen > info->height) {
            return QW_STATUS_ERR_FORMAT;
        }
        if (ps->rows_seen == info->height) {
            ps->all_done = 1;
        }
    }
    return QW_STATUS_OK;
}

/* --------------------------------------------------------- deflate glue -- */

static QwStatus pngs_zwrite(void *user, const uint8_t *data, size_t size)
{
    PngStream *ps = (PngStream *)user;
    while (size > 0u) {
        size_t want = ps->row_span - ps->row_got;
        QwStatus status;
        if (ps->all_done) {
            return QW_STATUS_ERR_FORMAT;
        }
        if (want > size) {
            want = size;
        }
        memcpy(ps->row_raw + ps->row_got, data, want);
        ps->row_got += want;
        data += want;
        size -= want;
        if (ps->row_got == ps->row_span) {
            ps->row_got = 0u;
            if (!ps->info.interlace &&
                ps->rows_seen >= ps->info.height) {
                return QW_STATUS_ERR_FORMAT;
            }
            status = pngs_emit_row(ps);
            if (status != QW_STATUS_OK) {
                return status;
            }
        }
        ps->bytes_since_cancel += want;
        if (ps->bytes_since_cancel >= ps->cancel_interval) {
            ps->bytes_since_cancel = 0u;
            if (pngs_cancelled(ps)) {
                return QW_STATUS_ERR_CANCELLED;
            }
        }
    }
    return QW_STATUS_OK;
}

static QwStatus pngs_zread(void *user, uint8_t *dst, size_t capacity,
                           size_t *out_read)
{
    PngStream *ps = (PngStream *)user;
    QwPngStreamSession *s = ps->session;
    size_t got = 0u;
    QwStatus status;

    *out_read = 0u;
    if (ps->resume_pending) {
        status = pngs_seek_virtual(ps, ps->resume_virtual);
        if (status != QW_STATUS_OK) {
            return status;
        }
        ps->resume_pending = 0;
        ps->reached_end = 0;
    }
    while (got < capacity) {
        if (pngs_cancelled(ps)) {
            return QW_STATUS_ERR_CANCELLED;
        }
        if (ps->active && memcmp(ps->active_type, "IDAT", 4u) == 0) {
            size_t want = capacity - got;
            if (want > (size_t)ps->active_len) {
                want = (size_t)ps->active_len;
            }
            if (want > 0u) {
                status = pngs_active_take(ps, dst + got, want);
                if (status != QW_STATUS_OK) {
                    return status;
                }
                got += want;
            }
            continue;
        }
        if (ps->active) {
            break; /* next non-IDAT chunk; leave it for the post-drain */
        }
        if (ps->position >= ps->total_size) {
            ps->reached_end = 1;
            break;
        }
        status = pngs_begin_chunk(ps);
        if (status != QW_STATUS_OK) {
            return status;
        }
        if (memcmp(ps->active_type, "IDAT", 4u) == 0) {
            if (ps->data_ended ||
                (s->info.color_type == 3u && !s->info.have_palette)) {
                return QW_STATUS_ERR_FORMAT;
            }
            if (ps->active_total == 0u) {
                uint64_t data_offset = ps->position;
                pngs_note_idat(ps, data_offset, 0u);
                status = pngs_active_consume(ps);
                if (status != QW_STATUS_OK) {
                    return status;
                }
            } else {
                pngs_note_idat(ps, ps->position, ps->active_total);
            }
            if (ps->have_data) {
                /* more IDAT chunks follow; not the end */
            }
            ps->have_data = 1;
            continue;
        }
        if (ps->have_data) {
            ps->data_ended = 1;
        }
        break;
    }
    *out_read = got;
    return QW_STATUS_OK;
}

static int pngs_stop_cb(void *user)
{
    PngStream *ps = (PngStream *)user;
    /* Adam7 needs every pass to complete any region; never early-stop. */
    if (ps->info.interlace) {
        return 0;
    }
    return ps->next_out_y >= ps->out_height;
}

static QwStatus pngs_checkpoint_cb(void *user,
                                   const QwDeflateResumeState *state)
{
    PngStream *ps = (PngStream *)user;
    if (ps->info.interlace) {
        return QW_STATUS_OK;
    }
    pngs_store_checkpoint(ps, state);
    return QW_STATUS_OK;
}

static QwStatus pngs_drain(PngStream *ps)
{
    for (;;) {
        if (ps->active) {
            if (memcmp(ps->active_type, "IDAT", 4u) == 0) {
                return QW_STATUS_ERR_FORMAT;
            }
            if (memcmp(ps->active_type, "IEND", 4u) == 0) {
                QwStatus status;
                if (ps->active_total != 0u) {
                    return QW_STATUS_ERR_FORMAT;
                }
                status = pngs_active_consume(ps);
                if (status != QW_STATUS_OK) {
                    return status;
                }
                ps->have_iend = 1;
                if (ps->position != ps->total_size) {
                    return QW_STATUS_ERR_FORMAT;
                }
                return QW_STATUS_OK;
            }
            if (memcmp(ps->active_type, "IHDR", 4u) == 0 ||
                memcmp(ps->active_type, "PLTE", 4u) == 0 ||
                memcmp(ps->active_type, "tRNS", 4u) == 0) {
                return QW_STATUS_ERR_FORMAT;
            }
            if (ps->active_type[0] >= 'A' && ps->active_type[0] <= 'Z') {
                return QW_STATUS_ERR_UNSUPPORTED;
            }
            if (pngs_active_consume(ps) != QW_STATUS_OK) {
                return QW_STATUS_ERR_FORMAT;
            }
        } else {
            QwStatus status;
            if (ps->position >= ps->total_size) {
                return QW_STATUS_ERR_FORMAT;
            }
            status = pngs_begin_chunk(ps);
            if (status != QW_STATUS_OK) {
                return status;
            }
            if (memcmp(ps->active_type, "IDAT", 4u) == 0) {
                return QW_STATUS_ERR_FORMAT;
            }
        }
    }
}

/* --------------------------------------------------------- public API ---- */

static void pngs_reset_stats(QwPngStreamStats *stats)
{
    if (stats != NULL) {
        memset(stats, 0, sizeof(*stats));
        stats->struct_size = sizeof(*stats);
    }
}

QwStatus qwpng_stream_session_create(const QwPngStreamOptions *options,
                                     QwPngStreamSession **out_session)
{
    QwPngStreamSession *s;
    uint8_t *buffer;
    uint64_t first_idat = 0u;
    QwStatus status;
    uint32_t channels;
    uint64_t row_bits;

    if (out_session == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_session = NULL;
    if (options == NULL || options->struct_size != sizeof(*options) ||
        options->read_at == NULL || options->flags != 0u ||
        options->reserved != 0u || options->total_size == 0u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    s = (QwPngStreamSession *)calloc(1u, sizeof(*s));
    if (s == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    buffer = (uint8_t *)malloc(PNGS_READ_BUFFER);
    if (buffer == NULL) {
        free(s);
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    s->read_at = options->read_at;
    s->user = options->user;
    s->total_size = options->total_size;
    s->index_limit = PNGS_INDEX_LIMIT;
    s->io.read_at = options->read_at;
    s->io.user = options->user;
    s->io.cancel = options->cancel;
    s->io.cancel_user = options->cancel_user;
    s->io.total_size = options->total_size;
    s->io.buf = buffer;
    s->io.cap = PNGS_OPEN_READ_LIMIT;
    status = pngs_parse_header(&s->io, &s->info, &first_idat);
    if (status != QW_STATUS_OK) {
        free(buffer);
        free(s);
        return status;
    }
    /* Header parsing stays within the 256 KiB open budget; once opened the
     * session uses the full read-ahead buffer for sequential scans. */
    s->io.cap = PNGS_READ_BUFFER;
    channels = (uint32_t)pngs_channels(s->info.color_type);
    row_bits = (uint64_t)s->info.width * channels * s->info.bit_depth;
    if (channels == 0u || row_bits == 0u ||
        row_bits > (uint64_t)SIZE_MAX - 8u) {
        free(buffer);
        free(s);
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    s->channels = channels;
    s->first_idat_pos = first_idat;
    s->row_bytes = (size_t)((row_bits + 7u) / 8u);
    if (s->row_bytes > SIZE_MAX / 4u) {
        free(buffer);
        free(s);
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    s->row_span = s->row_bytes + 1u;
    s->bytes_per_pixel = (channels * s->info.bit_depth + 7u) / 8u;
    if (s->bytes_per_pixel == 0u) {
        s->bytes_per_pixel = 1u;
    }
    {
        uint64_t total_rows = 0u, total_bytes = 0u;
        if (!pngs_total_layout(&s->info, &total_rows, &total_bytes)) {
            free(buffer);
            free(s);
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        s->total_rows = total_rows;
        s->total_inflated_bytes = total_bytes;
    }
    *out_session = s;
    return QW_STATUS_OK;
}

void qwpng_stream_session_close(QwPngStreamSession *session)
{
    uint32_t i;
    if (session == NULL) {
        return;
    }
    for (i = 0u; i < session->checkpoint_count; ++i) {
        free(session->checkpoints[i]);
    }
    free(session->chunks);
    free(session->io.buf);
    free(session);
}

/* True when at least one output row maps into the source (sampling 2) /
 * the window (sampling 1). */
static int pngs_scaled_rows_any(const PngStream *ps, uint32_t *out_first_row)
{
    const QwPngStreamOptions *options = ps->options;
    int64_t first = options->scale_origin_y < 0 ? -options->scale_origin_y : 0;
    int64_t last = (int64_t)ps->out_height - 1;
    int64_t max_last = (int64_t)ps->scaled_height - 1 - options->scale_origin_y;
    uint32_t mapped;
    if (max_last < last) {
        last = max_last;
    }
    if (first < 0 || last < first || first >= (int64_t)ps->out_height) {
        return 0;
    }
    if (!pngs_rational_source(ps, options->scale_origin_y + first,
                              options->height, ps->scaled_height, &mapped)) {
        return 0;
    }
    *out_first_row = mapped;
    return 1;
}

QwStatus qwpng_stream_session_plan(const QwPngStreamSession *session,
                                   const QwPngStreamOptions *options,
                                   uint64_t *out_cold_rows,
                                   uint64_t *out_warm_rows)
{
    PngStream ps;
    uint32_t first_row = 0u, last_row = 0u;
    uint64_t end_row, cold, warm;
    PngCheckpoint *cp = NULL;

    if (out_cold_rows != NULL) *out_cold_rows = 0u;
    if (out_warm_rows != NULL) *out_warm_rows = 0u;
    if (session == NULL || options == NULL ||
        options->struct_size != sizeof(*options) || options->width == 0u ||
        options->height == 0u || options->sampling > 2u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (options->x >= session->info.width ||
        options->y >= session->info.height ||
        options->width > session->info.width - options->x ||
        options->height > session->info.height - options->y) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    memset(&ps, 0, sizeof(ps));
    ps.session = (QwPngStreamSession *)session;
    ps.options = options;
    ps.info = session->info;
    ps.out_width = options->out_width != 0u ? options->out_width
                                            : options->width;
    ps.out_height = options->out_height != 0u ? options->out_height
                                              : options->height;
    ps.sampling = options->sampling != 0u ? options->sampling : 1u;
    if (ps.sampling == 2u) {
        uint64_t sw, sh;
        if (options->x != 0u || options->y != 0u ||
            options->scale_num == 0u || options->scale_den == 0u) {
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        sw = ((uint64_t)session->info.width * options->scale_num +
              options->scale_den / 2u) / options->scale_den;
        sh = ((uint64_t)session->info.height * options->scale_num +
              options->scale_den / 2u) / options->scale_den;
        if (sw == 0u) sw = 1u;
        if (sh == 0u) sh = 1u;
        if (sw > UINT32_MAX || sh > UINT32_MAX) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        ps.scaled_width = (uint32_t)sw;
        ps.scaled_height = (uint32_t)sh;
        if (!pngs_scaled_rows_any(&ps, &first_row)) {
            return QW_STATUS_OK;
        }
        {
            int64_t last_valid = (int64_t)ps.scaled_height - 1 -
                                 options->scale_origin_y;
            if (last_valid > (int64_t)ps.out_height - 1) {
                last_valid = (int64_t)ps.out_height - 1;
            }
            if (last_valid < 0 ||
                !pngs_rational_source(&ps,
                                      options->scale_origin_y + last_valid,
                                      options->height, ps.scaled_height,
                                      &last_row)) {
                return QW_STATUS_OK;
            }
        }
    } else {
        first_row = options->y;
        last_row = options->y + options->height - 1u;
    }
    if (session->info.interlace) {
        /* Every Adam7 region scans all seven pass sequences; no checkpoint can
         * skip a pass because any window can receive pixels from every pass. */
        if (out_cold_rows != NULL) *out_cold_rows = session->total_rows;
        if (out_warm_rows != NULL) *out_warm_rows = session->total_rows;
        return QW_STATUS_OK;
    }
    end_row = (uint64_t)last_row + 1u;
    cold = end_row;
    cp = pngs_find_checkpoint((QwPngStreamSession *)session,
                              (uint64_t)first_row * (uint64_t)session->row_span);
    warm = cp != NULL && cp->rows_seen <= end_row
               ? end_row - (uint64_t)cp->rows_seen
               : cold;
    if (warm > cold) {
        warm = cold;
    }
    if (out_cold_rows != NULL) *out_cold_rows = cold;
    if (out_warm_rows != NULL) *out_warm_rows = warm;
    return QW_STATUS_OK;
}

QwStatus qwpng_stream_session_decode(QwPngStreamSession *session,
                                     const QwPngStreamOptions *options,
                                     uint8_t *out_rgba, size_t out_size,
                                     QwPngStreamStats *out_stats)
{
    PngStream ps;
    PngIO *io;
    QwDeflateStreamControlOptions dopts;
    QwDeflateResumeState resume;
    QwDeflateResumeState final_state;
    PngCheckpoint *start = NULL;
    uint8_t *row_raw = NULL, *row_prev = NULL, *row_cur = NULL;
    uint64_t written = 0u;
    uint32_t dflags = 0u;
    uint64_t out_bytes;
    uint64_t target_start_output = 0u;
    uint32_t resume_first_row = 0u;
    uint64_t start_req, start_read;
    QwStatus status;
    int has_rows = 1;
    size_t max_row_bytes, max_row_span;

    pngs_reset_stats(out_stats);
    if (session == NULL || options == NULL || out_rgba == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (options->struct_size != sizeof(*options) || options->flags != 0u ||
        options->reserved != 0u || options->read_at == NULL ||
        options->read_at != session->read_at || options->user != session->user ||
        options->total_size != session->total_size ||
        options->width == 0u || options->height == 0u ||
        options->sampling > 2u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (options->sampling == 2u &&
        (options->scale_num == 0u || options->scale_den == 0u)) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (options->sampling == 2u && (options->x != 0u || options->y != 0u)) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    memset(&ps, 0, sizeof(ps));
    ps.session = session;
    ps.options = options;
    ps.info = session->info;
    ps.source_channels = session->channels;
    ps.total_size = session->total_size;
    ps.out = out_rgba;
    ps.out_width = options->out_width != 0u ? options->out_width
                                            : options->width;
    ps.out_height = options->out_height != 0u ? options->out_height
                                              : options->height;
    ps.sampling = options->sampling != 0u ? options->sampling : 1u;
    ps.cancel_interval = 65536u;
    ps.row_bytes = session->row_bytes;
    ps.row_span = session->row_span;
    ps.bytes_per_pixel = session->bytes_per_pixel;
    ps.rows_seen = 0u;
    ps.next_out_y = 0u;
    ps.interlace = ps.info.interlace;
    ps.pass_count = ps.info.interlace ? 7u : 1u;
    ps.all_done = 0;
    ps.source_pixels_done = 0u;
    max_row_bytes = session->row_bytes;
    max_row_span = session->row_span;

    if (options->x > UINT32_MAX - options->width ||
        options->y > UINT32_MAX - options->height) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if ((uint64_t)ps.out_height >
        UINT64_MAX / ((uint64_t)ps.out_width * 4u)) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    out_bytes = (uint64_t)ps.out_width * (uint64_t)ps.out_height * 4u;
    if (out_bytes != (uint64_t)out_size) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (options->max_output_bytes != 0u &&
        out_bytes > options->max_output_bytes) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (options->x >= ps.info.width || options->y >= ps.info.height ||
        options->width > ps.info.width - options->x ||
        options->height > ps.info.height - options->y) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    ps.peak_work = qwpng_stream_working_bytes(
        ps.info.width, ps.info.height, ps.source_channels, ps.info.bit_depth);
    if (ps.peak_work == 0u) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (options->max_working_bytes != 0u &&
        ps.peak_work > options->max_working_bytes) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (ps.sampling == 2u) {
        uint64_t sw = ((uint64_t)ps.info.width *
                       (uint64_t)options->scale_num + options->scale_den / 2u) /
                      options->scale_den;
        uint64_t sh = ((uint64_t)ps.info.height *
                       (uint64_t)options->scale_num + options->scale_den / 2u) /
                      options->scale_den;
        if (sw == 0u) sw = 1u;
        if (sh == 0u) sh = 1u;
        if (sw > UINT32_MAX || sh > UINT32_MAX ||
            options->scale_origin_x > INT64_MAX - (int64_t)ps.out_width ||
            options->scale_origin_y > INT64_MAX - (int64_t)ps.out_height ||
            options->scale_origin_x < INT64_MIN + (int64_t)ps.out_width ||
            options->scale_origin_y < INT64_MIN + (int64_t)ps.out_height) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        ps.scaled_width = (uint32_t)sw;
        ps.scaled_height = (uint32_t)sh;
    }
    memset(out_rgba, 0, out_size);
    if (pngs_cancelled(&ps)) {
        return QW_STATUS_ERR_CANCELLED;
    }

    /* Determine the first source row this request needs. */
    if (ps.sampling == 2u) {
        has_rows = pngs_scaled_rows_any(&ps, &resume_first_row);
        target_start_output =
            (uint64_t)resume_first_row * (uint64_t)ps.row_span;
    } else {
        resume_first_row = options->y;
        target_start_output =
            (uint64_t)options->y * (uint64_t)ps.row_span;
    }
    if (ps.info.interlace) {
        /* A single checkpointed row stream cannot represent seven independent
         * pass row sequences; scan the complete DEFLATE stream with constant
         * memory for every Adam7 request and keep stats honest. */
        resume_first_row = 0u;
        target_start_output = 0u;
    }

    /* Pick a reusable checkpoint and restore stream state from it. */
    io = &session->io;
    start_req = io->bytes_requested;
    start_read = io->bytes_read;
    io->cancel = options->cancel;
    io->cancel_user = options->cancel_user;
    ps.resume_first_row = 0u;
    if (has_rows && !ps.info.interlace) {
        start = pngs_find_checkpoint(session, target_start_output);
    }
    if (start != NULL) {
        ps.resume_pending = 1;
        ps.resume_virtual = start->z.stream_offset;
        ps.rows_seen = start->rows_seen;
        ps.row_got = start->row_got;
        ps.resume_first_row = start->rows_seen;
        resume = start->z;
    } else {
        ps.position = session->first_idat_pos;
        ps.resume_first_row = 0u;
        memset(&resume, 0, sizeof(resume));
    }

    row_raw = (uint8_t *)malloc(max_row_span);
    row_prev = (uint8_t *)calloc(max_row_bytes, 1u);
    row_cur = (uint8_t *)malloc(max_row_bytes);
    if (row_raw == NULL || row_prev == NULL || row_cur == NULL) {
        status = QW_STATUS_ERR_OUT_OF_MEMORY;
        goto cleanup;
    }
    ps.row_raw = row_raw;
    ps.row_prev = row_prev;
    ps.row_cur = row_cur;
    if (start != NULL) {
        const uint8_t *body = (const uint8_t *)(start + 1);
        memcpy(ps.row_prev, body, max_row_bytes);
        memcpy(ps.row_raw, body + max_row_bytes, max_row_span);
    }
    if (has_rows) {
        int selected = pngs_select_pass(&ps, 0u);
        if (selected <= 0) {
            status = QW_STATUS_ERR_FORMAT;
            goto cleanup;
        }
    }

    if (has_rows) {
        memset(&dopts, 0, sizeof(dopts));
        dopts.struct_size = sizeof(dopts);
        dopts.wrapper = QW_DEFLATE_STREAM_ZLIB;
        dopts.read = pngs_zread;
        dopts.read_user = &ps;
        dopts.write = pngs_zwrite;
        dopts.write_user = &ps;
        dopts.cancel = options->cancel;
        dopts.cancel_user = options->cancel_user;
        dopts.max_output_bytes = session->total_inflated_bytes;
        dopts.cancel_interval = 65536u;
        dopts.checkpoint = pngs_checkpoint_cb;
        dopts.checkpoint_user = &ps;
        dopts.checkpoint_interval = QW_PNG_STREAM_CHECKPOINT_INTERVAL;
        dopts.stop = pngs_stop_cb;
        dopts.stop_user = &ps;
        status = qwdeflate_inflate_stream_resumable(
            &dopts, start != NULL ? &resume : NULL, &final_state, &dflags,
            &written);
        if (status != QW_STATUS_OK) {
            goto cleanup;
        }
        if (dflags & QW_DEFLATE_RESUME_FLAG_STOPPED) {
            ps.stopped = 1;
            if (ps.next_out_y != ps.out_height) {
                status = QW_STATUS_ERR_INTERNAL;
                goto cleanup;
            }
            /* Save the stop state as a checkpoint for nearby follow-ups. */
            pngs_store_checkpoint(&ps, &final_state);
        } else {
            int complete;
            if (written != session->total_inflated_bytes) {
                status = QW_STATUS_ERR_FORMAT;
                goto cleanup;
            }
            if (ps.info.interlace) {
                complete = ps.all_done &&
                           (uint64_t)ps.rows_seen == session->total_rows;
            } else {
                complete = ps.rows_seen == ps.info.height &&
                           ps.next_out_y == ps.out_height;
            }
            if (!complete) {
                status = QW_STATUS_ERR_FORMAT;
                goto cleanup;
            }
            status = pngs_drain(&ps);
            if (status != QW_STATUS_OK) {
                goto cleanup;
            }
            if (!ps.have_iend) {
                status = QW_STATUS_ERR_FORMAT;
                goto cleanup;
            }
        }
    }
    if (out_stats != NULL) {
        out_stats->struct_size = sizeof(*out_stats);
        out_stats->flags = QW_PNG_STREAM_FLAG_SEQUENTIAL_SCAN;
        if (ps.sampling == 2u || ps.out_width != options->width ||
            ps.out_height != options->height) {
            out_stats->flags |= QW_PNG_STREAM_FLAG_SCALED;
        }
        if (start != NULL) {
            out_stats->flags |= QW_PNG_STREAM_FLAG_CHECKPOINT_RESUMED;
        }
        if (ps.stopped) {
            out_stats->flags |= QW_PNG_STREAM_FLAG_EARLY_STOP;
        }
        out_stats->sampling = ps.sampling;
        out_stats->source_width = ps.info.width;
        out_stats->source_height = ps.info.height;
        out_stats->out_width = ps.out_width;
        out_stats->out_height = ps.out_height;
        out_stats->bytes_requested = io->bytes_requested - start_req;
        out_stats->bytes_read = io->bytes_read - start_read;
        out_stats->source_rows_scanned =
            ps.rows_seen > ps.resume_first_row
                ? ps.rows_seen - ps.resume_first_row
                : 0u;
        out_stats->source_pixels_scanned =
            ps.info.interlace
                ? ps.source_pixels_done
                : out_stats->source_rows_scanned * (uint64_t)ps.info.width;
        out_stats->output_pixels = ps.output_pixels;
        out_stats->output_bytes = out_bytes;
        out_stats->peak_work_bytes = ps.peak_work;
        out_stats->index_bytes = pngs_index_bytes(session);
        out_stats->index_limit_bytes = session->index_limit;
        out_stats->session_fixed_bytes = qwpng_stream_session_fixed_bytes();
        out_stats->resume_first_row = ps.resume_first_row;
        out_stats->resumed = start != NULL ? 1u : 0u;
        out_stats->checkpoints = session->checkpoint_count;
    }
    status = QW_STATUS_OK;

cleanup:
    free(row_raw);
    free(row_prev);
    free(row_cur);
    return status;
}

QwStatus qwpng_decode_region_stream(const QwPngStreamOptions *options,
                                    uint8_t *out_rgba, size_t out_size,
                                    QwPngStreamStats *out_stats)
{
    QwPngStreamSession *session = NULL;
    uint64_t open_req = 0u, open_read = 0u;
    QwStatus status;

    pngs_reset_stats(out_stats);
    if (options == NULL || out_rgba == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    status = qwpng_stream_session_create(options, &session);
    if (status != QW_STATUS_OK) {
        return status;
    }
    open_req = session->io.bytes_requested;
    open_read = session->io.bytes_read;
    status = qwpng_stream_session_decode(session, options, out_rgba, out_size,
                                         out_stats);
    if (status == QW_STATUS_OK && out_stats != NULL) {
        out_stats->bytes_requested += open_req;
        out_stats->bytes_read += open_read;
    }
    qwpng_stream_session_close(session);
    return status;
}
