/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/rampart.cpp and arcadecl.cpp (BSD-3-Clause). */

// The board of 1990 without a map of tiles: the program draws the picture itself, a byte a dot, and only the objects are the board's. The two that were never
// sold have the same parts at other places, a processor twice as fast and no YM2413; one of them has no objects either.

#include "atarichips.h"
#include "atarigen.h"

#include <string.h>

enum { WIDTH = 336, HEIGHT = 240, LEFT = 12, PROGRAM = 0x100000, GUARDED = 0x40000, PICTURE = 0x10000, ROW = 256, PALETTE = 0x400, PADS = 4 };
enum { OBJECTS = 0, WORK = 0x400, BANDS = 0x1FA0, VIDEO = 0x8000 };  // words of the memory at 3E0000
enum { OBJECT_COLORS = 0x100, SAMPLES = 0x40000, LOUD = 31, NOTES_LOUD = 7 };

static struct {
	struct AtariChips chips;
	uint16_t picture[PICTURE];
} board;
static struct {
	bool hasObjects;
	uint16_t rom[PROGRAM / 2];
	struct ArcTiles sprites;
	struct AtariMo objects;
	struct AtariGuard guard;
	struct Oki6295Rom samples;
	const uint32_t *in[4], *third, *ball[PADS];
} hw;

static uint16_t bytesRead(uint32_t at) {       // of the palette, whose bytes are each a word's upper half
	return atari.palette[at >> 1 & (PALETTE - 1)];
}
static void bytesWrite(uint32_t at, uint16_t data, uint16_t mask) {
	if (mask & 0xFF00) {
		atari.palette[at >> 1 & (PALETTE - 1)] = data & 0xFF00;
	}
}

// --- The memory of rampart: most of it is seen at many places ---

static uint16_t readFirst(uint32_t at, uint16_t mask) {
	(void) mask;
	at &= 0x7FFFFE;
	uint32_t const place = at & ~0x019800u;
	if (place >= 0x3C0000 && place < 0x3C0800) {
		return bytesRead(at);
	} else if (place >= 0x500000 && place < 0x500800) {
		return atariKeptRead(at);
	}
	uint8_t const third = (uint8_t) *hw.third;  // (its two buttons are each wired to two places)
	switch (at & ~0x019FF8u) {
	case 0x460000: case 0x460002: case 0x460004: case 0x460006: return mask & 0xFF00 ? (uint16_t) (atariOkiRead() << 8) : 0;
	case 0x640000: case 0x640004:
		return (uint16_t) (((*hw.in[0] & 0xF7FF) | (atariBlank() ? 0x800 : 0)) & ~((third & 1u) * 0x401) & ~(third & 2u));
	case 0x640002: case 0x640006: return (uint16_t) (*hw.in[1] & ~((third >> 1 & 1u) * 0x400));
	case 0x6C0000: case 0x6C0002: case 0x6C0004: case 0x6C0006: return (uint16_t) *hw.ball[at >> 1 & 3];
	default: return 0;
	}
}

static void latchWrite(uint8_t data) {
	atariOkiLoud(data >> 5 & 1, 1);
	if (!(data & 0x10)) {
		atariOkiReset();
	}
	atariFmLoud(data >> 1 & NOTES_LOUD, NOTES_LOUD);
	if (!(data & 1)) {
		atariFmReset();
	}
}

static void writeFirst(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0x7FFFFE;
	uint32_t const place = at & ~0x019800u;
	if (place >= 0x3C0000 && place < 0x3C0800) {
		bytesWrite(at, data, mask);
		return;
	} else if (place >= 0x500000 && place < 0x500800) {
		atariKeptWrite(at, data, mask);
		return;
	}
	switch (at & ~0x019FFEu) {
	case 0x460000:
		if (mask & 0xFF00) {
			atariOkiWrite(data >> 8);
		}
		break;
	case 0x480000:
		if (mask & 0xFF00) {
			atariFmWrite(at >> 1 & 1, data >> 8);
		}
		break;
	case 0x640000:
		if (mask & 0xFF) {
			latchWrite((uint8_t) data);
		}
		break;
	default:
		switch (at & 0x7E6000) {               // (at one address in four of those that the others have)
		case 0x5A6000: atariKeptUnlock(); break;
		case 0x726000: atariKick(); break;
		case 0x7E6000: atariAsk(0, 4, false); break;
		default: break;
		}
		break;
	}
}

// --- That of the other two ---

static uint16_t readSecond(uint32_t at, uint16_t mask) {
	if (at >= 0x3C0000 && at < 0x3C0800) {
		return bytesRead(at);
	} else if (at >= 0x641000 && at < 0x641400) {
		return atariKeptRead(at);
	}
	switch (at) {
	case 0x640000: case 0x640002: return (uint16_t) *hw.in[at >> 1 & 1];
	case 0x640010: return (uint16_t) ((*hw.in[2] & 0xFF7F) | (atariBlank() ? 0x80 : 0));
	case 0x640012: return (uint16_t) *hw.in[3];
	case 0x640020: case 0x640022: case 0x640024: case 0x640026: return (uint16_t) *hw.ball[at >> 1 & 3];
	case 0x642000: return mask & 0xFF00 ? (uint16_t) (atariOkiRead() << 8) : 0;
	default: return 0;
	}
}

static void writeSecond(uint32_t at, uint16_t data, uint16_t mask) {
	if (at >= 0x3C0000 && at < 0x3C0800) {
		bytesWrite(at, data, mask);
	} else if (at >= 0x641000 && at < 0x641400) {
		atariKeptWrite(at, data, mask);
	} else if (at >= 0x640040 && at < 0x640050 && mask & 0xFF) {
		atariOkiBank((data >> 7 & 1u) * SAMPLES);
		atariOkiLoud(data & LOUD, LOUD);
	} else if (at >= 0x640060 && at < 0x640070) {
		atariKeptUnlock();
	} else if (at == 0x642000 && mask & 0xFF00) {
		atariOkiWrite(data >> 8);
	} else if (at >= 0x646000 && at < 0x647000) {
		atariAsk(0, 4, false);
	} else if (at >= 0x647000 && at < 0x648000) {
		atariKick();
	}
}

static void line(int now) {
	if (!(now & 32)) {
		atariAsk(0, 4, true);
	}
}

// --- Picture ---

static const struct AtariMoWiring objectsBands = {
	.linked = true, .band = 8, .colors = OBJECT_COLORS, .link = { 0xFF }, .tile = { 0, 0x7FFF }, .color = { 0, 0, 0x0F }, .x = { 0, 0, 0xFF80 },
	.y = { 0, 0, 0, 0xFF80 }, .width = { 0, 0, 0, 0x70 }, .height = { 0, 0, 0, 7 }, .flipX = { 0, 0x8000 },
};
static const struct AtariMoWiring objectsList = {
	.linked = true, .colors = OBJECT_COLORS, .link = { 0xFF }, .tile = { 0, 0x7FFF }, .color = { 0, 0, 0x0F }, .x = { 0, 0, 0xFF80 },
	.y = { 0, 0, 0, 0xFF80 }, .width = { 0, 0, 0, 0x70 }, .height = { 0, 0, 0, 7 }, .flipX = { 0, 0x8000 },
};

static void draw(struct ArcCanvas* c, struct ArcCanvas* o) {
	for (int y = c->top; y < c->bottom; y++) {
		const uint16_t* const from = &board.picture[y * ROW + 2];
		uint16_t* const to = c->dots + y * WIDTH;
		for (int x = 0; x < WIDTH / 2; x++) {
			to[2 * x] = from[x] >> 8, to[2 * x + 1] = from[x] & 0xFF;
		}
	}
	if (hw.hasObjects) {
		struct AtariMoView const view = { .list = atari.video + OBJECTS, .bands = atari.video + BANDS, .x = -LEFT, .y = hw.guard.rom ? 0 : 0x110, .left = LEFT };
		atariMoDraw(&hw.objects, &view, o);
		for (int i = c->top * WIDTH; i < c->bottom * WIDTH; i++) {
			c->dots[i] = o->dots[i] != ATARI_NO_OBJECT ? o->dots[i] : c->dots[i];
		}
	}
}

static void color(unsigned at, uint32_t* colors) {
	colors[at / 2] = atariColor((uint16_t) (atari.palette[at & ~1u] | atari.palette[at | 1] >> 8));
}

// --- The boards ---

static void unload(void) {
	arcTilesFree(&hw.sprites);
}
static void loaded(void) {
	atariChipsLoaded();
}

static bool loadAny(const struct AtariChipsWiring* sound, const char* sprites) {
	const struct ArcMemory* const oki = arcMemory("oki");
	memset(&hw, 0, sizeof(hw));
	if (!atariWords(hw.rom, "maincpu", PROGRAM) || !oki || oki->size < SAMPLES || (sprites && !atariPackedLoad(&hw.sprites, sprites))) {
		return false;
	}
	hw.hasObjects = sprites != NULL;
	hw.samples = (struct Oki6295Rom) { oki->data, oki->size, 0 };
	arcStatePart(&board, sizeof(board), loaded);
	atariChipsLoad(&board.chips, sound);
	arcWork = (struct ArcWork) { (uint8_t*) (atari.video + WORK), (VIDEO - WORK) * 2, 0x3E0800 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) (atari.video + OBJECTS), (WORK - OBJECTS) * 2, 0x3E0000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.picture, sizeof(board.picture), 0x200000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) atari.palette, PALETTE * 2, 0x3C0000 };
	return true;
}

static const struct AtariChipsWiring soundFirst = { .okiDots = 6, .fmDots = 2, .okiGain = 0.6, .fmGain = 1.0, .rom = &hw.samples };
static const struct AtariChipsWiring soundSecond = { .okiDots = 6, .okiGain = 1.0, .fmGain = 1.0, .rom = &hw.samples };

static bool loadFirst(void) {
	static const char* const balls[PADS] = { "TRACK0", "TRACK1", "TRACK2", "TRACK3" };
	if (!loadAny(&soundFirst, "gfx")) {
		return false;
	}
	atariMoLoad(&hw.objects, &objectsBands, &hw.sprites);
	hw.in[0] = arcPort("IN0"), hw.in[1] = arcPort("IN1"), hw.third = arcPort("P3");
	for (unsigned i = 0; i < PADS; i++) {
		hw.ball[i] = arcPort(balls[i]);
	}
	for (uint32_t high = 0; high < 0x1000000; high += 0x800000) {
		arc68kMap(&atariBus[0], high, high + PROGRAM - 1, hw.rom, NULL);
		arc68kMap(&atariBus[0], high + 0x200000, high + 0x21FFFF, board.picture, board.picture);
		arc68kMap(&atariBus[0], high + 0x3E0000, high + 0x3EFFFF, atari.video, atari.video);
		arc68kMap(&atariBus[0], high + 0x3F0000, high + 0x3FFFFF, atari.video, atari.video);
	}
	hw.guard = (struct AtariGuard) { { .chip = 118, .start = 0x140000, .end = 0x147FFF, .mirror = 0xC38000, .isWide = true }, hw.rom + GUARDED / 2, 0x2000 };
	atariGuard(&hw.guard);
	return true;
}

static bool loadSecond(const char* sprites) {
	static const char* const names[4] = { "PLAYER1", "PLAYER2", "STATUS", "COIN" };
	static const char* const balls[PADS] = { "TRACKX2", "TRACKY2", "TRACKX1", "TRACKY1" };
	if (!loadAny(&soundSecond, sprites)) {
		return false;
	}
	atariMoLoad(&hw.objects, &objectsList, &hw.sprites);
	for (unsigned i = 0; i < PADS; i++) {
		hw.in[i] = arcPort(names[i]), hw.ball[i] = arcPort(balls[i]);
	}
	arc68kMap(&atariBus[0], 0, PROGRAM - 1, hw.rom, NULL);
	arc68kMap(&atariBus[0], 0x200000, 0x21FFFF, board.picture, board.picture);
	arc68kMap(&atariBus[0], 0x3E0000, 0x3EFFFF, atari.video, atari.video);
	return true;
}
static bool loadObjects(void) {
	return loadSecond("gfx1");
}
static bool loadPlain(void) {
	return loadSecond(NULL);
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	atariChipsPower();
}
static void reset(void) {
	atariOkiReset();
	atariFmReset();
}

#define ALL \
	.dots = 14318181 / 2.0, .width = WIDTH, .height = HEIGHT, .lineDots = 456, .lines = 262, .mains = 1, .palette = PALETTE, .color = color, .draw = draw, \
	.unload = unload, .power = power, .reset = reset, .every = 32, .line = line, .mix = atariChipsMix
#define FASTER \
	.pace = { .second = 14318181ll * 4, .dot = 8, .main = 4, .sound = 32 }, \
	.mame = { .second = 14318181ll * 7159090, .dot = 14318181, .main = 7159090, .sound = 57272740 }, .kept = 0x200, .read = readSecond, .write = writeSecond
const struct AtariMachine rampartMachine = { .name = "rampart", ALL, .pace = ATARI_PACE, .mame = ATARI_PACE_MAME, .dog = 8, .kept = 0x800,
	.load = loadFirst, .read = readFirst, .write = writeFirst };
const struct AtariMachine arcadeclMachine = { .name = "arcadecl", ALL, FASTER, .load = loadObjects };
const struct AtariMachine sparkzMachine = { .name = "sparkz", ALL, FASTER, .isPlain = true, .load = loadPlain };
