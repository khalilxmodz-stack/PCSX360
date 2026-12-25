# GIF Path 1 and XGKICK

PCSX360 decodes the GIF stream produced by VU1 XGKICK before handing the transfer to a future GS consumer.

## Current behavior

- XGKICK derives its source address from VI[Is] in 16-byte qword units and wraps the address within VU1's 16 KiB data-memory ring.
- The Path 1 reader decodes GIFtag fields (NLOOP, EOP, PRE, PRIM, FLG, NREG and register descriptors).
- PACKED, REGLIST, IMAGE and IMAGE2 payload lengths follow the pinned PCSX2 Gif_Unit.h formulas.
- A stream can contain chained GIFtags; decoding completes only after an EOP tag.
- The queued transfer owns a snapshot of its raw tags and payload qwords, so later writes to VU1 memory do not mutate an already-decoded transfer.
- VPU_STAT BUSY remains asserted while a decoded transfer is queued and clears when the consumer calls complete_xgkick().

## Deliberate boundary

This is the Path 1 packetization/transport boundary, not a complete Graphics Synthesizer. GS register writes, PRIM/PRE side effects, path arbitration, backpressure, cycle-budgeted streaming and actual rasterization remain separate work. The VU differential test validates arithmetic edge cases against an independent float reference while checking the pinned PCSX2 VU/GIF source dispatch and packet formulas; it does not run PCSX2 as a second executable.
