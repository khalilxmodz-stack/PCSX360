#!/usr/bin/env python3
"""Differential checks for the R5900 MMI HI/LO accumulator instructions.

The expected results are independent Python translations of the pinned PCSX2
MMI.cpp routines and their lane assignments. The test seeds HI and LO through
PMTHI/PMTLO before executing a single operation.
"""
from __future__ import annotations

import random
import subprocess
import sys
from pathlib import Path

from compare_pcsx2_mmi import (
    MASK32, MASK64, MASK128, parse_table, strip_cpp_comments,
    make_vectors, signed,
)

MARKER = (0x2233445566778899 << 64) | 0xAABBCCDDEEFF0011

CASES = {
    "MMI2": {
        "PMADDW": 0, "PMSUBW": 4, "PMADDH": 16, "PHMADH": 17,
        "PMSUBH": 20, "PHMSBH": 21, "PMULTW": 12, "PMULTH": 28,
        "PDIVW": 13, "PDIVBW": 29,
    },
    "MMI3": {
        "PMADDUW": 0, "PMULTUW": 12, "PDIVUW": 13,
    },
}

OUTER = {"MMI2": 0x09, "MMI3": 0x29}


def get32(value: int, lane: int) -> int:
    return (value >> (lane * 32)) & MASK32


def set32(value: int, lane: int, word: int) -> int:
    shift = lane * 32
    return (value & ~(MASK32 << shift)) | ((word & MASK32) << shift)


def get64(value: int, lane: int) -> int:
    return (value >> (lane * 64)) & MASK64


def set64(value: int, lane: int, word: int) -> int:
    shift = lane * 64
    return (value & ~(MASK64 << shift)) | ((word & MASK64) << shift)


def signext32(value: int) -> int:
    value &= MASK32
    return value | (MASK64 ^ MASK32 if value & 0x80000000 else 0)


def trunc_div(numerator: int, denominator: int) -> int:
    magnitude = abs(numerator) // abs(denominator)
    return -magnitude if (numerator < 0) != (denominator < 0) else magnitude


def make_result_words(words: list[int]) -> int:
    value = 0
    for index, word in enumerate(words):
        value = set32(value, index, word)
    return value & MASK128


def div_signed32(lhs_bits: int, rhs_bits: int) -> tuple[int, int]:
    lhs = signed(lhs_bits, 32)
    rhs = signed(rhs_bits, 32)
    if rhs == 0:
        quotient = 1 if lhs < 0 else -1
        remainder = lhs
    elif lhs == -(1 << 31) and rhs == -1:
        quotient, remainder = -(1 << 31), 0
    else:
        quotient = trunc_div(lhs, rhs)
        remainder = lhs - quotient * rhs
    return quotient & MASK32, remainder & MASK32


def reference(name: str, rs_lo: int, rs_hi: int, rt_lo: int, rt_hi: int,
              hi: int, lo: int) -> tuple[int, int, int]:
    a = rs_lo | (rs_hi << 64)
    b = rt_lo | (rt_hi << 64)
    aw = [get32(a, i) for i in range(4)]
    bw = [get32(b, i) for i in range(4)]
    ah = [(a >> (16 * i)) & 0xFFFF for i in range(8)]
    bh = [(b >> (16 * i)) & 0xFFFF for i in range(8)]
    hi_words = [get32(hi, i) for i in range(4)]
    lo_words = [get32(lo, i) for i in range(4)]
    rd = MARKER

    if name in ("PMADDW", "PMSUBW"):
        output = [0, 0, 0, 0]
        for pair, source in enumerate((0, 2)):
            lhs = signed(aw[source], 32)
            rhs = signed(bw[source], 32)
            product = lhs * rhs
            if name == "PMADDW":
                combined = product + (signed(hi_words[source], 32) << 32)
                if source == 0 and (bw[source] & 0x7FFFFFFF) in (0, 0x7FFFFFFF) and aw[source] != bw[source]:
                    combined += 0x70000000
            else:
                combined = (signed(hi_words[source], 32) << 32) - product
            high_word = trunc_div(combined, 0xFFFFFFFF) & MASK32
            low_word = (lo_words[source] + (product & MASK32) if name == "PMADDW"
                        else lo_words[source] - (product & MASK32)) & MASK32
            lo = set64(lo, pair, signext32(low_word))
            hi = set64(hi, pair, signext32(high_word))
            output[pair * 2] = low_word
            output[pair * 2 + 1] = high_word
        rd = make_result_words(output)

    elif name in ("PMADDH", "PMSUBH"):
        for lane in range(8):
            product = signed(ah[lane], 16) * signed(bh[lane], 16)
            word_lane = (lane & 1) + (2 if lane >= 4 else 0)
            is_lo = lane < 2 or 4 <= lane < 6
            accumulator = lo if is_lo else hi
            previous = get32(accumulator, word_lane)
            value = (previous + product if name == "PMADDH" else previous - product) & MASK32
            if is_lo:
                lo = set32(lo, word_lane, value)
            else:
                hi = set32(hi, word_lane, value)
        rd = make_result_words([get32(lo, 0), get32(hi, 0), get32(lo, 2), get32(hi, 2)])

    elif name in ("PHMADH", "PHMSBH"):
        for pair in range(4):
            half = pair * 2
            first = signed(ah[half + 1], 16) * signed(bh[half + 1], 16)
            second = signed(ah[half], 16) * signed(bh[half], 16)
            value = first + second if name == "PHMADH" else first - second
            accumulator_is_lo = pair in (0, 2)
            accumulator = lo if accumulator_is_lo else hi
            word = 0 if pair < 2 else 2
            accumulator = set32(accumulator, word, value & MASK32)
            accumulator = set32(accumulator, word + 1, (first if name == "PHMADH" else ~first) & MASK32)
            if accumulator_is_lo:
                lo = accumulator
            else:
                hi = accumulator
        rd = make_result_words([get32(lo, 0), get32(hi, 0), get32(lo, 2), get32(hi, 2)])

    elif name in ("PMULTW", "PMULTUW"):
        products = []
        for lane in (0, 2):
            if name == "PMULTW":
                product = signed(aw[lane], 32) * signed(bw[lane], 32)
            else:
                product = aw[lane] * bw[lane]
            product &= MASK64
            pair = lane // 2
            lo = set64(lo, pair, signext32(product & MASK32))
            hi = set64(hi, pair, signext32((product >> 32) & MASK32))
            products.append(product)
        rd = (products[0] | (products[1] << 64)) & MASK128

    elif name == "PMADDUW":
        products = []
        for pair, source in enumerate((0, 2)):
            accumulator = get32(lo, source) | (get32(hi, source) << 32)
            total = (accumulator + aw[source] * bw[source]) & MASK64
            lo = set64(lo, pair, signext32(total & MASK32))
            hi = set64(hi, pair, signext32(total >> 32))
            products.append(total)
        rd = products[0] | (products[1] << 64)

    elif name == "PMULTH":
        for lane in range(8):
            product = (signed(ah[lane], 16) * signed(bh[lane], 16)) & MASK32
            word_lane = (lane & 1) + (2 if lane >= 4 else 0)
            if lane < 2 or 4 <= lane < 6:
                lo = set32(lo, word_lane, product)
            else:
                hi = set32(hi, word_lane, product)
        rd = make_result_words([get32(lo, 0), get32(hi, 0), get32(lo, 2), get32(hi, 2)])

    elif name == "PDIVW":
        for pair, source in enumerate((0, 2)):
            quotient, remainder = div_signed32(aw[source], bw[source])
            lo = set64(lo, pair, signext32(quotient))
            hi = set64(hi, pair, signext32(remainder))

    elif name == "PDIVUW":
        for pair, source in enumerate((0, 2)):
            if bw[source] == 0:
                quotient = MASK64
                remainder = signext32(aw[source])
            else:
                quotient = signext32(aw[source] // bw[source])
                remainder = signext32(aw[source] % bw[source])
            lo = set64(lo, pair, quotient)
            hi = set64(hi, pair, remainder)

    elif name == "PDIVBW":
        divisor_bits = bh[0]
        divisor = signed(divisor_bits, 16)
        for lane in range(4):
            dividend = signed(aw[lane], 32)
            if aw[lane] == 0x80000000 and divisor_bits == 0xFFFF:
                quotient, remainder = -(1 << 31), 0
            elif divisor != 0:
                quotient = trunc_div(dividend, divisor)
                remainder = dividend - quotient * divisor
            else:
                quotient = 1 if dividend < 0 else -1
                remainder = dividend
            lo = set32(lo, lane, quotient & MASK32)
            hi = set32(hi, lane, remainder & MASK32)

    else:
        raise RuntimeError(f"No accumulator reference implemented for {name}")

    return rd & MASK128, hi & MASK128, lo & MASK128


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: compare_pcsx2_mmi_accumulators.py <probe-executable> <pcsx2-source-root>", file=sys.stderr)
        return 2

    probe = Path(sys.argv[1])
    root = Path(sys.argv[2])
    tables_path = root / "pcsx2" / "R5900OpcodeTables.cpp"
    source_path = root / "pcsx2" / "MMI.cpp"
    if not probe.is_file() or not tables_path.is_file() or not source_path.is_file():
        raise SystemExit("Accumulator probe or pinned PCSX2 reference sources are missing")

    table_source = tables_path.read_text(encoding="utf-8")
    impl = strip_cpp_comments(source_path.read_text(encoding="utf-8"))
    cases: list[tuple[int, int, str]] = []
    for table_name, operations in CASES.items():
        entries = parse_table(table_source, table_name)
        for name, sub in operations.items():
            if entries[sub] != name:
                raise SystemExit(f"PCSX2 {table_name}[{sub}] is {entries[sub]}, expected {name}")
            if name not in impl:
                raise SystemExit(f"PCSX2 MMI.cpp lacks {name}")
            cases.append((OUTER[table_name], sub, name))

    rng = random.Random(0xA66C0FFEE)
    vectors = make_vectors(48, rng)
    edge_accumulators = [
        0,
        MASK128,
        0x7FFFFFFF80000000FFFFFFFF00000001,
        0x00010002000300040005000600070008,
    ]
    inputs: list[str] = []
    expected: list[tuple[str, tuple[int, int, int]]] = []
    for outer, sub, name in cases:
        for index, (rs_lo, rs_hi, rt_lo, rt_hi) in enumerate(vectors):
            hi = edge_accumulators[index % len(edge_accumulators)] if index < 4 else rng.getrandbits(128)
            lo = edge_accumulators[(index + 1) % len(edge_accumulators)] if index < 4 else rng.getrandbits(128)
            inputs.append(
                f"{outer:x} {sub:x} {rs_lo:x} {rs_hi:x} {rt_lo:x} {rt_hi:x} "
                f"{hi & MASK64:x} {hi >> 64:x} {lo & MASK64:x} {lo >> 64:x}"
            )
            expected.append((name, reference(name, rs_lo, rs_hi, rt_lo, rt_hi, hi, lo)))

    completed = subprocess.run([str(probe)], input="\n".join(inputs) + "\n",
                               text=True, capture_output=True, check=False)
    if completed.returncode != 0:
        print(completed.stderr, file=sys.stderr)
        raise SystemExit(f"Accumulator probe exited with {completed.returncode}")

    rows = completed.stdout.splitlines()
    if len(rows) != len(expected):
        raise SystemExit(f"Accumulator probe returned {len(rows)} rows, expected {len(expected)}")

    mismatches = []
    for index, (line, (name, wanted)) in enumerate(zip(rows, expected)):
        fields = line.split()
        if len(fields) != 12:
            mismatches.append((index, name, "malformed output", line))
            continue
        status = int(fields[0], 10)
        actual = tuple(int(value, 16) for value in fields[6:12])
        wanted_values = (
            wanted[0] & MASK64, wanted[0] >> 64,
            wanted[1] & MASK64, wanted[1] >> 64,
            wanted[2] & MASK64, wanted[2] >> 64,
        )
        if status != 0 or actual != wanted_values:
            mismatches.append((index, name, inputs[index], wanted_values, (status, actual)))
            if len(mismatches) >= 12:
                break

    if mismatches:
        for mismatch in mismatches:
            print("ACCUMULATOR DIFF:", mismatch, file=sys.stderr)
        raise SystemExit(f"{len(mismatches)}+ HI/LO accumulator mismatch(es)")

    print(f"PCSX2 HI/LO differential checks passed: {len(cases)} operations, {len(expected)} vectors")
    print("Reference: pinned PCSX2 R5900OpcodeTables.cpp + MMI.cpp")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
