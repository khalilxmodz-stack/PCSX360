#!/usr/bin/env python3
"""Compare a PCSX360 PPM framebuffer with a PCSX2 reference PPM."""
from __future__ import annotations
import argparse
import math
from pathlib import Path


def load_ppm(path: Path):
    data = path.read_bytes()
    pos = 0

    def token():
        nonlocal pos
        while pos < len(data):
            if data[pos] in b" \t\r\n":
                pos += 1
            elif data[pos] == ord("#"):
                while pos < len(data) and data[pos] not in b"\r\n":
                    pos += 1
            else:
                break
        start = pos
        while pos < len(data) and data[pos] not in b" \t\r\n#":
            pos += 1
        if start == pos:
            raise ValueError(f"{path}: invalid PPM header")
        return data[start:pos]

    if token() != b"P6":
        raise ValueError(f"{path}: expected binary P6 PPM")
    width, height, maximum = int(token()), int(token()), int(token())
    if maximum != 255:
        raise ValueError(f"{path}: expected max channel value 255")
    if pos >= len(data) or data[pos] not in b" \t\r\n":
        raise ValueError(f"{path}: missing PPM header separator")
    if data[pos:pos + 2] == b"\r\n":
        pos += 2
    else:
        pos += 1
    pixels = data[pos:]
    expected = width * height * 3
    if len(pixels) != expected:
        raise ValueError(f"{path}: expected {expected} pixel bytes, found {len(pixels)}")
    return width, height, pixels


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("pcsx360_ppm", type=Path)
    parser.add_argument("pcsx2_ppm", type=Path)
    parser.add_argument("--max-mae", type=float, default=8.0,
                        help="maximum accepted mean absolute channel error (default: 8)")
    parser.add_argument("--max-different-pixel-fraction", type=float, default=0.10,
                        help="maximum fraction of pixels differing by more than 8 in any channel")
    args = parser.parse_args()

    w0, h0, a = load_ppm(args.pcsx360_ppm)
    w1, h1, b = load_ppm(args.pcsx2_ppm)
    if (w0, h0) != (w1, h1):
        raise SystemExit(f"image dimensions differ: PCSX360={w0}x{h0}, PCSX2={w1}x{h1}")

    total = len(a)
    absolute_error = sum(abs(x - y) for x, y in zip(a, b))
    mae = absolute_error / total
    bad_pixels = 0
    pixels = w0 * h0
    squared_error = 0
    for i in range(0, total, 3):
        delta = [abs(a[i + c] - b[i + c]) for c in range(3)]
        squared_error += sum(d * d for d in delta)
        if max(delta) > 8:
            bad_pixels += 1
    bad_fraction = bad_pixels / pixels
    mse = squared_error / total
    psnr = float("inf") if mse == 0 else 10.0 * math.log10((255.0 * 255.0) / mse)

    print(f"frame: {w0}x{h0}")
    print(f"mean absolute channel error: {mae:.4f}")
    print(f"PSNR: {psnr:.2f} dB")
    print(f"pixels with any channel error > 8: {bad_fraction:.2%}")
    if mae > args.max_mae or bad_fraction > args.max_different_pixel_fraction:
        print("GS visual comparison: FAIL")
        return 1
    print("GS visual comparison: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
