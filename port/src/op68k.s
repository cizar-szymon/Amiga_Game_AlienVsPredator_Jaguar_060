| Object Processor picture (jag_hw.c), 68060: colour conversion of one line.
| void op_conv_line(u16 *out, const u16 *lb, const u16 *base, const u8 *dirty, const u16 *lut, s32 nblk, u16 *tmp, s32 shift, s32 rawbase)
| shift: the colour index is CRY >> shift (0: 64K table, 2: 16K table)
| nblk blocks of 8 pixels: block b from lb (dirty[b] != 0) or base, through lut, into tmp (16 bytes, 16-aligned),
| then MOVE16 to out (16-aligned): the output line is written without reading it into the cache first.
| lb, base and out point at the first block.  Stack args after movem (11 regs = 44 B) + return: first at 48(sp).
    .globl _op_conv_line
_op_conv_line:
    movem.l %d2-%d7/%a2-%a6,%sp@-
    move.l  %sp@(48),%a1            | out
    move.l  %sp@(52),%a2            | lb
    move.l  %sp@(56),%a3            | base
    move.l  %sp@(60),%a4            | dirty
    move.l  %sp@(64),%a5            | lut
    move.l  %sp@(68),%d7            | nblk
    move.l  %sp@(72),%a6            | tmp
    move.l  %sp@(76),%d5            | shift
    move.l  %sp@(80),%d6            | 1: base blocks are RGB565 already (RGB=ON), copied as they are
    subq.l  #1,%d7
    bmi.w   .Lcend
    moveq   #0,%d0                  | byte offset of the block
    moveq   #0,%d1
    moveq   #0,%d2
    moveq   #0,%d3
    moveq   #0,%d4
.Lcl:
    lea     %a3@(0,%d0:l),%a0
    tst.b   %a4@+
    beq.s   .Lcbase
    lea     %a2@(0,%d0:l),%a0
    bra.s   .Lcb
.Lcbase:
    tst.l   %d6
    beq.s   .Lcb
    move.l  %a0@+,%a6@
    move.l  %a0@+,%a6@(4)
    move.l  %a0@+,%a6@(8)
    move.l  %a0@+,%a6@(12)
    bra.s   .Lcw
.Lcb:
    move.w  %a0@+,%d1
    move.w  %a0@+,%d2
    move.w  %a0@+,%d3
    move.w  %a0@+,%d4
    lsr.l   %d5,%d1
    lsr.l   %d5,%d2
    lsr.l   %d5,%d3
    lsr.l   %d5,%d4
    move.w  %a5@(0,%d1:l:2),%a6@
    move.w  %a5@(0,%d2:l:2),%a6@(2)
    move.w  %a5@(0,%d3:l:2),%a6@(4)
    move.w  %a5@(0,%d4:l:2),%a6@(6)
    move.w  %a0@+,%d1
    move.w  %a0@+,%d2
    move.w  %a0@+,%d3
    move.w  %a0@+,%d4
    lsr.l   %d5,%d1
    lsr.l   %d5,%d2
    lsr.l   %d5,%d3
    lsr.l   %d5,%d4
    move.w  %a5@(0,%d1:l:2),%a6@(8)
    move.w  %a5@(0,%d2:l:2),%a6@(10)
    move.w  %a5@(0,%d3:l:2),%a6@(12)
    move.w  %a5@(0,%d4:l:2),%a6@(14)
.Lcw:
    move16  %a6@+,%a1@+
    lea     %a6@(-16),%a6
    add.l   #16,%d0
    dbra    %d7,.Lcl
.Lcend:
    movem.l %sp@+,%d2-%d7/%a2-%a6
    rts

| void op_conv_rgb16(u16 *out, const u16 *lb, const u16 *base, const u8 *dirty, s32 nblk, u16 *tmp)
| As op_conv_line for the Jaguar's RGB16 mode (R5 B5 G6 -> RGB565: R5 G6 B5): no table, two pixels per long:
| out = (v & $F800F800) | ((v & $003F003F) << 5) | ((v >> 6) & $001F001F)
    .globl _op_conv_rgb16
_op_conv_rgb16:
    movem.l %d2-%d7/%a2-%a6,%sp@-
    move.l  %sp@(48),%a1            | out
    move.l  %sp@(52),%a2            | lb
    move.l  %sp@(56),%a3            | base
    move.l  %sp@(60),%a4            | dirty
    move.l  %sp@(64),%d7            | nblk
    move.l  %sp@(68),%a6            | tmp
    subq.l  #1,%d7
    bmi.w   .Lrend
    moveq   #0,%d0                  | byte offset of the block
    move.l  #0xF800F800,%d4
    move.l  #0x003F003F,%d5
    move.l  #0x001F001F,%d6
    moveq   #3,%d3
.Lrl:
    lea     %a3@(0,%d0:l),%a0
    tst.b   %a4@+
    beq.s   .Lrb
    lea     %a2@(0,%d0:l),%a0
.Lrb:
    move.l  %a6,%a5
    moveq   #3,%d3
.Lrp:
    move.l  %a0@+,%d1
    move.l  %d1,%d2
    and.l   %d5,%d2
    lsl.l   #5,%d2
    lsr.l   #6,%d1
    and.l   %d6,%d1
    or.l    %d2,%d1
    move.l  %a0@(-4),%d2
    and.l   %d4,%d2
    or.l    %d2,%d1
    move.l  %d1,%a5@+
    dbra    %d3,.Lrp
    move16  %a6@+,%a1@+
    lea     %a6@(-16),%a6
    add.l   #16,%d0
    dbra    %d7,.Lrl
.Lrend:
    movem.l %sp@+,%d2-%d7/%a2-%a6
    rts
