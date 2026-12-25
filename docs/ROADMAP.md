# PCSX360 roadmap

## 0.1.0 — XEX and portable-core bring-up

- [x] Establish the Xbox 360 XEX packaging route with a pinned open SDK.
- [x] Split host tests from the Xbox 360 application target.
- [x] Add a 32 MiB little-endian main-memory model.
- [x] Add the initial scalar EE interpreter and host test workflow.
- [x] Complete and verify the native XEX build on the GitHub Actions runner.
- [ ] Run the title on an actual RGH/JTAG console and collect its log.

## 0.2.0-dev — EE architecture expansion (current)

- [x] Model all 32 GPRs as 128-bit values without requiring compiler-native `__int128`.
- [x] Preserve the upper 64-bit lane on scalar GPR writes; add full-width LQ/SQ storage.
- [x] Add the core scalar R5900 arithmetic, logic, shift, branch, jump and load/store paths.
- [x] Track branch delay slots and annul not-taken likely branches.
- [x] Implement HI/LO low and high accumulator banks, with MULT/DIV and MFHI1/MTHI1 paths.
- [x] Implement every non-reserved MMI0–MMI3 sub-opcode declared by the pinned PCSX2 opcode tables.
- [x] Add COP0 register transfers, basic status/cause/EPC behavior, ERET, basic TLB register commands/probe and interrupt entry.
- [x] Add COP1 single-precision arithmetic, moves, basic predicates and word conversions.
- [x] Add exception entry, EPC, Cause.ExcCode, Cause.BD and BadVAddr.
- [x] Add source-derived differential suites for scalar branch/REGIMM, branch delay slots and memory instructions (21 memory opcodes, 1,008 memory vectors).
- [x] Add opt-in TLB translation for 48 entries, including ASID/global matching, PageMask pairs, valid/dirty checks and refill/invalid/modification exception paths.
- [x] Add REGIMM immediate-trap boundary tests, including Trap in a delay slot.
- [x] Add COP1 FCR31 rounding modes, accumulator operations and initial exception-cause/sticky-flag handling.
- [x] Enable TLB translation before the normal guest entry path; keep KSEG0/KSEG1 direct-mapped.
- [x] Add user-supplied BIOS ROM loading, read-only mapping at physical 0x1FC00000, KSEG0/KSEG1 aliases and the 0xBFC00000 reset-vector fetch test.
- [x] Add source-derived COP0 TLB register/probe and COP1 single-precision differential suites.
- [x] Add host tests for all 48 TLB entries, ASID switching, seven legal PageMask sizes, TLBWI/TLBWR/TLBR/TLBP, Random/Wired, Count/Compare wrap, interrupt entry and ERET.
- [ ] Expand exact EE timer/event timing, FPU NaNs/denormals and remaining COP1 exception combinations.
- [x] Execute a bounded BIOS instruction slice with exception-vector continuation and repeated-vector lock-up detection.
- [x] Connect initial COP2 transfers, VU0 macro operations and LQC2/SQC2 to the EE core.
- [ ] Verify the full core and XEX on the Xbox 360 PowerPC toolchain and hardware.

## 0.3 — VU and IOP

- [x] Establish VU0/VU1 register files, independent memory sizes, VU0 COP2 transfers, shared dual-issue interpreter, E-bit, branch delay, VI arithmetic and vector/indexed memory primitives.
- [x] Add source-table-driven upper arithmetic and special-op decoding, ITOF/FTOI conversions, MAC flags, STATUS sticky bits, CLIP operations and Q divide/sqrt exception flags.
- [x] Add lower STATUS/CLIP flag operations, R LFSR random instructions, XTOP/XITOP VIF index transfers and direct microcode RAM read/write with physical VU0/VU1 PC wrapping.
- [x] Add a GIF Path 1 packet decoder for PACKED, REGLIST, IMAGE and IMAGE2 tags, chained EOP handling and VU1 16 KiB ring wrapping.
- [x] Make VU1 XGKICK decode and snapshot real GIFtag/payload data from VU1 memory, expose transfer status, and hold the shared EE VPU_STAT BUSY bit until GIF acknowledgement.
- [x] Share VU1 run/event/XGKICK status bits through the EE-visible VPU_STAT register, matching the VU0-owned status register behavior.
- [x] Add pinned-PCSX2-source-checked VU0/VU1 arithmetic differential vectors for ADD, MUL and SUB across masks, floating-point edge cases and deterministic random inputs.
- [x] Add a GS GIF consumer for PRIM/RGBAQ/XYZ2 and A+D register writes, plus a bounded software framebuffer path for untextured points, lines, triangles and sprites.
- [x] Add Path 1 > Path 2 > Path 3 arbitration for submitted GIF transfers, non-preemptive active transfers, bounded queues and qword-budgeted service; connect VIF1 DIRECT and GIF DMAC producers to Path 2 and Path 3.
- [x] Charge XGKICK's issue cycle and two GS cycles per transferred qword, with transfer waits at a subsequent XGKICK or VU end boundary.
- [ ] Expand VU differential coverage to the complete upper/lower opcode tables and model per-instruction PCSX2 timing, Q/P/EFU edge cases and all VI/VF interlocks.
- [ ] IOP R3000A interpreter.
- [ ] DMA channels, GIF/VIF and SIF transfers.

## 0.4 — Graphics/audio/system devices

- [x] Add GS PSMCT32/24/16/16S/T8/T4 page/block/column address maps derived from pinned PCSX2 GSTables.cpp and tests against its swizzle formulas.
- [x] Add initial CSM1/CSM2 CLUT sampling for T8/T4, TEX1 bilinear filtering, alpha tests, depth tests/Z writes and ALPHA blending to the CPU GS rasterizer.
- [x] Connect the software GS framebuffer to the Xenos SDK-managed linear front buffer and presentation/swap path.
- [ ] Translate GS draws into Xenos GPU commands instead of CPU rasterizing and copying a completed frame.
- [ ] Expand GS local-memory coverage to every PSM and corner case, CLUT reload/CLD timing, mipmaps/STQ and exact pixel timing.
- [ ] Compare same-size GS framebuffer captures from real scenes against PCSX2 with the PPM visual-comparison harness.
- [ ] SPU2 audio path.
- [ ] CDVD and virtual memory-card support.
- [ ] Controller mapping and input.
- [x] Load a user-supplied BIOS dump (the BIOS file remains external to source control).

## 0.5 — Performance and compatibility

- [ ] PowerPC dynamic recompiler only after interpreter correctness is established.
- [ ] Multi-threaded scheduling measured against the Xbox 360's three-core CPU.
- [ ] Frame pacing, audio synchronization and memory budgeting.
- [ ] Game compatibility tests on hardware.

## Scope and constraints

PCSX2's desktop application is built around desktop platforms, host CPU/graphics facilities and desktop dependencies. A direct whole-project cross-compile is not a realistic first step. PCSX360 therefore keeps the Xbox platform layer isolated and ports EE behavior incrementally. Passing host tests proves only the tested interpreter paths on the host; it does not prove console hardware compatibility or full PS2 game compatibility.
