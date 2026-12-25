# VIF1, DMAC and GS texture bring-up

## DMAC programming model

The EE polls DMAC channel registers for VIF1 (0x10009000) and GIF (0x1000A000). The initial model consumes CHCR, MADR, QWC and TADR, advances MADR/QWC as qwords move, and clears CHCR.STR only when the channel finishes.

Normal mode uses MADR/QWC. Chain mode implements the common REFE, CNT, NEXT, REF, REFS, CALL, RET and END tags. CALL has a single return slot. REFS stall controls, priority arbitration between every DMAC channel, TIE/IRQ interrupt delivery and scratchpad transfers are not modelled yet.

## VIF1 command subset

The VIF1 parser buffers partial words/payloads across DMA chunks. It implements DIRECT/DIRECTHL to GIF Path 2, V4_32 UNPACK into VU1 data memory, MPG microprogram uploads, MSCAL/MSCALF/MSCNT, STCYCL, BASE, OFFSET and ITOP. Other UNPACK layouts and compressed formats are intentionally not decoded yet.

## GS image upload and texture sampling

The GS consumer accepts BITBLTBUF, TRXPOS, TRXREG and TRXDIR A+D register writes, then consumes IMAGE/IMAGE2 qwords into a 4 MiB local-memory buffer. The first texture formats are PSMCT32 and PSMCT24. TEX0 plus UV coordinates provide nearest-neighbour sampling for triangle/sprite primitives; MODULATE and DECAL are supported as initial texture functions.

The current address calculation uses a linear 32-bit texel layout. The real GS uses page/block/column swizzled layouts and specialized layouts for each PSM, so this is only a deterministic functional slice. CLUT/paletted textures, bilinear filtering, mipmaps, perspective-correct STQ, depth and blending remain outstanding.


## GS local memory, palettes and fragment operations (0.3.0-dev)

The portable GS now uses format-specific page/block/column address maps generated from the same published tables as PCSX2's `GSTables.cpp`. Current tested formats include CT32, CT24, CT16, CT16S, T8, T4, Z32/Z24/Z16/Z16S and high-byte/high-nibble indexed views. Depth addressing uses the GS pixel-address XOR in addition to the ordinary swizzle offset.

T8/T4 sampling uses the T32/T16 CLUT permutation tables for the first CSM1 path and the TEXCLUT coordinate path for CSM2. TEXA expansion is applied for CT24/CT16 palettes. This is still an initial indexed-texture implementation; the full CLD reload state machine, all palette storage modes and the subtle indexed high-plane transfer rules need more reference tests.

TEX1's initial MAGF/MINF selection chooses nearest or bilinear sampling. TEST alpha/depth comparisons, ZBUF masked writes, and ALPHA blending are implemented in the CPU fragment path. Exact GS corner behavior, dither, fog, mip levels, perspective-correct STQ and timing remain future work.

## VIF1 UNPACK coverage

UNPACK currently handles S, V2, V3 and V4 with 32/16/8-bit components, plus V4_5. Signed and unsigned expansion, V2's duplicated ZW pair, V3's W lane behavior, STMOD, STMASK, STROW/STCOL and STCYCL are tested. Compressed UNPACK formats and complete command/status timing are not yet implemented.

## Xbox 360 display output

The native XEX opens the OpenPak Xenos GPU/present service, copies the latest 640x448 software GS framebuffer into the SDK-managed linear front buffer (scaling to the negotiated display size), converts the byte channel order and queues a vblank presentation. This verifies the display output path structurally when the XEX runs; it is not a GPU GS backend, and it does not yet continuously present every emulated frame.
