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
| Encoder: non-interlaced, filter 0, one IDAT, 8-bit only | yes |
| Encoder: palette, 16-bit, interlaced output | no |
| APNG animation (acTL/fcTL/fdAT composition) | no — static default image only |
| Multiple images or layers | no — PNG is a single-image format |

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
| APNG animation (4.9, 11.3.6: `acTL`/`fcTL`/`fdAT`) | No animation parsing, frame index, delay, loop count, blend/dispose or frame output. APNG files are decoded as their static PNG default image (`IDAT`) only. | P0 (I09, Image) | Animated PNG is owned by I09/Image. Local `fcTL` frames, multiple `fdAT` chunks, blend/dispose and silent frame drops remain I09 defects; this package does not claim APNG support. |
| Colour-space / HDR chunks (4.3, 11.3.2): `cHRM`, `gAMA`, `iCCP`, `sBIT`, `sRGB`, `cICP`, `mDCV`, `cLLI` | CRC-checked and skipped; no colour management, gamma/ICC/HDR interpretation, Table 1 precedence or metadata output. `cICP`/`mDCV`/`cLLI` are Third Edition HDR chunks. | P1 | Image/PDF currently treat codec bytes as-is; add only with an explicit colour-management owner. |
| Standard ancillary metadata (11.3.3–11.3.5): `tEXt`, `zTXt`, `iTXt`, `bKGD`, `hIST`, `pHYs`, `sPLT`, `eXIf`, `tIME` | CRC-checked and skipped; no metadata API, text decoding or Exif parsing. `eXIf` is a Third Edition chunk. | P1/P2 | Metadata contract not yet defined by I01/I05. |
| Ancillary chunk ordering (5.6, 14.3.2) | Only critical/structural ordering is enforced (IHDR first; PLTE/tRNS before IDAT; consecutive IDAT; IEND last, no trailing bytes). Ordering constraints for known ancillary chunks (e.g. `cHRM`/`cICP`/`gAMA`/`iCCP`/`mDCV`/`cLLI`/`sBIT`/`sRGB` before PLTE/IDAT; `bKGD`/`hIST`/`tRNS` after PLTE; `eXIf`/`pHYs`/`sPLT` before IDAT) are not validated; those chunks are treated as unknown ancillary. | P1/P2 | Decoders may ignore unknown ancillary chunks, but known-chunk ordering conformance is not checked. |
| 16-bit output / sample-depth preservation (6.1, 13.12) | 16-bit samples are rounded to 8 bits; no 16-bit passthrough output and no `sBIT`-based rescaling. | P1 | Image `QwImagePixels` is 8-bit per channel (I01/K8); wider output needs a pixel-contract extension. |
| Encoder: filter selection (9.2, 12.7), multiple IDAT (12.10), palette (11.2.2), 16-bit, Adam7 (8, 12.6) | Encoder is fixed to 8-bit, non-interlaced, filter 0, one IDAT, colour types 0/2/4/6. | P2 | Current document pipeline only needs 8-bit opaque/alpha rasters. |
| Encoder: ancillary chunks (12.9, 12.10.3): `sBIT`, `gAMA`, `sRGB`, `iCCP`, `cICP`, `mDCV`, `cLLI`, `pHYs`, `tEXt`, `tIME`, `eXIf` | Not written. | P2 | Needs metadata/colour contract first. |
| APNG output / MNG / JNG | No APNG writing; MNG/JNG are not PNG (not implemented here; Image MNG is static single-PNG only). | P2 / out of scope | I09 owns sequences. |
| Streaming / progressive display (13.10), incremental decode, fine-grained diagnostics | Whole-buffer decode only; errors are status codes (no per-chunk warnings or partial output). | P2 | Resource limits are enforced up front. |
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

## Licence

Apache-2.0. See [LICENSE](LICENSE) and [SECURITY.md](SECURITY.md).
