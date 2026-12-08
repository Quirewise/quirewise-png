# Using quirewise-png

## Add it to a CMake project

```cmake
find_package(QuirewisePng 0.9 CONFIG REQUIRED)
target_link_libraries(my_tool PRIVATE Quirewise::Png)
```

`Quirewise::Png` carries `Quirewise::Deflate` transitively, so linking PNG is
enough once both packages are installed (or both source directories are passed
in).

## Decode

```c
#include "quirewise/png/png.h"

uint8_t *pixels = NULL;
uint32_t width = 0, height = 0;
if (!qwpng_decode_rgb8(data, size, &pixels, &width, &height)) {
    return 0;               /* malformed, unsupported, or CRC mismatch */
}
/* pixels: width * height * 3 bytes, row-major */
qwpng_free(pixels);
```

## Encode

```c
size_t bound = qwpng_rgb8_bound(width, height);
uint8_t *out = malloc(bound);
size_t out_size = 0;
if (!qwpng_encode_rgb8(rgb, width, height, out, bound, &out_size)) { /* ... */ }
```

The encoder writes one IDAT chunk with filter type 0 rows, 8-bit samples, no
alpha, no interlace. That is deliberate: the payloads this package produces are
intermediate rasters inside a document pipeline, not user-facing images.

## Interlace and colour handling on decode

- Adam7 passes are de-interlaced before filtering.
- Palette images are expanded through PLTE/tRNS.
- 1/2/4-bit samples are expanded to 8-bit.
- 16-bit samples are reduced to the high byte.
- A CRC mismatch on any chunk rejects the image.
