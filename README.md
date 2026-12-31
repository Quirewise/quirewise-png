# Quirewise PNG

A standalone **PNG encoder/decoder** in ISO C11.

Sixth package in the [Quirewise](https://github.com/Quirewise) codec family.
Its only dependency is the sibling
[`quirewise-deflate`](https://github.com/Quirewise/quirewise-deflate) package,
so PNG streams are compressed and decompressed by Quirewise code — no zlib, no
libpng.

## Scope

| Feature | Status |
|---|---|
| Decoder: colour types 0/2/3/4/6 (gray, RGB, indexed, gray+alpha, RGBA) | yes |
| Decoder: bit depths 1/2/4/8/16 | yes |
| Decoder: Adam7 interlace | yes |
| Decoder: tRNS for gray, RGB and indexed colour, alpha preserved | yes |
| Decoder: alpha preserved as straight RGBA32 (never composited) | yes |
| Decoder: CRC validation of every chunk | yes |
| Decoder: strict chunk ordering and unknown-critical rejection | yes |
| Decoder: finite resource limits (dimensions, pixels, output, inflated bytes) | yes |
| Encoder: gray 8-bit, gray+alpha 8-bit, RGB 8-bit, RGBA 8-bit (straight alpha) | yes |
| Encoder: non-interlaced, filter 0, one IDAT | yes |
| Generic static writer `qwpng_encode` / `qwpng_encode_bound`: all legal colour/bit-depth combinations, palette, tRNS, Adam7 (8- and 16-bit), fixed filters 0–4 and adaptive filter 5, multiple IDAT chunks, optional metadata embedding | yes — deterministic; existing `qwpng_encode_*8`/`*16` convenience writers are unchanged |
| Native 16-bit samples (gray, gray+alpha, RGB, RGBA; host-endian uint16) | yes — `qwpng_decode16`/`qwpng_encode_*16`; no implicit 8-bit reduction |
| 16-bit decode: tRNS, multiple IDAT, Adam7 | yes (gray/RGB tRNS promotes to RGBA64) |
| Encoder: palette, 16-bit Adam7, ancillary (convenience writers) | no — use `qwpng_encode` for these; it is additive and does not change the convenience writers |
| Encoder: optional 8/16-bit gray/RGB tRNS | yes — `qwpng_encode_*_trns`; APNG `has_transparency` |
| Ancillary metadata and colour chunks: strict parse/validate, retain, explicit loss-authorized removal, re-embed | yes — `qwpng_meta_*` for `cHRM`, `gAMA`, `iCCP`, `sBIT`, `sRGB`, `cICP`, `mDCV`, `cLLI`, `bKGD`, `hIST`, `pHYs`, `sPLT`, `tEXt`, `zTXt`, `iTXt`, `eXIf`, `tIME` and unknown ancillary chunks |
| Colour management (ICC/gamma/`sRGB` transform) or HDR tone mapping applied to pixels | no — raw chunk values and the inflated ICC profile are exposed; pixels are not transformed |
| APNG chunk parser/frame control (acTL/fcTL/fdAT, timing, default-image participation) | yes — `qwpng_apng_*`; no composition |
| APNG frame-level streaming decode (one selected frame: IDAT or fdAT, split fdAT, region/scaled window, budget/cancel/retry, no compositing) | yes — `qwpng_apng_frame_stream_*` and `qwpng_apng_decode_frame_region` |
| APNG encoding (8-bit and native 16-bit gray/GA/RGB/RGBA, default-image participation, loop/timing, optional tRNS) | yes — `qwpng_apng_encode`/`qwpng_apng_encode16`; no palette/Adam7/ancillary |
| Extended APNG writer `qwpng_apng_encode_ex`: all legal colour/bit-depth combos, palette, Adam7, fixed/adaptive filters, split IDAT/fdAT chunks, tRNS, optional metadata | yes — additive; existing `qwpng_apng_encode`/`qwpng_apng_encode16` are unchanged |
| APNG animation composition | no — Image composes |
| Multiple images or layers | no — PNG is a single-image format |

Reference documents: [docs/CAPABILITY-MATRIX.md](docs/CAPABILITY-MATRIX.md)
(A4 capability/limit/ownership matrix), [docs/ERROR-MATRIX.md](docs/ERROR-MATRIX.md)
(per-API status/failure conditions) and [docs/usage.md](docs/usage.md).

Unknown **critical** chunks are rejected with `QW_STATUS_ERR_UNSUPPORTED`.
Unknown ancillary chunks (including APNG's `acTL`, `fcTL` and `fdAT`) are
skipped after their CRC is checked; the decoder returns the static PNG image
(the APNG default image).

## Extension roadmap (后续扩展清单 / not yet supported)

The items below are **not supported yet** and must not be reported as
supported. References are to the W3C *PNG Specification (Third Edition)*
(REC 2025-06-24; the Second Edition is ISO/IEC 15948:2003). Priority:
**P0** = required by the current Quirewise program in another card;
**P1** = standard completeness / likely next; **P2** = optional or deferred.

| Area (standard reference) | Not yet supported / limitation | Priority | Owner / boundary |
|---|---|---|---|
| APNG animation composition/encoding (4.9, 11.3.6: `acTL`/`fcTL`/`fdAT`) | PNG owns APNG chunk parsing, frame control (sequence numbers, frame count, geometry, timing, blend/dispose, default-image participation), per-frame PNG assembly, per-frame streaming region decode of a selected frame (no compositing; frame geometry, IDAT or fdAT, cancel/retry/budget) and APNG writers. `qwpng_apng_encode`/`qwpng_apng_encode16` cover non-interlaced 8-bit/native-16-bit gray/GA/RGB/RGBA with optional tRNS and multi-fdAT splitting; the additive `qwpng_apng_encode_ex` covers all legal colour type/bit depths, palette, Adam7, filters 0–4/adaptive, split IDAT/fdAT, tRNS and metadata embedding. It does not composite frames or schedule playback; Image retains its APNG compositor and sequence semantics. | P0 (I09/Image) | Animated PNG sequence semantics remain I09/Image; PNG owns the format rules, frame input, frame streaming and writers. |
| Colour-space / HDR chunks (4.3, 11.3.2): `cHRM`, `gAMA`, `iCCP`, `sBIT`, `sRGB`, `cICP`, `mDCV`, `cLLI` | `qwpng_meta_*` validates length, value ranges, ordering, duplicates, iCCP structure (compression method, deflate, ICC size/`acsp`) and mDCV-without-cICP; exposes raw values and the inflated ICC profile and can re-embed them. Colour management itself (Table 1 precedence, gamma/ICC transform, HDR tone mapping) is not applied to pixels. `cICP`/`mDCV`/`cLLI` are Third Edition HDR chunks. | P1 | Colour transform owner still Image/PDF; the chunk contract lives in `qwpng_meta_*`. |
| Standard ancillary metadata (11.3.3–11.3.5): `tEXt`, `zTXt`, `iTXt`, `bKGD`, `hIST`, `pHYs`, `sPLT`, `eXIf`, `tIME` | `qwpng_meta_*` validates keywords, text compression, bKGD/hIST against PLTE/IHDR, pHYs unit, sPLT entries, tIME ranges and the eXIf TIFF header, decodes zTXt/iTXt text and retains payloads for byte-exact re-embedding. No Exif IFD parsing. `eXIf` is a Third Edition chunk. | P1/P2 | Metadata API is in this package; Image decides what to expose. |
| Ancillary chunk ordering (5.6, 14.3.2) | Critical/structural ordering is enforced by every entry point; `qwpng_meta_open()` additionally rejects colour/HDR chunks after PLTE/IDAT, bKGD/hIST/pHYs/sPLT after IDAT and bKGD/hIST without PLTE. Re-embedding places colour/HDR/unknown chunks after IHDR and the remaining ancillary chunks directly before IDAT. | P1/P2 | Known-chunk ordering is validated only by the strict metadata path. |
| 16-bit output / sample-depth preservation (6.1, 13.12) | The native 16-bit API (`qwpng_decode16`/`_ex`, `qwpng_encode_*16`) preserves host-endian uint16 samples for gray/GA/RGB/RGBA, with 16-bit tRNS, multiple IDAT and Adam7 decode; non-16-bit input is rejected by the 16-bit API. The older 8-bit API still rounds to 8 bits, and Image's `QwImagePixels` is 8-bit per channel. No `sBIT`-based rescaling. | P1 | Wider Image output needs a pixel-contract extension. |
| Encoder: filter selection (9.2, 12.7), multiple IDAT (12.10), palette (11.2.2), 16-bit, Adam7 (8, 12.6) | Available through the generic writer `qwpng_encode`: all legal colour type / bit-depth combinations (gray 1/2/4/8/16, RGB 8/16, indexed 1/2/4/8, gray+alpha and RGBA 8/16), fixed filters 0–4 or adaptive filter 5, Adam7 (including 16-bit), palette/tRNS and split IDAT chunks. The older convenience writers (`qwpng_encode_*8`, `qwpng_encode_*16`, `..._trns`) remain filter 0, one IDAT, non-interlaced. | P2 | Image/SDK adoption of the generic writer is a separate contract decision. |
| Encoder: ancillary chunks (12.9, 12.10.3): `sBIT`, `gAMA`, `sRGB`, `iCCP`, `cICP`, `mDCV`, `cLLI`, `pHYs`, `tEXt`, `tIME`, `eXIf` | `qwpng_encode(..., metadata)` embeds retained `qwpng_meta_*` chunks with the same ordering/safe-to-copy rules as `qwpng_meta_embed`; the convenience writers still emit none. | P2 | Metadata contract above. |
| APNG output / MNG / JNG | APNG writing exists for 8-bit and native 16-bit gray/GA/RGB/RGBA, non-interlaced, one IDAT/fdAT per image, optional gray/RGB tRNS; palette/Adam7/other ancillary APNG output is not supported. MNG/JNG are not PNG (not implemented here; Image MNG is static single-PNG only). | P2 / out of scope | I09 owns sequences. |
| Streaming / progressive display (13.10), incremental decode, fine-grained diagnostics | Positional region streaming sessions decode without materialising a frame or compressed stream (non-interlaced and Adam7); Adam7 scans all seven passes per request. Animated APNG sources stream their default image (IDAT) with the same cancel/retry/budget contract; `qwpng_apng_frame_stream_*` additionally streams one selected animation frame (IDAT or fdAT, including frames split across fdAT chunks) at its own geometry, without compositing. No progressive/display-time output; errors are status codes (no per-chunk warnings or partial output). | P2 | Resource limits are enforced up front; composition/scheduling stays in Image. |
| `sTER` and other registered extensions / private chunks | Unknown critical chunks are rejected with `UNSUPPORTED`; unknown ancillary chunks (including private and Third Edition chunks) are skipped after CRC. | P2 | Required by the spec for unknown critical chunks. |

## API

```c
#include "quirewise/png/png.h"

QwPngImage image;
if (qwpng_decode(data, size, &image) != QW_STATUS_OK) {
    /* returns a negative QwStatus; success is QW_STATUS_OK == 0 */
    return 0;
}
/* image.pixels is width * height * format bytes, row-major, top-down */
if (image.format == QW_PNG_PIXEL_RGBA32) {
    /* straight alpha: R, G, B, A per pixel; never composited */
}
qwpng_image_release(&image);
```

Decoded pixels are 8-bit: `QW_PNG_PIXEL_GRAY8` (1 channel), `QW_PNG_PIXEL_RGB24`
(3 channels) or `QW_PNG_PIXEL_RGBA32` (4 channels, straight alpha). Gray + tRNS,
RGB + tRNS, indexed + tRNS, gray+alpha and RGBA inputs all decode to RGBA32.
16-bit samples are rounded to 8 bits; 1/2/4-bit gray samples are expanded with
exact scaling. `qwpng_decode_ex()` accepts explicit `QwPngDecodeLimits`; a
zero field selects the default limit (32768 per dimension, 20,000,000 pixels,
80,000,000 decoded bytes, and 2 * decoded bytes + 65536 inflated bytes).

For opaque images only, `qwpng_decode_rgb8()` returns a malloc-owned RGB24
buffer (gray replicated to R=G=B) released with `qwpng_free()`. It rejects
alpha-bearing inputs with `QW_STATUS_ERR_UNSUPPORTED` instead of dropping or
flattening alpha.

```c
/* Encode RGBA (straight alpha) */
size_t bound = qwpng_rgba8_bound(width, height);
uint8_t *out = malloc(bound);
size_t out_size = 0;
if (qwpng_encode_rgba8(rgba, width, height, out, bound, &out_size) != QW_STATUS_OK) {
    /* negative QwStatus; out_size is reset to 0 */
}
```

The encoders write one IDAT chunk with filter type 0 rows and colour types
0/2/4/6. `qwpng_gray8_bound`, `qwpng_gray_alpha8_bound`, `qwpng_rgb8_bound`
and `qwpng_rgba8_bound` return the required capacity, or 0 for an invalid size.

## Native 16-bit samples

`qwpng_decode16()`/`qwpng_decode16_ex()` are the native 16-bit read path.  They
accept only 16-bit PNGs (colour types 0/2/4/6); non-16-bit input returns
`QW_STATUS_ERR_UNSUPPORTED` instead of silently reducing it.  The returned
`QwPngImage16.samples` are host-endian `uint16_t` values, tight row-major;
`count` is the number of samples and `stride` is samples per row.  Formats are
`GRAY16`, `GRAY_ALPHA32`, `RGB48` and `RGBA64`.  Multiple IDAT chunks and
Adam7 are supported; 16-bit gray/RGB tRNS is preserved by promoting to
`RGBA64` with alpha 0/65535.  The decode limits apply to the native output
bytes (`count * sizeof(uint16_t)`).

```c
QwPngImage16 image;
if (qwpng_decode16(data, size, &image) == QW_STATUS_OK) {
    /* image.samples[0..image.count-1] are host-endian uint16_t */
    qwpng_image16_release(&image);
}
```

The matching writers are `qwpng_encode_gray16`, `qwpng_encode_gray_alpha16`,
`qwpng_encode_rgb16` and `qwpng_encode_rgba16`, with
`qwpng_gray16_bound`, `qwpng_gray_alpha16_bound`, `qwpng_rgb16_bound` and
`qwpng_rgba16_bound`.  They take tight host-endian `uint16_t` samples and
write big-endian 16-bit PNG samples (colour types 0/4/2/6), filter 0, one
IDAT, non-interlaced.  The base writers do not emit tRNS or ancillary
chunks; the `*_trns` variants add optional gray/RGB tRNS.  Exact sample
round-trips are the contract; no implicit 8-bit reduction occurs.

## Optional tRNS output

The static gray/RGB encoders accept an optional tRNS chunk:
`qwpng_encode_gray8_trns`/`qwpng_encode_rgb8_trns` and
`qwpng_encode_gray16_trns`/`qwpng_encode_rgb16_trns`, with matching
`qwpng_gray8_trns_bound`, `qwpng_rgb8_trns_bound`,
`qwpng_gray16_trns_bound` and `qwpng_rgb16_trns_bound`.  The 8-bit writers
require transparent values <=255; 16-bit values are written big-endian.
The APNG writers expose the same option through `has_transparency`,
`transparent_gray` and `transparent_rgb[3]` (colour types 0/2 only).
tRNS is written before IDAT and is honored by both 8-bit and native-16-bit
decoders (gray/RGB + tRNS decode as RGBA32/RGBA64 with alpha 0/max).

## Ancillary metadata and colour configuration

`qwpng_decode()` keeps the M7 LIMITED colour contract: colour and metadata
chunks are CRC-checked and skipped.  The additive `qwpng_meta_*` surface is the
strict metadata path; it never changes pixel bytes or precision.

```c
QwPngMetadata *meta = NULL;
if (qwpng_meta_open(data, size, &meta) == QW_STATUS_OK) {
    QwPngMetaInfo info;
    const uint8_t *icc = NULL;
    size_t icc_size = 0u;
    QwPngText text;
    memset(&info, 0, sizeof(info));
    qwpng_meta_info(meta, &info);          /* raw gAMA/cHRM/cICP/mDCV/cLLI/sBIT */
    qwpng_meta_icc_profile(meta, &icc, &icc_size);  /* inflated ICC profile */
    /* ... */
    qwpng_meta_close(meta);
}
```

- `qwpng_meta_open()`/`qwpng_meta_open_ex()` validate and retain known
  ancillary chunks in file order; APNG structural chunks and
  PLTE/tRNS/IDAT/IEND are not metadata.  Malformed known chunks (bad iCCP
  method/deflate/profile size/`acsp`, zero gAMA, wrong lengths, out-of-range
  sBIT/sRGB/cICP, mDCV without cICP, misplaced or duplicate colour chunks,
  malformed text keyword, bad eXIf TIFF header, ...) return
  `QW_STATUS_ERR_FORMAT` instead of being skipped.  `QwPngMetaLimits` bounds
  chunk count, retained bytes (raw payloads + decoded text + inflated ICC) and
  per-item sizes (`RESOURCE_LIMIT`).
- `qwpng_meta_info()` returns exact integer values (no floating-point
  rounding) plus a presence bitmask; `qwpng_meta_count()`/
  `qwpng_meta_chunk()` expose each retained chunk and its raw payload;
  `qwpng_meta_text()` decodes tEXt/zTXt/iTXt (keyword, language tag,
  translated keyword, text); `qwpng_meta_icc_profile()` returns the inflated
  profile.
- `qwpng_meta_remove()` removes chunks by kind bit.  Every kind actually
  removed must be authorized in `allow_loss_mask`; colour/HDR/text/unknown
  chunks cannot be stripped silently (`INVALID_ARGUMENT`, handle unchanged).
- `qwpng_meta_embed()` inserts the retained chunks into an already encoded
  PNG (static or APNG target) without touching pixels: colour/HDR/unknown
  chunks directly after IHDR, bKGD/hIST/pHYs/sPLT/text/eXIf/tIME directly
  before IDAT.  Payload bytes are copied verbatim and dimensions/precision do
  not change.  Unsafe-to-copy chunks (fourth type byte uppercase) require
  `QW_PNG_META_EMBED_COPY_UNSAFE_CHUNKS`, otherwise the call fails; text,
  pHYs and eXIf are always safe.  `qwpng_meta_embed_bound()` returns the
  exact output size or 0.

The metadata API is additive (ABI stays 2).  It exposes and preserves colour
configuration; applying a colour transform or Exif IFD interpretation remains
with the colour/Image layer.

## APNG chunk parsing and frame control

`qwpng_decode()` remains a static PNG decoder and returns only the APNG
default image.  The additive APNG API owns the APNG-specific chunk rules and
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
    /* decode frame_png with qwpng_decode(), then qwpng_free(frame_png) */
    qwpng_apng_close(apng);
}
```

`qwpng_apng_open()` borrows the input buffer until `qwpng_apng_close()`,
validates the complete static PNG skeleton first, then validates `acTL`/
`fcTL`/`fdAT` sequence numbers, frame counts, frame geometry, timing,
blend/dispose values and default-image participation.  A valid static PNG
without `acTL` returns `QW_STATUS_ERR_UNSUPPORTED`.  `qwpng_apng_probe()` is
only a cheap acTL-before-IDAT predicate, not validation.

The API does not composite frames: Image keeps sequence scheduling and
canvas composition.  `qwpng_apng_frame_png()` returns a standalone PNG with
the frame's dimensions, original bit depth/colour type/interlace,
PLTE/tRNS and the concatenated IDAT/fdAT payload, suitable for
`qwpng_decode()`.  `qwpng_apng_timing()` returns the fcTL delay in
milliseconds and the acTL loop count.  APNG composition remains Image work;
encoding is the separate writer below.

## APNG writer

`qwpng_apng_encode()` writes a complete APNG for 8-bit gray, gray+alpha, RGB
or RGBA frames (colour types 0/4/2/6), non-interlaced with filter 0.  Each
image uses one IDAT or fdAT chunk; `qwpng_apng_encode_bound()` returns a safe
output capacity and `qwpng_apng_encode()` returns the exact byte length.

```c
QwPngApngEncodeFrame frames[2];
QwPngApngEncodeOptions options;
/* fill frames[0..1] with pixels, rectangles, delays, dispose/blend;
 * fill options with canvas size, loop count, color_type=6, bit_depth=8,
 * default_image_in_animation=1 and frames/frame_count */
size_t bound = qwpng_apng_encode_bound(&options);
uint8_t *out = malloc(bound);
size_t out_size = 0;
if (qwpng_apng_encode(&options, out, bound, &out_size) != QW_STATUS_OK) {
    /* out_size is 0; out is caller-owned */
}
```

When `default_image_in_animation` is 1, `frames[0]` must cover the full
canvas and supplies the IDAT default image (its pixels are used; there is no
separate default buffer).  When it is 0, `default_pixels` supplies the
full-canvas IDAT image and every `frames[]` entry is an fdAT animation
frame.  `frame_count` is the acTL frame count, `loop_count` is acTL
`num_plays` (0 = infinite), and each frame's `delay_num`/`delay_den`,
`dispose_op` (0/1/2) and `blend_op` (0/1) are written verbatim to fcTL.  The
writer is deterministic: the same options and pixels produce byte-identical
output.  It rejects palette, 16-bit (for this 8-bit entry point), Adam7,
invalid geometry/pixel sizes and the APNG resource ceilings; it does not
write ancillary chunks.

`qwpng_apng_encode16()` is the native 16-bit APNG writer, using
`QwPngApngEncode16Frame`/`QwPngApngEncode16Options` with host-endian
`uint16_t` samples.  It has the same default-image participation, loop,
timing, dispose/blend and deterministic-output rules, writes IHDR bit depth
16 and big-endian PNG sample bytes, and supports colour types 0/4/2/6.
`qwpng_apng_encode16_bound()` returns the capacity.  It does not write
palette, Adam7 or ancillary chunks; optional gray/RGB tRNS is controlled by
`has_transparency`; exact 16-bit sample values are preserved.

Both writers accept `options.max_fdat_payload`: `0` writes one fdAT per
animation frame; a non-zero value (at most `QW_PNG_APNG_MAX_FDAT_PAYLOAD`)
splits each frame's compressed payload into consecutive fdAT chunks of at
most that many bytes, with incrementing sequence numbers.  The IDAT default
image is not split.  Zero canvas dimensions are `INVALID_ARGUMENT`; APNG
ceilings (including oversized dimensions/frame counts) are
`RESOURCE_LIMIT`.

Both writers accept `has_transparency` (colour types 0/2 only),
`transparent_gray` and `transparent_rgb[3]`; when set, a tRNS chunk is
written before IDAT.  The 8-bit writer requires values <=255; 16-bit values
are written big-endian.

All status-returning entry points follow `QwStatus` (0 = `QW_STATUS_OK`,
negative = error). `qwpng_probe()` is the only boolean predicate. The ABI is
versioned through `QUIREWISE_PNG_ABI_VERSION` / `qwpng_abi_version()`.

## Build

```sh
# from a workspace that has quirewise-deflate and quirewise-types next to this repo:
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DQUIREWISE_DEFLATE_SOURCE_DIR=../quirewise-deflate \
  -DQUIREWISE_TYPES_SOURCE_DIR=../quirewise-types
# or, with the packages installed:
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
```

## Command line tool

```sh
pngcmd decode input.png output.ppm    # P6 PPM for opaque images
pngcmd decode input.png output.pam    # P7 RGB_ALPHA PAM when alpha is present
pngcmd encode gray input.pgm output.png
pngcmd encode rgb input.ppm output.png
pngcmd encode rgba input.pam output.png
pngcmd --version
```

`decode` writes a P6 PPM when the decoded pixels are GRAY8 or RGB24 (gray is
replicated to RGB), and a P7 PAM with `DEPTH 4` / `TUPLTYPE RGB_ALPHA` when
alpha is present, so transparency is never flattened onto a background.
Exit codes: `0` ok, `2` usage, `4` format, `5` io, `6` resource.

## Tests

| Suite | What it proves |
|---|---|
| `quirewise_png_encode_test` | encoder output structure: signature, IHDR colour type, single IDAT, CRC; the IDAT stream inflates to the expected filtered rows for gray, gray+alpha, RGB and RGBA; bound and error cases |
| `quirewise_png_decode_test` | round-trip, truncation rejection and the embedded Adam7 16-bit reference stream decode to their expected RGB bytes |
| `quirewise_png_codec_test` | I00 RGBA/tRNS/bad-CRC samples, GA8, gray/RGB/palette tRNS, 1/2/4-bit gray, 16-bit rounding and tRNS, Adam7 RGBA and 4-bit gray, CRC mismatch on every chunk, chunk ordering, unknown critical/ancillary chunks, bad zlib/Adler |
| `quirewise_png_codec_extra_test` | resource limits and limit struct handling, encoder round-trips (gray/GA/RGB/RGBA, bounds, errors), opaque-only `qwpng_decode_rgb8` acceptance/rejection and release |
| `quirewise_png_fuzz_smoke` | truncations and mutations never crash and never return a buffer on failure |
| `quirewise_png_tool` | CLI decode matches a reference PPM; encode → decode is byte-exact; Python's zlib accepts our IDAT; alpha decodes to PAM and round-trips through `encode rgba` |
| `quirewise_png_metadata_test` | independent Python-generated fixtures: strict metadata parse of colour/HDR/text/eXIf/pHYs/tIME chunks, ICC inflation, corrupt-chunk diagnostics (including bad iCCP CRC/zlib/profile), limits, removal authorization and byte-exact re-embedding (8-bit RGB, 16-bit RGB, indexed) |
| `quirewise_png_encode_generic_test` | all 15 legal colour-type/bit-depth combinations with non-interlaced and Adam7, fixed filters 0–4 and adaptive filter, hand-computed filtered bytes, multi-IDAT splitting, palette/tRNS for low-bit gray, RGB and indexed, 8/16-bit round-trips, metadata embedding (including 16-bit Adam7 + 17 retained chunks keeping exact RGB48 samples), bounds, determinism and error/atomicity paths |
| `quirewise_png_apng_stream_test` | APNG frame-level streaming: default image participating (`two-frame-rgba.apng`) and not participating (`default-static-indexed.apng`), three fdAT-only frames split across 3/2/1 fdAT chunks (`three-frame-fdat.apng`), 16-bit frames, frame descriptor/timing, region and scaled windows, budgets, cancel + same-session retry, independent-fixture pixels and corrupt fdAT/IDAT/truncation diagnostics |
| `quirewise_png_apng_encode_ex_test` | extended APNG writer: RGBA8 adaptive + split fdAT, indexed 4-bit Adam7 palette/tRNS with default image outside the animation and split IDAT/fdAT, gray16 Adam7 tRNS, filters 0–5 round-trips, multi-IDAT splitting, metadata embedding and error/atomicity paths |

## Licence

Apache-2.0. See [LICENSE](LICENSE) and [SECURITY.md](SECURITY.md).
