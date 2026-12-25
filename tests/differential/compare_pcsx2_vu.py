#!/usr/bin/env python3
"""Compare PCSX360 VU arithmetic to a deterministic float reference.

The script also validates the pinned PCSX2 VU interpreter and GIF source paths
that CI checks out, preventing the reference-source assumptions from drifting.
"""

from __future__ import annotations

import random
import struct
import subprocess
import sys
from pathlib import Path

MASK32 = 0xFFFFFFFF
SIGN32 = 0x80000000
MAX_FINITE = 0x7F7FFFFF
EXP_MASK = 0x7F800000
OPS = (40, 42, 44)  # VADD, VMUL, VSUB
MASKS = (0, 1, 2, 4, 8, 3, 5, 10, 15)
EDGE_BITS = (
    0x00000000, 0x80000000, 0x00000001, 0x007FFFFF,
    0x00800000, 0x3F800000, 0xBF800000, 0x40000000,
    0xC0000000, 0x7F7FFFFF, 0xFF7FFFFF, 0x7F800000,
    0xFF800000, 0x7FC12345, 0xFFC12345, 0x3EAAAAAB,
)


def as_float(bits: int) -> float:
    return struct.unpack("<f", struct.pack("<I", bits & MASK32))[0]


def as_bits(value: float) -> int:
    try:
        return struct.unpack("<I", struct.pack("<f", value))[0]
    except OverflowError:
        return SIGN32 | EXP_MASK if value < 0.0 else EXP_MASK


def vu_float(bits: int) -> float:
    bits &= MASK32
    exponent = bits & EXP_MASK
    if exponent == 0:
        bits &= SIGN32
    elif exponent == EXP_MASK:
        bits = (bits & SIGN32) | MAX_FINITE
    return as_float(bits)


def update_mac_lane(mac: int, lane: int, value: float) -> tuple[int, int]:
    shift = 3 - lane
    bits = as_bits(value)
    exponent = (bits >> 23) & 0xFF
    sign = bits & SIGN32

    if sign:
        mac |= 0x0010 << shift
    else:
        mac &= ~(0x0010 << shift)

    if value == 0.0:
        mac = (mac & ~(0x1100 << shift)) | (0x0001 << shift)
        return mac & MASK32, bits

    if exponent == 0:
        mac = (mac & ~(0x1000 << shift)) | (0x0101 << shift)
        return mac & MASK32, sign

    if exponent == 0xFF:
        mac = (mac & ~(0x0101 << shift)) | (0x1000 << shift)
        return mac & MASK32, sign | MAX_FINITE

    mac &= ~(0x1101 << shift)
    return mac & MASK32, bits


def arithmetic_result(opcode: int, left_bits: int, right_bits: int) -> float:
    left = vu_float(left_bits)
    right = vu_float(right_bits)
    if opcode == 40:
        return as_float(as_bits(left + right))
    if opcode == 42:
        return as_float(as_bits(left * right))
    if opcode == 44:
        return as_float(as_bits(left - right))
    raise AssertionError(f"unmodelled VU opcode {opcode}")


def update_status(mac: int) -> int:
    current = 0
    if mac & 0x000F:
        current |= 0x1
    if mac & 0x00F0:
        current |= 0x2
    if mac & 0x0F00:
        current |= 0x4
    if mac & 0xF000:
        current |= 0x8
    return current


def reference(case: tuple[int, ...]) -> tuple[int, ...]:
    _unit, opcode, mask, *operands = case
    lhs_bits = operands[:4]
    rhs_bits = operands[4:]
    output = [0, 0, 0, 0]
    mac = 0
    sticky = 0

    # Prime each component once, then issue the tested mask. This checks the
    # VF write-mask preservation and PCSX2's per-component MAC clear behavior.
    for issue_mask in (15, mask):
        next_mac = mac
        for lane in range(4):
            if issue_mask & (1 << lane):
                result = arithmetic_result(opcode, lhs_bits[lane], rhs_bits[lane])
                next_mac, output[lane] = update_mac_lane(next_mac, lane, result)
            elif issue_mask != 0:
                next_mac &= ~(0x1111 << (3 - lane))
        mac = next_mac & MASK32
        current = update_status(mac)
        sticky |= current

    status_flags = current | (sticky << 6)
    return (0, mac, status_flags, *output)


def make_cases() -> list[tuple[int, ...]]:
    rng = random.Random(0x56553031)
    vectors: list[tuple[list[int], list[int]]] = []

    for index in range(32):
        left = [EDGE_BITS[(index + lane * 5) % len(EDGE_BITS)] for lane in range(4)]
        right = [EDGE_BITS[(index * 3 + lane * 7 + 1) % len(EDGE_BITS)]
                 for lane in range(4)]
        vectors.append((left, right))

    for _ in range(64):
        left = []
        right = []
        for _lane in range(4):
            a = rng.randrange(0x00800000, 0x7F800000)
            b = rng.randrange(0x00800000, 0x7F800000)
            if rng.getrandbits(1):
                a |= SIGN32
            if rng.getrandbits(1):
                b |= SIGN32
            left.append(a)
            right.append(b)
        vectors.append((left, right))

    cases = []
    for unit in (0, 1):
        for opcode in OPS:
            for mask in MASKS:
                for left, right in vectors:
                    cases.append((unit, opcode, mask, *left, *right))
    return cases


def validate_pcsx2_sources(source_root: Path) -> None:
    interp = source_root / "pcsx2" / "VU1microInterp.cpp"
    vu_ops = source_root / "pcsx2" / "VUops.cpp"
    gif_unit = source_root / "pcsx2" / "Gif_Unit.h"
    for path in (interp, vu_ops, gif_unit):
        if not path.is_file():
            raise SystemExit(f"pinned PCSX2 reference source is missing: {path}")

    interp_text = interp.read_text(encoding="utf-8")
    vu_text = vu_ops.read_text(encoding="utf-8")
    gif_text = gif_unit.read_text(encoding="utf-8")
    checks = (
        (interp_text, "VU1_LOWER_OPCODE[VU->code >> 25]", "VU1 lower decoder dispatch"),
        (interp_text, "VU1_UPPER_OPCODE[VU->code & 0x3f]", "VU1 upper decoder dispatch"),
        (vu_text, "void _vuXGKICK(", "PCSX2 XGKICK entry point"),
        (vu_text, "GetGSPacketSize", "PCSX2 GIF packet-size parser"),
        (vu_text, "TransferGSPacketData", "PCSX2 Path 1 payload transfer"),
        (vu_text, "0x4000 - addr", "PCSX2 VU1 ring boundary handling"),
        (vu_text, "static __fi float _vuOpADD(u32 fs, u32 ft)", "PCSX2 vector ADD arithmetic"),
        (vu_text, "return vuDouble(fs) + vuDouble(ft);", "PCSX2 ADD floating-point operation"),
        (vu_text, "static __fi float _vuOpSUB(u32 fs, u32 ft)", "PCSX2 vector SUB arithmetic"),
        (vu_text, "return vuDouble(fs) - vuDouble(ft);", "PCSX2 SUB floating-point operation"),
        (vu_text, "static __fi float _vuOpMUL(u32 fs, u32 ft)", "PCSX2 vector MUL arithmetic"),
        (vu_text, "return vuDouble(fs) * vuDouble(ft);", "PCSX2 MUL floating-point operation"),
        (vu_text, "applyBinaryMACOp<_vuOpADD, MACOpDst::Fd>(VU);", "PCSX2 ADD MAC and lane-mask path"),
        (vu_text, "applyBinaryMACOp<_vuOpSUB, MACOpDst::Fd>(VU);", "PCSX2 SUB MAC and lane-mask path"),
        (vu_text, "applyBinaryMACOp<_vuOpMUL, MACOpDst::Fd>(VU);", "PCSX2 MUL MAC and lane-mask path"),
        (gif_text, "case GIF_FLG_PACKED:", "GIF PACKED tag handling"),
        (gif_text, "case GIF_FLG_REGLIST:", "GIF REGLIST tag handling"),
        (gif_text, "case GIF_FLG_IMAGE:", "GIF IMAGE tag handling"),
        (gif_text, "len = (nRegs * tag.NLOOP) * 16;", "GIF PACKED length formula"),
        (gif_text, "len = ((nRegs * tag.NLOOP + 1) >> 1) * 16;", "GIF REGLIST length formula"),
        (gif_text, "len = tag.NLOOP * 16;", "GIF IMAGE length formula"),
    )
    for haystack, needle, label in checks:
        if needle not in haystack:
            raise SystemExit(f"pinned PCSX2 source changed: missing {label} ({needle})")


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: compare_pcsx2_vu.py <probe-executable> <pcsx2-source-root>",
              file=sys.stderr)
        return 2

    probe = Path(sys.argv[1])
    source_root = Path(sys.argv[2])
    if not probe.is_file():
        raise SystemExit(f"VU probe executable is missing: {probe}")
    validate_pcsx2_sources(source_root)

    cases = make_cases()
    input_text = "".join(
        " ".join(f"{value:x}" for value in case) + "\n" for case in cases
    )
    completed = subprocess.run(
        [str(probe)],
        input=input_text,
        text=True,
        capture_output=True,
        check=False,
    )
    if completed.returncode != 0:
        print(completed.stderr, file=sys.stderr)
        raise SystemExit(f"VU probe exited with {completed.returncode}")

    rows = completed.stdout.splitlines()
    if len(rows) != len(cases):
        raise SystemExit(f"VU probe returned {len(rows)} rows, expected {len(cases)}")

    mismatches = []
    for index, (case, row) in enumerate(zip(cases, rows)):
        fields = row.split()
        if len(fields) != 7:
            mismatches.append((index, case[:3], "malformed probe output", row))
            continue
        actual = (int(fields[0], 10), *(int(value, 16) for value in fields[1:]))
        expected = reference(case)
        if actual != expected:
            mismatches.append((index, case[:3], case[3:], expected, actual))
            if len(mismatches) >= 16:
                break

    if mismatches:
        for mismatch in mismatches:
            print("VU DIFF:", mismatch, file=sys.stderr)
        raise SystemExit(f"{len(mismatches)}+ VU arithmetic differential mismatch(es)")

    print(f"PCSX2-source-anchored VU checks passed: {len(cases)} cases "
          f"({len(cases) // 2} each for VU0 and VU1)")
    print("Coverage: VADD/VMUL/VSUB, common component masks, FP edge values, "
          "and deterministic random finite operands.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
