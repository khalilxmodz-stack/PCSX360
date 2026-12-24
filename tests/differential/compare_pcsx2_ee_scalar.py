#!/usr/bin/env python3
"""Source-derived differential tests for scalar R5900 integer instructions."""
from __future__ import annotations

import random
import subprocess
import sys
from pathlib import Path

from compare_pcsx2_mmi import MASK32, MASK64, signed, strip_cpp_comments

STANDARD = {
    "ADDI": 0x08, "ADDIU": 0x09, "SLTI": 0x0A, "SLTIU": 0x0B,
    "ANDI": 0x0C, "ORI": 0x0D, "XORI": 0x0E, "LUI": 0x0F,
    "DADDI": 0x18, "DADDIU": 0x19,
}
SPECIAL = {
    "SLL": 0x00, "SRL": 0x02, "SRA": 0x03,
    "SLLV": 0x04, "SRLV": 0x06, "SRAV": 0x07,
    "MOVZ": 0x0A, "MOVN": 0x0B, "SYSCALL": 0x0C, "BREAK": 0x0D,
    "SYNC": 0x0F, "MFHI": 0x10, "MTHI": 0x11, "MFLO": 0x12, "MTLO": 0x13,
    "DSLLV": 0x14, "DSRLV": 0x16, "DSRAV": 0x17,
    "MULT": 0x18, "MULTU": 0x19, "DIV": 0x1A, "DIVU": 0x1B,
    "ADD": 0x20, "ADDU": 0x21, "SUB": 0x22, "SUBU": 0x23,
    "AND": 0x24, "OR": 0x25, "XOR": 0x26, "NOR": 0x27,
    "SLT": 0x2A, "SLTU": 0x2B,
    "DADD": 0x2C, "DADDU": 0x2D, "DSUB": 0x2E, "DSUBU": 0x2F,
    "TGE": 0x30, "TGEU": 0x31, "TLT": 0x32, "TLTU": 0x33,
    "TEQ": 0x34, "TNE": 0x36,
    "DSLL": 0x38, "DSRL": 0x3A, "DSRA": 0x3B,
    "DSLL32": 0x3C, "DSRL32": 0x3E, "DSRA32": 0x3F,
}

MARKER_LO = 0xAABBCCDDEEFF0011
MARKER_HI = 0x2233445566778899


def parse_opcode_table(source: str, table_name: str, size: int) -> list[str]:
    clean = strip_cpp_comments(source)
    import re
    match = re.search(
        rf"(?:static\s+)?const\s+OPCODE\s+tbl_{table_name}\[{size}\]\s*=\s*\{{(.*?)\}}\s*;",
        clean,
        flags=re.S,
    )
    if not match:
        raise RuntimeError(f"Could not locate PCSX2 tbl_{table_name}")
    return [item.strip() for item in match.group(1).split(",") if item.strip()]


def signext32(value: int) -> int:
    value &= MASK32
    return value | (MASK64 ^ MASK32 if value & 0x80000000 else 0)


def trunc_div(lhs: int, rhs: int) -> int:
    magnitude = abs(lhs) // abs(rhs)
    return -magnitude if (lhs < 0) != (rhs < 0) else magnitude


def encode_instruction(name: str, lhs: int, rhs: int, immediate: int,
                       shift: int) -> int:
    if name in STANDARD:
        opcode = STANDARD[name]
        rs = 0 if name == "LUI" else 1
        rt = 3
        return (opcode << 26) | (rs << 21) | (rt << 16) | (immediate & 0xFFFF)

    function = SPECIAL[name]
    if name in ("SLL", "SRL", "SRA", "DSLL", "DSRL", "DSRA",
                "DSLL32", "DSRL32", "DSRA32"):
        rs, rt, rd = 0, 2, 3
    elif name in ("MFHI", "MFLO"):
        rs, rt, rd = 0, 0, 3
    elif name in ("MTHI", "MTLO"):
        rs, rt, rd = 1, 0, 0
    elif name == "SYNC":
        rs, rt, rd = 0, 0, 0
    elif name in ("SYSCALL", "BREAK"):
        rs, rt, rd = 0, 0, 0
    else:
        rs, rt, rd = 1, 2, 3
    return (rs << 21) | (rt << 16) | (rd << 11) | ((shift & 31) << 6) | function


def execute_reference(name: str, lhs_bits: int, rhs_bits: int,
                      immediate: int, shift: int,
                      hi: int, lo: int) -> tuple[int, int, int, int, int, int]:
    # Return: step status, Cause, EPC, GPR3.low, HI.low, LO.low.
    lhs_bits &= MASK64
    rhs_bits &= MASK64
    lhs32 = lhs_bits & MASK32
    rhs32 = rhs_bits & MASK32
    lhs_s32 = signed(lhs32, 32)
    rhs_s32 = signed(rhs32, 32)
    lhs_s64 = signed(lhs_bits, 64)
    rhs_s64 = signed(rhs_bits, 64)
    imm_s = signed(immediate & 0xFFFF, 16)
    rd = MARKER_LO
    cause = 0
    epc = 0
    status = 0

    if name in STANDARD:
        if name in ("ADDI", "ADDIU"):
            result = lhs_s32 + imm_s
            if name == "ADDI" and not (-(1 << 31) <= result < (1 << 31)):
                status, cause, epc = 2, 12 << 2, 8
            else:
                rd = signext32(result)
        elif name == "DADDI":
            result = lhs_s64 + imm_s
            if not (-(1 << 63) <= result < (1 << 63)):
                status, cause, epc = 2, 12 << 2, 8
            else:
                rd = result & MASK64
        elif name == "DADDIU":
            rd = (lhs_bits + imm_s) & MASK64
        elif name == "SLTI":
            rd = 1 if lhs_s64 < imm_s else 0
        elif name == "SLTIU":
            rd = 1 if lhs_bits < (imm_s & MASK64) else 0
        elif name == "ANDI":
            rd = lhs_bits & (immediate & 0xFFFF)
        elif name == "ORI":
            rd = lhs_bits | (immediate & 0xFFFF)
        elif name == "XORI":
            rd = lhs_bits ^ (immediate & 0xFFFF)
        elif name == "LUI":
            rd = signext32((immediate & 0xFFFF) << 16)

    elif name in ("SLL", "SRL", "SRA", "SLLV", "SRLV", "SRAV"):
        amount = shift & 31 if name in ("SLL", "SRL", "SRA") else lhs_bits & 31
        if name in ("SLL", "SLLV"):
            result = (rhs32 << amount) & MASK32
        elif name in ("SRL", "SRLV"):
            result = rhs32 >> amount
        else:
            result = (signed(rhs32, 32) >> amount) & MASK32
        rd = signext32(result)

    elif name in ("DSLLV", "DSRLV", "DSRAV", "DSLL", "DSRL", "DSRA",
                  "DSLL32", "DSRL32", "DSRA32"):
        if name.endswith("32"):
            amount = (shift & 31) + 32
        elif name in ("DSLL", "DSRL", "DSRA"):
            amount = shift & 31
        else:
            amount = lhs_bits & 63
        if name in ("DSLLV", "DSLL", "DSLL32"):
            rd = (rhs_bits << amount) & MASK64
        elif name in ("DSRLV", "DSRL", "DSRL32"):
            rd = rhs_bits >> amount
        else:
            rd = (signed(rhs_bits, 64) >> amount) & MASK64

    elif name in ("ADD", "ADDU", "SUB", "SUBU"):
        result = lhs_s32 + rhs_s32 if name in ("ADD", "ADDU") else lhs_s32 - rhs_s32
        if name in ("ADD", "SUB") and not (-(1 << 31) <= result < (1 << 31)):
            status, cause, epc = 2, 12 << 2, 8
        else:
            rd = signext32(result)

    elif name in ("DADD", "DADDU", "DSUB", "DSUBU"):
        result = lhs_s64 + rhs_s64 if name in ("DADD", "DADDU") else lhs_s64 - rhs_s64
        if name in ("DADD", "DSUB") and not (-(1 << 63) <= result < (1 << 63)):
            status, cause, epc = 2, 12 << 2, 8
        else:
            rd = result & MASK64

    elif name == "AND":
        rd = lhs_bits & rhs_bits
    elif name == "OR":
        rd = lhs_bits | rhs_bits
    elif name == "XOR":
        rd = lhs_bits ^ rhs_bits
    elif name == "NOR":
        rd = (~(lhs_bits | rhs_bits)) & MASK64
    elif name == "SLT":
        rd = 1 if lhs_s64 < rhs_s64 else 0
    elif name == "SLTU":
        rd = 1 if lhs_bits < rhs_bits else 0
    elif name == "MOVZ":
        if rhs_bits == 0:
            rd = lhs_bits
    elif name == "MOVN":
        if rhs_bits != 0:
            rd = lhs_bits
    elif name in ("MFHI", "MFLO"):
        rd = hi if name == "MFHI" else lo
    elif name == "MTHI":
        hi = lhs_bits
    elif name == "MTLO":
        lo = lhs_bits
    elif name in ("MULT", "MULTU"):
        product = (lhs_s32 * rhs_s32) if name == "MULT" else (lhs32 * rhs32)
        product &= MASK64
        lo = signext32(product & MASK32)
        hi = signext32((product >> 32) & MASK32)
        rd = lo
    elif name == "DIV":
        if rhs_s32 == 0:
            quotient = 1 if lhs_s32 < 0 else -1
            remainder = lhs_s32
        elif lhs_s32 == -(1 << 31) and rhs_s32 == -1:
            quotient, remainder = -(1 << 31), 0
        else:
            quotient = trunc_div(lhs_s32, rhs_s32)
            remainder = lhs_s32 - quotient * rhs_s32
        lo = signext32(quotient)
        hi = signext32(remainder)
    elif name == "DIVU":
        if rhs32 == 0:
            lo = MASK64
            hi = signext32(lhs_s32)
        else:
            lo = signext32(lhs32 // rhs32)
            hi = signext32(lhs32 % rhs32)
    elif name in ("TGE", "TGEU", "TLT", "TLTU", "TEQ", "TNE"):
        predicate = {
            "TGE": lhs_s64 >= rhs_s64,
            "TGEU": lhs_bits >= rhs_bits,
            "TLT": lhs_s64 < rhs_s64,
            "TLTU": lhs_bits < rhs_bits,
            "TEQ": lhs_bits == rhs_bits,
            "TNE": lhs_bits != rhs_bits,
        }[name]
        if predicate:
            status, cause, epc = 2, 13 << 2, 8
    elif name == "SYSCALL":
        status, cause, epc = 2, 8 << 2, 8
    elif name == "BREAK":
        status, cause, epc = 2, 9 << 2, 8
    elif name == "SYNC":
        pass
    else:
        raise RuntimeError(f"No scalar reference implemented for {name}")

    return status, cause, epc, rd & MASK64, hi & MASK64, lo & MASK64


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: compare_pcsx2_ee_scalar.py <probe-executable> <pcsx2-source-root>", file=sys.stderr)
        return 2
    probe = Path(sys.argv[1])
    root = Path(sys.argv[2])
    table_path = root / "pcsx2" / "R5900OpcodeTables.cpp"
    if not probe.is_file() or not table_path.is_file():
        raise SystemExit("Scalar probe or pinned PCSX2 opcode table is missing")

    source = table_path.read_text(encoding="utf-8")
    standard_table = parse_opcode_table(source, "Standard", 64)
    special_table = parse_opcode_table(source, "Special", 64)
    for name, opcode in STANDARD.items():
        if standard_table[opcode] != name:
            raise SystemExit(f"PCSX2 standard opcode 0x{opcode:02x} is {standard_table[opcode]}, expected {name}")
    for name, function in SPECIAL.items():
        if special_table[function] != name:
            raise SystemExit(f"PCSX2 SPECIAL function 0x{function:02x} is {special_table[function]}, expected {name}")

    rng = random.Random(0x5900EE360)
    edge_pairs = [
        (0, 0), (1, 1), (0x7FFFFFFF, 1), (0x80000000, 0xFFFFFFFF),
        (0x7FFFFFFFFFFFFFFF, 1), (0x8000000000000000, MASK64),
        (MASK64, 1), (MASK32, 0x7FFFFFFF),
        (0xFFFFFFFF80000000, 0xFFFFFFFFFFFFFFFF),
    ]
    input_lines: list[str] = []
    expected = []
    operations = list(STANDARD) + list(SPECIAL)
    for name in operations:
        for index in range(48):
            if index < len(edge_pairs):
                lhs, rhs = edge_pairs[index]
            else:
                lhs, rhs = rng.getrandbits(64), rng.getrandbits(64)
            immediate = rng.randrange(0x10000)
            shift = rng.randrange(32)
            if name in STANDARD:
                instruction = ((STANDARD[name] << 26) |
                               ((0 if name == "LUI" else 1) << 21) |
                               (3 << 16) | immediate)
            else:
                function = SPECIAL[name]
                if name in ("SLL", "SRL", "SRA", "DSLL", "DSRL", "DSRA",
                            "DSLL32", "DSRL32", "DSRA32"):
                    rs, rt, rd = 0, 2, 3
                elif name in ("MFHI", "MFLO"):
                    rs, rt, rd = 0, 0, 3
                elif name in ("MTHI", "MTLO"):
                    rs, rt, rd = 1, 0, 0
                elif name in ("SYSCALL", "BREAK", "SYNC"):
                    rs, rt, rd = 0, 0, 0
                else:
                    rs, rt, rd = 1, 2, 3
                instruction = (rs << 21) | (rt << 16) | (rd << 11) | (shift << 6) | function

            hi_seed = rng.getrandbits(64)
            lo_seed = rng.getrandbits(64)
            input_lines.append(f"{instruction:x} {lhs:x} {rhs:x} {hi_seed:x} {lo_seed:x}")
            expected.append((name, execute_reference(name, lhs, rhs, immediate, shift, hi_seed, lo_seed)))

    completed = subprocess.run([str(probe)], input="\n".join(input_lines) + "\n",
                               text=True, capture_output=True, check=False)
    if completed.returncode != 0:
        print(completed.stderr, file=sys.stderr)
        raise SystemExit(f"Scalar probe exited with {completed.returncode}")

    output = completed.stdout.splitlines()
    if len(output) != len(expected):
        raise SystemExit(f"Scalar probe returned {len(output)} rows, expected {len(expected)}")

    mismatches = []
    for index, (line, (name, wanted)) in enumerate(zip(output, expected)):
        fields = line.split()
        if len(fields) != 11:
            mismatches.append((index, name, "malformed output", line))
            continue
        status = int(fields[0], 10)
        pc = int(fields[2], 16)
        cause = int(fields[3], 16)
        epc = int(fields[4], 16)
        actual = (status, cause, epc,
                  int(fields[5], 16), int(fields[7], 16), int(fields[9], 16))
        expected_pc = 0x80000180 if wanted[0] == 2 else 12
        if actual != wanted or pc != expected_pc:
            mismatches.append((index, name, input_lines[index],
                               (wanted, expected_pc), (actual, pc)))
            if len(mismatches) >= 12:
                break

    if mismatches:
        for item in mismatches:
            print("SCALAR DIFF:", item, file=sys.stderr)
        raise SystemExit(f"{len(mismatches)}+ scalar R5900 differential mismatch(es)")

    print(f"PCSX2 source-derived scalar R5900 checks passed: {len(operations)} opcodes, {len(expected)} vectors")
    print("Reference: pinned PCSX2 R5900OpcodeTables.cpp scalar instruction tables")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
