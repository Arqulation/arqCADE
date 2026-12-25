/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/shuuz.cpp and offtwall.cpp (BSD-3-Clause). */

// The two boards of 1990 and 1991 with a VAD (atarivad.h) and a single map: one with an MSM6295 of its own and a ball, the other with a sound board,
// three dials and a chip that guards its program ("son of SLAPSTIC").

#include "atarichips.h"
#include "atarivad.h"

#include <string.h>

enum { WIDTH = 336, HEIGHT = 240, PROGRAM = 0x40000 };
// Words of the video memory
enum { MAP = 0, ENDS = 0xF80, BANDS = 0xFC0, KINDS = 0x1000, SPARE = 0x2000, OBJECTS = 0x4800, WORK = 0x4C00, VIDEO = 0x6000 };
enum { COLUMNS = 62, ROWS = 64, MAPS = 0x100, SHADOW = 0x200 };
enum { BLANKED = 410 };                        // the dot from which on the first program sees the blank of a line
// The guarded program: 32 KB in four parts, whose order the last read of a table decides
enum { GUARDED = 0x38000, PARTS = 0x2000, TABLE = 0x78, CHECKED = 0x3E000, CHECKER = 0x37000, SUM = 0x3FD210 };
enum { COPIES = 0x3FDE42, FULL = 38, WIDE = 8, ENTRY = 4, ENTRIES = 0x100 };  // how many objects its list has, which is filled up to so many columns

static struct {
	struct AtariVad vad;
	struct AtariChips chips;
	uint16_t ball;                             // its second direction, which was read with the first one
	uint8_t part, spare[5];                    // which part of the guarded program comes first
} board;
static struct {
	bool isGuarded;
	uint32_t table, verified;                  // where the guarded program has its table and a word that is checked
	uint16_t rom[PROGRAM / 2];
	struct ArcTiles tiles, sprites;
	struct AtariMo objects;
	const uint32_t* in[7];
	struct Oki6295Rom samples;
} hw;
static uint16_t pens[2][16][16];
static const struct AtariChipsWiring soundWiring = { .okiDots = 8, .okiHigh = true, .okiGain = 1.0, .fmGain = 1.0, .rom = &hw.samples };
static const struct AtariVadWiring wiring = { .ends = atari.video + ENDS };

// --- Memory ---

static void videoWrite(uint32_t at, uint16_t data, uint16_t mask) {
	if (at >= 0x3F4000) {
		unsigned const word = at >> 1 & 0xFFF;
		if (word < ENDS) {
			atariVadCell(&board.vad, &atari.video[MAP + word], &atari.video[KINDS + word], true, data, mask);
		} else {
			atariPut(&atari.video[word], data, mask);
		}
	} else if (at >= 0x3EFFC0) {
		atariVadWrite(&board.vad, at, data, mask);
	}
}

static uint16_t readBall(uint32_t at, uint16_t mask) {
	if (at >= 0x100000 && at < 0x101000) {
		return atariKeptRead(at);
	} else if (at >= 0x3EFFC0 && at < 0x3F0000) {
		return atariVadRead(&board.vad, at);
	}
	switch (at) {
	case 0x103000: {                           // (the ball stands an eighth of a turn away from the picture)
		int const x = (int8_t) *hw.in[0], y = (int8_t) *hw.in[1];
		board.ball = (uint16_t) (x - y);
		return (uint16_t) (x + y);
	}
	case 0x103002: return board.ball;
	case 0x105000: return (uint16_t) (*hw.in[2] & ~(atariBlank() || atariDot() > BLANKED ? 0x800u : 0));
	case 0x105002: return (uint16_t) *hw.in[3];
	case 0x106000:
		if (mask & 0xFF) {
			return atariOkiRead();
		}
		return 0;
	default: return 0;
	}
}
static void writeBall(uint32_t at, uint16_t data, uint16_t mask) {
	if (at >= 0x3E0000) {
		videoWrite(at, data, mask);
	} else if (at >= 0x100000 && at < 0x101000) {
		atariKeptWrite(at, data, mask);
	} else if (at >= 0x101000 && at < 0x102000) {
		atariKeptUnlock();
	} else if (at == 0x102000) {
		atariKick();
	} else if (at == 0x106000 && mask & 0xFF) {
		atariOkiWrite((uint8_t) data);
	}
}

static void partSet(void) {                    // the page with the words that are checked goes through read()
	for (uint32_t at = 0; at < PROGRAM - GUARDED; at += 0x1000) {
		uint32_t const from = GUARDED + ((at + board.part * PARTS) & (PROGRAM - GUARDED - 1));
		arc68kMap(&atariBus[0], GUARDED + at, GUARDED + at + 0xFFF, GUARDED + at == CHECKED ? NULL : &hw.rom[from / 2], NULL);
	}
}
// What the program reads at some places depends on where it runs: the instruction's address, for one that reads from a long address
static uint32_t runsAt(void) {
	return arc68kPc() - 8;
}
static void listFill(uint16_t* counts) {       // the list of objects gets more of them, which nobody sees, until they are so many columns
	uint16_t* const list = counts - ENTRIES;
	unsigned count = *counts >> 8, width = 0;
	for (unsigned i = 0; i < count && i < ENTRIES / ENTRY; i++) {
		width += 1 + (list[i * ENTRY + 1] >> 4 & 7);
	}
	if (width > FULL) {
		return;
	}
	for (; width <= FULL && count < ENTRIES / ENTRY; width += WIDE, count++) {
		list[count * ENTRY] = 42 * 8 << 7, list[count * ENTRY + 1] = 30 * 8 << 7 | (WIDE - 1) << 4, list[count * ENTRY + 2] = 0;
	}
	*counts = (uint16_t) (count << 8 | (*counts & 0xFF));
}
static uint16_t* workAt(uint32_t at) {
	return &atari.video[(at - 0x3F4000) / 2];
}
static uint16_t guardedRead(uint32_t at) {
	if (at >= GUARDED) {                       // (the page with the words that are checked)
		if (at < CHECKED + 4 && runsAt() > CHECKER - 8) {
			uint32_t const wanted = 0xAAAA5555u - ((uint32_t) *workAt(SUM) << 16 | *workAt(SUM + 2));
			return (uint16_t) (at & 2 ? wanted : wanted >> 16);
		}
		return hw.rom[(GUARDED | ((at + board.part * PARTS) & (PROGRAM - GUARDED - 1))) / 2];
	}
	if (at >= hw.table && at < hw.table + TABLE) {
		uint8_t const part = (uint8_t) ((at - hw.table) / 2 & 3);
		if (part != board.part) {
			board.part = part;
			partSet();
		}
	}
	return hw.rom[at / 2];
}

static uint16_t readGuarded(uint32_t at, uint16_t mask) {
	if (at < PROGRAM) {
		return guardedRead(at);
	} else if (at >= 0x3FD000) {
		if (at == COPIES && (runsAt() == 0x99F8 || runsAt() == 0x9992)) {
			listFill(workAt(at));
		}
		return *workAt(at) | (at == hw.verified && runsAt() >= 0x5C5E && runsAt() <= 0xC432 ? 0x100 : 0);
	} else if (at >= 0x120000 && at < 0x121000) {
		return atariKeptRead(at);
	} else if (at >= 0x3EFFC0 && at < 0x3F0000) {
		return atariVadRead(&board.vad, at);
	}
	switch (at) {
	case 0x260000: case 0x260002: case 0x260012: return (uint16_t) *hw.in[at >> 1 & 1 ? (at & 0x10 ? 3 : 1) : 0];
	case 0x260010: return (uint16_t) ((*hw.in[2] | 0xA0) & ~((atari.sound.commandWaits ? 0x20u : 0) | (atariBlank() ? 0x80u : 0)));
	case 0x260020: case 0x260022: case 0x260024: return (uint16_t) *hw.in[4 + (at >> 1 & 3)];
	case 0x260030: return atariSoundAnswer(mask);
	default: return 0;
	}
}
static void writeGuarded(uint32_t at, uint16_t data, uint16_t mask) {
	if (at >= 0x3E0000) {
		videoWrite(at, data, mask);
	} else if (at >= 0x120000 && at < 0x121000) {
		atariKeptWrite(at, data, mask);
	}
	switch (at) {
	case 0x260040: atariSoundCommand(data, mask); break;
	case 0x260050:
		if (mask & 0xFF) {
			atariSoundHold(!(data & 0x10), !(data & 0x10));
		}
		break;
	case 0x260060: atariKeptUnlock(); break;
	case 0x2A0000: atariKick(); break;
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
	unsigned const at = column * ROWS + row;
	uint16_t const data = atari.video[MAP + at];
	return (struct ArcCell) { data & (hw.isGuarded ? 0x7FFF : 0x3FFF), pens[hw.isGuarded][atari.video[KINDS + at] >> 8 & 0x0F], data >> 15, false };
}

#define OBJECTS_WIRING \
	.linked = true, .band = 8, .link = { 0xFF }, .tile = { 0, 0x7FFF }, .color = { 0, 0, 0x0F }, .x = { 0, 0, 0xFF80 }, .y = { 0, 0, 0, 0xFF80 }, \
	.width = { 0, 0, 0, 0x70 }, .height = { 0, 0, 0, 7 }, .flipX = { 0, 0x8000 }
static const struct AtariMoWiring ballObjects = { OBJECTS_WIRING }, guardedObjects = { OBJECTS_WIRING, .colors = 0x100 };

static void mixBall(uint16_t* to, uint16_t object) {  // (after the board's own chips' equations)
	uint16_t const map = *to;
	bool const isBack = map & 0x80;
	if ((map & 0xF0) != 0xF0 && isBack == ((object & 0xC0) == 0xC0)) {
		*to = object & 0x0E ? object & ATARI_COLOR : object & 1 ? map | SHADOW : map;
	}
}
static void draw(struct ArcCanvas* c, struct ArcCanvas* o) {
	const struct AtariVad* const v = &board.vad;
	struct AtariMoView const view = { .list = atari.video + OBJECTS, .bands = atari.video + BANDS, .x = v->objectsX, .y = v->objectsY };
	atariMoDraw(&hw.objects, &view, o);
	arcMap(c, &hw.tiles, COLUMNS, ROWS, atariVadLeft(v, &wiring, 0), v->y[0], false, false, tile);
	for (int i = c->top * WIDTH; i < c->bottom * WIDTH; i++) {
		if (o->dots[i] != ATARI_NO_OBJECT) {
			if (hw.isGuarded) {
				c->dots[i] = o->dots[i] & ATARI_COLOR;
			} else {
				mixBall(&c->dots[i], o->dots[i]);
			}
		}
	}
}

static void color(unsigned at, uint32_t* colors) {
	colors[at] = atariColor(atari.palette[at]);
}

static bool tilesLoad(struct ArcTiles* t, const char* tag, bool isTurned) {  // four bits of two dots' planes in every byte, in two halves
	const struct ArcMemory* const m = arcMemory(tag);
	if (!m || m->size < 0x40000) {
		return false;
	}
	uint32_t const half = m->size / 2 * 8;
	struct ArcLayout layout = { .width = 8, .height = 8, .planes = 4, .count = m->size / 32, .step = 128 };
	for (unsigned i = 0; i < 8; i++) {
		layout.x[i] = i + (i & 4), layout.y[i] = i * 16;
	}
	for (unsigned i = 0; i < 4; i++) {
		layout.plane[i] = (i & 1) * 4 + ((i >> 1 ^ isTurned) ? half : 0);
	}
	return arcTilesLoad(t, m, &layout);
}

// --- The board ---

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.sprites);
}

static void loaded(void) {
	atariVadLoaded(&board.vad);
	board.part &= 3;
	if (hw.isGuarded) {
		partSet();
	} else {
		atariChipsLoaded();
	}
}

static bool loadEither(bool isGuarded) {
	memset(&hw, 0, sizeof(hw));
	hw.isGuarded = isGuarded;
	if (!atariWords(hw.rom, "maincpu", PROGRAM) || !tilesLoad(&hw.tiles, isGuarded ? "sprites" : "tiles", isGuarded) ||
		!tilesLoad(&hw.sprites, "sprites", isGuarded)) {
		return false;
	}
	atariMoLoad(&hw.objects, isGuarded ? &guardedObjects : &ballObjects, &hw.sprites);
	for (unsigned i = 0; i < 2 * 16 * 16; i++) {
		pens[i / 256][i / 16 % 16][i % 16] = (uint16_t) (MAPS + i);
	}
	static const char* const names[2][7] = { { "TRACKX", "TRACKY", "SYSTEM", "BUTTONS" }, { "260000", "260002", "260010", "260012", "260020", "260022", "260024" } };
	for (unsigned i = 0; i < 7 && names[isGuarded][i]; i++) {
		hw.in[i] = arcPort(names[isGuarded][i]);
	}
	arc68kMap(&atariBus[0], 0, PROGRAM - 1, hw.rom, NULL);
	arc68kMap(&atariBus[0], 0x3E0000, 0x3E0FFF, atari.palette, atari.palette);
	arc68kMap(&atariBus[0], 0x3F4000, 0x3FFFFF, atari.video, NULL);
	arc68kMap(&atariBus[0], 0x3F6000, 0x3FFFFF, atari.video + KINDS, atari.video + KINDS);
	arcStatePart(&board, sizeof(board), loaded);
	if (isGuarded) {
		bool const isLater = !strcmp(arcGame.set->init, "offtwalc");
		hw.table = isLater ? 0x37ECA : 0x37EC2, hw.verified = isLater ? 0x3FDF24 : 0x3FDF1E;
		arc68kMap(&atariBus[0], CHECKER, CHECKER + 0xFFF, NULL, NULL);
		arc68kMap(&atariBus[0], 0x3FD000, 0x3FDFFF, NULL, atari.video + OBJECTS);
	} else {
		const struct ArcMemory* const oki = arcMemory("oki");
		if (!oki) {
			return false;
		}
		hw.samples = (struct Oki6295Rom) { oki->data, oki->size, oki->size };
		atariChipsLoad(&board.chips, &soundWiring);
	}
	arcWork = (struct ArcWork) { (uint8_t*) (atari.video + WORK), (VIDEO - WORK) * 2, 0x3FD800 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) atari.video, SPARE * 2, 0x3F4000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) (atari.video + SPARE), (OBJECTS - SPARE) * 2, 0x3F8000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) (atari.video + OBJECTS), (WORK - OBJECTS) * 2, 0x3FD000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) atari.palette, (isGuarded ? 0x800 : 0x400) * 2, 0x3E0000 };
	return true;
}
static bool loadBall(void) {
	return loadEither(false);
}
static bool loadGuarded(void) {
	return loadEither(true);
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	atariVadPower(&board.vad);
	if (hw.isGuarded) {
		partSet();
	} else {
		atariChipsPower();
	}
}
static void reset(void) {
	atariVadPower(&board.vad);
	if (!hw.isGuarded) {
		atariOkiReset();
	}
}

static void mix(int32_t* sums, unsigned n, int64_t frame) {
	if (!hw.isGuarded) {
		atariChipsMix(sums, n, frame);
	}
	atariVadFrame(&board.vad, frame);
}

static const struct AtariJsaWiring jsaWiring = {
	.kind = ATARI_JSA_III, .sides = ATARI_JSA_ONE, .noSamples = true, .gain = 1.0, .tested = tested, .answers = atariSoundAnswers, .asks = atariSoundAsks,
};
#define ALL \
	.pace = ATARI_PACE, .mame = ATARI_PACE_MAME, .dots = 14318181 / 2.0, .width = WIDTH, .height = HEIGHT, .lineDots = 456, .lines = 262, .mains = 1, \
	.kept = 0x800, .color = color, .draw = draw, .unload = unload, .power = power, .reset = reset, .every = 1, .line = line, .next = next, .happen = happen, \
	.mix = mix
const struct AtariMachine shuuzMachine = { .name = "shuuz", ALL, .palette = 0x400, .load = loadBall, .read = readBall, .write = writeBall };
const struct AtariMachine offtwallMachine = { .name = "offtwall", ALL, .palette = 0x800, .sound = &jsaWiring, .soundLevel = 6, .load = loadGuarded,
	.read = readGuarded, .write = writeGuarded };
