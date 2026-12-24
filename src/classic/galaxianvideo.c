/* Copyright (c) Aaron Giles, Couriersud, Robbbert, Nicola Salmoria, Norbert Kehrer, David Haywood, Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's galaxian/galaxian_v.cpp, galaxold_v.cpp, 119.cpp and galaxian_rockclim.cpp (BSD-3-Clause), and dambustr.cpp (GPL-2.0-or-later). */

// The picture is made a line at a time, with what the board's memories and registers hold when the beam gets there. For comparisons with MAME the
// boards that it draws in an older manner are drawn all at once at the blank, with its own stars and its own colors.

#include "galaxianvideo.h"
#include "../tiles.h"

#include <string.h>

enum {
	DOTS = 256, COLUMNS = 32, ROWS = 32, TILE = 8, SPRITE = 16, STARS = (1 << 17) - 1, STARS_LINE = 512, STAR_SEEN = 0x80, OLD_STARS = 252,
	PROM_PENS = 1024, SHOT_PENS = PROM_PENS, YELLOW = SHOT_PENS + 8, SHUTTLE_PENS = YELLOW + 1, DARK_PENS = SHUTTLE_PENS + 8, PENS = DARK_PENS + 2,
	BLUE = 0x56, OLD_BLINK = 15316992,  // 0.831 seconds
};
#define RGB(r, g, b) ((uint32_t) (r) << 16 | (uint32_t) (g) << 8 | (uint32_t) (b))

static const struct GalaxianLook* look;
static struct GalaxianVideo* video;
static struct {
	struct ArcTiles tiles, sprites, rocks;
	uint32_t colors[PENS], rockColors[256];
	const uint8_t *columns, *gates;  // two PROMs that say what a column's background is, and where there are stars
	unsigned wide, left, right, colorsOf, dotsOf, spritePens;
	bool old;
} hw;
static uint8_t stars[STARS];
static struct { uint16_t x; uint8_t y, color; } oldStars[OLD_STARS];
static uint8_t sky[DOTS * DOTS];
static uint16_t pens[DOTS];
static uint32_t behind[DOTS];
static int drawn = GALAXIAN_TOP;

// --- What a set brings ---

static void starsMake(void) {
	uint32_t shift = 0;
	for (unsigned i = 0; i < STARS; i++) {
		stars[i] = (uint8_t) ((~shift & 0x1F8) >> 3 | ((shift & 0x1FE01) == 0x1FE00 ? STAR_SEEN : 0));
		shift = shift >> 1 | ((shift >> 12 ^ ~shift) & 1) << 16;
	}
	unsigned count = 0;
	uint32_t made = 0;
	for (unsigned i = 0; i < DOTS * STARS_LINE; i++) {
		made = made << 1 | ((~made >> 16 ^ made >> 4) & 1);
		unsigned const color = ~made >> 8 & 0x3F;
		if ((~made >> 16 & 1) && (made & 0xFF) == 0xFF && color && count < OLD_STARS) {
			oldStars[count].x = i % STARS_LINE, oldStars[count].y = (uint8_t) (i / STARS_LINE), oldStars[count++].color = (uint8_t) color;
		}
	}
}

static uint32_t starColor(unsigned star) {
	static const uint8_t bright[4] = { 0, 194, 214, 255 }, older[4] = { 0, 0x88, 0xCC, 0xFF };
	return hw.old ? RGB(older[star & 3], older[star >> 2 & 3], older[star >> 4 & 3])
		: RGB(bright[(star >> 4 & 1) << 1 | (star >> 5 & 1)], bright[(star >> 2 & 1) << 1 | (star >> 3 & 1)], bright[(star & 1) << 1 | (star >> 1 & 1)]);
}

// A color's bits go through resistors of 1000, 470 and 220 ohms (blue: the last two), with one of 470 to ground.
static uint32_t promColor(uint8_t data) {
	static const uint8_t three[2][8] = { { 0, 29, 62, 91, 133, 162, 195, 224 }, { 0, 0x21, 0x47, 0x68, 0x97, 0xB8, 0xDE, 0xFF } };
	static const uint8_t two[2][4] = { { 0, 69, 148, 217 }, { 0, 0x52, 0xAD, 0xFF } };
	uint8_t const low = three[hw.old][data & 7], middle = three[hw.old][data >> 3 & 7], high = two[hw.old][data >> 6];
	switch (look->colors) {
	case COLORS_EAGLE: return RGB(middle, high, low);
	case COLORS_SBHOEI: return RGB(low, high, middle);
	case COLORS_DARKPLNT: return RGB(low, 0, middle);
	case COLORS_DAMBUSTR: return RGB(middle, high, low);
	default: return RGB(low, middle, high);
	}
}

// Colors for a set whose PROM was never read out: the eight mixtures of red, green and blue, each with two others
static uint8_t standIn(unsigned pen) {
	static const uint8_t mixed[4] = { 0, 0, 3, 5 };
	unsigned const some = (~(pen >> 2) & 7) ^ mixed[pen & 3], mix = some ? some : 7;
	return pen & 3 ? (uint8_t) ((mix & 1 ? 0x07 : 0) | (mix & 2 ? 0x38 : 0) | (mix & 4 ? 0xC0 : 0)) : 0;
}

void galaxianVideoColors(const uint8_t* prom, unsigned size) {
	static const uint32_t shuttle[8] = { 0xFFFFFF, 0xFFFF00, 0x00FFFF, 0x00FF00, 0xFF00FF, 0xFF0000, 0x0000FF, 0x000000 };
	uint8_t some = 0;
	memset(hw.colors, 0, sizeof(hw.colors));
	for (unsigned i = 0; i < size && i < PROM_PENS; i++) {
		some |= prom[i];
	}
	for (unsigned i = 0; i < size && i < PROM_PENS; i++) {
		hw.colors[i] = promColor(some ? prom[i] : standIn(i));
	}
	for (unsigned i = 0; i < 7; i++) {
		hw.colors[SHOT_PENS + i] = hw.old ? 0xEFEFEF : 0xFFFFFF;
	}
	hw.colors[SHOT_PENS + 7] = look->colors == COLORS_MOONWAR ? 0xEFEF97 : hw.old ? 0xEFEF00 : 0xFFFF00;
	if (look->shots == SHOTS_THEEND) {
		hw.colors[SHOT_PENS + 7] = 0xFF00FF;
	}
	hw.colors[YELLOW] = hw.old ? 0xEFEF00 : 0xFFFF00;
	memcpy(&hw.colors[SHUTTLE_PENS], shuttle, sizeof(shuttle));
	hw.colors[DARK_PENS] = 0xEF0000, hw.colors[DARK_PENS + 1] = 0x0000EF;
}

static bool dotsLoad(struct ArcTiles* t, const struct ArcMemory* m, bool sprite, uint32_t from, uint32_t count, unsigned planes, const uint32_t* plane) {
	struct ArcLayout l = { .width = sprite ? SPRITE : TILE, .height = sprite ? SPRITE : TILE, .planes = (uint8_t) planes, .count = count, .step = sprite ? 256 : 64 };
	for (unsigned i = 0; i < planes; i++) {
		l.plane[i] = (plane[i] + from) * 8;
	}
	bool const packed = look->dots == DOTS_MRKOUGAR;
	for (unsigned i = 0; i < l.width; i++) {
		unsigned const half = (i & 7) >= 4;
		l.x[i] = packed ? (i & 3) + (half ? 0 : 64) + (i >> 3) * 128 : (i & 7) + (i >> 3) * 64;
		l.y[i] = packed ? (i & 7) * 8 + (i >> 3) * 256 : (i & 7) * 8 + (i >> 3) * 128;
	}
	if (packed) {
		l.step *= 2, l.plane[0] = 0, l.plane[1] = 4;
	}
	arcTilesFree(t);
	return arcTilesLoad(t, m, &l);
}

bool galaxianVideoDots(const struct ArcMemory* tiles, const struct ArcMemory* sprites) {
	uint32_t const half = tiles->size / 2, third = tiles->size / 3;
	uint32_t const two[2] = { 0, half }, spriteTwo[2] = { 0, sprites->size / 2 }, three[3] = { 2 * third, third, 0 };
	switch (look->dots) {
	case DOTS_TENSPOT:
		return dotsLoad(&hw.tiles, tiles, false, 0, 0x200, 2, two) && dotsLoad(&hw.sprites, sprites, true, 0, 0x80, 2, spriteTwo);
	case DOTS_4IN1:
		return dotsLoad(&hw.tiles, tiles, false, 0, 1024, 2, (uint32_t[2]) { 0, 0x2000 })
			&& dotsLoad(&hw.sprites, sprites, true, 0x4000, 256, 2, (uint32_t[2]) { 0, 0x2000 });
	case DOTS_DEVILFSH:
		return dotsLoad(&hw.tiles, tiles, false, 0, 256, 2, (uint32_t[2]) { 0, 0x1000 })
			&& dotsLoad(&hw.sprites, sprites, true, 0x800, 64, 2, (uint32_t[2]) { 0, 0x1000 });
	case DOTS_NEWSIN7:
		return dotsLoad(&hw.tiles, tiles, false, 0, 256, 3, (uint32_t[3]) { 0x2000, 0, 0x1000 })
			&& dotsLoad(&hw.sprites, sprites, true, 0x800, 64, 3, (uint32_t[3]) { 0x2000, 0, 0x1000 });
	case DOTS_MRKOUGAR:
		return dotsLoad(&hw.tiles, tiles, false, 0, 256, 2, two) && dotsLoad(&hw.sprites, sprites, true, 0, 64, 2, two);
	case DOTS_119:
		return dotsLoad(&hw.tiles, tiles, false, 0, third / 8, 3, three) && dotsLoad(&hw.sprites, sprites, true, 0, third / 32, 3, three);
	default:
		return dotsLoad(&hw.tiles, tiles, false, 0, half / 8, 2, two) && dotsLoad(&hw.sprites, sprites, true, 0, sprites->size / 64, 2, spriteTwo);
	}
}

static bool rocksLoad(void) {
	const struct ArcMemory *const from = arcMemory("bg_gfx"), *const prom = arcMemory("bg_proms");
	struct ArcLayout l = { .width = TILE, .height = TILE, .planes = 4, .step = 128 };
	if (!from || !prom) {
		return false;
	}
	uint32_t const half = from->size / 2 * 8;
	l.count = from->size / 32;
	l.plane[0] = 4, l.plane[1] = 0, l.plane[2] = half + 4, l.plane[3] = half;
	for (unsigned i = 0; i < TILE; i++) {
		l.x[i] = (i & 4) * 2 + 3 - (i & 3), l.y[i] = i * 16;
	}
	for (unsigned i = 0; i < prom->size && i < 256; i++) {
		uint8_t const d = prom->data[i];
		hw.rockColors[i] = RGB(0x21 * (d & 1) + 0x47 * (d >> 1 & 1) + 0x97 * (d >> 2 & 1), 0x21 * (d >> 3 & 1) + 0x47 * (d >> 4 & 1) + 0x97 * (d >> 5 & 1),
			0x52 * (d >> 6 & 1) + 0xAD * (d >> 7));
	}
	return arcTilesLoad(&hw.rocks, from, &l);
}

bool galaxianVideoLoad(const struct GalaxianLook* l, struct GalaxianVideo* v, unsigned wide, unsigned left, unsigned right) {
	look = l, video = v;
	galaxianVideoFree();
	memset(&hw, 0, sizeof(hw));
	hw.wide = wide, hw.left = left, hw.right = right;
	hw.old = (l->flags & LOOK_OLD) && arcMameLike;
	const struct ArcMemory *const gfx1 = arcMemory(l->dots == DOTS_119 ? "tiles" : "gfx1"), *const gfx2 = arcMemory("gfx2"), *const prom = arcMemory("proms");
	const struct ArcMemory *const columns = arcMemory("user1"), *const gates = arcMemory("user2");
	hw.columns = columns && columns->size >= 32 ? columns->data : NULL, hw.gates = gates && gates->size >= 32 ? gates->data : NULL;
	hw.dotsOf = l->dots == DOTS_NEWSIN7 || l->dots == DOTS_119 ? 8 : 4;
	hw.colorsOf = l->dots == DOTS_NEWSIN7 || l->dots == DOTS_119 ? 4 : l->dots == DOTS_16_COLORS ? 16 : l->dots == DOTS_VIDEIGHT ? 256 : 8;
	hw.spritePens = l->dots == DOTS_NAMENAYO ? 32 : 0;
	if (!gfx1 || !prom || ((l->dots == DOTS_GFX2 || l->dots == DOTS_TENSPOT) && !gfx2)
		|| ((l->back == BACK_STRATGYX || l->back == BACK_MARINER) && !hw.columns) || ((l->back == BACK_MARINER || l->tiles == EXTRA_MARINER) && !hw.gates)
		|| (l->back == BACK_ROCK && !rocksLoad())) {
		return false;
	}
	starsMake();
	galaxianVideoColors(prom->data, prom->size);
	return galaxianVideoDots(gfx1, l->dots == DOTS_GFX2 || l->dots == DOTS_TENSPOT ? gfx2 : gfx1);
}

void galaxianVideoFree(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	arcTilesFree(&hw.rocks);
}

void galaxianVideoPower(void) {
	drawn = GALAXIAN_TOP;
}

void galaxianVideoLoaded(void) {
	video->origin = (int32_t) ((uint32_t) video->origin % STARS);
	video->flipX &= 1, video->flipY &= 1;
	drawn = GALAXIAN_TOP;
}

// --- The stars ---

void galaxianVideoMoves(void) {
	video->origin = (video->origin + (video->flipX ? 1 : STARS - 1)) % STARS;
}

void galaxianVideoStars(uint8_t on, int line, int third) {
	if (on && !video->stars) {
		video->origin = (2 * STARS - (line * STARS_LINE + third)) % STARS;
	}
	video->stars = on;
	if (!on) {
		video->scroll = 0;
	}
}

static struct Row {            // the stars of a line: which is the first, those with none of these bits left out, and between which dots
	int32_t from;
	uint8_t mask;
	int left, right;
} row;

static uint8_t anyColor(void) {            // (MAME shows black stars too, on a blue background)
	return arcMameLike ? 0xFF : 0x3F;
}

static void rolling(int y, int right) {
	if (video->stars) {
		row.from = (video->origin + y * STARS_LINE) % STARS, row.mask = anyColor(), row.right = right;
	}
}

static void blinking(int y, int right) {
	unsigned const state = video->blink & 3;
	if (video->stars && (state != 2 || (y & 2))) {
		row.from = y * STARS_LINE % STARS, row.mask = state == 0 ? 0x20 : state == 1 ? 0x08 : anyColor(), row.right = right;
	}
}

static void skyMake(void) {    // MAME's older stars, for the whole picture
	bool const blinks = look->back == BACK_SCRAMBLE || look->back == BACK_RESCUE || look->back == BACK_MINEFLD, gated = look->back == BACK_MARINER;
	memset(sky, 0, sizeof(sky));
	if (video->moves) {
		video->blinkOld -= 1152 * 264;
		while (video->blinkOld <= 0) {
			video->blinkOld += OLD_BLINK, video->blink++;
		}
		video->scroll += video->stars;
	}
	if (!video->stars || !(blinks || gated || look->back == BACK_GALAXIAN || look->back == BACK_DAMBUSTR)) {
		return;
	}
	if (!video->moves) {
		video->moves = 1, video->blinkOld = OLD_BLINK;
	}
	int const scroll = gated ? -video->scroll : video->scroll;
	for (unsigned i = 0; i < OLD_STARS; i++) {
		int const at = blinks ? oldStars[i].x : oldStars[i].x + scroll, color = oldStars[i].color;
		unsigned const x = (unsigned) (at & 0x1FF) >> 1, y = (unsigned) (oldStars[i].y + (at >> 9)) & 0xFF;
		if (!((y ^ x >> 3) & 1) || (gated && !(hw.gates[(x / 8 + 1) & 0x1F] & 4)) || ((look->back == BACK_RESCUE || look->back == BACK_MINEFLD) && x >= 128)) {
			continue;
		}
		if (blinks && ((video->blink & 3) == 0 ? !(color & 1) : (video->blink & 3) == 1 ? !(color & 4) : (video->blink & 3) == 2 ? !(y & 2) : 0)) {
			continue;
		}
		sky[(video->flipY ? 255 - y : y) * DOTS + (video->flipX ? 255 - x : x)] = (uint8_t) (color | STAR_SEEN);
	}
}

// --- What is behind the map ---

static void fill(int from, int to, uint32_t color) {
	for (int x = from < 0 ? 0 : from; x < to && x < DOTS; x++) {
		behind[x] = color;
	}
}

static void split(uint32_t color, int at, int turned) {  // this color up to there, black from there on; or the other way round
	bool const flip = video->flipX;
	int const edge = flip ? turned : at;
	fill(0, edge, flip ? 0 : color);
	fill(edge, DOTS, flip ? color : 0);
}

static void rocksRow(int y) {
	bool const turnX = video->flipX && !arcMameLike, turnY = video->flipY && !arcMameLike;  // (MAME leaves it as it is)
	unsigned const down = ((unsigned) (turnY ? 255 - y : y) + video->rockY) & 0xFF;
	for (unsigned x = 0; x < DOTS; x++) {
		unsigned const across = ((turnX ? 255 - x : x) + video->rockX) & 0x1FF;
		unsigned const tile = video->rock[(down >> 3) << 6 | across >> 3];
		behind[x] = hw.rockColors[hw.rocks.dots[(tile % hw.rocks.count) * 64 + (down & 7) * 8 + (across & 7)]];
	}
}

static void behindRow(int y) {
	const uint8_t* const on = video->back;
	uint32_t const none = hw.old ? hw.colors[0] : 0;  // (on the boards that MAME has in another file)
	uint32_t const blue = on[0] && !(look->flags & LOOK_BLACK) ? BLUE : none;
	row.from = -1, row.left = 0, row.right = 0;
	switch (look->back) {
	case BACK_GALAXIAN:
		fill(0, DOTS, none);
		rolling(y, DOTS);
		break;
	case BACK_SCRAMBLE:
		fill(0, DOTS, blue);
		blinking(y, DOTS);
		break;
	case BACK_ANTEATER:
		split(blue, 56, DOTS - 56);
		blinking(y, DOTS);
		break;
	case BACK_JUMPBUG:
		fill(0, DOTS, blue);
		rolling(y, 232);
		break;
	case BACK_TURTLES: case BACK_AD2083: case BACK_SFX:
		fill(0, DOTS, RGB(on[1] * 0x55, on[2] * 0x47, on[3] * 0x55));
		if (look->back == BACK_SFX) {
			blinking(y, DOTS);
		}
		break;
	case BACK_FROGGER:
		split(0x47, 128, 128);
		break;
	case BACK_STRATGYX:
		for (int i = 0; i < COLUMNS; i++) {
			uint8_t const prom = hw.columns[i];
			int const x = TILE * (video->flipX ? COLUMNS - 1 - i : i);
			fill(x, x + TILE, RGB(prom & 2 ? 0 : on[1] * 0x7C, prom & 2 ? 0 : on[2] * 0x3C, prom & 1 ? 0 : on[3] * 0x47));
		}
		break;
	case BACK_RESCUE: case BACK_MINEFLD:
		for (int x = 0; x < DOTS; x++) {
			int const i = x < 128 ? x : x < 248 ? x - (look->back == BACK_RESCUE ? 120 : 128) : 0;
			behind[x] = !on[0] ? 0 : look->back == BACK_MINEFLD && x >= 128 && x < 248 ? RGB(i * 3 / 2, i * 3 / 4, i / 2) : RGB(0, i, i * 2);
		}
		blinking(y, 128);
		break;
	case BACK_MARINER:
		for (int i = 0; i < COLUMNS; i++) {
			unsigned const prom = video->flipX ? (i ? hw.columns[(0x20 + i - 1) & 0x3F] : 0) : i < COLUMNS - 1 ? hw.columns[i + 1] : 0;
			int const x = TILE * (video->flipX ? COLUMNS - 1 - i : i);
			fill(x, x + TILE, 0x0E * (prom & 1) + 0x1F * (prom >> 1 & 1) + 0x43 * (prom >> 2 & 1) + 0x8F * (prom >> 3 & 1));
		}
		rolling(y, DOTS);
		break;
	case BACK_DAMBUSTR: {
		uint32_t color[2];
		for (unsigned i = 0; i < 2; i++) {
			unsigned const bits = video->damColors >> 4 * i;
			color[i] = RGB(0x47 * (bits & 1), 0x47 * (bits >> 1 & 1), 0x47 * (bits >> 2 & 1));
		}
		fill(0, DOTS - video->damSplit, color[video->flipX]);
		fill(DOTS - video->damSplit, DOTS, color[!video->flipX]);
		rolling(y, DOTS);
		break;
	}
	case BACK_ROCK:
		rocksRow(y);
		break;
	default:
		fill(0, DOTS, none);
		break;
	}
	if (hw.old) {
		row.from = -1;
		for (unsigned x = 0; x < DOTS; x++) {
			uint8_t const star = sky[(unsigned) y * DOTS + x];
			behind[x] = star ? starColor(star & 0x3F) : behind[x];
		}
	}
}

// --- The map ---

static unsigned halves(uint8_t data) {
	return look->flags & LOOK_NIBBLES ? (unsigned) (data >> 4 | (data & 0xF) << 4) : data;
}

struct Cell { unsigned tile, color; };
static struct Cell cellAt(unsigned code, unsigned attribute, unsigned column, unsigned line) {
	const uint8_t* const bank = video->bank;
	struct Cell c = { code, attribute & 7 };
	switch (look->tiles) {
	case EXTRA_UPPER: c.tile += 0x100; break;
	case EXTRA_FROGGER: c.color = (c.color >> 1 & 3) | (c.color << 2 & 4); break;
	case EXTRA_BAGMANMC: c.tile |= bank[0] << 9, c.color |= bank[0] << 3; break;
	case EXTRA_PISCES: case EXTRA_DKONGJRM: c.tile |= bank[0] << 8; break;
	case EXTRA_MIMONKEY: c.tile |= bank[0] << 8 | bank[2] << 9; break;
	case EXTRA_BATMAN2: c.tile |= code & 0x80 ? bank[0] << 8 : 0; break;
	case EXTRA_MOONCRST:
		c.tile = bank[2] && (code & 0xC0) == 0x80 ? (code & 0x3F) | bank[0] << 6 | bank[1] << 7 | 0x100 : code;
		break;
	case EXTRA_MOONQSR: c.tile |= (attribute & 0x20) << 3; break;
	case EXTRA_MSHUTTLE: c.tile |= (attribute & 0x30) << 4; break;
	case EXTRA_JUMPBUG:
		if ((code & 0xC0) == 0x80 && (bank[2] & 1)) {
			c.tile += 0x80 + ((bank[0] & 1) << 6) + ((bank[1] & 1) << 7) + ((~bank[4] & 1) << 8);
		}
		break;
	case EXTRA_NAMENAYO:
		if (!(attribute & 1)) {
			uint8_t const more = video->rows[line & 0x1F];
			c.tile += (unsigned) (more >> 3 & 7) << 8, c.color = more & 7;
		} else if ((attribute & 0xFE) == 0x20) {
			c.tile += 0x400;
		}
		break;
	case EXTRA_SBHOEI:
		if (((bank[2] & 1) && (code & 0xC0) == 0x80) || ((bank[3] & 1) && (code & 0xC0) == 0xC0)) {
			c.tile = (code & 0x3F) | (bank[0] & 1) << 6 | (bank[1] & 1) << 7 | 0x100u << (bank[4] & 1);
		}
		break;
	case EXTRA_VIDEIGHT: c.tile |= bank[0] << 8, c.color |= bank[4] << 3; break;
	case EXTRA_DRIVFRCG: c.tile |= (attribute & 0x30) << 4, c.color |= (attribute & 0x40) >> 3; break;
	case EXTRA_MARINER: c.tile |= (hw.gates[column] & 1) << 8; break;
	case EXTRA_RACKNROL: c.tile |= (video->columns[column] & 7) << 8; break;
	case EXTRA_HAREM: c.tile |= (video->harem >> (column / 4) & 1) << 9; break;
	case EXTRA_DAMBUSTR: c.tile |= !(video->damColors & 0x80) || column == 28 ? 0x300 : 0; break;
	case EXTRA_119: c.tile |= video->k119 & 8 ? 0x200 : 0; break;
	default: break;
	}
	return c;
}

static const uint8_t* tileDots(struct Cell c, unsigned line) {
	return hw.tiles.dots + (c.tile % hw.tiles.count) * TILE * TILE + line * TILE;
}

static void mapRow(int y, bool above) {  // above: only what lies over the background that is over the rest
	unsigned const down = video->flipY ? 255 - (unsigned) y : (unsigned) y;
	bool const turned = video->flipX;
	if (look->flags & LOOK_ROWS) {
		unsigned const line = down >> 3, scroll = video->objects[2 * line], attribute = video->objects[2 * line + 1];
		for (unsigned x = hw.left; x < hw.right; x++) {
			unsigned const across = ((turned ? hw.left + hw.right - 1 - x : x) + scroll) & 0xFF, column = across >> 3;
			struct Cell const c = cellAt(video->codes[column << 5 | line], attribute, line, column);
			uint8_t const dot = tileDots(c, down & 7)[across & 7];
			pens[x] = dot ? (uint16_t) ((c.color % hw.colorsOf) * hw.dotsOf + dot) : ARC_CLEAR;
		}
		return;
	}
	for (unsigned column = 0; column < COLUMNS; column++) {
		unsigned const attribute = video->objects[2 * column + 1], at = (down + halves(video->objects[2 * column])) & 0xFF;
		struct Cell const c = cellAt(video->codes[(at >> 3) << 5 | column], attribute, column, at >> 3);
		const uint8_t* const dots = tileDots(c, at & 7);
		uint16_t* const to = pens + TILE * (turned ? COLUMNS - 1 - column : column);
		uint16_t const base = (uint16_t) ((c.color % hw.colorsOf) * hw.dotsOf);
		bool const opaque = (look->flags & LOOK_OPAQUE) || (look->back == BACK_NAMENAYO && column < 23);
		if (above && c.color <= 3) {
			continue;
		}
		for (unsigned i = 0; i < TILE; i++) {
			uint8_t const dot = dots[turned ? TILE - 1 - i : i];
			if (dot || opaque) {
				to[i] = base + dot;
			} else if (!above) {
				to[i] = ARC_CLEAR;
			}
		}
	}
}

// --- The sprites ---

static void spritesRow(int y, const uint8_t* list) {
	const uint8_t* const bank = video->bank;
	bool const old = look->flags & LOOK_OLD, sideways = look->flags & LOOK_ROWS;
	unsigned const turnX = video->flipX, turnY = video->flipY;
	int first = turnX ? 0 : SPRITE + 1, last = turnX ? DOTS - (SPRITE + 1) : DOTS;
	if (look->dots == DOTS_NEWSIN7) {
		first = turnX ? 0 : 1, last = turnX ? DOTS - 1 : DOTS;
	} else if (look->sprites == EXTRA_119) {
		first = turnX ? 64 : 0, last = turnX ? DOTS : DOTS - 64;
	}
	for (unsigned n = look->sprite; n--; ) {
		const uint8_t* const s = list + 4 * n;
		uint8_t const lower = sideways ? n >= 3 : n < 3, place = (uint8_t) halves(s[0]);
		uint8_t down = (uint8_t) (240 - place + lower), across = (uint8_t) (s[3] + 1);
		if (turnY) {
			down = (uint8_t) (old && hw.old ? place + lower : 240 - down);
		}
		if (look->sprites == EXTRA_119 && turnX) {
			across = (uint8_t) (across - 2);
		}
		if (turnX) {
			across = (uint8_t) (240 - across);
		}
		int const line = y - down;
		if (line < 0 || line >= SPRITE) {
			continue;
		}
		unsigned tile = s[1] & 0x3F, color = s[2] & 7, flipX = s[1] >> 6 & 1, flipY = s[1] >> 7;
		switch (look->sprites) {
		case EXTRA_UPPER: tile += 0x40; break;
		case EXTRA_FROGGER: color = (color >> 1 & 3) | (color << 2 & 4); break;
		case EXTRA_BMXSTUNTS: tile += s[2] & 0x10 ? 0x40 : 0; break;
		case EXTRA_BAGMANMC: tile |= bank[0] << 7 | 0x40, color |= bank[0] << 3; break;
		case EXTRA_PISCES: tile |= bank[0] << 6; break;
		case EXTRA_MIMONKEY: tile |= bank[0] << 6 | bank[2] << 7; break;
		case EXTRA_MOONCRST:
			tile = bank[2] && (tile & 0x30) == 0x20 ? (tile & 0xF) | bank[0] << 4 | bank[1] << 5 | 0x40 : tile;
			break;
		case EXTRA_ROCK:
			tile = (bank[2] & 1) && (tile & 0x30) == 0x20 ? 0x40 | bank[0] << 5 | bank[1] << 4 | (tile & 0xF) : tile;
			break;
		case EXTRA_MOONQSR: tile |= (s[2] & 0x20) << 1; break;
		case EXTRA_MSHUTTLE: tile |= (s[2] & 0x30) << 2; break;
		case EXTRA_CALIPSO: tile = s[1], flipX = flipY = 0; break;
		case EXTRA_JUMPBUG:
			if ((tile & 0x30) == 0x20 && (bank[2] & 1)) {
				tile += 0x20 + ((bank[0] & 1) << 4) + ((bank[1] & 1) << 5) + ((~bank[4] & 1) << 6);
			}
			break;
		case EXTRA_NAMENAYO: tile += s[2] & 8 ? 0x40 : 0; break;
		case EXTRA_SBHOEI:
			if (((bank[2] & 1) && (tile & 0x30) == 0x20) || ((bank[3] & 1) && (tile & 0x30) == 0x30)) {
				tile = (tile & 0xF) | (bank[0] & 1) << 4 | (bank[1] & 1) << 5 | 0x40u << (bank[4] & 1);
			}
			break;
		case EXTRA_VIDEIGHT: tile |= bank[0] << 6, color |= bank[4] << 3; break;
		case EXTRA_DRIVFRCG: tile |= (s[2] & 0x30) << 2, color |= (s[2] & 0x40) >> 3; break;
		case EXTRA_HAREM: tile |= bank[0] << 7 | 0x40; break;
		case EXTRA_DAMBUSTR: tile += 0x40; break;
		case EXTRA_DKONGJRM: tile = (s[1] & 0x7F) | 0x80, flipX = 0; break;
		case EXTRA_DKONGJRMC: tile = (s[1] & 0x7F) | 0x80; break;
		case EXTRA_DKINGJRV: tile |= bank[1] << 6; break;
		case EXTRA_AD2083: tile = (s[1] & 0x7F) | (s[2] & 0x30) << 2, flipX = 0; break;
		case EXTRA_119: tile |= video->k119 & 4 ? 0xC0 : 0x40; break;
		default: break;
		}
		unsigned const part = flipY != turnY ? SPRITE - 1 - (unsigned) line : (unsigned) line;
		const uint8_t* const dots = hw.sprites.dots + (tile % hw.sprites.count) * SPRITE * SPRITE + part * SPRITE;
		uint16_t const base = (uint16_t) (hw.spritePens + (color % hw.colorsOf) * hw.dotsOf);
		for (int i = 0; i < SPRITE; i++) {
			int const x = across + i;
			uint8_t const dot = dots[flipX != turnX ? SPRITE - 1 - i : i];
			if (dot && x >= first && x < last) {
				pens[x] = base + dot;
			}
		}
	}
}

// --- The shots ---

static void dotAt(int x, unsigned pen) {
	if (x >= 0 && x < DOTS) {
		pens[x] = (uint16_t) pen;
	}
}

static void shot(unsigned n, int x) {
	switch (look->shots) {
	case SHOTS_SCRAMBLE:
		dotAt(x - 5, YELLOW), dotAt(x - 6, YELLOW);
		break;
	case SHOTS_SFX:
		dotAt(x + 11, YELLOW), dotAt(x + 10, YELLOW);
		break;
	case SHOTS_DARKPLNT:
		dotAt(x - 5, DARK_PENS + video->shotColor), dotAt(x - 6, DARK_PENS + video->shotColor);
		break;
	case SHOTS_MSHUTTLE:
		for (int i = x - 1; i >= x - 4; i--) {
			dotAt(i, SHUTTLE_PENS + (i & 0x40 ? 4 : (unsigned) i >> 2 & 7));
		}
		break;
	default:
		for (int i = x - 4; i < x; i++) {
			dotAt(i, SHOT_PENS + n);
		}
		break;
	}
}

static void shotsRow(int y) {
	const uint8_t* const list = video->objects + 4 * look->shot;
	unsigned shell = 8, missile = 8;
	for (unsigned n = 0; n < 8; n++) {
		unsigned const line = (unsigned) (n < 3 ? y - 1 : y);
		if (((list[4 * n + 1] + (video->flipY ? line ^ 0xFF : line)) & 0xFF) == 0xFF) {
			*(n == 7 ? &missile : &shell) = n;
		}
	}
	if (shell < 8) {
		shot(shell, 255 - list[4 * shell + 3]);
	}
	if (missile < 8) {
		shot(missile, 255 - list[4 * missile + 3]);
	}
}

static void shotsOld(int y) {  // MAME's older manner, and what only it has
	const uint8_t* const list = video->objects + 4 * look->shot;
	for (unsigned n = 0; n < 8; n++) {
		int const down = video->flipY ? list[4 * n + 1] : 255 - list[4 * n + 1], across = 255 - list[4 * n + 3];
		int const x = across - 6 + (video->flipX && look->shots != SHOTS_RESCUE && look->shots != SHOTS_DAMBUSTR);
		switch (look->shots) {
		case SHOTS_SCRAMBLE: case SHOTS_DARKPLNT:
			if (y == down) {
				dotAt(x, look->shots == SHOTS_DARKPLNT ? DARK_PENS + video->shotColor : YELLOW);
			}
			break;
		case SHOTS_RESCUE:
			if (y == down || y == down + 1) {
				dotAt(x, YELLOW), dotAt(x + 1, YELLOW);
			}
			break;
		case SHOTS_DAMBUSTR:
			if (n < 4 && (y == down - 1 || y == down - 2)) {
				dotAt(x, YELLOW);
			} else if (n >= 4 && y == down) {
				dotAt(x - 1, SHOT_PENS), dotAt(x - 2, SHOT_PENS);
			}
			break;
		default:
			if (y == down) {
				for (int i = 1; i <= 4; i++) {
					dotAt(across - i, SHOT_PENS + n);
				}
			}
			break;
		}
	}
}

// --- A line of it all ---

// A dot of which a star has a third or two: light adds up, which goes with the square of a level.
static uint32_t together(uint32_t first, uint32_t rest) {
	uint32_t out = 0;
	for (unsigned shift = 0; shift < 24; shift += 8) {
		uint32_t const a = first >> shift & 0xFF, b = rest >> shift & 0xFF, light = (a * a + 2 * b * b + 1) / 3;
		uint32_t level = 0;
		for (uint32_t bit = 0x80; bit; bit >>= 1) {
			level += (level + bit) * (level + bit) <= light ? bit : 0;
		}
		out |= level << shift;
	}
	return out;
}

static uint32_t starOr(unsigned at, uint32_t otherwise) {
	uint8_t const star = stars[at % STARS];
	return (star & STAR_SEEN) && (star & row.mask) ? starColor(star & 0x3F) : otherwise;
}

static bool isShot(uint16_t pen) {
	return pen >= SHOT_PENS && pen != ARC_CLEAR;
}

static void rowOut(int y) {
	unsigned const wide = hw.wide;
	uint32_t* to = arcPicture + (unsigned) (y - GALAXIAN_TOP) * arcOutput.width;
	for (unsigned x = hw.left; x < hw.right; x++, to += wide) {
		uint32_t first, rest;
		if (pens[x] != ARC_CLEAR) {
			first = rest = hw.colors[pens[x]];
		} else {
			first = rest = behind[x];
			if (row.from >= 0 && (int) x < row.right && (((unsigned) y ^ x >> 3) & 1) && (look->back != BACK_MARINER || (hw.gates[(x / 8 + 1) & 0x1F] & 4))) {
				first = starOr((unsigned) row.from + 2 * x, first), rest = starOr((unsigned) row.from + 2 * x + 1, rest);
			}
		}
		if (wide == 2 && x > hw.left && isShot(pens[x - 1]) && !isShot(pens[x])) {
			first = hw.colors[pens[x - 1]];  // (MAME always gives a shot's dots three columns)
		}
		if (wide == 1) {
			*to = first == rest ? first : together(first, rest);
		} else {
			to[0] = first;
			for (unsigned i = 1; i < wide; i++) {
				to[i] = rest;
			}
		}
	}
}

static void line(int y) {
	behindRow(y);
	mapRow(y, false);
	bool const own = look->shots == SHOTS_RESCUE || look->shots == SHOTS_DAMBUSTR;
	if (hw.old && look->shots) {
		shotsOld(y);
	}
	for (unsigned i = 0; i < look->lists; i++) {
		unsigned at = 4 * look->list[i];
		if (look->flags & LOOK_SPLIT) {
			at += (unsigned) (y + 15) >> 6 << 8;
		}
		spritesRow(y, video->objects + (at & 0x3FF));
	}
	if (!hw.old && look->shots) {
		if (own) {
			shotsOld(y);
		} else {
			shotsRow(y);
		}
	}
	if (look->back == BACK_DAMBUSTR && (video->damColors & 8)) {
		int const edge = 254 - video->damSplit;
		for (int x = 0; x <= edge; x++) {
			pens[x] = ARC_CLEAR;
		}
		mapRow(y, true);
	}
	rowOut(y);
}

void galaxianVideoTo(int to) {
	if (!hw.old) {
		for (; drawn < to && drawn < GALAXIAN_BOTTOM; drawn++) {
			line(drawn);
		}
	}
}

void galaxianVideoShow(void) {
	if (hw.old) {
		skyMake();
	}
	for (; drawn < GALAXIAN_BOTTOM; drawn++) {
		line(drawn);
	}
	drawn = GALAXIAN_TOP;
}
