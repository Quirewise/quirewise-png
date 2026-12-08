# Changelog

All notable changes to this project are documented here. The format follows
Keep a Changelog and the project adheres to Semantic Versioning.

## [Unreleased]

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
