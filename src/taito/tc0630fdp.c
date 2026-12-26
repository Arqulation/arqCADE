/* Copyright (c) Bryan McPhail, ywy, 12Me21
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/taito_f3_v.cpp (BSD-3-Clause). */

#include "tc0630fdp.h"
#include "../arcade.h"

#include "../simd.h"

#include <stdlib.h>
#include <string.h>

enum { WIDTH = TC0630_WIDTH, LINES = TC0630_LINES, LEFT = 46, MARGIN = 16 };  // LEFT: the counter's value at the first dot
enum { FIELDS = 4, GROUPS = 4, PLANES = 4 };
enum { CLEAR = 0, OTHER_BLEND = 0x8000, SPRITE_COLORS = 0x1000 };
enum { ON = 0x2000 };  // in a layer's mixing word

// --- The sprites ---

struct Axis {
	int32_t scale, at, block;
	int16_t all, some;
};

static void place(struct Axis* a, unsigned scroll, unsigned word, bool inBlock, unsigned how, unsigned zoom) {
	int16_t at = (int16_t) ((int32_t) ((word & 0xFFF) ^ 0x800) - 0x800);
	if (scroll & 1) {
		a->some = at;
	}
	if (scroll & 2) {
		a->all = at;
	}
	if (!(scroll & 8)) {
		at = (int16_t) (at + a->all + (scroll & 4 ? 0 : a->some));
	}
	if (how == 3) {
		a->at += a->scale * 16;
	} else if (how != 1) {
		if (!how && !inBlock) {
			a->block = at * 256, a->scale = 0x100 - (int32_t) zoom;
		}
		a->at = a->block;
	}
}

static void list(struct Tc0630* t, const struct Tc0630Rom* rom) {
	struct Axis x = { .scale = 0x100 }, y = { .scale = 0x100 };
	uint8_t color = 0;
	bool inBlock = false;
	uint32_t count = 0;
	unsigned at = 0;
	for (unsigned n = 0; n < TC0630_SPRITES && at < TC0630_SPRITES; n++, at++) {
		const uint16_t* const w = t->sprites + (t->bank ? 0x4000 : 0) + 8 * at;
		if (w[3] & 0x8000) {
			t->turned = w[5] >> 13 & 1, t->planes = w[5] >> 8 & 3, t->trails = w[5] >> 1 & 1, t->bank = w[5] & 1;
		}
		if (w[6] & 0x8000) {
			if ((w[6] & 0x3FFu) == at) {
				break;
			}
			at = (w[6] & 0x3FFu) - 1;  // (0 comes around again as it is counted up)
		}
		unsigned const how = w[4] >> 8;
		color = how & 4 ? color : (uint8_t) w[4];
		place(&x, w[2] >> 12, w[2], inBlock, how >> 6 & 3, w[1] & 0xFF);
		place(&y, w[2] >> 12, w[3], inBlock, how >> 4 & 3, w[1] >> 8);
		inBlock = how & 8;
		uint32_t const number = w[0] | (w[5] & 1u) << 16;
		int32_t const across = t->turned ? (512 << 8) - x.scale * 16 - x.at : x.at, down = t->turned ? (256 << 8) - y.scale * 16 - y.at : y.at;
		if (!number || across + x.scale * 16 <= LEFT << 8 || across > (LEFT + WIDTH - 1) << 8
			|| down + y.scale * 16 <= rom->top << 8 || down > (rom->bottom - 1) << 8) {
			continue;
		}
		t->list[count++] = (struct Tc0630Sprite) { .x = across, .y = down, .number = number, .wide = (uint16_t) x.scale, .high = (uint16_t) y.scale,
			.color = color, .flips = (how & 3) ^ (t->turned ? 3 : 0) };
	}
	t->count = count;
}

// Its dots go only where no later one of the list has any.
static void spriteLine(uint16_t* restrict to, const uint8_t* restrict from, uint16_t color, uint8_t mask, bool flipped) {
	if (flipped) {
		for (unsigned i = 0; i < 16; i++) {
			uint16_t const dot = from[15 - i] & mask;
			to[i] = dot && !to[i] ? color | dot : to[i];
		}
	} else {
		for (unsigned i = 0; i < 16; i++) {
			uint16_t const dot = from[i] & mask;
			to[i] = dot && !to[i] ? color | dot : to[i];
		}
	}
}

static void draw(struct Tc0630* t, const struct Tc0630Rom* rom) {
	uint8_t const mask = (uint8_t) (t->planes << 4 | 15);
	if (!t->trails) {
		memset(t->drawn, 0, sizeof(t->drawn));
	}
	for (const struct Tc0630Sprite* s = t->list + t->count; s-- != t->list;) {
		const uint8_t* const piece = rom->pieces + (size_t) (s->number % rom->pieceCount) * 256;
		uint16_t const color = (uint16_t) (SPRITE_COLORS + (s->color << 4));
		int32_t down = s->y + (t->turned ? 0 : 255);
		int const x = ((s->x + 128) >> 8) - LEFT;
		bool const whole = s->wide == 0x100 && x >= 0 && x <= WIDTH - 16;
		for (unsigned j = 0; j < 16; j++, down += s->high) {
			int const y = down >> 8;
			if (y < rom->top || y >= rom->bottom) {
				continue;
			}
			const uint8_t* const from = piece + (s->flips & 2 ? 15 - j : j) * 16;
			uint16_t* const to = t->drawn[y];
			if (whole) {
				spriteLine(to + x, from, color, mask, s->flips & 1);
				continue;
			}
			int32_t across = s->x + 128 - (LEFT << 8);
			for (unsigned i = 0; i < 16; i++) {
				int const at = across >> 8;
				across += s->wide;
				if (at < 0 || at >= WIDTH || at == across >> 8) {  // (of those on the same dot, the last)
					continue;
				}
				uint8_t const dot = from[s->flips & 1 ? 15 - i : i] & mask;
				if (dot && !to[at]) {
					to[at] = color | dot;
				}
			}
		}
	}
}

// --- What each line does ---

struct Look {
	uint16_t mix;            // 0-3 how far to the front, 4-7 and 8-12 its windows, 13 on, 14-15 how it goes over the others
	bool coarse;             // its dots are held for several
	bool other;              // which of the two pairs of shares it takes (a background's tiles say it themselves)
};
struct Line {                // (what isn't set anew stays from the line before)
	struct Look sprites[GROUPS], fields[FIELDS], front;
	struct Window { int l, r; } window[PLANES];
	int32_t across[FIELDS], wide[FIELDS], high[FIELDS];
	uint16_t down[FIELDS], color[FIELDS];
	bool second[FIELDS];     // from another map
	uint8_t share[4];        // in eighths
	uint8_t hold;
	bool dots;               // the front layer is the plain dots, not text
	bool few;                // a color is 12 bits, not 24
	uint16_t back;
};

static bool latched(const uint16_t* lines, unsigned section, unsigned n, unsigned y, uint16_t* to) {
	unsigned const which = lines[section * 0x100 + y] >> n, at = 0x2000 + section * 0x800 + n * 0x100 + y;
	if (which & 0x11) {
		*to = lines[which & 0x10 ? at + 0x400 : at];
	}
	return which & 0x11;
}

static void lineRead(struct Line* l, const uint16_t* lines, unsigned y, bool wideMaps) {
	uint16_t w;
	for (unsigned i = 2; i < 4; i++) {
		if (latched(lines, 0, i, y, &w)) {
			struct Window* const two = &l->window[2 * (i - 2)];
			l->down[i] = w & 0x1FF, l->second[i] = !wideMaps && w & 0x200;
			for (unsigned k = 0; k < 2; k++) {
				two[k].l = (two[k].l & 0xFF) | (w >> (12 + 2 * k) & 1) << 8, two[k].r = (two[k].r & 0xFF) | (w >> (13 + 2 * k) & 1) << 8;
			}
		}
	}
	for (unsigned i = 0; i < PLANES; i++) {
		if (latched(lines, 1, i, y, &w)) {
			l->window[i].l = (l->window[i].l & 0x100) | (w & 0xFF), l->window[i].r = (l->window[i].r & 0x100) | w >> 8;
		}
	}
	if (latched(lines, 2, 0, y, &w)) {
		l->front.other = w >> 9 & 1, l->dots = w & 0xA000;
		for (unsigned i = 0; i < GROUPS; i++) {
			l->sprites[i].mix = (uint16_t) ((l->sprites[i].mix & 0x3FFF) | (w >> (2 * i) & 3) << 14);
		}
	}
	if (latched(lines, 2, 1, y, &w)) {
		for (unsigned i = 0; i < 4; i++) {
			unsigned const share = 15 - (w >> (4 * i) & 15);
			l->share[i] = (uint8_t) (share > 8 ? 8 : share);
		}
	}
	if (latched(lines, 2, 2, y, &w)) {
		l->few = !(w & 0x4000);
		l->hold = (uint8_t) (16 - (w >> 4 & 15));
		for (unsigned i = 0; i < 4; i++) {
			l->fields[i].coarse = w >> i & 1, l->sprites[i].coarse = w >> 8 & 1;
		}
		l->front.coarse = w >> 9 & 1;
	}
	if (latched(lines, 2, 3, y, &w)) {
		l->back = w;
	}
	if (latched(lines, 3, 1, y, &w)) {
		l->front.mix = w;
	}
	if (latched(lines, 3, 2, y, &w)) {
		for (unsigned i = 0; i < GROUPS; i++) {
			l->sprites[i].mix = (uint16_t) ((l->sprites[i].mix & 0xC00F) | (w & 0x3FF) << 4), l->sprites[i].other = w >> (12 + i) & 1;
		}
	}
	if (latched(lines, 3, 3, y, &w)) {
		for (unsigned i = 0; i < GROUPS; i++) {
			l->sprites[i].mix = (uint16_t) ((l->sprites[i].mix & 0xFFF0) | (w >> (4 * i) & 15));
		}
	}
	for (unsigned i = 0; i < FIELDS; i++) {
		if (latched(lines, 4, i, y, &w)) {
			l->wide[i] = 256 - (w >> 8), l->high[(4 - i) & 3] = (w & 0xFF) << 1;
		}
		if (latched(lines, 5, i, y, &w)) {
			l->color[i] = (uint16_t) (w << 4);
		}
		if (latched(lines, 6, i, y, &w)) {
			int32_t const at = w << 2;  // (its fraction is backwards)
			l->across[i] = (at & ~0xFF) - (at & 0xFF);
		}
		if (latched(lines, 7, i, y, &w)) {
			l->fields[i].mix = w;
		}
	}
}

// --- The layers' dots: 0 for a clear one, and OTHER_BLEND with those of a tile that takes the other pair of shares ---

struct Show {
	const struct Tc0630* t;
	const struct Tc0630Rom* rom;
	bool wide;               // (the maps)
	uint8_t fieldRow[8][32], textRow[64];  // whether a row of tiles has any at all: 0 for not known yet
};
enum { NONE = 1, SOME = 2 };

static bool fieldHas(struct Show* s, unsigned map, unsigned row) {
	uint8_t* const known = &s->fieldRow[map][row];
	if (!*known) {
		unsigned const words = s->wide ? 128 : 64;
		const uint16_t* const w = s->t->fields + (map * 32 + row) * words;
		*known = NONE;
		for (unsigned i = 1; i < words; i += 2) {
			if (w[i]) {
				*known = SOME;
				break;
			}
		}
	}
	return *known == SOME;
}

static bool textHas(struct Show* s, unsigned row) {
	uint8_t* const known = &s->textRow[row];
	if (!*known) {
		*known = NONE;
		for (unsigned i = 0; i < 64; i++) {
			if (s->t->text[row * 64 + i] & 0xFF) {
				*known = SOME;
				break;
			}
		}
	}
	return *known == SOME;
}

static void tileLine(uint16_t* restrict to, const uint8_t* restrict from, uint16_t color, uint8_t mask, bool flipped) {
	if (flipped) {
		for (unsigned i = 0; i < 16; i++) {
			uint16_t const dot = from[15 - i] & mask;
			to[i] = dot ? color | dot : CLEAR;
		}
	} else {
		for (unsigned i = 0; i < 16; i++) {
			uint16_t const dot = from[i] & mask;
			to[i] = dot ? color | dot : CLEAR;
		}
	}
}

// n of a background's own dots from x on, all of the tiles that they are in: gives where the first is
static uint16_t* fieldRun(const struct Show* s, unsigned map, unsigned x, unsigned y, unsigned n, uint16_t* room) {
	bool const turned = s->t->turned;
	unsigned const across = s->wide ? 64 : 32;
	const uint16_t* const row = s->t->fields + (map * 32 + ((turned ? 511 - y : y) >> 4)) * 2 * across;
	unsigned const line = (turned ? 511 - y : y) & 15, first = x >> 4, tiles = ((x & 15) + n + 15) >> 4;
	for (unsigned i = 0; i < tiles; i++) {
		unsigned const column = (first + i) & (across - 1);
		const uint16_t* const w = row + 2 * (turned ? across - 1 - column : column);
		uint8_t const mask = (uint8_t) ((w[0] >> 10 & 3 & ~w[0]) << 4 | 15);
		const uint8_t* const from = s->rom->tiles + (size_t) (w[1] % s->rom->tileCount) * 256 + (w[0] & 0x8000 ? 15 - line : line) * 16;
		tileLine(room + 16 * i, from, (uint16_t) ((w[0] & 0x1FF) << 4 | (w[0] & 0x200 ? OTHER_BLEND : 0)), mask, (w[0] >> 14 & 1) ^ turned);
	}
	return room + (x & 15);
}

// A line of a background, with as much on its left as holding dots may ask for
static bool fieldLine(struct Show* s, const struct Line* l, unsigned n, int32_t down, uint16_t* to) {
	unsigned const y = ((uint32_t) (down >> 8) + l->down[n]) & 0x1FF, map = n + (l->second[n] ? 2 : 0), mask = s->wide ? 0x3FF : 0x1FF;
	if (!fieldHas(s, map, (s->t->turned ? 511 - y : y) >> 4)) {
		return false;
	}
	int16_t const scroll = (int16_t) (s->t->control[n] + ((40 - 4 * n) << 6));
	int32_t const wide = l->wide[n];
	int32_t const at = ((scroll * 4) ^ 0xFC) + l->across[n] + 10 * (wide - 256) - MARGIN * wide;
	uint16_t room[WIDTH + MARGIN + 48];
	int32_t const first = at >> 8;
	unsigned const count = (unsigned) (((at + (WIDTH + MARGIN - 1) * wide) >> 8) - first + 1);
	const uint16_t* const from = fieldRun(s, map, (uint32_t) first & mask, y, count, room);
	if (wide == 256) {
		memcpy(to, from, (WIDTH + MARGIN) * sizeof(*to));
	} else {
		uint32_t part = (uint32_t) at & 0xFF;
		for (unsigned i = 0; i < WIDTH + MARGIN; i++, part += (uint32_t) wide) {
			to[i] = from[part >> 8];
		}
	}
	return true;
}

// The front layer: text, whose characters are in RAM, or plain dots in the same form, 8 x 8 of them after another going down. Those
// have the text's colors; there is half as much of them, and it is seen twice, with the colors of each half of the text.
static bool frontLine(struct Show* s, const struct Line* l, unsigned screen, uint16_t* to) {
	const struct Tc0630* const t = s->t;
	bool const turned = t->turned;
	unsigned const x = (uint32_t) (LEFT - MARGIN + (turned ? t->control[12] - 12 : -t->control[12] - 5)) & 0x1FF;
	unsigned const at = (screen + (turned ? t->control[13] : -(uint32_t) t->control[13])) & 0x1FF, y = turned ? 511 - at : at, row = y >> 3;
	if (!l->dots && !textHas(s, row)) {
		return false;
	}
	uint16_t room[WIDTH + MARGIN + 16];
	for (unsigned i = 0; i < (WIDTH + MARGIN) / 8 + 1; i++) {
		unsigned const column = (turned ? 63 - ((x >> 3) + i) : (x >> 3) + i) & 63;
		uint16_t const w = t->text[row * 64 + column];
		unsigned const line = 2 * (w & 0x8000 ? 7 - (y & 7) : y & 7);
		const uint16_t* const from = l->dots ? t->dots + (column * 32 + (row & 31)) * 16 + line : t->characters + (w & 0xFF) * 16 + line;
		uint32_t dots = (uint32_t) from[0] << 16 | from[1];
		if (!dots) {
			dotsStore(room + 8 * i, (Dots) { 0 });
			continue;
		}
		uint16_t const color = (w >> 9 & 63) << 4;
		if ((w >> 8 & 1) ^ turned) {  // (its half bytes the other way around)
			dots = (dots & 0x0F0F0F0F) << 4 | (dots >> 4 & 0x0F0F0F0F);
			dots = __builtin_bswap32(dots);
		}
		uint16_t const low = (uint16_t) dots, high = (uint16_t) (dots >> 16);
		Dots const eight = ((Dots) { low, low, low, low, high, high, high, high } >> (Dots) { 0, 4, 8, 12, 0, 4, 8, 12 }) & 15;
		dotsStore(room + 8 * i, (Dots) (eight != 0) & (eight | color));
	}
	memcpy(to, room + (x & 7), (WIDTH + MARGIN) * sizeof(*to));
	return true;
}

// --- Mixing ---

// A dot of the picture is a color in front and one behind it, each with a share.
struct Mix {
	uint16_t front[WIDTH], back[WIDTH];
	uint16_t frontShare[WIDTH], backShare[WIDTH];
	uint16_t level[WIDTH], backLevel[WIDTH];  // how far to the front they are
	uint16_t how[WIDTH];                      // the front one's way of going over the others
};
enum { OPAQUE = 0, BLEND = 1, BLEND_REVERSED = 2, OPAQUE_SPRITES = 3, NOTHING = 0xFF };

static inline Dots dotsAll(unsigned x) {
	return (Dots) { 0 } + (uint16_t) x;
}

static inline bool dotsAny(Dots d) {
	uint64_t two[2];
	memcpy(two, &d, sizeof(two));
	return two[0] | two[1];
}

static inline void dotsPut(uint16_t* at, Dots where, Dots d) {
	dotsStore(at, dotsPick(where, d, dotsLoad(at)));
}

static void mix(struct Mix* restrict m, const uint16_t* restrict dots, const struct Look* look, const uint8_t* share, uint16_t add, int group, int l, int r) {
	static const Dots places = { 0, 1, 2, 3, 4, 5, 6, 7 };
	unsigned const how = look->mix >> 14, level = look->mix & 15;
	for (int x = l & ~7; x < r; x += 8) {
		Dots const dot = dotsLoad(dots + x), old = dotsLoad(m->how + x);
		Dots seen = (Dots) (dot != 0) & (Dots) (old != (uint16_t) how);  // (nothing goes over its own kind)
		if (group >= 0) {
			seen &= (Dots) ((dot >> 10 & 3) == (uint16_t) group);
		}
		if (x < l) {
			seen &= (Dots) (places >= (uint16_t) (l - x));
		}
		if (r - x < 8) {
			seen &= (Dots) (places < (uint16_t) (r - x));
		}
		if (!dotsAny(seen)) {
			continue;
		}
		Dots const others = look->other ? dotsAll(0xFFFF) : group < 0 ? (Dots) (dot >= 0x8000) : dotsAll(0);
		Dots const one = dotsPick(others, dotsAll(share[1]), dotsAll(share[0])), two = dotsPick(others, dotsAll(share[3]), dotsAll(share[2]));
		Dots const color = (dot & 0x7FFF) + add, nearer = (Dots) (dotsLoad(m->level + x) < (uint16_t) level), behind = dotsLoad(m->backLevel + x);
		Dots above = seen & nearer;
		Dots const below = seen & ~nearer & (Dots) (behind <= (uint16_t) level);
		if (how == BLEND || how == BLEND_REVERSED) {
			Dots const part = how == BLEND ? two : one;
			above &= (Dots) (part != 0);
			dotsPut(m->frontShare + x, above, part);
		} else {
			above &= (Dots) ((one | two) != 0);
			dotsPut(m->frontShare + x, above, two), dotsPut(m->backShare + x, above, one);
			dotsPut(m->backLevel + x, above, dotsAll(level)), dotsPut(m->back + x, above, color);
		}
		dotsPut(m->front + x, above, color), dotsPut(m->how + x, above, dotsAll(how)), dotsPut(m->level + x, above, dotsAll(level));
		dotsPut(m->back + x, below, color & (Dots) (behind != (uint16_t) level));  // (two that are as far to the front as each other: 0)
		dotsPut(m->backLevel + x, below, dotsAll(level));
		dotsPut(m->backShare + x, below, dotsPick((Dots) (old == BLEND), one, two));
	}
}

// Where a layer is seen: inside some of the four windows, and outside others
static unsigned cut(const struct Line* l, uint16_t how, struct Window* parts) {
	unsigned const on = how >> 8 & 15, turned = how >> 4 & 15;
	unsigned const inside = how & 0x1000 ? on & ~turned : on & turned, outside = on & ~inside;
	unsigned n = 1;
	parts[0] = (struct Window) { 0, WIDTH };
	for (unsigned i = 0; i < PLANES && n; i++) {
		int const from = l->window[i].l - 1 - LEFT, to = l->window[i].r - 2 - LEFT;
		if (inside >> i & 1) {
			unsigned kept = 0;
			for (unsigned k = 0; k < n; k++) {
				struct Window const w = { parts[k].l > from ? parts[k].l : from, parts[k].r < to ? parts[k].r : to };
				if (w.l < w.r) {
					parts[kept++] = w;
				}
			}
			n = kept;
		} else if (outside >> i & 1 && from <= to) {
			struct Window all[PLANES + 1];
			unsigned kept = 0;
			for (unsigned k = 0; k < n; k++) {
				struct Window const before = { parts[k].l, parts[k].r < from ? parts[k].r : from }, after = { parts[k].l > to ? parts[k].l : to, parts[k].r };
				if (before.l < before.r) {
					all[kept++] = before;
				}
				if (after.l < after.r) {
					all[kept++] = after;
				}
			}
			memcpy(parts, all, kept * sizeof(*parts));
			n = kept;
		}
	}
	return n;
}

static void colorsShown(uint32_t* restrict to, const uint16_t* restrict from, bool few) {
	for (unsigned i = 0; i < TC0630_COLORS; i++) {
		uint32_t const low = from[2 * i + 1];
		to[i] = few ? (low & 0xF000) << 8 | (low & 0x0F00) << 4 | (low & 0x00F0) : (from[2 * i] & 0xFFu) << 16 | low;
	}
}

enum { EIGHT = 8, WHOLE = 8 };  // dots at once; and the share that is all of a color

static inline Dots twice(Dots d, bool later) {  // each of the first or the last four two times
#ifdef __clang__
	return later ? __builtin_shufflevector(d, d, 4, 4, 5, 5, 6, 6, 7, 7) : __builtin_shufflevector(d, d, 0, 0, 1, 1, 2, 2, 3, 3);
#else
	return later ? __builtin_shuffle(d, (Dots) { 4, 4, 5, 5, 6, 6, 7, 7 }) : __builtin_shuffle(d, (Dots) { 0, 0, 1, 1, 2, 2, 3, 3 });
#endif
}

// Four colors, each as two numbers of 16 bits with a part of the color in either half; the shares are there for both
static inline void colorsBlended(uint32_t* to, const uint32_t* one, const uint32_t* other, Dots first, Dots second) {
	Dots a, b;
	memcpy(&a, one, sizeof(a)), memcpy(&b, other, sizeof(b));
	Dots low = ((a & 0xFF) * first + (b & 0xFF) * second) >> 3, high = ((a >> 8) * first + (b >> 8) * second) >> 3;
	low = dotsPick((Dots) (low > 255), dotsAll(255), low), high = dotsPick((Dots) (high > 255), dotsAll(255), high);
	low |= high << 8;
	memcpy(to, &low, sizeof(low));
}

static void colorsMixed(const struct Mix* m, const uint32_t* restrict colors, uint32_t* restrict to) {
	for (int x = 0; x < WIDTH; x += EIGHT) {
		Dots const shareFront = dotsLoad(m->frontShare + x), shareBack = dotsLoad(m->backShare + x), front = dotsLoad(m->front + x), back = dotsLoad(m->back + x);
		Dots const single = ((Dots) (shareFront == WHOLE) & (Dots) (shareBack == 0)) | ((Dots) (shareFront == 0) & (Dots) (shareBack == WHOLE));
		uint16_t which[2][EIGHT];
		if (!dotsAny(~single)) {  // (most are: one color, as it is)
			dotsStore(which[0], dotsPick((Dots) (shareBack == 0), front, back) & (TC0630_COLORS - 1));
			for (unsigned i = 0; i < EIGHT; i++) {
				to[x + (int) i] = colors[which[0][i]];
			}
			continue;
		}
		dotsStore(which[0], front & (TC0630_COLORS - 1)), dotsStore(which[1], back & (TC0630_COLORS - 1));
		uint32_t one[EIGHT], other[EIGHT];
		for (unsigned i = 0; i < EIGHT; i++) {
			one[i] = colors[which[0][i]], other[i] = colors[which[1][i]];
		}
		colorsBlended(to + x, one, other, twice(shareFront, false), twice(shareBack, false));
		colorsBlended(to + x + 4, one + 4, other + 4, twice(shareFront, true), twice(shareBack, true));
	}
}

// Which of the four groups the sprites' dots of a line are from, a bit each
static unsigned groupsIn(const uint16_t* dots) {
	Dots all = { 0 };
	for (int x = 0; x < WIDTH; x += EIGHT) {
		Dots const dot = dotsLoad(dots + x);
		all |= (Dots) (dot != 0) & ((Dots) { 1, 1, 1, 1, 1, 1, 1, 1 } << (dot >> 10 & 3));
	}
	unsigned groups = 0;
	for (unsigned i = 0; i < EIGHT; i++) {
		groups |= all[i];
	}
	return groups;
}

static void coarse(uint16_t* to, const uint16_t* from, unsigned hold) {  // (from: with its margin)
	unsigned past = 114 % hold;
	for (int x = 0; x < WIDTH; x++) {
		past = x == 432 - 114 ? 0 : past;    // (the counter starts again two dots before the end)
		to[x] = from[MARGIN + x - (int) past];
		past = past + 1 == hold ? 0 : past + 1;
	}
}

static void mixed(struct Show* s, const struct Line* l, const int32_t* down, unsigned screen, struct Mix* m) {
	// What comes first of those as far to the front as each other: the front layer, then each group of sprites before its background
	enum { FRONT = 8 };
	static const uint8_t first[9] = { FRONT, 4, 0, 7, 3, 6, 2, 5, 1 };
	uint8_t order[9];
	const struct Look* looks[9];
	unsigned n = 0;
	for (unsigned i = 0; i < 9; i++) {
		unsigned const which = first[i];
		const struct Look* const look = which == FRONT ? &l->front : which >= FIELDS ? &l->sprites[which - FIELDS] : &l->fields[which];
		if (!(look->mix & ON) || look->mix >> 14 == (which >= FIELDS && which != FRONT ? OPAQUE : OPAQUE_SPRITES)) {
			continue;
		}
		unsigned at = n++;
		for (; at && (looks[at - 1]->mix & 15) < (look->mix & 15); at--) {
			looks[at] = looks[at - 1], order[at] = order[at - 1];
		}
		looks[at] = look, order[at] = (uint8_t) which;
	}
	memset(m, 0, sizeof(*m));
	for (int x = 0; x < WIDTH; x++) {
		m->backShare[x] = 8, m->how[x] = NOTHING, m->back[x] = l->back;
	}
	unsigned groups = 0;
	bool counted = false;
	for (unsigned i = 0; i < n; i++) {
		unsigned const which = order[i];
		const struct Look* const look = looks[i];
		struct Window parts[PLANES + 1];
		unsigned const pieces = cut(l, look->mix, parts);
		if (!pieces) {
			continue;
		}
		uint16_t room[WIDTH + MARGIN], held[WIDTH];
		const uint16_t* dots = room + MARGIN;
		int group = -1;
		bool const isCoarse = look->coarse && l->hold > 1;
		if (which == FRONT) {
			if (!frontLine(s, l, screen, room)) {
				continue;
			}
		} else if (which < FIELDS) {
			if (!fieldLine(s, l, which, down[which], room)) {
				continue;
			}
		} else {
			group = (int) which - FIELDS;
			dots = s->t->drawn[screen];
			groups = counted ? groups : groupsIn(dots), counted = true;
			if (!(groups >> group & 1)) {
				continue;
			}
			if (isCoarse) {
				memset(room, 0, MARGIN * sizeof(room[0]));
				memcpy(room + MARGIN, dots, WIDTH * sizeof(room[0]));
			}
		}
		if (isCoarse) {
			coarse(held, room, l->hold);
			dots = held;
		}
		for (unsigned k = 0; k < pieces; k++) {
			mix(m, dots, look, l->share, which < FIELDS ? l->color[which] : 0, group, parts[k].l, parts[k].r);
		}
	}
}

static void picture(const struct Tc0630* t, const struct Tc0630Rom* rom, const uint16_t* colors, uint32_t* to, size_t pitch) {
	static struct Mix m;
	static uint32_t shown[2][TC0630_COLORS];  // of 24 bits and of 12
	bool known[2] = { false, false };
	struct Show s = { .t = t, .rom = rom, .wide = t->control[15] & TC0630_WIDE };
	struct Line l = { .hold = 16 };
	int32_t down[FIELDS];
	for (unsigned i = 0; i < FIELDS; i++) {
		down[i] = (int16_t) (t->control[4 + i] + 0x80) * 2;
		l.wide[i] = 0x80;
	}
	for (unsigned screen = 0; screen < (unsigned) rom->bottom; screen++) {
		lineRead(&l, t->lines, t->turned ? 255 - screen : screen, s.wide);
		if ((int) screen >= rom->top) {
			if (!known[l.few]) {
				colorsShown(shown[l.few], colors, l.few);
				known[l.few] = true;
			}
			mixed(&s, &l, down, screen, &m);
			colorsMixed(&m, shown[l.few], to + (screen - (unsigned) rom->top) * pitch);
		}
		for (unsigned i = 0; i < FIELDS && screen; i++) {
			down[i] += l.high[i];
		}
	}
}

// --- For the board ---

uint8_t* tc0630Decode(enum Tc0630Kind kind, const uint8_t* low, size_t size, const uint8_t* high, size_t highSize) {
	size_t const lines = size / 8;
	uint8_t* const to = malloc(lines ? lines * 16 : 1);
	for (size_t line = 0; to && line < lines; line++) {
		const uint8_t* const a = low + line * 8;
		const uint8_t* const b = high && line * 4 + 4 <= highSize ? high + line * 4 : NULL;
		for (unsigned x = 0; x < 16; x++) {
			uint8_t dot = a[x >> 1] >> (x & 1 ? 4 : 0) & 15;
			if (b && kind == TC0630_PIECES) {
				dot |= (b[x >> 2] >> (2 * (x & 3)) & 3) << 4;
			} else if (b) {
				const uint8_t* const two = b + (x >> 3) * 2;
				dot |= (two[0] >> (x & 7) & 1) << 4 | (two[1] >> (x & 7) & 1) << 5;
			}
			to[line * 16 + x] = dot;
		}
	}
	return to;
}

void tc0630Show(struct Tc0630* t, const struct Tc0630Rom* rom, const uint16_t* colors, uint32_t* to, size_t pitch) {
	if (!rom->late) {
		list(t, rom);
		draw(t, rom);
		if (!arcPictureSkipped) {
			picture(t, rom, colors, to, pitch);
		}
	} else if (rom->late == 1) {
		if (!arcPictureSkipped) {
			picture(t, rom, colors, to, pitch);
		}
		list(t, rom);
		draw(t, rom);
	} else {
		if (!arcPictureSkipped) {
			picture(t, rom, colors, to, pitch);
		}
		draw(t, rom);
		list(t, rom);
	}
}

void tc0630Loaded(struct Tc0630* t) {
	t->turned &= 1, t->bank &= 1, t->trails &= 1, t->planes &= 3;
	t->count = t->count > TC0630_SPRITES ? 0 : t->count;
	for (unsigned i = 0; i < t->count; i++) {
		struct Tc0630Sprite* const s = &t->list[i];
		s->wide = s->wide > 0x100 ? 0x100 : s->wide, s->high = s->high > 0x100 ? 0x100 : s->high;
		s->x = s->x < -0x80000 || s->x > 0x80000 ? 0 : s->x, s->y = s->y < -0x80000 || s->y > 0x80000 ? 0 : s->y;
	}
}
