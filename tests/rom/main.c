/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// A test program for the CPS1 board and the CPS2, by us and free of anything of a game's: all three tile layers, sprites, row
// scroll, both ways of ordering the layers, the palette's brightness, the CPS-B's multiplier, the inputs, and the
// sound board asked for a tune. Built by build.py for the wiring of the CPS-B-21's own defaults (or QSound's).
// On the CPS2, its own sprites with their priorities too, and both raster interrupts.

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned long u32;

#define W(address) (*(volatile u16*) (address))
#define B(address) (*(volatile u8*) (address))
#define A(offset) W(0x800100 + (offset))

#ifdef CPS2
#define INPUTS 0x804000
#define SHARED 0x618000
#define SPRITES(offset) W(0x400000 + (offset))
#else
#define INPUTS 0x800000
#define SHARED 0xF18000
#endif

#if defined(QSOUND) && !defined(CPS2)
#define CPSB(offset) W(0x800140 + (offset))
enum { LAYERS = 0x0A, PRIORITY0 = 0x0C, PRIORITY1 = 0x0E, PRIORITY2 = 0x00, PRIORITY3 = 0x02, PALETTE = 0x04, ENABLE = 0x16 };
#else
#define CPSB(offset) W(0x800140 + (offset))
enum { LAYERS = 0x26, PRIORITY0 = 0x28, PRIORITY1 = 0x2A, PRIORITY2 = 0x2C, PRIORITY3 = 0x2E, PALETTE = 0x30,
#ifdef STARS
	ENABLE = 0x3E,
#else
	ENABLE = 0x0E,
#endif
};
#endif

#define SCROLL1 ((volatile u16*) 0x900000)
#define SCROLL2 ((volatile u16*) 0x904000)
#define SCROLL3 ((volatile u16*) 0x908000)
#ifdef CPS2
#define OBJECTS ((volatile u16*) 0x708000)
#else
#define OBJECTS ((volatile u16*) 0x910000)
#endif
#define COLORS ((volatile u16*) 0x914000)
#define ROWS ((volatile u16*) 0x920000)

// The first tile of each layer, as build.py lays the graphics out
#include "tiles.h"

static volatile u16 frames, waited;
static u16 inputsWere;

void start(void);
void vblank(void);
void other(void);
#ifdef CPS2
void raster(void);
extern u8 textEnd[];
#else
#define raster vblank
#endif

__attribute__((section(".vectors"), used)) static void* const vectors[64] = {
	(void*) 0xFFFFF0, start, [2 ... 25] = other, vblank, other, raster, [29 ... 62] = other,
#ifdef CPS2
	textEnd,  // (for mkset, which encrypts up to there)
#else
	other,
#endif
};

__asm__(".globl start\nstart: move.w #0x2700,%sr\n\tmove.l #0xFFFFF0,%sp\n\tjmp body");

__attribute__((interrupt)) void other(void) {
	COLORS[0] = 0xF00F;
}

__attribute__((interrupt)) void vblank(void) {
	frames++;
	waited = 1;
}

#ifdef CPS2
// Twice a frame, at lines the counters were given: the middle of the picture scrolls by itself
static volatile u16 rasters;
__attribute__((interrupt)) void raster(void) {
	A(0x10) = (u16) (rasters++ & 1 ? frames : -frames);
}
#endif

static void letter(int column, int row, char c, int color) {
	volatile u16* const at = SCROLL1 + 2 * ((column & 0x3F) << 5 | (row & 0x20) << 6 | (row & 0x1F));
	at[0] = (u16) (TILE_FONT + (c - 32)), at[1] = (u16) color;
}

static void print(int column, int row, const char* s, int color) {
	while (*s) {
		letter(column++, row, *s++, color);
	}
}

static void hex(int column, int row, u32 v, int digits, int color) {
	while (digits--) {
		letter(column++, row, "0123456789ABCDEF"[v >> (4 * digits) & 15], color);
	}
}

static const signed char wave[32] = { 0, 3, 6, 9, 11, 13, 15, 16, 16, 16, 15, 13, 11, 9, 6, 3, 0, -3, -6, -9, -11, -13, -15, -16, -16, -16, -15, -13, -11, -9, -6, -3 };

static void colors(void) {
	// 32 sets of 16 for each of: sprites, scroll 1, 2 and 3. A ramp of a hue, and brighter from set to set.
	for (int layer = 0; layer < 4; layer++) {
		for (int set = 0; set < 32; set++) {
			for (int pen = 0; pen < 16; pen++) {
				u16 const hue = (u16) (set + layer) % 6 + 1, level = (u16) pen;
				u16 const c = (u16) ((hue & 1 ? level : level / 4) << 8 | (hue & 2 ? level : level / 4) << 4 | (hue & 4 ? level : level / 4));
				COLORS[layer * 512 + set * 16 + pen] = (u16) (((set >> 1) | (set < 8 ? 15 : 0)) << 12 | c);
			}
		}
	}
	for (int pen = 0; pen < 15; pen++) {
		COLORS[512 + pen] = 0xFFFF;      // text: white, yellow, green, red
		COLORS[512 + 16 + pen] = 0xFFF0;
		COLORS[512 + 32 + pen] = 0xF0F0;
		COLORS[512 + 48 + pen] = 0xFF00;
	}
	for (u16 i = 2048; i < 3072; i++) {
		COLORS[i] = (u16) (0xF000 | (i & 15) << 4);
	}
	COLORS[0xBFF] = 0xF113;
}

static void sprite(int n, int x, int y, u16 tile, u16 attributes) {
	volatile u16* const o = OBJECTS + 4 * n;
	o[0] = (u16) (x & 0x1FF), o[1] = (u16) (y & 0x1FF), o[2] = tile, o[3] = attributes;
}

void body(void) {
	A(0x00) = 0x9100, A(0x02) = 0x9000, A(0x04) = 0x9040, A(0x06) = 0x9080, A(0x08) = 0x9200, A(0x0A) = 0x9140;
	for (int i = 0x0C; i <= 0x20; i += 2) {
		A(i) = 0;
	}
	for (volatile u16* p = SCROLL1; p < (volatile u16*) 0x930000; p++) {
		*p = 0;
	}
	for (u16 i = 0; i < 4096; i++) {
		SCROLL1[2 * i] = TILE_FONT, SCROLL1[2 * i + 1] = 0;
		SCROLL2[2 * i] = (u16) (TILE_SCROLL2 + ((i >> 4 ^ i) & 7)), SCROLL2[2 * i + 1] = (u16) ((i >> 4 & 7) + 8 + ((i >> 9 & 3) << 5) + ((i & 1) << 7));
		SCROLL3[2 * i] = (u16) (TILE_SCROLL3 + (i & 7)), SCROLL3[2 * i + 1] = (u16) ((i >> 3 & 15) + 4 + ((i >> 5 & 3) << 5));
	}
	colors();
	CPSB(PRIORITY0) = 0, CPSB(PRIORITY1) = 0xFF00, CPSB(PRIORITY2) = 0, CPSB(PRIORITY3) = 0;
	CPSB(PALETTE) = 0x3F;
#ifdef CPS2
	print(10, 4, "ARQCADE CPS2 TEST BOARD", 0);
#else
	print(10, 4, "ARQCADE CPS1 TEST BOARD", 0);
#endif
	print(10, 6, "Hello from the 68000, at", 1);
#ifdef CPS2
	W(0x804040) = 8;  // the Z80 runs
	SPRITES(0) = 0x7080, SPRITES(2) = 0x807D, SPRITES(6) = 0, SPRITES(8) = 0x40, SPRITES(10) = 0x10;
	CPSB(0x0E) = 0x40, CPSB(0x10) = 100, CPSB(0x12) = 170;
#endif
#ifdef QSOUND
#ifdef CPS2
	print(35, 6, "16 MHz", 1);
#else
	print(35, 6, "12 MHz", 1);
#endif
	W(SHARED + 0x1FFE) = 0;
#else
	print(35, 6, "10 or 12", 1);
#ifndef STARS
	CPSB(0x00) = 1234, CPSB(0x02) = 56789;
	u32 const product = (u32) CPSB(0x06) << 16 | CPSB(0x04);
	print(10, 8, "Multiplier", 0);
	hex(22, 8, product, 8, product == 70077626ul ? 2 : 3);
	print(31, 8, product == 70077626ul ? "good" : "wrong", product == 70077626ul ? 2 : 3);
#endif
#endif
	print(10, 10, "Frame", 0);
	print(10, 12, "Inputs", 0);
#ifdef QSOUND
	print(10, 14, "Sound says", 0);
#endif
	A(0x22) = ENABLE_A;
	CPSB(LAYERS) = (u16) (0x12C0 | ENABLE);   // sprites under 1, over 2 and 3
	W(0x800030) = 0;
	__asm__ volatile("move.w #0x2000,%sr");
	for (;;) {
		waited = 0;
		while (!waited) {
		}
		u16 const f = frames;
		int const x = f, scene = f >> 8 & 3;
#ifdef CPS2
		rasters = 0;
#endif
		A(0x0C) = 0xFFC0, A(0x0E) = 0;
		A(0x10) = (u16) x, A(0x12) = (u16) (f >> 1);
		A(0x14) = (u16) -x, A(0x16) = (u16) (wave[f >> 2 & 31] * 2);
		A(0x20) = (u16) (f >> 1 & 0x3FF);
#ifdef STARS
		A(0x18) = (u16) x, A(0x1A) = (u16) (f >> 2);
		A(0x1C) = (u16) (x >> 1), A(0x1E) = (u16) -f;
#endif
		A(0x22) = (u16) (ENABLE_A | (scene & 1));  // row scroll in every other scene
		for (int i = 0; i < 256; i++) {
			ROWS[i] = (u16) (wave[(i + f) & 31] + 32);
		}
		static const u16 orders[4] = { 0x12C0, 0x1380, 0x0E40, 0x1B00 };
#ifdef STARS
		CPSB(LAYERS) = (u16) (orders[scene] | (f & 0x80 ? 0x32 : ENABLE));  // the stars seen behind the text, half the time
#else
		CPSB(LAYERS) = (u16) (orders[scene] | ENABLE);
#endif
		for (int i = 0; i < 24; i++) {
			int const phase = f + i * 11;
#ifdef CPS2
			// Each eight of them with priorities of their own, and some placed without the offsets
			int const at = (200 + 5 * i + wave[phase >> 1 & 31] * 6 - (i & 16 ? 64 : 0)) & 0x3FF;
			OBJECTS[4 * i] = (u16) (at | (i & 7) << 13);
			OBJECTS[4 * i + 1] = (u16) ((100 + wave[(phase >> 1) + 8 & 31] * 5 + i - (i & 16 ? 16 : 0)) & 0x3FF);
			OBJECTS[4 * i + 2] = (u16) (TILE_SPRITES + (i & 7)), OBJECTS[4 * i + 3] = (u16) ((i & 31) | (i & 3) << 5 | (i & 16) << 3);
			continue;
#endif
			sprite(i, 200 + 5 * i + wave[phase >> 1 & 31] * 6, 100 + wave[(phase >> 1) + 8 & 31] * 5 + i, (u16) (TILE_SPRITES + (i & 7)),
				(u16) ((i & 31) | (i & 3) << 5));
		}
		sprite(24, 80 + (f & 0xFF), 190, TILE_SPRITES, (u16) (0x3305 | (f & 0x40)));  // one of 4 by 4 blocks
		OBJECTS[4 * 25 + 3] = 0xFF00;
#ifdef CPS2
		static const u16 fronts[4] = { 0x4210, 0x1350, 0x7770, 0x2460 };
		OBJECTS[4 * 24] |= 0xE000;
		SPRITES(4) = fronts[f >> 6 & 3];
		W(0x8040E0) = f & 1;  // this list is shown, and the next goes into the other RAM
#endif
		COLORS[512 * 2 + 16 * 8 + 5] = (u16) (0xF000 | (f & 0xFFF));
		A(0x0A) = 0x9140;  // (this is what asks for the palette to be copied)
		hex(22, 10, f, 4, 1);
#ifdef QSOUND
		u16 const pressed = (u16) ~W(INPUTS);
		hex(22, 12, pressed, 4, 1);
		hex(22, 14, W(SHARED + 0x1FFC) & 0xFF, 2, 1);
		if (!(f & 31)) {
			W(SHARED + 0x1FFE) = (u16) (f >> 5);
		}
#else
		u16 const pressed = (u16) ~W(0x800000);
		hex(22, 12, pressed, 4, 1);
		hex(27, 12, (u8) ~B(0x800018), 2, 1);
		hex(30, 12, (u32) B(0x80001A) << 16 | (u32) B(0x80001C) << 8 | B(0x80001E), 6, 1);
		if (!(f & 63) || (pressed & ~inputsWere)) {
			B(0x800181) = (u8) (f >> 6 | 0x80);
			B(0x800189) = (u8) f;
		} else if ((f & 63) == 2) {
			B(0x800181) = 0;
		}
#endif
		inputsWere = pressed;
	}
}
