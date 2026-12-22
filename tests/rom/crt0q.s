; Copyright (c) 2026 Magnominus
;
; SPDX-License-Identifier: GPL-2.0-or-later

; The start of the QSound board's program, in the bank at 0x8000 (build.py puts jumps to here at 0 and 0x38)
	.module crt0
	.globl _main
	.globl _interrupted
	.area _HEADER (ABS)
	.org 0x8000
	jp init
	jp _interrupted
init:
	di
	im 1
	ld sp,#0xfff0
	ld hl,#0xc000
clear:
	ld (hl),#0
	inc hl
	ld a,h
	cp #0xd0
	jr nz,clear
	call _main
stop:
	jr stop
	.area _CODE
	.area _GSINIT
	.area _GSFINAL
	.area _DATA
