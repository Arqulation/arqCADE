/* Copyright (c) Aaron Giles, Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segaic16.cpp, sega16sp.cpp and segas16b_v.cpp (BSD-3-Clause). */

#include "s16video.h"

#include "../board.h"

#include <stdlib.h>
#include <string.h>

enum { EMPTY = 0xFFFF };

// The sprites' dots of one picture: bits 0-3 the dot, 4-9 the palette, 10-11 the priority, 12-15 the one the Y Board goes by
static uint16_t dots[S16_HEIGHT][S16_WIDTH];

bool s16Tiles(struct S16Rom* rom, const uint8_t* planes, uint32_t size) {
	unsigned const depth = rom->deep ? 4 : 3;
	uint32_t const plane = size / depth;
	rom->tileCount = plane / 8;
	rom->tiles = rom->tileCount ? malloc((size_t) rom->tileCount * 64) : NULL;
	if (!rom->tiles) {
		return false;
	}
	for (uint32_t at = 0; at < rom->tileCount * 8; at++) {
		for (unsigned x = 0; x < 8; x++) {
			unsigned dot = 0;
			for (unsigned n = 0; n < depth; n++) {
				dot |= (planes[n * plane + at] >> (7 - x) & 1u) << n;
			}
			rom->tiles[at * 8 + x] = (uint8_t) dot;
		}
	}
	return true;
}

void s16VideoPower(struct S16Video* v) {
	memset(v, 0, sizeof(*v));
	v->tileBank[1] = 1;
}

void s16VideoLatch(struct S16Video* v) {
	for (unsigned i = 0; i < 4; i++) {
		v->pages[i] = v->text[0xE80 / 2 + i];
		v->down[i] = v->text[0xE90 / 2 + i];
		v->across[i] = v->text[0xE98 / 2 + i];
	}
}

void s16VideoLoaded(struct S16Video* v) {
	v->shown = v->shown != 0, v->flip = v->flip != 0;
}

// --- Sprites ---

void s16Sprites(struct S16Video* v, const struct S16Rom* rom) {
	memset(dots, 0xFF, sizeof(dots));
	for (unsigned n = 0; n < rom->spriteWords && !(v->sprite[n + 2] & 0x8000); n += 8) {
		uint16_t* const s = v->sprite + n;
		int const top = (s[0] & 0xFF) + rom->spriteTop, bottom = (s[0] >> 8) + rom->spriteTop;
		unsigned const bank = v->spriteBank[s[4] >> 8 & 15];
		int const left = (s[1] & 0x1FF) + rom->spriteLeft;
		bool const backward = s[2] & 0x100;
		int const pitch = (int8_t) (s[2] & 0xFF);
		uint16_t const look = (uint16_t) ((s[4] & 0xFF) << 4 | (s[1] >> 9 & 15) << 12);
		unsigned const shrinkDown = s[5] >> 5 & 31, shrink = s[5] & 31;
		uint16_t at = s[3];
		s[7] = at;  // (where it has got to, which the chip keeps here)
		if (s[2] & 0x4000 || top >= bottom || bank == 0xFF || !rom->spriteBanks) {
			continue;
		}
		const uint16_t* const data = rom->sprites + (size_t) 0x10000 * (bank % rom->spriteBanks);
		s[5] &= 0x3FF;
		for (int y = top; y < bottom; y++) {
			at = (uint16_t) (at + pitch);
			s[5] = (uint16_t) (s[5] + (shrinkDown << 10));
			if (s[5] & 0x8000) {  // a row left out
				at = (uint16_t) (at + pitch);
				s[5] &= 0x7FFF;
			}
			if (y < 0 || y >= S16_HEIGHT) {
				continue;
			}
			uint16_t* const to = dots[y];
			unsigned rest = 4 * shrink;
			uint16_t word = (uint16_t) (backward ? at + 1 : at - 1);
			for (int x = left; ((left - x) & 0x1FF) != 1;) {
				uint16_t const four = data[backward ? --word : ++word];
				unsigned dot = 0;
				for (unsigned k = 0; k < 4; k++) {
					dot = four >> (backward ? 4 * k : 12 - 4 * k) & 15;
					rest = (rest & 0x3F) + shrink;
					if (rest < 0x40) {
						if (dot && dot != 15 && (unsigned) x < S16_WIDTH) {
							to[x] = (uint16_t) (look | dot);
						}
						x++;
					}
				}
				if (dot == 15) {
					break;
				}
			}
			s[7] = word;
		}
	}
}

// --- Layers ---

// (Hardly any code is past the ROM's end, and a division takes as long as all the rest.)
static inline const uint8_t* tileRow(const struct S16Rom* rom, uint32_t code, unsigned y) {
	return rom->tiles + (size_t) (code < rom->tileCount ? code : code % rom->tileCount) * 64 + y * 8;
}

// Eight dots of a tile over what is there, and a mark where they aren't its color 0. solid: that is seen too.
static inline void tileDots(const uint8_t* from, uint16_t look, uint8_t mark, bool solid, uint16_t* out, uint8_t* over) {
	uint64_t any;
	memcpy(&any, from, sizeof(any));
	if (!any && !solid) {
		return;
	}
	Dots const dot = dotsWide(from), where = (Dots) (dot != 0);
	dotsStore(out, solid ? dot | look : dotsPick(where, dot | look, dotsLoad(out)));
	dotsMark(over, where & mark);
}

static const uint8_t* row(const struct S16Video* v, const struct S16Rom* rom, uint16_t word, unsigned y) {
	unsigned const shift = rom->bankShift;
	uint32_t const code = (uint32_t) v->tileBank[(word & 0x1FFF) >> shift] << shift | (word & ((1u << shift) - 1));
	return tileRow(rom, code, y);
}

// A layer's dots of one line: the back one covers everything, and what isn't its color 0 has a higher priority
void s16Layer(const struct S16Video* v, const struct S16Rom* rom, unsigned which, unsigned y, bool solid, uint16_t* out, uint8_t* over) {
	uint16_t const alone = v->text[0xF80 / 2 + 0x20 * which + y / 8];
	bool const other = alone & 0x8000, columns = v->down[which] & 0x8000;
	unsigned const set = which + (other ? 2 : 0);
	uint16_t const pages = v->pages[set];
	uint16_t const across = other ? v->across[set] : v->across[which] & 0x8000 ? alone : v->across[which];
	unsigned const right = (0xC0u - across) & 0x3FF;
	bool const back = which == 1;
	uint8_t const marks[2] = { back ? 1 : 2, back ? 2 : 4 };
	for (unsigned x = 0; x < S16_WIDTH;) {
		uint16_t const down = columns && !other ? v->text[0xF16 / 2 + 0x20 * which + (x + 8) / 16] : v->down[set];
		unsigned const vy = (y + down) & 0x1FF, vx = (x + right) & 0x3FF;
		unsigned const page = pages >> (4 * ((vx >> 9) + (vy >> 8) * 2)) & 15;
		uint16_t const word = v->tile[page << 11 | (vy & 0xFF) >> 3 << 6 | (vx & 0x1FF) >> 3];
		const uint8_t* const from = row(v, rom, word, vy & 7);
		uint16_t const look = (uint16_t) (rom->colors | (word >> (rom->shortCodes ? 5 : 6) & 0x7F) << (rom->deep ? 4 : 3));
		uint8_t const mark = marks[word >> 15];
		// (A column of its own scroll is 16 dots from 8 dots before the picture, so it ends every 8 at the soonest.)
		unsigned count = 8 - (vx & 7), i = vx & 7;
		if (columns) {
			unsigned const room = 16 - ((x + 8) & 15);
			count = count < room ? count : room;
		}
		count = count < S16_WIDTH - x ? count : S16_WIDTH - x;
		if (count == 8) {
			tileDots(from, look, mark, solid, out + x, over + x);
			x += 8;
			continue;
		}
		for (; count; count--, x++, i++) {
			if (from[i]) {
				out[x] = look | from[i];
				over[x] |= mark;
			} else if (solid) {
				out[x] = look;
			}
		}
	}
}

void s16Text(const struct S16Video* v, const struct S16Rom* rom, unsigned y, uint8_t low, uint16_t* out, uint8_t* over) {
	for (unsigned x = 0; x < S16_WIDTH; x += 8) {
		uint16_t const word = v->text[(y / 8) * 64 + 24 + x / 8];
		uint32_t const code = (uint32_t) v->tileBank[0] << rom->bankShift | (word & (rom->shortCodes ? 0xFF : 0x1FF));
		const uint8_t* const from = tileRow(rom, code, y & 7);
		uint16_t const look = (uint16_t) (rom->colors | (word >> (rom->shortCodes ? 8 : 9) & 7) << (rom->deep ? 4 : 3));
		tileDots(from, look, word & 0x8000 ? 8 : low, false, out + x, over + x);
	}
}

// The sprites over a line's layers, and the line turned round for a picture that is
static void mix(const struct S16Video* v, bool deep, unsigned y, const uint8_t* over, uint16_t* o) {
	uint16_t const own = deep ? 0x800 : 0x400, dark = deep ? 2 * S16_COLORS : S16_COLORS;
	s16Over(dots[y], over, 10, 0x3F0, 0x3F0, dark, own, 0x3FF, o);
	for (unsigned x = 0; v->flip && x < S16_WIDTH / 2; x++) {
		uint16_t const t = o[x];
		o[x] = o[S16_WIDTH - 1 - x], o[S16_WIDTH - 1 - x] = t;
	}
}

static void overlay(const struct S16Overlay* other, unsigned place, const uint8_t* dot, uint16_t* o, uint8_t* over) {
	for (unsigned x = 0; other && other->place == place && x < S16_WIDTH; x++) {
		if ((dot[x] & 0x40) && (dot[x] & 15) && (place || !over[x])) {  // (behind the back layer it is still before that one's color 0)
			o[x] = S16_OVERLAY | (dot[x] & 0x3F);
			over[x] |= other->over;
		}
	}
}

void s16Lines(const struct S16Video* v, const struct S16Rom* rom, const struct S16Overlay* other, unsigned from, unsigned to, uint16_t* out) {
	for (unsigned line = from; line < to; line++) {
		uint16_t* const o = out + line * S16_WIDTH;
		if (!v->shown) {
			memset(o, 0xFF, S16_WIDTH * sizeof(*o));
			continue;
		}
		unsigned const y = v->flip ? S16_HEIGHT - 1 - line : line;
		uint8_t over[S16_WIDTH] = { 0 };
		uint8_t dot[S16_WIDTH];
		if (other) {
			other->line(line, dot);
		}
		s16Layer(v, rom, 1, y, true, o, over);
		overlay(other, 0, dot, o, over);
		overlay(other, 1, dot, o, over);
		s16Layer(v, rom, 0, y, false, o, over);
		overlay(other, 2, dot, o, over);
		s16Text(v, rom, y, 4, o, over);
		overlay(other, 3, dot, o, over);
		mix(v, rom->deep, y, over, o);
	}
}

// --- System 16A ---

// order: where each of an object's words is; early: the next row's place comes before the row is drawn
static void objects(struct S16Video* v, const struct S16Rom* rom, const uint8_t* order, bool early) {
	memset(dots, 0xFF, sizeof(dots));
	for (unsigned n = 0; n < rom->spriteWords && (v->sprite[n + order[0]] >> 8) <= 0xF0; n += 8) {
		uint16_t* const s = v->sprite + n;
		uint16_t const height = s[order[0]], how = s[order[4]];
		int const top = (height & 0xFF) + rom->spriteTop, bottom = (height >> 8) + rom->spriteTop;
		int const left = (s[order[1]] & 0x1FF) + rom->spriteLeft;
		uint16_t const look = (uint16_t) ((how >> 8 & 0x3F) << 4 | (how & 3) << 10);
		uint16_t const pitch = s[order[2]];
		uint16_t at = s[order[3]];
		s[order[7]] = at;
		if (top >= bottom || !rom->spriteBanks) {
			continue;
		}
		const uint16_t* const data = rom->sprites + (size_t) 0x8000 * ((how >> 4 & 7) % rom->spriteBanks);
		at = early ? (uint16_t) (at + pitch) : at;
		for (int y = top; y < bottom; y++, at = (uint16_t) (at + pitch)) {
			if (y < 0 || y >= S16_HEIGHT) {
				continue;
			}
			// (The address carries into its top bit, which says backward, and the games allow for it.)
			bool const backward = at & 0x8000;
			uint16_t* const to = dots[y];
			uint16_t word = (uint16_t) (backward ? at + 1 : at - 1);
			for (int x = left; ((left - x) & 0x1FF) != 1;) {
				uint16_t const four = data[(backward ? --word : ++word) & 0x7FFF];
				unsigned dot = 0;
				for (unsigned k = 0; k < 4; k++, x++) {
					dot = four >> (backward ? 4 * k : 12 - 4 * k) & 15;
					if (dot && dot != 15 && (unsigned) x < S16_WIDTH) {
						to[x] = (uint16_t) (look | dot);
					}
				}
				if (dot == 15) {
					break;
				}
			}
			s[order[7]] = word;
		}
	}
}

void s16aSprites(struct S16Video* v, const struct S16Rom* rom) {
	static uint8_t const order[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
	objects(v, rom, order, true);
}

void s16CopySprites(struct S16Video* v, const struct S16Rom* rom, const uint8_t* order) {
	objects(v, rom, order, false);
}

void s16aLayer(const struct S16Video* v, const struct S16Rom* rom, unsigned which, unsigned y, bool solid, uint16_t* out, uint8_t* over) {
	uint16_t const pages = v->text[(v->flip ? 0xE8E : 0xE9E) / 2 - which];
	uint16_t const across = v->text[v->rows ? 0xF80 / 2 + y / 8 * 2 + which : 0xFF8 / 2 + which] & 0x1FF;
	unsigned const right = (0xC8u - across) & 0x3FF;
	bool const back = which == 1;
	uint8_t const marks[2] = { back ? 1 : 2, back ? 2 : 4 };
	for (unsigned x = 0; x < S16_WIDTH;) {
		unsigned const vy = y + (v->text[v->columns ? 0xF30 / 2 + x / 16 * 2 + which : 0xF24 / 2 + which] & 0xFF), vx = (x + right) & 0x3FF;
		// (Its pages are named in the other order across.)
		unsigned const page = pages >> (4 * ((vx >> 9 ^ 1) + (vy >> 8 & 1) * 2)) & (rom->fourPages ? 3 : 7);
		uint16_t const word = v->tile[page << 11 | (vy & 0xFF) >> 3 << 6 | (vx & 0x1FF) >> 3];
		uint32_t const code = (word >> 1 & 0x1000) | (word & 0xFFF);
		const uint8_t* const from = tileRow(rom, code, vy & 7);
		uint16_t const look = (uint16_t) ((word >> 5 & 0x7F) << 3);
		uint8_t const mark = marks[word >> 12 & 1];
		unsigned i = vx & 7, count = 8 - i;
		if (v->columns) {
			count = count < 16 - (x & 15) ? count : 16 - (x & 15);
		}
		count = count < S16_WIDTH - x ? count : S16_WIDTH - x;
		if (count == 8) {
			tileDots(from, look, mark, solid, out + x, over + x);
			x += 8;
			continue;
		}
		for (; count; count--, x++, i++) {
			if (from[i]) {
				out[x] = look | from[i];
				over[x] |= mark;
			} else if (solid) {
				out[x] = look;
			}
		}
	}
}

void s16aText(const struct S16Video* v, const struct S16Rom* rom, unsigned y, uint8_t low, uint16_t* out, uint8_t* over) {
	for (unsigned x = 0; x < S16_WIDTH; x += 8) {
		uint16_t const word = v->text[(y / 8) * 64 + 24 + x / 8];
		const uint8_t* const from = tileRow(rom, word & 0xFFu, y & 7);
		tileDots(from, (uint16_t) ((word >> 8 & 7) << 3), word & 0x800 ? 8 : low, false, out + x, over + x);
	}
}

void s16aLines(const struct S16Video* v, const struct S16Rom* rom, unsigned from, unsigned to, uint16_t* out) {
	for (unsigned line = from; line < to; line++) {
		uint16_t* const o = out + line * S16_WIDTH;
		if (!v->shown) {
			memset(o, 0xFF, S16_WIDTH * sizeof(*o));
			continue;
		}
		unsigned const y = v->flip ? S16_HEIGHT - 1 - line : line;
		uint8_t over[S16_WIDTH] = { 0 };
		s16aLayer(v, rom, 1, y, true, o, over);
		s16aLayer(v, rom, 0, y, false, o, over);
		s16aText(v, rom, y, 4, o, over);
		mix(v, false, y, over, o);
	}
}

// --- Colors ---

// Five bits through 3.9K, 2K, 1K, 500 and 250 ohms, and in a shadow (or a highlight, by the color's top bit) a sixth
// through 470 to ground (or to the supply)
const uint16_t* s16Dots(unsigned y) {
	return dots[y];
}

void s16Colors(const uint16_t* color, unsigned count, uint32_t* rgb) {
	// (Most pictures have the colors of the one before.)
	static uint16_t before[0x2000];
	static const uint32_t* made;
	static unsigned size;
	if (made == rgb && size == count && !memcmp(before, color, count * sizeof(*color))) {
		return;
	}
	made = count <= 0x2000 ? rgb : NULL, size = count;
	if (made) {
		memcpy(before, color, count * sizeof(*color));
	}
	static uint8_t level[3][32];
	if (!level[0][31]) {
		static const double ohms[6] = { 3900, 2000, 1000, 500, 250, 470 };
		double most = 0;
		double value[3][32];
		for (unsigned kind = 0; kind < 3; kind++) {
			double all = 0;
			for (unsigned i = 0; i < (kind ? 6u : 5u); i++) {
				all += 1 / ohms[i];
			}
			for (unsigned n = 0; n < 32; n++) {
				double sum = kind == 2 ? 1 / ohms[5] : 0;
				for (unsigned i = 0; i < 5; i++) {
					sum += n >> i & 1 ? 1 / ohms[i] : 0;
				}
				value[kind][n] = sum / all;
				most = value[kind][n] > most ? value[kind][n] : most;
			}
		}
		for (unsigned kind = 0; kind < 3; kind++) {
			for (unsigned n = 0; n < 32; n++) {
				level[kind][n] = (uint8_t) (value[kind][n] / most * 255 + 0.5);
			}
		}
	}
	for (unsigned i = 0; i < count; i++) {
		uint16_t const c = color[i];
		unsigned const r = (c >> 12 & 1) | (c << 1 & 0x1E), g = (c >> 13 & 1) | (c >> 3 & 0x1E), b = (c >> 14 & 1) | (c >> 7 & 0x1E);
		const uint8_t* const plain = level[0];
		const uint8_t* const other = level[c & 0x8000 ? 2 : 1];
		rgb[i] = (uint32_t) plain[r] << 16 | (uint32_t) plain[g] << 8 | plain[b];
		rgb[i + count] = (uint32_t) other[r] << 16 | (uint32_t) other[g] << 8 | other[b];
	}
}

void s16Show(const uint16_t* picture, const uint16_t* color, unsigned count) {
	static uint32_t rgb[2 * 0x2000];
	s16Colors(color, count, rgb);
	for (unsigned i = 0; i < S16_WIDTH * S16_HEIGHT; i++) {
		arcPicture[i] = picture[i] == 0xFFFF ? 0 : rgb[picture[i] & (2 * count - 1)];
	}
}
