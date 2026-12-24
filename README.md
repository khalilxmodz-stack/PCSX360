# PCSX360

**PCSX360** is an experimental PlayStation 2 emulator port targeting the original Xbox 360. The intended console deliverable is a native **`.xex`** title.

> **Development status:** early bring-up (0.1.0). The first XEX is a platform/CPU-interpreter smoke-test shell. It is not yet capable of booting a PS2 BIOS or games.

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

- A small, host-testable EE interpreter subset: integer arithmetic/logic, branches and delay slots, loads/stores, jumps, and BREAK.
- A 32 MiB little-endian PS2 main-memory model with low-29-bit physical-address aliases.
- Xbox 360 title entry point and startup diagnostics.
- Separate host-test and Xbox 360 XEX build paths.
- PCSX2 and x360-sdk source revisions pinned as submodules.

This is only the first bring-up slice. Full R5900 128-bit register semantics, MMI, COP0/COP1/COP2, VU0/VU1, IOP, DMA, GS, SPU2, CDVD, BIOS boot, save states, and full PCSX2 integration remain incomplete.

## Roadmap

See [docs/ROADMAP.md](docs/ROADMAP.md) and [docs/BUILDING.md](docs/BUILDING.md).

## Legal

PCSX2 is GPL-3.0; this project is distributed under GPL-3.0. See [COPYING.GPLv3](COPYING.GPLv3). The x360-sdk is an independently built MIT-licensed dependency; its source remains in its own submodule.
