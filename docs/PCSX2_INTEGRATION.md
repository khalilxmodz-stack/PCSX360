# PCSX2 integration notes

## Pinned source

PCSX360 tracks the upstream source as a Git submodule:

- Repository: https://github.com/PCSX2/pcsx2
- Pinned commit: `a06903e805d0e83612fc38d035aeb565ff3cd3e3`
- License: GPL-3.0 (see `COPYING.GPLv3`).

The initial port does not compile the complete upstream desktop application. PCSX2's current build is designed around desktop platforms and host CPU/graphics facilities; its documented minimum desktop CPU is x86-64 with SSE4.1, while the Xbox 360 title runs on PowerPC. The main build also includes a Qt application target and desktop-specific dependencies. A direct top-level CMake build on Xbox 360 would therefore be the wrong integration strategy.

## Porting plan

1. Keep PCSX2's CPU/device behavior as the compatibility reference.
2. Identify portable emulation units and their dependency closure before copying or adapting them.
3. Separate the EE/IOP/VU/GS/SPU2 core from desktop services (host filesystem, threading, timers, graphics APIs, audio APIs, settings, and UI).
4. Replace host services with narrow interfaces implemented by the Xbox 360 platform layer.
5. Port one subsystem at a time and add instruction/device tests before enabling it in the XEX.
6. Preserve upstream attribution and GPL-3.0 notices for adapted code.

## First porting targets

The first source audit should focus on PCSX2's EE interpreter and opcode implementation, followed by memory/TLB helpers. The current `src/core/ee_cpu.cpp` is a small bring-up interpreter written for PCSX360 tests; it is not claimed to be a source-level port of PCSX2 and does not yet implement the full R5900 ISA.
