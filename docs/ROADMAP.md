# PCSX360 roadmap

## 0.1.0 — XEX and portable-core bring-up

- [x] Establish the Xbox 360 XEX packaging route with a pinned open SDK.
- [x] Split host tests from the Xbox 360 application target.
- [x] Add a 32 MiB little-endian main-memory prototype.
- [x] Add an initial scalar EE interpreter subset and smoke tests.
- [ ] Complete the first successful CI XEX build and verify the artifact.
- [ ] Run the title on an actual RGH/JTAG console and collect its log.

## 0.2 — EE accuracy and PCSX2 source audit

- [ ] Pin and audit the upstream PCSX2 revision used as the emulator source foundation.
- [ ] Document the subset of PCSX2 core files that can be reused without desktop-only host dependencies.
- [ ] Model the EE's 128-bit GPRs and HI/LO behavior.
- [ ] Implement overflow/trap behavior, exceptions, COP0, TLB and interrupt state.
- [ ] Expand load/store coverage (unaligned operations, merge operations, cache operations).
- [ ] Add instruction tests against trusted PCSX2 reference behavior.

## 0.3 — VU and IOP

- [ ] VU0 micro-mode and macro-mode.
- [ ] VU1 microprogram execution.
- [ ] IOP R3000A interpreter.
- [ ] DMA channels, GIF/VIF and SIF transfers.

## 0.4 — Graphics/audio/system devices

- [ ] GS command path and Xbox 360 Xenos backend.
- [ ] SPU2 audio path.
- [ ] CDVD and virtual memory-card support.
- [ ] Controller mapping and input.
- [ ] BIOS loading from a user-supplied dump.

## 0.5 — Performance and compatibility

- [ ] PowerPC dynamic recompiler only after interpreter correctness is established.
- [ ] Multi-threaded scheduling measured against the Xbox 360's three-core CPU.
- [ ] Frame pacing, audio synchronization and memory budgeting.
- [ ] Game compatibility tests on hardware.

## Scope and constraints

PCSX2's desktop application is built around desktop operating systems, a large dependency graph, host graphics APIs and host-specific CPU recompiler paths. A direct whole-project cross-compile is not a realistic first step. PCSX360 therefore keeps the console platform layer isolated and ports core behavior incrementally. The current EE implementation is deliberately incomplete; it is not yet a port of PCSX2's interpreter.
