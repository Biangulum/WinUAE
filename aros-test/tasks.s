; AROS test: several tasks that use the FPU at the same time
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

; Part 1: a calculation with many registers must give the same result alone and
; in three tasks at the same time. Part 2: two tasks keep numbers in FP0-FP7 for
; half a second and check them all the time, while the system switches between
; them. New tasks are important here: their FPU state is a null frame at first.

maintask = 12
sigmask = 16
finished = 20
stop = 24
results = 28
wrong = 36
switches = 40

	lea	vars(pc),a5
	bsr	init
	sub.l	a1,a1
	jsr	-294(a6)             ; FindTask
	move.l	d0,maintask(a5)
	moveq	#-1,d0
	jsr	-330(a6)             ; AllocSignal
	moveq	#0,d1
	bset	d0,d1
	move.l	d1,sigmask(a5)

; part 1: d5 and d6 = the results of the calculation alone
	moveq	#1,d0
	bsr	work
	move.l	d0,d5
	lea	n1(pc),a0
	bsr	print
	moveq	#77,d0
	bsr	work
	move.l	d0,d6
	lea	n2(pc),a0
	bsr	print
	moveq	#9,d7
round1:
	lea	work(pc),a1
	bsr	twotasks
	moveq	#1,d0
	bsr	work
	move.l	d5,d1
	bsr	check
	bsr	waittasks
	bsr	checktasks
	dbra	d7,round1
	bsr	total

; part 2
	moveq	#1,d5
	moveq	#77,d6
	moveq	#9,d7
round2:
	clr.l	stop(a5)
	lea	hold(pc),a1
	bsr	twotasks
	move.l	execbase(a5),a0
	move.l	284(a0),d4           ; DispCount
	move.l	dosbase(a5),a6
	moveq	#25,d1
	jsr	-198(a6)             ; Delay
	moveq	#1,d0
	move.l	d0,stop(a5)
	move.l	execbase(a5),a0
	move.l	284(a0),d0
	sub.l	d4,d0
	add.l	d0,switches(a5)
	bsr	waittasks
	bsr	checktasks
	dbra	d7,round2
	bsr	total
; the check is worth nothing without switches between the two tasks
	moveq	#0,d0
	cmp.l	#100,switches(a5)
	bcs	few
	moveq	#1,d0
few:
	lea	n5(pc),a0
	bsr	print
	bra	finish

; prints the number of wrong results and starts counting again
total:
	move.l	wrong(a5),d0
	clr.l	wrong(a5)
	lea	n4(pc),a0
	bra	print

; d0 = result, d1 = expected result
check:
	cmp.l	d1,d0
	beq	right
	addq.l	#1,wrong(a5)
	lea	n3(pc),a0
	bra	print
right:
	rts
checktasks:
	move.l	results(a5),d0
	move.l	d5,d1
	bsr	check
	move.l	results+4(a5),d0
	move.l	d6,d1
	bra	check

; starts the function a1 in two new tasks, with 1 and 77 in d0
twotasks:
	clr.l	finished(a5)
	moveq	#1,d0
	lea	results(a5),a2
	bsr	newtask
	moveq	#77,d0
	lea	results+4(a5),a2
	bra	newtask

waittasks:
	move.l	execbase(a5),a6
	cmp.l	#2,finished(a5)
	beq	waited
	move.l	sigmask(a5),d0
	jsr	-318(a6)             ; Wait
	bra	waittasks
waited:
	rts

; a new task that calls the function a1 with d0 and stores the result at a2
newtask:
	movem.l	d2-d7/a1-a4,-(sp)
	move.l	d0,d2
	move.l	a1,a4
	move.l	execbase(a5),a6
	move.l	#8400,d0
	move.l	#$10001,d1
	jsr	-198(a6)             ; AllocMem
	move.l	d0,a3
	move.b	#1,8(a3)             ; ln_Type = NT_TASK
	lea	taskname(pc),a0
	move.l	a0,10(a3)            ; ln_Name
	lea	200(a3),a0
	move.l	a0,58(a3)            ; tc_SPLower
	lea	8392(a3),a0
	move.l	a0,62(a3)            ; tc_SPUpper
	move.l	a0,54(a3)            ; tc_SPReg
	lea	78(a3),a0            ; tc_MemEntry = empty list
	move.l	a0,74(a3)
	lea	74(a3),a0
	move.l	a0,82(a3)
	lea	100(a3),a0
	move.l	a0,88(a3)            ; tc_UserData
	move.l	d2,(a0)
	move.l	a2,4(a0)
	move.l	a4,8(a0)
	move.l	a3,a1
	lea	taskcode(pc),a2
	sub.l	a3,a3
	jsr	-282(a6)             ; AddTask
	movem.l	(sp)+,d2-d7/a1-a4
	rts
taskcode:
	lea	vars(pc),a5
	move.l	4.w,a6
	sub.l	a1,a1
	jsr	-294(a6)             ; FindTask
	move.l	d0,a3
	move.l	88(a3),a3
	move.l	(a3),d0
	move.l	8(a3),a0
	jsr	(a0)
	move.l	4(a3),a0
	move.l	d0,(a0)
	addq.l	#1,finished(a5)
	move.l	maintask(a5),a1
	move.l	sigmask(a5),d0
	move.l	4.w,a6
	jsr	-324(a6)             ; Signal
	rts

; calculation with many registers: d0 = seed, result d0
work:
	movem.l	d1-d7/a0-a4,-(sp)
	fmovem.x fp0-fp7,-(sp)
	move.l	d0,d1
	fmove.l	d0,fp0
	fmove.d	#0.0,fp1
	fmove.d	#1.0,fp2
	fmove.d	#0.7310585786,fp3
	fmove.d	#3.14159265358979,fp4
	move.l	d0,d2
	not.l	d2
	move.l	d0,a0
	move.l	d2,a1
	move.l	#30000,d7
wloop:
	mulu.l	#69069,d1
	addq.l	#1,d1
	rol.l	#7,d2
	eor.l	d1,d2
	add.l	d2,a0
	sub.l	d1,a1
	move.l	d1,d3
	swap	d3
	and.l	#$ffff,d3
	fmove.l	d3,fp5
	fmul.x	fp3,fp5
	fadd.x	fp5,fp1
	fmove.x	fp1,fp6
	fdiv.x	fp4,fp6
	fadd.x	fp2,fp6
	fsqrt.x	fp6,fp6
	fadd.x	fp6,fp0
	fmove.l	fp0,d4
	eor.l	d4,d2
	add.l	a0,d2
	move.l	d2,d5
	lsr.l	#3,d5
	add.l	a1,d5
	eor.l	d5,d2
	dbra	d7,wloop
	fmove.d	fp0,-(sp)
	move.l	(sp)+,d3
	eor.l	d3,d2
	move.l	(sp)+,d3
	eor.l	d3,d2
	move.l	d2,d0
	fmovem.x (sp)+,fp0-fp7
	movem.l	(sp)+,d1-d7/a0-a4
	rts

; keeps d0 + 1/3 ... d0 + 8/3 in fp0-fp7 until stop is set: result d0, or
; $BAD0000n when the number in fpn has changed
hold:
	movem.l	d1-d7/a0-a6,-(sp)
	fmovem.x fp0-fp7,-(sp)
	move.l	d0,d6
	fmove.l	d6,fp0
	fadd.d	#0.33333333333333331,fp0
	fmove.l	d6,fp1
	fadd.d	#0.66666666666666663,fp1
	fmove.l	d6,fp2
	fadd.d	#1,fp2
	fmove.l	d6,fp3
	fadd.d	#1.3333333333333333,fp3
	fmove.l	d6,fp4
	fadd.d	#1.6666666666666667,fp4
	fmove.l	d6,fp5
	fadd.d	#2,fp5
	fmove.l	d6,fp6
	fadd.d	#2.3333333333333335,fp6
	fmove.l	d6,fp7
	fadd.d	#2.6666666666666665,fp7
	fmove.d	fp0,-(sp)
	fmove.d	fp1,-(sp)
	fmove.d	fp2,-(sp)
	fmove.d	fp3,-(sp)
	fmove.d	fp4,-(sp)
	fmove.d	fp5,-(sp)
	fmove.d	fp6,-(sp)
	fmove.d	fp7,-(sp)
	move.l	sp,a2
hloop:
	fmove.d	fp0,-(sp)
	move.l	(sp)+,d0
	move.l	(sp)+,d1
	moveq	#0,d2
	cmp.l	56(a2),d0
	bne	bad
	cmp.l	60(a2),d1
	bne	bad
	fmove.d	fp1,-(sp)
	move.l	(sp)+,d0
	move.l	(sp)+,d1
	moveq	#1,d2
	cmp.l	48(a2),d0
	bne	bad
	cmp.l	52(a2),d1
	bne	bad
	fmove.d	fp2,-(sp)
	move.l	(sp)+,d0
	move.l	(sp)+,d1
	moveq	#2,d2
	cmp.l	40(a2),d0
	bne	bad
	cmp.l	44(a2),d1
	bne	bad
	fmove.d	fp3,-(sp)
	move.l	(sp)+,d0
	move.l	(sp)+,d1
	moveq	#3,d2
	cmp.l	32(a2),d0
	bne	bad
	cmp.l	36(a2),d1
	bne	bad
	fmove.d	fp4,-(sp)
	move.l	(sp)+,d0
	move.l	(sp)+,d1
	moveq	#4,d2
	cmp.l	24(a2),d0
	bne	bad
	cmp.l	28(a2),d1
	bne	bad
	fmove.d	fp5,-(sp)
	move.l	(sp)+,d0
	move.l	(sp)+,d1
	moveq	#5,d2
	cmp.l	16(a2),d0
	bne	bad
	cmp.l	20(a2),d1
	bne	bad
	fmove.d	fp6,-(sp)
	move.l	(sp)+,d0
	move.l	(sp)+,d1
	moveq	#6,d2
	cmp.l	8(a2),d0
	bne	bad
	cmp.l	12(a2),d1
	bne	bad
	fmove.d	fp7,-(sp)
	move.l	(sp)+,d0
	move.l	(sp)+,d1
	moveq	#7,d2
	cmp.l	0(a2),d0
	bne	bad
	cmp.l	4(a2),d1
	bne	bad
	tst.l	stop(a5)
	beq	hloop
	move.l	d6,d0
hend:
	lea	64(sp),sp
	fmovem.x (sp)+,fp0-fp7
	movem.l	(sp)+,d1-d7/a0-a6
	rts
bad:
	move.l	#$bad00000,d0
	or.l	d2,d0
	bra	hend

	include	"common.i"

resname:	dc.b	"DH0:tasks.txt",0
taskname:	dc.b	"test",0
n1:	dc.b	"work 1     ........",10
n2:	dc.b	"work 77    ........",10
n3:	dc.b	"  result   ........",10
n4:	dc.b	"wrong      ........",10
n5:	dc.b	"switched   ........",10
vars:	ds.b	128
