# PCSX360

**PCSX360** is an experimental PlayStation 2 emulator port targeting the original Xbox 360. The intended console deliverable is a native **`.xex`** title.

> **Development status:** EE-core bring-up (0.2.0-dev). The host-tested EE core has 128-bit GPR state, a broad scalar R5900 implementation, all table-declared MMI0–MMI3 sub-opcodes, optional 48-entry TLB virtual-address translation, expanded COP0 exception paths, and a growing COP1 FPU implementation. Seven source-derived differential suites check scalar integer, branch, MMI, accumulator and memory behavior against pinned PCSX2 source tables/semantics. The Xbox 360 title loads a user-supplied BIOS and runs a bounded EE interpreter slice from the real reset vector, continuing through exception vectors. The EE is still a bring-up core: hardware devices and complete BIOS/game startup are not yet supported.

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

## BIOS setup

The BIOS dump is user-provided and is not included in this repository or XEX. On Xbox 360, extract the uploaded ZIP and place `bios.bin` beside `pcsx360.xex` in the title launch folder (`game:\bios.bin`). This works whether the launch folder is on internal storage or USB.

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
- VU0/VU1 register files and independent 4 KiB/16 KiB memories; tested upper arithmetic and special-op tables, ITOF/FTOI conversions, MAC/STATUS/CLIP behavior, Q divide/sqrt flags, scalar VI flags, LQ/SQ and indexed memory operations, branch delay handling, R LFSR operations and injectable VIF TOP/ITOP values. Lower EFU operations, XGKICK/GIF transfers, M/D/T pipeline controls, interlocks and cycle-accurate timing are still incomplete.
- EE integration for QMFC2/QMTC2, CFC2/CTC2, LQC2/SQC2, and bounded BIOS execution that services exception vectors rather than stopping after the first instruction.
- Exception entry with EPC, Cause.ExcCode, Cause.BD and BadVAddr handling.
- A 32 MiB little-endian PS2 main-memory model, read-only BIOS ROM window at physical `0x1FC00000`, and sparse bring-up MMIO apertures for early EE/GS register accesses. The initial GS CSR stub reports SIGNAL ready; it is not a GS implementation.
- BIOS file loading from the Xbox 360 HDD/USB path, reset at `0xBFC00000`, enabled TLB translation, and KSEG0/KSEG1 direct aliases.
- PS2 EE reset values for CP0 Status (`0x70400004`), Config (`0x440`), PRid (`0x2E20`), Random and Wired.
- Expanded host tests plus source-derived PCSX2 differential tests for 58 scalar integer opcodes, branch/REGIMM forms, 21 memory instructions (1,008 vectors), all MMI table groups, randomized QFSRV shifts, seeded HI/LO accumulators, and dedicated COP0/COP1 suites.
- PCSX2 and x360-sdk source revisions pinned as submodules.

Host tests now cover all 48 TLB entries, ASID switching, seven legal PageMask sizes, TLBWI/TLBWR/TLBR/TLBP, Random/Wired, Count/Compare wrap and interrupt handling, ERET, BIOS reset-vector fetch and BEV exception-vector fetch. The Xbox title now executes up to two million EE instructions from the BIOS reset vector and continues through exception vectors, but it stops on a repeated exception at one vector or when the budget is exhausted. This is not yet a successful BIOS boot. EE/GS MMIO remains a sparse bring-up model: unmapped reads and MMIO slot-capacity failures are now counted and reported in the console log, while GS CSR.SIGNAL remains a boot-only stub. IOP, VIF/DMA transfers, GIF/GS command processing, CDVD, SPU2, VU EFU/XGKICK operations and VU M/D/T pipeline timing are still incomplete.

## Roadmap

See [docs/ROADMAP.md](docs/ROADMAP.md) and [docs/BUILDING.md](docs/BUILDING.md).

## Legal

PCSX2 is GPL-3.0; this project is distributed under GPL-3.0. See [COPYING.GPLv3](COPYING.GPLv3). The x360-sdk is an independently built MIT-licensed dependency; its source remains in its own submodule.
