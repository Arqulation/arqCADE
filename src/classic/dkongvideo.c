/* Copyright (c) Couriersud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nintendo/dkong_v.cpp (BSD-3-Clause). */

#include "dkongvideo.h"
#include "resnet.h"
#include "../analog.h"
#include "../board.h"
#include "../tiles.h"

#include <math.h>
#include <string.h>

enum {
	PENS = 256, BLUES = PENS, GRID = BLUES + 256, STAR = GRID + 8, COLORS = STAR + 1,
	TOP = 16, LINE = 384, STAR_PIXELS = 459, GRID_HALF = 0x400, LINES_A_SECOND = 60 * DKONG_LINES,
	CURVE = 1 << 15, VOLTS_A_STEP = 5 << 10,         // the inverter's curve: a step is 1/16384 of its 5 volts
};

static struct DkongVideo* video;
static struct {
	enum DkongColors colorsOf;
	enum DkongSprites spritesOf;
	enum DkongBack back;
	struct ArcTiles tiles, sprites;
	const uint8_t *proms, *places;       // places: the colors of the map
	const uint8_t *lines, *seen;         // the grid's lines, and where it is seen
	uint32_t linesSize;
	const uint32_t* choice;              // of two video boards
	uint32_t shown;                      // which of them the colors are of
	uint32_t colors[COLORS];
	int32_t up[2], first, second, third, fourth;  // how far each capacitor goes in a line
} hw;
static int32_t inverter[CURVE + 1];
static uint16_t behind[LINE];

// --- Colors ---

static uint32_t mix(const struct Net* net, unsigned red, unsigned green, unsigned blue) {
	return (uint32_t) netLevel(net, 0, red) << 16 | (uint32_t) netLevel(net, 1, green) << 8 | netLevel(net, 2, blue);
}

static void colorsLoad(void) {
	static struct Net const bits3 = {
		NET_TTL, NET_SANYO, 5000, { { NET_DARLINGTON, 3, 470, 0, { 1000, 470, 220 } }, { NET_DARLINGTON, 3, 470, 0, { 1000, 470, 220 } }, { NET_EMITTER, 2, 680, 0, { 470, 220 } } }
	}, bits4 = {
		NET_TTL, NET_SANYO, 5000, { { NET_DARLINGTON, 4, 470, 0, { 2200, 1000, 470, 220 } }, { NET_DARLINGTON, 4, 470, 0, { 2200, 1000, 470, 220 } },
			{ NET_DARLINGTON, 4, 470, 0, { 2200, 1000, 470, 220 } } }
	}, radar = {
		NET_TTL, NET_SANYO, 4000, { { NET_DARLINGTON, 3, 470, 0, { 1000, 470, 220 } }, { NET_DARLINGTON, 3, 470, 0, { 1000, 470, 220 } }, { NET_EMITTER, 2, 680, 0, { 470, 220 } } }
	}, radarBack = {
		NET_TTL, NET_SANYO, 4000, { { NET_DARLINGTON, 0, 470, 4700, { 0 } }, { NET_DARLINGTON, 0, 470, 4700, { 0 } }, { NET_EMITTER, 0, 470, 4700, { 0 } } }
	}, firstRadar = {
		NET_TTL, NET_SANYO, 5000, { { NET_DARLINGTON, 4, 0, 0, { 39000, 20000, 10000, 4990 } }, { NET_DARLINGTON, 4, 0, 0, { 39000, 20000, 10000, 4990 } },
			{ NET_EMITTER, 4, 0, 0, { 39000, 20000, 10000, 4990 } } }
	}, stars = {
		NET_TTL, NET_SANYO, 5000, { { NET_DARLINGTON, 0, 4700, 470, { 0 } }, { NET_DARLINGTON, 0, 1, 0, { 0 } }, { NET_EMITTER, 0, 1, 0, { 0 } } }
	}, blues = {
		NET_FULL, NET_SANYO, 5000, { { NET_DARLINGTON, 0, 470, 4700, { 0 } }, { NET_DARLINGTON, 0, 470, 4700, { 0 } }, { NET_EMITTER, 8, 0, 0, { 128, 64, 32, 16, 8, 4, 2, 1 } } }
	}, grid = {
		NET_TTL, NET_SANYO, 5000, { { NET_DARLINGTON, 1, 0, 0, { 1 } }, { NET_DARLINGTON, 1, 0, 0, { 1 } }, { NET_EMITTER, 1, 0, 0, { 1 } } }
	};
	enum DkongColors const which = hw.colorsOf == DKONG_TWO_PROMS && !(hw.shown & 1) ? DKONG_RADAR : hw.colorsOf;
	const uint8_t* const p = hw.proms;
	bool const holes = which != DKONG_THREE_PROMS && !(which == DKONG_RADAR && hw.back == DKONG_NO_BACK);  // where the map lets the back through
	for (unsigned i = 0; i < PENS; i++) {
		if (holes && !(i & 3)) {
			hw.colors[i] = which == DKONG_RADAR ? mix(&radarBack, 0, 0, 0) : which == DKONG_RADAR_FIRST ? mix(&firstRadar, 0, 0, 0) : 0;
		} else if (which == DKONG_THREE_PROMS) {
			hw.colors[i] = mix(&bits4, p[i] >> 4, p[i] & 15, p[i + 0x200] & 15);
		} else if (which == DKONG_RADAR_FIRST) {
			hw.colors[i] = mix(&firstRadar, p[i + 0x200], p[i + 0x100], p[i]);
		} else {
			hw.colors[i] = mix(which == DKONG_RADAR ? &radar : &bits3, p[i + 0x100] >> 1 & 7, (p[i + 0x100] & 1) << 2 | (p[i] >> 2 & 3), p[i] & 3);
		}
	}
	for (unsigned i = 0; i < 256; i++) {
		hw.colors[BLUES + i] = mix(&blues, 0, 0, i);
	}
	for (unsigned i = 0; i < 8; i++) {
		hw.colors[GRID + i] = mix(&grid, i & 1, i >> 1 & 1, i >> 2 & 1);
	}
	hw.colors[STAR] = mix(&stars, 0, 0, 0);
	netSpread(hw.colors, which == DKONG_RADAR || which == DKONG_RADAR_FIRST ? STAR : PENS);
}

// --- The grid of the two oldest boards ---

static int32_t invert(int32_t volts) {               // a 4049 that is used as an amplifier
	int32_t const at = volts <= 0 ? 0 : volts >= CURVE * VOLTS_A_STEP - 1 ? CURVE * VOLTS_A_STEP - 1 : volts;
	int32_t const* const from = &inverter[at / VOLTS_A_STEP];
	return from[0] + (int32_t) ((int64_t) (from[1] - from[0]) * (at % VOLTS_A_STEP) / VOLTS_A_STEP);
}

static void gridLoad(void) {
	double const low = log(-log(0.99)), high = log(-log(0.01)), power = (high - low) / log(3.5 / 1.5), scale = high - power * log(3.5 / 5.0);
	for (int i = 0; i <= CURVE; i++) {
		inverter[i] = ARC_VOLTS(5.0 * (i ? exp(-scale * exp(power * log(i / 16384.0))) : 1.0));
	}
	hw.up[0] = arcRcPart(18e3, 33e-6, LINES_A_SECOND), hw.up[1] = arcRcPart(18e3 + 68e3, 33e-6, LINES_A_SECOND);
	hw.first = arcRcPart(2.2e3, 22e-6, LINES_A_SECOND), hw.second = arcRcPart(10e3, 33e-6, LINES_A_SECOND);
	hw.third = arcRcPart(1e3 * 20.0 / 3.0, 33e-6, LINES_A_SECOND), hw.fourth = arcRcPart(90e3, 0.47e-6, LINES_A_SECOND);
}

static uint32_t noise(void) {                        // (MAME's own numbers, for the comparison)
	video->seed = 1664525 * video->seed + 1013904223;
	return video->seed >> 16 | video->seed << 16;
}

static void capacitors(int y) {                      // the voltages a line later
	struct DkongVideo* const v = video;
	if (y == 0) {
		v->half ^= 1;
		if (v->half) {
			v->noise = noise() > 0x3FFFFFFF;
		}
	}
	v->over = v->swings & v->noise;
	int count = y + (256 - 8) + 1;
	count -= count > 511 ? DKONG_LINES : 0;
	bool const pulled = (v->over ^ (count >> 7)) & 1;
	v->over ^= hw.back == DKONG_GRID_FIRST;
	v->one = arcRcStep(v->one, pulled ? 0 : ARC_VOLTS(4.8), hw.first);
	v->two += (int32_t) (((int64_t) v->one - v->two - v->between) * hw.second / (1 << 30));
	for (int i = 1; i <= 11; i++) {
		v->between = (int32_t) (((int64_t) (v->one - v->two) * (100 - i) + (int64_t) v->inverted * i) / 100);
		v->inverted = invert(v->between);
	}
	for (int i = 10; i <= 20; i++) {
		v->other = invert((int32_t) (((int64_t) v->inverted * (40 - i) + (int64_t) v->other * i) / 40));
	}
	v->blueCap = arcRcStep(v->blueCap, v->other, hw.third);
	int32_t const blue = v->other - v->blueCap + ARC_VOLTS(10.0 / 3.0);
	int32_t const level = (int32_t) ((int64_t) blue * 51 / ARC_VOLT);
	v->blue = (uint8_t) (level < 0 ? 0 : level > 255 ? 255 : level);
	bool const fades = v->gridOn && v->gridWire;
	v->fadeCap = arcRcStep(v->fadeCap, fades ? 0 : ARC_VOLTS(5.0), hw.up[fades]);
	v->gridCap += (int32_t) (((int64_t) v->inverted - (int64_t) v->fadeCap * 4 / 5 - v->gridCap) * hw.fourth / (1 << 30));
	v->grid = invert(invert(v->inverted - v->gridCap)) <= ARC_VOLTS(2.4);
	v->pixels += LINE;
	if (v->pixels > STAR_PIXELS) {
		v->stars ^= 1, v->pixels -= STAR_PIXELS;
	}
}

static void gridLine(int y) {
	struct DkongVideo* const v = video;
	capacitors(y);
	if (y <= TOP || y >= TOP + DKONG_HEIGHT) {
		v->place = 0;
	}
	unsigned const part = v->turned ^ v->over ? 0 : GRID_HALF;
	for (unsigned x = 0; x < LINE; x++) {
		uint8_t const line = v->place < hw.linesSize ? hw.lines[v->place | part] : 0;
		behind[x] = (uint16_t) (BLUES + v->blue);
		if (v->place < hw.linesSize && x == 4u * (line & 0x7F)) {
			behind[x] = v->stars && (line & 0x80) ? STAR : v->grid && !(line & 0x80) ? (uint16_t) (GRID + v->gridColor) : behind[x];
			v->place++;
		}
	}
	while (v->place < hw.linesSize && LINE < 4u * (hw.lines[v->place | part] & 0x7F)) {
		v->place++;
	}
}

// --- A line of the picture ---

static void sprite(uint16_t* row, unsigned code, unsigned color, int x, unsigned y, bool flipX) {
	const uint8_t* const dots = hw.sprites.dots + ((size_t) (code % hw.sprites.count) * 16 + y) * 16;
	for (int i = 0; i < 16; i++) {
		uint8_t const dot = dots[flipX ? 15 - i : i];
		if (dot && x + i >= 0 && x + i < DKONG_WIDTH) {
			row[x + i] = (uint16_t) (color * 4 + dot);
		}
	}
}

static void spritesLine(uint16_t* row, int y) {      // the first 16 that are on it, the last of them in front
	unsigned const mask = hw.spritesOf == DKONG_16_WITH_BANKS ? 0x10 : 0x40, shift = hw.spritesOf == DKONG_16_WITH_BANKS ? 3 : 1;
	unsigned const beam = ((unsigned) y - 1) & 0xFF, down = video->turned ? 0xF8 + (beam ^ 0xFF) : 0xFA + beam;
	const uint8_t* s = video->sprites + video->spriteBank * 0x200;
	for (unsigned i = 0, count = 0; i < 0x80 && count < 16; i++, s += 4) {
		unsigned const at = s[0] + down;
		if ((at & 0xF0) == 0xF0) {
			int x = (s[3] + 0xF8) & 0xFF;
			bool const flipX = (s[2] >> 7) ^ video->turned;
			x = video->turned ? (x ^ 0xFF) - 15 : x;
			unsigned const code = (s[1] & 0x7F) + ((s[2] & mask) << shift), color = (s[2] & 0x0F) + 16u * video->palette;
			unsigned const line = s[1] & 0x80 ? 15 - (at & 15) : at & 15;
			sprite(row, code, color, x, line, flipX);
			sprite(row, code, color, video->turned ? x + 256 : x - 256, line, flipX);
			count++;
		}
	}
}

static void allSpritesLine(uint16_t* row, int y) {   // a copy whose sprites are laid out in another way, and all are seen
	for (unsigned i = 0; i < DKONG_SPRITES; i += 4) {
		const uint8_t* const s = video->sprites + i;
		int const top = video->turned ? s[0] - 8 : 248 - s[0], x = video->turned ? 248 - s[3] : s[3] - 8;
		if (s[0] && y >= top && y < top + 16) {
			unsigned const line = (unsigned) (y - top);
			bool const flipX = (s[1] >> 7) ^ video->turned, flipY = (s[1] >> 6 & 1) ^ video->turned;
			sprite(row, s[2], (s[1] & 0x0F) + 16u * video->palette, x, flipY ? 15 - line : line, flipX);
		}
	}
}

static void lineOut(int y) {
	uint16_t row[DKONG_WIDTH];
	uint32_t* const to = arcPicture + (unsigned) (y - TOP) * DKONG_WIDTH;
	unsigned const down = video->turned ? 255 - (unsigned) y : (unsigned) y;
	for (unsigned column = 0; column < 32; column++) {
		unsigned const at = (down >> 3) * 32 + column, code = video->map[at] + 256u * video->bank;
		unsigned const place = hw.back == DKONG_GRID_FIRST ? column : column + 32 * (down >> 5);
		unsigned const pen = ((hw.places[place] & 0x0F) + 16u * video->palette) * 4;
		const uint8_t* const dots = hw.tiles.dots + ((size_t) (code % hw.tiles.count) * 8 + (down & 7)) * 8;
		for (unsigned i = 0; i < 8; i++) {
			unsigned const x = column * 8 + i;
			row[video->turned ? 255 - x : x] = (uint16_t) (pen + dots[i]);
		}
	}
	(hw.spritesOf == DKONG_ALL ? allSpritesLine : spritesLine)(row, y);
	for (unsigned x = 0; x < DKONG_WIDTH; x++) {
		unsigned pen = row[x];
		if (hw.back != DKONG_NO_BACK && !(pen & 3) && !(hw.back == DKONG_GRID_FIRST && (hw.seen[(video->over ? 0 : 0x80) | x >> 2] & 4))) {
			pen = behind[x];
		}
		to[x] = hw.colors[pen];
	}
}

void dkongVideoTo(int line) {
	for (; video->line <= line && video->line < DKONG_LINES; video->line++) {
		int const y = (video->line + TOP + DKONG_HEIGHT) % DKONG_LINES;
		if (hw.back != DKONG_NO_BACK) {
			gridLine(y);
		}
		if (y >= TOP && y < TOP + DKONG_HEIGHT) {
			lineOut(y);
		}
	}
}

void dkongVideoFrame(void) {
	dkongVideoTo(DKONG_LINES - 1);
	video->line = 0;
	if (*hw.choice != hw.shown) {
		hw.shown = *hw.choice;
		colorsLoad();
	}
}

// --- What a set brings ---

void dkongVideoFree(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
}

bool dkongVideoLoad(struct DkongVideo* v, enum DkongColors colors, enum DkongSprites sprites, enum DkongBack back) {
	const struct ArcMemory *const tiles = arcMemory("gfx1"), *const drawn = arcMemory("gfx2"), *const proms = arcMemory("proms");
	const struct ArcMemory *const lines = arcMemory("gfx3"), *const seen = arcMemory("gfx4");
	uint32_t const places = colors == DKONG_THREE_PROMS ? 0x400 : colors == DKONG_RADAR_FIRST ? 0x300 : 0x200;
	memset(&hw, 0, sizeof(hw));
	video = v;
	if (!tiles || !drawn || !proms || proms->size < places + 0x100 || (back != DKONG_NO_BACK && (!lines || lines->size < 0x800)) || (back == DKONG_GRID_FIRST && (!seen || seen->size < 0x100))) {
		return false;
	}
	struct ArcLayout small = { .width = 8, .height = 8, .planes = 2, .count = tiles->size / 16, .step = 64, .plane = { tiles->size * 4, 0 } };
	struct ArcLayout large = { .width = 16, .height = 16, .planes = 2, .count = drawn->size / 64, .step = 128, .plane = { drawn->size * 4, 0 } };
	for (unsigned i = 0; i < 16; i++) {
		large.x[i] = i < 8 ? i : drawn->size * 2 + i - 8, large.y[i] = 8 * i;
		if (i < 8) {
			small.x[i] = i, small.y[i] = 8 * i;
		}
	}
	if (!arcTilesLoad(&hw.tiles, tiles, &small) || !arcTilesLoad(&hw.sprites, drawn, &large)) {
		dkongVideoFree();
		return false;
	}
	hw.colorsOf = colors, hw.spritesOf = sprites, hw.back = back;
	hw.proms = proms->data, hw.places = proms->data + places;
	if (back != DKONG_NO_BACK) {
		hw.lines = lines->data, hw.linesSize = lines->size, hw.seen = seen ? seen->data : NULL;
		gridLoad();
	}
	hw.choice = arcPort("VIDHW"), hw.shown = *hw.choice;
	colorsLoad();
	return true;
}

void dkongVideoPower(void) {
	memset(video, 0, sizeof(*video));
	video->seed = 0x9D14ABD7;
	video->line = arcMameLike ? DKONG_LINES - TOP - DKONG_HEIGHT : 0;  // (MAME's grid begins with the first line after the first blank)
	if (*hw.choice != hw.shown) {
		hw.shown = *hw.choice;
		colorsLoad();
	}
}

void dkongVideoLoaded(void) {
	struct DkongVideo* const v = video;
	int32_t* const volts[] = { &v->one, &v->two, &v->between, &v->inverted, &v->other, &v->blueCap, &v->fadeCap, &v->gridCap };
	for (unsigned i = 0; i < sizeof(volts) / sizeof(volts[0]); i++) {
		*volts[i] = *volts[i] > 10 * ARC_VOLT ? 10 * ARC_VOLT : *volts[i] < -10 * ARC_VOLT ? -10 * ARC_VOLT : *volts[i];
	}
	v->line = v->line < 0 || v->line > DKONG_LINES ? 0 : v->line;
	v->pixels = v->pixels < 0 || v->pixels > LINE + STAR_PIXELS ? 0 : v->pixels;
	v->bank &= 1, v->palette &= 3, v->spriteBank &= 1, v->turned &= 1, v->gridOn &= 1, v->gridColor &= 7, v->gridWire &= 1, v->swings &= 1;
	v->half &= 1, v->noise &= 1, v->over &= 1, v->grid &= 1, v->stars &= 1;
}
