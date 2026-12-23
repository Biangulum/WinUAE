; AROS test: graphics and windows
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

; Draws lines, ellipses, areas, text, a mandelbrot set and copies of them in a
; window of its own screen, opens and closes windows over it, and creates
; DH0:done when the picture is complete. The script compares the picture.

	lea	vars(pc),a5
	move.l	4.w,a6
	move.l	a6,(a5)
	lea	dosname(pc),a1
	moveq	#0,d0
	jsr	-552(a6)           ; OpenLibrary
	move.l	d0,4(a5)
	lea	gfxname(pc),a1
	moveq	#0,d0
	jsr	-552(a6)           ; OpenLibrary
	move.l	d0,8(a5)
	lea	intname(pc),a1
	moveq	#0,d0
	jsr	-552(a6)           ; OpenLibrary
	move.l	d0,12(a5)
	move.l	d0,a6
	lea	newscreen(pc),a0
	lea	title(pc),a1
	move.l	a1,20(a0)
	jsr	-198(a6)           ; OpenScreen
	move.l	d0,16(a5)
	beq	fail
	move.l	d0,a0
	add.l	#44,a0
	lea	colors(pc),a1
	moveq	#16,d0
	move.l	8(a5),a6
	jsr	-192(a6)           ; LoadRGB4
	lea	newwin(pc),a0
	lea	wtitle(pc),a1
	move.l	a1,26(a0)
	move.l	16(a5),30(a0)
	move.l	12(a5),a6
	jsr	-204(a6)           ; OpenWindow
	move.l	d0,20(a5)
	beq	fail
	move.l	d0,a0
	move.l	50(a0),a4            ; rastport of the window
	move.l	8(a5),a6
; fan of lines
	moveq	#0,d7
lines:
	move.l	a4,a1
	move.l	d7,d0
	and.l	#15,d0
	jsr	-342(a6)           ; SetAPen
	move.l	a4,a1
	moveq	#10,d0
	moveq	#20,d1
	jsr	-240(a6)           ; Move
	move.l	a4,a1
	move.l	d7,d0
	lsl.l	#2,d0
	add.l	#10,d0
	moveq	#110,d1
	jsr	-246(a6)           ; Draw
	addq.l	#1,d7
	cmp.l	#50,d7
	bne	lines
; ellipses
	moveq	#1,d7
ell:
	move.l	a4,a1
	move.l	d7,d0
	and.l	#15,d0
	jsr	-342(a6)           ; SetAPen
	move.l	a4,a1
	move.l	#330,d0
	moveq	#65,d1
	move.l	d7,d2
	mulu.w	#5,d2
	move.l	d7,d3
	lsl.l	#1,d3
	jsr	-180(a6)           ; DrawEllipse
	addq.l	#1,d7
	cmp.l	#22,d7
	bne	ell
; filled rectangles
	moveq	#0,d7
rects:
	move.l	a4,a1
	move.l	d7,d0
	and.l	#15,d0
	jsr	-342(a6)           ; SetAPen
	move.l	a4,a1
	move.l	d7,d0
	mulu.w	#9,d0
	add.l	#450,d0
	move.l	d7,d1
	mulu.w	#5,d1
	add.l	#18,d1
	move.l	d0,d2
	add.l	#29,d2
	move.l	d1,d3
	add.l	#13,d3
	jsr	-306(a6)           ; RectFill
	addq.l	#1,d7
	cmp.l	#16,d7
	bne	rects
; text in all colours
	moveq	#1,d7
texts:
	move.l	a4,a1
	move.l	d7,d0
	jsr	-342(a6)           ; SetAPen
	move.l	a4,a1
	moveq	#12,d0
	move.l	d7,d1
	mulu.w	#9,d1
	add.l	#118,d1
	jsr	-240(a6)           ; Move
	move.l	a4,a1
	lea	text(pc),a0
	moveq	#28,d0
	jsr	-60(a6)            ; Text
	addq.l	#1,d7
	cmp.l	#12,d7
	bne	texts
; mandelbrot set with WritePixel
	move.l	#95,d6
my:
	move.l	#159,d5
mx:
	fmove.l	d5,fp0
	fdiv.d	#53.3,fp0
	fsub.d	#2.2,fp0
	fmove.l	d6,fp1
	fdiv.d	#38.4,fp1
	fsub.d	#1.25,fp1
	fmove.d	#0.0,fp2
	fmove.d	#0.0,fp3
	moveq	#62,d3
mi1:
	fmove.x	fp2,fp4
	fmul.x	fp4,fp4
	fmove.x	fp3,fp5
	fmul.x	fp5,fp5
	fadd.x	fp5,fp4
	fcmp.d	#4.0,fp4
	fbogt	mout
	fmul.x	fp2,fp3
	fadd.x	fp3,fp3
	fadd.x	fp1,fp3
	fsub.x	fp5,fp4
	fsub.x	fp5,fp4
	fadd.x	fp0,fp4
	fmove.x	fp4,fp2
	dbra	d3,mi1
	moveq	#0,d3
mout:
	move.l	a4,a1
	move.l	d3,d0
	and.l	#15,d0
	jsr	-342(a6)           ; SetAPen
	move.l	a4,a1
	move.l	d5,d0
	add.l	#260,d0
	move.l	d6,d1
	add.l	#122,d1
	jsr	-324(a6)           ; WritePixel
	dbra	d5,mx
	dbra	d6,my
; copies of parts of the window
	moveq	#0,d7
blits:
	move.l	a4,a0
	move.l	a4,a1
	move.l	#300,d0
	add.l	d7,d0
	moveq	#50,d1
	move.l	d7,d2
	mulu.w	#37,d2
	add.l	#432,d2
	move.l	#120,d3
	add.l	d7,d3
	moveq	#33,d4
	moveq	#40,d5
	move.l	#$c0,d6
	jsr	-552(a6)           ; ClipBlit
	addq.l	#1,d7
	cmp.l	#5,d7
	bne	blits
	move.l	a4,a0
	move.l	a4,a1
	move.l	#262,d0
	move.l	#124,d1
	move.l	#435,d2
	move.l	#168,d3
	move.l	#150,d4
	moveq	#50,d5
	move.l	#$60,d6
	jsr	-552(a6)           ; ClipBlit
; scroll a part
	move.l	a4,a1
	moveq	#5,d0
	moveq	#3,d1
	move.l	#450,d2
	moveq	#30,d3
	move.l	#560,d4
	moveq	#90,d5
	jsr	-396(a6)           ; ScrollRaster
	move.l	a4,a1
	jsr	-228(a6)           ; WaitBlit
; a second window over the first, moved and closed again, so that the first one must be restored
	moveq	#9,d7
wins:
	lea	newwin2(pc),a0
	lea	wtitle(pc),a1
	move.l	a1,26(a0)
	move.l	16(a5),30(a0)
	move.w	d7,d0
	mulu.w	#30,d0
	move.w	d0,(a0)
	move.l	12(a5),a6
	jsr	-204(a6)           ; OpenWindow
	move.l	d0,a3
	tst.l	d0
	beq	fail
	move.l	a3,a0
	moveq	#20,d0
	moveq	#15,d1
	jsr	-168(a6)           ; MoveWindow
	move.l	4(a5),a6
	moveq	#3,d1
	jsr	-198(a6)           ; Delay
	move.l	12(a5),a6
	tst.l	d7
	beq	lastw
	move.l	a3,a0
	jsr	-72(a6)            ; CloseWindow
lastw:
	dbra	d7,wins
	move.l	4(a5),a6
	moveq	#25,d1
	jsr	-198(a6)           ; Delay
	lea	donename(pc),a0
	move.l	a0,d1
	move.l	#1006,d2
	jsr	-30(a6)            ; Open
	move.l	d0,d1
	jsr	-36(a6)            ; Close
	move.l	#30000,d1
	jsr	-198(a6)           ; Delay
fail:
	moveq	#20,d0
	rts
newscreen:	dc.w	0,0,640,256,4
	dc.b	0,1
	dc.w	$8000,15
	dc.l	0,0,0,0
newwin:	dc.w	0,11,640,240
	dc.b	0,1
	dc.l	0,$1006,0,0,0,0,0
	dc.w	100,50,640,256,15
newwin2:	dc.w	0,60,300,100
	dc.b	0,1
	dc.l	0,$1006,0,0,0,0,0
	dc.w	100,50,640,256,15
colors:	dc.w	$aaa,$000,$fff,$68b,$f00,$0f0,$00f,$ff0,$0ff,$f0f,$f80,$08f,$8f0,$555,$ccc,$844
dosname:	dc.b	"dos.library",0
gfxname:	dc.b	"graphics.library",0
intname:	dc.b	"intuition.library",0
donename:	dc.b	"DH0:done",0
title:	dc.b	"ARM64 JIT test screen",0
wtitle:	dc.b	"Window",0
text:	dc.b	"The quick brown fox 01234567",0
vars:	ds.b	64
