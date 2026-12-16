; avpsound.inc - sound macros used by AvP's game modules
; Reconstructed for the AvP Amiga port; not Rebellion's file. Each expansion copied from the
; cart code at the given address (RDB.SYM names, 8 chars; full names here are our choice).
; FX_<name> = effect descriptor in .data of the music module (global, in RDB.SYM).

; sfx [name]: play effect ($C218, MAZE.S "sfx bsxp1"); without a name d0 holds the descriptor
.macro		sfx	fxname
		movem.l	d1-d4/a0-a4,-(sp)
		moveq	#-1,d2
		moveq	#-1,d1
.if \?fxname
		move.l	#FX_\fxname,d0	; \?arg = 1 when the argument is given (rmac)
.endif
		jsr	DoEffect
		movem.l	(sp)+,d1-d4/a0-a4
.endm

; safe_sfx [name]: same, also keeps d0; without a name d0 already holds the descriptor
; ($18C08 FONT.S "safe_sfx typ1b", $1683A AMP.S "safe_sfx")
.macro		safe_sfx	fxname
		movem.l	d0-d4/a0-a4,-(sp)
		moveq	#-1,d2
		moveq	#-1,d1
.if \?fxname
		move.l	#FX_\fxname,d0	; \?arg = 1 when the argument is given (rmac)
.endif
		jsr	DoEffect
		movem.l	(sp)+,d0-d4/a0-a4
.endm

; wep_sfx [name]: placed effect, d3 = 1 ($C608, MAZE.S "wep_sfx death")
.macro		wep_sfx	fxname
		movem.l	d1-d4/a0-a4,-(sp)
		moveq	#-1,d2
		moveq	#-1,d1
.if \?fxname
		move.l	#FX_\fxname,d0
.endif
		moveq	#1,d3
		jsr	PlacedEffect
		movem.l	(sp)+,d1-d4/a0-a4
.endm

; pause_sfx [name]: placed effect, d3 = 0 ($CB44, MAZESCRN.S "pause_sfx cock1b")
.macro		pause_sfx	fxname
		movem.l	d1-d4/a0-a4,-(sp)
		moveq	#-1,d2
		moveq	#-1,d1
.if \?fxname
		move.l	#FX_\fxname,d0
.endif
		clr.l	d3
		jsr	PlacedEffect
		movem.l	(sp)+,d1-d4/a0-a4
.endm

; un_loop [var]: stop looped effect with ID in d0 or in var ($C160; with var $DEB8)
.macro		un_loop	idvar
		movem.l	d0-d1/a0-a1,-(sp)
.if \?idvar
		move.l	\idvar,d0
.endif
		jsr	StopLoop
		movem.l	(sp)+,d0-d1/a0-a1
.endm

; unloop_all ($C288)
.macro		unloop_all
		movem.l	d0-d1/a0-a1,-(sp)
		jsr	UnLoopAll
		movem.l	(sp)+,d0-d1/a0-a1
.endm

; music: a0 = tune, a1 = sample RAM ($87DC); start_music is only in .if START_IGM code
.macro		ram_music
		jsr	StartMusic
.endm

.macro		start_music
		jsr	StartMusic
.endm

; stop_music ($F1C2)
.macro		stop_music
		jsr	StopMusic
.endm

; init_sounds ($860C), kill_sounds ($858A)
.macro		init_sounds
		jsr	InitSynth
.endm

.macro		kill_sounds
		jsr	KillSynth
.endm
