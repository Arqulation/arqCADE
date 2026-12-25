/* Copyright (c) Alex Pasadyn, Zsolt Vasvari, Ernesto Corvi, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's williams/midtunit_v.cpp (BSD-3-Clause). */

#include "midtvideo.h"

#include <stdio.h>
#include <string.h>

enum { SKIPS, COMMAND, OFFSET_LOW, OFFSET_HIGH, X, Y, WIDTH, HEIGHT, PALETTE, COLOR, SCALE_X, SCALE_Y, TOP, BOTTOM, UNKNOWN, CONFIG, LEFT, RIGHT };
enum { VIDEO = 0x80000, ONE = 0x100, X_MASK = 0x3FF, Y_MASK = 0x1FF };

struct MidTVideo midTVideo;
static struct {
	const uint8_t* rom;                                // the pictures
	uint32_t size;
	bool isLarge;
} hw;

// --- The chip that draws ---

static inline unsigned bitsAt(uint32_t at) {           // sixteen bits less the ones before it in a byte
	uint32_t const n = at >> 3;
	return n + 1 < hw.size ? (unsigned) (hw.rom[n] | hw.rom[n + 1] << 8) >> (at & 7) : 0;
}

struct Object {
	uint32_t from;                                     // bits
	int x, y, width, height, stepX, stepY;
	int top, bottom, left, right, start, end;          // the window, and the dots left out at both ends of a row
	unsigned bits, zeros, others;                      // each of the last two: 1 the ROM's dots, 4 the color instead
	unsigned before, after;                            // how many bits further left a row's first byte counts
	uint16_t palette, color;
	bool flipX, flipY;
};

static inline void draw(const struct Object* o, bool skips, bool isScaled) {
	unsigned const mask = (1u << o->bits) - 1;
	int const step = isScaled ? o->stepX : ONE, across = o->flipX ? -1 : 1;
	uint32_t row = o->from;
	int y = o->y;
	for (int down = 0; down < o->height << 8;) {
		uint32_t from = row;
		int width = o->width << 8, x = o->x, along = 0, before = 0, after = 0;
		if (skips) {
			unsigned const ends = bitsAt(from);
			from += 8;
			before = (int) (ends & 15) << (o->before + 8), after = (int) (ends >> 4 & 15) << (o->after + 8);
			along = before / step * step;
			x = (x + across * (before / step)) & X_MASK;
			width -= after;
		}
		if (y >= o->top && y <= o->bottom) {
			if (along < o->start << 8) {
				int const more = ((o->start << 8) - along) / step * step;
				along += more, from += (uint32_t) (more >> 8) * o->bits;
			}
			width = width >> 8 > o->width - o->end ? (o->width - o->end) << 8 : width;
			uint16_t* const to = midVideo + (size_t) y * MID_ROW;
			while (along < width) {
				if (x >= o->left && x <= o->right) {
					unsigned const dot = bitsAt(from) & mask, how = dot ? o->others : o->zeros;
					if (how) {
						to[x] = how & 4 ? o->color : (uint16_t) (o->palette | dot);
					}
				}
				x = (x + across) & X_MASK;
				int const next = along + step;
				from += (uint32_t) ((next >> 8) - (along >> 8)) * o->bits;
				along = next;
			}
		}
		y = (y + (o->flipY ? -1 : 1)) & Y_MASK;
		int const next = down + (isScaled ? o->stepY : ONE);
		int rows = (next >> 8) - (down >> 8);
		down = next;
		if (!skips) {
			row += (uint32_t) (rows * o->width) * o->bits;
			continue;
		}
		for (; rows; rows--) {                         // (each row has as many dots as its first byte leaves)
			int const left = o->width - ((before + after) >> 8);
			row += 8 + (left > 0 ? (uint32_t) left * o->bits : 0);
			if (rows > 1) {
				unsigned const ends = bitsAt(row);
				before = (int) (ends & 15) << (o->before + 8), after = (int) (ends >> 4 & 15) << (o->after + 8);
			}
		}
	}
}

static void blit(unsigned command) {
	const uint16_t* const b = mid.blit;
	uint32_t from = (command & 15) == 12 ? 0 : b[OFFSET_LOW] | (uint32_t) b[OFFSET_HIGH] << 16;
	from -= !hw.isLarge && from >= 0x02000000 ? 0x02000000 : 0;
	from -= from >= 0xF8000000 ? 0xF8000000 : 0;
	if (from >= 0x10000000) {
		midBlit(0);
		return;
	}
	struct Object const o = {
		.from = from, .x = b[X] & X_MASK, .y = b[Y] & Y_MASK, .width = b[WIDTH] & 0x3FF, .height = b[HEIGHT] & 0x3FF,
		.stepX = b[SCALE_X] ? b[SCALE_X] : ONE, .stepY = b[SCALE_Y] ? b[SCALE_Y] : ONE,
		.top = b[TOP] & Y_MASK, .bottom = b[BOTTOM] & Y_MASK, .left = b[LEFT] & X_MASK, .right = b[RIGHT] & X_MASK,
		.start = command & 0x40 ? b[SKIPS] & 0xFF : 0, .end = command & 0x40 ? b[SKIPS] >> 8 : b[SKIPS],
		.bits = command >> 12 & 7 ? command >> 12 & 7 : 8, .zeros = command & 5, .others = command >> 1 & 5,
		.before = command >> 8 & 3, .after = command >> 10 & 3,
		.palette = b[PALETTE] & 0x7F00, .color = (b[PALETTE] & 0x7F00) | (b[COLOR] & 0xFF), .flipX = command & 0x10, .flipY = command & 0x20,
	};
	bool const isScaled = o.stepX != ONE || o.stepY != ONE;
	if (command & 15) {
		if (command & 0x80) {
			isScaled ? draw(&o, true, true) : draw(&o, true, false);
		} else {
			isScaled ? draw(&o, false, true) : draw(&o, false, false);
		}
	}
	midBlit(isScaled ? (int64_t) ((o.width << 8) / o.stepX) * ((o.height << 8) / o.stepY) : (int64_t) o.width * o.height);
}

void midTBlitWrite(unsigned n, uint16_t data) {
	n = (n == TOP || n == BOTTOM) && !(mid.blit[CONFIG] & 0x20) ? n - TOP + LEFT : n;
	mid.blit[n] = data;
	if (n == COMMAND) {
		midBlitClear();
		if (data & 0x8000) {
			blit(data);
		}
	}
}

uint16_t midTBlitRead(unsigned n) {                    // (the first shows whether it is busy as well)
	return mid.blit[n ? n : COMMAND];
}

// --- Memory ---

uint16_t midTHalfRead(uint32_t at, bool upper) {
	const uint16_t* const two = midVideo + (at >> 4 << 1 & (VIDEO - 1));
	return upper ? (uint16_t) (two[0] >> 8 | (two[1] & 0xFF00)) : (uint16_t) ((two[0] & 0xFF) | two[1] << 8);
}

void midTHalfWrite(uint32_t at, uint16_t data, bool upper) {
	uint16_t* const two = midVideo + (at >> 4 << 1 & (VIDEO - 1));
	if (upper) {
		two[0] = (uint16_t) ((two[0] & 0xFF) | data << 8), two[1] = (two[1] & 0xFF) | (data & 0xFF00);
	} else {                                           // the palette comes from the chip that draws
		two[0] = (uint16_t) ((data & 0xFF) | mid.blit[PALETTE] << 8), two[1] = data >> 8 | (mid.blit[PALETTE] & 0xFF00);
	}
}

uint16_t midTVideoRead(uint32_t at) {
	return midTHalfRead(at, midTVideo.upper);
}

void midTVideoWrite(uint32_t at, uint16_t data) {
	midTHalfWrite(at, data, midTVideo.upper);
}

uint16_t midTRomRead(uint32_t byte) {
	return byte + 1 < hw.size ? (uint16_t) (hw.rom[byte] | hw.rom[byte + 1] << 8) : 0;
}

static void rowRead(uint32_t at, uint16_t* row) {
	for (unsigned i = 0; i < 2 * MID_ROW; i++) {
		row[i] = midVideo[((at >> 3) + i) & (VIDEO - 1)];
	}
}

static void rowWrite(uint32_t at, const uint16_t* row) {
	for (unsigned i = 0; i < 2 * MID_ROW; i++) {
		midVideo[((at >> 3) + i) & (VIDEO - 1)] = row[i];
	}
}

void midTLineDraw(const struct Arc34010Line* line, uint16_t* colors) {
	const uint16_t* const from = midVideo + ((size_t) line->row << 9 & 0x3FE00);
	unsigned at = (unsigned) line->column << 1;
	for (int x = line->left; x < line->right; x++) {
		*colors++ = from[at++ & (MID_ROW - 1)] & 0x7FFF;
	}
}

static void loaded(void) {
	midTVideo.upper &= 1, midTVideo.bank &= 3;
}

void midTVideoPower(void) {
	memset(&midTVideo, 0, sizeof(midTVideo));
	midTVideo.upper = 1;
}

bool midTVideoLoad(bool isLarge, char* problem, size_t size) {
	const struct ArcMemory* const pictures = arcMemory("video");
	if (!pictures->size) {
		snprintf(problem, size, "Its pictures aren't there.");
		return false;
	}
	hw.rom = pictures->data, hw.size = (uint32_t) pictures->size, hw.isLarge = isLarge;
	midBus.rowRead = rowRead, midBus.rowWrite = rowWrite;
	arcStatePart(&midTVideo, sizeof(midTVideo), loaded);
	return true;
}
