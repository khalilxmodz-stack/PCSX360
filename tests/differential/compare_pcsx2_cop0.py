#!/usr/bin/env python3
"""Source-derived COP0 TLB register/probe differential checks."""
from __future__ import annotations

import random
import subprocess
import sys
from pathlib import Path

MASK32 = 0xFFFFFFFF
PAGE_MASK_BITS = 0x01FFE000
LEGAL_PAGE_MASKS = (0x00000000, 0x00006000, 0x0001E000, 0x0007E000,
                    0x001FE000, 0x007FE000, 0x01FFE000)


def tlb_reference(page_mask: int, entry_hi: int, lo0: int, lo1: int,
                  probe_hi: int) -> tuple[int, int, int, int, int]:
    page_mask &= PAGE_MASK_BITS
    entry_hi &= 0xFFFFE0FF
    lo0 &= 0x83FFFFFF
    lo1 &= 0x03FFFFFF

    global_bit = lo0 & lo1 & 1
    read_hi = entry_hi & ~(page_mask | 0x1F00) & MASK32
    read_lo0 = (lo0 & ~0xFC000001) | global_bit
    read_lo1 = (lo1 & ~0x7C000001) | global_bit

    probe_hi &= 0xFFFFE0FF
    pair_mask = page_mask | 0x1FFF
    vpn_match = (entry_hi & ~pair_mask) == (probe_hi & ~pair_mask)
    asid_match = global_bit != 0 or (entry_hi & 0xFF) == (probe_hi & 0xFF)
    index = 0 if vpn_match and asid_match else 0x80000000
    return page_mask, read_hi, read_lo0 & MASK32, read_lo1 & MASK32, index


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: compare_pcsx2_cop0.py <probe-executable> <pcsx2-source-root>", file=sys.stderr)
        return 2
    probe = Path(sys.argv[1])
    root = Path(sys.argv[2])
    source_path = root / "pcsx2" / "COP0.cpp"
    header_path = root / "pcsx2" / "R5900.h"
    if not probe.is_file() or not source_path.is_file() or not header_path.is_file():
        raise SystemExit("COP0 probe or pinned PCSX2 COP0 reference files are missing")

    source = source_path.read_text(encoding="utf-8")
    header = header_path.read_text(encoding="utf-8")
    required = (
        "void TLBR()", "tlb[i].PageMask.Mask << 13",
        "0x1f00", "0xFC000000", "0x7C000000",
        "void TLBP()", "cpuRegs.CP0.n.Index = 0x80000000",
        "tlb[i].isGlobal()", "EntryHi.ASID",
    )
    for token in required:
        if token not in source:
            raise SystemExit(f"Pinned PCSX2 COP0 reference changed; missing {token!r}")
    if "u32\tIndex,    Random,    EntryLo0,  EntryLo1" not in header:
        if "Index,    Random,    EntryLo0,  EntryLo1" not in header:
            raise SystemExit("Pinned PCSX2 CP0 register layout was not found")

    rng = random.Random(0xC0F0EE360)
    cases: list[tuple[int, int, int, int, int]] = []
    for page_mask in LEGAL_PAGE_MASKS:
        for index in range(20):
            vpn = rng.randrange(0, 1 << 19)
            asid = rng.randrange(256)
            entry_hi = ((vpn << 13) | asid) & MASK32
            lo0 = ((rng.randrange(1 << 20) << 6) | 0x6 | (rng.randrange(2)))
            lo1 = ((rng.randrange(1 << 20) << 6) | 0x6 | (rng.randrange(2)))
            # Half of the lookups must match, with an independent ASID/global check.
            if index % 4 == 0:
                probe_vpn = vpn
                probe_asid = (asid + 1) & 0xFF
            elif index % 4 == 1:
                probe_vpn = vpn
                probe_asid = asid
            elif index % 4 == 2:
                probe_vpn = (vpn + (page_mask >> 13) + 1) & 0x7FFFF
                probe_asid = asid
            else:
                probe_vpn = vpn
                probe_asid = asid
                lo0 |= 1
                lo1 |= 1
                probe_asid = (asid + 7) & 0xFF
            probe_hi = ((probe_vpn << 13) | probe_asid) & MASK32
            cases.append((page_mask, entry_hi, lo0, lo1, probe_hi))

    input_text = "".join("%x %x %x %x %x\n" % case for case in cases)
    completed = subprocess.run([str(probe)], input=input_text, text=True,
                               capture_output=True, check=False)
    if completed.returncode != 0:
        print(completed.stderr, file=sys.stderr)
        raise SystemExit(f"COP0 probe exited with {completed.returncode}")

    rows = completed.stdout.splitlines()
    if len(rows) != len(cases):
        raise SystemExit(f"COP0 probe returned {len(rows)} rows, expected {len(cases)}")

    for index, (line, case) in enumerate(zip(rows, cases)):
        fields = line.split()
        if len(fields) != 6:
            raise SystemExit(f"COP0 probe row {index} is malformed: {line}")
        status = int(fields[0], 10)
        actual = tuple(int(value, 16) for value in fields[1:])
        expected = tlb_reference(*case)
        if status != 0 or actual != expected:
            raise SystemExit(
                f"COP0 diff at vector {index}: inputs={case!r}, "
                f"expected={expected!r}, actual_status={status}, actual={actual!r}"
            )

    print(f"PCSX2 source-derived COP0 TLB checks passed: {len(cases)} vectors")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
