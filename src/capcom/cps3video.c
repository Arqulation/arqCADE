/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later AND BSD-3-Clause
 *
 * The rules are MAME's (src/mame/capcom/cps3.cpp; Copyright (c) David Haywood, Andreas Naive, Tomasz Slanina, ElSemi;
 * LICENSES/BSD-3-Clause-MAME.txt). */

#include "cps3video.h"

#include <stdbool.h>
#include <string.h>

// The frame buffer holds color numbers. It is up to twice the screen's size, for a picture zoomed out.
enum { BUFFER_WIDTH = 1024, BUFFER_HEIGHT = 2 * CPS3_HEIGHT };
static uint32_t buffer[BUFFER_HEIGHT][BUFFER_WIDTH];
static int right, bottom;  // the first dot and line past what is used of it

// How a block's dots go into the buffer
struct Ink {
	uint32_t base;      // added to a dot
	uint32_t mask;      // what a dot of a shadow keeps
	unsigned shift;     // and where it goes, over what is there
	uint32_t also;
	bool shadow;
};

static struct Ink ink(unsigned color, bool small, bool shadow) {
	struct Ink i = { .base = (color * (small ? 64 : 256)) & 0x1FFFF, .shadow = shadow };
	if (small) {
		i.mask = 15, i.shift = 13;
	} else {
		i.mask = 1, i.shift = 15, i.also = (color & 1) << 16;
	}
	return i;
}

static inline void dot(uint32_t* to, unsigned c, const struct Ink* i) {
	if (c) {
		*to = i->shadow ? *to | (c & i->mask) << i->shift | i->also : c | i->base;
	}
}

// One line of a block at its own size
static void plainLine(const uint8_t* from, int x, int y, bool flip, const struct Ink* i) {
	int const first = x < 0 ? -x : 0, last = x + 16 > right ? right - x : 16;
	uint32_t* const to = buffer[y];
	for (int k = first; k < last; k++) {
		dot(&to[x + k], from[flip ? 15 - k : k], i);
	}
}

// The sizes are in 1/65536 of the block's own.
static void block(const uint8_t* from, const struct Ink* i, bool flipX, bool flipY, int x, int y, uint32_t sizeX, uint32_t sizeY) {
	int const wide = (int) (sizeX * 16 + 0x8000) >> 16, high = (int) (sizeY * 16 + 0x8000) >> 16;
	if (wide <= 0 || high <= 0 || x >= right || y >= bottom || x + wide <= 0 || y + high <= 0) {
		return;
	}
	int const stepX = (16 << 16) / wide, stepY = (16 << 16) / high;
	int const first = x < 0 ? -x : 0, last = x + wide > right ? right - x : wide;
	for (int line = y < 0 ? -y : 0; line < high && y + line < bottom; line++) {
		const uint8_t* const row = from + ((flipY ? high - 1 - line : line) * stepY >> 16) * 16;
		if (wide == 16) {
			plainLine(row, x, y + line, flipX, i);
			continue;
		}
		uint32_t* const to = buffer[y + line];
		for (int k = first; k < last; k++) {
			dot(&to[x + k], row[(flipX ? wide - 1 - k : k) * stepX >> 16], i);
		}
	}
}

static void layerLine(const struct Cps3Picture* p, const uint32_t* regs, int y) {
	if (!(regs[1] & 0x8000)) {
		return;
	}
	bool const flipX = regs[1] & 0x0800, flipY = regs[1] & 0x0400;
	unsigned const lines = (regs[2] >> 24 & 0x7F) << 10, map = (regs[2] >> 16 & 0x7F) << 10;
	unsigned scroll = regs[0] >> 16;
	unsigned line = ((unsigned) y + (regs[0] & 0xFFFF) + 4) & 0x3FF;
	line = flipY ? line ^ 0x3FF : line;
	if (regs[1] & 0x4000) {
		scroll += p->objects[lines + ((line + 16) & 0x3FF)] >> 16 & 0x3FF;
	}
	const uint32_t* const row = p->objects + map + ((line / 16 + 1) & 63) * 64;
	for (int x = 0; x < (right - 1) / 16 + 2; x++) {
		uint32_t const tile = row[(((unsigned) x + scroll / 16) & 63) ^ (flipX ? 63 : 0)];
		struct Ink const i = ink(tile & 0x1FF, tile & 0x200, tile & 0x400);
		unsigned const down = tile & 0x0800 ? 15 - line % 16 : line % 16;
		plainLine(p->characters + (size_t) (tile >> 17) * 256 + down * 16, x * 16 - (int) (scroll % 16), y, !(tile & 0x1000) == flipX, &i);
	}
}

static void sprites(const struct Cps3Picture* p) {
	static const uint8_t blocks[4] = { 8, 1, 2, 4 };
	for (unsigned n = 0; n < 0x2000 / 4; n += 4) {
		const uint32_t* const main = p->list + n;
		if (main[0] & 0x80000000) {
			break;
		}
		uint32_t const moved = p->scroll[main[0] >> 28 & 7], all = main[2];
		int const moveX = moved >> 16 & 0x3FF, moveY = moved & 0x3FF, mainX = main[1] >> 16 & 0x3FF, mainY = main[1] & 0x3FF;
		unsigned const start = (main[0] >> 4 & 0x7FF) * 0x40, length = main[0] >> 16 & 0x1FF;
		for (unsigned k = 0; k < length; k++) {
			const uint32_t* const s = p->list + ((start + k * 4) & (CPS3_OBJECT_RAM / 4 - 1));
			int x = s[1] >> 16 & 0x3FF, y = s[1] & 0x3FF;
			int const wide = (s[2] >> 16 & 0x7F) + 1, high = (s[2] >> 24 & 0x7F) + 1;
			if (!(s[2] >> 2 & 3)) {
				continue;
			}
			if (!(s[2] & 3)) {  // some lines of a tile layer
				for (int i = 0; i < high; i++) {
					int const line = (~(y + moveY - i) - 18) & 0x3FF;
					if (line < bottom) {
						layerLine(p, p->layers + (s[2] >> 4 & 3) * 4, line);
					}
				}
				continue;
			}
			int const down = blocks[s[2] >> 2 & 3], across = blocks[s[2] & 3];
			uint32_t const stepX = ((uint32_t) wide << 16) / (uint32_t) across, stepY = ((uint32_t) high << 16) / (uint32_t) down;
			// (A little wider, for no gaps between the blocks)
			uint32_t const sizeX = stepX / 16 + (stepX / 16 & 0xFFFF ? 0x1000 : 0), sizeY = stepY / 16 + (stepY / 16 & 0xFFFF ? 0x1000 : 0);
			bool const flipX = !(s[0] & 0x1000) == !!(all & 0x10000000), flipY = !(s[0] & 0x0800) == !!(all & 0x08000000);
			x += flipX ? -(wide / 2) : wide / 2;
			y += high / 2;
			x += flipX ? (int) ((uint32_t) (across - 1) * stepX >> 16) : -(int) ((uint32_t) across * stepX >> 16);
			y -= flipY ? (int) ((uint32_t) (down - 1) * stepY >> 16) : 0;
			struct Ink const i = ink(all & 0x20000000 ? all >> 16 & 0x1FF : s[0] & 0x1FF, all & 0x40000000 ? all & 0x02000000 : s[0] & 0x200,
				(all & 0x04000000) || (s[0] & 0x400));
			unsigned tile = s[0] >> 17;
			for (int column = 0; column < across; column++) {
				int const by = (int) ((uint32_t) column * stepX >> 16);
				int atX = (mainX + x + (flipX ? -by : by) + moveX + 1) & 0x3FF;
				atX -= atX & 0x200 ? 0x400 : 0;
				for (int row = 0; row < down; row++) {
					int const off = (int) ((uint32_t) row * stepY >> 16);
					int atY = (0x3FF - (mainY + y + (flipY ? off : -off) + moveY) - 17) & 0x3FF;
					atY -= atY & 0x200 ? 0x400 : 0;
					block(p->characters + (size_t) (tile++ & 0x7FFF) * 256, &i, flipX, flipY, atX, atY, sizeX, sizeY);
				}
			}
		}
	}
}

static void text(const struct Cps3Picture* p, unsigned width, uint32_t* out) {
	unsigned const scroll = -p->textScroll & 0x100;
	for (unsigned y = 0; y < CPS3_HEIGHT; y++, out += width) {
		const uint8_t* const row = p->text + ((y + scroll) / 8 * 128 & 0x1FFF);
		unsigned const by = p->text[((y + scroll - 1) & 0x1FF) * 2 + 0x2000];
		for (unsigned column = 0; column < (width + by + 7) / 8; column++) {
			const uint8_t* const at = row + (column & 63) * 2;
			unsigned const tile = at[0] | (unsigned) at[1] << 8, down = tile & 0x4000 ? 7 - y % 8 : y % 8;
			const uint8_t* const dots = p->text + 0x4000 + (tile & 0x1FF) * 32 + down * 4;
			const uint32_t* const colors = p->colors + ((((tile >> 9 & 31) + (p->textColors << 5)) * 16) & (CPS3_COLORS - 1));
			for (unsigned k = 0; k < 8; k++) {
				unsigned const x = column * 8 + k - by, from = tile & 0x8000 ? 7 - k : k;
				unsigned const c = dots[from / 2] >> (from & 1 ? 4 : 0) & 15;
				if (c && x < width) {
					out[x] = colors[c];
				}
			}
		}
	}
}

unsigned cps3Width(const uint32_t* screen) {
	int const width = (int) (screen[1] >> 16) - (int) (screen[0] & 0xFFFF);
	return width >= 64 && width <= CPS3_WIDTH_MAX ? (unsigned) width : 0;
}

void cps3Draw(const struct Cps3Picture* p, unsigned width, uint32_t* out) {
	unsigned zoomX = p->screen[3] & 0xFF, zoomY = p->screen[7] & 0xFF;
	zoomX = (zoomX > 0x80 ? 0x80 : zoomX) * 0x400, zoomY = (zoomY > 0x80 ? 0x80 : zoomY) * 0x400;  // 65536: as it is
	right = (int) ((width * zoomX + 0x8000) >> 16), bottom = (int) ((CPS3_HEIGHT * zoomY + 0x8000) >> 16);
	for (int y = 0; y < bottom; y++) {
		memset(buffer[y], 0, sizeof(buffer[y][0]) * (size_t) right);
	}
	if (right > 0 && bottom > 0) {
		sprites(p);
	}
	for (unsigned y = 0; y < CPS3_HEIGHT; y++) {
		const uint32_t* const from = buffer[y * zoomY >> 16];
		for (unsigned x = 0; x < width; x++) {
			out[y * width + x] = p->colors[from[x * zoomX >> 16] & (CPS3_COLORS - 1)];
		}
	}
	text(p, width, out);
}
