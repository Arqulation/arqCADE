/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Facts from Loic Petit's CPS2 Reverse Engineering Project (CC BY 4.0), and where that is silent from MAME
// (BSD-3-Clause; Paul Leaman, Aaron Giles and others). docs/cpsvideo.md says which is which.
#include "cpsvideo.h"

#include <stdbool.h>
#include <string.h>

// The CPS-A's registers, as word numbers
enum {
	A_OBJ, A_SCROLL1, A_SCROLL2, A_SCROLL3, A_ROWS, A_PALETTE,
	A_SCROLL1_X, A_SCROLL1_Y, A_SCROLL2_X, A_SCROLL2_Y, A_SCROLL3_X, A_SCROLL3_Y,
	A_STARS1_X, A_STARS1_Y, A_STARS2_X, A_STARS2_Y, A_ROWS_START, A_CONTROL,
};
enum { CONTROL_ROWS = 1, CONTROL_SCROLL1 = 2, CONTROL_SCROLL2 = 4, CONTROL_SCROLL3 = 8, CONTROL_FLIP = 0x8000 };

enum { CLEAR = 15 };           // the pen that shows what is below
enum { BACKDROP = 0xBFF };
enum { DOTS_LEFT = 64, PAD = 32 };

// A layer's dots: the color's number, with a tile's priority group above it
typedef uint16_t Dot;
#define DOT_GROUP 14
#define DOT_COLOR 0xFFF

// A word of the graphics RAM by its address on the 68000's bus. The CPS-A can read outside of it, but
// nothing that does so makes a picture.
static inline uint16_t word(const uint16_t* ram, uint32_t address) {
	address = (address - 0x900000) & 0xFFFFFF;
	return address < CPSVIDEO_RAM ? ram[address >> 1] : 0xFFFF;
}

static inline uint32_t base(uint16_t reg, uint16_t mask) {
	return (uint32_t) (reg & mask) << 8;
}

// The 8 ROM bytes at one of the CPS-A's addresses for a layer, or NULL where the PAL enables no ROM (the
// bus then reads as ones, which is clear)
static const uint8_t* fetch(const struct CpsVideoConfig* c, unsigned use, uint32_t address, const uint8_t* rom, size_t size) {
	uint32_t const unit = address >> 3;
	for (unsigned i = 0; i < CPSVIDEO_RANGES && c->range[i].uses; ++i) {
		if (!(c->range[i].uses & use) || unit < c->range[i].start || unit > c->range[i].end) {
			continue;
		}
		size_t at = 0;
		unsigned const bank = c->range[i].bank & 3;
		for (unsigned k = 0; k < bank; ++k) {
			at += c->bank[k];
		}
		if (!c->bank[bank]) {
			return NULL;
		}
		at = (at + (unit & (c->bank[bank] - 1))) * 64 + (address & 7) * 8;
		return at + 8 <= size ? rom + at : NULL;
	}
	return NULL;
}

// The same for many addresses of one layer: most are in the first range that has it, whose place is found once
struct Fetch {
	const struct CpsVideoConfig* config;
	const uint8_t* rom;
	size_t size, at;
	unsigned use;
	uint32_t start, length, mask;  // in units of 64 bytes; length 0 if there is no such range
};

static struct Fetch fetchFrom(const struct CpsVideoConfig* c, unsigned use, const uint8_t* rom, size_t size) {
	struct Fetch f = { .config = c, .rom = rom, .size = size, .use = use };
	for (unsigned i = 0; i < CPSVIDEO_RANGES && c->range[i].uses; ++i) {
		unsigned const bank = c->range[i].bank & 3;
		if (c->range[i].uses & use) {
			if (c->bank[bank] && c->range[i].end >= c->range[i].start) {
				f.start = c->range[i].start, f.length = (uint32_t) c->range[i].end - c->range[i].start + 1, f.mask = c->bank[bank] - 1;
				for (unsigned k = 0; k < bank; ++k) {
					f.at += c->bank[k];
				}
			}
			break;
		}
	}
	return f;
}

static inline const uint8_t* fetchAt(const struct Fetch* f, uint32_t address) {
	uint32_t const unit = address >> 3;
	if (unit - f->start >= f->length) {
		return fetch(f->config, f->use, address, f->rom, f->size);
	}
	size_t const at = (f->at + (unit & f->mask)) * 64 + (address & 7) * 8;
	return at + 8 <= f->size ? f->rom + at : NULL;
}

// Eight dots at once, in a vector that compilers make NEON's or SSE's
typedef Dot Dots __attribute__((vector_size(16)));

static inline Dots load(const Dot* at) {
	Dots d;
	memcpy(&d, at, sizeof(d));
	return d;
}

static inline void store(Dot* at, Dots d) {
	memcpy(at, &d, sizeof(d));
}

static inline bool any(Dots d) {
	uint64_t half[2];
	memcpy(half, &d, sizeof(half));
	return half[0] | half[1];
}

// The dots of over where they aren't clear, and of under where they are
static inline Dots merge(Dots under, Dots over) {
	Dots const clear = (Dots) ((over & 15) == CLEAR);
	return (under & clear) | (over & ~clear);
}

// Eight dots of a tile: a byte for each of the four planes, the leftmost dot in its highest bit
static inline Dots eight(const uint8_t* data, unsigned color, bool flip) {
	static const Dots places[2] = { { 128, 64, 32, 16, 8, 4, 2, 1 }, { 1, 2, 4, 8, 16, 32, 64, 128 } };
	Dots const none = { 0 }, at = places[flip];
	Dots d = none + (Dot) color;
	for (unsigned plane = 0; plane < 4; ++plane) {
		d |= (Dots) (((none + (Dot) data[plane]) & at) != 0) & (Dot) (1u << plane);
	}
	return d;
}

// One line of a tile layer. scale: tiles are 8 << scale dots.
static void tiles(const struct CpsVideo* v, unsigned line, unsigned scale, const uint16_t* ram, const uint8_t* rom, size_t size, Dot* out) {
	struct Fetch const from = fetchFrom(&v->config, CPSVIDEO_SCROLL1 << scale, rom, size);
	uint32_t const map = base(v->a[A_SCROLL1 + scale], 0xFFC0);
	unsigned x = v->a[A_SCROLL1_X + scale * 2] + (unsigned) v->config.moved[scale] + DOTS_LEFT;
	unsigned const y = v->a[A_SCROLL1_Y + scale * 2] + line;
	if (scale == 1 && v->a[A_CONTROL] & CONTROL_ROWS) {
		unsigned const row = (v->a[A_ROWS_START] + line) & 0x3FF;
		x += word(ram, base(v->a[A_ROWS], 0xFFF8) + row * 2) & 0x1FF;
	}
	unsigned const row = y >> (3 + scale) & 63;
	unsigned const inside = y & ((8u << scale) - 1);
	unsigned const parts = (1u << scale) - 1;
	unsigned const low = 5 - scale;  // how many of the row's bits are below the column's in an entry's address
	unsigned cell = x >> 3;
	Dot* to = out + PAD - (x & 7);
	const uint8_t* data = NULL;
	unsigned color = 0, last = ~0u;
	bool flip = false;
	uint32_t address = 0;
	for (unsigned i = 0; i <= CPSVIDEO_WIDTH / 8; ++i, ++cell, to += 8) {
		unsigned const column = cell >> scale & 63;
		unsigned part = cell & parts;
		if (column != last) {
			last = column;
			uint32_t const entry = map + (((row >> low) << (low + 6) | column << low | (row & ((1u << low) - 1))) << 2);
			unsigned const tile = word(ram, entry), attribute = word(ram, entry + 2);
			unsigned const down = attribute & 0x40 ? inside ^ ((8u << scale) - 1) : inside;
			flip = attribute & 0x20;
			color = (attribute >> 7 & 3) << DOT_GROUP | (scale + 1) << 9 | (attribute & 31) << 4;
			address = scale == 2 ? (tile & 0x3FFF) << 6 | down << 1 : tile << (3 + scale) | down;
			data = scale < 2 ? fetchAt(&from, address) : NULL;
		}
		// An 8x8 tile is in the half of the ROM's 16 dots that its column's place on the map says
		unsigned half = column & 1;
		if (scale) {
			part = flip ? part ^ parts : part;
			half = part & 1;
		}
		if (scale == 2) {
			data = fetchAt(&from, address | part >> 1);
		}
		store(to, data ? eight(data + half * 4, color, flip) : (Dots) { 0 } + (Dot) (color | CLEAR));
	}
}

// The sprites' line of their frame buffer. The first in the list is in front. raw: a tile's number is its place in the ROM.
static inline void sprites(const struct CpsVideo* v, const struct CpsVideoBlock* list, unsigned count, bool raw, unsigned line, const uint8_t* rom,
	size_t size, Dot* out) {
	for (unsigned i = 0; i < PAD + CPSVIDEO_WIDTH + PAD; ++i) {
		out[i] = CLEAR;
	}
	for (unsigned n = 0; n < count; ++n) {
		const struct CpsVideoBlock* b = &list[n];
		unsigned const down = (line - b->y) & 0x1FF;
		// Where it starts on the screen: 15 dots to the left of it count as its last ones
		unsigned const x = (b->x - (DOTS_LEFT - 15u)) & 0x1FF;
		if (down > 15 || x >= CPSVIDEO_WIDTH + 15) {
			continue;
		}
		uint32_t const address = (uint32_t) b->tile << 4 | (b->flip & 2 ? down ^ 15 : down);
		size_t const at = (size_t) address * 8;
		const uint8_t* data = !raw ? fetch(&v->config, CPSVIDEO_OBJ, address, rom, size) : at + 8 <= size ? rom + at : NULL;
		if (!data) {
			continue;
		}
		bool const flip = b->flip & 1;
		Dot* to = out + PAD - 15 + x;
		store(to, merge(eight(data + (flip ? 4 : 0), b->color << 4, flip), load(to)));
		store(to + 8, merge(eight(data + (flip ? 0 : 4), b->color << 4, flip), load(to + 8)));
	}
}

// A star field is 16 stars by 512 lines, a star for every 32 dots, each a byte: its place in the 32 dots and
// three bits of its color.
static void stars(const struct CpsVideo* v, unsigned line, unsigned field, const uint8_t* rom, size_t size, Dot* out) {
	unsigned const x = v->a[A_STARS1_X + field * 2], y = (v->a[A_STARS1_Y + field * 2] + line) & 0x1FF;
	for (unsigned column = 0; column < 16; ++column) {
		uint32_t const address = (y & 0x100) << 4 | column << 8 | (y & 0xFF);
		const uint8_t* data = fetch(&v->config, CPSVIDEO_STARS, address, rom, size);
		unsigned const star = data ? data[field * 4] : 0xFF;
		unsigned const at = (column * 32 + (star & 31) - x - DOTS_LEFT) & 0x1FF;
		if ((star & 31) != 15 && at < CPSVIDEO_WIDTH) {
			out[PAD + at] = (Dot) (0x800 | field << 9 | (star & 0xE0) >> 1 | (star & 0x80 ? v->star15 : v->star16));
		}
	}
}

static void show(const struct CpsVideo* v, const Dot* sum, bool turned, uint32_t* out) {
	if (turned || v->config.likeMame) {
		for (unsigned i = 0; i < CPSVIDEO_WIDTH; ++i) {
			unsigned const color = sum[i] & DOT_COLOR;
			out[turned ? CPSVIDEO_WIDTH - 1 - i : i] = v->config.likeMame ? color : v->color[color];
		}
		return;
	}
	for (unsigned i = 0; i < CPSVIDEO_WIDTH; ++i) {
		out[i] = v->color[sum[i] & DOT_COLOR];
	}
}

static uint16_t regB(const struct CpsVideo* v, uint8_t offset) {
	return offset < 64 ? v->b[offset >> 1] : 0;
}

static inline __attribute__((always_inline)) void drawLine(const struct CpsVideo* v, const struct CpsVideoBlock* list, unsigned count, bool raw,
	unsigned line, const uint16_t* ram, const uint8_t* rom, size_t romSize, uint32_t* out) {
	Dot sum[PAD + CPSVIDEO_WIDTH + PAD], lines[2][PAD + CPSVIDEO_WIDTH + PAD];
	bool const turned = v->a[A_CONTROL] & CONTROL_FLIP;
	line = turned ? 255 - line : line;
	uint16_t const layers = regB(v, v->config.layers);
	for (unsigned i = 0; i < CPSVIDEO_WIDTH; ++i) {
		sum[PAD + i] = BACKDROP;
	}
	for (unsigned field = 2; field--;) {  // the second field is the furthest back
		if (layers & v->config.enable[3 + field]) {
			stars(v, line, field, rom, romSize, sum);
		}
	}

	const Dot* below = NULL;  // the tile layer right below the one being added, if it is on
	for (unsigned place = 0; place < 4; ++place) {  // from the back
		unsigned const layer = layers >> (6 + place * 2) & 3;
		Dot* dots = lines[place & 1];
		if (layer) {
			bool on = layers & v->config.enable[layer - 1];
			on = on && (layer == 1 || v->a[A_CONTROL] & (CONTROL_ROWS << layer));
			if (!on) {
				below = NULL;
				continue;
			}
			tiles(v, line, layer - 1, ram, rom, romSize, dots);
			for (unsigned i = PAD; i < PAD + CPSVIDEO_WIDTH; i += 8) {
				store(sum + i, merge(load(sum + i), load(dots + i)));
			}
			below = dots;
			continue;
		}
		sprites(v, list, count, raw, line, rom, romSize, dots);
		uint16_t over[4];
		unsigned any = 0;
		for (unsigned i = 0; i < 4; ++i) {
			over[i] = regB(v, v->config.priority[i]);
			any |= over[i];
		}
		for (unsigned i = PAD; below && any && i < PAD + CPSVIDEO_WIDTH; ++i) {
			// A dot of the layer below that is over the sprites
			dots[i] = over[below[i] >> DOT_GROUP] >> (below[i] & 15) & 1 ? CLEAR : dots[i];
		}
		for (unsigned i = PAD; i < PAD + CPSVIDEO_WIDTH; i += 8) {
			store(sum + i, merge(load(sum + i), load(dots + i)));
		}
		below = NULL;
	}
	show(v, sum + PAD, turned, out);
}

void cpsVideoLine(const struct CpsVideo* v, unsigned line, const uint16_t* ram, const uint8_t* rom, size_t romSize, uint32_t* out) {
	drawLine(v, v->block, v->blocks, false, line, ram, rom, romSize, out);
}

// --- Other makers' boards ---

void cpsCopyLine(const struct CpsVideo* v, const struct CpsVideoBlock* list, unsigned count, unsigned line, const uint16_t* ram, const uint8_t* rom,
	size_t romSize, uint32_t* out) {
	drawLine(v, list, count, true, line, ram, rom, romSize, out);
}

// --- The CPS2 ---

void cps2SpritesTake(struct Cps2Sprites* s, const uint16_t* ram, uint16_t priority, bool large) {
	unsigned count = 0;
	while (count < CPS2_OBJECTS && ram[count * 4 + 1] < 0x8000 && ram[count * 4 + 3] < 0xFF00) {
		++count;  // up to the end of the list
	}
	s->count = (uint16_t) count;
	s->priority = priority;
	for (unsigned i = 0; i < count; ++i) {
		const uint16_t* const from = ram + (count - 1 - i) * 4;  // the last in the list is in front
		s->sprite[i] = (struct Cps2Sprite) { from[0], from[1], from[2] | (uint32_t) (from[1] & 0x6000) << 3 | (large ? (uint32_t) (from[1] & 0x1000) << 6 : 0), from[3], 0 };
	}
}

// The line of all the sprites together, each dot with its sprite's priority where a tile's group is.
enum { SPRITE_PRIORITY = 12 };
static bool sprites2(const struct Cps2Sprites* s, unsigned line, const uint8_t* rom, uint32_t tiles, Dot* out) {
	bool any = false;
	for (unsigned i = 0; i < PAD + CPSVIDEO_WIDTH + PAD; ++i) {
		out[i] = CLEAR;
	}
	for (unsigned n = s->count; n--;) {  // from the back
		const struct Cps2Sprite* const b = &s->sprite[n];
		unsigned const attribute = b->attribute, high = (attribute >> 12) + 1, wide = (attribute >> 8 & 15) + 1;
		// (With bit 7 set the place doesn't move with the offsets.)
		unsigned const y = attribute & 0x80 ? b->y + 16u : b->y + 16u - s->moveY;
		unsigned down = (line - y) & 0x3FF;
		if (down >= high * 16) {
			continue;
		}
		unsigned const x = (attribute & 0x80 ? b->x + 64u : b->x + 64u - s->moveX) - (DOTS_LEFT - 15u);
		down = attribute & 0x40 ? high * 16 - 1 - down : down;
		bool const flip = attribute & 0x20;
		Dot const color = (Dot) ((b->x >> 13) << SPRITE_PRIORITY | (attribute & 31) << 4);
		uint32_t const row = b->tile + (down & 0xF0);
		for (unsigned i = 0; i < wide; ++i) {
			unsigned const at = (x + i * 16) & 0x3FF;
			if (at >= CPSVIDEO_WIDTH + 15) {
				continue;
			}
			unsigned const right = flip ? wide - 1 - i : i;
			uint32_t const tile = (row & ~15u) | ((row + right) & 15);
			const uint8_t* const data = rom + (size_t) (tile < tiles ? tile : tile % tiles) * 128 + (down & 15) * 8;
			Dot* const to = out + PAD - 15 + at;
			store(to, merge(load(to), eight(data + (flip ? 4 : 0), color, flip)));
			store(to + 8, merge(load(to + 8), eight(data + (flip ? 0 : 4), color, flip)));
			any = true;
		}
	}
	return any;
}

void cps2VideoLine(const struct CpsVideo* v, const struct Cps2Sprites* s, unsigned line, const uint16_t* ram, const uint8_t* rom, size_t romSize,
	uint32_t* out) {
	Dot sum[PAD + CPSVIDEO_WIDTH + PAD], dots[PAD + CPSVIDEO_WIDTH + PAD], shown[PAD + CPSVIDEO_WIDTH + PAD];
	bool const turned = v->a[A_CONTROL] & CONTROL_FLIP;
	line = turned ? 255 - line : line;
	uint16_t const layers = regB(v, v->config.layers);
	for (unsigned i = 0; i < CPSVIDEO_WIDTH; ++i) {
		sum[PAD + i] = BACKDROP;
	}
	memset(shown, 0, sizeof(shown));
	// The layers from the back. The CPS-A's own sprites' place among them, 0, is passed over: those after it move up.
	unsigned order[4], rank[4];
	for (unsigned place = 0; place < 4; ++place) {
		order[place] = layers >> (6 + place * 2) & 3;
		rank[place] = s->priority >> (4 * order[place]) & 15;
	}
	for (unsigned n = 0; n < 3; ++n) {
		if (!order[n]) {
			order[n] = order[n + 1], rank[n] = rank[n + 1];
			order[n + 1] = 0;
		}
	}
	for (unsigned n = 0; n < 3; ++n) {
		unsigned const layer = order[n];
		if (!layer || !(layers & v->config.enable[layer - 1]) || (layer > 1 && !(v->a[A_CONTROL] & (CONTROL_ROWS << layer)))) {
			continue;
		}
		tiles(v, line, layer - 1, ram, rom, romSize, dots);
		for (unsigned i = PAD; i < PAD + CPSVIDEO_WIDTH; i += 8) {
			Dots const over = load(dots + i);
			store(sum + i, merge(load(sum + i), over));
			store(shown + i, load(shown + i) | (~(Dots) ((over & 15) == CLEAR) & (Dot) (1u << n)));
		}
	}
	if (sprites2(s, line, rom, (uint32_t) (romSize / 128), dots)) {
		// Which layers are clear at a dot makes one of eight cases. For each priority a sprite can have, a bit for each case
		// in which it isn't seen: a layer hides it by having at least its priority, but not where a layer over it that has
		// less shows too.
		uint8_t behind[8] = { 0xFF };
		unsigned back = 0xAA, middle = 0xCC;
		back &= rank[0] > rank[1] ? ~0x88u : ~0u;
		back &= rank[0] > rank[2] ? ~0xA0u : ~0u;
		middle &= rank[1] > rank[2] ? ~0xC0u : ~0u;
		for (unsigned p = 1; p < 8; ++p) {
			bool const all = p <= rank[0] && p <= rank[1] && p <= rank[2];
			behind[p] = (uint8_t) (all ? 0xFE : (p <= rank[0] ? back : 0) | (p <= rank[1] ? middle : 0) | (p <= rank[2] ? 0xF0 : 0));
		}
		for (unsigned i = PAD; i < PAD + CPSVIDEO_WIDTH; i += 8) {
			Dots const d = load(dots + i), there = ~(Dots) ((d & 15) == CLEAR);
			if (!any(there)) {
				continue;
			}
			Dot hidden[8];
			for (unsigned k = 0; k < 8; ++k) {
				hidden[k] = behind[dots[i + k] >> SPRITE_PRIORITY & 7] >> shown[i + k] & 1;
			}
			Dots const seen = there & (Dots) (load(hidden) == 0);
			store(sum + i, (d & 0x1FF & seen) | (load(sum + i) & ~seen));
		}
	}
	show(v, sum + PAD, turned, out);
}

// A color word: 4 bits each of brightness, red, green and blue. The DAC's level is about
// c * (1 + 2.2 * brightness / 15), and is 48 at its highest.
static uint32_t rgb(uint16_t w, bool likeMame) {
	if (likeMame) {
		unsigned const bright = 15 + 2 * (unsigned) (w >> 12);
		return (w >> 8 & 15) * 17 * bright / 45 << 16 | (w >> 4 & 15) * 17 * bright / 45 << 8 | (w & 15) * 17 * bright / 45;
	}
	unsigned const gain = 150 + 22 * (unsigned) (w >> 12);
	uint32_t result = 0;
	for (unsigned shift = 12; shift;) {
		shift -= 4;
		result = result << 8 | ((w >> shift & 15) * gain * 255 + 3600) / 7200;
	}
	return result;
}

void cpsCopyColors(struct CpsVideo* v, const uint16_t* words, bool plain, bool likeMame) {
	for (unsigned i = 0; i < CPSVIDEO_COLORS; ++i) {
		v->color[i] = rgb(plain ? words[i] | 0xF000 : words[i], likeMame);
	}
}

// The CPS-A reads the palette's section of the RAM from its start, while the CPS-B writes from the first page
// that its register enables. So the first page enabled gets the section's first page, whichever it is.
static unsigned paletteCopy(struct CpsVideo* v, const uint16_t* ram) {
	unsigned const pages = regB(v, v->config.palette) & 63, count = v->a[A_PALETTE] & 1 ? 1 : 6;
	uint32_t const from = base(v->a[A_PALETTE], 0xFFFC);
	unsigned first = 0;
	while (first < 6 && !(pages >> first & 1)) {
		++first;
	}
	for (unsigned k = 0; k < count && first + k < 6; ++k) {
		if (!(pages >> (first + k) & 1)) {
			continue;
		}
		for (unsigned i = 0; i < 0x200; ++i) {
			v->color[(first + k) * 0x200 + i] = rgb(word(ram, from + (k * 0x200 + i) * 2), v->config.likeMame);
		}
	}
	return count * 0x400;
}

static void spriteList(struct CpsVideo* v, const uint16_t* ram) {
	uint16_t const from = v->config.objects ? v->config.objects : v->a[A_OBJ];
	uint32_t const list = base(from, 0xFFC0);
	unsigned const step = from & 1 ? 64 : 8;
	unsigned count = 0;
	while (count < 256 && (v->config.endInY ? word(ram, list + count * step + 2) < 0x8000 : word(ram, list + count * step + 6) < 0xFF00)) {
		++count;  // up to the end of the list
	}
	v->blocks = 0;
	for (unsigned k = 0; k < count; ++k) {
		uint32_t const entry = list + (v->config.backToFront ? count - 1 - k : k) * step;
		unsigned const x = word(ram, entry), y = word(ram, entry + 2);
		unsigned const tile = word(ram, entry + 4), attribute = word(ram, entry + 6);
		unsigned const wide = (attribute >> 8 & 15) + 1, high = (attribute >> 12) + 1;
		for (unsigned j = 0; j < high; ++j) {
			for (unsigned i = 0; i < wide; ++i) {
				if (v->blocks == CPSVIDEO_SPRITES) {
					return;
				}
				unsigned const right = attribute & 0x20 ? wide - 1 - i : i, down = attribute & 0x40 ? high - 1 - j : j;
				// The two low digits each count by themselves, without a carry
				unsigned const tileX = (tile + right) & 15, tileY = ((tile >> 4) + down) & 15;
				struct CpsVideoBlock* b = &v->block[v->blocks++];
				b->x = (x + i * 16) & 0x1FF;
				b->y = (y + j * 16) & 0x1FF;
				b->tile = (uint16_t) ((tile & 0xFF00) | tileY << 4 | tileX);
				b->flip = attribute >> 5 & 3;
				b->color = attribute & 31;
				if (attribute & 0x80 && !v->config.noColorTable) {  // each block's color is in a table, the CB value's part of it
					uint32_t const table = (list ^ 0x4000) + ((attribute & 31) << 9);
					b->color = word(ram, table + (tileY << 5) + (tileX << 1)) & 31;
				}
			}
		}
	}
}

unsigned cpsVideoStep(struct CpsVideo* v, unsigned line, const uint16_t* ram) {
	unsigned taken = 0;
	uint16_t const control = v->a[A_CONTROL];
	if (line == CPSVIDEO_VBLANK) {
		// The chip reads a block a line through the frame before and draws it into a frame buffer that is
		// shown in the next one. Here the whole list is read as that next frame's blank starts.
		if (!v->config.noSprites) {
			spriteList(v, ram);
		}
		if (!(++v->frame & 15)) {
			v->frame = 0;
			v->star16 = (v->star16 + 1) & 15;
			v->star15 = v->star15 >= 14 ? 0 : v->star15 + 1;
		}
	}
	v->copy |= v->config.everyFrame && line == CPSVIDEO_VBLANK;
	if (v->copy && (line >= CPSVIDEO_VBLANK || line < CPSVIDEO_FIRST)) {
		v->copy = 0;
		taken += paletteCopy(v, ram);
	}
	if (line < 239 || line > 244) {
		taken += 5;
	}
	if (control & CONTROL_ROWS && line >= 15 && line < 240) {
		taken += 1;
	}
	if (control & CONTROL_SCROLL1 && line >= 8 && line < 248 && line % 8 == 1) {
		taken += 96;
	}
	if (control & CONTROL_SCROLL2 && line < 240 && line % 16 == 0) {
		taken += 96;
	}
	if (control & CONTROL_SCROLL3 && ((line < 240 && line % 32 == 0) || line == CPSVIDEO_LINES - 2)) {
		taken += 24;
	}
	return taken;
}

void cpsVideoWriteA(struct CpsVideo* v, unsigned offset, uint16_t data, uint16_t mask) {
	unsigned const reg = offset >> 1 & 31;
	v->a[reg] = (uint16_t) ((v->a[reg] & ~mask) | (data & mask));
	if (reg == A_PALETTE) {
		v->copy = 1;
	}
}

void cpsVideoAtOnce(struct CpsVideo* v, const uint16_t* ram) {
	if (v->copy) {
		v->copy = 0;
		paletteCopy(v, ram);
	}
}

void cpsVideoColored(const struct CpsVideo* v, uint32_t* picture) {
	for (unsigned i = 0; i < CPSVIDEO_WIDTH * CPSVIDEO_HEIGHT; i++) {
		picture[i] = v->color[picture[i]];
	}
}

void cpsVideoWriteB(struct CpsVideo* v, unsigned offset, uint16_t data, uint16_t mask) {
	unsigned const reg = offset >> 1 & 31;
	v->b[reg] = (uint16_t) ((v->b[reg] & ~mask) | (data & mask));
}

uint16_t cpsVideoReadB(const struct CpsVideo* v, unsigned offset) {
	const struct CpsVideoConfig* c = &v->config;
	offset &= 62;
	if (offset == c->id) {
		return c->idValue;
	}
	uint32_t const product = (uint32_t) regB(v, c->multX) * regB(v, c->multY);
	if (offset == c->multLow) {
		return (uint16_t) product;
	}
	return offset == c->multHigh ? (uint16_t) (product >> 16) : 0xFFFF;
}

void cpsVideoReset(struct CpsVideo* v, const struct CpsVideoConfig* config) {
	memset(v, 0, sizeof(*v));
	v->config = *config;
}

void cpsVideoLoaded(struct CpsVideo* v, const struct CpsVideoConfig* config) {
	v->config = *config;
	v->blocks = v->blocks > CPSVIDEO_SPRITES ? CPSVIDEO_SPRITES : v->blocks;
	for (unsigned i = 0; i < CPSVIDEO_SPRITES; ++i) {
		v->block[i].color &= 31;
	}
	v->copy &= 1;
	v->frame &= 15;
	v->star16 &= 15;
	v->star15 = v->star15 > 14 ? 0 : v->star15;
}
