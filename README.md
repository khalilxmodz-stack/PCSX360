# PCSX360

**PCSX360** is an experimental PlayStation 2 emulator port targeting the original Xbox 360. The intended console deliverable is a native XEX title.

> **Development status:** EE/VU/GIF/GS bring-up (0.3.0-dev). The portable core now has GIF Path 1/2/3 transport, VIF1 scalar/vector UNPACK formats, GS local-memory swizzling, initial CLUT sampling, bilinear filtering, alpha/depth tests and blending, plus a CPU-rendered GS framebuffer presented through the Xbox 360 Xenos front-buffer SDK. These are incremental hardware slices, not a complete PS2 implementation. BIOS/game boot and live gameplay are not yet verified.

## Target and toolchain

- Console: original Xbox 360 (retail-kernel homebrew environment).
- Output: build-xbox360/pcsx360.xex.
- Xbox SDK: [OpenPak x360-sdk](https://github.com/openpak/x360-sdk), pinned as a submodule.
- Emulator source foundation: [PCSX2](https://github.com/PCSX2), pinned as a source submodule and licensed under GPL-3.0.
- Host tests: CMake + CTest.

The unrelated nxdk project targets the original Xbox, not Xbox 360, so it is not used for this target.

## Checkout

~~~sh
git clone --recurse-submodules https://github.com/khalilxmodz-stack/PCSX360.git
~~~

## BIOS setup

The BIOS dump is user-provided and is not included in this repository or XEX. On Xbox 360, place your own bios.bin beside pcsx360.xex in the title launch folder (game:\\bios.bin). This works whether the launch folder is on internal storage or USB.

## Build

### Host tests

~~~sh
cmake -S . -B build-host -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-host --parallel
ctest --test-dir build-host --output-on-failure
~~~

### Xbox 360 XEX

See docs/BUILDING.md. GitHub Actions builds the pinned SDK toolchain, links the Xbox 360 title, verifies the XEX2 container, and uploads pcsx360.xex as the pcsx360-xex artifact.

## Current implementation

### EE and VU

- 128-bit EE GPR state with scalar R5900 execution, branches/delay slots, HI/LO banks and broad MMI0–MMI3 coverage.
- COP0 exceptions, timer, 48-entry TLB translation, ERET and BIOS ROM mapping.
- COP1 single-precision arithmetic, rounding modes and initial exception flags.
- VU0/VU1 register files and separate data/program memories, upper/lower micro-op coverage, EFU/Q/P pipeline slices, status/MAC/CLIP behavior, interlocks and VU1 XGKICK.
- XGKICK decodes and snapshots GIF packets from VU1 data memory, and VU1's shared EE-visible BUSY flag is cleared when Path 1 completes.

### VIF1 and DMAC

- DMAC channel 1 (VIF1) and channel 2 (GIF) are polled from their EE MMIO channel registers.
- Normal QWC transfers and common chain tags REFE, CNT, NEXT, REF/REFS, CALL, RET and END are implemented with bounded transfer sizes. CALL nesting is currently one level; REFS stall control and the complete DMAC arbitration model are not implemented.
- VIF1 supports DIRECT/DIRECTHL to GIF Path 2, S/V2/V3/V4 UNPACK in 32/16/8-bit forms, V4_5 expansion, signed/unsigned conversion, STMOD, STMASK, STROW/STCOL, STCYCL, BASE/OFFSET/TOPS/ITOP, MPG uploads and MSCAL/MSCALF/MSCNT.
- VIF1 command buffers retain partial commands/data across DMA chunks.
- DMAC GIF channel data feeds GIF Path 3. The GS arbiter selects among Path 1, Path 2 and Path 3 when idle, with bounded queues and non-preemptive active transfers.
- Compressed VIF UNPACK formats, full VIF interrupt/status behavior, complete TOP/TOPS update timing, SIF and the remaining DMA channels remain incomplete.

### GIF and GS

- GIF PACKED, REGLIST, IMAGE and IMAGE2 tags are decoded; EOP, PRE, NLOOP, NREG and register descriptors are retained.
- The CPU-only GS consumer handles PRIM, RGBAQ, UV, XYZ2, A+D, BITBLTBUF, TRXPOS, TRXREG, TRXDIR, TEX0, TEXA, TEXCLUT, TEX1, CLAMP, TEST, ALPHA and ZBUF paths.
- The first rasterizer supports untextured points, lines, line strips, triangle lists, triangle strips/fans and sprites in a 640x448 RGBA validation framebuffer.
- IMAGE/IMAGE2 upload initial CT32/CT24/CT16/CT16S/T8/T4 and high-index texture rectangles into 4 MiB local memory using PCSX2-derived page/block/column address tables. CSM1/CSM2 indexed palette lookup is implemented for the initial T8/T4 path; TEX1 selects nearest or bilinear filtering. MODULATE and DECAL are the first texture functions.
- Texture upload/sampling and VIF/DMAC path tests are part of the host test suite.

### Known graphics limitations

This is not a complete PS2 GS. The source-derived swizzle tables and CLUT paths cover initial formats and ranges, not every GS corner case. Mipmaps, perspective-correct STQ, exact high-index transfer edge cases, CLUT reload/CLD timing, dithering, fog, framebuffer readback and cycle-accurate pixel timing remain incomplete. Alpha/depth/blend state is an initial software implementation and needs wider reference coverage. The Xbox 360 Xenos path currently copies the CPU GS framebuffer into the SDK-managed linear front buffer and queues a swap; it does not yet translate GS commands into Xenos GPU draw calls or keep a continuous frame loop.

## Verification status

Host CI exercises the portable core and the current EE/VU/GS/VIF/DMAC tests. The GS address differential checks pixel addresses and CLUT permutations against the pinned PCSX2 GSTables.cpp. `pcsx360_gs_frame_probe` emits a 640x448 PPM; `tests/differential/compare_gs_frames.py` compares it with a same-size PPM captured from PCSX2. The visual comparison is an offline check requiring a PCSX2 capture; CI does not claim it has run. The CPU differential suites do not run a second PCSX2 emulator executable.

A successful host test or XEX package build does not prove BIOS boot, game compatibility, or operation on every Xbox 360 console revision. Actual RGH/JTAG hardware testing and logs are still needed.

## Roadmap

See docs/ROADMAP.md, docs/GIF_XGKICK.md, docs/VIF_DMAC_GS_TEXTURE.md, docs/GS_PCSX2_COMPARISON.md and docs/BUILDING.md.

## Legal

PCSX2 is GPL-3.0; this project is distributed under GPL-3.0. See COPYING.GPLv3. The x360-sdk is an independently built MIT-licensed dependency; its source remains in its own submodule.
