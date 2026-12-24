#!/usr/bin/env python3
"""Source-derived MMI differential checks against the pinned PCSX2 interpreter.

This harness verifies the MMI sub-opcode tables against PCSX2 and compares the
PCSX360 probe with independently expressed lane semantics transcribed from the
pinned PCSX2 MMI.cpp implementation. It does not build or execute the complete
PCSX2 desktop application.
"""
from __future__ import annotations

import random
import re
import subprocess
import sys
from pathlib import Path

MASK128 = (1 << 128) - 1
MASK64 = (1 << 64) - 1
MASK32 = (1 << 32) - 1
MASK16 = (1 << 16) - 1
MASK8 = 0xFF

# Operations compared here have input-only semantics or produce their result in
# GPR rd from a reset accumulator. State-dependent arithmetic is added separately.
OPERATIONS = {
    "MMI0": [
        "PADDW", "PSUBW", "PCGTW", "PMAXW",
        "PADDH", "PSUBH", "PCGTH", "PMAXH",
        "PADDB", "PSUBB", "PCGTB",
        "PADDSW", "PSUBSW", "PEXT LW", "PPACW",
        "PADDSH", "PSUBSH", "PEXT LH", "PPACH",
        "PADDSB", "PSUBSB", "PEXT LB", "PPACB", "PEXT5", "PPAC5",
    ],
    "MMI1": [
        "PABSW", "PCEQW", "PMINW", "PADSBH", "PABSH", "PCEQH",
        "PMINH", "PCEQB", "PADDUW", "PSUBUW", "PEXTUW",
        "PADDUH", "PSUBUH", "PEXTUH", "PADDUB", "PSUBUB", "PEXTUB", "QFSRV",
    ],
    "MMI2": [
        "PSLLVW", "PSRLVW", "PMULTW", "PCPYLD", "PINTH", "PAND", "PXOR",
        "PEXEH", "PREVH", "PMULTH", "PEXEW", "PROT3W",
    ],
    "MMI3": [
        "PSRAVW", "PMULTUW", "PCPYUD", "PINTEH", "POR", "PNOR",
        "PEXCH", "PCPYH", "PEXCW",
    ],
}

# A few names are split by whitespace in some upstream code comments only;
# normalize these aliases to the actual function identifiers.
ALIASES = {"PEXT LW": "PEXTLW", "PEXT LH": "PEXTLH", "PEXT LB": "PEXTLB"}


def strip_cpp_comments(source: str) -> str:
    # Remove line comments first: upstream comments may themselves mention /*.
    source = re.sub(r"//.*", "", source)
    return re.sub(r"/\*.*?\*/", "", source, flags=re.S)


def parse_table(source: str, table_name: str) -> list[str]:
    clean = strip_cpp_comments(source)
    match = re.search(
        rf"static\s+const\s+OPCODE\s+tbl_{table_name}\[32\]\s*=\s*\{{(.*?)\}}\s*;",
        clean,
        flags=re.S,
    )
    if not match:
        raise RuntimeError(f"Could not locate PCSX2 tbl_{table_name}")
    return [token.strip() for token in match.group(1).split(",") if token.strip()]


def unpack(value: int, bits: int, count: int) -> list[int]:
    mask = (1 << bits) - 1
    return [(value >> (i * bits)) & mask for i in range(count)]


def pack(lanes: list[int], bits: int) -> int:
    mask = (1 << bits) - 1
    value = 0
    for i, lane in enumerate(lanes):
        value |= (lane & mask) << (i * bits)
    return value & MASK128


def signed(value: int, bits: int) -> int:
    sign = 1 << (bits - 1)
    return value - (1 << bits) if value & sign else value


def clamp(value: int, bits: int) -> int:
    return max(-(1 << (bits - 1)), min((1 << (bits - 1)) - 1, value))


def ref_result(name: str, rs_lo: int, rs_hi: int, rt_lo: int, rt_hi: int, sa: int = 0) -> tuple[int, int]:
    a = (rs_lo & MASK64) | ((rs_hi & MASK64) << 64)
    b = (rt_lo & MASK64) | ((rt_hi & MASK64) << 64)
    aw = unpack(a, 32, 4)
    bw = unpack(b, 32, 4)
    ah = unpack(a, 16, 8)
    bh = unpack(b, 16, 8)
    ab = unpack(a, 8, 16)
    bb = unpack(b, 8, 16)

    if name in ("PADDW", "PSUBW", "PADDUW", "PSUBUW"):
        out = []
        for x, y in zip(aw, bw):
            value = x + y if name in ("PADDW", "PADDUW") else x - y
            if name == "PADDUW":
                value = min(value, MASK32)
            elif name == "PSUBUW":
                value = max(value, 0)
            out.append(value)
        return pack(out, 32) & MASK64, (pack(out, 32) >> 64) & MASK64

    if name in ("PCGTW", "PMAXW", "PCEQW", "PMINW", "PADDSW", "PSUBSW"):
        out = []
        for x, y in zip(aw, bw):
            sx, sy = signed(x, 32), signed(y, 32)
            if name == "PCGTW":
                out.append(MASK32 if sx > sy else 0)
            elif name == "PMAXW":
                out.append(x if sx > sy else y)
            elif name == "PCEQW":
                out.append(MASK32 if x == y else 0)
            elif name == "PMINW":
                out.append(x if sx < sy else y)
            elif name == "PADDSW":
                out.append(clamp(sx + sy, 32))
            else:
                out.append(clamp(sx - sy, 32))
        packed = pack(out, 32)
        return packed & MASK64, packed >> 64

    if name in ("PADDH", "PSUBH", "PCGTH", "PMAXH", "PADDSH", "PSUBSH",
                "PCEQH", "PMINH", "PADDUH", "PSUBUH"):
        out = []
        for x, y in zip(ah, bh):
            sx, sy = signed(x, 16), signed(y, 16)
            if name == "PADDH":
                out.append(x + y)
            elif name == "PSUBH":
                out.append(x - y)
            elif name == "PCGTH":
                out.append(MASK16 if sx > sy else 0)
            elif name == "PMAXH":
                out.append(x if sx > sy else y)
            elif name == "PADDSH":
                out.append(clamp(sx + sy, 16))
            elif name == "PSUBSH":
                out.append(clamp(sx - sy, 16))
            elif name == "PCEQH":
                out.append(MASK16 if x == y else 0)
            elif name == "PMINH":
                out.append(x if sx < sy else y)
            elif name == "PADDUH":
                out.append(min(x + y, MASK16))
            else:
                out.append(max(x - y, 0))
        packed = pack(out, 16)
        return packed & MASK64, packed >> 64

    if name in ("PADDB", "PSUBB", "PCGTB", "PADDSB", "PSUBSB",
                "PCEQB", "PADDUB", "PSUBUB"):
        out = []
        for x, y in zip(ab, bb):
            sx, sy = signed(x, 8), signed(y, 8)
            if name == "PADDB":
                out.append(x + y)
            elif name == "PSUBB":
                out.append(x - y)
            elif name == "PCGTB":
                out.append(MASK8 if sx > sy else 0)
            elif name == "PADDSB":
                out.append(clamp(sx + sy, 8))
            elif name == "PSUBSB":
                out.append(clamp(sx - sy, 8))
            elif name == "PCEQB":
                out.append(MASK8 if x == y else 0)
            elif name == "PADDUB":
                out.append(min(x + y, MASK8))
            else:
                out.append(max(x - y, 0))
        packed = pack(out, 8)
        return packed & MASK64, packed >> 64

    if name == "QFSRV":
        shift = (sa & 0xFU) * 8
        joined = b | (a << 128)
        shifted = (joined >> shift) & MASK128
        return shifted & MASK64, shifted >> 64
    elif name == "PEXT LW" or name == "PEXT LW".replace(" ", ""):
        out = [bw[0], aw[0], bw[1], aw[1]]
    elif name == "PPACW":
        out = [bw[0], bw[2], aw[0], aw[2]]
    elif name == "PEXT LH" or name == "PEXT LH".replace(" ", ""):
        out = [value for i in range(4) for value in (bh[i], ah[i])]
    elif name == "PPACH":
        out = [bh[0], bh[2], bh[4], bh[6], ah[0], ah[2], ah[4], ah[6]]
    elif name == "PEXT LB" or name == "PEXT LB".replace(" ", ""):
        out = [value for i in range(8) for value in (bb[i], ab[i])]
    elif name == "PPACB":
        out = bb[::2] + ab[::2]
    elif name == "PEXT5":
        out = [((v & 0x1F) << 3) | ((v & 0x3E0) << 6) |
               ((v & 0x7C00) << 9) | ((v & 0x8000) << 16) for v in bw]
    elif name == "PPAC5":
        out = [((v >> 3) & 0x1F) | ((v >> 6) & 0x3E0) |
               ((v >> 9) & 0x7C00) | ((v >> 16) & 0x8000) for v in bw]
    elif name == "PABSW":
        out = [min(abs(signed(v, 32)), 0x7FFFFFFF) for v in bw]
    elif name == "PABSH":
        out = [min(abs(signed(v, 16)), 0x7FFF) for v in bh]
    elif name == "PADSBH":
        out = [((ah[i] - bh[i]) if i < 4 else (ah[i] + bh[i])) & MASK16 for i in range(8)]
    elif name == "PEXTUW":
        out = [bw[2], aw[2], bw[3], aw[3]]
    elif name == "PEXTUH":
        out = [value for i in range(4, 8) for value in (bh[i], ah[i])]
    elif name == "PEXTUB":
        out = [value for i in range(8, 16) for value in (bb[i], ab[i])]
    elif name in ("PSLLVW", "PSRLVW", "PSRAVW"):
        results = []
        for lane in (0, 2):
            shift = aw[lane] & 31
            if name == "PSLLVW":
                raw = (bw[lane] << shift) & MASK32
            elif name == "PSRLVW":
                raw = bw[lane] >> shift
            else:
                raw = (signed(bw[lane], 32) >> shift) & MASK32
            results.append(raw)
        lo = results[0] | (MASK64 ^ MASK32 if results[0] & 0x80000000 else 0)
        hi = results[1] | (MASK64 ^ MASK32 if results[1] & 0x80000000 else 0)
        return lo & MASK64, hi & MASK64
    elif name == "PAND":
        return a & b & MASK64, ((a & b) >> 64) & MASK64
    elif name == "PXOR":
        return (a ^ b) & MASK64, ((a ^ b) >> 64) & MASK64
    elif name == "PINTH":
        out = [bh[0], ah[4], bh[1], ah[5], bh[2], ah[6], bh[3], ah[7]]
    elif name == "PEXEH":
        permutation = [2, 1, 0, 3, 6, 5, 4, 7]
        out = [bh[i] for i in permutation]
    elif name == "PREVH":
        permutation = [3, 2, 1, 0, 7, 6, 5, 4]
        out = [bh[i] for i in permutation]
    elif name == "PEXEW":
        out = [bw[2], bw[1], bw[0], bw[3]]
    elif name == "PROT3W":
        out = [bw[1], bw[2], bw[0], bw[3]]
    elif name == "PMULTH":
        products = [signed(ah[i], 16) * signed(bh[i], 16) for i in range(8)]
        out = [products[0] & MASK32, products[2] & MASK32,
               products[4] & MASK32, products[6] & MASK32]
    elif name == "PMULTW":
        products = [
            signed(aw[0], 32) * signed(bw[0], 32),
            signed(aw[2], 32) * signed(bw[2], 32),
        ]
        return products[0] & MASK64, products[1] & MASK64
    elif name == "PMULTUW":
        products = [aw[0] * bw[0], aw[2] * bw[2]]
        return products[0] & MASK64, products[1] & MASK64
    elif name == "POR":
        return (a | b) & MASK64, ((a | b) >> 64) & MASK64
    elif name == "PNOR":
        out128 = (~(a | b)) & MASK128
        return out128 & MASK64, out128 >> 64
    elif name == "PINTEH":
        out = [bh[0], ah[0], bh[2], ah[2], bh[4], ah[4], bh[6], ah[6]]
    elif name == "PEXCH":
        permutation = [0, 2, 1, 3, 4, 6, 5, 7]
        out = [bh[i] for i in permutation]
    elif name == "PCPYH":
        out = [bh[0]] * 4 + [bh[4]] * 4
    elif name == "PEXCW":
        out = [bw[0], bw[2], bw[1], bw[3]]
    elif name == "PCPYLD":
        return rt_lo & MASK64, rs_lo & MASK64
    elif name == "PCPYUD":
        return rs_hi & MASK64, rt_hi & MASK64
    else:
        raise RuntimeError(f"No Python reference implemented for {name}")

    bits = 8 if name in ("PADDB", "PSUBB", "PCGTB", "PADDSB", "PSUBSB",
                         "PCEQB", "PADDUB", "PSUBUB", "PEXTLB", "PPACB", "PEXTUB") else (
           16 if name in ("PADDH", "PSUBH", "PCGTH", "PMAXH", "PADDSH", "PSUBSH",
                          "PCEQH", "PMINH", "PADDUH", "PSUBUH", "PABSH", "PADSBH",
                          "PEXTLH", "PPACH", "PEXTUH", "PINTH", "PEXEH", "PREVH",
                          "PINTEH", "PEXCH", "PCPYH") else 32)
    packed = pack(out, bits)
    return packed & MASK64, (packed >> 64) & MASK64


def make_vectors(count: int, rng: random.Random) -> list[tuple[int, int, int, int]]:
    edge128 = [
        0,
        1,
        MASK128,
        1 << 127,
        (1 << 64) - 1,
        (1 << 32) - 1,
        0x7FFFFFFF80000000FFFFFFFF00000001,
        0x00010002000300040005000600070008,
        0x808080807F7F7F7F0101FEFE5555AAAA,
    ]
    vectors = []
    for i in range(count):
        if i < len(edge128):
            a = edge128[i]
            b = edge128[(i * 3 + 2) % len(edge128)]
        else:
            a = rng.getrandbits(128)
            b = rng.getrandbits(128)
        vectors.append((a & MASK64, (a >> 64) & MASK64,
                        b & MASK64, (b >> 64) & MASK64))
    return vectors


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: compare_pcsx2_mmi.py <probe-executable> <pcsx2-source-root>", file=sys.stderr)
        return 2

    probe = Path(sys.argv[1])
    source_root = Path(sys.argv[2])
    table_path = source_root / "pcsx2" / "R5900OpcodeTables.cpp"
    impl_path = source_root / "pcsx2" / "MMI.cpp"
    if not probe.is_file() or not table_path.is_file() or not impl_path.is_file():
        raise SystemExit("probe or pinned PCSX2 reference sources are missing")

    tables_source = table_path.read_text(encoding="utf-8")
    impl_source = strip_cpp_comments(impl_path.read_text(encoding="utf-8"))
    table_names = {"MMI0": 0x08, "MMI1": 0x28, "MMI2": 0x09, "MMI3": 0x29}
    cases = []
    for table_name, names in OPERATIONS.items():
        entries = parse_table(tables_source, table_name)
        if len(entries) != 32:
            raise SystemExit(f"PCSX2 tbl_{table_name} has {len(entries)} entries, expected 32")
        for alias in names:
            function_name = ALIASES.get(alias, alias)
            if function_name not in impl_source:
                raise SystemExit(f"Pinned PCSX2 MMI.cpp has no {function_name} symbol (source length {len(impl_source)})")
            if function_name not in entries:
                raise SystemExit(f"{function_name} was not found in pinned tbl_{table_name}")
            sub = entries.index(function_name)
            cases.append((table_names[table_name], sub, function_name))

    rng = random.Random(0x5900C360)
    inputs = []
    expected = []
    for outer, sub, name in cases:
        for vector_index, (rs_lo, rs_hi, rt_lo, rt_hi) in enumerate(make_vectors(48, rng)):
            sa = rng.randrange(16) if name == "QFSRV" else 0
            inputs.append(f"{outer:x} {sub:x} {rs_lo:x} {rs_hi:x} {rt_lo:x} {rt_hi:x} {sa:x}")
            expected.append((name, ref_result(name, rs_lo, rs_hi, rt_lo, rt_hi, sa)))

    completed = subprocess.run(
        [str(probe)],
        input="\n".join(inputs) + "\n",
        text=True,
        capture_output=True,
        check=False,
    )
    if completed.returncode != 0:
        print(completed.stderr, file=sys.stderr)
        raise SystemExit(f"MMI probe exited with {completed.returncode}")

    output_lines = completed.stdout.splitlines()
    if len(output_lines) != len(expected):
        raise SystemExit(f"MMI probe returned {len(output_lines)} rows, expected {len(expected)}")

    mismatches = []
    for index, (line, (name, wanted)) in enumerate(zip(output_lines, expected)):
        fields = line.split()
        if len(fields) != 8:
            mismatches.append((index, name, "malformed output", line))
            continue
        status = int(fields[0], 10)
        decoded = tuple(int(value, 16) for value in fields[1:5])
        exception_code = int(fields[5], 10)
        actual = (int(fields[6], 16), int(fields[7], 16))
        if status != 0 or actual != wanted:
            mismatches.append((index, name, inputs[index], wanted,
                               (status, decoded, exception_code, actual)))
            if len(mismatches) >= 12:
                break

    if mismatches:
        for mismatch in mismatches:
            print("DIFF:", mismatch, file=sys.stderr)
        raise SystemExit(f"{len(mismatches)}+ MMI differential mismatch(es)")

    print(f"PCSX2 source-derived MMI checks passed: {len(cases)} opcodes, {len(expected)} vectors")
    print("Reference: pinned PCSX2 R5900OpcodeTables.cpp + MMI.cpp")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
