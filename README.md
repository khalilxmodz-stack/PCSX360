# PCSX360

**PCSX360** is an experimental PlayStation 2 emulator port targeting the original Xbox 360. The intended console deliverable is a native **`.xex`** title.

> **Development status:** EE-core bring-up (0.2.0-dev). The host-tested EE core has 128-bit GPR state, a broad scalar R5900 implementation, all table-declared MMI0–MMI3 sub-opcodes, optional 48-entry TLB virtual-address translation, expanded COP0 exception paths, and a growing COP1 FPU implementation. Five source-derived differential suites check scalar integer, branch, MMI, accumulator and memory behavior against pinned PCSX2 source tables/semantics. The Xbox 360 XEX remains a bring-up title, not a playable PS2 emulator; it cannot yet boot a PS2 BIOS or games.

## Target and toolchain

- Console: original Xbox 360 (retail-kernel homebrew environment).
- Output: `build-xbox360/pcsx360.xex`.
- Xbox SDK: [OpenPak x360-sdk](https://github.com/openpak/x360-sdk), pinned as a submodule. It provides the Xbox 360 PowerPC toolchain integration and ELF-to-XEX packer.
- Emulator source foundation: [PCSX2](https://github.com/PCSX2/pcsx2), pinned as a source submodule and licensed under GPL-3.0. Components will be ported behind Xbox-specific interfaces; the desktop application is not directly console-compatible.
- Host tests: CMake + CTest.

The unrelated `nxdk` project targets the **original Xbox**, not Xbox 360, so it is not used for this target.

## Checkout

```sh
git clone --recurse-submodules https://github.com/khalilxmodz-stack/PCSX360.git
```

## Build

### Host tests

```sh
cmake -S . -B build-host -DCMAKE_BUILD_TYPE=Release
cmake --build build-host --parallel
ctest --test-dir build-host --output-on-failure
```

### Xbox 360 XEX

See [docs/BUILDING.md](docs/BUILDING.md). GitHub Actions builds the pinned SDK toolchain, links the Xbox 360 title, verifies the XEX2 container, and uploads `pcsx360.xex` as the `pcsx360-xex` artifact.

## Current implementation

- A host-testable 128-bit EE register file with 64-bit scalar lanes and 128-bit packed-lane access.
- R5900 scalar integer arithmetic, shifts, branches/delay slots, multiply/divide, HI/LO and secondary HI1/LO1 banks.
- All currently table-declared MMI0–MMI3 instruction slots, including packed arithmetic, saturation, comparisons, shuffles, HI/LO accumulator operations and QFSRV.
- COP0 register transfers, EE-visible Status/Config masks, Count/Compare timer interrupt, 48-entry TLB operations, guest-boot TLB activation, refill/invalid/modified exceptions, ERET and interrupt entry.
- COP1 single-precision arithmetic, accumulator/multiply-add operations, FCR31 rounding modes and initial exception flags.
- Exception entry with EPC, Cause.ExcCode, Cause.BD and BadVAddr handling.
- A 32 MiB little-endian PS2 main-memory model with aligned 8/16/32/64/128-bit accessors and low-29-bit physical aliases.
- Expanded host tests plus source-derived PCSX2 differential tests for 58 scalar integer opcodes, branch/REGIMM forms, 21 memory instructions (1,008 vectors), all MMI table groups, randomized QFSRV shifts, seeded HI/LO accumulators, and dedicated COP0/COP1 suites.
- PCSX2 and x360-sdk source revisions pinned as submodules.

This is still an early emulator core, not a complete PS2 implementation. Remaining work includes BIOS ROM loading/mapping (the current Xbox title still uses a synthetic KSEG0 bootstrap), more TLB/CP0 timing tests, remaining PS2-specific COP1 corner cases; COP2/VU0/VU1; IOP; DMA; GS; SPU2; CDVD; save states; and the Xbox-specific integration needed to boot and run games.

## Roadmap

See [docs/ROADMAP.md](docs/ROADMAP.md) and [docs/BUILDING.md](docs/BUILDING.md).

## Legal

PCSX2 is GPL-3.0; this project is distributed under GPL-3.0. See [COPYING.GPLv3](COPYING.GPLv3). The x360-sdk is an independently built MIT-licensed dependency; its source remains in its own submodule.
