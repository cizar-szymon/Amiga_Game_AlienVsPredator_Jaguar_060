; joypad.inc - pad bit numbers in joy_cur / joy_edge (built by readpad) and key test macros
; Reconstructed for the AvP Amiga port; not Rebellion's file.
; Bit numbers = Atari's standard layout; checked: FIRE_C 13, OPTION 9 (cart code), KEY_1 19,
; KEY_2 7, KEY_3 3, KEY_4 18 (SPCTRL gunList), KEY_8 5 (SPCTRL).

KEY_HASH	equ	0
KEY_9		equ	1
KEY_6		equ	2
KEY_3		equ	3
KEY_0		equ	4
KEY_8		equ	5
KEY_5		equ	6
KEY_2		equ	7
OPTION		equ	9
FIRE_C		equ	13
KEY_STAR	equ	16
KEY_7		equ	17
KEY_4		equ	18
KEY_1		equ	19
JOY_UP		equ	20
JOY_DOWN	equ	21
JOY_LEFT	equ	22
JOY_RIGHT	equ	23
FIRE_B		equ	25
PAUSE		equ	28
FIRE_A		equ	29

; test_key kname,kreg: Z set when the key combination in name_key (a long in the key table) is held.
; name_key with bit 31 set = "all of these keys", else "any" (from the cart code at $FF4A).
.macro		test_key	kname,kreg
		move.l	\kreg,d7
		not.l	d7
		move.l	\{kname}_key,d6
		eor.l	d6,d7
		bmi.s	.tk\~
		and.l	d6,d7
.tk\~:
.endm

; ns_test_key name,reg: simple test, Z clear when any key of name_key is held ($FF26)
.macro		ns_test_key	kname,kreg
		move.l	\kreg,d7
		move.l	\{kname}_key,d6
		and.l	d6,d7
.endm
