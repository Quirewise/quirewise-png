# Quirewise PNG capability matrix

PNG package `0.10.0`, ABI **2**.  This matrix is the A4 reference for what
`quirewise-png` owns, what it does not own, and which limits apply.  The
normative API contract is `include/quirewise/png/png.h`; error codes are
mapped in [ERROR-MATRIX.md](ERROR-MATRIX.md); usage examples are in
[usage.md](usage.md).  Statuses: **yes** = implemented and covered by CTest
(plus independent fixtures where noted); **no** = not implemented / not
owned; **partial** = described limitation.  All capabilities are local
first-party C11 (only `Quirewise::Deflate` + `Quirewise::Types`).

## 1. Static PNG decode

| Capability | Status | Notes |
|---|---|---|
| Signature / CRC validation of every chunk | yes | Any CRC mismatch is `FORMAT` (including iCCP/ancillary). |
| Colour types 0, 2, 3, 4, 6 | yes | gray, RGB, indexed, gray+alpha, RGBA. |
| Legal bit depths | yes | type 0: 1/2/4/8/16; type 2, 4, 6: 8/16; type 3: 1/2/4/8. |
| Adam7 interlace (8-bit and 16-bit) | yes | Pass-by-pass decode; interlaced fixtures included. |
| tRNS for gray, RGB, indexed | yes | 8-bit output promoted to `RGBA32`; 16-bit output to `RGBA64`; matching sample gets alpha 0, others max. |
| Indexed palette, out-of-range index | yes | Index outside PLTE is `FORMAT`. |
| Straight alpha (never composited) | yes | `RGBA32`/`RGBA64`; opaque-only helper rejects alpha with `UNSUPPORTED`. |
| Multiple IDAT chunks / empty IDAT | yes | Concatenated; consecutive-IDAT ordering enforced. |
| Chunk ordering & unknown chunks | yes | IHDR first, PLTE/tRNS before IDAT, consecutive IDAT, IEND last/no trailing bytes; unknown critical `UNSUPPORTED`; ancillary CRC-checked then skipped by the tolerant decode path. |
| Colour/metadata chunks in tolerant decode | partial | Skipped after CRC; use `qwpng_meta_*` for strict validation/retention (see §4). |
| 8-bit output | yes | `qwpng_decode`/`_ex`: GRAY8 (gray), RGB24 (RGB/indexed, or gray via `decode_rgb8`), RGBA32 (alpha/tRNS). 16-bit samples rounded to 8 bits; 1/2/4-bit gray scaled exactly. |
| Native 16-bit output | yes | `qwpng_decode16`/`_ex`: only 16-bit inputs (else `UNSUPPORTED`), host-endian `uint16_t`, GRAY16/GRAY_ALPHA32/RGB48/RGBA64, no implicit reduction; 16-bit tRNS, Adam7, multi-IDAT. |
| Default decode limits | yes | 32768 per dimension, 20,000,000 pixels, 80,000,000 decoded bytes, inflated bytes `2*max_decoded_bytes+65536`; overridable with `QwPngDecodeLimits`. |
| Truncation / bad zlib / bad filter | yes | `FORMAT`; outputs zeroed. |
| Unknown compression/filter/interlace method | yes | `UNSUPPORTED`. |
| Progressive/display-time decode | no | Full decode or positional streaming only. |

## 2. Static PNG encode

| Capability | Convenience writers (`qwpng_encode_*8/16[_trns]`) | Generic writer (`qwpng_encode`) |
|---|---|---|
| Gray / gray+alpha / RGB / RGBA | 8-bit and 16-bit (types 0/4/2/6) | 8/16-bit |
| Low-bit gray / palette | no | gray 1/2/4/8 and indexed 1/2/4/8 with PLTE |
| Adam7 | no | yes (8-bit and 16-bit) |
| Row filters | filter 0 only | fixed 0–4 and adaptive 5 (`QW_PNG_FILTER_ADAPTIVE`, min sum of absolute signed bytes, lowest filter wins ties) |
| IDAT chunks | one | one, or split by `idat_chunk_size` (≤ 0x7FFFFFFF) |
| tRNS | optional gray/RGB (`_trns`) | gray/RGB all depths; palette alpha via `palette_alpha_count` |
| Ancillary metadata | no | optional `metadata` (`QwPngMetadata`) embedded with `qwpng_meta_embed` rules/flags |
| Input samples | tight 8-bit bytes or host-endian `uint16_t` | same (unpacked 8-bit samples for depth ≤ 8; `uint16_t` for 16-bit) |
| Precision | exact round-trip; no reduction | exact; low bits packed by the writer |
| Limits | dims ≤ 32768, pixels ≤ 67,108,864 | same |
| Determinism / atomic failure | yes; `out_size=0` on failure, no partial PNG promised | yes; capacity checked before writing |
| Bounds | `qwpng_*_bound` (worst-case Deflate upper bound) | `qwpng_encode_bound` (upper bound incl. worst-case Deflate, derived IDAT count, exact metadata bytes) or 0 on invalid/overflow |

No implicit conversion between sample layouts; invalid colour/depth
combos, palette rules, tRNS rules, sample values and
sizes are `INVALID_ARGUMENT`; size/budget overflow is `RESOURCE_LIMIT`.

## 3. APNG

| Capability | Status | API / notes |
|---|---|---|
| APNG chunk/frame parser | yes | `qwpng_apng_probe/open/close/info/frame_info/timing/frame_png`: acTL/fcTL/fdAT sequence numbers, frame counts, geometry, timing, blend/dispose, default-image participation, ceilings. Valid static PNG returns `UNSUPPORTED`. |
| Per-frame PNG assembly | yes | Frame dimensions, original depth/colour/interlace, PLTE/tRNS, concatenated IDAT/fdAT as one IDAT, IEND. |
| Default image via static decode | yes | `qwpng_decode` returns the default image only. |
| Streaming default image of animated source | yes | `qwpng_stream_session_create` accepts acTL sources and streams IDAT with cancel/retry/budget; post-IDAT fcTL/fdAT drained with CRC checks. |
| Frame-level streaming | yes | `qwpng_apng_frame_stream_create/close/info/timing/decode` + `qwpng_apng_decode_frame_region`: one selected frame (IDAT frame 0 or fdAT frames), default in/out modes, multi-fdAT splits, region/scaled windows, cancel/retry/budget; no compositing. Materialises only the selected frame's compressed PNG bytes. |
| Existing APNG writers | yes | `qwpng_apng_encode` (8-bit) / `qwpng_apng_encode16` (16-bit): colour types 0/2/4/6, filter 0, non-interlaced, one IDAT, optional gray/RGB tRNS, multi-fdAT via `max_fdat_payload`, both default-image modes, loop/timing/dispose/blend; unchanged. |
| Extended APNG writer | yes | `qwpng_apng_encode_ex` + `_bound`: all legal colour/depth combos, palette, Adam7, filters 0–5, split IDAT (`max_idat_payload`) and fdAT (`max_fdat_payload`), tRNS, metadata embedding, both default modes, APNG ceilings, deterministic/bounded/atomic. |
| Composition / blending / dispose / playback scheduling | no | Image owns sequence semantics and canvas composition; PNG returns frame descriptors/streams/PNG. |
| APNG palette/Adam7/etc. in old writers | no | Use `qwpng_apng_encode_ex`; old structs/APIs unchanged for ABI stability. |

APNG ceilings (all writers/parser): max dimension 32768; canvas pixels
20,000,000; canvas bytes 80,000,000; frames 1..4096; total frame pixels
1,000,000,000; `QW_PNG_APNG_MAX_FDAT_PAYLOAD` = 0x7FFFFFFB.  Zero canvas/
frame dimensions are `INVALID_ARGUMENT`; ceiling violations
`RESOURCE_LIMIT`.

## 4. Ancillary metadata and colour configuration

| Chunk | Parsed/validated | Retained | Re-embedded | Notes |
|---|---|---|---|---|
| `cHRM`, `gAMA`, `sBIT`, `sRGB`, `cICP`, `mDCV`, `cLLI` | yes | yes | yes | Raw integer values exposed; length/range/duplicate/order rules; mDCV requires cICP; sBIT ≤ depth (≤8 indexed). |
| `iCCP` | yes | yes | yes | Keyword rules, method 0, zlib inflate within budget, profile ≥128, declared size == inflated, `acsp` signature, profile bytes exposed. |
| `bKGD`, `hIST` | yes | yes | yes | IHDR/PLTE-dependent length, sample/index bounds, hIST == 2×PLTE entries. |
| `pHYs`, `sPLT`, `tIME` | yes | yes | yes | Unit 0/1; sPLT name/depth/entry sizes; tIME ranges. |
| `tEXt`, `zTXt`, `iTXt` | yes | yes | yes | Keyword rules; zTXt method 0; iTXt flag/method/NUL separators/language tag; text decoded (zlib with budget); compressed flag exposed. |
| `eXIf` | yes | yes | yes | TIFF header (II/MM, 42, first IFD offset inside chunk); raw payload preserved. |
| unknown ancillary | yes | yes | yes | Type (4 bytes) + raw payload; needs `QW_PNG_META_BIT(UNKNOWN)` loss authorisation to remove. |
| acTL/fcTL/fdAT, PLTE, tRNS, IDAT, IEND | structural | not metadata | not embedded | Not retained by `qwpng_meta_*`. |

- Limits (`QwPngMetaLimits`): default 4096 chunks, 32 MiB total retained
  bytes (raw payloads + decoded text + inflated ICC), 16 MiB ICC profile,
  8 MiB per decoded text.  Exceeding -> `RESOURCE_LIMIT`.
- Removal (`qwpng_meta_remove`): every kind actually removed must be in
  `allow_loss_mask`; otherwise `INVALID_ARGUMENT`, handle unchanged.  A
  removed iCCP also frees the inflated profile.
- Embedding (`qwpng_meta_embed`): inserts retained chunks into an already
  encoded PNG (static or APNG target): colour/HDR/unknown directly after
  IHDR; bKGD/hIST/pHYs/sPLT/text/eXIf/tIME directly before the first IDAT.
  Payloads byte-identical; pixels/precision untouched.  Target must not
  already contain a carried single-occurrence kind; sBIT/bKGD/hIST must fit
  the target IHDR/PLTE.  Unsafe-to-copy chunks (uppercase fourth type byte)
  require `QW_PNG_META_EMBED_COPY_UNSAFE_CHUNKS`; text/pHYs/eXIf are safe.
  `qwpng_meta_embed_bound` is the exact size or 0; capacity is checked
  before writing.
- Colour management (gamma/ICC/sRGB transform, Table 1 precedence, HDR
  tone mapping, `sBIT` rescaling) and Exif IFD interpretation: **no** (the
  configuration is validated, exposed and preserved; applying it belongs
  to Image/colour).
- `sRGB` + `iCCP` coexistence is accepted (spec says "should not", not an
  error); iTXt text UTF-8 well-formedness is not validated.

## 5. Streaming (positional region decode)

| Capability | Status | Notes |
|---|---|---|
| Non-interlaced static PNG | yes | Read-at callbacks, bounded read-ahead, IDAT extent index, DEFLATE checkpoints every 4 MiB inflated output, early stop at block boundary. |
| Adam7 static PNG | yes | Constant-memory pass scan; no row checkpoints; every region scans all seven passes. |
| Animated APNG default image (IDAT) | yes | Same contract as static; acTL/fcTL/fdAT handled (skip/drain, CRC checked). |
| APNG selected frame | yes | Frame stream API (§3); per-call region/scaled, budgets, cancel/retry. |
| Region / nearest / rational scaled windows | yes | Integer formulas documented in `usage.md`; output straight RGBA8 (16-bit rounded). |
| Budgets | yes | `max_output_bytes`, `max_working_bytes` checked before allocation/write; index limit 10 MiB; session fixed bytes ~1.05 MiB. |
| Cancellation / retry | yes | Cancel callback polled through reads, inflate, rows; failed/cancelled calls publish nothing; same-session retry supported. |
| Progressive/display-time output | no | No row callback/progressive display API. |
| True chunk-lazy streaming for APNG frames | no | Frame stream materialises the selected frame's compressed PNG bytes (via frame assembly); it does not retain decoded pixels. |

## 6. Explicitly out of scope / not yet supported

- MNG/JNG; PNG is single-image (APNG is the animation extension).
- Animation composition, blend/dispose execution, frame scheduling and
  playback; Image owns these.
- Colour transforms, ICC application, HDR tone mapping, sBIT rescaling,
  Exif IFD parsing.
- Progressive/incremental display output; fine-grained per-chunk warning
  list beyond status codes + strict metadata diagnostics.
- Palette/Adam7/filter/multi-IDAT in the legacy APNG writers (use the
  extended writer).
- Other formats (JPEG/WebP/TIFF/etc.) belong to their own packages.

## 7. Test & evidence map

| Area | Suites (PNG-owned, 18 + CLI) |
|---|---|
| Static decode / codec / negative / limits | `quirewise_png_decode_test`, `quirewise_png_codec_test`, `quirewise_png_codec_extra_test`, `quirewise_png_fuzz_smoke`, `quirewise_png_encode_test` |
| Native 16-bit | `quirewise_png_16bit_test`, `quirewise_png_apng_encode16_test` |
| Static/convenience encoders & tRNS | `quirewise_png_encode_test`, `quirewise_png_trns_encode_test`, `quirewise_png_encode_generic_test` |
| APNG parser/frame control & writers | `quirewise_png_apng_test`, `quirewise_png_apng_encode_test`, `quirewise_png_apng_encode16_test`, `quirewise_png_apng_encode_ex_test` |
| APNG streaming (default & frame) | `quirewise_png_stream_session_test`, `quirewise_png_apng_stream_test` |
| Static streaming / Adam7 | `quirewise_png_stream_test`, `quirewise_png_stream_interlaced_test` |
| Metadata / colour configuration | `quirewise_png_metadata_test` + independent fixtures in `tests/data/png/metadata/` |
| CLI | `quirewise_png_tool` |

CTest total = 18 PNG-owned (17 C suites + `quirewise_png_tool`) + 5
source-dir Deflate + 2 source-dir Types = **25**.  Independent fixtures:
`tests/data/png/apng/*`, `native16/*`, `metadata/*` (see
`tests/data/PROVENANCE.md` and `SHA256SUMS`).  Real handwritten/scan PNG
corpora are not part of this package's evidence; colour/scene behaviour
beyond synthetic fixtures is unverified here.

Change control: capability/limit changes must update this matrix, the
header contract, README and affected tests, and be re-reviewed by the
independent verifier; no rule/threshold may be relaxed to pass a consumer.

## 8. Feature traceability (capability → API → errors → tests → evidence)

This table is the A4 close-r1 mapping for the newest surfaces.  "A gate"
means A's own CTest/install/Check; independent review is listed separately
and is not replaced by A's gates.

| Feature | Public API | Error matrix rows | Tests / fixtures | Evidence & review status |
|---|---|---|---|---|
| Metadata / colour configuration (cHRM, gAMA, iCCP, sBIT, sRGB, cICP, mDCV, cLLI, bKGD, hIST, pHYs, sPLT, tEXt, zTXt, iTXt, eXIf, tIME, unknown) | `qwpng_meta_open/_ex/_close/_info/_count/_chunk/_text/_icc_profile/_remove/_embed_bound/_embed`, `QW_PNG_META_EMBED_COPY_UNSAFE_CHUNKS` | §4 (all rows) | `quirewise_png_metadata_test` + 30 independent fixtures under `tests/data/png/metadata/` (4 valid / 26 corrupt) | A1 commit `d99ea5c`; A CTest 22/22, Check passed. B review: **accepted** (`R1-PNG-METADATA-...md` §1, verified via Image metadata wrapper 189/189). |
| Generic static encoder (all colour/depth, palette, tRNS, Adam7, filters, multi-IDAT, metadata) | `qwpng_encode`, `qwpng_encode_bound`, `QwPngEncodeOptions`, `QW_PNG_FILTER_ADAPTIVE` | §2 (generic rows) | `quirewise_png_encode_generic_test` (all 15 combos × interlace 0/1, filters 0–5 hand vectors, multi-IDAT, tRNS, 16-bit metadata), `quirewise_png_16bit_test` | A2 commit `a2beae4`; A CTest 23/23, Check passed. B review: **accepted** (§2, independent decoder 335/335, 14 samples + 3 invalid). |
| APNG default-image (IDAT) streaming of animated sources | `qwpng_stream_session_create`, `qwpng_stream_session_decode`, `qwpng_decode_region_stream`, `qwpng_stream_probe` (animated flag) | §5 (stream rows) | `quirewise_png_stream_session_test` (in-memory acTL fixture + independent `apng/two-frame-rgba.apng`: full/region, cancel/retry, budget, corrupt fdAT) | A3 commit `861afef`; A CTest 23/23, Check passed. B review: **accepted** (§3, 21/21 independent probe). |
| **APNG frame-level streaming** (selected frame; IDAT frame or fdAT-only; multi-fdAT; region/scaled; budget/cancel/retry; corruption diagnostics) | `qwpng_apng_frame_stream_create/_close/_info/_timing/_decode`, `qwpng_apng_decode_frame_region`, `QwPngApngFrameStream` | §5 rows for `qwpng_apng_frame_stream_*` and `qwpng_apng_decode_frame_region` | `quirewise_png_apng_stream_test` (731 lines): `apng/two-frame-rgba.apng` (default participates), `apng/default-static-indexed.apng` (default not animated, PLTE/tRNS), `apng/three-frame-fdat.apng` (3 fdAT-only frames split 3/2/1 chunks, delays 1/10, 2/0, 3/20, dispose 0/1/2, blend 0/1/0, loop 2; SHA-256 in PROVENANCE), `native16/apng-two-frame-rgba16.apng`; region, scaled sampling 2, budgets, cancel + retry, bad fdAT/IDAT CRC, truncation, static→UNSUPPORTED. | Covered by the APNG stream test suite and package build, install and external C11 consumer checks. |
| **Extended APNG writer** (all colour/depth, palette, Adam7, filters 0–5, split IDAT/fdAT, tRNS, metadata embed) | `qwpng_apng_encode_ex_bound`, `qwpng_apng_encode_ex`, `QwPngApngEncodeOptionsEx`, `QwPngApngEncodeFrameEx` | §3 rows for `_ex_bound`/`_ex` | `quirewise_png_apng_encode_ex_test` (931 lines): RGBA8 adaptive + multi-fdAT; indexed 4-bit 9x7 Adam7 PLTE/tRNS default-not-animated with split IDAT (≤8 B) / fdAT (≤5 B); gray16 5x3 Adam7 tRNS; gray4 filters 0–5; metadata (17 chunks) + unsafe-flag refusal; errors/ceilings/atomic capacity. | Covered by the extended APNG writer test suite and package build, install and external C11 consumer checks. |
| **16-bit Adam7** (decode + encode + APNG; with tRNS / metadata) | `qwpng_decode16/_ex`, `qwpng_encode` (`bit_depth=16`, `interlace=1`), `qwpng_apng_encode_ex`; legacy `qwpng_apng_encode16` is non-interlaced and unchanged | §1 `decode16` row, §2 generic/`qwpng_encode` rows, §3 `_ex` row; legacy APNG writer rows note Adam7 unsupported | `quirewise_png_16bit_test` + independent `native16/gray16-adam7-3x3.png`; `quirewise_png_encode_generic_test` (16-bit types 0/2/4/6 with interlace 0/1; RGB48 Adam7 + adaptive + 17 metadata chunks keeps exact samples); `quirewise_png_apng_encode_ex_test` (gray16 5x3 Adam7 tRNS, RGB16 default-not-animated, frame PNG decode16) | A2/A6; A CTest 25/25, Check passed. B independent encoder checks include `ex-rgb16-adam7`/`ex-gray16-trns` (above) and Python decoder 335/335 covering 16-bit/A7 in the accepted `a2beae4` scope. |

Limits/expectations for the three newest surfaces: frame stream
materialises only the selected frame's compressed PNG and never composites;
`qwpng_apng_encode_ex` preserves the legacy writers' structs/behaviour and
limits (APNG ceilings, zero-canvas `INVALID_ARGUMENT`); 16-bit Adam7 is
available on the generic static writer and extended APNG writer, not on the
legacy convenience/APNG writers.
