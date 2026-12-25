/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/relief.cpp (BSD-3-Clause). */

// The board of 1992 with a VAD (atarivad.h), two maps, objects of 32 colors, and two sound chips right at the main processor: a YM2413 and an MSM6295
// whose volumes the program sets.

#include "atarichips.h"
#include "atarivad.h"

#include <string.h>

enum { WIDTH = 336, HEIGHT = 240, PROGRAM = 0x80000, PARTS = 5 };
enum { SECOND = 0, FIRST = 0x1000, KINDS = 0x2000, OBJECTS = 0x3000, OBJECTS_END = 0x3400, ENDS = 0x4780, BANDS = 0x47C0, WORK = 0x4800, VIDEO = 0x8000 };  // words
enum { COLUMNS = 64, ROWS = 64, PALETTE = 0x800, MAPS = 0x200, FROM_SECOND = 0x4000 };
enum { SAMPLES = 0x20000, LOUD = 127, NOTES_LOUD = 15 };  // half of what the MSM6295 sees is one of eight parts of its ROM

static struct {
	struct AtariVad vad;
	struct AtariChips chips;
	uint8_t bank, notes, loud, spare[5];       // the samples' part, and the volumes: of the notes, and of everything
} board;
static struct {
	uint16_t rom[PROGRAM / 2];
	uint8_t samples[SAMPLES * 2];
	const uint8_t* parts;
	struct ArcTiles tiles, sprites;
	struct AtariMo objects;
	const uint32_t* in[4];
} hw;
static const struct Oki6295Rom samples = { hw.samples, sizeof(hw.samples), sizeof(hw.samples) };
static const struct AtariChipsWiring soundWiring = { .okiDots = 6, .fmDots = 2, .okiGain = 0.5, .fmGain = 1.0, .rom = &samples };
static uint16_t pens[2][16][16];
static const struct AtariVadWiring wiring = { .ends = atari.video + ENDS, .first = 0, .second = 4 };

// --- Sound ---

static void loudSet(void) {
	atariOkiLoud(board.loud, LOUD);
	atariFmLoud(board.loud * board.notes, LOUD * NOTES_LOUD);
}
static void bankSet(unsigned bank) {
	if (board.bank != bank) {
		board.bank = (uint8_t) bank;
		memcpy(hw.samples, hw.parts + bank * SAMPLES, SAMPLES);
	}
}

// --- Memory ---

static uint16_t read(uint32_t at, uint16_t mask) {
	at &= 0x3FFFFE;
	if (at >= 0x180000 && at < 0x181000) {     // (on the upper half of the bus)
		return (uint16_t) (atariKeptRead(at) << 8 | 0xFF);
	} else if (at >= 0x3EFFC0 && at < 0x3F0000) {
		return atariVadRead(&board.vad, at);
	}
	switch (at) {
	case 0x140010:
		if (mask & 0xFF) {
			return 0xFF00 | atariOkiRead();
		}
		return 0xFFFF;
	case 0x260000: case 0x260002: return (uint16_t) *hw.in[at >> 1 & 1];
	case 0x260010: {
		uint16_t const port = (uint16_t) ((*hw.in[2] | 0x80) & ~(atariBlank() ? 0x80u : 0));
		return port ^ (atariBlank() || atariLineBlank());
	}
	case 0x260012: return (uint16_t) *hw.in[3];
	default: return 0xFFFF;
	}
}

static void write(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0x3FFFFE;
	if (at >= 0x3F0000) {
		unsigned const word = at >> 1 & 0x7FFF;
		bool const isFirst = word >= FIRST;
		atariVadCell(&board.vad, &atari.video[word], &atari.video[KINDS + word % FIRST], !isFirst, data, mask);
		return;
	} else if (at >= 0x3EFFC0) {
		atariVadWrite(&board.vad, at, data, mask);
		return;
	} else if (at >= 0x180000 && at < 0x181000) {
		atariKeptWrite(at, data >> 8, mask >> 8);
		return;
	}
	switch (at) {
	case 0x140000: case 0x140002:
		if (mask & 0xFF) {
			atariFmWrite(at >> 1 & 1, (uint8_t) data);
		}
		break;
	case 0x140010:
		if (mask & 0xFF) {
			atariOkiWrite((uint8_t) data);
		}
		break;
	case 0x140020:
		if (mask & 0xFF) {
			board.loud = data & LOUD;
			loudSet();
		}
		break;
	case 0x140030: {
		unsigned bank = board.bank;
		if (mask & 0xFF) {
			board.notes = data >> 1 & NOTES_LOUD;
			loudSet();
			bank = (bank & 4) | (data >> 6 & 3);
		}
		bank = mask & 0xFF00 ? (bank & 3) | (data >> 6 & 4) : bank;
		atariOkiTo();
		bankSet(bank);
		break;
	}
	case 0x1C0030: atariKeptUnlock(); break;
	case 0x2A0000: atariKick(); break;
	default: break;
	}
}

static int64_t next(void) {
	return board.vad.asking;
}
static void happen(int64_t now) {
	(void) now;
	atariVadAsked(&board.vad);
	atariAsk(0, 4, true);
}
static void line(int now) {
	atariVadLine(&board.vad, &wiring, now);
}

// --- Picture ---

static struct ArcCell tile(unsigned column, unsigned row) {
	unsigned const at = column * ROWS + row;
	uint16_t const data = atari.video[FIRST + at];
	return (struct ArcCell) { data & 0x7FFF, pens[0][atari.video[KINDS + at] & 0x0F], data >> 15, false };
}
static struct ArcCell tileSecond(unsigned column, unsigned row) {
	unsigned const at = column * ROWS + row;
	uint16_t const data = atari.video[SECOND + at];
	return (struct ArcCell) { data & 0x7FFF, pens[1][atari.video[KINDS + at] >> 8 & 0x0F], data >> 15, false };
}

static const struct AtariMoWiring objectsWiring = {
	.linked = true, .band = 8, .colors = 0x100, .link = { 0xFF }, .tile = { 0, 0x7FFF }, .color = { 0, 0, 0x0F }, .x = { 0, 0, 0xFF80 }, .y = { 0, 0, 0, 0xFF80 },
	.width = { 0, 0, 0, 0x70 }, .height = { 0, 0, 0, 7 }, .flipX = { 0, 0x8000 },
};

static bool isSeen(uint16_t object, uint16_t map) {  // (after the board's own chips' equations: some colors stand before the second map)
	if (map & FROM_SECOND) {
		return (object & 0x0F && (object & 0xE0) == 0xE0) || (object & 0xF0) == 0xE0;
	}
	return object & 0x0F || !(object & 0x10) || (object & 0xF0) == 0xE0;
}
static void draw(struct ArcCanvas* c, struct ArcCanvas* o) {
	const struct AtariVad* const v = &board.vad;
	struct AtariMoView const view = { .list = atari.video + OBJECTS, .bands = atari.video + BANDS, .x = v->objectsX, .y = v->objectsY };
	atariMoDraw(&hw.objects, &view, o);
	arcMap(c, &hw.tiles, COLUMNS, ROWS, atariVadLeft(v, &wiring, 0), v->y[0], false, false, tile);
	arcMap(c, &hw.tiles, COLUMNS, ROWS, atariVadLeft(v, &wiring, 1), v->y[1], false, false, tileSecond);
	for (int i = c->top * WIDTH; i < c->bottom * WIDTH; i++) {
		uint16_t const object = o->dots[i], map = c->dots[i];
		c->dots[i] = (object != ATARI_NO_OBJECT && isSeen(object, map) ? object : map) & ATARI_COLOR;
	}
}

static void color(unsigned at, uint32_t* colors) {
	colors[at] = atariColor(atari.palette[at]);
}

static bool tilesLoad(void) {                  // of every two bytes the first is of the maps' tiles and the second of the objects', which have a plane more
	const struct ArcMemory* const m = arcMemory("gfx");
	if (!m || m->size < 0x280000) {
		return false;
	}
	uint32_t const part = m->size / PARTS;
	struct ArcLayout maps = { .width = 8, .height = 8, .planes = 4, .count = part / 16, .step = 128 }, objects = maps;
	objects.planes = PARTS;
	for (unsigned i = 0; i < 8; i++) {
		maps.x[i] = i, objects.x[i] = 8 + i;
		maps.y[i] = objects.y[i] = i * 16;
	}
	for (unsigned i = 0; i < PARTS; i++) {
		objects.plane[i] = (PARTS - 1 - i) * part * 8;
		maps.plane[i] = i < 4 ? (3 - i) * part * 8 : 0;
	}
	return arcTilesLoad(&hw.tiles, m, &maps) && arcTilesLoad(&hw.sprites, m, &objects);
}

// --- The board ---

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.sprites);
}

static void loaded(void) {
	atariVadLoaded(&board.vad);
	atariChipsLoaded();
	board.bank &= 7, board.notes &= NOTES_LOUD, board.loud &= LOUD;
	memcpy(hw.samples, hw.parts + board.bank * SAMPLES, SAMPLES);
}

static bool load(void) {
	memset(&hw, 0, sizeof(hw));
	const struct ArcMemory* const oki = arcMemory("oki");
	if (!atariWords(hw.rom, "maincpu", PROGRAM) || !tilesLoad() || !oki || oki->size < 8 * SAMPLES) {
		return false;
	}
	hw.parts = oki->data;
	memcpy(hw.samples + SAMPLES, oki->data + SAMPLES, SAMPLES);
	atariMoLoad(&hw.objects, &objectsWiring, &hw.sprites);
	for (unsigned i = 0; i < 2 * 16 * 16; i++) {
		pens[i / 256][i / 16 % 16][i % 16] = i < 256 ? (uint16_t) (MAPS + i) : i % 16 ? (uint16_t) (i % 256 | FROM_SECOND) : ARC_CLEAR;
	}
	static const char* const names[4] = { "260000", "260002", "260010", "260012" };
	for (unsigned i = 0; i < 4; i++) {
		hw.in[i] = arcPort(names[i]);
	}
	for (uint32_t mirror = 0; mirror < 0x1000000; mirror += 0x400000) {
		arc68kMap(&atariBus[0], mirror, mirror + PROGRAM - 1, hw.rom, NULL);
		arc68kMap(&atariBus[0], mirror + 0x3E0000, mirror + 0x3E0FFF, atari.palette, atari.palette);
		arc68kMap(&atariBus[0], mirror + 0x3F0000, mirror + 0x3FFFFF, atari.video, NULL);
		arc68kMap(&atariBus[0], mirror + 0x3F4000, mirror + 0x3FFFFF, atari.video + KINDS, atari.video + KINDS);
	}
	arcStatePart(&board, sizeof(board), loaded);
	atariChipsLoad(&board.chips, &soundWiring);
	arcWork = (struct ArcWork) { (uint8_t*) (atari.video + WORK), (VIDEO - WORK) * 2, 0x3F9000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) atari.video, OBJECTS * 2, 0x3F0000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) (atari.video + OBJECTS), (OBJECTS_END - OBJECTS) * 2, 0x3F6000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) (atari.video + OBJECTS_END), (WORK - OBJECTS_END) * 2, 0x3F6800 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) atari.palette, PALETTE * 2, 0x3E0000 };
	return true;
}

static void reset(void) {
	atariVadPower(&board.vad);
	atariOkiReset();
	atariFmReset();
	board.notes = NOTES_LOUD, board.loud = LOUD;
	loudSet();
	bankSet(0);
}
static void power(void) {
	memset(&board, 0, sizeof(board));
	board.bank = 0xFF;
	atariChipsPower();
}

static void mix(int32_t* sums, unsigned n, int64_t frame) {
	atariChipsMix(sums, n, frame);
	atariVadFrame(&board.vad, frame);
}

const struct AtariMachine reliefMachine = {
	.name = "relief", .pace = ATARI_PACE, .mame = ATARI_PACE_MAME, .dots = 14318181 / 2.0, .width = WIDTH, .height = HEIGHT, .lineDots = 456, .lines = 262,
	.mains = 1, .kept = 0x800, .open = 0xFFFF, .palette = PALETTE, .color = color, .draw = draw, .load = load, .read = read, .write = write, .unload = unload,
	.power = power, .reset = reset, .every = 1, .line = line, .next = next, .happen = happen, .mix = mix,
};
