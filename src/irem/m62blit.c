/* Copyright (c) Jonas Jago
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * After MAME's irem/m62_bkungfu.cpp (GPL-2.0-or-later). */

#include "m62blit.h"

#include <string.h>

enum { DONE = 0xFE, MAP_MASK = 0xFFF, LINE = 0x80 };                 // (the map is four times the same 64 columns, until a level is drawn)
enum { LEVEL_ROWS = 26, LEVEL_COLUMNS = 56, LEVEL_TILES = LEVEL_ROWS * LEVEL_COLUMNS, TILE_MICROSECONDS = 200, FIRST_ROW = 6 };
enum { HUD_TEXT = 0x140, FULL = 0x40, SEGMENTS = 8 };

void blitPower(struct Blit* b) {
	memset(b, 0, sizeof(*b));
	b->start = BLIT_IDLE;
}

static void put(struct Blit* b, unsigned at, uint8_t data) {
	at &= MAP_MASK;
	for (unsigned page = 0; page < 4 * LINE; page += LINE) {
		b->map[(at & ~(LINE - 1u)) << 2 | page | (at & (LINE - 1))] = data;
	}
}

static void putAt(struct Blit* b, unsigned x, unsigned y, uint8_t tile) {
	put(b, (y * 64 + x) * 2, tile);
}

// 0 is a text's end, 1 a color and 2 a place; all else is a tile. Where it is and its color are kept in the RAM that both see.
static void text(struct Blit* b, const uint8_t* from, uint32_t at, uint32_t size, uint8_t* place) {
	for (uint32_t left = size; left && b->running; left--) {
		uint8_t const data = from[at++ & (size - 1)];
		if (!data) {
			break;
		} else if (data == 1) {
			place[2] = from[at++ & (size - 1)];
		} else if (data == 2) {
			place[0] = from[at++ & (size - 1)], place[1] = from[at++ & (size - 1)];
		} else {
			unsigned const to = place[0] | (unsigned) place[1] << 8, next = (to & ~(LINE - 1u)) | ((to + 2) & (LINE - 1));
			put(b, to, data), put(b, to + 1, place[2]);
			place[0] = (uint8_t) next, place[1] = (uint8_t) (next >> 8);
		}
	}
}

static void textOfRom(struct Blit* b, const uint8_t* rom, unsigned n) {
	text(b, rom, rom[n] | (uint32_t) rom[n + 1] << 8, 0x10000, b->shared + 2);
}

static void digits(struct Blit* b, unsigned x, unsigned y, uint32_t value, unsigned count) {
	for (unsigned i = 0; i < count; i++) {
		putAt(b, x + i, y, (uint8_t) ('0' + (value >> 4 * (count - 1 - i) & 15)));
	}
}

static void bar(struct Blit* b, unsigned y, unsigned energy, uint8_t full) {
	enum { X = 0x17, EMPTY = 0xC2 };
	for (unsigned i = 0; i < SEGMENTS && energy <= FULL; i++) {
		unsigned const here = energy >= 8 * (i + 1) ? 8 : energy > 8 * i ? energy - 8 * i : 0;
		putAt(b, X + i, y, (uint8_t) (here ? full + 8 - here : EMPTY));
	}
}

static void hud(struct Blit* b, const uint8_t* rom) {
	textOfRom(b, rom, HUD_TEXT);
	digits(b, 0x25, 5, b->count, 4);
	digits(b, 0x2D, 5, b->lives, 1);
	digits(b, 0x14, 0, b->score[0], 6), digits(b, 0x1F, 0, b->best, 6), digits(b, 0x29, 0, b->score[1], 6);
	bar(b, 2, b->energy[0], 0xC4), bar(b, 4, b->energy[1], 0xCC);
	int const lit = b->floor - (b->floorState == 2);
	for (int i = 0; i < 8; i++) {
		putAt(b, 0x20 + 2 * (unsigned) i, 3, i <= lit ? 0xD5 : 0xD6);
	}
}

void blitTo(struct Blit* b, int64_t now, uint32_t hertz) {
	static const char hex[] = "0123456789ABCDEF";
	while (b->start != BLIT_IDLE && b->start + (int64_t) (b->drawn + 1) * TILE_MICROSECONDS * hertz / 1000000 <= now) {
		unsigned const row = b->drawn % LEVEL_ROWS, column = b->drawn / LEVEL_ROWS;
		uint8_t* const to = b->map + ((row + FIRST_ROW) * 256 + column * 4) * 2;
		for (unsigned i = 0; i < 8; i += 2) {
			to[i] = (uint8_t) hex[row & 1 ? column & 15 : column >> 4 & 15], to[i + 1] = b->level & 7;
		}
		if (++b->drawn >= LEVEL_TILES) {
			b->start = BLIT_IDLE, b->shared[0] = DONE;
		}
	}
}

uint8_t blitRead(struct Blit* b, unsigned n, int64_t now, uint32_t hertz) {
	blitTo(b, now, hertz);
	return b->shared[n & (BLIT_SHARED - 1)];
}

static void ask(struct Blit* b, const uint8_t* rom, uint8_t what, int64_t now) {
	uint8_t* const s = b->shared;
	switch (what) {
	case 0x02:                      // a level, which takes its time
		b->drawn = 0, b->level = s[1], b->start = now;
		return;
	case 0x08:                      // all of the map the same
		for (unsigned at = 0; at <= MAP_MASK && b->running; at += 2) {
			put(b, at, s[2]), put(b, at + 1, s[1]);
		}
		break;
	case 0x0A:
		hud(b, rom);
		break;
	case 0x0C:                      // a text from the RAM
		text(b, s, 0x100, BLIT_SHARED, s + 3);
		break;
	case 0x0D: case 0x14:
		textOfRom(b, rom, s[1] * 2u);
		break;
	case 0x10:                      // two digits
		if (b->running) {
			unsigned const to = s[2] | (unsigned) s[3] << 8;
			put(b, to, (uint8_t) ('0' + (s[1] >> 4))), put(b, to + 1, s[4]);
			put(b, to + 2, (uint8_t) ('0' + (s[1] & 15))), put(b, to + 3, s[4]);
		}
		break;
	case DONE:                      // it may start: everything that it has been told is done
		b->running = 1;
		for (unsigned n = 0x10; n < 0x30; n += 4) {
			s[n] = DONE;
		}
		s[0x102] = s[0x106] = s[0x118] = s[0x11C] = DONE;
		break;
	case 0x01: case 0x05: case 0x0F:  // (not known what for)
		break;
	default:
		return;
	}
	s[0] = DONE;
}

void blitWrite(struct Blit* b, const uint8_t* rom, unsigned n, uint8_t data, int64_t now, uint32_t hertz) {
	n &= BLIT_SHARED - 1;
	blitTo(b, now, hertz);
	uint8_t* const s = b->shared + n;
	*s = data;
	if (!n) {
		ask(b, rom, data, now);
	} else if (n >= 0x10 && n < 0x30 && !(n & 3) && b->running) {
		uint32_t const three = (uint32_t) s[1] << 16 | (uint32_t) s[2] << 8 | s[3];
		switch (n) {
		case 0x10: b->score[0] = three; break;
		case 0x14: b->score[1] = three; break;
		case 0x18: b->best = three; break;
		case 0x1C: b->count = (uint16_t) (three >> 8); break;
		case 0x20: b->floor = s[1], b->floorState = data; break;
		case 0x24: b->lives = s[1]; break;
		case 0x28: b->energy[0] = s[1]; break;
		case 0x2C: b->energy[1] = s[1]; break;
		}
		hud(b, rom);
		*s = DONE;
	}
}
