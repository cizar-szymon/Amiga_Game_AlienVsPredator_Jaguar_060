; jaguar.inc - Atari Jaguar hardware register addresses (Tom, Jerry)
; Reconstructed for the AvP Amiga port; not Rebellion's file. Names as used by AvP's sources,
; values from the Jaguar hardware reference; checked against RDB.SYM and the cart code
; (tools/cmp_module.py). Only what AvP's sources use.

; ---- Tom: video / object processor
MEMCON1		equ	$F00000
MEMCON2		equ	$F00002
HC		equ	$F00004
VC		equ	$F00006
LPH		equ	$F00008
LPV		equ	$F0000A
OB0		equ	$F00010
OB1		equ	$F00012
OB2		equ	$F00014
OB3		equ	$F00016
OLP		equ	$F00020
OBF		equ	$F00026
VMODE		equ	$F00028
BORD1		equ	$F0002A
BORD2		equ	$F0002C
BORDER		equ	$F0002A		; MAIN.S writes BORDER (cart: $F0002A)
HP		equ	$F0002E
HBB		equ	$F00030
HBE		equ	$F00032
HS		equ	$F00034
HVS		equ	$F00036
HDB1		equ	$F00038
HDB2		equ	$F0003A
HDE		equ	$F0003C
VP		equ	$F0003E
VBB		equ	$F00040
VBE		equ	$F00042
VS		equ	$F00044
VDB		equ	$F00046
VDE		equ	$F00048
VEB		equ	$F0004A
VEE		equ	$F0004C
VI		equ	$F0004E
PIT0		equ	$F00050
PIT1		equ	$F00052
HEQ		equ	$F00054
BG		equ	$F00058
INT1		equ	$F000E0
INT2		equ	$F000E2
CLUT		equ	$F00400
LBUFA		equ	$F00800
LBUFB		equ	$F01000
LBUFC		equ	$F01800

; GPU local RAM (layout.inc needs it before gpu.inc)
GPU_RAM		equ	$F03000
GPU_ENDRAM	equ	$F04000

; ---- Jerry
JPIT1		equ	$F10000
JPIT2		equ	$F10002
JPIT3		equ	$F10004
JPIT4		equ	$F10006
CLK1		equ	$F10010
CLK2		equ	$F10012
CHRO_CLK	equ	$F10014
J_INT		equ	$F10020
JOYIN		equ	$F14000		; JOYSTICK (pad matrix, word write selects row)
JOYBUTS		equ	$F14002		; buttons; bit 4 = video type (1 NTSC, 0 PAL)
CONFIG		equ	$F14002
DSP_RAM		equ	$F1B000
DSP_ENDRAM	equ	$F1D000
