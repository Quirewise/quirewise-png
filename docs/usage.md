# Using quirewise-png

## Add it to a CMake project

```cmake
find_package(QuirewisePng 0.10 CONFIG REQUIRED)
target_link_libraries(my_tool PRIVATE Quirewise::Png)
```

`Quirewise::Png` carries `Quirewise::Deflate` and `Quirewise::Types`
transitively, so linking PNG is enough once all three packages are installed
(or their source directories are passed in).

## Decode (alpha preserved)

```c
#include "quirewise/png/png.h"

QwPngImage image;
QwStatus status = qwpng_decode(data, size, &image);
if (status != QW_STATUS_OK) {
    return 0;               /* negative QwStatus; see png.h for codes */
}
/* image.format is GRAY8, RGB24 or RGBA32; pixels are 8-bit, row-major,
 * top-down, stride == width * channels. RGBA32 is straight alpha. */
qwpng_image_release(&image);
```

`qwpng_decode_rgb8(data, size, &pixels, &width, &height)` remains available as
a convenience for opaque images: it returns a malloc-owned RGB24 buffer
released with `qwpng_free()` and replicates gray to R=G=B. Alpha-bearing inputs
are rejected with `QW_STATUS_ERR_UNSUPPORTED`; this path never composites
transparency onto a background.

`qwpng_decode_ex()` accepts `QwPngDecodeLimits`:
`qwpng_decode_limits_init(&limits)` fills defaults (zero fields also select
defaults). The effective defaults are 32768 per dimension, 20,000,000 pixels,
80,000,000 decoded bytes and `2 * max_decoded_bytes + 65536` inflated bytes.
Exceeding a limit reports `QW_STATUS_ERR_RESOURCE_LIMIT`.

## Encode

```c
size_t bound = qwpng_rgba8_bound(width, height);   /* 0 for invalid size */
uint8_t *out = malloc(bound);
size_t out_size = 0;
if (qwpng_encode_rgba8(rgba, width, height, out, bound, &out_size) != QW_STATUS_OK) {
    /* out_size is reset to 0; out is caller-owned */
}
```

Available encoders: `qwpng_encode_gray8` (colour type 0),
`qwpng_encode_gray_alpha8` (type 4), `qwpng_encode_rgb8` (type 2) and
`qwpng_encode_rgba8` (type 6, straight alpha). The encoder writes one IDAT
chunk with filter type 0 rows, 8-bit samples and no interlace. Rows are packed
(width * channels bytes per row, no padding). The caller owns the output buffer;
the library only writes into `out[0..out_capacity)`.

## Native 16-bit samples

The 8-bit decoder rounds 16-bit samples; use the separate native API when
original precision matters:

```c
QwPngImage16 image;
if (qwpng_decode16(data, size, &image) == QW_STATUS_OK) {
    /* host-endian uint16_t samples, tight row-major */
    qwpng_image16_release(&image);
}
```

- `qwpng_decode16()`/`_ex()` accept only 16-bit PNGs (colour types
  0/2/4/6).  Non-16-bit input returns `QW_STATUS_ERR_UNSUPPORTED`; it is
  never silently reduced.  Output formats are `GRAY16`, `GRAY_ALPHA32`,
  `RGB48` and `RGBA64`; `count` is the number of `uint16_t` samples and
  `stride` is samples per row.
- Multiple IDAT chunks and Adam7 are supported.  16-bit gray/RGB tRNS is
  promoted to `RGBA64` with alpha 0/65535.  Decode limits apply to native
  output bytes (`count * sizeof(uint16_t)`).
- `qwpng_encode_gray16`, `qwpng_encode_gray_alpha16`,
  `qwpng_encode_rgb16` and `qwpng_encode_rgba16` take host-endian `uint16_t`
  samples and write big-endian PNG samples, filter 0, one IDAT,
  non-interlaced.  Their `*_bound` functions return the output capacity.
  The base writers do not emit tRNS or ancillary chunks; exact sample
  round-trips are preserved.
- Optional tRNS output for gray/RGB is available through
  `qwpng_encode_gray8_trns`/`qwpng_encode_rgb8_trns` and
  `qwpng_encode_gray16_trns`/`qwpng_encode_rgb16_trns` (with matching
  `*_trns_bound` functions).  tRNS is written before IDAT; 8-bit transparent
  values must be <=255 and 16-bit values are written big-endian.  Decoding a
  matching gray/RGB sample yields alpha 0 and other samples alpha max
  (`RGBA32`/`RGBA64`).

## APNG chunk parsing and frame control

`qwpng_decode()` remains a static PNG decoder and returns only the APNG
default image.  The additive APNG API owns APNG chunk validation and
per-frame PNG assembly:

```c
QwPngApng *apng = NULL;
if (qwpng_apng_open(data, size, &apng) == QW_STATUS_OK) {
    QwPngApngInfo info;
    QwPngApngFrameInfo frame;
    uint8_t *frame_png = NULL;
    size_t frame_png_size = 0u;
    info.struct_size = sizeof(info);
    frame.struct_size = sizeof(frame);
    qwpng_apng_info(apng, &info);
    qwpng_apng_frame_info(apng, 0u, &frame);
    qwpng_apng_frame_png(apng, 0u, &frame_png, &frame_png_size);
    /* qwpng_decode(frame_png, frame_png_size, &image), then qwpng_free */
    qwpng_apng_close(apng);
}
```

- `qwpng_apng_open()` borrows the input buffer until close, validates the
  complete static PNG skeleton (via `qwpng_peek_dimensions`) and then
  validates `acTL`/`fcTL`/`fdAT` sequence numbers, frame counts, geometry,
  timing, blend/dispose and default-image participation.  A valid static PNG
  without `acTL` returns `QW_STATUS_ERR_UNSUPPORTED`.
- `qwpng_apng_info()` reports canvas geometry, bit depth/colour type,
  interlace, acTL frame/loop counts and palette/transparency presence.
- `qwpng_apng_frame_info()` reports the frame rectangle, offsets, raw delay
  numerator/denominator, blend/dispose values, whether frame 0 uses IDAT,
  and the compressed data size/chunk count.
- `qwpng_apng_timing()` reports `delay_num * 1000 / delay_den` milliseconds
  (denominator 0 means 100) and the acTL `num_plays` loop count.
- `qwpng_apng_frame_png()` assembles a standalone PNG for one frame: frame
  dimensions with the original bit depth/colour type/interlace, original
  PLTE/tRNS, all IDAT/fdAT payloads as one IDAT, and IEND.  It does not
  composite or crop the frame; decode it with `qwpng_decode()` and release
  the returned buffer with `qwpng_free()`.
- `qwpng_apng_probe()` is only a cheap acTL-before-IDAT predicate; it does
  not validate CRCs or the APNG structure.

The APNG parser API is additive (ABI stays 2).  Image retains sequence
scheduling and canvas composition; APNG composition is not implemented in
this package.

## APNG writer

`qwpng_apng_encode()` writes an APNG for 8-bit gray, gray+alpha, RGB or RGBA
frames (colour types 0/4/2/6), non-interlaced with filter 0.  It writes one
IDAT for the default image and one fdAT per animation frame:

```c
QwPngApngEncodeFrame frames[2];
QwPngApngEncodeOptions options;
/* fill frames and options (canvas size, loop_count, color_type, bit_depth=8,
 * default_image_in_animation, frames, frame_count) */
size_t bound = qwpng_apng_encode_bound(&options);
uint8_t *out = malloc(bound);
size_t out_size = 0;
if (qwpng_apng_encode(&options, out, bound, &out_size) != QW_STATUS_OK) {
    /* out_size is 0; out is caller-owned */
}
```

- `default_image_in_animation=1`: `frames[0]` must cover the full canvas at
  (0,0) and supplies the IDAT default image; `default_pixels` is ignored.
  The remaining frames use fdAT.
- `default_image_in_animation=0`: `default_pixels` supplies the full-canvas
  IDAT image and every `frames[]` entry is an fdAT frame.
- `frame_count` becomes acTL `num_frames`, `loop_count` becomes `num_plays`
  (0 = infinite), and each frame's delay/dispose/blend are written verbatim
  to fcTL.  The writer is deterministic and rejects invalid geometry/pixel
  sizes, palette/Adam7 requests and the APNG ceilings.  It writes an optional
  gray/RGB tRNS chunk when `has_transparency=1`; no other ancillary chunks
  are written.

`qwpng_apng_encode16()`/`qwpng_apng_encode16_bound()` are the native 16-bit
APNG writer.  They use `QwPngApngEncode16Frame`/`QwPngApngEncode16Options`
with host-endian `uint16_t` samples, write IHDR bit depth 16 and big-endian
PNG sample bytes, and support the same default-image participation, loop,
  timing, dispose/blend and colour types 0/4/2/6.  They support optional
  gray/RGB tRNS through the same `has_transparency` fields; palette, Adam7
  and other ancillary chunks are not written.  Exact 16-bit samples are
  preserved.

Both writers accept `has_transparency` (colour types 0/2 only),
`transparent_gray` and `transparent_rgb[3]`; when set, a tRNS chunk is
written before IDAT.  The 8-bit writer requires transparent values <=255;
16-bit values are written big-endian.

Both writers accept `options.max_fdat_payload`: 0 means one fdAT per
animation frame; a non-zero value (at most `QW_PNG_APNG_MAX_FDAT_PAYLOAD`)
splits each frame's compressed payload across consecutive fdAT chunks with
incrementing sequence numbers.  The IDAT default image is not split.  Zero
canvas dimensions return `INVALID_ARGUMENT`; APNG ceiling violations return
`RESOURCE_LIMIT`.

## Extended APNG writer (palette, Adam7, filters, split IDAT/fdAT, metadata)

`qwpng_apng_encode_ex()` is the additive general APNG writer; the existing
`qwpng_apng_encode()`/`qwpng_apng_encode16()` APIs and option structs are
unchanged.

```c
QwPngApngEncodeFrameEx frames[2];
QwPngApngEncodeOptionsEx o;
memset(&o, 0, sizeof(o));
o.struct_size = sizeof(o);
o.width = canvas_w; o.height = canvas_h; o.loop_count = 0;
o.color_type = 3; o.bit_depth = 4;      /* all legal combinations */
o.interlace = 1;                        /* Adam7 */
o.filter = QW_PNG_FILTER_ADAPTIVE;       /* or fixed 0..4 */
o.default_image_in_animation = 0;        /* default IDAT image not animated */
o.default_pixels = default_indices; o.default_pixels_size = canvas_w * canvas_h;
o.frames = frames; o.frame_count = 2;    /* width/height/offsets/delay/dispose/blend */
o.palette = rgb_triplets; o.palette_entries = 13;
o.palette_alpha = alpha; o.palette_alpha_count = 10; /* optional tRNS */
o.max_idat_payload = 4096;               /* 0 = one IDAT (also split fdAT) */
o.max_fdat_payload = 4096;
o.metadata = meta;                       /* optional qwpng_meta_* set */
o.metadata_flags = QW_PNG_META_EMBED_COPY_UNSAFE_CHUNKS;
size_t bound = qwpng_apng_encode_ex_bound(&o);
uint8_t *out = malloc(bound);
size_t size = 0;
if (qwpng_apng_encode_ex(&o, out, bound, &size) != QW_STATUS_OK) { /* ... */ }
```

- Colour types/depths: gray 1/2/4/8/16, RGB 8/16, indexed 1/2/4/8,
  gray+alpha and RGBA 8/16.  Frame input is unpacked 8-bit samples for bit
  depth <= 8 (`pixels`/`pixels_size`) or host-endian `uint16_t` for 16-bit
  (`samples`/`samples_count`); values must fit the depth and palette indices
  must be < `palette_entries`.  Precision is never reduced.
- Canvas/APNG ceilings match the existing writers (dimensions, canvas pixels
  and bytes, 1..4096 frames, total frame pixels); each frame must lie inside
  the canvas; dispose 0..2 and blend 0..1.  With
  `default_image_in_animation=1`, frames[0] must cover the full canvas and
  supplies the IDAT image; otherwise `default_pixels`/`default_samples`
  supplies the full-canvas IDAT image (written before the first fcTL) and
  every frame uses fdAT.
- `interlace` (0/1, Adam7) and `filter` (0..4 fixed, 5 adaptive) apply to
  every frame's scanlines.  `max_idat_payload` (<= 0x7FFFFFFF) and
  `max_fdat_payload` (<= `QW_PNG_APNG_MAX_FDAT_PAYLOAD`) split the compressed
  streams into consecutive IDAT/fdAT chunks of at most that many compressed
  bytes; fcTL/fdAT sequence numbers are shared in file order.
- `metadata` embeds retained `qwpng_meta_*` chunks with the
  `qwpng_meta_embed()` rules/order and safe-to-copy authorisation; the bound
  includes the exact metadata bytes.  `metadata_flags` without metadata is
  invalid.
- `qwpng_apng_encode_ex_bound()` is an upper bound or 0 for invalid
  options/overflow.  Output is deterministic; failure sets `*out_size = 0`
  and writes no partial output; capacity is checked before writing.

## Ancillary metadata, colour configuration and loss authorisation

`qwpng_decode()` still treats colour and metadata chunks as CRC-checked,
skipped ancillary data (the M7 LIMITED colour contract).  `qwpng_meta_*` is
the strict, additive metadata path; it never changes pixel bytes or sample
precision.

```c
QwPngMetadata *meta = NULL;
if (qwpng_meta_open(data, size, &meta) == QW_STATUS_OK) {
    QwPngMetaInfo info;
    QwPngMetaChunk chunk;
    QwPngText text;
    const uint8_t *icc = NULL;
    size_t icc_size = 0u;
    size_t count = 0u;
    uint32_t removed = 0u;

    memset(&info, 0, sizeof(info));
    qwpng_meta_info(meta, &info);            /* exact raw colour/HDR values */
    qwpng_meta_count(meta, &count);
    memset(&chunk, 0, sizeof(chunk));
    qwpng_meta_chunk(meta, 0u, &chunk);      /* kind, type, raw payload */
    qwpng_meta_icc_profile(meta, &icc, &icc_size);

    /* Removal needs explicit per-kind loss authorisation. */
    qwpng_meta_remove(meta,
                      QW_PNG_META_BIT(QW_PNG_META_UNKNOWN),
                      QW_PNG_META_BIT(QW_PNG_META_UNKNOWN), &removed);
    qwpng_meta_close(meta);
}
```

- `qwpng_meta_open()` (or `_open_ex()` with `QwPngMetaLimits`) first requires
  the normal static skeleton validation, then validates the known chunks:
  `cHRM`, `gAMA`, `iCCP`, `sBIT`, `sRGB`, `cICP`, `mDCV`, `cLLI`, `bKGD`,
  `hIST`, `pHYs`, `sPLT`, `tEXt`, `zTXt`, `iTXt`, `eXIf`, `tIME` and unknown
  ancillary chunks.  APNG structural chunks (acTL/fcTL/fdAT) and
  PLTE/tRNS/IDAT/IEND are not metadata.
- Malformed known chunks are diagnosed as `QW_STATUS_ERR_FORMAT`: for example
  a bad iCCP compression method, deflate stream, ICC declared size or `acsp`
  signature; zero gAMA; wrong lengths; sBIT values outside 1..depth (or 1..8
  for indexed); sRGB intent >3; cICP full-range flag >1; mDCV without cICP;
  duplicate single-occurrence chunks; colour chunks after PLTE/IDAT;
  bKGD/hIST/pHYs/sPLT after IDAT; bKGD/hIST without PLTE; invalid bKGD index;
  malformed text keyword/zTXt method/iTXt flag; bad eXIf TIFF header; invalid
  tIME ranges; pHYs unit >1; malformed sPLT entries.  A bad iCCP CRC is
  rejected by the skeleton validation, so it is never silently accepted.
  Limits (chunks, raw+decoded bytes, ICC profile, per-text size) return
  `QW_STATUS_ERR_RESOURCE_LIMIT`; all failures leave `*out_meta = NULL`.
- `qwpng_meta_info()` reports geometry plus raw integer values: `gAMA` *
  100000, `cHRM` chromaticities * 100000 (white, red, green, blue),
  `sBIT` in PNG channel order, `cICP` four code points, `mDCV`
  chromaticities * 50000 and luminance * 10000, `cLLI` MaxCLL/MaxFALL *
  10000, the iCCP profile name and inflated profile size.  No colour
  transform, gamma correction, Table 1 precedence or HDR tone mapping is
  applied by this package.
- `qwpng_meta_text()` decodes tEXt, zTXt and iTXt text (inflating zTXt and
  compressed iTXt within the text budget), exposes the keyword, iTXt
  language tag and translated keyword, and reports whether the stored form
  was compressed.
- `qwpng_meta_remove()` removes all chunks of the requested kinds.  Any kind
  actually removed must also be set in `allow_loss_mask`; otherwise the call
  returns `QW_STATUS_ERR_INVALID_ARGUMENT` and changes nothing.  Colour/HDR
  chunks, text and unknown ancillary chunks therefore cannot be dropped
  silently.  *out_removed reports the kinds removed and the summary is
  recomputed; the inflated ICC profile is freed when iCCP is removed.
- `qwpng_meta_embed()` writes the retained chunks into an already encoded PNG
  (static or APNG target validated with `qwpng_peek_dimensions()`):
  colour/HDR/unknown chunks directly after IHDR (before PLTE and IDAT);
  bKGD/hIST/pHYs/sPLT/text/eXIf/tIME directly before the first IDAT (after
  PLTE/tRNS).  Pixel bytes and structural chunks are copied unchanged, so
  native 16-bit samples keep their exact values.  Retained payloads are
  copied byte for byte.  A target that already contains the same
  single-occurrence kind is rejected, as are incompatible sBIT/bKGD/hIST
  values for the target IHDR/PLTE.  The bound is exact and capacity is
  checked before writing (`INVALID_ARGUMENT` for incompatibility,
  `RESOURCE_LIMIT` for capacity).
- Safe-to-copy rule: chunks whose fourth type byte is uppercase are unsafe to
  copy after image data may have changed.  They are inserted only when
  `QW_PNG_META_EMBED_COPY_UNSAFE_CHUNKS` is set; without the flag their
  presence is `INVALID_ARGUMENT`.  Remove them with an authorised
  `qwpng_meta_remove()` first.  tEXt/zTXt/iTXt, pHYs and eXIf (lowercase
  fourth byte) are always safe.

## Generic static encoder (palette, Adam7, filters, multi-IDAT, metadata)

`qwpng_encode()` / `qwpng_encode_bound()` cover every legal colour type and
bit depth with the optional PNG features, in one additive entry point (the
older `qwpng_encode_*8`/`*16`/`*_trns` writers are unchanged):

```c
QwPngEncodeOptions o;
size_t bound, size = 0;
memset(&o, 0, sizeof(o));
o.struct_size = sizeof(o);
o.width = width; o.height = height;
o.color_type = 3; o.bit_depth = 4;       /* indexed 4-bit */
o.interlace = 1;                         /* Adam7 */
o.filter = QW_PNG_FILTER_ADAPTIVE;        /* or a fixed 0..4 */
o.pixels = unpacked_indices;             /* one byte per sample */
o.pixels_size = width * height;
o.palette = rgb_triplets; o.palette_entries = 13;
o.palette_alpha = alpha; o.palette_alpha_count = 10; /* optional tRNS */
o.idat_chunk_size = 4096;                 /* 0 = one IDAT */
o.metadata = meta;                        /* optional, from qwpng_meta_open */
o.metadata_flags = QW_PNG_META_EMBED_COPY_UNSAFE_CHUNKS;
bound = qwpng_encode_bound(&o);
uint8_t *out = malloc(bound);
if (qwpng_encode(&o, out, bound, &size) != QW_STATUS_OK) { /* ... */ }
```

- Legal combinations: colour type 0 (gray) with 1/2/4/8/16 bits; type 2
  (RGB) 8/16; type 3 (indexed) 1/2/4/8; type 4 (gray+alpha) and 6 (RGBA)
  8/16.  Bit depth 16 input is host-endian `uint16_t` (`samples`,
  `samples_count`); bit depth <= 8 input is one unpacked byte per sample
  (`pixels`, `pixels_size`).  Samples above the bit-depth maximum and
  palette indices outside PLTE are `INVALID_ARGUMENT`.  Precision is never
  reduced.
- Interlace: 0 (none) or 1 (Adam7), including 16-bit Adam7.  Filter: fixed
  0..4, or 5 (`QW_PNG_FILTER_ADAPTIVE`) choosing per row the filter with the
  smallest sum of absolute signed filtered bytes (ties: lowest filter number).
- Palette: `palette` (RGB triplets, 1..min(256, 2^bit_depth) entries),
  optional `palette_alpha`/`palette_alpha_count` written as tRNS.  For gray
  and RGB, `has_trns` with `transparent_gray`/`transparent_rgb` writes tRNS
  (values must fit the sample maximum).  tRNS is rejected for colour types
  3 (use palette_alpha), 4 and 6.
- `idat_chunk_size`: 0 writes one IDAT; a non-zero value (<= 0x7FFFFFFF)
  splits the compressed stream into consecutive IDAT chunks of at most that
  payload size.
- Metadata: when `metadata` is non-NULL the retained `qwpng_meta_*` chunks
  are embedded exactly as `qwpng_meta_embed()` does (ordering, target
  compatibility, safe-to-copy authorization via `metadata_flags`).  The
  image is encoded first and the attributes are inserted without touching
  pixels or sample precision.
- `qwpng_encode_bound()` is an upper bound (worst-case Deflate plus chunk
  overhead for the derived IDAT count and the exact metadata bytes) or 0 for
  invalid options/overflow.  `qwpng_encode()` is deterministic, sets
  `*out_size = 0` on failure, checks capacity before writing and promises no
  partial PNG.  Errors follow the same `QwStatus` convention.

## APNG frame-level streaming

`qwpng_apng_frame_stream_*` decodes one selected animation frame as a
standalone image through the positional streaming engine.  It does not
composite, blend, dispose or schedule frames: each frame is returned at its
own fcTL rectangle geometry with the canvas bit depth/colour type/interlace
and original PLTE/tRNS.  Use `qwpng_apng_frame_info()`/`qwpng_apng_timing()`
and Image's compositor for canvas composition.

```c
QwPngApngFrameStream *fs = NULL;
QwPngStreamOptions o;
memset(&o, 0, sizeof(o));
o.struct_size = sizeof(o);
o.x = 0; o.y = 0; o.width = frame_w; o.height = frame_h;
o.out_width = frame_w; o.out_height = frame_h; o.sampling = 1;
o.cancel = my_cancel; o.cancel_user = my_ctx;   /* optional */
o.max_output_bytes = budget;                    /* 0 = no cap */
o.max_working_bytes = work_budget;              /* 0 = no cap */
if (qwpng_apng_frame_stream_create(apng_data, apng_size, frame_index, &fs)
        == QW_STATUS_OK) {
    QwPngStreamStats stats;
    if (qwpng_apng_frame_stream_decode(fs, &o, rgba, sizeof_rgba, &stats)
            == QW_STATUS_OK) {
        /* straight RGBA8 at frame geometry; retry after CANCELLED is allowed */
    }
    qwpng_apng_frame_stream_close(fs);
}
```

- `create` validates the whole APNG with the same strict parser as
  `qwpng_apng_open()` (static skeleton, CRC, acTL/fcTL/fdAT sequence numbers,
  frame counts, geometry, timing, blend/dispose, default-image participation,
  ceilings), then assembles only the selected frame's standalone PNG
  (compressed bytes only; no decoded frame is materialised).  The input
  buffer is borrowed until close.  A valid static PNG without acTL returns
  `UNSUPPORTED`; `frame_index >= num_frames` is `INVALID_ARGUMENT`; malformed
  APNG or fdAT data is `FORMAT`; ceilings are `RESOURCE_LIMIT`.
- Supported modes: frame 0 from IDAT when the default image participates,
  frames from fdAT when the default image does not participate, and frames
  split across multiple fdAT chunks.  Frame `info`/`timing` match
  `qwpng_apng_frame_info()`/`qwpng_apng_timing()` (delay denominator 0 means
  100; loop count from acTL).
- `decode` uses the region/sampling/cancel/budget fields of
  `QwPngStreamOptions` exactly like `qwpng_stream_session_decode()`:
  `read_at`, `user` and `total_size` are ignored and replaced by the
  stream's internal frame reader; `struct_size` must be
  `sizeof(QwPngStreamOptions)`, `flags`/`reserved` must be 0, output size must
  equal `out_width*out_height*4`, coordinates must be inside the frame.
  Output is straight RGBA8 (16-bit rounded to 8 bits).  Budgets are checked
  before allocation/read, cancellation may interrupt reads/inflate/filter/
  sampling, a failed call promises no partial result, and the same stream
  can be retried after `CANCELLED` or a transient failure.  Stats are zeroed
  on every call (struct_size set) and filled on success; source dimensions
  are the frame's own.
- `qwpng_apng_decode_frame_region()` is create + decode + close in one call.
  It is ABI-additive (ABI stays 2); the existing static streaming session
  continues to stream the default image of an APNG source.

## Interlace and colour handling on decode

- Adam7 passes are de-interlaced before filtering.
- Palette images are expanded through PLTE/tRNS; a palette index outside PLTE
  is rejected.
- 1/2/4-bit gray samples are expanded to 8-bit with exact scaling.
- 16-bit samples are reduced to 8-bit by rounding to nearest.
- Gray/RGB/indexed inputs carrying tRNS, gray+alpha inputs and RGBA inputs
  decode to straight RGBA32; alpha is never composited to white.
- A CRC mismatch on any chunk rejects the image with `QW_STATUS_ERR_FORMAT`.
- IHDR must be first; PLTE/tRNS must precede IDAT; IDAT chunks must be
  consecutive; IEND must be last and no trailing bytes are accepted.
- Unknown critical chunks and unsupported compression/filter/interlace methods
  return `QW_STATUS_ERR_UNSUPPORTED`.
- Unknown ancillary chunks (including APNG `acTL`/`fcTL`/`fdAT`) are skipped
  after CRC validation; only the static PNG image is decoded.

## Extension roadmap / 鍚庣画鎵╁睍娓呭崟

The following PNG Third Edition / standard features are **not supported yet**
(see the README table for standard sections, priority and ownership):

- APNG composition: chunk parsing, frame control, per-frame PNG assembly and
  non-interlaced 8-bit/native-16-bit writers are in `qwpng_apng_*`; canvas
  composition remains Image work.  The writers support optional gray/RGB
  tRNS but not palette/Adam7 or other ancillary chunks.  The static decoder
  still returns only the default image.
- Colour-space/HDR chunks (`cHRM`, `gAMA`, `iCCP`, `sBIT`, `sRGB`, `cICP`,
  `mDCV`, `cLLI`): strict parsing, retention, re-embedding and revised
  colour configuration are available through `qwpng_meta_*`; applying a
  colour transform / gamma / ICC or HDR tone mapping to pixels is still not
  implemented.
- Metadata chunks (`tEXt`, `zTXt`, `iTXt`, `bKGD`, `hIST`, `pHYs`, `sPLT`,
  `eXIf`, `tIME`): parsed, validated, retained, removable with authorisation
  and re-embeddable through `qwpng_meta_*`; Exif IFD parsing is not
  implemented.
- Ancillary chunk ordering constraints beyond critical/PLTE/tRNS ordering are
  checked by `qwpng_meta_open()` only; the tolerant decode/stream paths still
  skip known ancillary chunks.
- Native 16-bit API is available for gray/GA/RGB/RGBA static PNG (see above);
  the older 8-bit API still rounds.  16-bit Adam7/palette encoding remains
  unsupported; optional 16-bit gray/RGB tRNS output and 16-bit APNG writing
  are available.
- The generic static writer (`qwpng_encode`) covers palette, all legal
  colour type/bit-depth combinations, 16-bit Adam7, filter selection,
  multiple IDAT, tRNS and metadata embedding; the older convenience writers
  stay simple (filter 0, one IDAT, non-interlaced).  APNG writers still do
  not support palette/Adam7/filter selection/multi-IDAT.
- Streaming/incremental decode and per-chunk diagnostics.

Unsupported features must not be counted as supported; see the README
"Extension roadmap" table for the full list and priorities.

## Positional streaming decode with a reusable index (M7)

The streaming API is append-only on top of the existing codec (ABI stays
**2**; the new options/stats/session declarations are M7 additions and are
not part of any released ABI).  It decodes straight RGBA8 regions from a
reader without materialising the compressed stream or a decoded frame:

- `qwpng_stream_probe()` parses only the header/pre-IDAT structure into a
  caller struct using a stack buffer (no allocation, no pixel decode) and
  reports geometry, channels, interlace and animated flags plus cost bounds.
- `qwpng_stream_session_create()` owns the parsed header/palette, a 1 MiB
  read-ahead buffer (capped at 256 KiB while opening), the IDAT chunk extent index and a bounded checkpoint
  list.  It supports non-interlaced and Adam7 interlaced PNG sources.  For an
  animated APNG source it streams only the **default image** carried by IDAT
  (`qwpng_stream_probe()` reports `animated=1`); `acTL` before IDAT is
  accepted and post-IDAT `fcTL`/`fdAT` chunks are CRC-checked and skipped.
  Animation frames are not assembled, composited or streamed here: callers
  needing frames use `qwpng_apng_*` and the whole-buffer frame path or their
  own compositor.  Cancellation, retry, budgets and the cost contract apply
  identically to the animated default-image path.
- `qwpng_stream_session_decode()` decodes one region using that session.
  `qwpng_decode_region_stream()` is the stateless convenience wrapper
  (create + decode + close).  Options carry the window, output size,
  sampling, rational scale fields, cancel callback and `max_output_bytes` /
  `max_working_bytes` caps; both caps are checked before the corresponding
  allocation.
- `qwpng_stream_session_plan()` returns non-mutating cold/warm source-row
  estimates for Image's stream plan.  `qwpng_stream_session_index_bytes()`
  reports the resident index bytes.  For Adam7 both estimates are all pass
  rows (cold == warm) because every request scans the complete pass stream.

Coordinates and sampling (identical to Image's plan and the JPEG/TIFF
package streams):

- sampling 0/1: output pixel `(ox,oy)` reads
  `x + floor((2*ox+1)*width/(2*out_width))`, likewise y, clamped to the
  window's last pixel.  Ties are resolved by this integer formula: an exact
  tie always rounds up (towards +infinity), not to the nearest even or to
  Pillow's floating-point NEAREST result.
- sampling 2: `x = y = 0`; scaled width/height are
  `max(1, round(source * scale_num / scale_den))` (round-half-up);
  output pixel `ox` maps to `scaled = origin_x + ox`; out-of-range scaled
  coordinates leave the (pre-zeroed) output pixel transparent black
  `(0,0,0,0)`; otherwise, for the x axis, `sx = min(W-1,
  floor((2*scaled_x+1)*W / (2*scaled_w)))` and likewise for y with `H`
  and `scaled_h`.  The denominators are the **rounded** scaled content
  dimensions (`scaled_w`/`scaled_h`), not the unrounded scale ratio;
  the two differ when `W*scale_num/scale_den` is not integral (for example
  18000x10000 at 8/75 gives scaled_h=1067).  This is the frozen M7 fit
  mapping (D/corpus v2 integer-formula reference).

Reads, index and cost:

- Opening reads only the header path up to the first IDAT chunk (static
  PNG: no IDAT payload/chunk headers beyond the first; animated detection
  still scans to IEND).  Read-ahead coalesces chunk headers, CRC trailers
  and IDAT payloads into 1 MiB reads; the buffered read path keeps IO call
  counts bounded for large files.
- IDAT extents (24 bytes/chunk, capped at 1 MiB) are recorded as the stream
  is traversed.  For non-interlaced PNG, every 4 MiB of inflated output the decoder stores a
  checkpoint: the DEFLATE block-boundary state from
  `qwdeflate_inflate_stream_resumable()` plus the previous unfiltered row
  and partial current row.  The growable index (extents + checkpoints) is
  hard-capped at `qwpng_stream_index_limit_bytes()` = 10 MiB; index pressure
  degrades to a full rescan, never to failure.
- A region decode restarts at the latest checkpoint at or before its first
  needed row and stops at the next DEFLATE block boundary after all output
  rows are produced.  `source_rows_scanned` reports the rows actually
  inflated by this call after the resume row; `bytes_requested/read` are
  per-call deltas.  The session's cumulative IO counters are not exposed as
  per-call statistics.
- `peak_work_bytes` / `qwpng_stream_working_bytes(w,h,ch,bit_depth)` =
  `131072 + row_span + 2*row_bytes`: fixed inflate state, resume snapshot and
  per-call row buffers (Adam7 uses the largest pass row; the full-width row
  size is a safe upper bound).  Session fixed bytes
  (queried through `qwpng_stream_session_fixed_bytes()`; about 1.05 MiB for this revision, dominated by the 1 MiB read-ahead buffer) and the
  10 MiB index cap are separate; Image's plan adds its 1 KiB session overhead.
- Cancellation is polled at every block-boundary check, per row, per read
  chunk and through DEFLATE's cancel hook.  Cancelled or failed calls never
  publish a partial image at the Image layer and never write the index.
- Early stop is only checked at block boundaries, so `rows_scanned` can
  exceed the target by the rows contained in the block that crosses the
  target bottom (for the S-PNG324 stored-block corpus: at most about two
  rows).  A full-image request still validates every CRC and the Adler-32
  trailer plus IEND/trailing bytes.  When a decode resumes inside an IDAT
  chunk, that chunk's CRC prefix is not re-verified; subsequent chunks'
  CRCs and the full-stream Adler-32 (when the end is reached) are verified.
  A truncated suffix after an early-stopped tile is therefore not detected
  by that tile request.
- 16-bit samples are rounded to 8 bits; palette/tRNS alpha, gray, RGB,
  gray+alpha and RGBA are handled as in the full decoder.  ICC/gAMA/sRGB and
  other colour-space chunks are CRC-skipped (open may skip CRC of ancillary
  chunks larger than 768 bytes) and no colour transform is applied; source
  pixels are exposed as codec RGBA8 values.  Adam7 interlaced sources stream
  without a full frame: each call inflates and unfilters all non-empty pass
  row sequences, resets the previous-row state at every pass boundary, and
  writes only output pixels owned by the current pass into the pre-zeroed
  result.  Every region therefore scans all seven passes, so Adam7 keeps no
  row checkpoints (`resumed=0`, `checkpoints=0`, `warm_rows == cold_rows`);
  `source_rows_scanned` counts pass rows and `source_pixels_scanned` counts
  actual source pixels (equal to width*height after a complete scan).  No
  compressed stream, decoded frame or pass history is retained.  For an
  animated APNG source the streaming path decodes only the default image
  (IDAT); `fcTL`/`fdAT` after IDAT are drained and CRC-checked but their
  frame pixels are not decoded or composited.

```c
QwPngStreamOptions o = {0};
o.struct_size = sizeof(o);
o.read_at = my_read_at;  o.user = &reader;  o.total_size = file_size;
QwPngStreamSession *session = NULL;
status = qwpng_stream_session_create(&o, &session);
o.x = 100; o.y = 200; o.width = 256; o.height = 256;
o.out_width = 256; o.out_height = 256; o.sampling = 1;
status = qwpng_stream_session_decode(session, &o, rgba, 256u * 256u * 4u, &stats);
o.sampling = 2; o.scale_num = 1080; o.scale_den = 9000; o.out_width = 1440; o.out_height = 1080;
status = qwpng_stream_session_decode(session, &o, fit, 1440u * 1080u * 4u, &stats);
qwpng_stream_session_close(session);
```

Reproduce the module tests with
`ctest --test-dir <build> -R quirewise_png` (18 tests, including
`tests/png_apng_encode_ex_test.c`: extended APNG writer palette/Adam7/
filters/multi-IDAT/fdAT/tRNS/metadata and error paths;
`tests/png_apng_stream_test.c`: frame-level APNG streaming (IDAT frame,
fdAT-only frames, multi-fdAT chunks, 16-bit, region/scaled windows,
budget/cancel/retry and corrupt fdAT/IDAT diagnostics);
`tests/png_encode_generic_test.c`: all legal colour/bit-depth combinations,
Adam7, fixed/adaptive filters, multi-IDAT, palette/tRNS, metadata embedding
and error/atomicity paths;
`tests/png_metadata_test.c`: strict metadata parsing, corrupt colour/HDR/text
diagnostics, limits, loss-authorised removal and byte-exact re-embedding;
`tests/png_apng_encode16_test.c`: native 16-bit APNG writer, default-image
participation, colour types, independent fixture, determinism and errors;
`tests/png_16bit_test.c`: native 16-bit gray/GA/RGB/RGBA, tRNS, multiple
IDAT, Adam7, big-endian bytes, round-trip, limits and errors;
`tests/png_apng_test.c`: APNG chunk/frame/timing/default-image/PLTE/tRNS/
16-bit/interlace and error/budget coverage;
`tests/png_apng_encode_test.c`: deterministic writer, default-image
participation, loop/timing, colour types, independent-fixture comparison and
error/budget coverage;
`tests/png_trns_encode_test.c`: static and APNG gray/RGB tRNS writer chunks,
8/16-bit alpha decode, fixture round-trip and error cases;
`tests/png_stream_session_test.c`: bounded open, multi-IDAT stored stream,
  checkpoint creation/reuse, early stop, cancellation, budget negatives and
  animated default-image streaming (in-memory acTL fixture and independent
  `two-frame-rgba.apng` with post-IDAT fcTL/fdAT, cancel + retry and budget
  rejection); `tests/png_stream_interlaced_test.c`: Adam7 seven-pass
pixel correctness, window/fit mapping, all filter types, gray4 packing,
budgets and cancellation).
