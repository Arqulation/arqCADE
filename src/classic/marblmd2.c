/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/marblmd2.cpp (BSD-3-Clause). */

// A board of 1991 that was never sold: batman's chips with one map only, whose tiles have a byte a dot. The highest bit of a dot says that it stands before
// most objects.

#include "atarivad.h"

#include <string.h>

enum { WIDTH = 336, HEIGHT = 240, PROGRAM = 0x80000, WORK = 0x2000, PALETTE = 0x200 };
enum { MAP = 0x4000, OBJECTS = 0x5000, ENDS = 0x5F80, BANDS = 0x5FC0, VIDEO = 0x6000 };  // words of the memory at 7D0000
enum { COLUMNS = 64, ROWS = 64, BEFORE = 0x80 };

static struct {
	struct AtariVad vad;
	uint16_t latch, spare[3];
} board;
static struct {
	uint16_t rom[PROGRAM / 2];
	struct ArcTiles tiles, sprites;
	struct AtariMo objects;
	const uint32_t* in[5];
} hw;
static const struct AtariVadWiring wiring = { .ends = atari.video + ENDS, .first = 4, .second = 4 };

// --- Memory ---

static uint16_t read(uint32_t at, uint16_t mask) {
	if (at >= 0x7C0000 && at < 0x7C0400) {
		return atari.palette[at >> 1 & (PALETTE - 1)];
	} else if (at >= 0x7CFFC0 && at < 0x7D0000) {
		return atariVadRead(&board.vad, at);
	} else if (at >= 0x601000 && at < 0x602000) {
		return atariKeptRead(at);
	}
	switch (at) {
	case 0x600000: case 0x600002: return (uint16_t) *hw.in[at >> 1 & 1];
	case 0x600010:
		return (uint16_t) ((*hw.in[2] & 0xFF4F) | (atari.sound.answerWaits ? 0 : 0x10) | (atari.sound.commandWaits ? 0 : 0x20) | (atariBlank() ? 0 : 0x80));
	case 0x600012: return (uint16_t) *hw.in[3];
	case 0x600020: return (uint16_t) *hw.in[4];
	case 0x600030: return atariSoundAnswer(mask);
	default: return 0;
	}
}

static void write(uint32_t at, uint16_t data, uint16_t mask) {
	if (at >= 0x7C0000 && at < 0x7C0400) {
		if (mask & 0xFF00) {
			atari.palette[at >> 1 & (PALETTE - 1)] = data & 0xFF00;
		}
		return;
	} else if (at >= 0x7CFFC0 && at < 0x7D0000) {
		atariVadWrite(&board.vad, at, data, mask);
		return;
	} else if (at >= 0x601000 && at < 0x602000) {
		atariKeptWrite(at, data, mask);
		return;
	}
	switch (at) {
	case 0x600040: atariSoundCommand(data, mask); break;
	case 0x600050:
		atariPut(&board.latch, data, mask);
		atariSoundHold(!(board.latch & 0x10), false);
		break;
	case 0x600060: atariKeptUnlock(); break;
	default: break;
	}
}

static bool tested(void) {
	return !(*hw.in[2] & 0x40);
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
	uint16_t const data = atari.video[MAP + column * ROWS + row];
	return (struct ArcCell) { data & 0x3FFF, atariPens, data >> 15, false };
}

static const struct AtariMoWiring objectsWiring = {
	.linked = true, .band = 8, .link = { 0x3FF }, .tile = { 0, 0x7FFF }, .color = { 0, 0, 0x0F }, .x = { 0, 0, 0xFF80 }, .y = { 0, 0, 0, 0xFF80 },
	.width = { 0, 0, 0, 0x70 }, .height = { 0, 0, 0, 7 }, .flipX = { 0, 0x8000 }, .priority = { 0, 0, 0x70 },
};

static void draw(struct ArcCanvas* c, struct ArcCanvas* o) {
	const struct AtariVad* const v = &board.vad;
	struct AtariMoView const view = { .list = atari.video + OBJECTS, .bands = atari.video + BANDS, .x = v->objectsX, .y = v->objectsY };
	atariMoDraw(&hw.objects, &view, o);
	arcMap(c, &hw.tiles, COLUMNS, ROWS, atariVadLeft(v, &wiring, 0), v->y[0], false, false, tile);
	for (int i = c->top * WIDTH; i < c->bottom * WIDTH; i++) {
		uint16_t const object = o->dots[i], map = c->dots[i];
		if (object == ATARI_NO_OBJECT || (map & BEFORE && !(object & BEFORE))) {
			c->dots[i] = map & 0x7F;
		} else {
			c->dots[i] = (object | BEFORE) & 0xFF;
		}
	}
}

static void color(unsigned at, uint32_t* colors) {  // (each half of a color is a word's upper half)
	colors[at / 2] = atariColor((uint16_t) (atari.palette[at & ~1u] | atari.palette[at | 1] >> 8));
}

static bool tilesLoad(void) {
	const struct ArcMemory *const maps = arcMemory("tiles"), *const objects = arcMemory("sprites");
	if (!maps || !objects) {
		return false;
	}
	uint32_t const half = maps->size / 2, part = objects->size / 2;
	struct ArcLayout m = { .width = 8, .height = 8, .planes = 8, .count = half / 32, .step = 256 };
	struct ArcLayout s = { .width = 8, .height = 8, .planes = 4, .count = part / 16, .step = 128, .plane = { 0, 1, 2, 3 } };
	for (unsigned i = 0; i < 8; i++) {
		m.plane[i] = i, m.x[i] = (i & 1) * half * 8 + (i >> 1) * 8, m.y[i] = i * 32;
		s.x[i] = (i & 2 ? 0 : part * 8) + (i & 4) * 2 + (i & 1) * 4, s.y[i] = i * 16;
	}
	return arcTilesLoad(&hw.tiles, maps, &m) && arcTilesLoad(&hw.sprites, objects, &s);
}

// --- The board ---

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.sprites);
}

static void loaded(void) {
	atariVadLoaded(&board.vad);
}

static bool load(void) {
	static const char* const names[5] = { "600000", "600002", "600010", "600012", "600020" };
	memset(&hw, 0, sizeof(hw));
	if (!atariWords(hw.rom, "maincpu", PROGRAM) || !tilesLoad()) {
		return false;
	}
	atariMoLoad(&hw.objects, &objectsWiring, &hw.sprites);
	for (unsigned i = 0; i < 5; i++) {
		hw.in[i] = arcPort(names[i]);
	}
	arc68kMap(&atariBus[0], 0x000000, PROGRAM - 1, hw.rom, NULL);
	arc68kMap(&atariBus[0], 0x7D0000, 0x7DBFFF, atari.video, atari.video);
	arc68kMap(&atariBus[0], 0x7F8000, 0x7FBFFF, atari.ram, atari.ram);
	arcStatePart(&board, sizeof(board), loaded);
	arcWork = (struct ArcWork) { (uint8_t*) atari.ram, WORK * 2, 0x7F8000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) atari.video, MAP * 2, 0x7D0000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) (atari.video + MAP), (OBJECTS - MAP) * 2, 0x7D8000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) (atari.video + OBJECTS), (VIDEO - OBJECTS) * 2, 0x7DA000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) atari.palette, PALETTE * 2, 0x7C0000 };
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
}
static void reset(void) {
	atariVadPower(&board.vad);
}
static void mix(int32_t* sums, unsigned n, int64_t frame) {  // (nothing to hear: its times go on to the next frame)
	(void) sums, (void) n;
	atariVadFrame(&board.vad, frame);
}

static const struct AtariJsaWiring soundWiring = {
	.kind = ATARI_JSA_III, .sides = ATARI_JSA_ONE, .gain = 1.0, .tested = tested, .answers = atariSoundAnswers, .asks = atariSoundAsks,
};
const struct AtariMachine marblmd2Machine = {
	.name = "marblmd2", .pace = { .second = 14318181ll * 4, .dot = 8, .main = 4, .sound = 32 },
	.mame = { .second = 14318181ll * 7159090, .dot = 14318181, .main = 7159090, .sound = 57272740 }, .dots = 14318181 / 2.0,
	.width = WIDTH, .height = HEIGHT, .lineDots = 456, .lines = 262, .mains = 1, .kept = 0x800, .sound = &soundWiring, .soundLevel = 6,
	.palette = PALETTE, .color = color, .draw = draw, .load = load, .read = read, .write = write, .unload = unload, .power = power, .reset = reset,
	.every = 1, .line = line, .next = next, .happen = happen, .mix = mix,
};
