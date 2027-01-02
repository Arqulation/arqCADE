/* Copyright (c) R. Belmont, Acho A. Tang, Phil Stroffolino, Olivier Galibert, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/konamigx_v.cpp, k053246_k053247_k055673.cpp and k054338.cpp (BSD-3-Clause). */

#include "gxmix.h"
#include "../simd.h"

#include <stdlib.h>
#include <string.h>

enum { MAPS = K056832_LAYERS, FIRST = 4, SECOND = 5, LAYERS = 6, SPRITES = K053247_SPRITES, WORDS = K053247_WORDS };
enum { WIDEST = 576, HIGHEST = 256, FULL = 255, SHADOWS = 3, FIXED = 19, SIDE = 16 };
enum { SETUP = 5, SHADOW_1_ON = 0x20, OPTIONS = 6, BIG_IS_NEAR = 0x10, OWN_NUMBER = 0x20 };  // registers of the 053246 and the 055673
enum { BRIGHTS = 11, NOTHING_ELSE = 0xFF, BLACKER = -80, THRESHOLD = 7 };
enum How { SOLID, SOLID_BUT_LAST, MIXED, SHADOW_LAST = 4, SHADOW_ALL };  // (MIXED: with one of the first two)

// How much of a dot in front is seen, and of the one behind it. Each part of the color is the sum, over `all`.
struct Share {
	unsigned front, back, all, half;
};
struct Item {
	uint64_t key;                             // the largest is drawn first
	int layer;                                // or -1 for a sprite,
	unsigned sprite;                          // its place in the list,
	uint8_t how, shadow;
};

static uint8_t deep[WIDEST * HIGHEST], fell[WIDEST * HIGHEST], fellFrom[WIDEST * HIGHEST];  // the depths of sprites' dots and of shadows, and those's numbers

void gxPower(struct GxMix* m) {
	memset(m, 0, sizeof(*m));
	m->bright = FULL;
}

static unsigned shareByte(const struct K054338* k, unsigned code) {
	return k->registers[13 + (code >> 1)] >> (code & 1 ? 0 : 8) & 0xFF;
}

// --- MAME's reckoning, in 256ths ---

enum { ADDS = 0x100, AROUND = 0x200 };
static struct Share mameShare(unsigned level) {
	return (struct Share) { level, 256 - level, 256, 0 };
}

static unsigned mameLevel(const struct GxChips* c, unsigned code) {
	if (!code) {
		return FULL;
	}
	unsigned const byte = shareByte(c->mixer, code), share = c->shareIsFront ? byte & 31 : 31 - (byte & 31);
	return share << 3 | share >> 2 | (byte & 0x20 ? ADDS : 0) | (c->mixer->registers[K054338_CONTROL] & K054338_MIXES ? AROUND : 0);
}

static struct Share const whole = { 256, 0, 256, 0 };

static struct Share mameSprite(const struct GxChips* c, unsigned code) {
	unsigned const level = mameLevel(c, code);
	return level == FULL ? whole : level & ADDS ? (struct Share) { 256 - (level & FULL), 256, 256, 0 } : mameShare(level & FULL);
}

static unsigned mameMap(const struct GxChips* c, unsigned code, bool inside) {  // (a map that is to be added is mixed the other way round)
	unsigned const level = mameLevel(c, code), low = level & FULL;
	return !(level & ADDS) || (inside && !low) ? low : FULL - low;
}

static uint32_t mameBright(uint32_t color, unsigned bright) {
	float const share = (float) (bright / 255.0);
	uint32_t shown = 0;
	for (int shift = 16; shift >= 0; shift -= 8) {
		shown = shown << 8 | (uint32_t) ((float) (color >> shift & 0xFF) * share);
	}
	return shown;
}

// --- The chips' ---

// A mix has a number of 0 to 31, and the control register's MIXES says whose share it is: the front dot's, or the one's behind. Where dots
// are added, that number is of the other one, and the first is whole.
static struct Share share(const struct GxChips* c, unsigned code) {
	struct Share s = { K054338_WHOLE, 0, K054338_WHOLE, K054338_WHOLE / 2 };
	if (code) {
		unsigned const byte = shareByte(c->mixer, code), number = byte & 31;
		bool const front = c->mixer->registers[K054338_CONTROL] & K054338_MIXES;
		if (byte & 0x20) {
			s.front = front ? K054338_WHOLE : number, s.back = front ? number : K054338_WHOLE;
		} else {
			s.front = front ? number : K054338_WHOLE - number, s.back = K054338_WHOLE - s.front;
		}
	}
	return s;
}

static uint32_t mixed(const struct Share* s, uint32_t front, uint32_t back) {
	if (!s->back) {
		return front;
	}
	uint32_t sum = 0;
	for (unsigned shift = 0; shift < 24; shift += 8) {
		unsigned const part = ((front >> shift & 0xFF) * s->front + (back >> shift & 0xFF) * s->back + s->half) / s->all;
		sum |= (part < 255 ? part : 255u) << shift;
	}
	return sum;
}

static uint32_t exactBright(uint32_t color, unsigned bright) {
	uint32_t shown = 0;
	for (int shift = 16; shift >= 0; shift -= 8) {
		shown = shown << 8 | ((color >> shift & 0xFF) * bright + 127) / 255;
	}
	return shown;
}

// The colors as bright as one of the 054338's three numbers says. (Beside those there can be the one that MAME has kept from the picture before.)
static struct {
	uint32_t colors[KONAMI_COLORS];
	unsigned bright;
} tables[4];
static unsigned tableCount;                   // of those that are made for the present picture

static const uint32_t* brightColors(const struct GxChips* c, const uint32_t* colors, unsigned bright) {
	if (bright == FULL) {
		return colors;
	}
	for (unsigned i = 0; i < tableCount; i++) {
		if (tables[i].bright == bright) {
			return tables[i].colors;
		}
	}
	uint32_t* const table = tables[tableCount].colors;
	tables[tableCount++].bright = bright;
	for (unsigned i = 0; i < c->colors; i++) {
		table[i] = (arcMameLike ? mameBright : exactBright)(colors[i], bright);
	}
	return table;
}

static unsigned brightOf(const struct GxChips* c, unsigned code) {
	return code ? c->mixer->registers[BRIGHTS + code / 2] >> (code & 1 ? 0 : 8) & 0xFF : FULL;
}

// --- The maps ---

// Eight dots that lie on what is there, but for those that are clear
static inline void eightPut(uint32_t* to, const uint32_t* colors, unsigned last, Dots dots) {
	uint32_t shown[8], there[8];
	uint16_t at[8];
	dotsStore(at, dots & (uint16_t) last);
	for (unsigned i = 0; i < 8; i++) {
		shown[i] = colors[at[i]];
	}
	Dots const seen = (Dots) (dots != ARC_CLEAR);
	dotsPixels(there, seen, seen);
	for (unsigned i = 0; i < 8; i++) {
		to[i] = (shown[i] & there[i]) | (to[i] & ~there[i]);
	}
}

static void mapDraw(struct GxMix* m, const struct GxChips* c, const struct KonamiPicture* p, const uint32_t* colors, unsigned map, unsigned asked) {
	static uint16_t dots[WIDEST];
	static uint8_t kinds[WIDEST];
	const uint8_t* const r = c->chooser->registers;
	unsigned const always = r[K055555_BLENDS_ALWAYS] >> 2 * map & 3, inside = r[K055555_BLENDS] >> 2 * map & always, last = c->colors - 1;
	struct Share shares[4];
	if (arcMameLike) {
		bool const forced = c->forced >> map & 1;
		unsigned const near = mameMap(c, forced ? 1 : inside, true), other = mameMap(c, forced ? 0 : asked & ~always, false);
		shares[0] = near < FULL ? mameShare(near) : whole;
		shares[1] = shares[2] = shares[3] = other < FULL ? mameShare(other) : shares[0];
	} else {
		for (unsigned kind = 0; kind < 4; kind++) {
			shares[kind] = share(c, (kind & ~always) | inside);
		}
	}
	bool const plain = !shares[0].back && !shares[1].back && !shares[2].back && !shares[3].back;
	struct K056832Reader reader;
	k056832Begin(&reader, c->maps, c->mapsWiring, p, map);
	for (int line = p->from; line < p->to; line++) {
		uint32_t* const to = arcPicture + (size_t) line * (size_t) p->width;
		bool const any = k056832Line(&reader, p->top + line, dots, kinds);
		for (int x = p->width - 1; x >= 0; x--) {              // (the last one that has a kind counts)
			uint64_t eight = 0;
			if (x >= 7 && (memcpy(&eight, kinds + x - 7, sizeof(eight)), !eight)) {
				x -= 7;
			} else if (kinds[x]) {
				m->kind = kinds[x];
				break;
			}
		}
		for (int x = 0; any && x < p->width; x++) {
			uint64_t two[2];
			if (x + 8 <= p->width && (memcpy(two, dots + x, sizeof(two)), (two[0] & two[1]) == UINT64_MAX)) {
				_Static_assert(ARC_CLEAR == 0xFFFF, "eight clear dots are all ones");
				x += 7;
			} else if (plain && x + 8 <= p->width) {
				eightPut(to + x, colors, last, dotsLoad(dots + x));
				x += 7;
			} else if (dots[x] != ARC_CLEAR) {
				uint32_t const color = colors[dots[x] & last];
				to[x] = plain ? color : mixed(&shares[kinds[x]], color, to[x]);
			}
		}
	}
}

// SUB1 or SUB2 has been drawn into the picture's own dots.
static void extraDraw(const struct GxChips* c, const struct KonamiPicture* p, const uint32_t* colors, unsigned layer) {
	const uint8_t* const r = c->chooser->registers;
	unsigned const code = r[K055555_OTHER_BLENDS] == NOTHING_ELSE ? 0 : r[K055555_OTHER_BLENDS] >> (layer == FIRST ? 2 : 4) & 3;
	unsigned const level = mameLevel(c, code) & FULL;
	struct Share const mix = !arcMameLike ? share(c, code) : level < FULL && layer == FIRST && c->firstMixes ? mameShare(level) : whole;
	if (arcMameLike && !level) {
		return;
	}
	size_t const end = (size_t) p->to * (size_t) p->width;
	if (!mix.back) {
		unsigned const last = c->colors - 1;
		for (size_t at = (size_t) p->from * (size_t) p->width; at < end; at++) {
			arcPicture[at] = p->marks[at] ? colors[p->dots[at] & last] : arcPicture[at];
		}
		return;
	}
	for (size_t at = (size_t) p->from * (size_t) p->width; at < end; at++) {
		if (p->marks[at]) {
			arcPicture[at] = mixed(&mix, colors[p->dots[at] & (c->colors - 1)], arcPicture[at]);
		}
	}
}

// --- The sprites ---

struct Brush {
	const uint32_t* colors;                   // of its dots
	struct Share share;
	const struct K054338Shadow* shadow;       // or what it does to what is there
	uint8_t depth, number;
	uint8_t from, to;                         // the dots that are drawn, by their numbers
};

static void blockDraw(const struct KonamiPicture* p, const struct K053247Block* b, const struct Brush* s) {
	if (b->width <= 0 || b->height <= 0) {
		return;
	}
	int const stepX = (SIDE << FIXED) / b->width, stepY = (SIDE << FIXED) / b->height;
	int const left = b->x > p->left ? b->x : p->left, right = b->x + b->width < p->left + p->width ? b->x + b->width : p->left + p->width;
	int const top = b->y > p->top + p->from ? b->y : p->top + p->from, bottom = b->y + b->height < p->top + p->to ? b->y + b->height : p->top + p->to;
	unsigned const turnX = b->turnX ? SIDE - 1 : 0, turnY = b->turnY ? SIDE - 1 : 0;
	for (int y = top; y < bottom; y++) {
		const uint8_t* const dots = b->dots + (((unsigned) ((y - b->y) * stepY) >> FIXED) ^ turnY) * SIDE;
		size_t at = (size_t) (y - p->top) * (size_t) p->width + (size_t) (left < right ? left - p->left : 0);
		for (int x = left; x < right; x++, at++) {
			unsigned const dot = dots[((unsigned) ((x - b->x) * stepX) >> FIXED) ^ turnX];
			if (dot < s->from || dot > s->to) {
				continue;
			}
			if (!s->shadow) {
				if (deep[at] >= s->depth) {
					deep[at] = s->depth, arcPicture[at] = mixed(&s->share, s->colors[dot], arcPicture[at]);
				}
			} else if (fell[at] >= s->depth && fellFrom[at] > s->number) {
				fell[at] = s->depth, fellFrom[at] = s->number;
				arcPicture[at] = k054338Shade(s->shadow, arcPicture[at], arcMameLike);
			}
		}
	}
}

static void spriteDraw(const struct GxChips* c, const struct KonamiPicture* p, const uint32_t* colors, const struct Item* item, const struct GxSprite* is,
		const struct K054338Shadow* shadows) {
	struct K053247Block blocks[64];
	unsigned const last = (1u << c->bits) - 1;
	struct Brush brush = { .colors = colors + (is->color << c->bits & (c->colors - 1)), .share = whole, .depth = (uint8_t) (item->key >> 48),
		.number = (uint8_t) (item->key >> 56), .from = 1, .to = (uint8_t) last };
	if (item->how >= SHADOW_LAST) {
		brush.shadow = &shadows[item->shadow], brush.from = (uint8_t) (item->how == SHADOW_ALL ? 1 : last);
	} else {
		brush.to = (uint8_t) (item->how == SOLID ? last : last - 1);
		if (item->how & MIXED) {
			brush.share = arcMameLike ? mameSprite(c, is->mix) : share(c, is->mix);
			// (MAME leaves the last dot out of all that are mixed, unless their mix is none.)
			brush.to = (uint8_t) (arcMameLike && !brush.share.back && !(item->how & SOLID_BUT_LAST) ? last : last - 1);
			if (arcMameLike ? !mameLevel(c, is->mix) : !brush.share.front) {
				return;
			}
		}
	}
	const uint16_t* const list = c->spritesWiring->list ? c->spritesWiring->list : c->sprites->ram;
	unsigned const count = k053247Blocks(c->sprites, c->spritesWiring, &list[item->sprite * WORDS], is->code, blocks);
	for (unsigned i = 0; i < count; i++) {
		blockDraw(p, &blocks[i], &brush);
	}
}

// --- The order ---

static struct Item items[LAYERS + 2 * SPRITES];
static unsigned itemCount;

static void itemAdd(uint32_t order, unsigned tie, int layer, unsigned sprite, enum How how, unsigned shadow) {
	items[itemCount++] = (struct Item) { .key = (uint64_t) order << 32 | tie, .layer = layer, .sprite = sprite, .how = (uint8_t) how, .shadow = (uint8_t) shadow };
}

static int byKey(const void* a, const void* b) {
	uint64_t const first = ((const struct Item*) a)->key, second = ((const struct Item*) b)->key;
	return (first < second) - (first > second);
}

static void layersAdd(const struct GxChips* c) {
	const uint8_t* const r = c->chooser->registers;
	uint8_t number[LAYERS] = { r[K055555_NUMBER_A], r[K055555_NUMBER_B], r[K055555_NUMBER_C], r[K055555_NUMBER_D], r[K055555_NUMBER_1], r[K055555_NUMBER_2] };
	uint8_t layer[LAYERS] = { 0, 1, 2, 3, FIRST, SECOND };
	number[2] = c->thirdBySecond ? (uint8_t) (r[K055555_NUMBER_B] + 0x20) : number[2];
	for (unsigned a = 0; a < LAYERS - 1; a++) {
		for (unsigned b = a + 1; b < LAYERS; b++) {
			if (number[a] <= number[b]) {
				uint8_t const n = number[a], l = layer[a];
				number[a] = number[b], number[b] = n, layer[a] = layer[b], layer[b] = l;
			}
		}
	}
	for (unsigned i = 0; i < LAYERS; i++) {
		if (layer[i] < MAPS || (layer[i] == FIRST && c->first) || (layer[i] == SECOND && c->second)) {
			itemAdd((uint32_t) number[i] << 24, LAYERS - i, layer[i], 0, SOLID, 0);
		}
	}
}

static void spritesAdd(const struct GxChips* c, struct GxSprite* seen, const bool on[SHADOWS]) {
	const uint16_t* const list = c->spritesWiring->list ? c->spritesWiring->list : c->sprites->ram;
	const uint8_t* const r = c->chooser->registers;
	unsigned const options = c->sprites->options[OPTIONS];
	uint32_t least = 0;
	if (c->shadowsAbove) {
		static uint8_t const numbers[MAPS] = { K055555_NUMBER_A, K055555_NUMBER_B, K055555_NUMBER_C, K055555_NUMBER_D };
		for (unsigned i = 0; i < MAPS; i++) {
			least = !(r[K055555_SHADOWS_ON] >> i & 1) && r[numbers[i]] > least ? r[numbers[i]] : least;
		}
	}
	for (unsigned i = 0; i < SPRITES; i++) {
		const uint16_t* const words = &list[i * WORDS];
		if (!(words[0] & 0x8000) || (c->fewer && arcMameLike && (words[6] & 0x3000 || words[6] == 0x0800))) {
			continue;
		}
		struct GxSprite* const s = &seen[i];
		*s = (struct GxSprite) { .code = words[1], .word = words[6] };
		c->sprite(s);
		unsigned const code = s->word >> 10 & 3, depth = c->flat ? 0 : options & BIG_IS_NEAR ? 0xFFu ^ (words[0] & 0xFF) : words[0] & 0xFFu;
		uint32_t const place = depth << 16 | i << 8;
		bool const allShadow = s->shadow || (code == 1 && !(c->sprites->registers[SETUP] & SHADOW_1_ON));
		if (allShadow) {
			// (One that the board makes a shadow has a darkness that MAME guesses.)
			unsigned const which = s->shadow ? SHADOWS : 0;
			if (s->shadow || (on[0] && !s->bare)) {
				uint32_t const number = s->shadow || options & OWN_NUMBER ? s->number : r[K055555_SHADOW_NUMBER];
				itemAdd((number < least ? least : number) << 24 | place | SHADOW_ALL << 4 | which, LAYERS + 1, -1, i, SHADOW_ALL, which);
			}
			continue;
		}
		enum How const how = (code ? SOLID_BUT_LAST : SOLID) | (s->mix ? MIXED : 0);
		itemAdd((uint32_t) s->number << 24 | place | (uint32_t) how << 4, LAYERS + 1, -1, i, how, 0);
		if (code && on[code - 1] && !s->bare) {
			uint32_t const number = options & OWN_NUMBER ? s->number : r[K055555_SHADOW_NUMBER + code - 1];
			itemAdd((number < least ? least : number) << 24 | place | SHADOW_LAST << 4 | (code - 1), LAYERS + 1, -1, i, SHADOW_LAST, code - 1);
		}
	}
}

// --- All of it ---

static void shadowsFind(struct GxMix* m, const struct GxChips* c, struct K054338Shadow shadows[SHADOWS + 1], bool on[SHADOWS]) {
	for (unsigned i = 0; i < SHADOWS; i++) {
		shadows[i] = k054338Shadow(c->mixer, i + 1);
		on[i] = false;
		for (unsigned part = 0; part < 3; part++) {  // (MAME looks at the values that it had in the picture before.)
			int const adds = arcMameLike ? m->shadows[3 * i + part] : shadows[i].add[part], least = arcMameLike ? THRESHOLD : 0;
			on[i] = on[i] || adds > least || adds < -least;
			m->shadows[3 * i + part] = (int16_t) shadows[i].add[part];
		}
	}
	shadows[SHADOWS] = (struct K054338Shadow) { .add = { BLACKER, BLACKER, BLACKER } };
	for (unsigned i = 0; i < SHADOWS && c->always; i++) {
		shadows[i] = shadows[SHADOWS];
	}
}

// The color behind everything: the 054338's, or from the colors, where the 055555 says: one for all, for each line, or for each column
static void behindAll(const struct GxMix* m, const struct GxChips* c, const struct KonamiPicture* p, const uint32_t* colors) {
	enum { RUNS = 2, ACROSS = 1, BLOCK = 512 };
	const uint8_t* const r = c->chooser->registers;
	uint32_t const one = k054338Behind(c->mixer);
	unsigned const way = r[K055555_BEHIND_COLORS + 1];
	uint32_t* to = arcPicture + (size_t) p->from * (size_t) p->width;
	const uint32_t* const from = c->runs && arcMameLike ? brightColors(c, colors, m->bright) : colors;
	for (int y = p->from; y < p->to; y++) {
		for (int x = 0; x < p->width; x++) {
			unsigned const n = !(way & RUNS) ? 0 : way & ACROSS ? c->runsLeft + (unsigned) x : c->runsTop + (unsigned) y;
			*to++ = c->runs ? from[(r[K055555_BEHIND_COLORS] * BLOCK + n) & (c->colors - 1)] : one;
		}
	}
}

void gxMix(struct GxMix* m, const struct GxChips* c, const struct KonamiPicture* p, const uint32_t* colors) {
	static struct GxSprite seen[SPRITES];
	const uint8_t* const r = c->chooser->registers;
	size_t const first = (size_t) p->from * (size_t) p->width, count = (size_t) (p->to - p->from) * (size_t) p->width;
	tableCount = 0;
	behindAll(m, c, p, colors);
	if (!r[K055555_SOURCES] || (!c->always && !(c->mixer->registers[K054338_CONTROL] & K054338_ON)) || first + count > sizeof(deep)) {
		return;
	}
	memset(deep + first, 0xFF, count), memset(fell + first, 0xFF, count), memset(fellFrom + first, 0xFF, count);
	struct K054338Shadow shadows[SHADOWS + 1];
	bool on[SHADOWS];
	shadowsFind(m, c, shadows, on);
	itemCount = 0;
	layersAdd(c);
	if (r[K055555_SOURCES] & K055555_SPRITES) {
		spritesAdd(c, seen, on);
	}
	qsort(items, itemCount, sizeof(items[0]), byKey);

	// The sprites and SUB1 have two bits each in a register of their own. (viostorm's program darkens them so together with the maps. In MAME they
	// are as bright as the map that was drawn last, maybe in the picture before.)
	unsigned const asked = m->kind, others = r[K055555_OTHER_BRIGHT] & r[K055555_OTHER_BRIGHT_ALWAYS];
	const uint32_t* forSprites = brightColors(c, colors, arcMameLike ? m->bright : brightOf(c, others & 3));
	const uint32_t* forFirst = brightColors(c, colors, arcMameLike ? m->bright : brightOf(c, others >> 2 & 3));
	const uint32_t* forSecond = brightColors(c, colors, arcMameLike ? m->bright : brightOf(c, others >> 4 & 3));
	for (unsigned i = 0; i < itemCount; i++) {
		const struct Item* const item = &items[i];
		if (item->layer < 0) {
			spriteDraw(c, p, forSprites, item, &seen[item->sprite], shadows);
		} else if (item->layer == SECOND) {
			if (r[K055555_SOURCES] & K055555_SOURCE_2) {
				extraDraw(c, p, forSecond, SECOND);
			}
		} else if (item->layer == FIRST) {
			if (c->either ? r[K055555_SOURCES] & (K055555_SOURCE_1 | K055555_SOURCE_2) : c->always || r[K055555_SOURCES] & K055555_SOURCE_1) {
				extraDraw(c, p, forFirst, FIRST);
			}
		} else if (r[K055555_SOURCES] >> item->layer & 1) {
			m->bright = (uint8_t) brightOf(c, r[K055555_BRIGHT] >> 2 * item->layer & 3);
			const uint32_t* const shown = brightColors(c, colors, m->bright);
			forSprites = arcMameLike ? shown : forSprites, forFirst = arcMameLike ? shown : forFirst, forSecond = arcMameLike ? shown : forSecond;
			mapDraw(m, c, p, shown, (unsigned) item->layer, asked);
		}
	}
}
