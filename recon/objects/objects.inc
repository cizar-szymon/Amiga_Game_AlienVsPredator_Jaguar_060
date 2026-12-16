; objects.inc - object list builder commands and object flags (objects module, no source)
; Reconstructed for the AvP Amiga port; not Rebellion's file.
; Build commands (word at the start of each list entry), from MAIN.S data in RDB.DTA ($20300):
BUILD_UNSCALED	equ	0
BUILD_SCALED	equ	1
BUILD_STOP	equ	-1
; MAZESCRN.INC screen_stop ($23148 ...):
BUILD_FADE	equ	3
KNOWN_BRANCH	equ	5
UNKNOWN_BRANCH	equ	6		; pause_list ($22FF2)
FIX_BRANCH	equ	7		; MAZESCRN.INC pause_list ($23040)
MID_STOP	equ	4		; pause_list ($22FF0)
BRANCH_ALWAYS	equ	2		; DoPause $CA88
BRANCH_NEVER	equ	1		; DoPause $CA60 (OP branch condition)

; ub_flags / sb_flags (byte)
OBJ_REFLECT	equ	$01
OBJ_RMW		equ	$02
OBJ_TRANS	equ	$04
OBJ_RELEASE	equ	$08
OBJ_IND		equ	$80000000	; dc.l OBJ_IND+pic in MAZESCRN.INC = $80xxxxxx (RDB.DTA $23048)

; unscaled object block (MAIN.S btest_obj comments: ub_data .. ub_flags; 16 bytes)
ub_data		equ	0
ub_xpos		equ	4
ub_ypos		equ	6
ub_width	equ	8
ub_height	equ	10
ub_scale	equ	12
ub_depth	equ	13
ub_index	equ	14
ub_flags	equ	15
ub_size		equ	16
