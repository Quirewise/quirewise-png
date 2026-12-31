/* Streaming positional PNG region decoder with a reusable session index.
 *
 * Design
 * ------
 * Progressive PNG scans are sequential: reaching row Y means inflating the
 * rows before it.  The decoder therefore keeps no decoded frame, but a
 * session can remember DEFLATE block-boundary checkpoints (history window,
 * Adler state, bit position) together with the PNG row-filter state.  A later
 * region call restarts at the last checkpoint at or before its first needed
 * row and stops at the block boundary after its last output row.  The index is
 * bounded (QW_PNG_STREAM_INDEX_LIMIT_BYTES); when it cannot grow, decoding
 * still succeeds by scanning from the start.
 *
 * Reads go through a bounded read-ahead buffer (QW_PNG_STREAM_READ_BUFFER) so
 * chunk headers, CRC trailers and IDAT payloads are coalesced into large
 * positional reads.  Memory is independent of file and frame size: per-call
 * row buffers, fixed inflate state, the read-ahead buffer and the bounded
 * index.
 *
 * Scope: non-interlaced and Adam7 PNG sources, including the default image of
 * animated APNG sources (IDAT only; frames are not assembled here). */
#include <quirewise/png/png.h>

#include <quirewise/deflate/deflate.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define PNGS_SIGNATURE_SIZE 8u
#define PNGS_CHUNK_OVERHEAD 12u
#define PNGS_MAX_PALETTE_ENTRIES 256u
#define PNGS_MAX_CHUNK_STACK 768u
/* Fixed inflate state (window + I/O buffers + Huffman tables + resume
 * snapshot) plus per-call bookkeeping.  Rounded up conservatively. */
#define PNGS_BASELINE_WORK 131072u
#define PNGS_READ_BUFFER (1024u * 1024u)
#define PNGS_OPEN_READ_LIMIT (256u * 1024u)
#define PNGS_INDEX_LIMIT QW_PNG_STREAM_INDEX_LIMIT_BYTES
#define PNGS_IDAT_INDEX_CAP (1024u * 1024u)
#define PNGS_MAX_CHECKPOINTS 128u
#define PNGS_CHECKPOINT_MIN_GAP (1024u * 1024u)
#define PNGS_OPEN_MAX_CHUNK_CRC (8u * 1024u)
#define PNGS_PROBE_BUFFER (16u * 1024u)

typedef struct PngStreamInfo {
    uint32_t width, height;
    uint8_t bit_depth;
    uint8_t color_type;
    uint8_t interlace;
    uint8_t animated;
    uint8_t palette[PNGS_MAX_PALETTE_ENTRIES * 3u];
    uint8_t palette_alpha[PNGS_MAX_PALETTE_ENTRIES];
    uint32_t palette_entries;
    int have_palette;
    int have_transparency;
    uint16_t transparent_gray;
    uint16_t transparent_rgb[3];
} PngStreamInfo;

typedef struct PngPassGeom {
    uint32_t start_x, start_y, step_x, step_y;
    uint32_t width, height;
    size_t row_bytes, row_span;
} PngPassGeom;

typedef struct PngIdatChunk {
    uint64_t virtual_start;
    uint64_t file_offset; /* file offset of the chunk's data (after type) */
    uint32_t length;
} PngIdatChunk;

typedef struct PngCheckpoint {
    QwDeflateResumeState z;
    uint64_t total_output;
    uint32_t rows_seen; /* completed source rows at the snapshot */
    uint32_t row_got;   /* bytes of the current row already inflated */
    /* followed by row_prev[row_bytes] and row_raw[row_span] */
} PngCheckpoint;

typedef struct PngIO {
    QwPngStreamReadAtFn read_at;
    void *user;
    QwPngStreamCancelFn cancel;
    void *cancel_user;
    uint64_t total_size;
    uint8_t *buf;
    size_t cap;
    size_t len;
    uint64_t off;
    uint64_t bytes_requested;
    uint64_t bytes_read;
} PngIO;

struct QwPngStreamSession {
    QwPngStreamReadAtFn read_at;
    void *user;
    uint64_t total_size;
    PngStreamInfo info;
    uint32_t channels;
    uint64_t first_idat_pos;
    size_t row_bytes;
    size_t row_span;
    size_t bytes_per_pixel;
    PngIO io;
    PngIdatChunk *chunks;
    uint32_t chunk_count, chunk_capacity;
    uint64_t idat_total;
    uint64_t idat_last_end;
    int idat_started;
    int idat_full;
    uint64_t total_rows;            /* sum of source rows over passes */
    uint64_t total_inflated_bytes;  /* sum of pass row spans */
    PngCheckpoint *checkpoints[PNGS_MAX_CHECKPOINTS];
    uint32_t checkpoint_count;
    uint64_t idat_bytes;
    uint64_t checkpoint_bytes;
    uint64_t index_limit;
};

typedef struct PngStream {
    QwPngStreamSession *session;
    const QwPngStreamOptions *options;
    PngStreamInfo info;
    uint32_t source_channels;
    uint32_t out_width, out_height;
    uint8_t *out;
    size_t out_bytes;

    uint64_t position;
    uint64_t total_size;
    int active;
    uint32_t active_len;
    uint32_t active_total;
    uint8_t active_type[4];
    uint32_t active_crc;
    int crc_skip;
    int resume_pending;
    uint64_t resume_virtual;
    int have_data;
    int data_ended;
    int have_iend;

    size_t row_bytes;
    size_t bytes_per_pixel;
    size_t row_span;
    uint8_t *row_raw;
    uint8_t *row_cur;
    uint8_t *row_prev;
    size_t row_got;
    uint32_t rows_seen;
    uint32_t next_out_y;
    uint32_t interlace;
    uint32_t pass, pass_count, pass_rows_seen;
    PngPassGeom pass_geom;
    int all_done;
    uint64_t source_pixels_done;

    uint64_t output_pixels;
    uint64_t peak_work;
    uint32_t cancel_interval;
    uint64_t bytes_since_cancel;
    uint32_t sampling;
    uint32_t scaled_width, scaled_height;
    uint32_t resume_first_row;
    int stopped;
    int reached_end;
} PngStream;

static uint32_t pngs_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint32_t pngs_be16(const uint8_t *p)
{
    return ((uint32_t)p[0] << 8) | (uint32_t)p[1];
}

/* IEEE CRC-32 (reflected, polynomial 0xEDB88320) lookup table.  The old
 * bit-at-a-time loop dominated multi-hundred-megabyte IDAT scans. */
static const uint32_t pngs_crc_table[256] = {
    0x00000000u, 0x77073096u, 0xee0e612cu, 0x990951bau, 0x076dc419u, 0x706af48fu, 0xe963a535u, 0x9e6495a3u,
    0x0edb8832u, 0x79dcb8a4u, 0xe0d5e91eu, 0x97d2d988u, 0x09b64c2bu, 0x7eb17cbdu, 0xe7b82d07u, 0x90bf1d91u,
    0x1db71064u, 0x6ab020f2u, 0xf3b97148u, 0x84be41deu, 0x1adad47du, 0x6ddde4ebu, 0xf4d4b551u, 0x83d385c7u,
    0x136c9856u, 0x646ba8c0u, 0xfd62f97au, 0x8a65c9ecu, 0x14015c4fu, 0x63066cd9u, 0xfa0f3d63u, 0x8d080df5u,
    0x3b6e20c8u, 0x4c69105eu, 0xd56041e4u, 0xa2677172u, 0x3c03e4d1u, 0x4b04d447u, 0xd20d85fdu, 0xa50ab56bu,
    0x35b5a8fau, 0x42b2986cu, 0xdbbbc9d6u, 0xacbcf940u, 0x32d86ce3u, 0x45df5c75u, 0xdcd60dcfu, 0xabd13d59u,
    0x26d930acu, 0x51de003au, 0xc8d75180u, 0xbfd06116u, 0x21b4f4b5u, 0x56b3c423u, 0xcfba9599u, 0xb8bda50fu,
    0x2802b89eu, 0x5f058808u, 0xc60cd9b2u, 0xb10be924u, 0x2f6f7c87u, 0x58684c11u, 0xc1611dabu, 0xb6662d3du,
    0x76dc4190u, 0x01db7106u, 0x98d220bcu, 0xefd5102au, 0x71b18589u, 0x06b6b51fu, 0x9fbfe4a5u, 0xe8b8d433u,
    0x7807c9a2u, 0x0f00f934u, 0x9609a88eu, 0xe10e9818u, 0x7f6a0dbbu, 0x086d3d2du, 0x91646c97u, 0xe6635c01u,
    0x6b6b51f4u, 0x1c6c6162u, 0x856530d8u, 0xf262004eu, 0x6c0695edu, 0x1b01a57bu, 0x8208f4c1u, 0xf50fc457u,
    0x65b0d9c6u, 0x12b7e950u, 0x8bbeb8eau, 0xfcb9887cu, 0x62dd1ddfu, 0x15da2d49u, 0x8cd37cf3u, 0xfbd44c65u,
    0x4db26158u, 0x3ab551ceu, 0xa3bc0074u, 0xd4bb30e2u, 0x4adfa541u, 0x3dd895d7u, 0xa4d1c46du, 0xd3d6f4fbu,
    0x4369e96au, 0x346ed9fcu, 0xad678846u, 0xda60b8d0u, 0x44042d73u, 0x33031de5u, 0xaa0a4c5fu, 0xdd0d7cc9u,
    0x5005713cu, 0x270241aau, 0xbe0b1010u, 0xc90c2086u, 0x5768b525u, 0x206f85b3u, 0xb966d409u, 0xce61e49fu,
    0x5edef90eu, 0x29d9c998u, 0xb0d09822u, 0xc7d7a8b4u, 0x59b33d17u, 0x2eb40d81u, 0xb7bd5c3bu, 0xc0ba6cadu,
    0xedb88320u, 0x9abfb3b6u, 0x03b6e20cu, 0x74b1d29au, 0xead54739u, 0x9dd277afu, 0x04db2615u, 0x73dc1683u,
    0xe3630b12u, 0x94643b84u, 0x0d6d6a3eu, 0x7a6a5aa8u, 0xe40ecf0bu, 0x9309ff9du, 0x0a00ae27u, 0x7d079eb1u,
    0xf00f9344u, 0x8708a3d2u, 0x1e01f268u, 0x6906c2feu, 0xf762575du, 0x806567cbu, 0x196c3671u, 0x6e6b06e7u,
    0xfed41b76u, 0x89d32be0u, 0x10da7a5au, 0x67dd4accu, 0xf9b9df6fu, 0x8ebeeff9u, 0x17b7be43u, 0x60b08ed5u,
    0xd6d6a3e8u, 0xa1d1937eu, 0x38d8c2c4u, 0x4fdff252u, 0xd1bb67f1u, 0xa6bc5767u, 0x3fb506ddu, 0x48b2364bu,
    0xd80d2bdau, 0xaf0a1b4cu, 0x36034af6u, 0x41047a60u, 0xdf60efc3u, 0xa867df55u, 0x316e8eefu, 0x4669be79u,
    0xcb61b38cu, 0xbc66831au, 0x256fd2a0u, 0x5268e236u, 0xcc0c7795u, 0xbb0b4703u, 0x220216b9u, 0x5505262fu,
    0xc5ba3bbeu, 0xb2bd0b28u, 0x2bb45a92u, 0x5cb36a04u, 0xc2d7ffa7u, 0xb5d0cf31u, 0x2cd99e8bu, 0x5bdeae1du,
    0x9b64c2b0u, 0xec63f226u, 0x756aa39cu, 0x026d930au, 0x9c0906a9u, 0xeb0e363fu, 0x72076785u, 0x05005713u,
    0x95bf4a82u, 0xe2b87a14u, 0x7bb12baeu, 0x0cb61b38u, 0x92d28e9bu, 0xe5d5be0du, 0x7cdcefb7u, 0x0bdbdf21u,
    0x86d3d2d4u, 0xf1d4e242u, 0x68ddb3f8u, 0x1fda836eu, 0x81be16cdu, 0xf6b9265bu, 0x6fb077e1u, 0x18b74777u,
    0x88085ae6u, 0xff0f6a70u, 0x66063bcau, 0x11010b5cu, 0x8f659effu, 0xf862ae69u, 0x616bffd3u, 0x166ccf45u,
    0xa00ae278u, 0xd70dd2eeu, 0x4e048354u, 0x3903b3c2u, 0xa7672661u, 0xd06016f7u, 0x4969474du, 0x3e6e77dbu,
    0xaed16a4au, 0xd9d65adcu, 0x40df0b66u, 0x37d83bf0u, 0xa9bcae53u, 0xdebb9ec5u, 0x47b2cf7fu, 0x30b5ffe9u,
    0xbdbdf21cu, 0xcabac28au, 0x53b39330u, 0x24b4a3a6u, 0xbad03605u, 0xcdd70693u, 0x54de5729u, 0x23d967bfu,
    0xb3667a2eu, 0xc4614ab8u, 0x5d681b02u, 0x2a6f2b94u, 0xb40bbe37u, 0xc30c8ea1u, 0x5a05df1bu, 0x2d02ef8du,
};

static uint32_t pngs_crc_update(uint32_t crc, const uint8_t *data, size_t size)
{
    size_t i;
    for (i = 0u; i < size; ++i) {
        crc = pngs_crc_table[(crc ^ data[i]) & 0xffu] ^ (crc >> 8);
    }
    return crc;
}

static size_t pngs_channels(uint8_t color_type)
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

static int pngs_bit_depth_valid(uint8_t color_type, uint8_t bit_depth)
{
    switch (color_type) {
    case 0u:
        return bit_depth == 1u || bit_depth == 2u || bit_depth == 4u ||
               bit_depth == 8u || bit_depth == 16u;
    case 2u:
        return bit_depth == 8u || bit_depth == 16u;
    case 3u:
        return bit_depth == 1u || bit_depth == 2u || bit_depth == 4u ||
               bit_depth == 8u;
    case 4u:
    case 6u:
        return bit_depth == 8u || bit_depth == 16u;
    default:
        return 0;
    }
}

static uint32_t pngs_sample_max(uint8_t bit_depth)
{
    return bit_depth >= 16u ? 65535u : ((1u << bit_depth) - 1u);
}

/* Geometry of one Adam7 pass (or pass 0 of a non-interlaced image).  The
 * filtered stream is the concatenation of all non-empty pass row sequences. */
static int pngs_pass_geometry(const PngStreamInfo *info, uint32_t pass,
                              PngPassGeom *out)
{
    static const uint32_t start_x[7] = {0u, 4u, 0u, 2u, 0u, 1u, 0u};
    static const uint32_t start_y[7] = {0u, 0u, 4u, 0u, 2u, 0u, 1u};
    static const uint32_t step_x[7] = {8u, 8u, 4u, 4u, 2u, 2u, 1u};
    static const uint32_t step_y[7] = {8u, 8u, 8u, 4u, 4u, 2u, 2u};
    uint64_t pw, ph, row_bits;
    uint32_t channels;

    if (info == NULL || out == NULL) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    if (!info->interlace) {
        if (pass != 0u) {
            return 0;
        }
        out->start_x = 0u;
        out->start_y = 0u;
        out->step_x = 1u;
        out->step_y = 1u;
        out->width = info->width;
        out->height = info->height;
    } else {
        if (pass >= 7u) {
            return 0;
        }
        out->start_x = start_x[pass];
        out->start_y = start_y[pass];
        out->step_x = step_x[pass];
        out->step_y = step_y[pass];
        pw = info->width > out->start_x
                 ? ((uint64_t)info->width - out->start_x +
                    (uint64_t)out->step_x - 1u) /
                       out->step_x
                 : 0u;
        ph = info->height > out->start_y
                 ? ((uint64_t)info->height - out->start_y +
                    (uint64_t)out->step_y - 1u) /
                       out->step_y
                 : 0u;
        if (pw > UINT32_MAX || ph > UINT32_MAX) {
            return 0;
        }
        out->width = (uint32_t)pw;
        out->height = (uint32_t)ph;
    }
    channels = (uint32_t)pngs_channels(info->color_type);
    row_bits = (uint64_t)out->width * (uint64_t)channels *
               (uint64_t)info->bit_depth;
    if (row_bits > (uint64_t)SIZE_MAX - 8u) {
        return 0;
    }
    out->row_bytes = (size_t)((row_bits + 7u) / 8u);
    out->row_span = out->row_bytes + 1u;
    return 1;
}

static int pngs_total_layout(const PngStreamInfo *info, uint64_t *out_rows,
                             uint64_t *out_bytes)
{
    uint32_t pass, limit = info->interlace ? 7u : 1u;
    uint64_t rows = 0u, bytes = 0u;
    for (pass = 0u; pass < limit; ++pass) {
        PngPassGeom g;
        if (!pngs_pass_geometry(info, pass, &g)) {
            return 0;
        }
        if (g.width == 0u || g.height == 0u) {
            continue;
        }
        if (rows > UINT64_MAX - (uint64_t)g.height) {
            return 0;
        }
        rows += (uint64_t)g.height;
        if ((uint64_t)g.height > (UINT64_MAX - bytes) / (uint64_t)g.row_span) {
            return 0;
        }
        bytes += (uint64_t)g.height * (uint64_t)g.row_span;
    }
    *out_rows = rows;
    *out_bytes = bytes;
    return 1;
}

static int pngs_chunk_type_valid(const uint8_t type[4])
{
    unsigned i;
    for (i = 0u; i < 4u; ++i) {
        if (!((type[i] >= 'A' && type[i] <= 'Z') ||
              (type[i] >= 'a' && type[i] <= 'z'))) {
            return 0;
        }
    }
    return type[2] >= 'A' && type[2] <= 'Z';
}

static int pngs_io_cancelled(const PngIO *io)
{
    return io->cancel != NULL && io->cancel(io->cancel_user) != 0;
}

/* ---------------------------------------------------------- buffered IO --- */

/* Read exactly `size` bytes at `offset` from the host.  Short reads that make
 * progress are retried; a short read at the declared end is FORMAT, a zero
 * read before the declared end is IO.  A zero initialized `PngIO` with cap 0
 * performs one read_at per request. */
static QwStatus pngs_io_get(PngIO *io, uint64_t offset, uint8_t *dst,
                            size_t size)
{
    size_t done = 0u;
    while (done < size) {
        size_t want = size - done;
        size_t got = 0u;
        QwStatus status;
        if (offset > io->total_size ||
            (uint64_t)want > io->total_size - offset) {
            return QW_STATUS_ERR_FORMAT;
        }
        if (pngs_io_cancelled(io)) {
            return QW_STATUS_ERR_CANCELLED;
        }
        io->bytes_requested += (uint64_t)want;
        status = io->read_at(io->user, offset, dst + done, want, &got);
        if (status != QW_STATUS_OK) {
            return status;
        }
        if (got > want) {
            return QW_STATUS_ERR_IO;
        }
        io->bytes_read += (uint64_t)got;
        if (got == 0u) {
            return offset == io->total_size ? QW_STATUS_ERR_FORMAT
                                            : QW_STATUS_ERR_IO;
        }
        if (got < want) {
            offset += (uint64_t)got;
            done += got;
            if (offset == io->total_size) {
                return QW_STATUS_ERR_FORMAT;
            }
            continue;
        }
        offset += (uint64_t)got;
        done += got;
    }
    return QW_STATUS_OK;
}

static QwStatus pngs_io_fill(PngIO *io, uint64_t offset)
{
    uint64_t remaining;
    size_t want;
    size_t done = 0u;
    QwStatus status;

    if (io->buf == NULL || io->cap == 0u) {
        return QW_STATUS_ERR_INTERNAL;
    }
    if (offset >= io->total_size) {
        return QW_STATUS_ERR_FORMAT;
    }
    /* A fill writes directly into io->buf.  Invalidate the committed range
     * first so a partial/failed/cancelled fill cannot leave new bytes visible
     * under the previous offset/length. */
    io->off = 0u;
    io->len = 0u;
    remaining = io->total_size - offset;
    want = remaining < (uint64_t)io->cap ? (size_t)remaining : io->cap;
    while (done < want) {
        size_t chunk = want - done;
        size_t got = 0u;
        if (offset + (uint64_t)done > io->total_size ||
            (uint64_t)chunk > io->total_size - (offset + (uint64_t)done)) {
            return QW_STATUS_ERR_FORMAT;
        }
        if (pngs_io_cancelled(io)) {
            return QW_STATUS_ERR_CANCELLED;
        }
        io->bytes_requested += (uint64_t)chunk;
        status = io->read_at(io->user, offset + (uint64_t)done,
                             io->buf + done, chunk, &got);
        if (status != QW_STATUS_OK) {
            return status;
        }
        if (got > chunk) {
            return QW_STATUS_ERR_IO;
        }
        io->bytes_read += (uint64_t)got;
        if (got == 0u) {
            return offset + (uint64_t)done == io->total_size
                       ? QW_STATUS_ERR_FORMAT
                       : QW_STATUS_ERR_IO;
        }
        done += got;
        if (offset + (uint64_t)done == io->total_size && done < want) {
            return QW_STATUS_ERR_FORMAT;
        }
    }
    io->off = offset;
    io->len = want;
    return QW_STATUS_OK;
}

/* Positional read served from the read-ahead buffer.  Sequential chunk
 * headers, payloads and CRC trailers are coalesced into buffer-sized reads. */
static QwStatus pngs_pread(PngIO *io, uint64_t offset, uint8_t *dst,
                           size_t size)
{
    if (size == 0u) {
        return QW_STATUS_OK;
    }
    if (offset > io->total_size || (uint64_t)size > io->total_size - offset) {
        return QW_STATUS_ERR_FORMAT;
    }
    if (io->buf == NULL || io->cap == 0u) {
        return pngs_io_get(io, offset, dst, size);
    }
    while (size > 0u) {
        if (offset >= io->off && offset < io->off + (uint64_t)io->len) {
            size_t avail = (size_t)(io->off + (uint64_t)io->len - offset);
            size_t take = avail < size ? avail : size;
            memcpy(dst, io->buf + (size_t)(offset - io->off), take);
            offset += (uint64_t)take;
            dst += take;
            size -= take;
            continue;
        }
        if (size >= io->cap / 2u) {
            QwStatus status = pngs_io_get(io, offset, dst, size);
            if (status != QW_STATUS_OK) {
                return status;
            }
            return QW_STATUS_OK;
        }
        {
            QwStatus status = pngs_io_fill(io, offset);
            if (status != QW_STATUS_OK) {
                return status;
            }
        }
    }
    return QW_STATUS_OK;
}

/* ------------------------------------------------------- header parsing --- */

/* Reads the PNG signature and every chunk up to and including the header of
 * the first IDAT.  Returns OK with *out_first_idat set to the file offset of
 * the first IDAT chunk header (data not read).  Stops before reading IDAT
 * payload bytes.  Ancillary chunks larger than PNGS_OPEN_MAX_CHUNK_CRC are
 * skipped without CRC validation to keep opening bounded. */
static QwStatus pngs_parse_header(PngIO *io, PngStreamInfo *info,
                                  uint64_t *out_first_idat)
{
    uint8_t sig[PNGS_SIGNATURE_SIZE];
    uint8_t payload[PNGS_MAX_CHUNK_STACK];
    uint64_t pos = 8u;
    QwStatus status;
    int saw_ihdr = 0;

    memset(info, 0, sizeof(*info));
    *out_first_idat = 0u;
    status = pngs_pread(io, 0u, sig, sizeof(sig));
    if (status != QW_STATUS_OK) {
        return status;
    }
    if (memcmp(sig, "\x89PNG\r\n\x1a\n", 8u) != 0) {
        return QW_STATUS_ERR_FORMAT;
    }
    memset(info->palette_alpha, 0xFFu, sizeof(info->palette_alpha));
    for (;;) {
        uint8_t header[8];
        uint32_t length;
        uint64_t data_pos;
        if (pos > io->total_size || io->total_size - pos < 12u) {
            return QW_STATUS_ERR_FORMAT;
        }
        status = pngs_pread(io, pos, header, sizeof(header));
        if (status != QW_STATUS_OK) {
            return status;
        }
        length = pngs_be32(header);
        if (!pngs_chunk_type_valid(header + 4u)) {
            return QW_STATUS_ERR_FORMAT;
        }
        if ((uint64_t)length > io->total_size - pos - 12u) {
            return QW_STATUS_ERR_FORMAT;
        }
        data_pos = pos + 8u;
        if (memcmp(header + 4u, "IHDR", 4u) == 0) {
            if (saw_ihdr || pos != 8u || length != 13u) {
                return QW_STATUS_ERR_FORMAT;
            }
            status = pngs_pread(io, data_pos, payload, 13u);
            if (status != QW_STATUS_OK) {
                return status;
            }
            info->width = pngs_be32(payload);
            info->height = pngs_be32(payload + 4u);
            info->bit_depth = payload[8];
            info->color_type = payload[9];
            info->interlace = payload[12];
            if (info->width == 0u || info->height == 0u || payload[10] != 0u ||
                payload[11] != 0u || info->interlace > 1u ||
                !pngs_bit_depth_valid(info->color_type, info->bit_depth)) {
                return QW_STATUS_ERR_FORMAT;
            }
            saw_ihdr = 1;
        } else if (!saw_ihdr) {
            return QW_STATUS_ERR_FORMAT;
        } else if (memcmp(header + 4u, "PLTE", 4u) == 0) {
            if (info->have_palette || info->color_type == 0u ||
                info->color_type == 4u || length == 0u ||
                length > sizeof(info->palette) || (length % 3u) != 0u ||
                length > PNGS_MAX_CHUNK_STACK) {
                return QW_STATUS_ERR_FORMAT;
            }
            status = pngs_pread(io, data_pos, payload, length);
            if (status != QW_STATUS_OK) {
                return status;
            }
            info->palette_entries = length / 3u;
            if (info->color_type == 3u &&
                info->palette_entries >
                    ((uint32_t)1u << info->bit_depth)) {
                return QW_STATUS_ERR_FORMAT;
            }
            memcpy(info->palette, payload, length);
            info->have_palette = 1;
        } else if (memcmp(header + 4u, "tRNS", 4u) == 0) {
            if (info->have_transparency) {
                return QW_STATUS_ERR_FORMAT;
            }
            if (info->color_type == 0u) {
                uint32_t value;
                if (length != 2u) {
                    return QW_STATUS_ERR_FORMAT;
                }
                status = pngs_pread(io, data_pos, payload, 2u);
                if (status != QW_STATUS_OK) {
                    return status;
                }
                value = pngs_be16(payload);
                if (value > pngs_sample_max(info->bit_depth)) {
                    return QW_STATUS_ERR_FORMAT;
                }
                info->transparent_gray = (uint16_t)value;
            } else if (info->color_type == 2u) {
                uint32_t channel, maximum = pngs_sample_max(info->bit_depth);
                if (length != 6u) {
                    return QW_STATUS_ERR_FORMAT;
                }
                status = pngs_pread(io, data_pos, payload, 6u);
                if (status != QW_STATUS_OK) {
                    return status;
                }
                for (channel = 0u; channel < 3u; ++channel) {
                    uint32_t value = pngs_be16(payload + channel * 2u);
                    if (value > maximum) {
                        return QW_STATUS_ERR_FORMAT;
                    }
                    info->transparent_rgb[channel] = (uint16_t)value;
                }
            } else if (info->color_type == 3u) {
                if (!info->have_palette || length == 0u ||
                    length > info->palette_entries ||
                    length > PNGS_MAX_CHUNK_STACK) {
                    return QW_STATUS_ERR_FORMAT;
                }
                status = pngs_pread(io, data_pos, payload, length);
                if (status != QW_STATUS_OK) {
                    return status;
                }
                memcpy(info->palette_alpha, payload, length);
            } else {
                return QW_STATUS_ERR_FORMAT;
            }
            info->have_transparency = 1;
        } else if (memcmp(header + 4u, "acTL", 4u) == 0) {
            info->animated = 1;
        } else if (memcmp(header + 4u, "IDAT", 4u) == 0) {
            if (info->color_type == 3u && !info->have_palette) {
                return QW_STATUS_ERR_FORMAT;
            }
            *out_first_idat = pos;
            return QW_STATUS_OK;
        } else if (memcmp(header + 4u, "IEND", 4u) == 0) {
            return QW_STATUS_ERR_FORMAT;
        } else {
            if (header[4] >= 'A' && header[4] <= 'Z') {
                return QW_STATUS_ERR_UNSUPPORTED;
            }
            /* Optional CRC validation for reasonably sized ancillary chunks. */
            if (length <= PNGS_OPEN_MAX_CHUNK_CRC &&
                length <= (uint32_t)sizeof(payload)) {
                uint32_t crc = pngs_crc_update(0xffffffffu, header + 4u, 4u);
                uint8_t crc_bytes[4];
                status = pngs_pread(io, data_pos, payload, length);
                if (status != QW_STATUS_OK) {
                    return status;
                }
                crc = pngs_crc_update(crc, payload, length);
                status = pngs_pread(io, data_pos + length, crc_bytes, 4u);
                if (status != QW_STATUS_OK) {
                    return status;
                }
                if (~crc != pngs_be32(crc_bytes)) {
                    return QW_STATUS_ERR_FORMAT;
                }
            }
        }
        pos = data_pos + (uint64_t)length + 4u;
    }
}

/* ---------------------------------------------------- session index ------- */

static uint64_t pngs_round64(uint64_t value)
{
    return (value + 63u) & ~(uint64_t)63u;
}

uint64_t qwpng_stream_session_fixed_bytes(void)
{
    return pngs_round64(sizeof(QwPngStreamSession) + 256u +
                        (uint64_t)PNGS_READ_BUFFER + 64u);
}

uint64_t qwpng_stream_index_limit_bytes(void)
{
    return PNGS_INDEX_LIMIT;
}

uint64_t qwpng_stream_working_bytes(uint32_t width, uint32_t height,
                                    uint32_t channels, uint32_t bit_depth)
{
    uint64_t row_bits, row_bytes, row_span, total;
    (void)height;
    if (width == 0u || channels == 0u || bit_depth == 0u) {
        return 0u;
    }
    row_bits = (uint64_t)width * (uint64_t)channels * (uint64_t)bit_depth;
    if (row_bits == 0u || row_bits > (uint64_t)SIZE_MAX - 8u) {
        return 0u;
    }
    row_bytes = (row_bits + 7u) / 8u;
    if (row_bytes > (uint64_t)SIZE_MAX / 4u) {
        return 0u;
    }
    row_span = row_bytes + 1u;
    total = (uint64_t)PNGS_BASELINE_WORK + row_span + row_bytes * 2u;
    if (total > (uint64_t)SIZE_MAX) {
        return 0u;
    }
    return total;
}

QwStatus qwpng_stream_probe(const QwPngStreamOptions *options,
                            QwPngStreamProbe *out_probe)
{
    uint8_t buffer[PNGS_PROBE_BUFFER];
    PngIO io;
    PngStreamInfo info;
    uint64_t first_idat = 0u;
    QwStatus status;
    uint32_t channels;

    if (out_probe != NULL) {
        memset(out_probe, 0, sizeof(*out_probe));
        out_probe->struct_size = sizeof(*out_probe);
    }
    if (options == NULL || out_probe == NULL ||
        options->struct_size != sizeof(*options) || options->read_at == NULL ||
        options->flags != 0u || options->reserved != 0u ||
        options->total_size == 0u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    memset(&io, 0, sizeof(io));
    io.read_at = options->read_at;
    io.user = options->user;
    io.cancel = options->cancel;
    io.cancel_user = options->cancel_user;
    io.total_size = options->total_size;
    io.buf = buffer;
    io.cap = sizeof(buffer);
    status = pngs_parse_header(&io, &info, &first_idat);
    if (status != QW_STATUS_OK) {
        return status;
    }
    channels = (uint32_t)pngs_channels(info.color_type);
    out_probe->width = info.width;
    out_probe->height = info.height;
    out_probe->bit_depth = info.bit_depth;
    out_probe->color_type = info.color_type;
    out_probe->interlace = info.interlace;
    out_probe->channels = (uint8_t)channels;
    out_probe->animated = info.animated;
    out_probe->row_bytes =
        ((uint64_t)info.width * channels * info.bit_depth + 7u) / 8u;
    out_probe->row_span = out_probe->row_bytes + 1u;
    out_probe->working_bytes =
        qwpng_stream_working_bytes(info.width, info.height, channels,
                                   info.bit_depth);
    out_probe->session_fixed_bytes = qwpng_stream_session_fixed_bytes();
    out_probe->index_limit_bytes = PNGS_INDEX_LIMIT;
    return QW_STATUS_OK;
}

static PngIdatChunk *pngs_chunk_by_file(QwPngStreamSession *s,
                                        uint64_t file_offset)
{
    uint32_t i;
    for (i = 0u; i < s->chunk_count; ++i) {
        if (s->chunks[i].file_offset == file_offset) {
            return &s->chunks[i];
        }
    }
    return NULL;
}

static PngIdatChunk *pngs_chunk_by_virtual(QwPngStreamSession *s,
                                           uint64_t virtual_offset)
{
    uint32_t lo = 0u, hi = s->chunk_count;
    uint32_t found = s->chunk_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        if (s->chunks[mid].virtual_start <= virtual_offset) {
            lo = mid + 1u;
            found = mid;
        } else {
            hi = mid;
        }
    }
    if (found == s->chunk_count) {
        return NULL;
    }
    if (virtual_offset >=
        s->chunks[found].virtual_start + (uint64_t)s->chunks[found].length) {
        return NULL;
    }
    return &s->chunks[found];
}

static int pngs_virtual_mapped(QwPngStreamSession *s, uint64_t virtual_offset)
{
    return pngs_chunk_by_virtual(s, virtual_offset) != NULL;
}

/* Record an IDAT chunk extent the first time it is traversed.  Extents are
 * contiguous in virtual space; when the IDAT cap is reached, later chunks are
 * left unindexed and checkpoints that cannot be mapped are simply not stored. */
static void pngs_note_idat(PngStream *ps, uint64_t data_offset,
                           uint32_t length)
{
    QwPngStreamSession *s = ps->session;
    PngIdatChunk *existing = pngs_chunk_by_file(s, data_offset);
    if (existing != NULL) {
        return;
    }
    if (s->idat_full) {
        return;
    }
    if (!s->idat_started) {
        s->idat_started = 1;
        s->idat_last_end = data_offset;
        s->idat_total = 0u;
    }
    if (data_offset != s->idat_last_end) {
        /* Diverged from the contiguous IDAT extent; stop indexing. */
        s->idat_full = 1;
        return;
    }
    if (length > 0u) {
        if (s->idat_bytes + sizeof(PngIdatChunk) > PNGS_IDAT_INDEX_CAP ||
            s->idat_bytes + s->checkpoint_bytes + sizeof(PngIdatChunk) >
                s->index_limit) {
            s->idat_full = 1;
            return;
        }
        if (s->chunk_count == s->chunk_capacity) {
            uint32_t next = s->chunk_capacity == 0u ? 16u
                                                    : s->chunk_capacity * 2u;
            PngIdatChunk *grown;
            uint64_t old_bytes =
                (uint64_t)s->chunk_capacity * sizeof(PngIdatChunk);
            uint64_t new_bytes = (uint64_t)next * sizeof(PngIdatChunk);
            if (new_bytes > PNGS_IDAT_INDEX_CAP ||
                s->idat_bytes - old_bytes + new_bytes +
                        s->checkpoint_bytes > s->index_limit) {
                s->idat_full = 1;
                return;
            }
            grown = (PngIdatChunk *)realloc(
                s->chunks, (size_t)new_bytes);
            if (grown == NULL) {
                s->idat_full = 1;
                return;
            }
            s->chunks = grown;
            s->chunk_capacity = next;
            s->idat_bytes = s->idat_bytes - old_bytes + new_bytes;
        }
        s->chunks[s->chunk_count].virtual_start = s->idat_total;
        s->chunks[s->chunk_count].file_offset = data_offset;
        s->chunks[s->chunk_count].length = length;
        s->chunk_count++;
        s->idat_total += (uint64_t)length;
    }
    /* Next IDAT chunk's data starts after this chunk's CRC and the next
     * chunk's 8-byte length/type header (IDAT chunks are consecutive). */
    s->idat_last_end = data_offset + (uint64_t)length + 12u;
}

static uint64_t pngs_index_bytes(const QwPngStreamSession *s)
{
    return s->idat_bytes + s->checkpoint_bytes;
}

uint64_t qwpng_stream_session_index_bytes(const QwPngStreamSession *session)
{
    if (session == NULL) {
        return 0u;
    }
    return pngs_index_bytes(session);
}

/* Store a checkpoint (block-boundary deflate state + current PNG row state)
 * in sorted order when it fits the bounded index.  Returns nothing: index
 * pressure degrades gracefully to a full rescan. */
static void pngs_store_checkpoint(PngStream *ps,
                                  const QwDeflateResumeState *state)
{
    QwPngStreamSession *s = ps->session;
    PngCheckpoint *cp;
    size_t alloc = sizeof(PngCheckpoint) + ps->row_bytes + ps->row_span;
    uint64_t expected_rows;
    uint64_t expected_got;
    uint8_t *body;
    uint32_t i, pos;

    /* Adam7 requests always need every pass, so a single-pass row checkpoint
     * cannot skip useful output work; keep the interlaced path checkpoint-free
     * (full-stream constant-memory scan) rather than storing an invalid state. */
    if (ps->info.interlace || ps->row_span == 0u || state == NULL) {
        return;
    }
    expected_rows = state->total_output / (uint64_t)ps->row_span;
    expected_got = state->total_output % (uint64_t)ps->row_span;
    if (expected_rows != (uint64_t)ps->rows_seen ||
        expected_got != (uint64_t)ps->row_got ||
        expected_rows > (uint64_t)ps->info.height) {
        return;
    }
    if (!pngs_virtual_mapped(s, state->stream_offset)) {
        return;
    }
    if (s->checkpoint_count >= PNGS_MAX_CHECKPOINTS) {
        return;
    }
    if (s->idat_bytes + s->checkpoint_bytes + alloc > s->index_limit) {
        return;
    }
    for (i = 0u; i < s->checkpoint_count; ++i) {
        uint64_t existing = s->checkpoints[i]->total_output;
        uint64_t diff = existing > state->total_output
                            ? existing - state->total_output
                            : state->total_output - existing;
        if (diff < PNGS_CHECKPOINT_MIN_GAP) {
            return;
        }
    }
    cp = (PngCheckpoint *)malloc(alloc);
    if (cp == NULL) {
        return;
    }
    memset(cp, 0, sizeof(*cp));
    cp->z = *state;
    cp->total_output = state->total_output;
    cp->rows_seen = ps->rows_seen;
    cp->row_got = (uint32_t)ps->row_got;
    body = (uint8_t *)(cp + 1);
    memcpy(body, ps->row_prev, ps->row_bytes);
    memcpy(body + ps->row_bytes, ps->row_raw, ps->row_span);
    pos = 0u;
    while (pos < s->checkpoint_count &&
           s->checkpoints[pos]->total_output < cp->total_output) {
        pos++;
    }
    for (i = s->checkpoint_count; i > pos; --i) {
        s->checkpoints[i] = s->checkpoints[i - 1u];
    }
    s->checkpoints[pos] = cp;
    s->checkpoint_count++;
    s->checkpoint_bytes += (uint64_t)alloc;
}

/* Pick the latest checkpoint at or before target_output whose compressed
 * offset still maps into the indexed IDAT extents. */
static PngCheckpoint *pngs_find_checkpoint(QwPngStreamSession *s,
                                           uint64_t target_output)
{
    PngCheckpoint *best = NULL;
    uint32_t i;
    for (i = 0u; i < s->checkpoint_count; ++i) {
        PngCheckpoint *cp = s->checkpoints[i];
        if (cp->total_output > target_output) {
            break;
        }
        if (!pngs_virtual_mapped(s, cp->z.stream_offset)) {
            continue;
        }
        best = cp;
    }
    return best;
}

/* -------------------------------------------------------- chunk stream ---- */

static int pngs_cancelled(const PngStream *ps)
{
    return ps->options->cancel != NULL &&
           ps->options->cancel(ps->options->cancel_user) != 0;
}

static QwStatus pngs_begin_chunk(PngStream *ps)
{
    uint8_t header[8];
    uint32_t length;
    QwStatus status;

    if (ps->active) {
        return QW_STATUS_ERR_INTERNAL;
    }
    if (ps->position > ps->total_size ||
        ps->total_size - ps->position < 12u) {
        return QW_STATUS_ERR_FORMAT;
    }
    {
        PngIO *io = &ps->session->io;
        status = pngs_pread(io, ps->position, header, sizeof(header));
    }
    if (status != QW_STATUS_OK) {
        return status;
    }
    length = pngs_be32(header);
    if (!pngs_chunk_type_valid(header + 4u)) {
        return QW_STATUS_ERR_FORMAT;
    }
    if ((uint64_t)length > ps->total_size - ps->position - 12u) {
        return QW_STATUS_ERR_FORMAT;
    }
    ps->position += 8u;
    ps->active = 1;
    ps->active_len = length;
    ps->active_total = length;
    memcpy(ps->active_type, header + 4u, 4u);
    ps->active_crc = pngs_crc_update(0xffffffffu, ps->active_type, 4u);
    ps->crc_skip = 0;
    return QW_STATUS_OK;
}

/* Finish the active chunk: verify its CRC (unless the chunk was entered in
 * the middle at a resume point) and advance past the trailer. */
static QwStatus pngs_finish_chunk(PngStream *ps)
{
    QwStatus status = QW_STATUS_OK;
    if (!ps->active) {
        return QW_STATUS_ERR_INTERNAL;
    }
    if (!ps->crc_skip) {
        uint8_t crc_bytes[4];
        status = pngs_pread(&ps->session->io, ps->position, crc_bytes, 4u);
        if (status != QW_STATUS_OK) {
            return status;
        }
        if (~ps->active_crc != pngs_be32(crc_bytes)) {
            status = QW_STATUS_ERR_FORMAT;
        }
    }
    ps->position += 4u;
    ps->active = 0;
    ps->crc_skip = 0;
    return status;
}

static QwStatus pngs_active_take(PngStream *ps, uint8_t *dst, size_t count)
{
    QwStatus status;
    if (!ps->active || count > (size_t)ps->active_len) {
        return QW_STATUS_ERR_INTERNAL;
    }
    status = pngs_pread(&ps->session->io, ps->position, dst, count);
    if (status != QW_STATUS_OK) {
        return status;
    }
    if (!ps->crc_skip) {
        ps->active_crc = pngs_crc_update(ps->active_crc, dst, count);
    }
    ps->position += (uint64_t)count;
    ps->active_len -= (uint32_t)count;
    if (ps->active_len == 0u) {
        return pngs_finish_chunk(ps);
    }
    return QW_STATUS_OK;
}

static QwStatus pngs_active_consume(PngStream *ps)
{
    uint8_t scratch[4096];
    size_t left;
    QwStatus status;
    if (!ps->active) {
        return QW_STATUS_ERR_INTERNAL;
    }
    left = (size_t)ps->active_len;
    while (left > 0u) {
        size_t want = left > sizeof(scratch) ? sizeof(scratch) : left;
        status = pngs_active_take(ps, scratch, want);
        if (status != QW_STATUS_OK) {
            return status;
        }
        left -= want;
    }
    if (ps->active && ps->active_len == 0u) {
        return pngs_finish_chunk(ps);
    }
    return QW_STATUS_OK;
}

/* Position the chunk reader at an absolute virtual IDAT offset (block
 * boundary resume).  The containing chunk must already be indexed. */
static QwStatus pngs_seek_virtual(PngStream *ps, uint64_t virtual_offset)
{
    QwPngStreamSession *s = ps->session;
    PngIdatChunk *chunk = pngs_chunk_by_virtual(s, virtual_offset);
    uint64_t delta;
    if (chunk == NULL) {
        return QW_STATUS_ERR_INTERNAL;
    }
    delta = virtual_offset - chunk->virtual_start;
    ps->position = chunk->file_offset + delta;
    ps->active = 1;
    ps->active_len = chunk->length - (uint32_t)delta;
    ps->active_total = chunk->length;
    memcpy(ps->active_type, "IDAT", 4u);
    ps->active_crc = pngs_crc_update(0xffffffffu, ps->active_type, 4u);
    ps->crc_skip = delta != 0u ? 1 : 0;
    ps->have_data = 1;
    ps->data_ended = 0;
    return QW_STATUS_OK;
}

#include "png_stream_pixels.inc"
