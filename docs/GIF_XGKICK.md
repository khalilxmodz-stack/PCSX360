# GIF, VIF1, DMAC, XGKICK and GS

PCSX360 now has an initial device path from VU1 XGKICK, VIF1 DMA and GIF DMA into a software Graphics Synthesizer.

## Input paths

- **Path 1:** VU1 XGKICK decodes the VU1 data-memory ring and queues the snapshotted GIF transfer.
- **Path 2:** DMAC channel 1 reads EE RAM into the VIF1 parser. VIF1 DIRECT/DIRECTHL decodes the contained GIF stream and submits it to Path 2.
- **Path 3:** DMAC channel 2 forwards raw GIF qwords directly from EE RAM and submits the decoded stream to Path 3.
- DMAC supports normal QWC transfers and the common chain tags REFE, CNT, NEXT, REF/REFS, CALL, RET and END. CALL nesting is one level; REFS stall logic, DMA priority/stall control and other channels remain incomplete.
- VIF1 currently supports DIRECT/DIRECTHL, V4_32 UNPACK to VU1 data memory, MPG, MSCAL/MSCALF/MSCNT, STCYCL, BASE, OFFSET and ITOP. Remaining UNPACK formats, compression and VIF interrupt/status details are not yet implemented.

## GS consumer

- GIF PACKED, REGLIST, IMAGE and IMAGE2 payloads are consumed.
- A+D writes update the addressed GS register; PRE applies the GIFtag PRIM value.
- BITBLTBUF/TRXPOS/TRXREG/TRXDIR configure host-to-local IMAGE uploads.
- PSMCT32 and PSMCT24 texture rectangles are uploaded into a 4 MiB linear local-memory approximation.
- TEX0 and UV feed nearest-neighbour texture sampling for textured triangles and sprites. The first texture functions are MODULATE and DECAL.
- The software rasterizer handles points, lines, line strips, triangle lists, triangle strips/fans and sprites, and writes to a 640x448 RGBA validation framebuffer.

## Arbitration and completion

When the GIF engine becomes idle, the arbiter selects Path 1 before Path 2 before Path 3. The active transfer is non-preemptive through its EOP boundary. Each path has a bounded submission queue and GS service consumes a caller-supplied qword budget. VU1 XGKICK BUSY remains set until the GS consumer acknowledges Path 1 completion; Path 2/3 completion releases their queue records.

## Deliberate limitations

This is not a complete PS2 GS or PCSX2-equivalent renderer. GS local-memory swizzling/page/block layouts, CLUT, indexed textures, mipmaps, bilinear filtering, perspective-correct STQ, depth/stencil, alpha tests, blending, dithering, fog, framebuffer readback and cycle-accurate pixel timing remain future work. The framebuffer is not connected to an Xbox 360 Xenos backend.

The VU arithmetic differential suite checks selected instructions against an independent arithmetic reference and pinned PCSX2 source rules; it does not launch PCSX2 as a second executable.
