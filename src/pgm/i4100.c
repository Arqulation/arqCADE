/* Copyright (c) Luca Elia, David Haywood, Angelo Salese
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/video/imagetek_i4100.cpp (BSD-3-Clause). */

#include "i4100.h"

#include "../simd.h"

#include <string.h>

enum { COLUMNS = 0x100, TILE_BYTES = 32, SOLID = 0x8000, TURN_X = 0x4000, TURN_Y = 0x2000 };
enum { CONTROL_LARGE = 0x20, CONTROL_BLANK = 2, CONTROL_TURNED = 1, CONTROL_PINS = 0x700 };
enum { SPRITE = 4, LAST_PRIORITY = 31, DRAWN = 0xFF };

void i4100Power(struct I4100* v) {
	memset(v, 0, sizeof(*v));
	v->masked = 0xFF;
}

void i4100Map(struct I4100* v, struct Arc68kBus* bus, uint32_t base) {
	arc68kMap(bus, base, base + 0x5FFFF, v->map, v->map);
	arc68kMap(bus, base + 0x70000, base + 0x71FFF, v->scratch, v->scratch);
	arc68kMap(bus, base + 0x72000, base + 0x73FFF, v->colors, v->colors);
	arc68kMap(bus, base + 0x74000, base + 0x74FFF, v->sprites, v->sprites);
}

// --- Its registers ---

enum Register {
	NONE, COUNT, PRIORITIES, TOP, LEFT, SPRITE_COLORS, ORDER, BEHIND, BLIT, MIDDLE_Y, MIDDLE_X, WINDOW, SCROLL, LINES, DOTS, UNLOCK, CAUSE, MASK, BANK,
	CONTROL, LEVEL, VECTOR,
};
struct Place {
	uint16_t at, end;  // in the chip's last 32 KB, with the last word
	uint8_t what;
};
static const struct Place first[] = {
	{ 0x0800, 0x0800, COUNT }, { 0x0802, 0x0802, PRIORITIES }, { 0x0804, 0x0804, TOP }, { 0x0806, 0x0806, LEFT }, { 0x0808, 0x0808, SPRITE_COLORS },
	{ 0x0810, 0x0810, ORDER }, { 0x0812, 0x0812, BEHIND }, { 0x0840, 0x084C, BLIT }, { 0x0850, 0x0850, MIDDLE_Y }, { 0x0852, 0x0852, MIDDLE_X },
	{ 0x0860, 0x086A, WINDOW }, { 0x0870, 0x087A, SCROLL }, { 0x0880, 0x0880, LINES }, { 0x0890, 0x0890, DOTS }, { 0x08A0, 0x08A0, UNLOCK },
	{ 0x08A2, 0x08A2, CAUSE }, { 0x08A4, 0x08A4, MASK }, { 0x08AA, 0x08AA, BANK }, { 0x08AC, 0x08AC, CONTROL }, { 0, 0, NONE },
};
static const struct Place second[] = {
	{ 0x1700, 0x1700, COUNT }, { 0x1702, 0x1702, PRIORITIES }, { 0x1704, 0x1704, TOP }, { 0x1706, 0x1706, LEFT }, { 0x1708, 0x1708, SPRITE_COLORS },
	{ 0x1710, 0x1710, ORDER }, { 0x1712, 0x1712, BEHIND },
	{ 0x0802, 0x0802, NONE },  // (the I4100's other registers are at their old places too)
	{ 0x0800, 0x0800, COUNT }, { 0x0804, 0x0804, TOP }, { 0x0806, 0x0806, LEFT }, { 0x0808, 0x0808, SPRITE_COLORS }, { 0x0810, 0x0810, ORDER },
	{ 0x0812, 0x0812, BEHIND }, { 0x0840, 0x084C, BLIT }, { 0x0850, 0x0850, MIDDLE_Y }, { 0x0852, 0x0852, MIDDLE_X }, { 0x0860, 0x086A, WINDOW },
	{ 0x0870, 0x087A, SCROLL }, { 0x0880, 0x0880, LINES }, { 0x0890, 0x0890, DOTS }, { 0x08A0, 0x08A0, UNLOCK }, { 0x08A2, 0x08A2, CAUSE },
	{ 0x08A4, 0x08A4, MASK }, { 0x08AA, 0x08AA, BANK }, { 0x08AC, 0x08AC, CONTROL }, { 0, 0, NONE },
};
static const struct Place third[] = {
	{ 0x1700, 0x1700, COUNT }, { 0x1702, 0x1702, PRIORITIES }, { 0x1704, 0x1704, TOP }, { 0x1706, 0x1706, LEFT }, { 0x1708, 0x1708, SPRITE_COLORS },
	{ 0x1710, 0x1710, ORDER }, { 0x1712, 0x1712, BEHIND }, { 0x0800, 0x0800, UNLOCK }, { 0x0802, 0x0802, DOTS }, { 0x0804, 0x0804, LINES },
	{ 0x0808, 0x0808, MIDDLE_X }, { 0x080A, 0x080A, MIDDLE_Y }, { 0x080E, 0x080E, CONTROL }, { 0x0810, 0x081E, LEVEL }, { 0x0820, 0x082E, VECTOR },
	{ 0x0830, 0x0830, MASK }, { 0x0832, 0x0832, CAUSE }, { 0x0840, 0x084C, BLIT }, { 0x0850, 0x085A, SCROLL }, { 0x0860, 0x086A, WINDOW },
	{ 0x0870, 0x0870, BANK }, { 0, 0, NONE },
};

static enum Register find(const struct I4100Wiring* w, uint32_t at, unsigned* n) {
	const struct Place* p = w->kind == I4100 ? first : w->kind == I4220 ? second : third;
	unsigned const place = at & 0x7FFE;
	for (; p->end; p++) {
		if (place >= p->at && place <= p->end) {
			*n = (place - p->at) / 2;
			return (enum Register) p->what;
		}
	}
	return NONE;
}

static uint16_t* word(struct I4100* v, enum Register r, unsigned n) {
	switch (r) {
	case COUNT: return &v->count;
	case PRIORITIES: return &v->priorities;
	case TOP: return &v->top;
	case LEFT: return &v->left;
	case SPRITE_COLORS: return &v->spriteColors;
	case ORDER: return &v->order;
	case BEHIND: return &v->behind;
	case BLIT: return &v->blit[n];
	case MIDDLE_Y: return &v->middleY;
	case MIDDLE_X: return &v->middleX;
	case WINDOW: return &v->window[n / 2][n & 1];
	case SCROLL: return &v->scroll[n / 2][n & 1];
	case LINES: return &v->lines;
	case DOTS: return &v->dots;
	case BANK: return &v->bank;
	case CONTROL: return &v->control;
	default: return NULL;
	}
}

// The window of 64 columns and 32 rows in each map's corner, through which some programs reach it
static uint16_t* corner(struct I4100* v, uint32_t at) {
	unsigned const place = (at & 0xFFE) / 2;
	return &v->map[(at - 0x75000) >> 12][(place & 0x3F) + (place & ~0x3Fu) * (COLUMNS / 0x40)];
}

uint16_t i4100Read(const struct I4100* v, const struct I4100Wiring* w, uint32_t at) {
	struct I4100* const chip = (struct I4100*) v;  // (only to find the word)
	unsigned n = 0;
	if (at >= 0x60000 && at < 0x70000) {
		uint32_t const place = (at & 0xFFFE) + 0x10000u * v->bank;
		return place + 1 < w->size ? (uint16_t) (w->rom[place] << 8 | w->rom[place + 1]) : 0xFFFF;
	} else if (at >= 0x75000 && at < 0x78000) {
		return *corner(chip, at);
	} else if (at >= 0x78000 && at < 0x78800) {
		return v->table[(at & 0x7FE) / 2];
	} else if (at < 0x78800) {
		return 0;
	}
	enum Register const r = find(w, at, &n);
	switch (r) {
	case CAUSE: return v->asked;
	case BLIT: case LINES: case DOTS: case BANK: case CONTROL: return 0;
	default: break;
	}
	const uint16_t* const from = word(chip, r, n);
	return from ? *from : 0;
}

// --- The packed maps ---

// A stream of bytes: 00 ends it; the upper two bits of any other say what follows for as many places as the lower six say, from 1 for 3F: 0 a byte for
// each, 1 a byte that grows by one from place to place, 2 one byte for all, 3 nothing, which passes them over, or C0 the next row
static void unpack(struct I4100* v, const struct I4100Wiring* w) {
	unsigned const layer = (unsigned) (v->blit[0] << 16 | v->blit[1]) - 1;
	uint32_t from = (uint32_t) v->blit[2] << 16 | v->blit[3], to = (uint32_t) v->blit[4] << 16 | v->blit[5];
	unsigned const shift = to & 0x80 ? 0 : 8, column = to >> 8 & 0xFF;
	uint16_t const mask = (uint16_t) (0xFF << shift);
	to >>= 8;
	v->work = 0;
	if (layer > 2) {
		return;
	}
	for (unsigned steps = 0; steps < 0x100000; steps++) {  // (a stream in the ROMs that has no end would go on for ever)
		unsigned const code = w->rom[from++ % w->size];
		v->work++;
		unsigned count = (~code & 0x3F) + 1;
		if (!code) {
			return;
		} else if (code == 0xC0) {
			to = ((to + COLUMNS) & ~(uint32_t) (COLUMNS - 1)) | column;
			continue;
		} else if (code >= 0xC0) {
			to += count;
			continue;
		}
		v->work += count;
		unsigned byte = code >= 0x40 ? w->rom[from++ % w->size] : 0;
		while (count--) {
			byte = code >= 0x40 ? byte : w->rom[from++ % w->size];
			uint16_t* const place = &v->map[layer][to & (I4100_MAP - 1)];
			*place = (uint16_t) ((*place & ~mask) | (byte << shift & mask));
			to = (to & 0xFF00) | ((to + 1) & 0xFF);
			byte += code < 0x80;
		}
	}
}

unsigned i4100Write(struct I4100* v, const struct I4100Wiring* w, uint32_t at, uint16_t data, uint16_t mask) {
	unsigned n = 0;
	uint16_t* to = NULL;
	if (at >= 0x75000 && at < 0x78000) {
		to = corner(v, at);
	} else if (at >= 0x78000 && at < 0x78800) {
		to = &v->table[(at & 0x7FE) / 2];
	}
	if (to || at < 0x78800) {
		if (to) {
			*to = (uint16_t) ((*to & ~mask) | (data & mask));
		}
		return 0;
	}
	enum Register const r = find(w, at, &n);
	uint8_t const pins = (uint8_t) (v->control >> 8 & 7);
	switch (r) {
	case UNLOCK: v->unlocked = data & 1; return 0;
	case LINES: case DOTS: if (!v->unlocked) { return 0; } break;
	case CAUSE: v->asked &= mask & 0xFF ? (uint8_t) ~(data & 0x1F) : 0xFF; return I4100_ASKS;  // (the others are taken back by who asks)
	case MASK: v->masked = mask & 0xFF ? (uint8_t) data : v->masked; return I4100_ASKS;
	case LEVEL: v->level[n] = mask & 0xFF ? (uint8_t) data : v->level[n]; return 0;
	case VECTOR: v->vector[n] = mask & 0xFF ? (uint8_t) data : v->vector[n]; return 0;
	default: break;
	}
	to = word(v, r, n);
	if (!to) {
		return 0;
	}
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
	switch (r) {
	case ORDER: *to = data & 0x3F; return I4100_SHOWS;
	case BEHIND: *to &= 0xFFF; return I4100_SHOWS;
	case CONTROL: *to = data; return I4100_SHOWS | (pins != (data >> 8 & 7) ? I4100_PINS : 0);
	case BLIT:
		if (n == 6) {
			unpack(v, w);
			return I4100_SHOWS | (v->blit[0] == 0 && v->blit[1] >= 1 && v->blit[1] <= 3 ? I4100_BLITS : 0);
		}
		return 0;
	default: return I4100_SHOWS;
	}
}

bool i4100Changes(const struct I4100* v, const struct I4100Wiring* w, uint32_t at, uint16_t data, uint16_t mask) {
	unsigned n = 0;
	if (at < 0x78800) {
		return false;
	}
	enum Register const r = find(w, at, &n);
	if (r == BLIT) {
		return n == 6;
	} else if (r == LINES || r == DOTS || r == BANK) {
		return false;
	}
	const uint16_t* const now = word((struct I4100*) v, r, n);
	return now && ((*now ^ data) & mask);
}

// --- Interrupts ---

void i4100Ask(struct I4100* v, unsigned n) {
	v->asked |= (uint8_t) (1u << n);
}

void i4100Quiet(struct I4100* v, unsigned n) {
	v->asked &= (uint8_t) ~(1u << n);
}

unsigned i4100Level(const struct I4100* v, const struct I4100Wiring* w) {
	unsigned const wanted = v->asked & ~v->masked & 0xFFu;
	unsigned level = 0;
	if (w->kind != I4300) {
		return wanted != 0;
	}
	for (unsigned n = 0; n < 8; n++) {
		unsigned const own = v->level[n] & 7;
		level = wanted >> n & 1 && own > level ? own : level;
	}
	return level;
}

void i4100Blank(struct I4100* v) {
	memcpy(v->shown, v->sprites, sizeof(v->shown));
}

// --- The picture ---

static uint16_t dots[I4100_HIGHEST * I4100_WIDEST];
static uint8_t marks[I4100_HIGHEST * I4100_WIDEST];

// One line of a layer. mark: what sprites that go beneath it know it by
// Eight dots over what is there: those that aren't clear, with their mark
static inline void eightPut(Dots pixels, uint16_t last, uint16_t base, uint8_t mark, uint16_t* to, uint8_t* marked) {
	Dots const seen = (Dots) (pixels != last), none = { 0 };
	dotsStore(to, dotsPick(seen, pixels | base, dotsLoad(to)));
	typedef uint8_t Marks __attribute__((vector_size(8)));
	Marks const now = __builtin_convertvector(dotsPick(seen, none + mark, dotsWide(marked)), Marks);
	memcpy(marked, &now, sizeof(now));
}

static inline uint32_t fourBytes(const uint8_t* from) {  // the first in the lowest
	return from[0] | (uint32_t) from[1] << 8 | (uint32_t) from[2] << 16 | (uint32_t) from[3] << 24;
}

static void layerLine(const struct I4100* v, const struct I4100Wiring* w, unsigned layer, uint8_t mark, int y, uint16_t* to, uint8_t* marked) {
	bool const large = w->kind != I4100 && v->control & CONTROL_LARGE << layer, turned = v->control & CONTROL_TURNED;
	unsigned const shift = large ? 4 : 3, side = 1u << shift, map = COLUMNS << shift, wide = map >> 2, high = map >> 3;
	int const turnedWidth = w->turnedWidth && arcMameLike ? w->turnedWidth : 2 * (v->middleX + 1);
	int const turnedHeight = w->turnedHeight && arcMameLike ? w->turnedHeight : 2 * (v->middleY + 1);
	unsigned const windowX = v->window[layer][1], windowY = v->window[layer][0];
	unsigned const line = (unsigned) (turned ? turnedHeight - 1 - y : y) + v->scroll[layer][0] + (unsigned) w->down[layer] - windowY;
	unsigned const row = (windowY + (line & (high - 1))) & (map - 1);
	const uint16_t* const tiles = v->map[layer] + (row >> shift) * COLUMNS;
	unsigned across = (unsigned) (turned ? turnedWidth - 1 : 0) + v->scroll[layer][1] + (unsigned) w->right[layer] - windowX;
	for (int x = 0; x < w->width;) {
		unsigned const inWindow = across & (wide - 1), column = (windowX + inWindow) & (map - 1), inTile = column & (side - 1);
		unsigned const code = tiles[column >> shift];
		// How far this tile goes on, or the window
		unsigned const window = turned ? inWindow + 1 : wide - inWindow;
		unsigned count = turned ? inTile + 1 : side - inTile;
		count = window < count ? window : count;
		count = (unsigned) (w->width - x) < count ? (unsigned) (w->width - x) : count;
		if (code & SOLID) {
			for (unsigned i = 0; i < count && (code & 15) != 15; i++) {
				to[x + (int) i] = code & 0xFFF, marked[x + (int) i] = mark;
			}
		} else {
			unsigned const entry = code >> 4 & 0x1FF;
			uint32_t const own = (uint32_t) v->table[entry * 2] << 16 | v->table[entry * 2 + 1];
			unsigned const wideDots = w->kind != I4100 && (own >> 20 & 15) == 15, base = own >> 16 & (wideDots ? 0xF00 : 0xFF0);
			unsigned const last = wideDots ? 0xFF : 15, lineBytes = side << wideDots >> 1;
			uint32_t const tile = (own & 0xFFFFF) + ((code & 15) << ((large ? 2 : 0) + wideDots));
			unsigned const down = (row & (side - 1)) ^ (code & TURN_Y ? side - 1 : 0);
			uint32_t const from = tile * TILE_BYTES + down * lineBytes;
			unsigned dot = inTile ^ (code & TURN_X ? side - 1 : 0);
			int const step = (code & TURN_X ? -1 : 1) * (turned ? -1 : 1);
			const uint8_t* const bytes = w->rom + from;
			if (count == side && from + lineBytes <= w->size) {  // a whole tile, as most are
				bool const back = step < 0;
				for (unsigned i = 0; i < side; i += 8) {
					unsigned const at = back ? side - 8 - i : i;
					if (wideDots) {
						eightPut(dotsTurned(bytes + at, back), (uint16_t) last, (uint16_t) base, mark, to + x + i, marked + x + i);
					} else {
						uint32_t const eight = fourBytes(bytes + at / 2);
						if (eight != 0xFFFFFFFF) {
							eightPut(dotsOf(eight, back), (uint16_t) last, (uint16_t) base, mark, to + x + i, marked + x + i);
						}
					}
				}
				x += (int) count;
				across = turned ? across - count : across + count;
				continue;
			}
			for (unsigned i = 0; i < count && from + lineBytes <= w->size; i++, dot += (unsigned) step) {
				unsigned const pixel = wideDots ? bytes[dot] : bytes[dot >> 1] >> (dot & 1 ? 4 : 0) & 15;
				if (pixel != last) {
					to[x + (int) i] = (uint16_t) (base | pixel), marked[x + (int) i] = mark;
				}
			}
		}
		x += (int) count;
		across = turned ? across - count : across + count;
	}
}

static void spritesDraw(const struct I4100* v, const struct I4100Wiring* w, int from, int to) {
	// How large each of the 64 sizes is, in 1/256 (from a game's program, which counts with them)
	static const uint16_t sizes[64] = {
		0xAAC, 0x800, 0x668, 0x554, 0x494, 0x400, 0x390, 0x334, 0x2E8, 0x2AC, 0x278, 0x248, 0x224, 0x200, 0x1E0, 0x1C8,
		0x1B0, 0x198, 0x188, 0x174, 0x164, 0x154, 0x148, 0x13C, 0x130, 0x124, 0x11C, 0x110, 0x108, 0x100, 0x0F8, 0x0F0,
		0x0EC, 0x0E4, 0x0DC, 0x0D8, 0x0D4, 0x0CC, 0x0C8, 0x0C4, 0x0C0, 0x0BC, 0x0B8, 0x0B4, 0x0B0, 0x0AC, 0x0A8, 0x0A4,
		0x0A0, 0x09C, 0x098, 0x094, 0x090, 0x08C, 0x088, 0x080, 0x078, 0x070, 0x068, 0x060, 0x058, 0x050, 0x048, 0x040,
	};
	const uint16_t* const list = w->late ? v->shown : v->sprites;
	unsigned const count = v->count % (I4100_SPRITES / SPRITE);
	bool const forward = v->priorities & 0x8000, turned = v->control & CONTROL_TURNED;
	int const left = v->left - (v->middleX + 1), top = v->top - (v->middleY + 1);
	uint16_t order[I4100_SPRITES / SPRITE];
	unsigned starts[LAST_PRIORITY + 2] = { 0 };
	for (unsigned n = 0; n < count; n++) {
		starts[(list[n * SPRITE] >> 11) + 1]++;
	}
	for (unsigned p = 1; p <= LAST_PRIORITY + 1; p++) {
		starts[p] += starts[p - 1];
	}
	unsigned const drawn = starts[LAST_PRIORITY];  // (the last of all aren't)
	for (unsigned i = 0; i < count; i++) {
		unsigned const n = forward ? i : count - 1 - i;
		order[starts[list[n * SPRITE] >> 11]++] = (uint16_t) n;
	}
	for (unsigned i = 0; i < drawn; i++) {  // from the front to the back: a dot that one has taken stays as it is, seen or not
		const uint16_t* const s = list + order[i] * SPRITE;
		unsigned const own = s[0] >> 11, width = ((s[2] >> 11 & 7) + 1) * 8, height = ((s[2] >> 8 & 7) + 1) * 8, color = s[2] >> 4 & 15;
		unsigned const priority = v->priorities >> (!forward && own > (v->priorities & 31u) ? 10 : 8) & 3;
		uint32_t const size = (uint32_t) sizes[s[1] >> 10] << 8, start = ((s[2] & 15u) << 16 | s[3]) * TILE_BYTES;
		bool const wideDots = w->kind != I4100 && color == 15;
		unsigned const last = wideDots ? 0xFF : 15, base = (v->spriteColors & 15u) << 8 | (wideDots ? 0 : color << 4);
		unsigned const shownWidth = (size * width + 0x8000) >> 16, shownHeight = (size * height + 0x8000) >> 16;
		if (!shownWidth || !shownHeight || start + (width * height >> !wideDots) > w->size) {
			continue;
		}
		uint32_t const stepX = (width << 16) / shownWidth, stepY = (height << 16) / shownHeight;
		int x = (s[0] & 0x7FF) - left, y = (s[1] & 0x3FF) - top;
		bool turnX = s[2] & 0x8000, turnY = s[2] & 0x4000;
		if (turned) {
			x = (v->middleX + 1) * 2 - x - (int) (width * size >> 16), y = (v->middleY + 1) * 2 - y - (int) (height * size >> 16);
			turnX = !turnX, turnY = !turnY;
		}
		int const firstLine = y < from ? from : y, lastLine = y + (int) shownHeight > to ? to : y + (int) shownHeight;
		int const firstDot = x < 0 ? 0 : x, lastDot = x + (int) shownWidth > w->width ? w->width : x + (int) shownWidth;
		for (int line = firstLine; line < lastLine; line++) {
			unsigned const down = turnY ? shownHeight - 1 - (unsigned) (line - y) : (unsigned) (line - y);
			uint32_t const row = (down * stepY >> 16) * width;
			const uint8_t* const bytes = w->rom + start + (wideDots ? row : row / 2);
			uint16_t* const out = dots + line * w->width;
			uint8_t* const marked = marks + line * w->width;
			int across = firstDot;
			if (stepX == 0x10000) {              // in its own size: eight dots at once
				uint8_t own[64];
				const uint8_t* line8 = bytes;
				if (!wideDots) {
					for (unsigned i = 0; i < width; i += 8) {
						uint64_t eight = fourBytes(bytes + i / 2);
						eight = (eight | eight << 16) & UINT64_C(0x0000FFFF0000FFFF);
						eight = (eight | eight << 8) & UINT64_C(0x00FF00FF00FF00FF);
						eight = (eight | eight << 4) & UINT64_C(0x0F0F0F0F0F0F0F0F);
						for (unsigned k = 0; k < 8; k++) {
							own[i + k] = (uint8_t) (eight >> (8 * k));
						}
					}
					line8 = own;
				}
				for (; across + 8 <= lastDot; across += 8) {
					unsigned const at = (unsigned) (across - x);
					Dots const pixels = dotsTurned(line8 + (turnX ? width - 8 - at : at), turnX), seen = (Dots) (pixels != (uint16_t) last), there = dotsWide(marked + across);
					Dots const shows = seen & (Dots) (there <= (uint16_t) (3 - priority)), none = { 0 };
					dotsStore(out + across, dotsPick(shows, pixels + (uint16_t) base, dotsLoad(out + across)));
					typedef uint8_t Marks __attribute__((vector_size(8)));
					Marks const now = __builtin_convertvector(dotsPick(seen, none + DRAWN, there), Marks);
					memcpy(marked + across, &now, sizeof(now));
				}
			}
			uint32_t place = (turnX ? shownWidth - 1 - (unsigned) (across - x) : (unsigned) (across - x)) * stepX;
			for (; across < lastDot; across++) {
				unsigned const dot = place >> 16, pixel = wideDots ? bytes[dot] : bytes[dot >> 1] >> (dot & 1 ? 4 : 0) & 15;
				if (pixel != last) {
					out[across] = marked[across] <= 3 - priority ? (uint16_t) (base + pixel) : out[across];
					marked[across] = DRAWN;
				}
				place = turnX ? place - stepX : place + stepX;
			}
		}
	}
}

static const uint32_t* shades(const struct I4100* v) {
	static uint16_t last[I4100_COLORS];
	static uint32_t made[I4100_COLORS];
	static bool any;
	if (!any || memcmp(last, v->colors, sizeof(last))) {
		for (unsigned i = 0; i < I4100_COLORS; i++) {
			unsigned const c = v->colors[i], g = c >> 11, r = c >> 6 & 31, b = c >> 1 & 31;
			made[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
		}
		memcpy(last, v->colors, sizeof(last));
		any = true;
	}
	return made;
}

void i4100Draw(const struct I4100* v, const struct I4100Wiring* w, int from, int to, void (*under)(uint16_t* dots, uint8_t* marks, int from, int to)) {
	int const first = from * w->width, last = to * w->width;
	const uint32_t* const colors = shades(v);
	for (int i = first; i < last; i++) {
		dots[i] = v->behind;
	}
	if (under) {
		under(dots, marks, from, to);
	}
	if (!(v->control & CONTROL_BLANK)) {
		memset(marks + first, 0, (size_t) (last - first));
		for (unsigned order = 4; order-- > 0;) {
			for (unsigned layer = 3; layer-- > 0;) {
				for (int y = from; y < to && (v->order >> 2 * layer & 3u) == order; y++) {
					layerLine(v, w, layer, (uint8_t) (3 - order), y, dots + y * w->width, marks + y * w->width);
				}
			}
		}
		spritesDraw(v, w, from, to);
	}
	for (int i = first; i < last; i++) {
		arcPicture[i] = colors[dots[i]];
	}
}
