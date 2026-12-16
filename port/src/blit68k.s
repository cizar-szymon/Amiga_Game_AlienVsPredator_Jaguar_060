| Texture blits of the AvP maze renderer (Jaguar blitter A1 XADDINC 16 bpp -> A2 16 bpp) for the 68060.
| Called from fast_blit() in jag_gpu.c when all texel indices are known to lie in 0..32767 (checked there).
|
| void avp_tex16(u16 *dst, s32 dstep, const u16 *tex, s32 X, s32 Y, s32 sx, s32 sy, s32 n, s32 sh1,
|                const u8 *shade, s32 mode, const u16 *lut)
|   lut: RGB=ON, the written value is lut[value >> 2] (0: the value itself)
|   X, Y, sx, sy: 16.16 fixed point; texel = tex[(Y >> 16 << sh1) + (X >> 16)]
|   shade: clampt + 256 + delta (SRCSHADE: low byte -> shade[low byte]), used when mode & 1
|   mode bit 0: SRCSHADE, bit 1: DCOMPEN (texel 0 after shading is not written)
|   n >= 1, n <= 65536, dstep in bytes
| Stack args after movem (11 regs = 44 B) + return address: first arg at 48(sp).

    .text
    .globl _avp_tex16
_avp_tex16:
    movem.l %d2-%d7/%a2-%a6,%sp@-
    move.l  %sp@(48),%a1            | dst
    move.l  %sp@(52),%a3            | dstep
    move.l  %sp@(56),%a0            | tex
    move.l  %sp@(60),%d1            | X
    move.l  %sp@(64),%d2            | Y
    move.l  %sp@(68),%d6            | sx
    move.l  %sp@(72),%d7            | sy
    move.l  %sp@(76),%d0            | n
    move.l  %sp@(80),%d3            | sh1
    move.l  %sp@(84),%a2            | shade table
    move.l  %sp@(88),%d5            | mode
    subq.l  #1,%d0
    bmi.w   .Lend                   | n <= 0: nothing (dbra would run 65536 times)
    move.l  %sp@(92),%a4            | RGB565 table (RGB=ON) or 0
    cmpa.w  #0,%a4
    bne.w   .Lrgb
    cmp.w   #7,%d3
    beq.w   .L7
    | --- generic shift ---------------------------------------------------------
    tst.w   %d5
    beq.w   .Lg_plain
    cmp.w   #1,%d5
    beq.w   .Lg_shade
    cmp.w   #2,%d5
    beq.w   .Lg_dcomp
.Lg_both:
    move.l  %d2,%d4
    swap    %d4
    lsl.w   %d3,%d4
    move.l  %d1,%d5
    swap    %d5
    add.w   %d5,%d4
    move.w  %a0@(0,%d4:w:2),%d4
    moveq   #0,%d5
    move.b  %d4,%d5
    move.b  %a2@(0,%d5:w),%d4
    tst.w   %d4
    beq.s   1f
    move.w  %d4,%a1@
1:  adda.l  %a3,%a1
    add.l   %d6,%d1
    add.l   %d7,%d2
    dbra    %d0,.Lg_both
    bra.w   .Lend
.Lg_shade:
    move.l  %d2,%d4
    swap    %d4
    lsl.w   %d3,%d4
    move.l  %d1,%d5
    swap    %d5
    add.w   %d5,%d4
    move.w  %a0@(0,%d4:w:2),%d4
    moveq   #0,%d5
    move.b  %d4,%d5
    move.b  %a2@(0,%d5:w),%d4
    move.w  %d4,%a1@
    adda.l  %a3,%a1
    add.l   %d6,%d1
    add.l   %d7,%d2
    dbra    %d0,.Lg_shade
    bra.w   .Lend
.Lg_dcomp:
    move.l  %d2,%d4
    swap    %d4
    lsl.w   %d3,%d4
    move.l  %d1,%d5
    swap    %d5
    add.w   %d5,%d4
    move.w  %a0@(0,%d4:w:2),%d4
    beq.s   1f
    move.w  %d4,%a1@
1:  adda.l  %a3,%a1
    add.l   %d6,%d1
    add.l   %d7,%d2
    dbra    %d0,.Lg_dcomp
    bra.w   .Lend
.Lg_plain:
    move.l  %d2,%d4
    swap    %d4
    lsl.w   %d3,%d4
    move.l  %d1,%d5
    swap    %d5
    add.w   %d5,%d4
    move.w  %a0@(0,%d4:w:2),%a1@
    adda.l  %a3,%a1
    add.l   %d6,%d1
    add.l   %d7,%d2
    dbra    %d0,.Lg_plain
    bra.w   .Lend
    | --- texture width 128 ----------------------------------------------------
.L7:
    tst.w   %d5
    beq.w   .L7_plain
    cmp.w   #1,%d5
    beq.w   .L7_shade
    cmp.w   #2,%d5
    beq.w   .L7_dcomp
.L7_both:
    move.l  %d2,%d4
    swap    %d4
    lsl.w   #7,%d4
    move.l  %d1,%d5
    swap    %d5
    add.w   %d5,%d4
    move.w  %a0@(0,%d4:w:2),%d4
    moveq   #0,%d5
    move.b  %d4,%d5
    move.b  %a2@(0,%d5:w),%d4
    tst.w   %d4
    beq.s   1f
    move.w  %d4,%a1@
1:  adda.l  %a3,%a1
    add.l   %d6,%d1
    add.l   %d7,%d2
    dbra    %d0,.L7_both
    bra.w   .Lend
.L7_shade:
    move.l  %d2,%d4
    swap    %d4
    lsl.w   #7,%d4
    move.l  %d1,%d5
    swap    %d5
    add.w   %d5,%d4
    move.w  %a0@(0,%d4:w:2),%d4
    moveq   #0,%d5
    move.b  %d4,%d5
    move.b  %a2@(0,%d5:w),%d4
    move.w  %d4,%a1@
    adda.l  %a3,%a1
    add.l   %d6,%d1
    add.l   %d7,%d2
    dbra    %d0,.L7_shade
    bra.w   .Lend
.L7_dcomp:
    move.l  %d2,%d4
    swap    %d4
    lsl.w   #7,%d4
    move.l  %d1,%d5
    swap    %d5
    add.w   %d5,%d4
    move.w  %a0@(0,%d4:w:2),%d4
    beq.s   1f
    move.w  %d4,%a1@
1:  adda.l  %a3,%a1
    add.l   %d6,%d1
    add.l   %d7,%d2
    dbra    %d0,.L7_dcomp
    bra.w   .Lend
.L7_plain:
    move.l  %d2,%d4
    swap    %d4
    lsl.w   #7,%d4
    move.l  %d1,%d5
    swap    %d5
    add.w   %d5,%d4
    move.w  %a0@(0,%d4:w:2),%a1@
    adda.l  %a3,%a1
    add.l   %d6,%d1
    add.l   %d7,%d2
    dbra    %d0,.L7_plain
    | --- RGB=ON: the result through the colour table (index >> 2) into RGB565 ----------
.Lrgb:
    tst.w   %d5
    beq.w   .Lr_plain
    cmp.w   #1,%d5
    beq.w   .Lr_shade
    cmp.w   #2,%d5
    beq.w   .Lr_dcomp
.Lr_both:
    move.l  %d2,%d4
    swap    %d4
    lsl.w   %d3,%d4
    move.l  %d1,%d5
    swap    %d5
    add.w   %d5,%d4
    move.w  %a0@(0,%d4:w:2),%d4
    moveq   #0,%d5
    move.b  %d4,%d5
    move.b  %a2@(0,%d5:w),%d4
    tst.w   %d4
    beq.s   1f
    lsr.w   #2,%d4
    move.w  %a4@(0,%d4:w:2),%a1@
1:  adda.l  %a3,%a1
    add.l   %d6,%d1
    add.l   %d7,%d2
    dbra    %d0,.Lr_both
    bra.w   .Lend
.Lr_shade:
    move.l  %d2,%d4
    swap    %d4
    lsl.w   %d3,%d4
    move.l  %d1,%d5
    swap    %d5
    add.w   %d5,%d4
    move.w  %a0@(0,%d4:w:2),%d4
    moveq   #0,%d5
    move.b  %d4,%d5
    move.b  %a2@(0,%d5:w),%d4
    lsr.w   #2,%d4
    move.w  %a4@(0,%d4:w:2),%a1@
    adda.l  %a3,%a1
    add.l   %d6,%d1
    add.l   %d7,%d2
    dbra    %d0,.Lr_shade
    bra.w   .Lend
.Lr_dcomp:
    move.l  %d2,%d4
    swap    %d4
    lsl.w   %d3,%d4
    move.l  %d1,%d5
    swap    %d5
    add.w   %d5,%d4
    move.w  %a0@(0,%d4:w:2),%d4
    tst.w   %d4
    beq.s   1f
    lsr.w   #2,%d4
    move.w  %a4@(0,%d4:w:2),%a1@
1:  adda.l  %a3,%a1
    add.l   %d6,%d1
    add.l   %d7,%d2
    dbra    %d0,.Lr_dcomp
    bra.w   .Lend
.Lr_plain:
    move.l  %d2,%d4
    swap    %d4
    lsl.w   %d3,%d4
    move.l  %d1,%d5
    swap    %d5
    add.w   %d5,%d4
    move.w  %a0@(0,%d4:w:2),%d4
    lsr.w   #2,%d4
    move.w  %a4@(0,%d4:w:2),%a1@
    adda.l  %a3,%a1
    add.l   %d6,%d1
    add.l   %d7,%d2
    dbra    %d0,.Lr_plain
    bra.w   .Lend
.Lend:
    movem.l %sp@+,%d2-%d7/%a2-%a6
    rts

| void avp_span2(u16 *df, u16 *dc, const u16 *tf, const u16 *tc, s32 X, s32 Y, s32 sx, s32 sy, s32 n,
|                const u8 *shade, const u16 *lut)
| lut: RGB=ON (written values through lut[value >> 2]) or 0.
| Floor and ceiling span of one tile piece of DrawCeiling (maze_fast.c): the same texel index into two
| 128-wide textures, SRCSHADE, both destinations step one pixel.  n >= 1, indices 0..32767 (checked by the caller).
| Stack args after movem (11 regs = 44 B) + return address: first arg at 48(sp).
    .globl _avp_span2
_avp_span2:
    movem.l %d2-%d7/%a2-%a6,%sp@-
    move.l  %sp@(48),%a1            | df
    move.l  %sp@(52),%a5            | dc
    move.l  %sp@(56),%a0            | tf
    move.l  %sp@(60),%a4            | tc
    move.l  %sp@(64),%d1            | X
    move.l  %sp@(68),%d2            | Y
    move.l  %sp@(72),%d6            | sx
    move.l  %sp@(76),%d7            | sy
    move.l  %sp@(80),%d0            | n
    move.l  %sp@(84),%a2            | shade table
    move.l  %sp@(88),%a3            | RGB565 table (RGB=ON) or 0
    subq.l  #1,%d0
    bmi.w   .Ls2end
    moveq   #0,%d5
    moveq   #0,%d3
    cmpa.w  #0,%a3
    bne.s   .Ls2r
.Ls2:
    move.l  %d2,%d4
    swap    %d4
    lsl.w   #7,%d4
    move.l  %d1,%d5
    swap    %d5
    add.w   %d5,%d4
    move.w  %a0@(0,%d4:w:2),%d5
    move.w  %a4@(0,%d4:w:2),%d3
    moveq   #0,%d4
    move.b  %d5,%d4
    move.b  %a2@(0,%d4:w),%d5
    move.b  %d3,%d4
    move.b  %a2@(0,%d4:w),%d3
    move.w  %d5,%a1@+
    move.w  %d3,%a5@+
    add.l   %d6,%d1
    add.l   %d7,%d2
    dbra    %d0,.Ls2
    bra.s   .Ls2end
.Ls2r:
    move.l  %d2,%d4
    swap    %d4
    lsl.w   #7,%d4
    move.l  %d1,%d5
    swap    %d5
    add.w   %d5,%d4
    move.w  %a0@(0,%d4:w:2),%d5
    move.w  %a4@(0,%d4:w:2),%d3
    moveq   #0,%d4
    move.b  %d5,%d4
    move.b  %a2@(0,%d4:w),%d5
    move.b  %d3,%d4
    move.b  %a2@(0,%d4:w),%d3
    lsr.w   #2,%d5
    lsr.w   #2,%d3
    move.w  %a3@(0,%d5:w:2),%a1@+
    move.w  %a3@(0,%d3:w:2),%a5@+
    add.l   %d6,%d1
    add.l   %d7,%d2
    dbra    %d0,.Ls2r
.Ls2end:
    movem.l %sp@+,%d2-%d7/%a2-%a6
    rts

| void avp_col16(u16 *dst, const u16 *texcol, s32 Y, s32 sy, s32 n, const u8 *shade)
| Wall column of DrawWalls (maze_walls.c): texture 128 wide read down one texel column (A1 x step 0),
| SRCSHADE, screen 320 wide one row per pixel.  Rows (Y >> 16) 0..255, n >= 1 (checked by the caller).
| Same texels and writes as avp_tex16 with sx = 0, sh1 = 7, mode 1.
    .globl _avp_col16
_avp_col16:
    movem.l %d2-%d5/%a2,%sp@-
    move.l  %sp@(24),%a1            | dst
    move.l  %sp@(28),%a0            | texture column
    move.l  %sp@(32),%d2            | Y
    move.l  %sp@(36),%d3            | sy
    move.l  %sp@(40),%d0            | n
    move.l  %sp@(44),%a2            | shade table
    subq.l  #1,%d0
    bmi.s   .Lc16end
    moveq   #0,%d4
    move.l  %d2,%d5                 | offset of the first texel: (Y >> 16) * 256 bytes
    clr.w   %d5
    lsr.l   #8,%d5
    add.l   %d3,%d2
.Lc16:                              | software pipelined: the next offset while this texel loads
    move.w  %a0@(0,%d5:l),%d1
    move.l  %d2,%d5
    clr.w   %d5
    move.b  %d1,%d4
    lsr.l   #8,%d5
    move.b  %a2@(0,%d4:w),%d1
    add.l   %d3,%d2
    move.w  %d1,%a1@
    lea     %a1@(640),%a1
    dbra    %d0,.Lc16
.Lc16end:
    movem.l %sp@+,%d2-%d5/%a2
    rts

| void avp_span1(u16 *dst, const u16 *tex, s32 X, s32 Y, s32 sx, s32 sy, s32 n, const u8 *shade)
| One row of a floor / ceiling piece (maze_fast.c, the part of it no wall covers): as one half of avp_span2.
    .globl _avp_span1
_avp_span1:
    movem.l %d2-%d7/%a2,%sp@-
    move.l  %sp@(32),%a1            | dst
    move.l  %sp@(36),%a0            | texture
    move.l  %sp@(40),%d1            | X
    move.l  %sp@(44),%d2            | Y
    move.l  %sp@(48),%d6            | sx
    move.l  %sp@(52),%d7            | sy
    move.l  %sp@(56),%d0            | n
    move.l  %sp@(60),%a2            | shade table
    subq.l  #1,%d0
    bmi.s   .Ls1end
    moveq   #0,%d3
.Ls1:
    move.l  %d2,%d4
    swap    %d4
    lsl.w   #7,%d4
    move.l  %d1,%d5
    swap    %d5
    add.w   %d5,%d4
    move.w  %a0@(0,%d4:w:2),%d5
    add.l   %d6,%d1
    move.b  %d5,%d3
    add.l   %d7,%d2
    move.b  %a2@(0,%d3:w),%d5
    move.w  %d5,%a1@+
    dbra    %d0,.Ls1
.Ls1end:
    movem.l %sp@+,%d2-%d7/%a2
    rts

| void avp_col16t(u16 *dst, const u16 *col, s32 Y, s32 sy, s32 n, const u8 *shade)
| Wall column from a texture copy laid out by columns (maze_walls.c, tex_cols): col = the 256 texels of the
| texel column one after another, so the reads walk through memory in order.  Same pixels as avp_col16.
    .globl _avp_col16t
_avp_col16t:
    movem.l %d2-%d7/%a2,%sp@-
    move.l  %sp@(32),%a1            | dst
    move.l  %sp@(36),%a0            | texel column
    move.l  %sp@(40),%d2            | Y
    move.l  %sp@(44),%d3            | sy
    move.l  %sp@(48),%d0            | n
    move.l  %sp@(52),%a2            | shade table
    moveq   #0,%d4
    lsr.l   #1,%d0                  | pairs of pixels, an odd one after them
    bcc.s   1f
    move.l  %d2,%d5
    swap    %d5
    add.l   %d3,%d2
    move.w  %a0@(0,%d5:w:2),%d1
    move.b  %d1,%d4
    move.b  %a2@(0,%d4:w),%d1
    move.w  %d1,%a1@
    lea     %a1@(640),%a1
1:  subq.l  #1,%d0
    bmi.s   .Lc16tend
.Lc16t:                             | two pixels a turn: both row numbers, both texels, both shades, both writes
    move.l  %d2,%d5
    swap    %d5
    add.l   %d3,%d2
    move.l  %d2,%d6
    swap    %d6
    add.l   %d3,%d2
    move.w  %a0@(0,%d5:w:2),%d1
    move.w  %a0@(0,%d6:w:2),%d7
    move.b  %d1,%d4
    moveq   #0,%d6
    move.b  %d7,%d6
    move.b  %a2@(0,%d4:w),%d1
    move.b  %a2@(0,%d6:w),%d7
    move.w  %d1,%a1@
    move.w  %d7,%a1@(640)
    lea     %a1@(1280),%a1
    dbra    %d0,.Lc16t
.Lc16tend:
    movem.l %sp@+,%d2-%d7/%a2
    rts

| void avp_row16d(u16 *dst, const u16 *texrow, s32 X, s32 sx, s32 n, const u8 *shade)
| Sprite column of the maze (jag_gpu.c, fast_blit): the texture is read along one row (A1 y step 0), SRCSHADE,
| DCOMPEN (a pixel that is 0 after shading is not written), screen 320 wide one row per pixel.
| Same texels and writes as avp_tex16 with sy = 0, sh1 = 7, mode 3.
    .globl _avp_row16d
_avp_row16d:
    movem.l %d2-%d5/%a2,%sp@-
    move.l  %sp@(24),%a1            | dst
    move.l  %sp@(28),%a0            | texture row
    move.l  %sp@(32),%d2            | X
    move.l  %sp@(36),%d3            | sx
    move.l  %sp@(40),%d0            | n
    move.l  %sp@(44),%a2            | shade table
    subq.l  #1,%d0
    bmi.s   .Lr16dend
    moveq   #0,%d4
    move.l  %d2,%d5
    swap    %d5
    add.l   %d3,%d2
.Lr16d:
    move.w  %a0@(0,%d5:w:2),%d1
    move.l  %d2,%d5
    swap    %d5
    move.b  %d1,%d4
    add.l   %d3,%d2
    move.b  %a2@(0,%d4:w),%d1
    tst.w   %d1
    beq.s   1f
    move.w  %d1,%a1@
1:  lea     %a1@(640),%a1
    dbra    %d0,.Lr16d
.Lr16dend:
    movem.l %sp@+,%d2-%d5/%a2
    rts
