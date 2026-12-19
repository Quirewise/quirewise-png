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

## Extension roadmap / 后续扩展清单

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
- Encoder: filter selection (1–4), multiple IDAT, palette, 16-bit, Adam7,
  and ancillary chunk output.
- Streaming/incremental decode and per-chunk diagnostics.

Unsupported features must not be counted as supported; see the README
"Extension roadmap" table for the full list and priorities.
