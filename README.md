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
| Encoder: grayscale 8-bit, RGB 8-bit, non-interlaced, filter 0 | yes |
| Decoder: colour types 0/2/3/4/6 | yes |
| Decoder: bit depths 1/2/4/8/16 | yes |
| Decoder: Adam7 interlace | yes |
| Decoder: tRNS and palette expansion to RGB24 | yes |
| Encoder: alpha, 16-bit, interlaced output | no |
| CRC validation of chunks | yes (decoder rejects mismatches) |

## API

```c
#include "quirewise/png/png.h"

uint8_t *pixels = NULL;
uint32_t width = 0, height = 0;
if (qwpng_decode_rgb8(data, size, &pixels, &width, &height)) {
    /* width * height * 3 bytes, row-major */
    qwpng_free(pixels);
}

size_t bound = qwpng_rgb8_bound(width, height);
qwpng_encode_rgb8(rgb, width, height, out, bound, &out_size);
```

The ABI is versioned through `QUIREWISE_PNG_ABI_VERSION` / `qwpng_abi_version()`.

## Build

```sh
# from a workspace that has quirewise-deflate next to this repo:
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DQUIREWISE_DEFLATE_SOURCE_DIR=../quirewise-deflate
# or, with both packages installed:
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
```

## Command line tool

```sh
pngcmd decode input.png output.ppm
pngcmd encode rgb input.ppm output.png
pngcmd encode gray input.pgm output.png
pngcmd --version
```

Exit codes: `0` ok, `2` usage, `4` format, `5` io, `6` resource.

## Tests

| Suite | What it proves |
|---|---|
| `quirewise_png_encode_test` | encoder output structure: signature, IHDR, single IDAT, CRC; the IDAT stream inflates to the expected filtered raster |
| `quirewise_png_decode_test` | the embedded reference streams (including an Adam7 interlaced one) decode to their expected RGB bytes |
| `quirewise_png_fuzz_smoke` | truncations and mutations never crash and never return a buffer on failure |
| `quirewise_png_tool` | CLI decode matches a reference PPM produced by ImageMagick; encode → decode is byte-exact; Python's zlib accepts our IDAT |

## Licence

MIT. See [LICENSE](LICENSE) and [SECURITY.md](SECURITY.md).
