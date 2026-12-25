# GIF Path 1, XGKICK and the first GS consumer

PCSX360 decodes the GIF stream produced by VU1 XGKICK and submits it to a deterministic software GS consumer.

## Current behavior

- XGKICK derives its source address from VI[Is] in 16-byte qword units and wraps the address within VU1's 16 KiB data-memory ring.
- The Path 1 reader decodes GIFtag fields (NLOOP, EOP, PRE, PRIM, FLG, NREG and register descriptors) and snapshots every packet payload.
- PACKED, REGLIST, IMAGE and IMAGE2 payload sizes use the formulas checked against the pinned PCSX2 GIF source.
- PACKED and REGLIST register streams are consumed. A+D records write the addressed GS register; PRE applies the GIFtag PRIM value.
- The first software renderer handles untextured points, lines, line strips, triangle lists, triangle strips/fans and sprites. RGBAQ colour is carried into XYZ2/XYZF2 vertices, XYOFFSET and SCISSOR are applied, and fragments are written to a 640x448 RGBA framebuffer.
- IMAGE/IMAGE2 qwords are consumed and counted, but texture upload and texture sampling are not implemented.
- Path arbitration chooses Path 1 before Path 2 before Path 3 when the bus becomes idle. The active transfer is non-preemptive until its EOP boundary. Submission queues are bounded and service consumes a caller-supplied qword budget.
- Path 2 and Path 3 can be submitted to the arbiter, but VIF1 and DMAC producers are not yet connected because those engines are still incomplete.
- VU1 XGKICK BUSY remains asserted until the GS consumer reports completion. The VU timing model accounts for the XGKICK issue cycle and two GS cycles per transferred qword, draining that reservation at a subsequent XGKICK or VU end boundary.

## Deliberate boundary

This is the first executable GS rendering slice, not a complete PS2 Graphics Synthesizer or a PCSX2-equivalent renderer. The framebuffer is a CPU-side validation surface and is not yet connected to an Xbox 360 display backend or a GS local-memory model. Texture fetch, depth/stencil tests, blending, dithering, CLUT handling, local-memory swizzling and full GS cycle accuracy remain future work.

The VU comparison suite uses pinned PCSX2 source checks and an independent arithmetic reference; it does not launch PCSX2 as a second executable.