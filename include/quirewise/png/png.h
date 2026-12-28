#ifndef QUIREWISE_PNG_H
#define QUIREWISE_PNG_H

/*
 * PNG codec, first-party implementation (ISO/IEC 15948).
 *
 * Zero third-party dependencies. The only dependency is the sibling
 * Quirewise::Deflate package (RFC 1951/1950), so PNG streams are compressed
 * and decompressed by our own code.
 *
 * Decoder scope:
 *   - colour types 0 (gray), 2 (RGB), 3 (indexed), 4 (gray+alpha), 6 (RGBA);
 *   - bit depths 1/2/4/8/16 for gray, 1/2/4/8 for indexed, 8/16 for
 *     RGB, gray+alpha and RGBA;
 *   - Adam7 interlace;
 *   - tRNS for gray, RGB and indexed colour, with alpha preserved;
 *   - CRC validation of every chunk, strict chunk ordering (IHDR first,
 *     PLTE/tRNS before IDAT, consecutive IDAT chunks, IEND last with no
 *     trailing bytes) and rejection of unknown critical chunks;
 *   - finite resource limits, see QwPngDecodeLimits.
 *
 * Decoded pixels use 8-bit channels, row-major top-down order and
 * stride == width * channels. Alpha is straight (unassociated) and is never
 * composited onto a background by this package. The output format follows
 * the source:
 *   - gray without tRNS                       -> QW_PNG_PIXEL_GRAY8
 *   - RGB or indexed colour without tRNS      -> QW_PNG_PIXEL_RGB24
 *   - gray/RGB with tRNS, indexed with tRNS,
 *     gray+alpha, RGBA                        -> QW_PNG_PIXEL_RGBA32
 * Gray samples with 1/2/4 bits are expanded to 8 bits with exact scaling;
 * 16-bit samples are reduced to 8 bits by rounding to nearest (matching the
 * reduction rule Image used before PNG decoding moved into this package). A
 * palette index outside PLTE is rejected as malformed input.
 *
 * Encoder scope: 8-bit, non-interlaced gray, gray+alpha, RGB and RGBA with
 * filter type 0 and one IDAT chunk. Alpha is written straight.
 *
 * Status convention: every function that returns QwStatus returns
 * QW_STATUS_OK (0) on success and a negative QwStatus value on failure.
 * Success is never reported as 1. qwpng_probe is a boolean predicate.
 */

#include "quirewise/types/status.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Bumped only for ABI-incompatible changes to the declarations below. */
#define QUIREWISE_PNG_ABI_VERSION 2u

/* Default decode limits; a zero field in QwPngDecodeLimits selects these. */
#define QW_PNG_DEFAULT_MAX_DIMENSION ((uint32_t)32768u)
#define QW_PNG_DEFAULT_MAX_PIXELS ((size_t)20000000u)
#define QW_PNG_DEFAULT_MAX_DECODED_BYTES ((size_t)80000000u)

/* Upper bound for the 8-bit encoders below. */
#define QW_PNG_MAX_ENCODE_PIXELS ((size_t)67108864u)

uint32_t qwpng_abi_version(void);

/* Returns 1 when data starts with the 8-byte PNG signature, 0 otherwise.
 * This is a predicate, not a status code; it does not validate chunks. */
int qwpng_probe(const void *data, size_t size);

/* Validates the chunk structure and CRC of every chunk and reports the IHDR
 * dimensions without inflating IDAT. Resource limits are not applied here.
 * On failure the dimension outputs are set to 0. */
QwStatus qwpng_peek_dimensions(const uint8_t *data, size_t size,
                               uint32_t *out_width, uint32_t *out_height);

/* Pixel layout of a decoded PNG image. */
typedef enum QwPngPixelFormat {
    QW_PNG_PIXEL_GRAY8 = 1,  /* one 8-bit gray sample per pixel */
    QW_PNG_PIXEL_RGB24 = 3,  /* R, G, B bytes per pixel */
    QW_PNG_PIXEL_RGBA32 = 4  /* R, G, B, A bytes per pixel, straight alpha */
} QwPngPixelFormat;

/* A decoded image. pixels is owned by the caller after a successful decode
 * and is released with qwpng_image_release(). stride == width * channels and
 * size == stride * height. */
typedef struct QwPngImage {
    uint8_t *pixels;
    size_t size;
    size_t stride;
    uint32_t width;
    uint32_t height;
    QwPngPixelFormat format;
} QwPngImage;

/* Resource bounds for one decode. A zero field selects the documented
 * default. Pass NULL to qwpng_decode_ex() to use all defaults. struct_size
 * must be 0 or sizeof(QwPngDecodeLimits). */
typedef struct QwPngDecodeLimits {
    size_t struct_size;
    uint32_t max_width;        /* 0 -> QW_PNG_DEFAULT_MAX_DIMENSION */
    uint32_t max_height;       /* 0 -> QW_PNG_DEFAULT_MAX_DIMENSION */
    size_t max_pixels;         /* 0 -> QW_PNG_DEFAULT_MAX_PIXELS */
    size_t max_decoded_bytes;  /* 0 -> QW_PNG_DEFAULT_MAX_DECODED_BYTES */
    size_t max_inflated_bytes; /* 0 -> 2 * max_decoded_bytes + 65536 */
} QwPngDecodeLimits;

/* Fills limits with zero fields and struct_size == sizeof(QwPngDecodeLimits).
 * NULL is accepted. */
void qwpng_decode_limits_init(QwPngDecodeLimits *limits);

/* Decodes a PNG using the default limits.
 *
 * On success out_image owns its pixels; release it with
 * qwpng_image_release(). On failure out_image is reset to zero and no buffer
 * is returned.
 *
 * Failure codes:
 *   QW_STATUS_ERR_INVALID_ARGUMENT  NULL data/output or zero input size, or
 *                                   an unsupported limits->struct_size.
 *   QW_STATUS_ERR_FORMAT            bad signature, truncated stream, CRC
 *                                   mismatch, malformed chunk ordering or
 *                                   header field, bad zlib stream, invalid
 *                                   filter, or a palette index outside PLTE.
 *   QW_STATUS_ERR_UNSUPPORTED       unknown critical chunk or an unsupported
 *                                   compression/filter/interlace method.
 *   QW_STATUS_ERR_RESOURCE_LIMIT    dimensions, pixels, decoded bytes or
 *                                   inflated bytes exceed the effective
 *                                   limits.
 *   QW_STATUS_ERR_OUT_OF_MEMORY     allocation failure. */
QwStatus qwpng_decode(const uint8_t *data, size_t size, QwPngImage *out_image);
QwStatus qwpng_decode_ex(const uint8_t *data, size_t size, QwPngImage *out_image,
                         const QwPngDecodeLimits *limits);

/* Convenience decoder for opaque images. It returns a newly allocated RGB24
 * buffer (width * height * 3, row-major, no padding) released with
 * qwpng_free(); gray samples are replicated to R == G == B.
 *
 * Alpha-bearing input (colour types 4/6, or tRNS on gray/RGB/indexed) is
 * rejected with QW_STATUS_ERR_UNSUPPORTED: this entry point never composites
 * transparency onto a background and never drops alpha. Use qwpng_decode()
 * when alpha must be retained.
 *
 * Return codes follow QwStatus (0 success, negative error; success is never
 * documented as 1). On failure *out_pixels is NULL and both dimensions are 0.
 * The dimension outputs may not be NULL. */
QwStatus qwpng_decode_rgb8(const uint8_t *data, size_t size,
                           uint8_t **out_pixels, uint32_t *out_width,
                           uint32_t *out_height);

/* Positional-reader streaming decode of one non-interlaced PNG.
 *
 * Compressed bytes are supplied by read_at on demand and inflated through a
 * callback with constant memory.  Rows are unfiltered as a stream and only
 * the requested source window is converted to straight RGBA8; out_width /
 * out_height select nearest-neighbour scaling of that window directly during
 * scanning (zero means width / height).  The decoder never allocates the
 * full compressed stream, the complete inflated image or the full frame.
 * Interlaced sources return ERR_UNSUPPORTED here; callers can use the
 * bounded whole-buffer decoder for small interlaced images. */
typedef QwStatus (*QwPngStreamReadAtFn)(void *user, uint64_t offset,
                                         uint8_t *dst, size_t size,
                                         size_t *out_read);
typedef int (*QwPngStreamCancelFn)(void *user);

typedef struct QwPngStreamOptions {
    uint32_t struct_size;       /* sizeof(QwPngStreamOptions) */
    uint32_t flags;             /* must be 0 */
    QwPngStreamReadAtFn read_at; /* required */
    void *user;                 /* passed to read_at */
    QwPngStreamCancelFn cancel; /* optional */
    void *cancel_user;          /* passed to cancel */
    uint64_t total_size;        /* exact logical input size */
    uint32_t x, y;              /* source window origin (stored pixels) */
    uint32_t width, height;     /* source window dimensions */
    uint32_t out_width;         /* 0 selects width */
    uint32_t out_height;        /* 0 selects height */
    uint32_t sampling;          /* 0 or 1 = nearest neighbour */
    uint32_t reserved;
    uint64_t max_output_bytes;  /* 0 = no extra cap; checked before writing */
    uint32_t scale_num;         /* sampling 2: rational source scale numerator */
    uint32_t scale_den;         /* sampling 2: rational source scale denominator */
    int64_t scale_origin_x;     /* sampling 2: scaled-space origin of output 0 */
    int64_t scale_origin_y;
    uint64_t max_working_bytes; /* 0 = no cap; per-call transient working set,
                                 * checked before row buffers are allocated */
} QwPngStreamOptions;

#define QW_PNG_STREAM_FLAG_SEQUENTIAL_SCAN (1u << 0)
#define QW_PNG_STREAM_FLAG_SCALED          (1u << 1)
#define QW_PNG_STREAM_FLAG_CHECKPOINT_RESUMED (1u << 2)
#define QW_PNG_STREAM_FLAG_EARLY_STOP      (1u << 3)

typedef struct QwPngStreamStats {
    size_t struct_size;
    uint32_t flags;
    uint32_t sampling;
    uint32_t source_width, source_height;
    uint32_t out_width, out_height;
    uint32_t reserved;
    uint64_t bytes_requested, bytes_read;
    uint64_t source_rows_scanned;
    uint64_t source_pixels_scanned;
    uint64_t output_pixels, output_bytes;
    uint64_t peak_work_bytes;
    uint64_t index_bytes;        /* resident IDAT + checkpoint index after call */
    uint64_t index_limit_bytes;  /* hard cap for the growable index */
    uint64_t session_fixed_bytes;/* fixed session overhead (read buffer etc.) */
    uint64_t resume_first_row;   /* first source row inflated by this call */
    uint32_t resumed;            /* 1 when this call restarted from a checkpoint */
    uint32_t checkpoints;        /* checkpoints resident after this call */
    uint64_t reserved64[4];
} QwPngStreamStats;

/* out_rgba must point to out_width * out_height * 4 bytes.  On success the
 * result is tight, top-down, straight RGBA8 (gray/indexed expanded,
 * 16-bit rounded to 8 bits, tRNS alpha preserved).  Short reads before the
 * declared EOF are IO errors; truncation and bad CRCs are FORMAT errors.
 * Cancellation returns ERR_CANCELLED and leaves no partial result promised
 * to callers. */
QwStatus qwpng_decode_region_stream(const QwPngStreamOptions *options,
                                    uint8_t *out_rgba, size_t out_size,
                                    QwPngStreamStats *out_stats);

/* Persistent PNG stream session.
 *
 * A session owns the parsed header/palette, a bounded read-ahead buffer, the
 * IDAT chunk extent index and a bounded list of DEFLATE block-boundary
 * checkpoints.  Reusing one session across calls lets a later region call
 * restart at the nearest checkpoint instead of inflating from the first row.
 * The session never stores the compressed stream or a decoded frame: memory
 * is fixed overhead + read buffer + the growable index (index_limit_bytes).
 *
 * Cost contract (also mirrored by Image's stream plan):
 *   - working_bytes  : per-call transient peak: row buffers + fixed inflate
 *                      state; returns the same value whether cold or warm.
 *   - session_fixed_bytes : constant overhead of a session (read buffer etc.).
 *   - index_limit_bytes   : hard cap for IDAT extents + checkpoints.  The
 *                      session refuses to grow the index beyond this, so a
 *                      caller can reserve fixed + limit + working + output
 *                      before the first call.
 *   - index_bytes    : actual resident index bytes at the time of the query
 *                      (<= index_limit_bytes); informative only.
 * `max_working_bytes` is checked against working_bytes before any per-call
 * allocation.  A session is NOT thread-safe: callers must serialise decode
 * calls (and plan queries that read the index) for the same session.  A
 * session does not own the host reader; the reader object/context must stay
 * valid until the session is closed and must be the same one passed to
 * qwpng_stream_session_create (matching read_at, user and total_size). */
typedef struct QwPngStreamSession QwPngStreamSession;

#define QW_PNG_STREAM_INDEX_LIMIT_BYTES (UINT64_C(10) * 1024u * 1024u)
#define QW_PNG_STREAM_SESSION_FIXED_BYTES (UINT64_C(2) * 1024u * 1024u)
#define QW_PNG_STREAM_CHECKPOINT_INTERVAL (UINT64_C(4) * 1024u * 1024u)

/* Values used by qwpng_stream_session_create and by the non-allocating
 * qwpng_stream_probe / qwpng_stream_working_bytes helpers. */
uint64_t qwpng_stream_session_fixed_bytes(void);
uint64_t qwpng_stream_index_limit_bytes(void);

/* Per-call transient working set estimate for a source with the given
 * geometry.  Returns 0 when the row geometry overflows. */
uint64_t qwpng_stream_working_bytes(uint32_t width, uint32_t height,
                                    uint32_t channels, uint32_t bit_depth);

/* Non-allocating header probe.  Reads only up to the first IDAT (plus any
 * pre-IDAT chunks needed for palette/transparency/animation detection) using
 * a bounded stack buffer.  Returns OK when IHDR and the pre-IDAT structure
 * were parsed; interlaced and animated sources are reported through the
 * flags so callers can choose a fallback without allocating a session. */
typedef struct QwPngStreamProbe {
    size_t struct_size;
    uint32_t width, height;
    uint8_t bit_depth, color_type, interlace;
    uint8_t channels;
    uint8_t animated;   /* acTL seen before the first IDAT */
    uint8_t reserved8;
    uint32_t reserved;
    uint64_t row_bytes, row_span;
    uint64_t working_bytes;
    uint64_t session_fixed_bytes;
    uint64_t index_limit_bytes;
} QwPngStreamProbe;

QwStatus qwpng_stream_probe(const QwPngStreamOptions *options,
                            QwPngStreamProbe *out_probe);

/* Creates a session for a non-interlaced, non-animated PNG source.  Animated
 * (acTL) or interlaced sources return QW_STATUS_ERR_UNSUPPORTED so callers
 * can use their explicit fallback path; malformed input returns ERR_FORMAT.
 * On failure *out_session is NULL. */
QwStatus qwpng_stream_session_create(const QwPngStreamOptions *options,
                                     QwPngStreamSession **out_session);
void qwpng_stream_session_close(QwPngStreamSession *session);

/* Decodes one region using a session.  The region/sampling/output fields of
 * options are used per call; read_at, user and total_size must match the
 * session's source.  Cancellation may interrupt header-independent reads,
 * inflate, row filtering and sampling.  On success the result is tight
 * straight RGBA8.  On failure the output buffer content is unspecified and
 * must not be published. */
QwStatus qwpng_stream_session_decode(QwPngStreamSession *session,
                                     const QwPngStreamOptions *options,
                                     uint8_t *out_rgba, size_t out_size,
                                     QwPngStreamStats *out_stats);

/* Resident index bytes currently held by a session. */
uint64_t qwpng_stream_session_index_bytes(const QwPngStreamSession *session);

/* Non-mutating row-scan estimate for one region request on a session.
 * cold_rows is the worst case when starting from the first row; warm_rows is
 * the expected count when restarting at the nearest stored checkpoint
 * (equal to cold when no checkpoint applies).  Both count source rows, not
 * output rows.  Used by Image's stream plan; performs no reads or
 * allocations. */
QwStatus qwpng_stream_session_plan(const QwPngStreamSession *session,
                                   const QwPngStreamOptions *options,
                                   uint64_t *out_cold_rows,
                                   uint64_t *out_warm_rows);

/* Releases a buffer returned by qwpng_decode_rgb8. NULL is accepted. */
void qwpng_free(void *pixels);

/* Releases pixels owned by a QwPngImage and resets the value to zero. NULL,
 * a zeroed value and an already released value are accepted. */
void qwpng_image_release(QwPngImage *image);

/* Upper bounds for the encoders below. A zero dimension, a dimension above
 * QW_PNG_DEFAULT_MAX_DIMENSION, a pixel count above QW_PNG_MAX_ENCODE_PIXELS
 * or an overflowing bound yields 0. */
size_t qwpng_gray8_bound(uint32_t width, uint32_t height);
size_t qwpng_gray_alpha8_bound(uint32_t width, uint32_t height);
size_t qwpng_rgb8_bound(uint32_t width, uint32_t height);
size_t qwpng_rgba8_bound(uint32_t width, uint32_t height);

/* Encode width*height 8-bit samples, row-major with no padding, into a PNG
 * written to out[0..out_capacity). The byte length is written through
 * out_size (set to 0 on failure). The caller owns out; this package only
 * writes into it.
 *
 *   qwpng_encode_gray8       one gray sample per pixel (colour type 0)
 *   qwpng_encode_gray_alpha8 gray then alpha per pixel (colour type 4)
 *   qwpng_encode_rgb8        R, G, B per pixel (colour type 2)
 *   qwpng_encode_rgba8       R, G, B, A per pixel, straight alpha (type 6)
 *
 * Failure codes: QW_STATUS_ERR_INVALID_ARGUMENT (NULL argument or zero
 * dimension), QW_STATUS_ERR_RESOURCE_LIMIT (dimension/pixel/output budget
 * exceeded), QW_STATUS_ERR_OUT_OF_MEMORY, QW_STATUS_ERR_INTERNAL
 * (unexpected deflate failure). */
QwStatus qwpng_encode_gray8(const uint8_t *pixels, uint32_t width,
                            uint32_t height, uint8_t *out,
                            size_t out_capacity, size_t *out_size);
QwStatus qwpng_encode_gray_alpha8(const uint8_t *pixels, uint32_t width,
                                  uint32_t height, uint8_t *out,
                                  size_t out_capacity, size_t *out_size);
QwStatus qwpng_encode_rgb8(const uint8_t *pixels, uint32_t width,
                           uint32_t height, uint8_t *out,
                           size_t out_capacity, size_t *out_size);
QwStatus qwpng_encode_rgba8(const uint8_t *pixels, uint32_t width,
                            uint32_t height, uint8_t *out,
                            size_t out_capacity, size_t *out_size);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PNG_H */
