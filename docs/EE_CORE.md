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

## Current MMI subset

The implementation covers a subset of MMI0, MMI1, MMI2 and MMI3, including:
- PADDW/PSUBW, PADDH/PSUBH, PADDB/PSUBB.
- PCGTW/PCGTH/PCGTB, PCEQW/PCEQH/PCEQB, PMAXW/PMAXH/PMINW.
- PADDSW/PSUBSW, PADDSH/PSUBSH, PADDSB/PSUBSB.
- PEXTLW/PEXT LH/PEXT LB, PPACW/PPACH/PPACB, PEXT5/PPAC5.
- PABSW/PABSH, PADSBH, selected unsigned add/sub operations.
- PAND/POR/PXOR/PNOR and variable packed word shifts.
- PMFHI/PMFLO, PMTHI/PMTLO, PMFHL/PMTHL and selected upper-bank multiply/divide operations.

This is not the complete PS2 MMI instruction set. Any unimplemented sub-opcode raises Reserved Instruction.

## COP0 and exceptions

Implemented basics:
- MFC0/MTC0, Status, Cause, EPC, BadVAddr and Count/Compare register behavior.
- TLB read/write/probe register commands with a 48-entry storage array.
- ERET and EI/DI.
- Maskable interrupt input lines and interrupt eligibility from IE/EIE, IM and pending IP bits.
- Exception vector selection from BEV, EXL entry, ExcCode, EPC and Cause.BD.
- Address-load/store exceptions on unaligned or out-of-range memory access.

Still missing:
- Translation through the TLB on memory accesses.
- TLB refill/invalid/modified exception distinctions and page-mask corner cases.
- Full CP0 register side effects/timing and Random/Wired behavior.
- Complete interrupt source timing and the EE event scheduler.

## COP1

Implemented basics:
- MFC1/MTC1, CFC1/CTC1.
- ADD.S, SUB.S, MUL.S, DIV.S, SQRT.S, ABS.S, MOV.S and NEG.S.
- Basic C.F/C.EQ/C.LT/C.LE condition-code behavior.
- CVT.W.S and CVT.S.W.

Still missing:
- Correct PS2-specific FPU rounding and exception flags.
- Full NaN, denormal, signaling comparison and overflow/underflow corner cases.
- Full COP1 opcode coverage and FPU pipeline timing.

## Tests

Host tests cover register width and preservation, common scalar operations, branch delay slots, LQ/SQ, HI/LO multiply/divide, selected packed instructions, CP0 transfers, overflow and delay-slot exceptions, interrupts, and basic COP1 arithmetic.

The tests are not a complete ISA conformance suite. The next correctness step is to compare instruction-by-instruction results with the pinned PCSX2 interpreter for a generated set of operand edge cases.
