# Changelog

All notable changes to this project are documented here. The format follows
Keep a Changelog and the project adheres to Semantic Versioning.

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
