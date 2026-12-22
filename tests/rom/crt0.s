; Copyright (c) 2026 Magnominus
;
; SPDX-License-Identifier: GPL-2.0-or-later
	.module crt0
	.globl _main
	.globl _interrupted
	.area _HEADER (ABS)
	.org 0
	di
	im 1
	ld sp,#0xd7f0
	jp init
	.org 0x38
	jp _interrupted
	.org 0x66
	retn
	.org 0x80
init:
	ld hl,#0xd000
	ld bc,#0x200
clear:
	ld (hl),#0
	inc hl
	dec bc
	ld a,b
	or c
	jr nz,clear
	call _main
stop:
	halt
	jr stop
	.area _CODE
	.area _GSINIT
	.area _GSFINAL
	.area _DATA
