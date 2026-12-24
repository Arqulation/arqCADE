/* Copyright (c) Nicola Salmoria, Robert Hildinger
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/galaga_v.cpp, bosco.cpp, xevious.cpp, digdug.cpp and starfield_05xx.cpp (BSD-3-Clause). */

// All four have 36 columns of 28 rows of characters, or two maps that scroll, and shapes of 16 by 16 dots. Two of them have stars behind: Namco's 05XX
// makes them of a shift register that runs with the beam, over 256 of a line's dots and 256 lines, and begins its cycle again one dot too soon.

#include "galagavideo.h"

#include <stdio.h>
#include <string.h>

enum { STAR_CYCLE = 65535, STAR_SEED = 0x7FFF, STAR_MASK = 0xFA14, STAR_IS = 0x7800, STAR_WIDTH = 256, STARS = 256, STAR_X = 16 };
enum { STAR_COLOR = 32, BLACK = 128, COLORS = 129, BLACK_CLEAR = 0x1F, SHAPE_CLEAR = 0x0F, BOSCO_SEEN = 224, BOSCO_TOP = 16 };

static struct GalagaVideo* v;
static enum GalagaKind kind;
static uint16_t dots[GALAGA_WIDTH * GALAGA_HEIGHT];
static struct ArcTiles chars, back, shapes, shots;
static uint16_t charPens[128][8], backPens[128][8], shapePens[128][8], shotPens[8];
static uint32_t colors[COLORS + 1];
static const uint8_t* land;          // digdug's maps
static struct { uint16_t at; uint8_t set, color; } stars[STARS];
static unsigned starCount;

static inline uint8_t ram(unsigned at) {
	return v->ram[at - GALAGA_FROM];
}

// --- Stars ---

static void starsMake(void) {
	uint16_t bits = STAR_SEED;
	starCount = 0;
	for (unsigned i = 0; i < STAR_CYCLE; i++) {
		if ((bits & STAR_MASK) == STAR_IS && starCount < STARS) {
			stars[starCount].at = (uint16_t) i, stars[starCount].set = (uint8_t) ((bits >> 9 & 2) | (bits >> 8 & 1));
			stars[starCount++].color = (uint8_t) (~((bits >> 5 & 7) | (bits << 3 & 0x18) | (bits << 2 & 0x20)) & 0x3F);
		}
		bits = (uint16_t) (bits >> 1 | ((bits ^ bits >> 3 ^ bits >> 5 ^ bits >> 10) & 1) << 15);
	}
}

static void starsShow(struct ArcCanvas* c, int left, int limit, int turned) {
	if (!v->stars) {
		return;
	}
	unsigned const from = (unsigned) (v->star + STAR_CYCLE + v->skips) % STAR_CYCLE;
	for (unsigned i = 0; i < starCount; i++) {
		unsigned const after = (stars[i].at + STAR_CYCLE - from) % STAR_CYCLE;
		int const x = (int) (after % STAR_WIDTH) + left, y = (int) (after / STAR_WIDTH);
		if (y < GALAGA_HEIGHT && x < limit && (stars[i].set == v->setA || stars[i].set == v->setB) && x + turned >= c->left && x + turned < c->right) {
			c->dots[y * c->width + x + turned] = (uint16_t) (STAR_COLOR + stars[i].color);
		}
	}
	v->star = (uint16_t) ((from + STAR_WIDTH * GALAGA_HEIGHT + v->after) % STAR_CYCLE);
}

void galagaVideoBlankEnds(void) {
	static const int8_t across[8] = { 0, 1, 2, 3, -4, -3, -2, -1 };
	static const uint8_t before[8] = { 22, 23, 22, 23, 19, 20, 20, 22 }, behind[8] = { 10, 10, 12, 12, 9, 9, 10, 9 };  // lines
	if (kind != KIND_GALAGA && kind != KIND_BOSCO) {
		return;
	}
	bool const bosco = kind == KIND_BOSCO;
	unsigned const x = bosco ? v->control & 7 : v->latch & 7, y = bosco ? v->control >> 3 & 7 : 0;
	v->skips = (int16_t) (before[y] * STAR_WIDTH + across[x]), v->after = (uint16_t) (behind[y] * STAR_WIDTH);
	v->setA = v->latch >> (bosco ? 4 : 3) & 1, v->setB = (v->latch >> (bosco ? 5 : 4) & 1) | 2;
	v->stars = bosco ? !v->cleared : v->latch >> 5 & 1;
	v->star = v->stars ? v->star : 0;
}

// --- Maps ---

static unsigned place(unsigned column, unsigned row) {  // 28 columns of the map in the middle, and a line of 32 more on either side
	unsigned const r = row + 2, c = column - 2;
	return c & 0x20 ? r + (c & 0x1F) * 32 : r * 32 + c;
}

static struct ArcCell galagaCell(unsigned column, unsigned row) {
	unsigned const at = 0x8000 + place(column, row);
	return (struct ArcCell) { (ram(at) & 0x7F) | (v->flipped ? 0x80 : 0) | (unsigned) v->bank << 8, charPens[ram(at + 0x400) & 0x3F], v->flipped, false };
}

static struct ArcCell digdugText(unsigned column, unsigned row) {
	uint8_t const code = ram(0x8000 + place(column, row));
	return (struct ArcCell) { (code & 0x7Fu) | (v->flipped ? 0x80 : 0), charPens[v->latch & 4 ? code & 15 : (code >> 4 & 14) | (code >> 3 & 2)], v->flipped, false };
}

static struct ArcCell digdugLand(unsigned column, unsigned row) {
	uint8_t const code = land[place(column, row) | (v->latch & 3u) << 10];
	return (struct ArcCell) { code, backPens[(v->latch & 8 ? 15 : code >> 4) | (v->latch & 0x30)], false, false };
}

static struct ArcCell boscoCell(unsigned at) {
	uint8_t const look = ram(at + 0x800);
	return (struct ArcCell) { ram(at), charPens[look & 0x3F], !(look >> 6 & 1), look >> 7 & 1 };
}

static struct ArcCell boscoSpace(unsigned column, unsigned row) {
	return boscoCell(0x8400 + row * 32 + column);
}

static struct ArcCell boscoRadar(unsigned column, unsigned row) {
	return boscoCell(0x8000 + row * 32 + column);
}

static struct ArcCell xeviousText(unsigned column, unsigned row) {
	unsigned const at = row * 64 + column;
	uint8_t const look = ram(0xB000 + at);
	return (struct ArcCell) { ram(0xC000 + at) | (v->flipped ? 0x100u : 0), charPens[(look & 3) << 4 | (look >> 2 & 15)], (look >> 6 & 1) != v->flipped, look >> 7 & 1 };
}

static struct ArcCell xeviousLand(unsigned column, unsigned row) {
	unsigned const at = row * 64 + column;
	uint8_t const code = ram(0xC800 + at), look = ram(0xB800 + at);
	return (struct ArcCell) { code | (look & 1u) << 8, backPens[(look >> 2 & 15) | (code >> 3 & 16) | (look & 3) << 5], look >> 6 & 1, look >> 7 & 1 };
}

// --- Shapes ---

static void galagaShapes(struct ArcCanvas* c) {
	for (unsigned at = 0x380; at < 0x400; at += 2) {
		uint8_t const code = ram(0x8800 + at), how = ram(0x9800 + at);
		bool const flipX = (how & 1) != v->flipped, flipY = (how >> 1 & 1) != v->flipped;
		unsigned const wide = how >> 2 & 1, tall = how >> 3 & 1;
		int const x = ram(0x9001 + at) - 40 + 256 * (ram(0x9801 + at) & 3), y = ((257 - ram(0x9000 + at) - 16 * (int) tall) & 255) - 32;
		for (unsigned k = 0; k <= tall * 2 + wide; k++) {
			unsigned const across = k & 1, down = k >> 1;
			if (across <= wide && down <= tall) {
				arcDraw(c, &shapes, (code & 0x7F) + ((down ^ (tall & flipY)) << 1 | (across ^ (wide & flipX))), shapePens[ram(0x8801 + at) & 0x3F], flipX, flipY,
					x + 16 * (int) across, y + 16 * (int) down);
			}
		}
	}
}

static void digdugShapes(struct ArcCanvas* c) {
	c->left = 16, c->right = 272;
	for (unsigned at = 0x380; at < 0x400; at += 2) {
		uint8_t const code = ram(0x8800 + at), how = ram(0x9800 + at);
		bool const flipX = (how & 1) != v->flipped, flipY = (how >> 1 & 1) != v->flipped;
		unsigned const big = code >> 7, tile = big ? (code & 0xC0) | (code << 2 & 0xFC) : code;
		int const x = ram(0x9001 + at) - 39, y = ((257 - ram(0x9000 + at) - 16 * (int) big) & 255) - 32;
		for (unsigned k = 0; k <= big * 3; k++) {
			unsigned const across = k & 1, down = k >> 1, part = tile + ((down ^ (big & flipY)) << 1 | (across ^ (big & flipX)));
			for (int again = 0; again < 512; again += 256) {
				arcDraw(c, &shapes, part, shapePens[ram(0x8801 + at) & 0x3F], flipX, flipY, ((x + 16 * (int) across) & 255) + again, y + 16 * (int) down);
			}
		}
	}
	c->left = 0, c->right = c->width;
}

static void xeviousShapes(struct ArcCanvas* c) {
	for (unsigned at = 0x780; at < 0x800; at += 2) {
		uint8_t const look = ram(0xA001 + at), how = ram(0x9000 + at);
		if (look & 0x40) {
			continue;
		}
		const uint16_t* const pens = shapePens[look & 0x3F];
		bool const flipX = (how >> 2 & 1) != v->flipped, flipY = (how >> 3 & 1) != v->flipped, wide = how & 1, tall = how >> 1 & 1;
		unsigned const code = how & 0x80 ? (ram(0xA000 + at) & 0x3F) | 0x100 : ram(0xA000 + at);
		int const x = ram(0x8001 + at) - 40 + 256 * (ram(0x9001 + at) & 1), y = 223 - ram(0x8000 + at);
		if (!wide && !tall) {
			arcDraw(c, &shapes, code, pens, flipX, flipY, x, y);
			continue;
		}
		// Its parts: 0 and 1 side by side, 2 and 3 a row further down
		int const left[2] = { flipX ? x + 16 : x, flipX ? x : x + 16 };
		int const top[2] = { flipY ? y : y - 16, flipY ? y - 16 : y };
		unsigned const first = code & ~((wide ? 1u : 0) | (tall ? 2u : 0));
		if (tall) {
			for (int part = 3; part >= 0; part -= 2) {
				if (wide) {
					arcDraw(c, &shapes, first + (unsigned) part, pens, flipX, flipY, left[1], top[part >> 1]);
				}
			}
			arcDraw(c, &shapes, first + 2, pens, flipX, flipY, left[0], top[1]);
			arcDraw(c, &shapes, first, pens, flipX, flipY, left[0], top[0]);
		} else {
			arcDraw(c, &shapes, first, pens, flipX, flipY, left[0], top[1]);
			arcDraw(c, &shapes, first + 1, pens, flipX, flipY, left[1], top[1]);
		}
	}
}

static void boscoShapes(struct ArcCanvas* c) {
	for (unsigned at = 0x83D4; at < 0x83E0; at += 2) {
		uint8_t const code = ram(at);
		arcDraw(c, &shapes, code >> 2, shapePens[ram(at + 0x801) & 0x3F], code & 1, code >> 1 & 1, ram(at + 1) - 2 + (v->flipped ? 31 : 0),
			240 - ram(at + 0x800) - BOSCO_TOP);
	}
}

static void boscoShots(struct ArcCanvas* c) {
	for (unsigned i = 4; i < 16; i++) {
		int const x = ram(0x83F0 + i) + (v->radar[i] & 1 ? 0 : 256) - 2 - v->flipped, y = 251 - ram(0x8BF0 + i) + 2 * v->flipped;
		arcDraw(c, &shots, (v->radar[i] >> 1 & 7) ^ 7, shotPens, !v->flipped, !v->flipped, x, y - BOSCO_TOP);
	}
}

// --- All of it ---

static void boscoShow(struct ArcCanvas* c) {
	bool const turned = v->flipped;        // the radar is on the right, or turned round on the left
	int const spaceLeft = turned ? 64 : 0;
	c->left = spaceLeft, c->right = spaceLeft + BOSCO_SEEN;
	starsShow(c, 0, BOSCO_SEEN, turned ? 64 : 0);
	boscoShapes(c);
	// (Its maps are 256 lines high, of which the 224 from the 16th on are seen)
	arcMap(c, &chars, 32, 32, v->scroll[0], (v->scroll[2] + (unsigned) BOSCO_TOP) & 255, turned, turned, boscoSpace);
	c->left = turned ? 0 : BOSCO_SEEN, c->right = turned ? 64 : GALAGA_WIDTH;
	arcMap(c, &chars, 8, 32, 0, BOSCO_TOP, turned, turned, boscoRadar);
	c->left = 0, c->right = c->width;
	boscoShots(c);
	for (int y = 0; y < c->height; y++) {  // the radar is three dots nearer than it is drawn
		uint16_t* const line = c->dots + y * c->width;
		if (turned) {
			memmove(line + 3, line, 64 * sizeof(*line));
			line[0] = line[1] = line[2] = BLACK;
		} else {
			memmove(line + BOSCO_SEEN - 3, line + BOSCO_SEEN, 64 * sizeof(*line));
			line[GALAGA_WIDTH - 3] = line[GALAGA_WIDTH - 2] = line[GALAGA_WIDTH - 1] = BLACK;
		}
	}
}

void galagaVideoShow(void) {
	struct ArcCanvas c = { .dots = dots, .width = GALAGA_WIDTH, .height = GALAGA_HEIGHT };
	bool const turned = v->flipped;
	arcCanvasStart(&c, BLACK);
	switch (kind) {
	case KIND_GALAGA:
		starsShow(&c, STAR_X, STAR_X + STAR_WIDTH, 0);
		galagaShapes(&c);
		arcMap(&c, &chars, 36, 28, 0, 0, turned, turned, galagaCell);
		break;
	case KIND_BOSCO: boscoShow(&c); break;
	case KIND_XEVIOUS: {
		unsigned const x0 = turned ? (unsigned) (v->scroll[0] - 315) & 511 : (v->scroll[0] + 20u) & 511;
		unsigned const x1 = turned ? (unsigned) (v->scroll[1] - 320) & 511 : (v->scroll[1] + 32u) & 511;
		arcMap(&c, &back, 64, 32, x0, (v->scroll[2] + 16u) & 255, turned, turned, xeviousLand);
		xeviousShapes(&c);
		arcMap(&c, &chars, 64, 32, x1, (v->scroll[3] + (turned ? 10u : 18u)) & 255, turned, turned, xeviousText);
		break;
	}
	default:
		arcMap(&c, &back, 36, 28, 0, 0, turned, turned, digdugLand);
		arcMap(&c, &chars, 36, 28, 0, 0, turned, turned, digdugText);
		digdugShapes(&c);
		break;
	}
	arcCanvasShow(&c, 0, 0, colors);
}

// --- Colors ---

static void pensOf(uint16_t pens[][8], unsigned count, unsigned each, const uint8_t* prom, uint8_t add, uint16_t clear) {
	for (unsigned i = 0; i < count * each; i++) {
		uint16_t const color = (prom[i] & 15) | add;
		pens[i / each][i % each] = color == clear ? ARC_CLEAR : color;
	}
}

static void xeviousColors(const uint8_t* prom) {
	static const uint8_t parts[4] = { 0x0E, 0x1F, 0x43, 0x8F };
	for (unsigned i = 0; i < 128; i++) {
		uint32_t rgb = 0;
		for (unsigned k = 0; k < 3; k++) {
			unsigned level = 0;
			for (unsigned bit = 0; bit < 4; bit++) {
				level += prom[k * 256 + i] >> bit & 1 ? parts[bit] : 0;
			}
			rgb = rgb << 8 | level;
		}
		colors[i] = rgb;
	}
	colors[BLACK] = 0;
	for (unsigned i = 0; i < 512; i++) {
		uint8_t const land_ = (uint8_t) ((prom[0x300 + i] & 15) | prom[0x500 + i] << 4), shape = (uint8_t) ((prom[0x700 + i] & 15) | prom[0x900 + i] << 4);
		backPens[i >> 2][i & 3] = land_ > BLACK ? BLACK : land_;
		shapePens[i >> 3][i & 7] = shape & 0x80 ? shape & 0x7F : ARC_CLEAR;
	}
	for (unsigned i = 0; i < 64; i++) {
		charPens[i][0] = ARC_CLEAR, charPens[i][1] = (uint16_t) i;
	}
}

void galagaVideoColors(void) {
	const uint8_t* const prom = arcMemory("proms")->data;
	if (kind == KIND_XEVIOUS) {
		xeviousColors(prom);
		return;
	}
	struct ArcWire const wires[2] = { { 3, { 1000, 470, 220 }, 0, 0 }, { 2, { 470, 220 }, 0, 0 } };
	struct ArcWire const starWires[2] = { { 2, { 470, 220 }, 1000, 0 }, { 2, { 470, 220 }, 0, 0 } };
	uint8_t levels[2][256], starLevels[2][256];
	arcWires(wires, 2, levels), arcWires(starWires, 2, starLevels);
	for (unsigned i = 0; i < 32; i++) {
		colors[i] = (uint32_t) levels[0][prom[i] & 7] << 16 | (uint32_t) levels[0][prom[i] >> 3 & 7] << 8 | levels[1][prom[i] >> 6];
	}
	for (unsigned i = 0; i < 64; i++) {
		colors[STAR_COLOR + i] = (uint32_t) starLevels[0][i & 3] << 16 | (uint32_t) starLevels[0][i >> 2 & 3] << 8 | starLevels[1][i >> 4];
	}
	colors[BLACK] = 0;
	if (kind == KIND_DIGDUG) {
		for (unsigned i = 0; i < 16; i++) {
			charPens[i][0] = ARC_CLEAR, charPens[i][1] = (uint16_t) i;
		}
		pensOf(shapePens, 64, 4, prom + 0x20, 0x10, BLACK_CLEAR);
		pensOf(backPens, 64, 4, prom + 0x120, 0, ARC_CLEAR);
		return;
	}
	pensOf(charPens, 64, 4, prom + 0x20, 0x10, BLACK_CLEAR);
	pensOf(shapePens, 64, 4, prom + (kind == KIND_BOSCO ? 0x20 : 0x120), 0, SHAPE_CLEAR);
	for (unsigned i = 0; i < 8; i++) {
		shotPens[i] = i < 4 ? (uint16_t) (31 - i) : ARC_CLEAR;
	}
	if (kind == KIND_BOSCO && arcMameLike) {   // (MAME draws the stars with the pens four before theirs, the first of which are the shots')
		uint32_t moved[64];
		for (unsigned i = 0; i < 64; i++) {
			moved[i] = i < 4 ? colors[31 - i] : colors[STAR_COLOR + i - 4];
		}
		memcpy(colors + STAR_COLOR, moved, sizeof(moved));
	}
}

// --- Loading ---

static struct ArcLayout layoutOf(unsigned side, unsigned planes, uint32_t bytes) {
	struct ArcLayout l = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = (uint8_t) planes, .step = side * side * 2 };
	l.count = bytes * 8 / l.step;
	for (unsigned i = 0; i < side; i++) {
		l.y[i] = 8 * (i & 7) + (i & 8 ? 32 * 8 : 0);
	}
	l.plane[0] = 0, l.plane[1] = 4;
	return l;
}

static bool tilesOf(struct ArcTiles* t, const char* tag, struct ArcLayout l) {
	return arcTilesLoad(t, arcMemory(tag), &l);
}

static uint32_t sizeOf(const char* tag) {
	const struct ArcMemory* const m = arcMemory(tag);
	return m ? m->size : 0;
}

bool galagaVideoLoad(enum GalagaKind is, struct GalagaVideo* state, char* problem, size_t size) {
	const struct ArcMemory* const prom = arcMemory("proms");
	kind = is, v = state;
	// Characters of four dots a byte: the right half first
	struct ArcLayout four = layoutOf(8, 2, sizeOf(kind == KIND_DIGDUG ? "gfx3" : "gfx1"));
	for (unsigned i = 0; i < 8; i++) {
		four.x[i] = (i & 3) + (i & 4 ? 0 : 64);
	}
	struct ArcLayout one = { .width = 8, .height = 8, .planes = 1, .count = sizeOf("gfx1") / 8, .step = 64 };
	for (unsigned i = 0; i < 8; i++) {
		one.x[i] = kind == KIND_DIGDUG ? 7 - i : i, one.y[i] = 8 * i;
	}
	struct ArcLayout shape = layoutOf(16, 2, sizeOf(kind == KIND_XEVIOUS ? "gfx3" : "gfx2"));
	static const uint8_t quarters[2][4] = { { 0, 8, 16, 24 }, { 8, 16, 24, 0 } };
	for (unsigned i = 0; i < 16; i++) {
		shape.x[i] = 8u * quarters[kind == KIND_BOSCO][i >> 2] + (i & 3);
	}
	if (kind == KIND_XEVIOUS) {
		uint32_t const half = sizeOf("gfx3") / 2 * 8;
		shape.planes = 3, shape.count /= 2;
		shape.plane[0] = half + 4, shape.plane[1] = 0, shape.plane[2] = 4;
	}
	bool fine = prom && prom->size >= (kind == KIND_XEVIOUS ? 0xB00 : kind == KIND_BOSCO ? 0x120 : 0x220);
	fine = fine && tilesOf(&chars, "gfx1", kind == KIND_XEVIOUS || kind == KIND_DIGDUG ? one : four) && tilesOf(&shapes, kind == KIND_XEVIOUS ? "gfx3" : "gfx2", shape);
	if (kind == KIND_DIGDUG) {
		land = sizeOf("gfx4") >= 0x1000 ? arcMemory("gfx4")->data : NULL;
		fine = fine && land && tilesOf(&back, "gfx3", four);
	} else if (kind == KIND_XEVIOUS) {
		struct ArcLayout two = { .width = 8, .height = 8, .planes = 2, .count = sizeOf("gfx2") / 16, .step = 64 };
		two.plane[1] = sizeOf("gfx2") / 2 * 8;
		memcpy(two.x, one.x, sizeof(two.x)), memcpy(two.y, one.y, sizeof(two.y));
		fine = fine && tilesOf(&back, "gfx2", two);
	} else if (kind == KIND_BOSCO) {
		struct ArcLayout shot = { .width = 4, .height = 4, .planes = 3, .count = 8, .step = 128, .plane = { 5, 6, 7 }, .x = { 0, 8, 16, 24 }, .y = { 0, 32, 64, 96 } };
		fine = fine && tilesOf(&shots, "gfx3", shot);
	}
	if (!fine) {
		galagaVideoFree();
		snprintf(problem, size, "the ROMs with this set's picture (%s) aren't as its board has them", arcGame.set->name);
		return false;
	}
	starsMake();
	return true;
}

void galagaVideoFree(void) {
	arcTilesFree(&chars), arcTilesFree(&back), arcTilesFree(&shapes), arcTilesFree(&shots);
}

void galagaVideoReset(void) {
	v->star = v->after = 0, v->skips = 0, v->stars = v->setA = v->setB = 0;
}

void galagaVideoLoaded(void) {
	v->star %= STAR_CYCLE, v->after %= STAR_CYCLE;
	v->skips = v->skips < 0 ? 0 : v->skips;
	v->flipped &= 1, v->bank &= 1, v->stars &= 1, v->setA &= 3, v->setB &= 3, v->cleared &= 1;
}
