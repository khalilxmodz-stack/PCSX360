#!/usr/bin/env python3
"""Source-derived COP1 single-precision differential checks for the EE FPU."""
from __future__ import annotations

import math
import random
import struct
import subprocess
import sys
from pathlib import Path

MASK32 = 0xFFFFFFFF
FCR_DEFAULT = 0x01000001
CONTROL_MASK = 0x0083C078


def f32(value: float) -> float:
    return struct.unpack("<f", struct.pack("<f", value))[0]


def bits_to_float(bits: int) -> float:
    return struct.unpack("<f", struct.pack("<I", bits & MASK32))[0]


def float_to_bits(value: float) -> int:
    return struct.unpack("<I", struct.pack("<f", f32(value)))[0]


def expected_result(function: int, fs_bits: int, ft_bits: int) -> tuple[int, int]:
    fs = bits_to_float(fs_bits)
    ft = bits_to_float(ft_bits)
    result = 0
    fcr = FCR_DEFAULT
    if function == 0x00:
        result = float_to_bits(fs + ft)
    elif function == 0x01:
        result = float_to_bits(fs - ft)
    elif function == 0x02:
        result = float_to_bits(fs * ft)
    elif function == 0x03:
        result = float_to_bits(fs / ft)
    elif function == 0x04:
        result = float_to_bits(math.sqrt(ft))
    elif function == 0x05:
        result = fs_bits & 0x7FFFFFFF
    elif function == 0x06:
        result = fs_bits
    elif function == 0x07:
        result = fs_bits ^ 0x80000000
    elif function == 0x16:
        # PCSX2 calls sqrtf first, then performs a rounded single-precision divide.
        result = float_to_bits(fs / f32(math.sqrt(ft)))
    elif function == 0x28:
        result = float_to_bits(max(fs, ft))
    elif function == 0x29:
        result = float_to_bits(min(fs, ft))
    elif function == 0x30:
        fcr &= ~(1 << 23)
    elif function == 0x32:
        if fs == ft:
            fcr |= 1 << 23
        else:
            fcr &= ~(1 << 23)
    elif function == 0x34:
        if fs < ft:
            fcr |= 1 << 23
        else:
            fcr &= ~(1 << 23)
    elif function == 0x36:
        if fs <= ft:
            fcr |= 1 << 23
        else:
            fcr &= ~(1 << 23)
    else:
        raise ValueError(f"unsupported COP1 function 0x{function:02x}")
    return result & MASK32, fcr & MASK32


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: compare_pcsx2_cop1.py <probe-executable> <pcsx2-source-root>", file=sys.stderr)
        return 2
    probe = Path(sys.argv[1])
    root = Path(sys.argv[2])
    source_path = root / "pcsx2" / "FPU.cpp"
    if not probe.is_file() or not source_path.is_file():
        raise SystemExit("COP1 probe or pinned PCSX2 FPU reference is missing")

    source = source_path.read_text(encoding="utf-8")
    required = (
        "float fpuDouble(u32 f)", "case 0x0:", "case 0x7f800000:",
        "void ADD_S()", "void SUB_S()", "void MUL_S()", "void DIV_S()",
        "void SQRT_S()", "void RSQRT_S()", "void CFC1()", "void C_EQ()",
        "void C_LT()", "void C_LE()", "void MAX_S()", "void MIN_S()",
    )
    for token in required:
        if token not in source:
            raise SystemExit(f"Pinned PCSX2 FPU reference changed; missing {token!r}")

    rng = random.Random(0xC01FEE360)
    functions = (0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
                 0x16, 0x28, 0x29, 0x30, 0x32, 0x34, 0x36)
    control_registers = (0, 16, 31)
    cases: list[tuple[int, int, int, int, int]] = []
    for function in functions:
        for index in range(24):
            left = f32(rng.uniform(-20.0, 20.0))
            right = f32(rng.uniform(0.2, 20.0) if function in (0x03, 0x04, 0x16)
                        else rng.uniform(-20.0, 20.0))
            if abs(right) < 0.05:
                right = 0.5
            left_bits = float_to_bits(left)
            right_bits = float_to_bits(right)
            control = control_registers[index % len(control_registers)]
            cases.append((function, left_bits, right_bits, FCR_DEFAULT, control))

    input_text = "".join("%x %x %x %x %x\n" % case for case in cases)
    completed = subprocess.run([str(probe)], input=input_text, text=True,
                               capture_output=True, check=False)
    if completed.returncode != 0:
        print(completed.stderr, file=sys.stderr)
        raise SystemExit(f"COP1 probe exited with {completed.returncode}")

    rows = completed.stdout.splitlines()
    if len(rows) != len(cases):
        raise SystemExit(f"COP1 probe returned {len(rows)} rows, expected {len(cases)}")

    for index, (line, case) in enumerate(zip(rows, cases)):
        fields = line.split()
        if len(fields) != 5:
            raise SystemExit(f"COP1 probe row {index} is malformed: {line}")
        status = int(fields[0], 10)
        actual_fpr = int(fields[1], 16)
        actual_fcr = int(fields[2], 16)
        actual_cfc1 = int(fields[3], 16)
        actual_pc = int(fields[4], 16)
        function, fs_bits, ft_bits, fcr_seed, control = case
        expected_fpr, expected_fcr = expected_result(function, fs_bits, ft_bits)
        expected_cfc1 = ((expected_fcr & CONTROL_MASK) | FCR_DEFAULT) if control >= 16 else 0x2E30
        expected_pc = 0x80000014
        actual = (actual_fpr, actual_fcr, actual_cfc1, actual_pc)
        expected = (expected_fpr, expected_fcr, expected_cfc1, expected_pc)
        if status != 0 or actual != expected:
            raise SystemExit(
                f"COP1 diff at vector {index}: fn=0x{function:02x} "
                f"fs=0x{fs_bits:08x} ft=0x{ft_bits:08x} control={control}, "
                f"expected={expected!r}, actual_status={status}, actual={actual!r}"
            )

    print(f"PCSX2 source-derived COP1 single-precision checks passed: {len(cases)} vectors")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
