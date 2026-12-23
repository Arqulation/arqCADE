/* Copyright (c) David Graves, Bryan McPhail, Brad Oliver, Andrew Prime, Brian Troha, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/taito_f2_v.cpp, slapshot_v.cpp, tc0280grd.cpp and tc0360pri.cpp (BSD-3-Clause). */

#include "f2video.h"

#include <string.h>

enum { HALF = 0x4000, SPRITES = 0x400, SPRITE_WORDS = 8 };
enum { CODE, SIZE, PLACE_X, PLACE_Y, LOOK, MARK };  // a sprite's words
enum { DRAWN = 0x80 };                             // in `over`: a sprite is there
struct Sprite {
	uint32_t code;
	int16_t x, y;
	uint8_t color, width, height, turnedX, turnedY;
};
static struct Sprite list[SPRITES];
static uint16_t picture[F2_HEIGHT][F2_WIDTH];
static uint8_t over[F2_HEIGHT][F2_WIDTH];

static int signed12(unsigned x) {
	return (int) ((x & 0xFFF) ^ 0x800) - 0x800;
}

void f2VideoPower(struct F2Video* v) {
	memset(v, 0, sizeof(*v));
	for (int i = 0; i < 8; i++) {
		v->bank[i] = v->bankNext[i] = 0x400 * i;
	}
	v->off = 1;
}

void f2VideoLoaded(struct F2Video* v) {
	v->half = v->half ? HALF : 0;
	v->scrollX = signed12((unsigned) v->scrollX), v->scrollY = signed12((unsigned) v->scrollY);
	v->tiles[0].bank &= 1, v->tiles[1].bank &= 1;
	for (int i = 0; i < 8; i++) {
		v->bank[i] &= 0x7FFFFFF, v->bankNext[i] &= 0x7FFFFFF;
	}
}

void f2BankWrite(struct F2Video* v, unsigned n, uint16_t data) {
	if (n >= 4 && n < 8) {
		v->bankNext[n] = data << 10;
	} else if (n >= 2 && n < 4) {
		v->bankNext[(n & 1) << 1] = data << 11;
		v->bankNext[((n & 1) << 1) + 1] = (data << 11) + 0x400;
	}
}

void f2BankPairsWrite(struct F2Video* v, uint16_t data) {
	v->bankNext[0] = 0, v->bankNext[1] = 0x400;
	for (unsigned i = 0; i < 3; i++) {
		v->bankNext[2 * i + 2] = ((data >> (4 * i) & 15) + 1) * 0x800;
		v->bankNext[2 * i + 3] = v->bankNext[2 * i + 2] + 0x400;
	}
}

// --- The sprites ---

static bool isMark(const uint16_t* s) {
	return s[PLACE_Y] & 0x8000;
}

static uint16_t halfAfter(const struct F2Rom* rom, const uint16_t* mark) {
	return mark[rom->marksInY ? PLACE_Y : MARK] & 1 ? HALF : 0;
}

// A program that uses only the first half is never left in the second.
static uint16_t halfFirst(const struct F2Video* v) {
	return v->half && (v->shown[HALF + PLACE_Y] | v->shown[HALF + MARK]) ? HALF : 0;
}

static void copyNow(struct F2Video* v) {
	if (v->copy) {
		memcpy(v->shown, v->sprite, sizeof(v->shown));
		v->copy = 0;
	}
}

void f2Blank(struct F2Video* v, const struct F2Rom* rom) {
	memcpy(v->bank, v->bankNext, sizeof(v->bank));
	copyNow(v);
	v->half = halfFirst(v);
	for (unsigned at = 0; at < HALF / 2; at += SPRITE_WORDS) {
		const uint16_t* const s = v->shown + at + v->half;
		if (isMark(s)) {
			v->off = s[MARK] >> 12 & 1;
			v->half = halfAfter(rom, s);
		} else if ((s[PLACE_X] & 0xF000) == 0xA000) {
			v->scrollX = signed12(s[PLACE_X]), v->scrollY = signed12(s[PLACE_Y]);
		}
	}
	if (rom->delay == F2_DELAY_NONE) {
		v->copy = 1;
		return;
	}
	// Programs write a sprite's words at different times: these come from the memory as it is, the others as it was a frame ago.
	static const uint8_t fresh[] = {
		[F2_DELAY_ALL] = 0xFF, [F2_DELAY_PLACES] = 0x11, [F2_DELAY_PLACES_NOT_SIZES] = 0x13, [F2_DELAY_TWO_WORDS] = 0xF3,
	};
	for (unsigned word = 0; word < SPRITE_WORDS; word++) {
		const uint16_t* const from = fresh[rom->delay] >> word & 1 ? v->sprite : v->delayed;
		for (unsigned i = word; i < 2 * HALF; i += SPRITE_WORDS) {
			v->shown[i] = from[i];
		}
	}
	memcpy(v->delayed, v->sprite, sizeof(v->delayed));
}

static uint32_t codeOf(const struct F2Video* v, const struct F2Rom* rom, unsigned at) {
	uint16_t const word = v->shown[at + CODE];
	unsigned const other = (at >= HALF ? at - HALF / 2 : at) / SPRITE_WORDS & 0x7FF;  // (the upper quarters have no words of their own there)
	switch (rom->codes) {
	case F2_CODES_SIX_BITS: return (word & 0x3FFu) | (v->extension[other] & 0x3Fu) << 10;
	case F2_CODES_UPPER: return (word & 0xFFu) | (v->extension[other] & 0xFF00u);
	case F2_CODES_LOWER: return (word & 0xFFu) | (v->extension[other] & 0xFFu) << 8;
	default: return (uint32_t) v->bank[word >> 10 & 7] + (word & 0x3FF);
	}
}

// Goes through the sprites as the chip does and leaves those that show in the list; how many
static unsigned gather(struct F2Video* v, const struct F2Rom* rom) {
	unsigned count = 0;
	bool large = false, off = v->off;
	int allX = v->scrollX, allY = v->scrollY, ownX = 0, ownY = 0, scrollX = 0, scrollY = 0;
	int x = 0, y = 0, startX = 0, startY = 0, nx = 0, ny = 0, largeX = 0, largeY = 0, sizeX = 0, sizeY = 0;
	uint8_t color = 0;
	int edge = v->turned ? -rom->edgeTurned : rom->edge;
	unsigned half = halfFirst(v);
	for (unsigned i = 0; i < SPRITES; i++) {
		unsigned const at = i * SPRITE_WORDS + half;
		const uint16_t* const s = v->shown + at;
		if (isMark(s)) {
			off = s[MARK] >> 12 & 1, v->turned = s[MARK] >> 13 & 1;
			edge = v->turned ? -rom->edgeTurned : rom->edge;
			half = halfAfter(rom, s);
			continue;
		}
		if ((s[PLACE_X] & 0xF000) == 0xA000) {
			allX = signed12(s[PLACE_X]), allY = signed12(s[PLACE_Y]);
		} else if ((s[PLACE_X] & 0xF000) == 0x5000) {
			ownX = signed12(s[PLACE_X]), ownY = signed12(s[PLACE_Y]);
		}
		if (off) {
			continue;
		}
		uint8_t const look = s[LOOK] >> 8;
		bool last = false;
		if (look & 8) {  // more of one sprite follow
			if (!large) {
				largeX = s[PLACE_X] & 0xFFF, largeY = s[PLACE_Y] & 0xFFF;
				nx = ny = 0;
				sizeX = 0xFF - (s[SIZE] & 0xFF), sizeY = 0xFF - (s[SIZE] >> 8);
				large = true;
			}
		} else {
			last = large;
		}
		if (!(look & 4)) {
			color = (uint8_t) s[LOOK];
		}
		if (!large || !(look & 0xF0)) {
			uint16_t const place = s[PLACE_X];
			bool const fixed = place & 0x8000, some = place & 0x4000;
			scrollX = (fixed ? 0 : some ? allX : allX + ownX) - edge - 0x60;
			scrollY = fixed ? 0 : some ? allY : allY + ownY;
			x = startX = place & 0xFFF;
			y = startY = s[PLACE_Y] & 0xFFF;
		} else {
			if (!(look & 0x10)) {
				y = startY;
			} else if (look & 0x20) {
				y += 16, ny++;
			}
			if (!(look & 0x40)) {
				x = startX;
			} else if (look & 0x80) {
				x += 16, nx++;
				ny = 0;
			}
		}
		int width, height;
		if (large) {
			width = height = 16;
			if (sizeX != 0xFF || sizeY != 0xFF) {
				int const wide = rom->older ? sizeX + 1 : sizeX, tall = rom->older ? sizeY + 1 : sizeY, up = rom->older ? 0 : 15;
				x = largeX + (nx * wide + up) / 16, y = largeY + (ny * tall + up) / 16;
				width = largeX + ((nx + 1) * wide + up) / 16 - x, height = largeY + ((ny + 1) * tall + up) / 16 - y;
			}
		} else {
			width = (0x100 - (s[SIZE] & 0xFF)) / 16, height = (0x100 - (s[SIZE] >> 8)) / 16;
		}
		large = large && !last;
		uint32_t const code = codeOf(v, rom, at);
		if (!code || !width || !height) {
			continue;
		}
		struct Sprite* const to = &list[count++];
		*to = (struct Sprite) {
			.code = code % rom->spriteCount, .x = (int16_t) signed12((unsigned) (x + scrollX)), .y = (int16_t) signed12((unsigned) (y + scrollY)),
			.color = color, .width = (uint8_t) width, .height = (uint8_t) height, .turnedX = look & 1, .turnedY = look >> 1 & 1,
		};
		if (v->turned) {
			to->x = (int16_t) (320 - to->x - width), to->y = (int16_t) (256 - to->y - height);
			to->turnedX ^= 1, to->turnedY ^= 1;
		}
	}
	return count;
}

static void spriteRow(const struct F2Rom* rom, uint32_t code, unsigned row, uint8_t dots[16]) {
	uint64_t low;
	memcpy(&low, rom->sprites + (size_t) code * 128 + row * 8, 8);
	uint32_t high = 0;
	if (rom->spritesHigh) {
		memcpy(&high, rom->spritesHigh + (size_t) code * 64 + row * 4, 4);
	}
	for (unsigned i = 0; i < 16; i++) {
		dots[i] = (uint8_t) ((low >> (4 * i) & 15) | (high >> (2 * i) & 3) << 4);
	}
}

// How sprites meet the layers: in front of those whose bits aren't in `behind`, by which of four a sprite is; or each dot by itself
// where the chip blends.
struct Meet {
	uint64_t behind[4];
	uint8_t layer[8], sprite[4];  // the priorities of what each bit of `over` stands for, and of the four kinds
	uint8_t blend;
	bool each;
};

static uint16_t mixed(const struct Meet* m, uint16_t under, uint8_t layers, uint16_t own, uint8_t mine) {
	uint8_t const its = layers & 0x1F ? m->layer[31 - __builtin_clz(layers & 0x1F)] : 0;
	if (m->blend == 0xC0 && mine + 1 == its) {
		return (own & 0xFFF0) | (under & 15);
	}
	if (m->blend == 0xC0 && mine == its + 1) {
		return under & 15 ? (under & 0xFFF0) | (own & 15) : own;
	}
	if (m->blend == 0x80 && mine + 1 == its) {
		return under & 0xFFEF;
	}
	if (m->blend == 0x80 && mine == its + 1) {
		return own & 0xFFEF;
	}
	return mine > its ? own : under;
}

static void drawSprites(struct F2Video* v, const struct F2Rom* rom, const struct Meet* m) {
	for (unsigned n = gather(v, rom); n--;) {  // from the front one to the back one: a dot is the first one's that covers it
		const struct Sprite* const s = &list[n];
		int const left = s->x < 0 ? 0 : s->x, right = s->x + s->width > F2_WIDTH ? F2_WIDTH : s->x + s->width;
		int const top = s->y < F2_TOP ? F2_TOP : s->y, bottom = s->y + s->height > F2_TOP + F2_HEIGHT ? F2_TOP + F2_HEIGHT : s->y + s->height;
		if (left >= right) {
			continue;
		}
		unsigned const stepX = (16u << 16) / s->width, stepY = (16u << 16) / s->height;
		uint16_t const color = (uint16_t) (rom->spritesHigh ? s->color >> 2 << 6 : s->color << 4);
		uint8_t const kind = s->color >> 6;
		for (int y = top; y < bottom; y++) {
			unsigned const down = (unsigned) (s->turnedY ? s->height - 1 - (y - s->y) : y - s->y);
			uint8_t dots[16];
			spriteRow(rom, s->code, down * stepY >> 16, dots);
			uint16_t* const line = picture[y - F2_TOP];
			uint8_t* const there = over[y - F2_TOP];
			for (int x = left; x < right; x++) {
				unsigned const along = (unsigned) (s->turnedX ? s->width - 1 - (x - s->x) : x - s->x);
				uint8_t const dot = dots[along * stepX >> 16];
				if (!dot || (there[x] & DRAWN)) {
					continue;
				}
				if (m->each) {
					line[x] = mixed(m, line[x], there[x], color | dot, m->sprite[kind]);
				} else if (!(m->behind[kind] >> (there[x] & 0x3F) & 1)) {
					line[x] = color | dot;
				}
				there[x] |= DRAWN;
			}
		}
	}
}

// --- The layers ---

static void tiles(struct F2Video* v, const struct F2Rom* rom, unsigned chip, unsigned layer, uint8_t bit) {
	for (int y = 0; y < F2_HEIGHT; y++) {
		tc0100Line(&v->tiles[chip], &rom->tiles[chip], layer, y + F2_TOP, F2_WIDTH, false, picture[y], over[y], bit);
	}
}

static void bigTiles(struct F2Video* v, const struct F2Rom* rom, unsigned layer, uint8_t bit) {
	for (int y = 0; y < F2_HEIGHT; y++) {
		tc0480Line(&v->big, &rom->big, layer, y + F2_TOP, F2_WIDTH, false, picture[y], over[y], bit);
	}
}

static uint32_t signed24(uint16_t high, uint16_t low) {
	uint32_t const x = (high & 0xFFu) << 16 | low;
	return x & 0x800000 ? x | 0xFF000000 : x;
}

static void turningLayer(struct F2Video* v, const struct F2Rom* rom, uint8_t bit) {
	const uint16_t* const c = v->turningControl;
	uint32_t const xx = (uint32_t) ((int16_t) c[2] * rom->turningScale), xy = (uint32_t) ((int16_t) c[6] * rom->turningScale);
	uint32_t const yx = (uint32_t) (int16_t) c[3], yy = (uint32_t) (int16_t) c[7];
	uint32_t const fromX = signed24(c[0], c[1]) - (uint32_t) rom->turningX * xx - (uint32_t) rom->turningY * yx;
	uint32_t const fromY = signed24(c[4], c[5]) - (uint32_t) rom->turningX * xy - (uint32_t) rom->turningY * yy;
	unsigned const colors = (v->priority[1] & 0x3Fu) << 2;
	for (int y = 0; y < F2_HEIGHT; y++) {
		uint32_t atX = fromX + (uint32_t) (y + F2_TOP) * yx, atY = fromY + (uint32_t) (y + F2_TOP) * yy;
		for (int x = 0; x < F2_WIDTH; x++, atX += xx, atY += xy) {
			unsigned const px = atX >> 12 & 511, py = atY >> 12 & 511;
			uint16_t const word = v->turning[(py >> 3) * 64 + (px >> 3)];
			uint8_t const pair = rom->turning[(word & 0x3FFFu) % rom->turningCount * 32 + (py & 7) * 4 + (px >> 1 & 3)];
			unsigned const dot = px & 1 ? pair & 15 : pair >> 4;
			if (dot) {
				picture[y][x] = (uint16_t) ((((word >> 14) + colors) & 0xFF) << 4 | dot);
				over[y][x] |= bit;
			}
		}
	}
}

// --- All of it ---

static void lower4(uint8_t x, uint8_t* low, uint8_t* high) {
	*low = x & 15, *high = x >> 4;
}

static void spritePriorities(const struct F2Video* v, struct Meet* m) {
	lower4(v->priority[6], &m->sprite[0], &m->sprite[1]);
	lower4(v->priority[7], &m->sprite[2], &m->sprite[3]);
	m->blend = v->priority[0] & 0xC0;
}

// Bit `n` of `over` stands for a layer of this priority: the sprites of a lower one are behind it.
static void layerAhead(struct Meet* m, unsigned n, uint8_t priority) {
	static const uint64_t with[6] = {
		0xAAAAAAAAAAAAAAAA, 0xCCCCCCCCCCCCCCCC, 0xF0F0F0F0F0F0F0F0, 0xFF00FF00FF00FF00, 0xFFFF0000FFFF0000, 0xFFFFFFFF00000000,
	};
	for (unsigned i = 0; i < 4; i++) {
		m->behind[i] |= m->sprite[i] < priority ? with[n] : 0;
	}
}

static void drawPriority(struct F2Video* v, const struct F2Rom* rom, struct Meet* m) {
	unsigned const back = tc0100Bottom(&v->tiles[0]);
	uint8_t text, spare;
	// (MAME's: the chip's two numbers for the backgrounds are by which background it is, not by which is in front.)
	lower4(v->priority[5], &m->layer[back], &m->layer[back ^ 1]);
	lower4(v->priority[4], &spare, &text);
	m->layer[2] = text;
	tiles(v, rom, 0, back, 1);
	tiles(v, rom, 0, back ^ 1, 2);
	tiles(v, rom, 0, TC0100_TEXT, 4);
}

static void drawTurning(struct F2Video* v, const struct F2Rom* rom, struct Meet* m) {
	unsigned const back = tc0100Bottom(&v->tiles[0]);
	uint8_t own[3], spare;
	lower4(v->priority[5], &own[back], &own[back ^ 1]);
	lower4(v->priority[4], &spare, &own[2]);
	unsigned const which = v->priority[1] >> 6;
	uint8_t const turning = v->priority[8 + which / 2] >> (4 * (which & 1)) & 15;
	unsigned const order[3] = { back, back ^ 1, 2 };
	unsigned n = 0;
	for (uint8_t i = 0; i < 16; i++) {
		if (turning == i) {
			turningLayer(v, rom, (uint8_t) (1 << n));
			m->layer[n++] = i;
		}
		for (unsigned k = 0; k < 3; k++) {
			if (own[order[k]] == i) {
				tiles(v, rom, 0, order[k], (uint8_t) (1 << n));
				m->layer[n++] = i;
			}
		}
	}
}

static void drawTwo(struct F2Video* v, const struct F2Rom* rom, struct Meet* m) {
	uint8_t own[2][3], spare;
	unsigned done[2] = { 0, 0 };
	unsigned const back[2] = { tc0100Bottom(&v->tiles[0]), tc0100Bottom(&v->tiles[1]) };
	for (unsigned chip = 0; chip < 2; chip++) {
		lower4(v->priority[5 + 4 * chip], &own[chip][back[chip]], &own[chip][back[chip] ^ 1]);
		lower4(v->priority[4 + 4 * chip], &spare, &own[chip][2]);
		for (unsigned i = 0; i < 3; i++) {
			layerAhead(m, 3 * chip + i, own[chip][i]);
		}
	}
	while (done[0] < 3 || done[1] < 3) {
		unsigned const chip = done[1] == 3 || (done[0] < 3 && own[0][done[0]] < own[1][done[1]]) ? 0 : 1;
		unsigned const i = done[chip]++;
		tiles(v, rom, chip, i == 2 ? TC0100_TEXT : back[chip] ^ i, (uint8_t) (1 << (3 * chip + i)));
	}
}

static void drawBig(struct F2Video* v, const struct F2Rom* rom, struct Meet* m) {
	uint16_t const order = tc0480Order(&v->big);
	uint8_t own[4], text[2];
	bool const front = rom->mix == F2_MIX_480_FRONT;
	lower4(v->priority[9], &text[0], &text[1]);
	if (m->each || front) {
		lower4(v->priority[4], &own[0], &own[1]);
		lower4(v->priority[5], &own[2], &own[3]);
		m->layer[4] = text[0];
	} else {
		lower4(v->priority[4], &own[3], &own[0]);
		lower4(v->priority[5], &own[1], &own[2]);
		layerAhead(m, 4, text[1]);
	}
	for (unsigned i = 0; i < 4; i++) {
		unsigned const layer = order >> (12 - 4 * i) & 3;
		m->layer[i] = own[layer];
		if (!m->each) {
			layerAhead(m, i, own[layer]);
		}
		bigTiles(v, rom, layer, (uint8_t) (1 << i));
	}
	if (!front) {
		bigTiles(v, rom, TC0480_TEXT, 16);
	}
}

static uint32_t five(unsigned x) {
	return (x & 31) << 3 | (x >> 2 & 7);
}

static void colors(const struct F2Video* v, const struct F2Rom* rom, uint32_t* to) {
	static uint32_t shown[F2_COLORS];
	for (unsigned i = 0; i < F2_COLORS; i++) {
		unsigned const c = v->color[i];
		switch (rom->format) {
		case F2_COLORS_444: shown[i] = ((c >> 12) << 16 | (c >> 8 & 15) << 8 | (c >> 4 & 15)) * 0x11; break;
		case F2_COLORS_555: shown[i] = five(c >> 10) << 16 | five(c >> 5) << 8 | five(c); break;
		case F2_COLORS_4441: shown[i] = five((c >> 11 & 30) | (c >> 3 & 1)) << 16 | five((c >> 7 & 30) | (c >> 2 & 1)) << 8 | five((c >> 3 & 30) | (c >> 1 & 1)); break;
		case F2_COLORS_888: shown[i] = (v->color[2 * i] & 0xFFu) << 16 | v->color[2 * i + 1]; break;
		case F2_COLORS_BGR: shown[i] = five(c) << 16 | five(c >> 5) << 8 | five(c >> 10); break;
		}
	}
	for (unsigned y = 0; y < F2_HEIGHT; y++) {
		for (unsigned x = 0; x < F2_WIDTH; x++) {
			to[y * F2_WIDTH + x] = shown[picture[y][x] & (F2_COLORS - 1)];
		}
	}
}

void f2Draw(struct F2Video* v, const struct F2Rom* rom, uint32_t* to) {
	struct Meet m;
	memset(&m, 0, sizeof(m));
	memset(picture, 0, sizeof(picture));
	memset(over, 0, sizeof(over));
	copyNow(v);
	spritePriorities(v, &m);
	m.each = rom->mix == F2_MIX_PRIORITY || rom->mix == F2_MIX_TURNING || rom->mix == F2_MIX_480_BLEND;
	unsigned const back = tc0100Bottom(&v->tiles[0]);
	switch (rom->mix) {
	case F2_MIX_BEHIND:
	case F2_MIX_SPRITES:
		break;
	case F2_MIX_PLAIN:
		tiles(v, rom, 0, back, 0);
		tiles(v, rom, 0, back ^ 1, 0);
		break;
	case F2_MIX_PRIORITY: drawPriority(v, rom, &m); break;
	case F2_MIX_TURNING: drawTurning(v, rom, &m); break;
	case F2_MIX_TWO: drawTwo(v, rom, &m); break;
	case F2_MIX_480:
	case F2_MIX_480_BLEND:
	case F2_MIX_480_FRONT: drawBig(v, rom, &m); break;
	}
	drawSprites(v, rom, &m);
	if (rom->mix == F2_MIX_BEHIND) {
		tiles(v, rom, 0, back, 0);
		tiles(v, rom, 0, back ^ 1, 0);
	}
	if (rom->mix == F2_MIX_BEHIND || rom->mix == F2_MIX_PLAIN) {
		tiles(v, rom, 0, TC0100_TEXT, 0);
	} else if (rom->mix == F2_MIX_480_FRONT) {
		bigTiles(v, rom, TC0480_TEXT, 0);
	}
	colors(v, rom, to);
}
