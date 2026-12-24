#!/usr/bin/env python3
"""Source-derived R5900 branch, jump, link and delay-slot differential tests."""
from __future__ import annotations

import random
import subprocess
import sys
from pathlib import Path

from compare_pcsx2_ee_scalar import parse_opcode_table

MASK64 = (1 << 64) - 1
LINK_MARKER = 0xCAFEBABEDEADBEEF

STANDARD_BRANCHES = {
    "BEQ": (0x04, False), "BNE": (0x05, False),
    "BLEZ": (0x06, False), "BGTZ": (0x07, False),
    "BEQL": (0x14, True), "BNEL": (0x15, True),
    "BLEZL": (0x16, True), "BGTZL": (0x17, True),
}
REGIMM_BRANCHES = {
    "BLTZ": (0, False, False), "BGEZ": (1, False, False),
    "BLTZL": (2, True, False), "BGEZL": (3, True, False),
    "BLTZAL": (16, False, True), "BGEZAL": (17, False, True),
    "BLTZALL": (18, True, True), "BGEZALL": (19, True, True),
}
JUMPS = {"J": 0x02, "JAL": 0x03}
SPECIAL = {"JR": 0x08, "JALR_ZERO": 0x09, "JALR_RA": 0x09}


def signed64(value: int) -> int:
    value &= MASK64
    return value - (1 << 64) if value & (1 << 63) else value


def instruction_for(name: str) -> int:
    if name in STANDARD_BRANCHES:
        opcode, _ = STANDARD_BRANCHES[name]
        rt = 0 if name in ("BLEZ", "BGTZ", "BLEZL", "BGTZL") else 2
        return (opcode << 26) | (1 << 21) | (rt << 16) | 4
    if name in REGIMM_BRANCHES:
        selector, _, _ = REGIMM_BRANCHES[name]
        return (0x01 << 26) | (1 << 21) | (selector << 16) | 4
    if name == "J" or name == "JAL":
        return (JUMPS[name] << 26) | 5 # target = 0x14
    if name == "JR":
        return (1 << 21) | SPECIAL[name]
    if name == "JALR_ZERO":
        return (1 << 21) | SPECIAL[name]
    if name == "JALR_RA":
        return (1 << 21) | (31 << 11) | SPECIAL[name]
    raise RuntimeError(name)


def expected(name: str, lhs: int, rhs: int) -> tuple[int, int, int, int, int]:
    # first-step PC, second-step PC, delay-slot GPR3, fall-through GPR4, r31
    take = True
    likely = False
    link = False
    target = 20

    if name in STANDARD_BRANCHES:
        opcode, likely = STANDARD_BRANCHES[name]
        if name in ("BEQ", "BEQL"):
            take = lhs == rhs
        elif name in ("BNE", "BNEL"):
            take = lhs != rhs
        elif name in ("BLEZ", "BLEZL"):
            take = signed64(lhs) <= 0
        else:
            take = signed64(lhs) > 0
    elif name in REGIMM_BRANCHES:
        selector, likely, link = REGIMM_BRANCHES[name]
        if selector in (0, 2, 16, 18):
            take = signed64(lhs) < 0
        else:
            take = signed64(lhs) >= 0
    elif name in ("J", "JAL"):
        link = name == "JAL"
    elif name in ("JR", "JALR_ZERO", "JALR_RA"):
        link = name == "JALR_RA"
    else:
        raise RuntimeError(name)

    pc_first = 8 if (likely and not take) else 4
    if likely and not take:
        pc_second = 12
        slot = 0
        fallthrough = 66
    else:
        pc_second = target if take else 8
        slot = 55
        fallthrough = 0
    r31 = 8 if link else LINK_MARKER
    return pc_first, pc_second, slot, fallthrough, r31


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: compare_pcsx2_ee_branches.py <probe-executable> <pcsx2-source-root>", file=sys.stderr)
        return 2
    probe = Path(sys.argv[1])
    root = Path(sys.argv[2])
    table_path = root / "pcsx2" / "R5900OpcodeTables.cpp"
    if not probe.is_file() or not table_path.is_file():
        raise SystemExit("Branch probe or pinned PCSX2 opcode tables are missing")

    source = table_path.read_text(encoding="utf-8")
    standard = parse_opcode_table(source, "Standard", 64)
    regimm = parse_opcode_table(source, "RegImm", 32)
    special = parse_opcode_table(source, "Special", 64)

    for name, (opcode, _) in STANDARD_BRANCHES.items():
        if standard[opcode] != name:
            raise SystemExit(f"PCSX2 standard opcode 0x{opcode:02x} is {standard[opcode]}, expected {name}")
    for name, (selector, _, _) in REGIMM_BRANCHES.items():
        if regimm[selector] != name:
            raise SystemExit(f"PCSX2 REGIMM selector {selector} is {regimm[selector]}, expected {name}")
    if special[0x08] != "JR" or special[0x09] != "JALR":
        raise SystemExit("PCSX2 JR/JALR SPECIAL table slots do not match expected layout")

    names = (list(STANDARD_BRANCHES) + list(REGIMM_BRANCHES) +
             ["J", "JAL", "JR", "JALR_ZERO", "JALR_RA"])
    rng = random.Random(0xB12A6C360)
    edge = [
        (0, 0), (1, 1), (1, 2), (MASK64, 0),
        (0x8000000000000000, 0), (0x7FFFFFFFFFFFFFFF, 0),
        (0xFFFFFFFFFFFFFFFE, 0xFFFFFFFFFFFFFFFE),
        (0x7FFFFFFFFFFFFFFF, 0x8000000000000000),
    ]
    inputs = []
    results = []
    for name in names:
        word = instruction_for(name)
        for index in range(48):
            lhs, rhs = edge[index % len(edge)] if index < len(edge) else (
                rng.getrandbits(64), rng.getrandbits(64)
            )
            if name in ("JR", "JALR_ZERO", "JALR_RA"):
                lhs, rhs = 20, 0
            inputs.append(f"{word:x} {lhs:x} {rhs:x}")
            results.append((name, expected(name, lhs, rhs)))

    completed = subprocess.run([str(probe)], input="\n".join(inputs) + "\n",
                               text=True, capture_output=True, check=False)
    if completed.returncode != 0:
        print(completed.stderr, file=sys.stderr)
        raise SystemExit(f"Branch probe exited with {completed.returncode}")
    rows = completed.stdout.splitlines()
    if len(rows) != len(results):
        raise SystemExit(f"Branch probe returned {len(rows)} rows, expected {len(results)}")

    mismatches = []
    for index, (line, (name, wanted)) in enumerate(zip(rows, results)):
        fields = line.split()
        if len(fields) != 7:
            mismatches.append((index, name, "malformed output", line))
            continue
        statuses = (int(fields[0], 10), int(fields[1], 10))
        actual = (
            int(fields[2], 16), int(fields[3], 16), int(fields[4], 16),
            int(fields[5], 16), int(fields[6], 16)
        )
        if statuses != (0, 0) or actual != wanted:
            mismatches.append((index, name, inputs[index], wanted, statuses, actual))
            if len(mismatches) >= 12:
                break

    if mismatches:
        for item in mismatches:
            print("BRANCH DIFF:", item, file=sys.stderr)
        raise SystemExit(f"{len(mismatches)}+ R5900 branch/delay-slot mismatch(es)")

    print(f"PCSX2 source-derived branch checks passed: {len(names)} forms, {len(results)} vectors")
    print("Reference: pinned PCSX2 Standard, REGIMM and SPECIAL opcode tables")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
