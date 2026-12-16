; video.inc - Jaguar VMODE values
; Reconstructed for the AvP Amiga port; not Rebellion's file.

VIDEN		equ	$0001
CRY16		equ	$0000
RGB24		equ	$0002
DIRECT16	equ	$0004
RGB16		equ	$0006
GENLOCK		equ	$0008
INCEN		equ	$0010
BINC		equ	$0020
CSYNC		equ	$0040
BGEN		equ	$0080
VARMOD		equ	$0100
PWIDTH1		equ	$0000
PWIDTH2		equ	$0200
PWIDTH3		equ	$0400
PWIDTH4		equ	$0600

; AvP writes VMODE as #vmode+VMODE_xxx: cart $90C6/$F1DC/$10228 move.w #$6C1 (CRY),
; $1BEBC #$6C7 (RGB16)
vmode		equ	VIDEN|BGEN|CSYNC|PWIDTH4	; $6C1
VMODE_CRY16	equ	CRY16
VMODE_RGB16	equ	RGB16
VMODE_RGB24	equ	RGB24
