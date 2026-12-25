#!/usr/bin/env python3
"""Compare PCSX360 GS pixel addresses and CLUT maps with pinned PCSX2 GSTables.cpp."""
from __future__ import annotations
import re
import subprocess
import sys
from pathlib import Path


def parse_array(source: str, name: str, rows: int, cols: int) -> list[list[int]]:
    clean = re.sub(r"//[^\n]*", "", source)
    match = re.search(
        rf"\b{re.escape(name)}\s*\[[^\]]+\](?:\s*\[[^\]]+\])?\s*=\s*(\{{.*?\}})\s*;",
        clean, re.S)
    if not match:
        raise RuntimeError(f"PCSX2 reference table not found: {name}")
    values = [int(v) for v in re.findall(r"\d+", match.group(1))]
    if len(values) != rows * cols:
        raise RuntimeError(f"{name}: expected {rows*cols} values, found {len(values)}")
    return [values[r*cols:(r+1)*cols] for r in range(rows)]


def parse_vector(source: str, name: str, count: int) -> list[int]:
    clean = re.sub(r"//[^\n]*", "", source)
    match = re.search(rf"\b{re.escape(name)}\s*\[[^\]]+\]\s*=\s*(\{{.*?\}})\s*;", clean, re.S)
    if not match:
        raise RuntimeError(f"PCSX2 reference table not found: {name}")
    values = [int(v) for v in re.findall(r"\d+", match.group(1))]
    if len(values) != count:
        raise RuntimeError(f"{name}: expected {count} values, found {len(values)}")
    return values


def reference(psm: int, bw: int, x: int, y: int, base: int, tables: dict):
    page_width, page_height = 64, 32
    col_height, col_width = 8, 8
    unit_bytes = 4
    depth = False
    indexed4 = False
    high_shift = None
    if psm in (0x00, 0x01):
        blocks, column = tables["block32"], tables["column32"]
    elif psm in (0x02, 0x32):
        blocks, column = tables["block16"], tables["column16"]
        page_height, col_width, unit_bytes = 64, 16, 2
        depth = psm == 0x32
    elif psm == 0x0A:
        blocks, column = tables["block16s"], tables["column16"]
        page_height, col_width, unit_bytes = 64, 16, 2
    elif psm == 0x3A:
        blocks, column = tables["block16s"], tables["column16"]
        page_height, col_width, unit_bytes = 64, 16, 2
        depth = True
    elif psm == 0x13:
        blocks, column = tables["block8"], tables["column8"]
        page_width, page_height, col_height, col_width, unit_bytes = 128, 64, 16, 16, 1
    elif psm == 0x14:
        blocks, column = tables["block4"], tables["column4"]
        page_width, page_height, col_height, col_width, unit_bytes = 128, 128, 16, 32, 0
        indexed4 = True
    elif psm in (0x30, 0x31):
        blocks, column = tables["block32"], tables["column32"]
        depth = True
    elif psm in (0x1B, 0x24, 0x2C):
        blocks, column = tables["block32"], tables["column32"]
        high_shift = 24 if psm in (0x1B, 0x24) else 28
    else:
        raise RuntimeError(f"unsupported probe PSM {psm:#x}")

    pages_per_row = max(1, bw >> (1 if page_width == 128 else 0))
    page = (y // page_height) * pages_per_row + x // page_width
    sx, sy = x % page_width, y % page_height
    block_id = blocks[sy // col_height][sx // col_width]
    within = column[sy % col_height][sx % col_width]
    block = (base + page * 32 + block_id) & 0x3FFF
    address = block * 256
    if indexed4:
        return (address + within // 2) & 0x3FFFFF, 4, (within & 1) * 4
    if high_shift is not None:
        return (address + within * 4) & 0x3FFFFF, 8 if psm == 0x1B else 4, high_shift
    address += within * unit_bytes
    if depth:
        address ^= 0x1800  # GSLocalMemory.h pixelAddressXor, converted to bytes.
    return address & 0x3FFFFF, unit_bytes * 8, 0


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: compare_pcsx2_gs_swizzle.py PROBE GSTables.cpp", file=sys.stderr)
        return 2
    probe, source_path = sys.argv[1], Path(sys.argv[2])
    source = source_path.read_text(encoding="utf-8")
    tables = {
        "block32": parse_array(source, "_blockTable32", 4, 8),
        "block16": parse_array(source, "_blockTable16", 8, 4),
        "block16s": parse_array(source, "_blockTable16S", 8, 4),
        "block8": parse_array(source, "_blockTable8", 4, 8),
        "block4": parse_array(source, "_blockTable4", 8, 4),
        "column32": parse_array(source, "columnTable32", 8, 8),
        "column16": parse_array(source, "columnTable16", 8, 16),
        "column8": parse_array(source, "columnTable8", 16, 16),
        "column4": parse_array(source, "columnTable4", 16, 32),
    }
    vectors = {
        "T32I8": parse_vector(source, "clutTableT32I8", 128),
        "T32I4": parse_vector(source, "clutTableT32I4", 16),
        "T16I8": parse_vector(source, "clutTableT16I8", 32),
        "T16I4": parse_vector(source, "clutTableT16I4", 16),
    }
    completed = subprocess.run([probe], check=True, text=True, capture_output=True)
    pixel_count = 0
    clut_count = 0
    for line in completed.stdout.splitlines():
        fields = line.split()
        if not fields:
            continue
        if fields[0] == "P":
            _, psm, bw, x, y, byte, bits, shift = fields
            psm, bw, x, y = map(int, (psm, bw, x, y))
            actual = tuple(map(int, (byte, bits, shift)))
            expected = reference(psm, bw, x, y, 0x120, tables)
            pixel_count += 1
            if actual != expected:
                raise AssertionError(
                    f"GS PSM {psm:#x} at ({x},{y}) BW={bw}: "
                    f"PCSX360={actual}, PCSX2={expected}")
        elif fields[0] == "C":
            _, name, index, value = fields
            expected = vectors[name][int(index)]
            if int(value) != expected:
                raise AssertionError(
                    f"CLUT {name}[{index}]: PCSX360={value}, PCSX2={expected}")
            clut_count += 1
    print(f"PCSX2 GS differential PASS: {pixel_count} pixel addresses, {clut_count} CLUT entries")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
