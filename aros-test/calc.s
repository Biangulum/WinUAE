; AROS test: calculation, self-modifying code, exceptions and FPU in one task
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

; calc.txt gets the results, time.txt the time in ticks (1/50 s) before and
; after groups of them.

buffer = 12
timefile = 16
oldtrap = 20
trapsum = 24
double = 28
stamp = 36

	lea	vars(pc),a5
	bsr	init
	lea	timename(pc),a0
	bsr	create
	move.l	d0,timefile(a5)
	move.l	execbase(a5),a6
	move.l	#300000,d0
	move.l	#$10001,d1
	jsr	-198(a6)             ; AllocMem
	move.l	d0,buffer(a5)
	bsr	tick
; 1 crc32
	move.l	buffer(a5),a2
	move.l	#65535,d2
	move.l	#$12345678,d0
crcfill:
	move.l	d0,d1
	lsr.l	#1,d1
	btst	#0,d0
	beq	crcf2
	eor.l	#$A3000000,d1
crcf2:
	move.l	d1,d0
	move.b	d0,(a2)+
	dbra	d2,crcfill
	moveq	#15,d5
	moveq	#-1,d0
crcrep:
	move.l	buffer(a5),a2
	move.l	#65535,d2
crcbyte:
	moveq	#0,d1
	move.b	(a2)+,d1
	eor.l	d1,d0
	moveq	#7,d3
crcbit:
	lsr.l	#1,d0
	bcc	crcn
	eor.l	#$EDB88320,d0
crcn:
	dbra	d3,crcbit
	dbra	d2,crcbyte
	dbra	d5,crcrep
	not.l	d0
	lea	n1(pc),a0
	bsr	print
; 2 sieve: number of primes below 200000 = 17984 = $4640
	moveq	#4,d6
sieverep:
	move.l	buffer(a5),a2
	move.l	#49999,d0
sclr:
	clr.l	(a2)+
	dbra	d0,sclr
	move.l	buffer(a5),a2
	moveq	#2,d1
	moveq	#0,d0
sieve:
	tst.b	0(a2,d1.l)
	bne	snext
	addq.l	#1,d0
	move.l	d1,d2
	add.l	d1,d2
smark:
	cmp.l	#200000,d2
	bcc	snext
	st	0(a2,d2.l)
	add.l	d1,d2
	bra	smark
snext:
	addq.l	#1,d1
	cmp.l	#200000,d1
	bcs	sieve
	dbra	d6,sieverep
	lea	n2(pc),a0
	bsr	print
; 3 shell sort of 20000 longs, checksum and number of wrong neighbours
	move.l	buffer(a5),a2
	move.l	#19999,d2
	move.l	#1,d0
rfill:
	mulu.l	#1103515245,d0
	add.l	#12345,d0
	move.l	d0,(a2)+
	dbra	d2,rfill
	move.l	buffer(a5),a2
	move.l	#9841,d7
sgap:
	move.l	d7,d1
sout:
	move.l	0(a2,d1.l*4),d3
	move.l	d1,d2
sin1:
	cmp.l	d7,d2
	bcs	splace
	move.l	d2,d4
	sub.l	d7,d4
	move.l	0(a2,d4.l*4),d5
	cmp.l	d3,d5
	ble	splace
	move.l	d5,0(a2,d2.l*4)
	move.l	d4,d2
	bra	sin1
splace:
	move.l	d3,0(a2,d2.l*4)
	addq.l	#1,d1
	cmp.l	#20000,d1
	bcs	sout
	divu.l	#3,d7
	tst.l	d7
	bne	sgap
	moveq	#0,d0
	moveq	#0,d6
	move.l	#19998,d1
scheck:
	move.l	(a2)+,d2
	rol.l	#5,d0
	eor.l	d2,d0
	cmp.l	(a2),d2
	ble	sok
	addq.l	#1,d6
sok:
	dbra	d1,scheck
	lea	n3(pc),a0
	bsr	print
	move.l	d6,d0
	lea	n3b(pc),a0
	bsr	print
; 4 multiplication and division
	move.l	#1,d0
	moveq	#0,d1
	moveq	#5,d6
mdrep:
	move.l	#65535,d2
muldiv:
	mulu.l	#1103515245,d0
	add.l	#12345,d0
	move.l	d2,d3
	lsl.l	#4,d3
	or.l	#1,d3
	move.l	d0,d4
	divu.l	d3,d5:d4
	add.l	d4,d1
	rol.l	#3,d1
	eor.l	d5,d1
	move.l	d0,d4
	divs.l	d3,d5:d4
	sub.l	d4,d1
	add.l	d5,d1
	move.w	d0,d4
	muls.w	d3,d4
	add.l	d4,d1
	move.l	d0,d4
	lsr.l	#4,d4
	divu.w	#$7fff,d4
	add.l	d4,d1
	dbra	d2,muldiv
	dbra	d6,mdrep
	move.l	d1,d0
	lea	n4(pc),a0
	bsr	print
	bsr	tick
; 5 self-modifying code: sum of i*7 for i = 0..1999 = 13993000 = $D58428
	move.l	execbase(a5),a6
	move.l	buffer(a5),a2
	move.w	#$203c,(a2)
	move.w	#$4e75,6(a2)
	moveq	#0,d6
	move.l	#1999,d7
smc:
	move.l	d7,d0
	mulu.l	#7,d0
	move.l	d0,2(a2)
	jsr	-636(a6)             ; CacheClearU
	jsr	(a2)
	add.l	d0,d6
	dbra	d7,smc
	move.l	d6,d0
	lea	n5(pc),a0
	bsr	print
; the same with CacheClearE for the changed range, and a loop in the changed code
	move.l	buffer(a5),a2
	move.l	#$7000726f,(a2)      ; moveq #0,d0; moveq #111,d1
	move.l	#$06800000,4(a2)     ; addi.l #x,d0
	move.l	#$000051c9,8(a2)
	move.l	#$fff84e75,12(a2)    ; dbra d1,-8; rts
	moveq	#0,d6
	move.l	#1999,d7
smc2:
	move.w	d7,8(a2)
	move.l	a2,a0
	moveq	#16,d0
	move.l	#$808,d1
	jsr	-642(a6)             ; CacheClearE
	jsr	(a2)
	add.l	d0,d6
	dbra	d7,smc2
	move.l	d6,d0
	lea	n5b(pc),a0
	bsr	print
; 6 exceptions through tc_TrapCode
	sub.l	a1,a1
	jsr	-294(a6)             ; FindTask
	move.l	d0,a2
	move.l	50(a2),oldtrap(a5)   ; tc_TrapCode
	lea	trapcode(pc),a0
	move.l	a0,50(a2)
	moveq	#0,d6
	move.l	#999,d7
trloop:
	trap	#3
	add.l	d7,d6
	illegal
	add.l	d7,d6
	moveq	#0,d1
	move.l	d7,d2
	divu.w	d1,d2
	add.l	d2,d6
	dbra	d7,trloop
	move.l	oldtrap(a5),50(a2)
	move.l	d6,d0
	lea	n6(pc),a0
	bsr	print
	move.l	trapsum(a5),d0
	lea	n6b(pc),a0
	bsr	print
	bsr	tick
; 7 FPU: iterations of a mandelbrot set and the sum of the last values
	bsr	mandel
	lea	n7(pc),a0
	bsr	print
	fmove.d	fp7,double(a5)
	move.l	double(a5),d0
	lea	n7b(pc),a0
	bsr	print
	move.l	double+4(a5),d0
	lea	n7c(pc),a0
	bsr	print
	bsr	tick
	move.l	timefile(a5),d1
	move.l	dosbase(a5),a6
	jsr	-36(a6)              ; Close
	bra	finish

; exception handler: the number of the exception is on top of the stack
trapcode:
	move.l	d0,-(sp)
	move.l	4(sp),d0
	move.l	a0,-(sp)
	lea	vars(pc),a0
	add.l	d0,trapsum(a0)
	move.l	(sp)+,a0
	cmp.l	#4,d0                ; ILLEGAL: continue after the instruction
	bne	tc1
	addq.l	#2,10(sp)
tc1:
	move.l	(sp)+,d0
	addq.l	#4,sp
	rte

; mandelbrot set of 128 * 96 points: d0 = sum of the iterations, fp7 = sum of the last values
mandel:
	movem.l	d1-d7,-(sp)
	moveq	#0,d0
	fmove.d	#0.0,fp7
	fmove.d	#4.0,fp6
	move.l	#95,d2
my:
	move.l	#127,d1
mx:
	fmove.l	d1,fp0
	fdiv.d	#42.6,fp0
	fsub.d	#2.2,fp0
	fmove.l	d2,fp1
	fdiv.d	#38.4,fp1
	fsub.d	#1.25,fp1
	fmove.d	#0.0,fp2
	fmove.d	#0.0,fp3
	move.l	#255,d3
mi1:
	fmove.x	fp2,fp4
	fmul.x	fp4,fp4
	fmove.x	fp3,fp5
	fmul.x	fp5,fp5
	fadd.x	fp5,fp4
	fcmp.x	fp6,fp4
	fbogt	mout
	addq.l	#1,d0
	fmul.x	fp2,fp3
	fadd.x	fp3,fp3
	fadd.x	fp1,fp3
	fsub.x	fp5,fp4
	fsub.x	fp5,fp4
	fadd.x	fp0,fp4
	fmove.x	fp4,fp2
	dbra	d3,mi1
mout:
	fadd.x	fp4,fp7
	dbra	d1,mx
	dbra	d2,my
	movem.l	(sp)+,d1-d7
	rts

; writes the time since midnight in ticks
tick:
	movem.l	d0-d7/a0-a6,-(sp)
	move.l	dosbase(a5),a6
	lea	stamp(a5),a0
	move.l	a0,d1
	jsr	-192(a6)             ; DateStamp
	move.l	stamp+4(a5),d0
	mulu.l	#3000,d0
	add.l	stamp+8(a5),d0
	lea	nt(pc),a0
	move.l	timefile(a5),d1
	bsr	write
	movem.l	(sp)+,d0-d7/a0-a6
	rts

	include	"common.i"

resname:	dc.b	"DH0:calc.txt",0
timename:	dc.b	"DH0:time.txt",0
n1:	dc.b	"crc32      ........",10
n2:	dc.b	"sieve      ........",10
n3:	dc.b	"sort sum   ........",10
n3b:	dc.b	"sort wrong ........",10
n4:	dc.b	"mul div    ........",10
n5:	dc.b	"selfmod U  ........",10
n5b:	dc.b	"selfmod E  ........",10
n6:	dc.b	"traps      ........",10
n6b:	dc.b	"trap no.   ........",10
n7:	dc.b	"mandelbrot ........",10
n7b:	dc.b	"fpu sum hi ........",10
n7c:	dc.b	"fpu sum lo ........",10
nt:	dc.b	"ticks      ........",10
vars:	ds.b	128
