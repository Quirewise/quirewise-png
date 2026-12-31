# Changelog

All notable changes to this project are documented here. The format follows
Keep a Changelog and the project adheres to Semantic Versioning.

## [Unreleased]

### Added

- A4 reference documentation: `docs/CAPABILITY-MATRIX.md` (decode/encode/
  APNG/metadata/streaming capabilities, limits, ownership boundaries and
  test map) and `docs/ERROR-MATRIX.md` (per-API status codes, failure
  conditions, failure-output semantics, error precedence and caller rules).
  No code or API behaviour change.
- Extended APNG writer `qwpng_apng_encode_ex` / `qwpng_apng_encode_ex_bound`
  (`QwPngApngEncodeFrameEx`, `QwPngApngEncodeOptionsEx`; ABI stays **2**,
  additive; existing `qwpng_apng_encode`/`qwpng_apng_encode16` and their
  option structs are unchanged).  Covers every legal colour type/bit depth
  (gray 1/2/4/8/16, RGB 8/16, indexed 1/2/4/8, gray+alpha and RGBA 8/16),
  Adam7 frames, fixed filters 0–4 or adaptive filter 5, palette + palette
  tRNS, gray/RGB tRNS for all depths, separate `max_idat_payload` and
  `max_fdat_payload` chunk splitting, default-image participation in/out of
  the animation, shared fcTL/fdAT sequence numbering and optional metadata
  embedding (`QwPngMetadata` + `metadata_flags`, same rules as
  `qwpng_meta_embed`).  Unpacked 8-bit samples for depth ≤ 8, host-endian
  `uint16_t` for 16-bit; precision never reduced; deterministic; bound is an
  upper bound and failures write no partial output.  The generic static
  encoder's row/filter builder was factored into a private shared helper
  (`src/png_encode_internal.h`) with no public or behaviour change.  Added
  `quirewise_png_apng_encode_ex_test`.  PNG CTest is now 18 PNG-owned tests
  (25 with source-dir Deflate/Types).
- APNG frame-level streaming decode (`qwpng_apng_frame_stream_create`,
  `_close`, `_info`, `_timing`, `_decode` and the stateless
  `qwpng_apng_decode_frame_region`; ABI stays **2**).  A stream decodes one
  selected animation frame (0-based frame index) at its own descriptor
  geometry/interlace/PLTE/tRNS through the existing positional streaming
  engine: frames from IDAT (default image participating online), fdAT-only
  animations (default image not participating), and frames split across
  multiple fdAT chunks are supported.  Region/scaled windows, `max_output_bytes`
  / `max_working_bytes` budgets, cancellation, same-session retry after
  cancel/failure, stats and default-argument validation follow the static
  streaming contract; 16-bit frames return RGBA8 with rounding as on the
  static stream path.  No compositing/blending/dispose/scheduling is applied.
  Added `quirewise_png_apng_stream_test` and the independent three-frame
  `apng/three-frame-fdat.apng` fixture (default not in animation, 3/2/1 fdAT
  chunks, delays/dispose/blend variety).  PNG CTest is now 17 PNG-owned tests
  (24 with source-dir Deflate/Types).
- Streaming decode of the default image of animated APNG sources:
  `qwpng_stream_session_create()` no longer rejects `acTL` sources; the
  session streams the IDAT default image (non-interlaced or Adam7) with the
  same bounded read-ahead, cost contract, cancellation, retry and budget
  behaviour as static sources, while post-IDAT `fcTL`/`fdAT` chunks are
  drained and CRC-checked.  Animation frames are still not assembled,
  composited or streamed by the streaming path (use `qwpng_apng_*` for frame
  control/frame PNGs and Image for composition).  Added animated
  default-image streaming, independent-fixture `two-frame-rgba.apng`
  cancel/retry/budget coverage to `quirewise_png_stream_session_test`.
- Generic static PNG writer `qwpng_encode` / `qwpng_encode_bound` (ABI stays
  **2**, additive): every legal colour type / bit-depth combination (gray
  1/2/4/8/16, RGB 8/16, indexed 1/2/4/8, gray+alpha and RGBA 8/16), Adam7
  (including 16-bit), fixed row filters 0–4 and adaptive filter 5, multiple
  IDAT chunks via `idat_chunk_size`, palette with optional tRNS, gray/RGB
  tRNS for every depth, and optional metadata embedding through
  `QwPngMetadata`/`metadata_flags`.  Input is unpacked 8-bit samples for
  bit depth <= 8 and host-endian `uint16_t` for 16-bit; precision is never
  reduced.  Bound is an upper bound (worst-case Deflate, derived IDAT count,
  exact metadata bytes); output is deterministic, atomic on failure and
  validated before writing.  Added `quirewise_png_encode_generic_test`
  (all 15 combinations × non-interlaced/Adam7, fixed/adaptive filters with
  hand-computed filtered bytes, multi-IDAT, tRNS, metadata embed, bounds and
  error paths).  PNG CTest is now 16 PNG-owned tests (23 with source-dir
  Deflate/Types).
- Ancillary metadata and colour configuration API (`qwpng_meta_*`, ABI stays
  **2**): strict parsing/validation, retention, explicit loss-authorised
  removal and byte-exact re-embedding of `cHRM`, `gAMA`, `iCCP`, `sBIT`,
  `sRGB`, `cICP`, `mDCV`, `cLLI`, `bKGD`, `hIST`, `pHYs`, `sPLT`, `tEXt`,
  `zTXt`, `iTXt`, `eXIf`, `tIME` and unknown ancillary chunks.
  Compatibility with the tolerant M7 decode contract is kept;
  malformed known chunks (bad iCCP method/deflate/ICC size/`acsp`, zero
  gAMA, invalid sBIT/sRGB/cICP values, mDCV without cICP, duplicate or
  misplaced colour chunks, malformed text/eXIf/tIME/pHYs/sPLT, ...) return
  `QW_STATUS_ERR_FORMAT`.  `QwPngMetaInfo` exposes exact raw integer colour
  values, the inflated ICC profile and text accessors; unknown and
  unsafe-to-copy chunks need explicit authorisation to drop
  (`qwpng_meta_remove`) or copy (`qwpng_meta_embed` with
  `QW_PNG_META_EMBED_COPY_UNSAFE_CHUNKS`).  `qwpng_meta_embed` preserves
  pixels and native 16-bit samples and produces the exact bound reported by
  `qwpng_meta_embed_bound`.  Added `quirewise_png_metadata_test` and 30
  independent Python-stdlib fixtures under `tests/data/png/metadata/`
  (4 valid, 26 corrupt; no fixture is derived from library output).  PNG
  CTest is now 15 PNG-owned tests (22 with source-dir Deflate/Types).
- APNG chunk parsing and frame control in the PNG package:
  `qwpng_apng_probe`, `qwpng_apng_open`, `qwpng_apng_close`,
  `qwpng_apng_info`, `qwpng_apng_frame_info`, `qwpng_apng_timing` and
  `qwpng_apng_frame_png`.  The parser validates the complete static PNG
  skeleton, then `acTL`/`fcTL`/`fdAT` sequence numbers, frame counts,
  frame geometry, timing, blend/dispose values, default-image
  participation and the APNG resource ceilings.  It owns the APNG-specific
  format rules and assembles each frame into a standalone PNG (frame
  dimensions, original bit depth/colour type/interlace, PLTE/tRNS and
  concatenated IDAT/fdAT payload) for `qwpng_decode`; it does not composite
  or write APNG.  Image retains sequence scheduling/composition.  ABI stays
  **2** (additive declarations).  Added `quirewise_png_apng_test` and two
  independent fixtures (`two-frame-rgba.apng`,
  `default-static-indexed.apng`), covering default-image participation,
  multiple IDAT/fdAT chunks, timing/loop, PLTE/tRNS, 16-bit and interlaced
  frame assembly, palette/16-bit/Adam7 header preservation, error paths and
  resource ceilings.
- APNG writer `qwpng_apng_encode` / `qwpng_apng_encode_bound`: deterministic
  8-bit non-interlaced gray/gray+alpha/RGB/RGBA APNG output with one IDAT
  for the default image and one fdAT per animation frame.  Supports
  default-image participation (`default_image_in_animation`), loop count,
  per-frame delay/dispose/blend and caller-provided output capacity.
  Rejects palette/16-bit/Adam7 requests explicitly and enforces the APNG
  geometry/frame/total-pixel ceilings.  Added
  `quirewise_png_apng_encode_test`, including deterministic-byte,
  independent-fixture, default-image, colour-type, error and capacity tests.
- Native 16-bit PNG sample API: `QwPngImage16`,
  `QwPngPixel16Format`, `qwpng_decode16`/`qwpng_decode16_ex`,
  `qwpng_image16_release`, `qwpng_gray16_bound`, `qwpng_gray_alpha16_bound`,
  `qwpng_rgb16_bound`, `qwpng_rgba16_bound`, and
  `qwpng_encode_gray16`/`qwpng_encode_gray_alpha16`/`qwpng_encode_rgb16`/
  `qwpng_encode_rgba16`.  Decode accepts only 16-bit PNGs (non-16-bit returns
  `UNSUPPORTED`, never silent reduction), returns host-endian `uint16_t`
  samples, preserves 16-bit tRNS as alpha (gray/RGB promoted to RGBA64), and
  supports multiple IDAT chunks and Adam7.  Encode takes host-endian samples
  and writes big-endian 16-bit PNG samples, filter 0, one IDAT,
  non-interlaced; the base writers emit no tRNS/ancillary output.  Added
  `quirewise_png_16bit_test` and five independent fixtures under
  `tests/data/png/native16/` (gray/tRNS, RGB/tRNS, multi-IDAT RGBA,
  gray+alpha, Adam7 gray), including exact byte-order, limits, errors and
  round-trip checks.
- Native 16-bit APNG writer: `QwPngApngEncode16Frame`/
  `QwPngApngEncode16Options`, `qwpng_apng_encode16_bound` and
  `qwpng_apng_encode16`.  Same default-image participation, loop,
  delay/dispose/blend and deterministic-output rules as the 8-bit APNG
  writer, with host-endian `uint16_t` input and big-endian 16-bit PNG
  samples (colour types 0/4/2/6), one IDAT/fdAT per image, no palette/
  Adam7/ancillary output (tRNS was added later).  Added
  `quirewise_png_apng_encode16_test` and the
  independent `native16/apng-two-frame-rgba16.apng` fixture.
- APNG writers now accept `max_fdat_payload`: zero keeps one fdAT per frame;
  a non-zero value splits each frame's compressed payload into consecutive
  fdAT chunks (incrementing sequence numbers) of at most that many bytes.
  Applies to both 8-bit and native-16-bit writers; IDAT is never split.
  Added multi-fdAT coverage to `quirewise_png_apng_encode_test` and
  `quirewise_png_apng_encode16_test`.
- Optional tRNS output for static 8/16-bit gray/RGB encoders:
  `qwpng_gray8_trns_bound`/`qwpng_rgb8_trns_bound`,
  `qwpng_gray16_trns_bound`/`qwpng_rgb16_trns_bound` and
  `qwpng_encode_gray8_trns`/`qwpng_encode_rgb8_trns`/
  `qwpng_encode_gray16_trns`/`qwpng_encode_rgb16_trns`.  Both APNG writers
  accept `has_transparency`, `transparent_gray` and `transparent_rgb[3]`
  for colour types 0/2.  tRNS is written before IDAT with big-endian
  transparent values; 8-bit writers require values <=255.  Decode readback
  promotes matching gray/RGB pixels to alpha 0 (RGBA32/RGBA64).  Added
  `quirewise_png_trns_encode_test`, covering literal tRNS chunk bytes,
  static/APNG alpha decode, round-trip of the existing native16 tRNS
  fixtures, error cases and capacity handling.
- Adam7 interlaced PNG support in the positional streaming region session
  (`qwpng_stream_session_create` / `qwpng_stream_session_decode`,
  `qwpng_decode_region_stream`).  Each request unfilters all seven pass row
  sequences and writes only the current pass's pixels into the pre-zeroed
  RGBA output, with constant memory and no full compressed stream/frame
  retention.  Window, nearest-neighbour scaling and rational fit semantics are
  unchanged; Adam7 requests scan all passes, keep no checkpoints
  (`resumed=0`, `checkpoints=0`), and report pass-row/source-pixel stats.
  Animated (APNG) streaming remains `UNSUPPORTED`.

### Fixed

- APNG writer zero canvas dimensions now return `INVALID_ARGUMENT` as the
  header's geometry contract states (previously `RESOURCE_LIMIT`);
  dimension/pixel/byte ceilings remain `RESOURCE_LIMIT`.  Added zero-width/
  height tests to both APNG writer suites.
- A failed, cancelled or short read while refilling the streaming read-ahead
  buffer no longer leaves old offset/length metadata describing partially
  overwritten bytes.  A later decode on the same session now reissues real
  reads and reports the reader's actual status instead of a spurious
  `FORMAT` result; a fresh session and OK positive-short retries are unchanged.
  Added permanent regression coverage to `quirewise_png_stream_session_test`.

## [0.10.0] - 2026-12-16

PNG alpha, tRNS and CRC are now real, and the Package owns the codec surface
used by Image and PDF text extraction.

### Added

- `qwpng_probe()` and `qwpng_peek_dimensions()` (structure + CRC validation
  without inflating IDAT).
- `QwPngImage`, `QwPngPixelFormat` (`GRAY8`/`RGB24`/`RGBA32`), `qwpng_decode()`
  and `qwpng_decode_ex()` with `QwPngDecodeLimits`
  (`qwpng_decode_limits_init()`).
- `qwpng_encode_gray_alpha8()`, `qwpng_encode_rgba8()` and
  `qwpng_gray_alpha8_bound()`, `qwpng_rgba8_bound()`; RGBA is written as
  colour type 6 with straight alpha.
- `qwpng_image_release()` for decoded images (NULL/zero/double-release safe).
- `quirewise_png_codec_test` and `quirewise_png_codec_extra_test` covering I00
  samples, tRNS, GA8, Adam7, 16-bit, low-bit, CRC/chunk ordering, bad zlib,
  resource limits, encoder round-trips and the opaque-only `qwpng_decode_rgb8`
  path (split across two files to stay below the 1,500-line file limit).
- CLI `pngcmd decode` writes P7 PAM (`DEPTH 4`, `RGB_ALPHA`) for alpha-bearing
  images, and `pngcmd encode rgba` reads that PAM back.

### Changed

- **Decoder preserves alpha**: gray+alpha, RGBA and tRNS-bearing gray/RGB/indexed
  images decode to straight RGBA32. Transparency is never composited onto white
  and alpha is never dropped. Palette tRNS, gray tRNS and RGB tRNS are honored.
- **CRC validation on every chunk** (including unknown ancillary chunks) and
  strict chunk ordering: IHDR first, PLTE/tRNS before IDAT, consecutive IDAT
  chunks, IEND last with no trailing bytes. Unknown critical chunks and
  unsupported compression/filter/interlace methods return
  `QW_STATUS_ERR_UNSUPPORTED`.
- 16-bit samples are reduced to 8 bits by rounding to nearest; this matches the
  rule Image used before PNG decoding moved to this package.
- Default decoder limits: 32768 per dimension, 20,000,000 pixels, 80,000,000
  decoded bytes, `2 * decoded + 65536` inflated bytes. Encoder limits: 32768
  per dimension, 67,108,864 pixels.
- Encoder errors now distinguish `INVALID_ARGUMENT`, `RESOURCE_LIMIT`,
  `OUT_OF_MEMORY` and `INTERNAL`; a too-small output buffer returns
  `RESOURCE_LIMIT` and resets `out_size`.
- `qwpng_decode_rgb8()` is now documented and implemented as an **opaque-only**
  convenience returning RGB24 (gray replicated to R=G=B); alpha-bearing inputs
  return `QW_STATUS_ERR_UNSUPPORTED` instead of dropping/flattening alpha. It
  returns `QwStatus` (0 = success), not 1/0.
- `QUIREWISE_PNG_ABI_VERSION` bumped to 2 (new declarations and changed
  decode/status behavior). Project version is 0.10.0.
- `zig-release.yml` fetches `quirewise-types` (the header now includes
  `quirewise/types/status.h`) and compiles the new sources.

### Fixed

- Header comments no longer claim "Returns 1 on success" or "0 on malformed";
  every status-returning API documents `QwStatus` (0 = success, negative error).
- README/usage now describe the actual tRNS, alpha and CRC behavior.

### Documentation

- Added the "Extension roadmap (后续扩展清单 / not yet supported)" table to
  README and usage: APNG animation (I09/Image), colour-space/HDR chunks
  (`cHRM`/`gAMA`/`iCCP`/`sBIT`/`sRGB`/`cICP`/`mDCV`/`cLLI`), metadata chunks,
  ancillary ordering, 16-bit output, encoder filter/palette/16-bit/interlace
  and ancillary output, streaming, and MNG/JNG are explicitly not supported.

## [0.9.0] - 2026-12-08

First release as a standalone repository; extracted from `quirewise-base`,
with its DEFLATE dependency split out into `quirewise-deflate` first.

### Added

- Public C API in the `qwpng_` namespace: `qwpng_abi_version`,
  `qwpng_encode_gray8`, `qwpng_encode_rgb8`, the two bound functions,
  `qwpng_decode_rgb8` and `qwpng_free`.
- One combined public header (`quirewise/png/png.h`) instead of the two
  historical headers `png.h` and `png_decode.h`.
- `pngcmd` command line tool (decode to PPM, encode from PGM/PPM).
- CMake package config that declares `find_dependency(QuirewiseDeflate)`.
- Robustness suite over truncations and mutations, and a CLI test that
  cross-checks the IDAT stream with Python's zlib and compares decode output
  against an ImageMagick-produced reference PPM.
- Fixture provenance notes.

### Changed

- The decoder now links `Quirewise::Deflate` instead of calling the host
  package's compression API.
- The encoder/decoder compile warning-free under `-Wall -Wextra -Wpedantic
  -Wshadow -Wstrict-prototypes -Wmissing-prototypes`; two unused locals that
  the stricter flags caught were removed.
