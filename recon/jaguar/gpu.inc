; gpu.inc - Jaguar GPU / DSP control registers
; Reconstructed for the AvP Amiga port; not Rebellion's file.

GPU_FLAGS	equ	$F02100
GPU_MTXC	equ	$F02104
GPU_MTXA	equ	$F02108
GPU_END		equ	$F0210C
GPU_PC		equ	$F02110
GPU_CTRL	equ	$F02114
GPU_HIDATA	equ	$F02118
GPU_REMAIN	equ	$F0211C
GPU_DIVCTRL	equ	$F0211C

DSP_FLAGS	equ	$F1A100
DSP_MTXC	equ	$F1A104
DSP_MTXA	equ	$F1A108
DSP_END		equ	$F1A10C
DSP_PC		equ	$F1A110
DSP_CTRL	equ	$F1A114
DSP_MOD		equ	$F1A118
DSP_DIVCTRL	equ	$F1A11C

; G_CTRL / D_CTRL bits
GPU_GO		equ	$01
DSP_GO		equ	$01
CPUINT		equ	$02
FORCEINT0	equ	$04
SINGLE_STEP	equ	$08
SINGLE_GO	equ	$10
