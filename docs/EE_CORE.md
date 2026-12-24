# EE core: 0.2.0 development notes

This document distinguishes implemented behavior from architectural work still outstanding.

## Register model

- GPR0–GPR31 are each represented as `U128 { lo, hi }`.
- Scalar 32/64-bit writes update the low 64-bit lane and preserve the upper 64-bit lane, matching the current PCSX2 interpreter's use of `GPR_reg::UD[0]` for scalar operations.
- MMI instructions and LQ/SQ operate on all 128 bits.
- HI and LO each contain two 64-bit accumulator banks. The low bank is used by the primary MULT/DIV family; selected MMI operations use the upper bank.

The explicit two-word representation avoids assuming native 128-bit integer support in the Xbox 360 cross-compiler.

## Current scalar instruction groups

The interpreter includes a useful but incomplete set of:
- SPECIAL arithmetic, shifts, logic, comparisons, jumps, conditional moves, MULT/MULTU/DIV/DIVU and HI/LO transfers.
- Immediate integer operations and conditional branches, including delay-slot execution and likely-branch annul.
- J/JAL and JR/JALR.
- Byte/halfword/word/doubleword/quadword aligned memory operations, plus LWC1/SWC1.
- Basic REGIMM branches and link variants.

Unsupported encodings are routed to the Reserved Instruction exception rather than silently treated as successful instructions.

## VU0/VU1 execution status

- The micro interpreter has distinct VU0/VU1 memory masks, E/M/D/T control handling, branch delay, Q/P producer-consumer waits, VF read-after-write timing, and control-flag interlocks.
- DIV/SQRT/RSQRT use the FDIV path (7/7/13 cycles); WAITQ publishes Q and D/I status only when the pipe retires. The EFU table includes ESADD, ERSADD, ELENG, ERLENG, EATAN/EATANxy/EATANxz, ESUM, ERCPR, ESQRT, ERSQRT, ESIN and EEXP with the pinned PCSX2 interpreter latency values.
- VU1 XGKICK queues an aligned VU1-memory address, sets the VPU busy bit, and exposes a completion hook for a future GIF/GS bridge. GIF tag parsing and Path 1 packet transfer are not yet implemented.

## MMI0–MMI3 instruction tables

The interpreter now implements every non-reserved sub-opcode declared by the pinned PCSX2 tables for MMI0, MMI1, MMI2 and MMI3.

- **MMI0:** packed word/halfword/byte add, subtract and compare; signed saturation; extraction/packing; PEXT5/PPAC5.
- **MMI1:** packed absolute value, equality/minimum, signed/unsigned saturation, upper-lane extraction and QFSRV.
- **MMI2:** multiply-accumulate/subtract, packed shifts, multiply/divide, halfword multiply/accumulate, logical operations and halfword shuffles.
- **MMI3:** unsigned word multiply/accumulate/divide, HI/LO transfers, packed shifts/shuffles and logical operations.

Reserved table slots raise Reserved Instruction. The implementations use explicit 32-, 16- and 8-bit lanes inside the 128-bit GPR representation.

## Differential tests

The host CI checks out PCSX2 source at commit `a06903e805d0e83612fc38d035aeb565ff3cd3e3`.

Five source-derived differential suites are connected to CTest:

1. **Scalar integer operations:** 58 table-verified R5900 instructions, with 48 deterministic vectors per instruction (2,784 vectors). It compares the result GPR, HI/LO low banks, Cause, EPC and exception outcome for arithmetic, logical, shifts, multiply/divide, overflow, traps, SYSCALL and BREAK.
2. **MMI data operations:** 48 deterministic operand vectors per operation across MMI0–MMI3, including edge values and seeded pseudo-random values. QFSRV varies the EE SA register across byte shifts.
3. **HI/LO accumulators:** 48 vectors per operation with independently seeded 128-bit HI and LO state, covering PMADDW/PMSUBW, PMADDH/PMSUBH, PHMADH/PHMSBH, PMADDUW, PMULTW/PMULTUW, PMULTH and PDIVW/PDIVBW/PDIVUW.
4. **Branch and delay-slot flow:** 48 vectors for each standard branch, branch-likely, REGIMM branch/link form and jump form.
5. **Memory operations:** 48 vectors for each of 21 byte/halfword/word/doubleword/quadword load/store forms (1,008 vectors), comparing destination GPR halves, all 64 observed RAM bytes, and alignment exception state. The oracle verifies the corresponding implementation functions and opcode table entries in the pinned PCSX2 source.

The Python oracles are independently expressed from the pinned PCSX2 source and table layouts; they are **not** the PCSX2 desktop interpreter compiled and executed as a second binary. These suites provide reproducible source-derived differential coverage, not proof of full ISA conformance. Full memory-space/device behavior and complete COP0/COP1 timing still need additional differential coverage.

## BIOS ROM, reset and early MMIO

- The bus accepts sparse accesses in the EE hardware register window `0x10000000–0x1000FFFF` and GS privileged window `0x12000000–0x12001FFF`, including KSEG1 aliases.
- Unknown sparse registers read as zero and writes are retained in a fixed-size register table for bring-up diagnostics. The GS CSR at `0x12001000` additionally reports SIGNAL bit 16 so the first BIOS CSR poll can advance. This is a startup stub, not accurate GS/DMAC behavior.
- Host tests verify the BIOS's initial GS CSR write/read/poll sequence and the uncached MMIO aliases.

## BIOS ROM and reset

- User BIOS images (up to 4 MiB) are loaded through `Ps2Memory::load_bios()` or `load_bios_file()` and mapped read-only at physical `0x1FC00000`.
- The physical ROM is visible through KSEG0 (`0x9FC00000`) and KSEG1 (`0xBFC00000`) aliases. ROM writes are rejected.
- `reset_for_bios_boot()` starts at `0xBFC00000`, enables translated guest addressing, and initializes the PCSX2-referenced EE reset state: Status `0x70400004`, Config `0x440`, PRid `0x2E20`, Random `47`, Wired `0`.
- Host tests fetch a BIOS reset-vector instruction, a general-exception handler instruction and a TLB-refill handler instruction from the mapped ROM. The Xbox title calls `run_guest()` with a two-million-instruction budget. It continues after exceptions so the guest can execute BEV handlers, and stops if the same exception vector faults recursively. This makes the reset stub and early BIOS code executable, but no full boot is claimed.

## COP0 and exceptions

Implemented basics:
- MFC0/MTC0, Status, Cause, EPC, BadVAddr and Count/Compare register behavior.
- TLB read/write/probe commands backed by a 48-entry array, with PageMask, EntryHi/EntryLo and ASID-aware matching.
- Virtual-address translation is enabled by `reset_for_guest_boot()` and `reset_for_bios_boot()` before guest entry for kuseg/sseg/kseg2, while KSEG0/KSEG1 remain direct-mapped. `reset()` remains available for flat host tests.
- TLB valid/dirty/global checks, TLB-load/store refill versus invalid exceptions, TLB-modification exceptions, and the refill exception vector.
- CP0 Context/EntryHi/BadVAddr updates on translation exceptions.
- Count/Compare timer interrupt assertion (including Count wrap) and a Random/Wired replacement counter; TLBWR uses the current Random slot and wraps within Wired..47.
- ERET and EI/DI.
- Maskable interrupt input lines and interrupt eligibility from IE/EIE, IM and pending IP bits.
- Exception vector selection from BEV, EXL entry, ExcCode, EPC and Cause.BD, including the bootstrap refill, general and interrupt vectors.
- Address-load/store exceptions on unaligned or out-of-range memory access.

Still missing:
- The Xbox title executes a bounded two-million-instruction BIOS slice and continues through exception vectors. Full BIOS startup still needs additional EE opcodes, event scheduling and PS2 MMIO/device implementations.
- The core tests all 48 TLB slots, ASID switching, seven supported PageMask encodings, TLBWI/TLBWR/TLBR/TLBP and Wired-preserved replacement range. More direct PCSX2 differential coverage is still needed.
- Random advances per interpreted instruction and Count advances once per instruction in this bring-up model; exact EE timer/divider timing is not yet modeled.
- Full CP0 register side effects, interrupt source timing and the EE event scheduler.

## VU0 and VU1

The first VU layer is portable and separate from the EE interpreter:

- VU0 data/program memory are 4 KiB each; VU1 data/program memory are 16 KiB each.
- Each unit has 32 four-lane VF registers, 32 VI registers, ACC, Q/P, control/status storage, and independent micro PC/cycle state.
- VU0 macro-mode currently supports the tested VADD/VSUB/MUL/MADD/MSUB/MAX/MINI and broadcast forms plus the initial VI arithmetic forms.
- EE COP2 supports QMFC2/QMTC2, CFC2/CTC2, VU0 macro dispatch, and aligned LQC2/SQC2.
- The shared micro interpreter has a tested dual-word issue loop, E-bit stop delay, a branch-delay mechanism, vector LQ/SQ and initial VI arithmetic/branch instructions. VU0 and VU1 use their distinct memory masks.

Still missing: most upper/lower micro opcodes, Q/P pipeline latencies, precise MAC/STATUS/CLIP flags, VF/VI interlocks, VIF integration, VU1 XGKICK/GIF, and PCSX2-equivalent cycle accuracy. Treat this as an execution foundation, not full VU compatibility.

## COP1

Implemented basics:
- MFC1/MTC1, CFC1/CTC1.
- ADD.S, SUB.S, MUL.S, DIV.S, SQRT.S, RSQRT.S, ABS.S, MOV.S, NEG.S, MAX.S and MIN.S.
- ADDA.S/SUBA.S/MULA.S accumulator operations and MADD.S/MSUB.S/MADDA.S/MSUBA.S.
- C.F/C.EQ/C.LT/C.LE condition-code behavior.
- CVT.W.S with the four FCR31 rounding modes and CVT.S.W.
- Initial FCR31 invalid/divide-by-zero/overflow/inexact cause and sticky-flag handling for the implemented operations.

Still missing:
- Exhaustive PS2-specific rounding and exception behavior, including all underflow/overflow/inexact combinations.
- Full NaN payload, denormal, signaling comparison and FPU accumulator edge-case compatibility.
- Full COP1 opcode coverage and FPU pipeline timing.

## Tests

Host tests cover register width and preservation, scalar arithmetic and memory operations, branch delay slots, LQ/SQ, HI/LO operations, BIOS ROM reads/writes, BIOS reset-stub branches, continued execution through exception vectors, TLB mappings and fault classes, all 48 TLB slots, ASID switching, PageMask sizes, Random/Wired and all TLB commands, Count/Compare wrap and interrupt entry, ERET from ERL/EXL, REGIMM traps, MMI table coverage, COP1 accumulator/rounding/exception behavior, EE-to-VU register transfers, VU0 macro arithmetic, LQC2/SQC2, and the initial VU0/VU1 micro interpreter. Seven source-derived differential suites plus the core test run under CTest in host CI.

The tests are not a complete ISA conformance suite. The next correctness step is to enable translated addressing for the normal guest path, extend TLB/CP0/FPU differential coverage, and add device-memory translation support.
