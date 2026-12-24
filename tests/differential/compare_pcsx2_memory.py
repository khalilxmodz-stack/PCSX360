#!/usr/bin/env python3
"""Source-derived load/store differential checks against the pinned PCSX2 R5900 implementation."""
from __future__ import annotations

import random
import re
import subprocess
import sys
from pathlib import Path

from compare_pcsx2_ee_scalar import parse_opcode_table

MASK32 = (1 << 32) - 1
MASK64 = (1 << 64) - 1
MASK128 = (1 << 128) - 1

OPERATIONS = {
    "LDL": 0x1A, "LDR": 0x1B, "LQ": 0x1E, "SQ": 0x1F,
    "LB": 0x20, "LH": 0x21, "LWL": 0x22, "LW": 0x23,
    "LBU": 0x24, "LHU": 0x25, "LWR": 0x26, "LWU": 0x27,
    "SB": 0x28, "SH": 0x29, "SWL": 0x2A, "SW": 0x2B,
    "SDL": 0x2C, "SDR": 0x2D, "SWR": 0x2E, "LD": 0x37,
    "SD": 0x3F,
}

def sign_extend(value: int, bits: int) -> int:
    value &= (1 << bits) - 1
    return (value - (1 << bits) if value & (1 << (bits - 1)) else value) & MASK64

def initial_memory(seed: int) -> bytearray:
    return bytearray((seed * 37 + i * 19 + (i >> 1) * 3) & 0xFF for i in range(64))

def read_le(mem: bytearray, offset: int, width: int) -> int:
    return int.from_bytes(mem[offset:offset + width], "little")

def write_le(mem: bytearray, offset: int, width: int, value: int) -> None:
    mem[offset:offset + width] = int(value & ((1 << (8 * width)) - 1)).to_bytes(width, "little")

def reference(name: str, offset: int, low: int, high: int, seed: int):
    mem = initial_memory(seed)
    original_low, original_high = low & MASK64, high & MASK64
    address = 0x100 + offset
    index = address - 0x100
    exception = None
    badvaddr = 0
    result_low, result_high = original_low, original_high

    if name in ("LH", "LHU", "SH") and address & 1:
        exception = 4 if name in ("LH", "LHU") else 5
    elif name in ("LW", "LWU", "SW") and address & 3:
        exception = 4 if name in ("LW", "LWU") else 5
    elif name in ("LD", "SD") and address & 7:
        exception = 4 if name == "LD" else 5

    if exception is None:
        if name == "LB":
            result_low = sign_extend(mem[index], 8)
        elif name == "LBU":
            result_low = mem[index]
        elif name == "LH":
            result_low = sign_extend(read_le(mem, index, 2), 16)
        elif name == "LHU":
            result_low = read_le(mem, index, 2)
        elif name == "LW":
            result_low = sign_extend(read_le(mem, index, 4), 32)
        elif name == "LWU":
            result_low = read_le(mem, index, 4)
        elif name == "LD":
            result_low = read_le(mem, index, 8)
        elif name == "LWL":
            shift = address & 3
            word = read_le(mem, index & ~3, 4)
            merged = ((low & MASK32) & (0x00FFFFFF >> (shift * 8))) | ((word << (24 - shift * 8)) & MASK32)
            result_low = sign_extend(merged, 32)
        elif name == "LWR":
            shift = address & 3
            word = read_le(mem, index & ~3, 4)
            mask = 0 if shift == 0 else (MASK32 << (32 - shift * 8)) & MASK32
            merged = ((low & MASK32) & mask) | (word >> (shift * 8))
            result_low = sign_extend(merged, 32) if shift == 0 else ((low & 0xFFFFFFFF00000000) | merged)
        elif name == "LDL":
            shift = address & 7
            word = read_le(mem, index & ~7, 8)
            mask = 0x00FFFFFFFFFFFFFF >> (shift * 8)
            result_low = (low & mask) | ((word << (56 - shift * 8)) & MASK64)
        elif name == "LDR":
            shift = address & 7
            word = read_le(mem, index & ~7, 8)
            mask = 0 if shift == 0 else (MASK64 << (64 - shift * 8)) & MASK64
            result_low = (low & mask) | (word >> (shift * 8))
        elif name == "LQ":
            aligned = index & ~0xF
            result_low = read_le(mem, aligned, 8)
            result_high = read_le(mem, aligned + 8, 8)
        elif name == "SB":
            mem[index] = low & 0xFF
        elif name == "SH":
            write_le(mem, index, 2, low)
        elif name == "SW":
            write_le(mem, index, 4, low)
        elif name == "SD":
            write_le(mem, index, 8, low)
        elif name == "SQ":
            aligned = index & ~0xF
            write_le(mem, aligned, 8, low)
            write_le(mem, aligned + 8, 8, high)
        elif name == "SWL":
            shift = address & 3
            aligned = index & ~3
            old = read_le(mem, aligned, 4)
            mask = (0xFFFFFF00 << (shift * 8)) & MASK32
            value = ((low & MASK32) >> (24 - shift * 8)) | (old & mask)
            write_le(mem, aligned, 4, value)
        elif name == "SWR":
            shift = address & 3
            aligned = index & ~3
            old = read_le(mem, aligned, 4)
            mask = 0 if shift == 0 else (1 << (shift * 8)) - 1
            value = (((low & MASK32) << (shift * 8)) & MASK32) | (old & mask)
            write_le(mem, aligned, 4, value)
        elif name == "SDL":
            shift = address & 7
            aligned = index & ~7
            old = read_le(mem, aligned, 8)
            mask = (0xFFFFFFFFFFFFFF00 << (shift * 8)) & MASK64
            value = ((low >> (56 - shift * 8)) | (old & mask)) & MASK64
            write_le(mem, aligned, 8, value)
        elif name == "SDR":
            shift = address & 7
            aligned = index & ~7
            old = read_le(mem, aligned, 8)
            mask = 0 if shift == 0 else (1 << (shift * 8)) - 1
            value = (((low << (shift * 8)) & MASK64) | (old & mask))
            write_le(mem, aligned, 8, value)
    else:
        badvaddr = address

    return exception, result_low & MASK64, result_high & MASK64, bytes(mem).hex(), badvaddr

def main() -> int:
    if len(sys.argv) != 3:
        print("usage: compare_pcsx2_memory.py <probe-executable> <pcsx2-source-root>", file=sys.stderr)
        return 2
    probe, root = Path(sys.argv[1]), Path(sys.argv[2])
    table_path = root / "pcsx2" / "R5900OpcodeTables.cpp"
    impl_path = root / "pcsx2" / "R5900OpcodeImpl.cpp"
    if not probe.is_file() or not table_path.is_file() or not impl_path.is_file():
        raise SystemExit("memory probe or pinned PCSX2 R5900 reference sources are missing")

    tables = table_path.read_text(encoding="utf-8")
    implementation = impl_path.read_text(encoding="utf-8")
    standard = parse_opcode_table(tables, "Standard", 64)
    for name, opcode in OPERATIONS.items():
        if standard[opcode] != name:
            raise SystemExit(f"PCSX2 standard opcode 0x{opcode:02x} is {standard[opcode]}, expected {name}")
        if not re.search(rf"\bvoid\s+{name}\s*\(", implementation):
            raise SystemExit(f"PCSX2 R5900OpcodeImpl.cpp has no {name} implementation")

    rng = random.Random(0x4D454D360)
    inputs, expected = [], []
    for name, opcode in OPERATIONS.items():
        for vector in range(48):
            offset = vector % 16
            low = rng.getrandbits(64)
            high = rng.getrandbits(64)
            seed = (len(inputs) * 13 + vector * 7 + opcode) & 0xFFFFFFFF
            inputs.append(f"{opcode:x} {offset:x} {low:x} {high:x} {seed:x}")
            expected.append((name, reference(name, offset, low, high, seed)))

    completed = subprocess.run([str(probe)], input="\n".join(inputs) + "\n",
                               text=True, capture_output=True, check=False)
    if completed.returncode:
        print(completed.stderr, file=sys.stderr)
        raise SystemExit(f"Memory probe exited with {completed.returncode}")
    rows = completed.stdout.splitlines()
    if len(rows) != len(expected):
        raise SystemExit(f"Memory probe returned {len(rows)} rows, expected {len(expected)}")

    mismatches = []
    for index, (line, (name, wanted)) in enumerate(zip(rows, expected)):
        fields = line.split()
        if len(fields) != 8:
            mismatches.append((index, name, "malformed output", line))
            continue
        status, last_exception = int(fields[0]), int(fields[1])
        pc, epc, badvaddr = (int(x, 16) for x in fields[2:5])
        low, high = int(fields[5], 16), int(fields[6], 16)
        mem = fields[7].lower()
        exception, expected_low, expected_high, expected_mem, expected_bad = wanted
        if exception is None:
            good = status == 0 and pc == 4 and low == expected_low and high == expected_high and mem == expected_mem
        else:
            code = 4 if exception == 4 else 5
            good = status == 2 and last_exception == code and epc == 0 and badvaddr == expected_bad and low == expected_low and high == expected_high and mem == expected_mem
        if not good:
            mismatches.append((index, name, inputs[index], wanted,
                               (status, last_exception, pc, epc, badvaddr, low, high, mem)))
            if len(mismatches) >= 12:
                break

    if mismatches:
        for mismatch in mismatches:
            print("MEMORY DIFF:", mismatch, file=sys.stderr)
        raise SystemExit(f"{len(mismatches)}+ R5900 memory differential mismatch(es)")

    print(f"PCSX2 source-derived memory checks passed: {len(OPERATIONS)} instructions, {len(expected)} vectors")
    print("Reference: pinned PCSX2 R5900OpcodeTables.cpp + R5900OpcodeImpl.cpp")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
