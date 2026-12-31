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

/* ------------------------------------------------------------------------- */
/* APNG chunk parsing, frame control and per-frame PNG assembly              */
/* ------------------------------------------------------------------------- */

/*
 * The APNG surface owns the APNG-specific chunk rules (acTL/fcTL/fdAT
 * sequence numbers, frame counts, frame geometry, timing, blend/dispose and
 * default-image participation) and assembles each animation frame into a
 * standalone PNG stream.  It does not composite frames or decode pixels;
 * callers decode each frame with qwpng_decode() and retain their own
 * sequence/scheduling semantics.  The static qwpng_decode() entry point is
 * unchanged and still decodes only the PNG default image.
 *
 * qwpng_apng_open() borrows the input byte buffer: the caller must keep it
 * valid until qwpng_apng_close().  The handle is immutable after open; its
 * query functions do not mutate it.
 *
 * qwpng_apng_open() first validates the complete static PNG skeleton with
 * qwpng_peek_dimensions() (signature, CRC, IHDR/PLTE/tRNS/IDAT ordering,
 * IEND and no trailing bytes), then applies the APNG rules.  A valid static
 * PNG without acTL returns QW_STATUS_ERR_UNSUPPORTED.  Malformed APNG
 * structure returns QW_STATUS_ERR_FORMAT.  The resource ceilings below return
 * QW_STATUS_ERR_RESOURCE_LIMIT.
 */
#define QW_PNG_APNG_MAX_FRAMES ((uint32_t)4096u)
#define QW_PNG_APNG_MAX_DIMENSION ((uint32_t)32768u)
#define QW_PNG_APNG_MAX_PIXELS ((uint64_t)20000000u)
#define QW_PNG_APNG_MAX_BYTES ((uint64_t)80000000u)
#define QW_PNG_APNG_MAX_TOTAL_FRAME_PIXELS UINT64_C(1000000000)

#define QW_PNG_APNG_DISPOSE_NONE 0u
#define QW_PNG_APNG_DISPOSE_BACKGROUND 1u
#define QW_PNG_APNG_DISPOSE_PREVIOUS 2u
#define QW_PNG_APNG_BLEND_SOURCE 0u
#define QW_PNG_APNG_BLEND_OVER 1u
#define QW_PNG_APNG_MAX_FDAT_PAYLOAD 0x7FFFFFFBu

typedef struct QwPngApng QwPngApng;

/* struct_size is an input (0 or sizeof) and is filled on success.  On
 * failure the output is zeroed. */
typedef struct QwPngApngInfo {
    size_t struct_size;
    uint32_t width;
    uint32_t height;
    uint32_t num_frames;
    uint32_t num_plays;       /* acTL num_plays; 0 means infinite */
    uint8_t bit_depth;
    uint8_t color_type;
    uint8_t interlace;
    uint8_t default_image_in_animation;
    uint8_t has_palette;
    uint8_t has_transparency;
    uint8_t reserved8[2];
    uint32_t reserved;
} QwPngApngInfo;

/* One APNG frame descriptor.  delay_num/delay_den are the raw fcTL values
 * (denominator 0 means 100 seconds denominator).  from_idat is 1 only when
 * this frame is the default image carried by IDAT.  data_size is the total
 * compressed zlib byte count and data_chunks the number of IDAT/fdAT chunks
 * contributing to it. */
typedef struct QwPngApngFrameInfo {
    size_t struct_size;
    uint32_t width;
    uint32_t height;
    uint32_t x_offset;
    uint32_t y_offset;
    uint16_t delay_num;
    uint16_t delay_den;
    uint8_t dispose_op;
    uint8_t blend_op;
    uint8_t from_idat;
    uint8_t reserved8;
    uint32_t reserved;
    uint64_t data_size;
    uint32_t data_chunks;
    uint32_t reserved2;
} QwPngApngFrameInfo;

/* Boolean hint: 1 when the PNG signature and an acTL chunk occur before the
 * first IDAT/IEND, 0 otherwise.  This is a cheap predicate; it does not
 * validate CRCs or the APNG structure.  Use qwpng_apng_open() for the
 * validated result. */
int qwpng_apng_probe(const void *data, size_t size);

/* Opens and validates an APNG.  On failure *out_apng is NULL.  A valid
 * static PNG without acTL returns QW_STATUS_ERR_UNSUPPORTED. */
QwStatus qwpng_apng_open(const uint8_t *data, size_t size,
                         QwPngApng **out_apng);
void qwpng_apng_close(QwPngApng *apng);

/* Copies the APNG canvas/animation metadata.  A NULL handle or a non-zero
 * struct_size other than sizeof(QwPngApngInfo) is INVALID_ARGUMENT. */
QwStatus qwpng_apng_info(const QwPngApng *apng, QwPngApngInfo *out_info);

/* Copies one frame descriptor.  An index >= num_frames is INVALID_ARGUMENT. */
QwStatus qwpng_apng_frame_info(const QwPngApng *apng, size_t frame_index,
                               QwPngApngFrameInfo *out_frame);

/* Returns delay_ms = delay_num * 1000 / delay_den (delay_den 0 -> 100), the
 * acTL num_plays value and has_loop=1.  All three outputs are zeroed on
 * failure.  An index >= num_frames is INVALID_ARGUMENT. */
QwStatus qwpng_apng_timing(const QwPngApng *apng, size_t frame_index,
                           uint32_t *out_delay_ms, uint32_t *out_loop_count,
                           int *out_has_loop);

/* Assembles one animation frame as a standalone PNG byte stream: the frame's
 * own IHDR dimensions with the original bit depth/colour type/interlace,
 * the original PLTE/tRNS chunks (when present), the concatenated IDAT/fdAT
 * payload as one IDAT, and IEND.  The returned buffer is malloc-owned and
 * released with qwpng_free(); *out_png is NULL and *out_size is 0 on failure.
 * This function does not composite onto the canvas; it is the frame input
 * for the caller's decoder. */
QwStatus qwpng_apng_frame_png(const QwPngApng *apng, size_t frame_index,
                              uint8_t **out_png, size_t *out_size);

/* APNG writer.  This slice writes 8-bit, non-interlaced colour types
 * 0 (gray), 2 (RGB), 4 (gray+alpha) and 6 (RGBA), filter type 0, one IDAT
 * for the default image and one fdAT per animation frame by default (a
 * non-zero max_fdat_payload may split a frame across consecutive fdAT
 * chunks).  It does not write palette, 16-bit, Adam7 or ancillary chunks.
 * All frames use the same colour type/bit depth as the canvas.
 *
 * If default_image_in_animation is 1, frames[0] is the default image: it
 * must cover the full canvas at (0,0), its pixels supply the IDAT stream,
 * and default_pixels/default_pixels_size are ignored.  If it is 0,
 * default_pixels supplies the full-canvas IDAT image and every frames[]
 * entry is an fdAT animation frame.  acTL num_frames is frame_count and
 * num_plays is loop_count (0 = infinite).  The output is deterministic:
 * the same options and pixels produce byte-identical bytes.
 * If has_transparency is 1 (colour type 0/2 only), a tRNS chunk is written
 * before IDAT; the 8-bit writer requires transparent_gray/transparent_rgb
 * values <=255.
 */
typedef struct QwPngApngEncodeFrame {
    uint32_t width;
    uint32_t height;
    uint32_t x_offset;
    uint32_t y_offset;
    uint16_t delay_num;
    uint16_t delay_den;
    uint8_t dispose_op;
    uint8_t blend_op;
    uint8_t reserved8[2];
    const uint8_t *pixels;
    size_t pixels_size;
} QwPngApngEncodeFrame;

typedef struct QwPngApngEncodeOptions {
    size_t struct_size;             /* 0 or sizeof(this struct) */
    uint32_t width;
    uint32_t height;
    uint32_t loop_count;
    uint8_t color_type;             /* 0, 2, 4 or 6 */
    uint8_t bit_depth;              /* must be 8 in this slice */
    uint8_t default_image_in_animation;
    uint8_t reserved8;
    const uint8_t *default_pixels;  /* ignored when default_image_in_animation=1 */
    size_t default_pixels_size;
    const QwPngApngEncodeFrame *frames;
    size_t frame_count;             /* 1..QW_PNG_APNG_MAX_FRAMES */
    uint32_t reserved;
    uint32_t max_fdat_payload;      /* 0 = one fdAT/frame; else split at
                                     * most this many compressed bytes per
                                     * fdAT (<= QW_PNG_APNG_MAX_FDAT_PAYLOAD) */
    uint8_t has_transparency;       /* 1 = write tRNS (colour type 0/2 only) */
    uint8_t reserved8_2;
    uint16_t transparent_gray;      /* 8-bit writer: <=255 */
    uint16_t transparent_rgb[3];    /* 8-bit writer: each <=255 */
} QwPngApngEncodeOptions;

/* Returns an upper bound for the encoded APNG, or 0 when options are invalid
 * or the bound overflows.  The bound includes chunk headers/CRCs and the
 * worst-case Deflate output for every image. */
size_t qwpng_apng_encode_bound(const QwPngApngEncodeOptions *options);

/* Encodes one APNG into out[0..out_capacity).  The byte length is written
 * through out_size (0 on failure).  The caller owns out; this package only
 * writes into it.  On failure (including too-small capacity) out_size is 0
 * and no partial APNG is promised.  Errors: INVALID_ARGUMENT for NULL/struct/
 * zero-dimension/geometry/colour/pixel-size/sequence-policy/max_fdat_payload
 * violations; RESOURCE_LIMIT for APNG ceilings, chunk-size overflow or
 * too-small output; OUT_OF_MEMORY; INTERNAL for an unexpected encoder
 * failure. */
QwStatus qwpng_apng_encode(const QwPngApngEncodeOptions *options,
                           uint8_t *out, size_t out_capacity,
                           size_t *out_size);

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

/* Positional-reader streaming decode of one PNG, including Adam7 interlaced
 * sources and the default image of an animated PNG.
 *
 * Compressed bytes are supplied by read_at on demand and inflated through a
 * callback with constant memory.  Rows are unfiltered as a stream and only
 * the requested source window is converted to straight RGBA8; out_width /
 * out_height select nearest-neighbour scaling of that window directly during
 * scanning (zero means width / height).  The decoder never allocates the
 * full compressed stream, the complete inflated image or the full frame.
 * Adam7 sources are decoded pass by pass into the pre-zeroed output without a
 * frame buffer; every pass is scanned for each region request (no checkpoint
 * resume for Adam7 yet). For an animated APNG source the streaming path
 * decodes only the default image carried by IDAT (acTL before IDAT is
 * detected, and fcTL/fdAT after IDAT are skipped after CRC validation); it
 * does not assemble, composite or stream animation frames. Callers needing
 * animation use qwpng_apng_* and the whole-buffer frame path. */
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
 *   - working_bytes  : per-call transient peak: row buffers (the largest pass
 *                      row for Adam7) + fixed inflate state; returns the same
 *                      value whether cold or warm.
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

/* Creates a session for a PNG source, non-interlaced or Adam7.  Animated APNG
 * sources are accepted and stream their default image (the IDAT image);
 * acTL before IDAT and fcTL/fdAT after IDAT are structural/ancillary for this
 * path and animation frames are neither assembled nor composited.  Malformed
 * input returns ERR_FORMAT.  Adam7 sessions expose the same cost contract and
 * constant-memory decode but do not store checkpoints (each request scans all
 * seven pass sequences).  On failure *out_session is NULL. */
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
 * output rows (for Adam7: all pass rows, with cold == warm).  Used by Image's
 * stream plan; performs no reads or allocations. */
QwStatus qwpng_stream_session_plan(const QwPngStreamSession *session,
                                   const QwPngStreamOptions *options,
                                   uint64_t *out_cold_rows,
                                   uint64_t *out_warm_rows);

/* ------------------------------------------------------------------------- */
/* APNG frame-level streaming decode (one animation frame, no compositing)   */
/* ------------------------------------------------------------------------- */

/*
 * A frame stream decodes one selected APNG animation frame as a standalone
 * image using the same positional streaming engine as the static path:
 * the frame's rectangle geometry, original bit depth/colour type/interlace,
 * original PLTE/tRNS and concatenated IDAT/fdAT payload form an internal
 * standalone frame PNG (the same bytes qwpng_apng_frame_png() returns); only
 * that selected frame's compressed bytes are retained.  Decoded pixels are
 * never materialised as a whole frame: a call inflates only the rows needed
 * for the requested region/scaled window and returns straight RGBA8
 * (16-bit samples rounded to 8 bits, alpha preserved), exactly like
 * qwpng_stream_session_decode().
 *
 * Frames are not composited: no OVER blend, dispose operation, canvas
 * offset, delay scheduling or default-image substitution is applied; use
 * qwpng_apng_frame_info()/the caller's compositor for that.  Frame 0 may be
 * the IDAT default image (default_image_in_animation=1) or every frame may
 * come from fdAT (default image not part of the animation); both modes are
 * supported, as are frames split across multiple fdAT chunks.
 *
 * qwpng_apng_frame_stream_create() borrows the input buffer until
 * qwpng_apng_frame_stream_close().  It validates the APNG with
 * qwpng_apng_open() (complete static skeleton, acTL/fcTL/fdAT sequence
 * numbers, frame counts, geometry, timing, blend/dispose values, default
 * participation and the APNG ceilings), then assembles the selected frame.
 * Errors: INVALID_ARGUMENT (NULL/zero-size input, NULL output or
 * frame_index >= num_frames), FORMAT (malformed PNG/APNG/fdAT frame data),
 * UNSUPPORTED (valid static PNG without acTL), RESOURCE_LIMIT (APNG
 * ceilings/frame size).  On failure *out_stream is NULL.
 *
 * Decode options use the QwPngStreamOptions region/sampling fields
 * (struct_size, flags=0, reserved=0, x/y/width/height, out_width/out_height,
 * sampling 0/1/2, scale_*, cancel/cancel_user, max_output_bytes,
 * max_working_bytes) exactly as the static streaming API.  read_at, user and
 * total_size are ignored and replaced with the frame stream's internal
 * reader; they may be NULL/0.  Output size must equal out_width*out_height*4
 * (out_width/out_height default to width/height).  Budgets are checked
 * before the corresponding allocation/read, cancellation may interrupt
 * reads, inflate, filtering and sampling, and a failed or cancelled call
 * follows the same no-partial-result contract as the static session (the
 * caller must not publish out_rgba).  A cancelled or failed call can be
 * retried on the same stream.  Stats are zeroed before every call and
 * filled on success (session fields are the frame PNG's geometry).
 *
 * qwpng_apng_frame_stream_info()/qwpng_apng_frame_stream_timing() copy the
 * same descriptors as qwpng_apng_frame_info()/qwpng_apng_timing() for the
 * selected frame (delay_ms = delay_num * 1000 / delay_den, denominator 0
 * meaning 100; loop count from acTL).  On failure outputs are zeroed;
 * struct_size may be 0 or sizeof.
 *
 * qwpng_apng_decode_frame_region() is the stateless convenience wrapper:
 * create + decode + close.  It returns the create error when opening fails.
 */
typedef struct QwPngApngFrameStream QwPngApngFrameStream;

QwStatus qwpng_apng_frame_stream_create(const uint8_t *data, size_t size,
                                        size_t frame_index,
                                        QwPngApngFrameStream **out_stream);
void qwpng_apng_frame_stream_close(QwPngApngFrameStream *stream);
QwStatus qwpng_apng_frame_stream_info(const QwPngApngFrameStream *stream,
                                      QwPngApngFrameInfo *out_frame);
QwStatus qwpng_apng_frame_stream_timing(const QwPngApngFrameStream *stream,
                                        uint32_t *out_delay_ms,
                                        uint32_t *out_loop_count,
                                        int *out_has_loop);
QwStatus qwpng_apng_frame_stream_decode(QwPngApngFrameStream *stream,
                                        const QwPngStreamOptions *options,
                                        uint8_t *out_rgba, size_t out_size,
                                        QwPngStreamStats *out_stats);
QwStatus qwpng_apng_decode_frame_region(const uint8_t *data, size_t size,
                                        size_t frame_index,
                                        const QwPngStreamOptions *options,
                                        uint8_t *out_rgba, size_t out_size,
                                        QwPngStreamStats *out_stats);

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

/* Optional 8-bit gray/RGB tRNS writers.  tRNS is written before IDAT with
 * big-endian 16-bit transparent values; 8-bit inputs require values <=255. */
size_t qwpng_gray8_trns_bound(uint32_t width, uint32_t height);
size_t qwpng_rgb8_trns_bound(uint32_t width, uint32_t height);
QwStatus qwpng_encode_gray8_trns(const uint8_t *pixels, uint32_t width,
                                 uint32_t height, uint16_t transparent_gray,
                                 uint8_t *out, size_t out_capacity,
                                 size_t *out_size);
QwStatus qwpng_encode_rgb8_trns(const uint8_t *pixels, uint32_t width,
                                uint32_t height,
                                const uint16_t transparent_rgb[3],
                                uint8_t *out, size_t out_capacity,
                                size_t *out_size);

/* ------------------------------------------------------------------------- */
/* Native 16-bit sample API (no implicit reduction to 8 bits)                */
/* ------------------------------------------------------------------------- */

/*
 * qwpng_decode16() is the 16-bit native path.  It accepts only PNGs whose
 * IHDR bit depth is 16 (colour types 0/2/4/6) and returns host-endian
 * uint16_t samples; it never silently reduces samples to 8 bits.  A non-16-bit
 * input returns QW_STATUS_ERR_UNSUPPORTED.  Adam7, multiple IDAT chunks and
 * 16-bit tRNS are supported.  Gray/RGB with tRNS are promoted to RGBA64
 * with alpha 0/65535; gray+alpha returns GRAY_ALPHA32; RGBA returns RGBA64.
 * The effective decode limits apply to the native output bytes
 * (count * sizeof(uint16_t)).
 */
typedef enum QwPngPixel16Format {
    QW_PNG_PIXEL_GRAY16 = 1,       /* one uint16_t per pixel */
    QW_PNG_PIXEL_GRAY_ALPHA32 = 2, /* gray, alpha */
    QW_PNG_PIXEL_RGB48 = 3,        /* R, G, B */
    QW_PNG_PIXEL_RGBA64 = 4        /* R, G, B, A */
} QwPngPixel16Format;

typedef struct QwPngImage16 {
    uint16_t *samples;             /* host-endian; caller releases */
    size_t count;                  /* total uint16_t samples */
    size_t stride;                 /* samples per row = width * channels */
    uint32_t width;
    uint32_t height;
    QwPngPixel16Format format;
} QwPngImage16;

QwStatus qwpng_decode16(const uint8_t *data, size_t size,
                        QwPngImage16 *out_image);
QwStatus qwpng_decode16_ex(const uint8_t *data, size_t size,
                           QwPngImage16 *out_image,
                           const QwPngDecodeLimits *limits);

/* Releases samples and resets the value to zero.  NULL/zero/already-released
 * values are accepted. */
void qwpng_image16_release(QwPngImage16 *image);

/* Bounds for the 16-bit encoders; same limits/error convention as the 8-bit
 * bounds. */
size_t qwpng_gray16_bound(uint32_t width, uint32_t height);
size_t qwpng_gray_alpha16_bound(uint32_t width, uint32_t height);
size_t qwpng_rgb16_bound(uint32_t width, uint32_t height);
size_t qwpng_rgba16_bound(uint32_t width, uint32_t height);

/* Encode tight host-endian uint16_t samples into a 16-bit PNG (big-endian
 * PNG sample bytes), filter 0, one IDAT, non-interlaced.  Samples are never
 * rounded; callers get exact 16-bit round-trips.  Failure codes and
 * output-ownership rules match the 8-bit encoders.  This writer does not emit
 * tRNS; alpha is carried by GRAY_ALPHA32/RGBA64. */
QwStatus qwpng_encode_gray16(const uint16_t *samples, uint32_t width,
                             uint32_t height, uint8_t *out,
                             size_t out_capacity, size_t *out_size);
QwStatus qwpng_encode_gray_alpha16(const uint16_t *samples, uint32_t width,
                                   uint32_t height, uint8_t *out,
                                   size_t out_capacity, size_t *out_size);
QwStatus qwpng_encode_rgb16(const uint16_t *samples, uint32_t width,
                            uint32_t height, uint8_t *out,
                            size_t out_capacity, size_t *out_size);
QwStatus qwpng_encode_rgba16(const uint16_t *samples, uint32_t width,
                             uint32_t height, uint8_t *out,
                             size_t out_capacity, size_t *out_size);

/* Optional 16-bit gray/RGB tRNS writers (16-bit values written big-endian). */
size_t qwpng_gray16_trns_bound(uint32_t width, uint32_t height);
size_t qwpng_rgb16_trns_bound(uint32_t width, uint32_t height);
QwStatus qwpng_encode_gray16_trns(const uint16_t *samples, uint32_t width,
                                  uint32_t height, uint16_t transparent_gray,
                                  uint8_t *out, size_t out_capacity,
                                  size_t *out_size);
QwStatus qwpng_encode_rgb16_trns(const uint16_t *samples, uint32_t width,
                                 uint32_t height,
                                 const uint16_t transparent_rgb[3],
                                 uint8_t *out, size_t out_capacity,
                                 size_t *out_size);

/* Native 16-bit APNG writer.  Same APNG policy as qwpng_apng_encode(), but
 * samples are host-endian uint16_t and IHDR bit depth is 16.  Colour types
 * 0/2/4/6, filter 0, non-interlaced, one IDAT for the default image and one
 * fdAT per animation frame unless max_fdat_payload splits it; no palette,
 * Adam7 or ancillary output, except the optional tRNS described below.  If
 * has_transparency is 1 (colour type 0/2 only), a tRNS chunk is written
 * before IDAT with 16-bit big-endian values. */
typedef struct QwPngApngEncode16Frame {
    uint32_t width;
    uint32_t height;
    uint32_t x_offset;
    uint32_t y_offset;
    uint16_t delay_num;
    uint16_t delay_den;
    uint8_t dispose_op;
    uint8_t blend_op;
    uint8_t reserved8[2];
    const uint16_t *samples;
    size_t samples_count;
} QwPngApngEncode16Frame;

typedef struct QwPngApngEncode16Options {
    size_t struct_size;             /* 0 or sizeof(this struct) */
    uint32_t width;
    uint32_t height;
    uint32_t loop_count;
    uint8_t color_type;             /* 0, 2, 4 or 6 */
    uint8_t default_image_in_animation;
    uint8_t reserved8[2];
    const uint16_t *default_samples; /* ignored when default is frame 0 */
    size_t default_samples_count;
    const QwPngApngEncode16Frame *frames;
    size_t frame_count;             /* 1..QW_PNG_APNG_MAX_FRAMES */
    uint32_t reserved;
    uint32_t max_fdat_payload;      /* same splitting rule as the 8-bit writer */
    uint8_t has_transparency;       /* 1 = write tRNS (colour type 0/2 only) */
    uint8_t reserved8_2;
    uint16_t transparent_gray;
    uint16_t transparent_rgb[3];
} QwPngApngEncode16Options;

size_t qwpng_apng_encode16_bound(const QwPngApngEncode16Options *options);
QwStatus qwpng_apng_encode16(const QwPngApngEncode16Options *options,
                             uint8_t *out, size_t out_capacity,
                             size_t *out_size);

/* ------------------------------------------------------------------------- */
/* Ancillary metadata and colour configuration                               */
/* ------------------------------------------------------------------------- */

/*
 * The metadata surface is additive and does not change pixel decoding or the
 * existing encoders.  qwpng_meta_open() parses a complete PNG (static or
 * APNG) after the normal static skeleton validation by
 * qwpng_peek_dimensions() (signature, CRC of every chunk, IHDR/PLTE/tRNS/IDAT
 * ordering, IEND with no trailing bytes), then validates and retains the
 * known ancillary chunks below.  APNG structural chunks (acTL/fcTL/fdAT) and
 * the structural chunks PLTE/tRNS/IDAT/IEND are not metadata and are not
 * retained; the metadata surface never edits pixel data or pixel precision.
 *
 * Unlike qwpng_decode(), which keeps the M7 LIMITED colour contract and skips
 * ancillary payloads, qwpng_meta_open() diagnoses malformed known chunks and
 * returns QW_STATUS_ERR_FORMAT: for example a bad iCCP compression method or
 * deflate stream, an ICC profile whose declared size or 'acsp' signature is
 * wrong, a zero gAMA value, a wrong chunk length, an sBIT value above the
 * sample depth, a duplicate single-occurrence chunk, a colour chunk placed
 * after PLTE/IDAT, an mDCV without cICP, a malformed text keyword or an eXIf
 * payload without a TIFF header.  A CRC mismatch anywhere is reported by the
 * skeleton validation, so a bad iCCP CRC is never silently accepted.
 *
 * Every validation error zeroes *out_meta (NULL) and releases all internal
 * buffers.  Limits (QwPngMetaLimits) bound chunks, retained raw payload bytes
 * plus decoded text and inflated ICC profile bytes, and the inflated sizes;
 * exceeding a limit returns QW_STATUS_ERR_RESOURCE_LIMIT.
 */
typedef enum QwPngMetaKind {
    QW_PNG_META_UNKNOWN = 0,
    QW_PNG_META_CHRM = 1,
    QW_PNG_META_GAMA = 2,
    QW_PNG_META_ICCP = 3,
    QW_PNG_META_SBIT = 4,
    QW_PNG_META_SRGB = 5,
    QW_PNG_META_CICP = 6,
    QW_PNG_META_MDCV = 7,
    QW_PNG_META_CLLI = 8,
    QW_PNG_META_BKGD = 9,
    QW_PNG_META_HIST = 10,
    QW_PNG_META_PHYS = 11,
    QW_PNG_META_SPLT = 12,
    QW_PNG_META_TEXT = 13,
    QW_PNG_META_ZTXT = 14,
    QW_PNG_META_ITXT = 15,
    QW_PNG_META_EXIF = 16,
    QW_PNG_META_TIME = 17,
    QW_PNG_META_KIND_COUNT = 18
} QwPngMetaKind;

#define QW_PNG_META_BIT(kind) (UINT32_C(1) << (unsigned)(kind))
#define QW_PNG_META_COLOR_MASK                                                \
    (QW_PNG_META_BIT(QW_PNG_META_CHRM) | QW_PNG_META_BIT(QW_PNG_META_GAMA) |  \
     QW_PNG_META_BIT(QW_PNG_META_ICCP) | QW_PNG_META_BIT(QW_PNG_META_SBIT) |  \
     QW_PNG_META_BIT(QW_PNG_META_SRGB) | QW_PNG_META_BIT(QW_PNG_META_CICP))
#define QW_PNG_META_HDR_MASK                                                  \
    (QW_PNG_META_BIT(QW_PNG_META_MDCV) | QW_PNG_META_BIT(QW_PNG_META_CLLI))

/* Flag on QwPngMetaChunk and QwPngText: the text was stored compressed
 * (zTXt, or iTXt with the compression flag set); the decoded text is always
 * exposed uncompressed. */
#define QW_PNG_META_FLAG_COMPRESSED 0x00000001u

#define QW_PNG_META_DEFAULT_MAX_CHUNKS ((size_t)4096u)
#define QW_PNG_META_DEFAULT_MAX_TOTAL_BYTES ((size_t)32u * 1024u * 1024u)
#define QW_PNG_META_DEFAULT_MAX_ICC_PROFILE ((size_t)16u * 1024u * 1024u)
#define QW_PNG_META_DEFAULT_MAX_TEXT_BYTES ((size_t)8u * 1024u * 1024u)

/* Resource bounds for one metadata open.  A zero field selects the default
 * above.  struct_size must be 0 or sizeof(QwPngMetaLimits).  max_total_bytes
 * counts retained raw chunk payload bytes plus decoded text bytes and the
 * inflated ICC profile. */
typedef struct QwPngMetaLimits {
    size_t struct_size;
    size_t max_chunks;
    size_t max_total_bytes;
    size_t max_icc_profile;
    size_t max_text_bytes;      /* per decoded text chunk */
} QwPngMetaLimits;

/* Fills limits with zero fields and struct_size == sizeof(QwPngMetaLimits).
 * NULL is accepted. */
void qwpng_meta_limits_init(QwPngMetaLimits *limits);

/* Opaque, immutable metadata set.  Retained payload pointers are borrowed
 * from the handle and stay valid until qwpng_meta_close(). */
typedef struct QwPngMetadata QwPngMetadata;

QwStatus qwpng_meta_open(const uint8_t *data, size_t size,
                         QwPngMetadata **out_meta);
QwStatus qwpng_meta_open_ex(const uint8_t *data, size_t size,
                            const QwPngMetaLimits *limits,
                            QwPngMetadata **out_meta);
void qwpng_meta_close(QwPngMetadata *meta);

/* Summary of the retained colour configuration.  Raw integer fields keep
 * the exact PNG values (no float rounding): gAMA is gamma * 100000, cHRM
 * entries are chromaticity * 100000 in the order white x,y; red x,y; green
 * x,y; blue x,y, mDCV chromaticities are * 50000 in the order R x,y; G x,y;
 * B x,y; white x,y, and the mDCV/cLLI luminance fields are cd/m^2 * 10000.
 * present_mask has one QW_PNG_META_BIT(kind) bit per retained chunk kind.
 * iccp_name is NUL-terminated and valid only when has_iccp is 1; the profile
 * bytes are obtained with qwpng_meta_icc_profile().  On failure the output is
 * zeroed; a non-zero struct_size other than sizeof(QwPngMetaInfo) is
 * INVALID_ARGUMENT. */
typedef struct QwPngMetaInfo {
    size_t struct_size;
    uint32_t width;
    uint32_t height;
    uint32_t present_mask;
    uint8_t bit_depth;
    uint8_t color_type;
    uint8_t interlace;
    uint8_t has_gama;
    uint8_t has_chrm;
    uint8_t has_srgb;
    uint8_t has_cicp;
    uint8_t has_sbit;
    uint8_t has_iccp;
    uint8_t has_mdcv;
    uint8_t has_clli;
    uint8_t srgb_intent;
    uint8_t sbit[4];            /* PNG channel order; sbit_count valid bytes */
    uint8_t sbit_count;
    uint8_t cicp[4];            /* primaries, transfer, matrix, full range */
    uint8_t reserved8[2];
    uint32_t gama;              /* raw gAMA value */
    uint32_t chrm[8];           /* raw cHRM values */
    uint16_t mdcv[8];           /* raw mDCV chromaticities */
    uint16_t reserved16;
    uint32_t mdcv_max_luminance;
    uint32_t mdcv_min_luminance;
    uint32_t clli_max_cll;
    uint32_t clli_max_fall;
    size_t iccp_profile_size;   /* inflated ICC profile bytes */
    char iccp_name[80];         /* NUL-terminated profile name */
} QwPngMetaInfo;

QwStatus qwpng_meta_info(const QwPngMetadata *meta, QwPngMetaInfo *out_info);

/* One retained ancillary chunk, in file order.  type holds the four ASCII
 * chunk-type bytes and is not NUL-terminated.  payload points at the raw
 * chunk data (borrowed); for text chunks it is the original, possibly
 * compressed payload. */
typedef struct QwPngMetaChunk {
    size_t struct_size;
    uint32_t kind;              /* QwPngMetaKind */
    uint32_t flags;             /* QW_PNG_META_FLAG_COMPRESSED for text */
    char type[4];
    const uint8_t *payload;
    size_t payload_size;
} QwPngMetaChunk;

/* Decoded text of a tEXt/zTXt/iTXt chunk.  All pointers are borrowed from the
 * metadata handle.  keyword, language and translated_keyword are
 * NUL-terminated; language/translated_keyword are NULL for tEXt/zTXt and
 * empty strings are possible for iTXt.  text is NUL-terminated and text_size
 * excludes the terminator. */
typedef struct QwPngText {
    size_t struct_size;
    uint32_t kind;              /* TEXT, ZTXT or ITXT */
    uint32_t compressed;        /* 1 when stored compressed */
    char keyword[80];
    const char *language;
    size_t language_size;
    const char *translated_keyword;
    size_t translated_keyword_size;
    const uint8_t *text;
    size_t text_size;
} QwPngText;

/* Number/copy of retained chunks.  An index >= count is INVALID_ARGUMENT. */
QwStatus qwpng_meta_count(const QwPngMetadata *meta, size_t *out_count);
QwStatus qwpng_meta_chunk(const QwPngMetadata *meta, size_t index,
                          QwPngMetaChunk *out_chunk);

/* Decodes the text of chunk #index (which must be tEXt/zTXt/iTXt; other
 * kinds are INVALID_ARGUMENT).  On failure the output is zeroed. */
QwStatus qwpng_meta_text(const QwPngMetadata *meta, size_t index,
                         QwPngText *out_text);

/* Returns the inflated ICC profile of the retained iCCP chunk (borrowed).
 * *out_profile is set to NULL and *out_size to 0 when no iCCP is retained;
 * the call then returns QW_STATUS_ERR_UNSUPPORTED. */
QwStatus qwpng_meta_icc_profile(const QwPngMetadata *meta,
                                const uint8_t **out_profile,
                                size_t *out_size);

/* Explicit loss accounting.  Removes every retained chunk whose kind bit is
 * set in remove_mask.  Every kind actually removed must also be authorized
 * in allow_loss_mask; otherwise the call returns INVALID_ARGUMENT and the
 * handle is left unchanged (silent stripping of colour/HDR chunks, text or
 * unknown chunks is not possible).  For unknown ancillary chunks the bit is
 * QW_PNG_META_BIT(QW_PNG_META_UNKNOWN).  On success *out_removed receives
 * the bits of kinds that were removed (0 is a no-op) and the summary info is
 * recomputed.  Removal frees the removed payload/text/profile buffers.
 * Bits outside the valid kind range are INVALID_ARGUMENT. */
QwStatus qwpng_meta_remove(QwPngMetadata *meta, uint32_t remove_mask,
                           uint32_t allow_loss_mask, uint32_t *out_removed);

/* Inserts the retained ancillary chunks into an already encoded PNG stream.
 * The target is validated with qwpng_peek_dimensions() (static or APNG);
 * pixel bytes and existing structural chunks are copied unchanged.  Colour
 * and HDR chunks are placed directly after IHDR (before PLTE and IDAT);
 * bKGD/hIST/pHYs/sPLT/text/eXIf/tIME and unknown chunks are placed directly
 * before the first IDAT (hence after PLTE/tRNS).  Chunk payload bytes are
 * preserved byte for byte.  The target must not already contain a retained
 * single-occurrence kind (INVALID_ARGUMENT), and retained sBIT/bKGD/hIST
 * must be compatible with the target IHDR/PLTE (INVALID_ARGUMENT).
 *
 * Safe-to-copy rule: an ancillary chunk whose fourth type byte is uppercase
 * is unsafe to copy after image data may have changed.  Such chunks are
 * copied only when QW_PNG_META_EMBED_COPY_UNSAFE_CHUNKS is set (the caller
 * asserts that retaining them is intentional, for example unchanged pixels
 * or a deliberately preserved colour space).  Without the flag their
 * presence is INVALID_ARGUMENT; remove them with qwpng_meta_remove() and
 * explicit authorization first.  Text, pHYs and eXIf (lowercase fourth byte)
 * are always safe.
 *
 * qwpng_meta_embed_bound() returns the exact output size (png_size plus
 * 12 + payload_size for each retained chunk), or 0 when the arguments/flags
 * are invalid, an unsafe chunk is present without authorization, or the
 * size overflows.  On any embed failure *out_size is 0 and no partial output
 * is promised; capacity is checked before any byte is written. */
#define QW_PNG_META_EMBED_COPY_UNSAFE_CHUNKS 0x00000001u

size_t qwpng_meta_embed_bound(size_t png_size, const QwPngMetadata *meta,
                              uint32_t flags);
QwStatus qwpng_meta_embed(const uint8_t *png, size_t png_size,
                          const QwPngMetadata *meta, uint32_t flags,
                          uint8_t *out, size_t out_capacity, size_t *out_size);

/* ------------------------------------------------------------------------- */
/* Generic static PNG writer                                                 */
/* ------------------------------------------------------------------------- */

/*
 * qwpng_encode() covers every legal colour type / bit-depth combination of
 * ISO/IEC 15948:
 *   - colour type 0 (gray): 1, 2, 4, 8, 16 bits;
 *   - colour type 2 (RGB): 8, 16 bits;
 *   - colour type 3 (indexed): 1, 2, 4, 8 bits;
 *   - colour type 4 (gray+alpha) and 6 (RGBA): 8, 16 bits.
 * It writes either non-interlaced or Adam7 interlaced output, a fixed row
 * filter 0..4 or the adaptive filter selection 5 (per row choose the filter
 * whose filtered bytes have the smallest sum of absolute signed values;
 * ties choose the lowest filter number), one or more IDAT chunks, PLTE and
 * tRNS, and optionally embeds retained metadata (qwpng_meta_embed() rules).
 * The output is deterministic for identical options.
 *
 * Input samples are tight, row-major and top-down:
 *   - bit depth <= 8: options->pixels holds one byte per sample with the
 *     unpacked sample value (palette index for type 3).  pixels_size must
 *     equal width * height * channels, where channels is 1/3/1/2/4 for
 *     colour types 0/2/3/4/6.  Every sample must be <= the sample maximum
 *     (1/3/15/255) and palette indices must be < palette_entries.
 *   - bit depth 16: options->samples holds host-endian uint16_t samples with
 *     samples_count == width * height * channels; pixels/pixels_size are
 *     ignored.
 * The writers pack low bit depths and big-endian 16-bit samples and never
 * reduce precision.
 *
 * Palette (colour type 3 only): options->palette points at palette_entries
 * RGB triplets (1..min(256, 2^bit_depth)); options->palette_alpha points at
 * palette_alpha_count alpha bytes (0..palette_entries) written as tRNS.
 * A palette for another colour type, has_trns for colour type 3/4/6,
 * transparent values above the sample maximum, or palette_alpha_count >
 * palette_entries are INVALID_ARGUMENT.  For colour types 0/2 has_trns=1
 * writes a tRNS chunk with big-endian transparent_gray/transparent_rgb
 * values.  PLTE then tRNS precede IDAT.
 *
 * idat_chunk_size = 0 writes one IDAT.  A non-zero value (at most
 * 0x7FFFFFFF) splits the compressed stream into consecutive IDAT chunks of
 * at most that many payload bytes (the last chunk may be shorter).
 *
 * If options->metadata is non-NULL, the retained chunks are inserted with
 * the same ordering, compatibility and safe-to-copy rules as
 * qwpng_meta_embed(); options->metadata_flags is passed through
 * (QW_PNG_META_EMBED_COPY_UNSAFE_CHUNKS must be set for unsafe-to-copy
 * chunks).  Non-zero metadata_flags without metadata is INVALID_ARGUMENT.
 * The metadata is embedded into a complete base PNG; pixels and IHDR/PLTE/
 * tRNS are not altered.
 *
 * qwpng_encode_bound() returns an upper bound for the output: signature,
 * IHDR, PLTE, tRNS, the worst-case Deflate bound plus 12 bytes of chunk
 * overhead per IDAT (the IDAT count is derived from the worst-case compressed
 * size and idat_chunk_size), IEND and the exact metadata bytes.  It returns 0
 * for invalid options or overflow and reserves no memory.  qwpng_encode()
 * sets *out_size to 0 on every failure and does not promise a partial PNG;
 * capacity is checked before writing.  Errors: INVALID_ARGUMENT (argument,
 * struct_size, geometry, colour/depth, filter/interlace, palette/tRNS,
 * pixel/sample size or sample value), RESOURCE_LIMIT (dimension/pixel/
 * output/chunk-size overflow or too-small capacity), OUT_OF_MEMORY, INTERNAL
 * (unexpected Deflate failure), or the qwpng_meta_embed() errors for an
 * incompatible/failing metadata embed.  ABI stays 2.
 */
#define QW_PNG_FILTER_ADAPTIVE 5u

typedef struct QwPngEncodeOptions {
    size_t struct_size;          /* 0 or sizeof(this struct) */
    uint32_t width;
    uint32_t height;
    uint8_t color_type;          /* 0, 2, 3, 4 or 6 */
    uint8_t bit_depth;           /* legal depth for the colour type */
    uint8_t interlace;           /* 0 none, 1 Adam7 */
    uint8_t filter;              /* 0..4 fixed, 5 adaptive */
    const uint8_t *pixels;       /* bit depth <= 8: unpacked 8-bit samples */
    size_t pixels_size;
    const uint16_t *samples;     /* bit depth 16: host-endian samples */
    size_t samples_count;
    const uint8_t *palette;      /* colour type 3: RGB triplets */
    size_t palette_entries;
    const uint8_t *palette_alpha;/* optional colour type 3 tRNS alpha */
    size_t palette_alpha_count;
    uint8_t has_trns;            /* colour types 0/2 */
    uint8_t reserved8;
    uint16_t transparent_gray;
    uint16_t transparent_rgb[3];
    uint32_t idat_chunk_size;    /* 0 = one IDAT */
    const QwPngMetadata *metadata;
    uint32_t metadata_flags;
    uint32_t reserved;
} QwPngEncodeOptions;

size_t qwpng_encode_bound(const QwPngEncodeOptions *options);
QwStatus qwpng_encode(const QwPngEncodeOptions *options,
                      uint8_t *out, size_t out_capacity, size_t *out_size);

/* ------------------------------------------------------------------------- */
/* Extended APNG writer (all colour depths, palette, Adam7, filters, split   */
/* IDAT/fdAT, optional metadata)                                             */
/* ------------------------------------------------------------------------- */

/*
 * qwpng_apng_encode_ex() is the additive, general APNG writer.  It covers
 * every legal colour type / bit depth combination (gray 1/2/4/8/16, RGB
 * 8/16, indexed 1/2/4/8, gray+alpha and RGBA 8/16), non-interlaced or Adam7
 * frames, fixed row filters 0..4 or adaptive filter 5, PLTE + palette tRNS,
 * gray/RGB tRNS, separate IDAT and fdAT chunk splitting, and optional
 * metadata embedding.  The existing 8/16-bit qwpng_apng_encode()/
 * qwpng_apng_encode16() entry points and their option structs are unchanged.
 *
 * Sample input per frame follows the generic static writer: for bit depth
 * <= 8, pixels points at tight, row-major, top-down unpacked 8-bit samples
 * (palette indices for type 3) with pixels_size == width * height *
 * channels; for bit depth 16, samples points at tight host-endian uint16_t
 * samples with samples_count == width * height * channels.  Values must fit
 * the bit depth and palette indices must be < palette_entries.  Precision is
 * never reduced and the low-bit samples are packed by the writer.
 *
 * Layout and policy:
 *  - Canvas/APNG ceilings match the existing writers: dimensions <=
 *    QW_PNG_APNG_MAX_DIMENSION, canvas pixels <= QW_PNG_APNG_MAX_PIXELS,
 *    canvas bytes (pixels * 4) <= QW_PNG_APNG_MAX_BYTES, frame_count
 *    1..QW_PNG_APNG_MAX_FRAMES, sum of frame pixels <=
 *    QW_PNG_APNG_MAX_TOTAL_FRAME_PIXELS.  Each frame must lie inside the
 *    canvas; dispose_op 0..2, blend_op 0..1.
 *  - default_image_in_animation=1: frames[0] must cover the full canvas at
 *    (0,0) and supplies the IDAT default image; the remaining frames use
 *    fdAT.  default_image_in_animation=0: default_pixels/default_samples
 *    supplies the full-canvas IDAT image and every frames[] entry is an
 *    fdAT animation frame.  The IDAT stream is written before the first
 *    fcTL in that mode.
 *  - All frames share colour type, bit depth, palette/tRNS and interlace
 *    (the canvas IHDR values).  Frame PNG dimensions are the fcTL geometry.
 *  - max_idat_payload / max_fdat_payload: 0 writes one chunk; a non-zero
 *    value splits the compressed stream into consecutive IDAT / fdAT chunks
 *    of at most that many compressed bytes (the last may be shorter).
 *    max_idat_payload is at most 0x7FFFFFFF; max_fdat_payload is at most
 *    QW_PNG_APNG_MAX_FDAT_PAYLOAD (4 sequence bytes are added per fdAT).
 *    Sequence numbers are shared by fcTL/fdAT in file order.
 *  - metadata non-NULL embeds the retained qwpng_meta_* chunks with the
 *    qwpng_meta_embed() ordering/compatibility/safe-to-copy rules and
 *    metadata_flags (unsafe-to-copy chunks require
 *    QW_PNG_META_EMBED_COPY_UNSAFE_CHUNKS).  metadata_flags without
 *    metadata is INVALID_ARGUMENT.
 *
 * qwpng_apng_encode_ex_bound() returns an upper bound (IHDR/acTL/PLTE/tRNS/
 * fcTL/IEND overhead, worst-case Deflate for every image, chunk overhead for
 * the derived IDAT/fdAT chunk counts and exact metadata bytes), or 0 for
 * invalid options/overflow.  qwpng_apng_encode_ex() is deterministic; on any
 * failure *out_size is 0 and no partial APNG is promised; capacity is checked
 * before writing.  Errors: INVALID_ARGUMENT (arguments/struct_size/geometry/
 * colour/palette/tRNS/sample sizes/sample values/sequence policy/flags),
 * RESOURCE_LIMIT (APNG ceilings, chunk-size or bound overflow, too-small
 * capacity), OUT_OF_MEMORY, INTERNAL (unexpected Deflate/write failure) or
 * the qwpng_meta_embed() error for an incompatible/failing metadata embed.
 * ABI stays 2.
 */
typedef struct QwPngApngEncodeFrameEx {
    uint32_t width;
    uint32_t height;
    uint32_t x_offset;
    uint32_t y_offset;
    uint16_t delay_num;
    uint16_t delay_den;
    uint8_t dispose_op;
    uint8_t blend_op;
    uint8_t reserved8[2];
    const uint8_t *pixels;       /* depth <= 8: unpacked samples */
    size_t pixels_size;          /* width * height * channels */
    const uint16_t *samples;     /* depth 16: host-endian samples */
    size_t samples_count;        /* width * height * channels */
} QwPngApngEncodeFrameEx;

typedef struct QwPngApngEncodeOptionsEx {
    size_t struct_size;          /* 0 or sizeof(this struct) */
    uint32_t width;
    uint32_t height;
    uint32_t loop_count;
    uint8_t color_type;          /* 0, 2, 3, 4 or 6 */
    uint8_t bit_depth;           /* legal depth for the colour type */
    uint8_t interlace;           /* 0 none, 1 Adam7 */
    uint8_t filter;              /* 0..4 fixed, 5 adaptive */
    uint8_t default_image_in_animation;
    uint8_t reserved8[3];
    const uint8_t *default_pixels;
    size_t default_pixels_size;
    const uint16_t *default_samples;
    size_t default_samples_count;
    const QwPngApngEncodeFrameEx *frames;
    size_t frame_count;          /* 1..QW_PNG_APNG_MAX_FRAMES */
    const uint8_t *palette;
    size_t palette_entries;
    const uint8_t *palette_alpha;
    size_t palette_alpha_count;
    uint8_t has_transparency;    /* colour types 0/2 */
    uint8_t reserved8_2;
    uint16_t transparent_gray;
    uint16_t transparent_rgb[3];
    uint32_t max_idat_payload;   /* 0 = one IDAT */
    uint32_t max_fdat_payload;   /* 0 = one fdAT per frame */
    const QwPngMetadata *metadata;
    uint32_t metadata_flags;
    uint32_t reserved;
} QwPngApngEncodeOptionsEx;

size_t qwpng_apng_encode_ex_bound(const QwPngApngEncodeOptionsEx *options);
QwStatus qwpng_apng_encode_ex(const QwPngApngEncodeOptionsEx *options,
                              uint8_t *out, size_t out_capacity,
                              size_t *out_size);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PNG_H */
