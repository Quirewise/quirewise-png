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

- APNG animation (`acTL`/`fcTL`/`fdAT`, frame timing, blend/dispose): not
  implemented here; APNG local frames, multiple `fdAT` chunks and silent
  frame drops are I09/Image work; only the static default image is decoded.
- Colour-space/HDR chunks (`cHRM`, `gAMA`, `iCCP`, `sBIT`, `sRGB`, `cICP`,
  `mDCV`, `cLLI`): CRC-checked and skipped, no colour management or metadata.
- Metadata chunks (`tEXt`, `zTXt`, `iTXt`, `bKGD`, `hIST`, `pHYs`, `sPLT`,
  `eXIf`, `tIME`): skipped; no metadata API / Exif parse.
- Ancillary chunk ordering constraints beyond critical/PLTE/tRNS ordering.
- 16-bit output passthrough (samples are rounded to 8 bits).
- Encoder: filter selection (1鈥?), multiple IDAT, palette, 16-bit, Adam7,
  and ancillary chunk output.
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
  list.  It returns `QW_STATUS_ERR_UNSUPPORTED` for interlaced and animated
  sources; callers must report their own fallback instead of silently
  full-decoding.
- `qwpng_stream_session_decode()` decodes one region using that session.
  `qwpng_decode_region_stream()` is the stateless convenience wrapper
  (create + decode + close).  Options carry the window, output size,
  sampling, rational scale fields, cancel callback and `max_output_bytes` /
  `max_working_bytes` caps; both caps are checked before the corresponding
  allocation.
- `qwpng_stream_session_plan()` returns non-mutating cold/warm source-row
  estimates for Image's stream plan.  `qwpng_stream_session_index_bytes()`
  reports the resident index bytes.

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
  is traversed.  Every 4 MiB of inflated output the decoder stores a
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
  per-call row buffers.  Session fixed bytes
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
  pixels are exposed as codec RGBA8 values.  Interlaced (Adam7) and animated
  (APNG) sources are unsupported by the streaming path.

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
`ctest --test-dir <build> -R quirewise_png` (8 tests, including
`tests/png_stream_session_test.c`: bounded open, multi-IDAT stored stream,
checkpoint creation/reuse, early stop, cancellation, budget negatives and
interlaced/animated diagnostics).


