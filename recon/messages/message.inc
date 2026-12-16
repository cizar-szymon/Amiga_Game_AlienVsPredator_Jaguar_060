; message.inc - debug message macro
; Reconstructed for the AvP Amiga port; not Rebellion's file.
; In the release build (NO_DEBUG) the macro generates nothing: at $11970 (DOORS.S
; "message 'can't find lift door!'") the beq.s is followed directly by bra.s, and none of the
; message strings is in RDB.TXT / RDB.DTA.

.macro		message	text
.endm
