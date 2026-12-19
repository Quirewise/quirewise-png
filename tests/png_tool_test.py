#!/usr/bin/env python3
"""End-to-end checks for the pngcmd command line tool."""

from __future__ import annotations

import subprocess
import sys
import tempfile
import zlib
import struct
from pathlib import Path

failures = 0


def check(condition: bool, message: str) -> None:
    global failures
    if not condition:
        print(f"FAIL: {message}", file=sys.stderr)
        failures += 1


def run(tool: Path, *args: str) -> subprocess.CompletedProcess[bytes]:
    return subprocess.run([str(tool), *args], capture_output=True, check=False)


def parse_p6(payload: bytes) -> tuple[int, int, bytes]:
    tokens: list[bytes] = []
    index = 0
    while len(tokens) < 4 and index < len(payload):
        while index < len(payload) and payload[index : index + 1].isspace():
            index += 1
        if payload[index : index + 1] == b"#":
            while index < len(payload) and payload[index : index + 1] != b"\n":
                index += 1
            continue
        start = index
        while index < len(payload) and not payload[index : index + 1].isspace():
            index += 1
        tokens.append(payload[start:index])
    index += 1
    if tokens[:1] != [b"P6"]:
        raise SystemExit("not a P6 PPM")
    return int(tokens[1]), int(tokens[2]), payload[index:]


def parse_pam(payload: bytes) -> tuple[int, int, bytes]:
    lines = payload.split(b"\n")
    header: dict[str, bytes] = {}
    index = 0
    if lines[0] != b"P7":
        raise SystemExit("not a P7 PAM")
    for index in range(1, len(lines)):
        line = lines[index]
        if line == b"ENDHDR":
            index += 1
            break
        key, _, value = line.partition(b" ")
        header[key] = value
    raster = b"\n".join(lines[index:])
    if header.get(b"DEPTH") != b"4" or header.get(b"MAXVAL") != b"255":
        raise SystemExit("unexpected PAM header")
    return int(header[b"WIDTH"]), int(header[b"HEIGHT"]), raster


def make_rgba_png(width: int, height: int, rgba: bytes) -> bytes:
    def chunk(kind: bytes, payload: bytes) -> bytes:
        return (struct.pack(">I", len(payload)) + kind + payload +
                struct.pack(">I", zlib.crc32(kind + payload) & 0xFFFFFFFF))

    raw = bytearray()
    for y in range(height):
        raw.append(0)
        raw += rgba[y * width * 4:(y + 1) * width * 4]
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) +
            chunk(b"IDAT", zlib.compress(bytes(raw), 9)) +
            chunk(b"IEND", b""))


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: png_tool_test.py <pngcmd> <data-dir>", file=sys.stderr)
        return 2
    tool = Path(sys.argv[1])
    data_dir = Path(sys.argv[2])

    version = run(tool, "--version")
    check(version.returncode == 0, "version exits 0")
    check(b"pngcmd" in version.stdout, "version mentions the tool")
    check(run(tool).returncode == 2, "no arguments exit 2")

    with tempfile.TemporaryDirectory(prefix="png-tool-") as temp:
        work = Path(temp)

        sample = data_dir / "sample.png"
        if sample.is_file():
            decoded = work / "sample.ppm"
            result = run(tool, "decode", str(sample), str(decoded))
            check(result.returncode == 0, "decode exits 0")
            if result.returncode == 0:
                width, height, raster = parse_p6(decoded.read_bytes())
                check(len(raster) == width * height * 3,
                      "decoded raster matches the header")
            expected = data_dir / "sample.ppm"
            if expected.is_file():
                check(decoded.read_bytes() == expected.read_bytes(),
                      "decode matches the reference PPM")

        # Encode a generated PPM and decode it back with our own decoder.
        width, height = 5, 7
        raster = bytes(((x * 37 + y * 11 + c * 53) & 0xFF)
                       for y in range(height) for x in range(width)
                       for c in range(3))
        ppm = work / "gen.ppm"
        ppm.write_bytes(b"P6\n%d %d\n255\n" % (width, height) + raster)
        encoded = work / "gen.png"
        result = run(tool, "encode", "rgb", str(ppm), str(encoded))
        check(result.returncode == 0, "encode exits 0")
        if result.returncode == 0:
            payload = encoded.read_bytes()
            check(payload.startswith(b"\x89PNG\r\n\x1a\n"), "PNG signature")
            # The IDAT payload must be a valid zlib stream per the reference.
            idat = b""
            pos = 8
            while pos + 8 <= len(payload):
                length = int.from_bytes(payload[pos:pos + 4], "big")
                kind = payload[pos + 4:pos + 8]
                body = payload[pos + 8:pos + 8 + length]
                if kind == b"IDAT":
                    idat += body
                pos += 12 + length
            try:
                raw = zlib.decompress(idat)
                check(len(raw) == height * (1 + width * 3),
                      "IDAT decompresses to the filtered raster size")
            except zlib.error as error:
                check(False, f"zlib rejected the IDAT stream: {error}")
            decoded = work / "gen.out.ppm"
            if run(tool, "decode", str(encoded), str(decoded)).returncode == 0:
                check(decoded.read_bytes() == ppm.read_bytes(),
                      "encode/decode round trip is byte-exact")

        bogus = work / "bogus.png"
        bogus.write_bytes(b"not a png")
        check(run(tool, "decode", str(bogus), str(work / "x.ppm")).returncode == 4,
              "malformed input exits 4")

        # Alpha is preserved: decode writes PAM (depth 4) and encode reads it.
        rgba = bytes([255, 0, 0, 255, 0, 255, 0, 0, 0, 0, 255, 128])
        alpha_png = work / "alpha.png"
        alpha_png.write_bytes(make_rgba_png(3, 1, rgba))
        alpha_pam = work / "alpha.pam"
        result = run(tool, "decode", str(alpha_png), str(alpha_pam))
        check(result.returncode == 0, "alpha decode exits 0")
        if result.returncode == 0:
            width, height, raster = parse_pam(alpha_pam.read_bytes())
            check(width == 3 and height == 1,
                  "alpha PAM has the expected dimensions")
            check(raster == rgba, "alpha PAM preserves straight RGBA bytes")
            reencoded = work / "alpha-roundtrip.png"
            result = run(tool, "encode", "rgba", str(alpha_pam), str(reencoded))
            check(result.returncode == 0, "rgba encode exits 0")
            if result.returncode == 0:
                payload = reencoded.read_bytes()
                check(payload.startswith(b"\x89PNG\r\n\x1a\n"),
                      "rgba output has PNG signature")
                check(payload[24] == 8 and payload[25] == 6,
                      "rgba output is 8-bit colour type 6")
                alpha2 = work / "alpha2.pam"
                result = run(tool, "decode", str(reencoded), str(alpha2))
                check(result.returncode == 0, "rgba roundtrip decodes")
                if result.returncode == 0:
                    width, height, raster = parse_pam(alpha2.read_bytes())
                    check(width == 3 and height == 1, "rgba roundtrip size")
                    check(raster == rgba,
                          "rgba roundtrip preserves straight alpha")

        # A bad chunk CRC is rejected by the CLI with exit code 4.
        bad_crc = bytearray(make_rgba_png(1, 1, bytes([1, 2, 3, 4])))
        bad_crc[32] ^= 0x5A  # last byte of the IHDR CRC
        bad_png = work / "badcrc.png"
        bad_png.write_bytes(bytes(bad_crc))
        check(run(tool, "decode", str(bad_png),
                  str(work / "badcrc.pam")).returncode == 4,
              "CRC mismatch exits 4")

    if failures:
        print(f"{failures} png tool check(s) failed", file=sys.stderr)
        return 1
    print("png tool checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
