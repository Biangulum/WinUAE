; AROS test: common part of the programs that write results as text
;
; Copyright 2026 Drazen Hudoletnjak
;
; This program is free software; you can redistribute it and/or modify
; it under the terms of the GNU General Public License version 2 as
; published by the Free Software Foundation.
;
; This program is distributed in the hope that it will be useful,
; but WITHOUT ANY WARRANTY; without even the implied warranty of
; MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
; GNU General Public License for more details.

; A program sets a5 to its variables, calls init, prints lines of 20 characters
; with a value and jumps to finish. It includes this file after its code and
; defines resname, the name of its result file, and vars, 128 bytes. The first
; 12 bytes of vars belong to this file:

execbase = 0
dosbase = 4
resfile = 8

; returns a6 = exec.library
init:
	move.l	4.w,a6
	move.l	a6,execbase(a5)
	lea	dosname(pc),a1
	moveq	#0,d0
	jsr	-552(a6)             ; OpenLibrary
	move.l	d0,dosbase(a5)
	lea	resname(pc),a0
	bsr	create
	move.l	d0,resfile(a5)
	move.l	execbase(a5),a6
	rts

; opens the new file a0, returns the file handle in d0
create:
	move.l	a0,d1
	move.l	#1006,d2             ; MODE_NEWFILE
	move.l	dosbase(a5),a6
	jsr	-30(a6)              ; Open
	rts

finish:
	move.l	dosbase(a5),a6
	move.l	resfile(a5),d1
	jsr	-36(a6)              ; Close
	moveq	#0,d0
	rts

; writes the 20 characters at a0 with d0 as hexadecimal digits before the last
; one, a line feed; keeps all registers
print:
	move.l	d1,-(sp)
	move.l	resfile(a5),d1
	bsr	write
	move.l	(sp)+,d1
	rts
; the same for the file handle d1
write:
	movem.l	d0-d7/a0-a6,-(sp)
	lea	19(a0),a1
	moveq	#7,d3
wrdigit:
	move.l	d0,d2
	and.b	#15,d2
	cmp.b	#10,d2
	bcs	wrnum
	addq.b	#7,d2
wrnum:
	add.b	#48,d2
	move.b	d2,-(a1)
	lsr.l	#4,d0
	dbra	d3,wrdigit
	move.l	a0,d2
	moveq	#20,d3
	move.l	dosbase(a5),a6
	jsr	-48(a6)              ; Write
	movem.l	(sp)+,d0-d7/a0-a6
	rts

dosname:	dc.b	"dos.library",0
