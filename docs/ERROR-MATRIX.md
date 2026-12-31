# Quirewise PNG error and failure matrix

PNG package `0.10.0`, ABI **2**.  Companion to
[CAPABILITY-MATRIX.md](CAPABILITY-MATRIX.md) and the normative contract in
`include/quirewise/png/png.h`.  Every status-returning function uses
`QwStatus`: **`QW_STATUS_OK` (0) is success**; every failure is a negative
code (success is never 1).  `qwpng_probe` / `qwpng_apng_probe` are boolean
predicates (1/0) and return no status.

Status codes used by this package (from `quirewise/types/status.h`):

| Code | Value | Meaning here |
|---|---|---|
| `QW_STATUS_ERR_INVALID_ARGUMENT` | -1 | Caller argument/structure/geometry/colour/parameter error, including unauthorised metadata removal or embedding an unsafe chunk without the flag. |
| `QW_STATUS_ERR_OUT_OF_MEMORY` | -2 | Allocation failure (including temporary encoder/decoder buffers). |
| `QW_STATUS_ERR_IO` | -3 | Streaming reader callback failed / short read before EOF (stream path only). |
| `QW_STATUS_ERR_FORMAT` | -4 | Input is not a valid PNG/APNG/frame stream: bad signature, CRC, chunk ordering, truncation, bad zlib/filter, palette index, malformed known metadata chunk, corrupt frame data. |
| `QW_STATUS_ERR_UNSUPPORTED` | -5 | Valid but not supported by this entry point: unknown critical chunk, unknown compression/filter/interlace method, static PNG passed to APNG-only API, non-16-bit input to `decode16`, alpha-bearing input to `decode_rgb8`, absent iCCP in `qwpng_meta_icc_profile`. |
| `QW_STATUS_ERR_RESOURCE_LIMIT` | -11 | A documented ceiling/budget/capacity is exceeded (dimensions, pixels, decoded/inflated bytes, output capacity, APNG frame/pixel ceilings, metadata limits, stream index/output/working budgets, chunk-size overflow). |
| `QW_STATUS_ERR_CANCELLED` | -12 | Cancellation callback requested stop (streaming/frame decode; never a partial success). |
| `QW_STATUS_ERR_INTERNAL` | -14 | Unexpected internal encoder/Deflate/write failure (should be unreachable for validated options). |

Output contracts on failure (apply to every entry point below unless noted):
pointer outputs (`out_image`, `out_image16`, metadata/chunk/text/info
structs, `*out_png`, `*out_pixels`, `*out_stream`, out stats) are zeroed or
set to NULL; `*out_size` is **0**; caller input buffers are never modified;
the encoder/embedder only writes after validation and capacity checks, so
no partial PNG/APNG is promised.  Decoders publish pixels only on success.

## 1. Probe, peek and static decode

| API | Success | Failure codes and conditions |
|---|---|---|
| `qwpng_probe` | 1 if first 8 bytes are the PNG signature | 0 otherwise (no status; short/NULL input is 0). |
| `qwpng_peek_dimensions` | OK, outputs set | `INVALID_ARGUMENT` (NULL data/out or size 0 — outputs zeroed); `FORMAT` (bad signature, truncated chunk, CRC mismatch of any chunk, bad chunk type, IHDR/PLTE/tRNS/IDAT/IEND ordering or lengths, missing IDAT/IEND, trailing bytes); `UNSUPPORTED` (unknown critical chunk; nonzero compression/filter method; interlace > 1). No resource limits applied. `*out_width/height` stay 0 on failure. |
| `qwpng_decode`, `qwpng_decode_ex` | OK, `QwPngImage` owned by caller | `INVALID_ARGUMENT` (NULL data/image or size 0; bad `limits->struct_size`); `FORMAT` (all `peek` format errors plus bad zlib/Adler, bad filter, row/raw length mismatch, palette index outside PLTE); `UNSUPPORTED` (as `peek`); `RESOURCE_LIMIT` (width/height, pixel, decoded-byte or inflated-byte limits; overflow); `OUT_OF_MEMORY`. Output zeroed on failure. |
| `qwpng_decode_rgb8` | OK, malloc RGB24 | `INVALID_ARGUMENT` (NULL out pointers/data/size 0); `UNSUPPORTED` when the image carries alpha in any form (type 4/6, tRNS on gray/RGB/indexed) — never flattened; otherwise `decode` errors (`FORMAT`/`UNSUPPORTED`/`RESOURCE_LIMIT`/`OUT_OF_MEMORY`). `*out_pixels=NULL`, widths 0 on failure. |
| `qwpng_decode16`, `qwpng_decode16_ex` | OK, host-endian `uint16_t` samples | `INVALID_ARGUMENT` (as `decode`); `UNSUPPORTED` (IHDR bit depth != 16, or non-16-bit colour type such as indexed; unknown critical/methods); `FORMAT` (as `decode`; palette impossible); `RESOURCE_LIMIT` (limits apply to native output bytes `count*sizeof(uint16_t)` and inflated bytes); `OUT_OF_MEMORY`. Output zeroed. |
| `qwpng_image_release`, `qwpng_image16_release`, `qwpng_free` | void | Accept NULL / zeroed / already-released values; no status. |

Tolerant ancillary rule for all decode/peek entry points: known ancillary
chunks are CRC-checked but their payloads are **not** validated (the M7
LIMITED colour contract).  Strict diagnosis is `qwpng_meta_open()`
(§4).  A CRC error in any ancillary chunk (including iCCP) is always
`FORMAT`.

## 2. Static encoders (convenience + generic)

| API | Failure codes and conditions |
|---|---|
| `qwpng_gray8_bound`, `_gray_alpha8_bound`, `_rgb8_bound`, `_rgba8_bound`, `_gray8_trns_bound`, `_rgb8_trns_bound`, `_gray16_bound`, `_gray_alpha16_bound`, `_rgb16_bound`, `_rgba16_bound`, `_gray16_trns_bound`, `_rgb16_trns_bound` | Return 0 for zero/oversized dimensions (per `QW_PNG_DEFAULT_MAX_DIMENSION`), pixels above `QW_PNG_MAX_ENCODE_PIXELS`, or overflow; never a status. |
| `qwpng_encode_gray8`, `_gray_alpha8`, `_rgb8`, `_rgba8` | `INVALID_ARGUMENT` (NULL pixels/out/out_size, zero dimension); `RESOURCE_LIMIT` (dimension/pixel limit, overflow, capacity too small); `OUT_OF_MEMORY`; `INTERNAL` (unexpected Deflate failure). `*out_size=0` on failure. |
| `qwpng_encode_gray8_trns`, `_rgb8_trns`, `_gray16_trns`, `_rgb16_trns` | As above plus `INVALID_ARGUMENT` for transparent values above the sample range (8-bit: >255; 16-bit: any `uint16_t` accepted) or NULL RGB array. |
| `qwpng_encode_gray16`, `_gray_alpha16`, `_rgb16`, `_rgba16` | As the 8-bit convenience writers; input is tight host-endian `uint16_t` samples and output is big-endian samples, filter 0, one IDAT, non-interlaced. |
| `qwpng_encode_bound` | Returns an upper bound, or **0** for NULL options, bad `struct_size`, zero dimensions, illegal colour/depth, illegal interlace/filter, illegal `idat_chunk_size` (> 0x7FFFFFFF), wrong pixel/sample pointer or size, illegal palette/tRNS rules, metadata flags/chunks violation, metadata unsafe chunk without `QW_PNG_META_EMBED_COPY_UNSAFE_CHUNKS`, dimension/pixel/bound overflow. Never a status. |
| `qwpng_encode` (generic static) | `INVALID_ARGUMENT` (all `qwpng_encode_bound` invalids plus sample value out of range, palette index >= palette_entries, NULL pixels/samples/out/out_size, metadata incompatibility surfaced by embed: target already has same single-occurrence kind or sBIT/bKGD/hIST incompatible with target IHDR/PLTE); `RESOURCE_LIMIT` (dimensions/pixels, chunk-size/bound overflow, capacity too small, metadata payload overflow); `OUT_OF_MEMORY`; `INTERNAL` (build/Deflate/write mismatch). Failure: `*out_size=0`; capacity failure leaves the caller buffer untouched. |

## 3. APNG (parser, streaming, writers)

| API | Failure codes and conditions |
|---|---|
| `qwpng_apng_probe` | 1/0 predicate only (signature + acTL before first IDAT/IEND); no validation, no status. |
| `qwpng_apng_open` | `INVALID_ARGUMENT` (NULL data/size/out); `UNSUPPORTED` (valid static PNG without acTL; unknown critical/method errors from the skeleton); `FORMAT` (static skeleton errors, bad acTL/fcTL/fdAT lengths/sequence numbers/frame counts, geometry outside canvas, first participating frame not full canvas, invalid delay/dispose/blend, missing/extra fdAT, malformed frame data, trailing bytes); `RESOURCE_LIMIT` (APNG ceilings: frames > 4096, dimensions > 32768, canvas pixels > 20,000,000, bytes > 80,000,000, total frame pixels > 1,000,000,000, chunk-size overflow). `*out_apng=NULL` on failure. |
| `qwpng_apng_info` | `INVALID_ARGUMENT` (NULL output, bad `struct_size`, NULL handle); output zeroed. |
| `qwpng_apng_frame_info` | `INVALID_ARGUMENT` (NULL output/handle, bad `struct_size`, `frame_index >= num_frames`); output zeroed. |
| `qwpng_apng_timing` | `INVALID_ARGUMENT` (NULL handle or any output pointer, frame index out of range); all outputs zeroed. |
| `qwpng_apng_frame_png` | `INVALID_ARGUMENT` (NULL handle/out/out_size, bad index); `FORMAT` (internal frame assembly failure — unreachable for a validated handle); `RESOURCE_LIMIT` (frame/PNG size overflow); `OUT_OF_MEMORY`. `*out_png=NULL`, `*out_size=0`. |
| `qwpng_apng_encode` / `qwpng_apng_encode16` (legacy writers) | `INVALID_ARGUMENT` (NULL options/out/out_size, bad struct_size, zero canvas/frame, geometry outside canvas, colour type not 0/2/4/6, bit depth != 8 (or != 16 for the 16-bit writer; the 16-bit writer infers it), pixel size mismatch, first frame not full canvas in the participating mode, invalid dispose/blend, `max_fdat_payload > QW_PNG_APNG_MAX_FDAT_PAYLOAD`, invalid `has_transparency`/values above the sample range, metadata n/a); `RESOURCE_LIMIT` (APNG ceilings, frames > 4096, total frame pixels, zlib bound overflow, capacity too small); `OUT_OF_MEMORY`; `INTERNAL` (write-size mismatch). These writers do not support palette/Adam7/filter selection/multi-IDAT/ancillary output. |
| `qwpng_apng_encode_ex_bound` / `qwpng_apng_encode_ex` | `INVALID_ARGUMENT` (NULL options/out/out_size, bad struct_size, zero dims, illegal colour/depth, interlace > 1, filter > 5, default flag > 1, `max_idat_payload > 0x7FFFFFFF`, `max_fdat_payload > QW_PNG_APNG_MAX_FDAT_PAYLOAD`, frame count 0/NULL frames, palette/tRNS rules, frame geometry/dispose/blend, frame 0 not full canvas in the participating mode, pixel/sample pointer or size mismatch, sample value out of range, palette index out of range, metadata flags/chunks/unsafe chunks, target metadata incompatibility); `RESOURCE_LIMIT` (canvas/frame ceilings, total frame pixels, zlib/chunk bound overflow, fdAT payload bound, capacity too small); `OUT_OF_MEMORY`; `INTERNAL` (write-size mismatch); metadata embed errors as §4. A valid static PNG is not relevant here (writer). |

Streaming APIs (static session, stateless region, frame-level stream) are
in §5.

## 4. Metadata and colour configuration

| API | Failure codes and conditions |
|---|---|
| `qwpng_meta_open`, `qwpng_meta_open_ex` | `INVALID_ARGUMENT` (NULL data/size/out; bad `limits->struct_size`); `UNSUPPORTED` (unknown critical chunk from skeleton validation); `FORMAT` (signature/CRC/ordering/truncation skeleton errors **or** strict known-chunk errors: wrong length/value for cHRM/gAMA/iCCP/sBIT/sRGB/cICP/mDCV/cLLI/bKGD/hIST/pHYs/sPLT/tIME; gAMA 0; sBIT 0/> depth; sRGB intent >3; cICP range flag >1; mDCV without cICP; duplicate single-occurrence kind; colour/HDR chunks after PLTE/IDAT; bKGD/hIST/pHYs/sPLT after IDAT; bKGD/hIST without PLTE; bKGD index/value bounds; hIST length != 2*PLTE entries; pHYs unit >1; sPLT name/depth/entry sizes; tIME ranges; invalid text keyword or separators; zTXt/iTXt compression method != 0 or bad iTXt flag; bad zlib stream in zTXt/iTXt/iCCP; ICC profile < 128 bytes/declared size mismatch/missing `acsp`; malformed eXIf TIFF header); `RESOURCE_LIMIT` (chunk count, total retained bytes, ICC profile size, per-text decoded size, payload > 0x7FFFFFFF or overflow); `OUT_OF_MEMORY`. `*out_meta=NULL` on every failure. |
| `qwpng_meta_count` | `INVALID_ARGUMENT` (NULL out or NULL meta); `*out_count=0` on failure. |
| `qwpng_meta_chunk` | `INVALID_ARGUMENT` (NULL out, NULL meta, index >= count, non-zero `struct_size` != sizeof); output zeroed. |
| `qwpng_meta_info` | `INVALID_ARGUMENT` (NULL out, NULL meta, non-zero `struct_size` != sizeof); output zeroed. |
| `qwpng_meta_text` | `INVALID_ARGUMENT` (NULL out, NULL meta, index >= count, bad `struct_size`, chunk is not tEXt/zTXt/iTXt); output zeroed. |
| `qwpng_meta_icc_profile` | `INVALID_ARGUMENT` (NULL out pointers or NULL meta); `UNSUPPORTED` when no iCCP chunk is retained (outputs NULL/0). |
| `qwpng_meta_remove` | `INVALID_ARGUMENT` (NULL meta, bits outside the valid kind range, any actually removed kind not present in `allow_loss_mask`); on failure nothing is changed and `*out_removed=0`. OK with *out_removed=0 for a no-op. |
| `qwpng_meta_embed_bound` | Returns exact output size or **0** for NULL meta, zero png_size, unknown flags, unsafe-to-copy chunk without `QW_PNG_META_EMBED_COPY_UNSAFE_CHUNKS`, payload > 0x7FFFFFFF or size overflow. Never a status. |
| `qwpng_meta_embed` | `INVALID_ARGUMENT` (NULL png/meta/out/out_size, zero png_size, unknown flags, unsafe chunk without flag, target already contains a carried single-occurrence kind, carried sBIT/bKGD/hIST incompatible with target IHDR/PLTE); `FORMAT`/`UNSUPPORTED` from target skeleton validation (`qwpng_peek_dimensions`); `RESOURCE_LIMIT` (size overflow or capacity too small). `*out_size=0`; capacity is checked before writing and no partial output is promised. |

Removal/authorisation semantics: colour/HDR, text, unknown and other
ancillary kinds are never silently stripped.  `sRGB`+`iCCP` coexistence is
allowed; iTXt UTF-8 validity is not checked.

## 5. Streaming and frame-level streaming

Common streaming statuses: `INVALID_ARGUMENT`, `IO`, `FORMAT`,
`UNSUPPORTED`, `RESOURCE_LIMIT`, `CANCELLED`, `OUT_OF_MEMORY`,
`OUT_OF_MEMORY`-class internal failures; successful calls return OK and
fill stats.  Stats are zeroed at the start of every decode call (with
`struct_size` set when the pointer is non-NULL).

| API | Failure codes and conditions |
|---|---|
| `qwpng_stream_probe` | `INVALID_ARGUMENT` (NULL options/out_probe, `struct_size != sizeof(QwPngStreamOptions)`, NULL `read_at`, flags/reserved non-zero, `total_size == 0`); `FORMAT` (bad header/chunk structure up to first IDAT/EOF); `UNSUPPORTED` (unknown critical chunk); `IO`/`CANCELLED` from reads/cancel callback; `RESOURCE_LIMIT` (row-geometry overflow returning working_bytes 0). Probe reports interlaced/animated flags but does not validate the whole stream. |
| `qwpng_stream_session_create` | `INVALID_ARGUMENT` (NULL out; same options checks as probe); `FORMAT` (malformed header; static skeleton conditions up to first IDAT — note post-IDAT CRC/trailing validation happens on decode); `UNSUPPORTED` (unknown critical chunk); `IO` (short read/failed read_at); `CANCELLED` (cancel during open); `RESOURCE_LIMIT` (overflow/row geometry); `OUT_OF_MEMORY`. `*out_session=NULL`. Animated APNG sources are accepted and stream the IDAT default image (acTL/fcTL/fdAT are not animation; post-IDAT fcTL/fdAT are drained and CRC-checked during decode). |
| `qwpng_stream_session_decode`, `qwpng_decode_region_stream` | `INVALID_ARGUMENT` (NULL session/options/out; `struct_size != sizeof(QwPngStreamOptions)`; flags/reserved != 0; read_at NULL or mismatched with session; user/total_size mismatched with session; width/height 0; sampling > 2; sampling 2 with zero scale numerator/denominator or non-zero x/y; x+width or y+height overflow; output size != out_width*out_height*4; region outside source); `RESOURCE_LIMIT` (`max_output_bytes`, `max_working_bytes` checked before allocation; computed peak work 0/overflow); `CANCELLED` (cancel callback in header-independent reads, inflate, rows, sampling); `IO` (short/failed reads); `FORMAT` (bad CRC of consumed IDAT/final chunks, bad zlib/Adler on full drain, truncation, trailing bytes after IEND, missing/malformed end, non-IDAT after IDAT re-entry, unsupported known critical); `UNSUPPORTED` (unknown critical chunk encountered in post-drain); `OUT_OF_MEMORY`. On failure `out_rgba` content is unspecified and must not be published; a later call on the same session may retry. |
| `qwpng_stream_session_index_bytes`, `qwpng_stream_session_plan` | Queries; plan validates its arguments and returns OK with row estimates (see `png.h`); index_bytes returns 0 for NULL. |
| `qwpng_apng_frame_stream_create` | `INVALID_ARGUMENT` (NULL data/size/out, zero size, `frame_index >= num_frames`); `UNSUPPORTED` (valid static PNG without acTL); `FORMAT` (APNG/skeleton/frame data errors, same as `qwpng_apng_open` plus frame assembly); `RESOURCE_LIMIT` (APNG ceilings/frame size, internal session bounds); `OUT_OF_MEMORY`. `*out_stream=NULL` on failure. |
| `qwpng_apng_frame_stream_info` | `INVALID_ARGUMENT` (NULL out, NULL stream, bad `struct_size`); output zeroed. |
| `qwpng_apng_frame_stream_timing` | `INVALID_ARGUMENT` (NULL stream or any output pointer); all outputs zeroed. |
| `qwpng_apng_frame_stream_decode`, `qwpng_apng_decode_frame_region` | Same error matrix as `qwpng_stream_session_decode` except `read_at/user/total_size` in options are ignored and replaced by the frame stream's internal reader; `struct_size` must equal `sizeof(QwPngStreamOptions)`; coordinates are relative to the selected frame's own geometry; frame stats report frame dimensions. On failure stats are zeroed (struct_size set); `qwpng_apng_decode_frame_region` returns create errors (INVALID_ARGUMENT/UNSUPPORTED/FORMAT/RESOURCE_LIMIT/OUT_OF_MEMORY) before decoding. |

## 6. Error precedence and caller rules

- Argument and structure validation runs before allocation/work where
  possible (`INVALID_ARGUMENT` before `OUT_OF_MEMORY`/`RESOURCE_LIMIT`
  except option-size/parameter-dependent bounds).  Resource budgets are
  checked before the corresponding allocation; capacity is checked before
  the encoder writes bytes; strict metadata validation happens before any
  retained buffer is exposed.
- `PROBE` predicates never return status codes; `*_bound` functions return
  0 rather than a status.
- Callers must not treat `LOW`/partial data as success: only `QW_STATUS_OK`
  from a status API (or 1 from a probe) is success.  Streaming callers must
  discard `out_rgba` (and any stats unless OK) after a failed/cancelled
  call; encoder callers must allocate a fresh attempt after `RESOURCE_LIMIT`
  from capacity.
- `UNSUPPORTED` is a valid-input condition to fall back from; `FORMAT` is
  malformed input to reject; `RESOURCE_LIMIT` is a budget/capacity condition;
  `CANCELLED`/`IO` are transient for retry on the same stream session.
- Strict metadata diagnostics are the only API that distinguishes specific
  known-chunk payload errors (all reported as `FORMAT` with outputs
  zeroed/NULL); the tolerant decode path keeps its M7 contract and skips
  known ancillary payloads after CRC.

## 7. Unreachable/internal codes and test coverage

`QW_STATUS_ERR_IO` is produced only by the streaming path (reader callback);
`QW_STATUS_ERR_DECODE`/`EMPTY`/`EXTERNAL_DECODER_REQUIRED`/`SECURITY` are
not produced by this package.  `QW_STATUS_ERR_INTERNAL` should be
unreachable for validated inputs; it is covered by defensive paths and
misuse tests where feasible.  All statuses listed per API are exercised by
the PNG CTest suites (`tests/png_*_test.c`, see
[CAPABILITY-MATRIX.md](CAPABILITY-MATRIX.md) §7) except where a path is
marked unreachable; independent fixture/negative coverage is in
`tests/data/png/` with provenance in `tests/data/PROVENANCE.md`.

## 8. Feature → error-row index (newest surfaces)

| Feature | Error-matrix sections / rows |
|---|---|
| APNG frame-level streaming | §5 `qwpng_apng_frame_stream_create` (INVALID_ARGUMENT / UNSUPPORTED static / FORMAT / RESOURCE_LIMIT / OUT_OF_MEMORY), `_info`/`_timing` (INVALID_ARGUMENT), `qwpng_apng_frame_stream_decode` and `qwpng_apng_decode_frame_region` (same as `qwpng_stream_session_decode`, with frame-relative geometry and ignored read_at/user/total_size). |
| Extended APNG writer (`qwpng_apng_encode_ex[_bound]`) | §3 `qwpng_apng_encode_ex_bound`/`qwpng_apng_encode_ex` row; `INVALID_ARGUMENT` for colour/depth/palette/tRNS/geometry/sample-size/sample-value/metadata-flag violations, `RESOURCE_LIMIT` for APNG ceilings/chunk or bound overflow/capacity, `OUT_OF_MEMORY`, `INTERNAL`, plus §4 embed errors. |
| 16-bit Adam7 | §1 `qwpng_decode16/_ex` (`UNSUPPORTED` only for non-16-bit inputs; Adam7 16-bit inputs are decoded); §2 `qwpng_encode[_bound]` (`interlace=1`, `bit_depth=16` are valid; invalid depth/colour is `INVALID_ARGUMENT`; legacy convenience writers are non-interlaced and have no Adam7 parameter); §3 legacy `qwpng_apng_encode16` has no interlace option, `qwpng_apng_encode_ex` accepts `interlace=1` for 16-bit colour types 0/2/4/6. |
| Metadata / colour configuration | §4 (open/remove/embed rows); tolerant decode keeps its M7 rule (CRC checked, payload skipped — §1 note). |
