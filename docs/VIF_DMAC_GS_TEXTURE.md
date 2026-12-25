# VIF1, DMAC and GS texture bring-up

## DMAC programming model

The EE polls DMAC channel registers for VIF1 (0x10009000) and GIF (0x1000A000). The initial model consumes CHCR, MADR, QWC and TADR, advances MADR/QWC as qwords move, and clears CHCR.STR only when the channel finishes.

Normal mode uses MADR/QWC. Chain mode implements the common REFE, CNT, NEXT, REF, REFS, CALL, RET and END tags. CALL has a single return slot. REFS stall controls, priority arbitration between every DMAC channel, TIE/IRQ interrupt delivery and scratchpad transfers are not modelled yet.

## VIF1 command subset

The VIF1 parser buffers partial words/payloads across DMA chunks. It implements DIRECT/DIRECTHL to GIF Path 2, V4_32 UNPACK into VU1 data memory, MPG microprogram uploads, MSCAL/MSCALF/MSCNT, STCYCL, BASE, OFFSET and ITOP. Other UNPACK layouts and compressed formats are intentionally not decoded yet.

## GS image upload and texture sampling

The GS consumer accepts BITBLTBUF, TRXPOS, TRXREG and TRXDIR A+D register writes, then consumes IMAGE/IMAGE2 qwords into a 4 MiB local-memory buffer. The first texture formats are PSMCT32 and PSMCT24. TEX0 plus UV coordinates provide nearest-neighbour sampling for triangle/sprite primitives; MODULATE and DECAL are supported as initial texture functions.

The current address calculation uses a linear 32-bit texel layout. The real GS uses page/block/column swizzled layouts and specialized layouts for each PSM, so this is only a deterministic functional slice. CLUT/paletted textures, bilinear filtering, mipmaps, perspective-correct STQ, depth and blending remain outstanding.
