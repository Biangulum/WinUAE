; AROS test: type of the frame that FSAVE stores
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

; FRESTORE of a null frame marks the FPU as unused, some FPU instructions mark it
; as used again. The operating system saves the FPU registers of a task only when
; FSAVE does not store a null frame. Every case runs often enough to be
; translated by the JIT. The result is the part of the first word of the frame
; that contains its type, 0 = null frame.

	lea	vars(pc),a5
	bsr	init
	lea	null(pc),a4
	lea	cases(pc),a3
next:
	move.w	(a3)+,d0
	beq	finish
	ext.l	d0
	lea	cases(pc),a2
	add.l	d0,a2
	move.l	execbase(a5),a6
	jsr	-150(a6)             ; SuperState
	move.l	d0,d5
	move.l	#3000,d7
again:
	frestore (a4)
	moveq	#5,d1
	jsr	(a2)
	lea	frameend(pc),a0
	fsave	-(a0)
	move.l	(a0),d6
	subq.l	#1,d7
	bne	again
	frestore (a4)
	move.l	d5,d0
	jsr	-156(a6)             ; UserState
	move.l	d6,d0
	and.l	#$ff00f000,d0
	move.l	a3,a0
	lea	20(a3),a3
	bsr	print
	bra	next

nothing:
	nop
	rts
move:
	fmove.l	d1,fp0
	rts
branch:
	fbeq	brnext
brnext:
	rts
compare:
	fcmp.d	8(a4),fp1
	rts
; the instruction after FRESTORE marks the FPU again
twice:
	fmove.l	d1,fp0
	frestore (a4)
	fadd.x	fp0,fp1
	rts
reset:
	fmove.l	d1,fp0
	frestore (a4)
	rts

	include	"common.i"

; distance of the code from here, then the text for the result
cases:
	dc.w	nothing-cases
	dc.b	"nothing    ........",10
	dc.w	move-cases
	dc.b	"fmove      ........",10
	dc.w	branch-cases
	dc.b	"fbcc       ........",10
	dc.w	compare-cases
	dc.b	"fcmp       ........",10
	dc.w	twice-cases
	dc.b	"twice      ........",10
	dc.w	reset-cases
	dc.b	"reset      ........",10
	dc.w	0

resname:	dc.b	"DH0:fsave.txt",0
null:	dc.l	0,0,0,0
frame:	ds.b	256
frameend:
vars:	ds.b	128
