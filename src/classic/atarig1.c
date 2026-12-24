/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/atarig1.cpp and atarig1_v.cpp (BSD-3-Clause). */

// Atari's G1 board of 1990: one map, letters, and objects of any size (atarirle.h). The columns of the letters' map that aren't seen have two words for
// every line: how far the map stands to the left and up there, and which of its tiles it has.

#include "../adc0808.h"
#include "atarirle.h"

#include <string.h>

enum { WIDTH = 336, HEIGHT = 240, PROGRAM = 0x80000, BANK = 0x2000, PALETTE = 0x500 };
enum { LIST = 0, WORK = 0x800, COMMAND = 0x1000, MAP = 0x2000, LETTERS = 0x3000, REST = 0x3800, VIDEO = 0x8000 };  // words of the memory at FF0000
enum { COLUMNS = 64, ROWS = 64, LETTER_ROWS = 32, ORDERS = 48, SCROLLS = 0x1FF, MAP_COLORS = 0x300, LETTER_COLORS = 0x100 };
enum { ADC_CLOCK = 8, ADC_FIRST = 2, STICKS = 3 };

static struct {
	struct AtariRle objects;
	struct Adc0808 adc;
	uint16_t x, y;
	uint8_t tiles;                             // which of the map's
	uint8_t bank, primed, spare;               // of the program, on the board without a SLAPSTIC
} board;
static struct {
	bool hasAdc, isCopy;
	uint32_t guarded;                          // where the program has four banks
	int further;                               // how much the map stands to the left at a scroll of 0
	uint16_t rom[PROGRAM / 2];
	struct ArcTiles tiles, letters;
	struct AtariGuard guard;
	const uint32_t *in[2], *stick[STICKS];
} hw;
static uint16_t letterPens[16][16];

// --- Sticks ---

static int64_t adcClocks(unsigned clocks) {
	return (int64_t) clocks * ADC_CLOCK * 2 * atariPace()->main;
}
static int64_t next(void) {
	return board.adc.busy ? board.adc.done : ATARI_NEVER;
}
static void happen(int64_t now) {
	(void) now;
	adc0808Done(&board.adc, board.adc.input < STICKS ? (uint8_t) *hw.stick[board.adc.input] : 0xFF);
}

// --- Memory ---

static uint16_t bankedRead(uint32_t at) {      // the copy has a simple circuit in place of the SLAPSTIC
	static const uint8_t switches[4] = { 0x42, 0x52, 0x62, 0x72 };
	uint16_t const data = hw.rom[(hw.guarded + board.bank * BANK + (at & (BANK - 1))) >> 1];
	unsigned const word = at >> 1 & 0x3FFF;
	if (!word) {
		board.primed = 1;
	} else if (board.primed) {
		for (uint8_t i = 0; i < 4; i++) {
			if (word == switches[i]) {
				board.bank = i, board.primed = 0;
			}
		}
	}
	return data;
}

static uint16_t read(uint32_t at, uint16_t mask) {
	if (at >= 0xFD8000 && at < 0xFE0000) {
		return atariKeptRead(at);
	} else if (hw.isCopy && at >= hw.guarded && at < hw.guarded + 4 * BANK) {
		return bankedRead(at);
	} else if (at >= 0xFE8000 && at < 0xFE8A00) {
		return atari.palette[at >> 1 & 0x7FF];
	}
	switch (at) {
	case 0xFC0000: {
		unsigned value = (*hw.in[0] & 0x6FFF) | (atari.sound.commandWaits ? 0 : 0x1000) | (atariBlank() ? 0x8000 : 0);
		if (hw.hasAdc) {
			bool const converts = board.adc.busy && atariNow() >= board.adc.done - adcClocks(ADC0808_CLOCKS - ADC_FIRST);
			value = (value & 0xDFFF) | (converts ? 0 : 0x2000);
		}
		return (uint16_t) value;
	}
	case 0xFC8000: case 0xFC8002: case 0xFC8004: case 0xFC8006:
		return hw.hasAdc ? (uint16_t) (adc0808Read(&board.adc) << 8) : (uint16_t) *hw.in[1];
	case 0xFD0000: return (uint16_t) (atariSoundAnswer(mask >> 8) << 8);
	default: return 0;
	}
}

static void write(uint32_t at, uint16_t data, uint16_t mask) {
	if (at >= 0xFF2000 && at < 0xFF3000) {
		atariPut(&atari.video[at >> 1 & 0x7FFF], data, mask);
		if (at == 0xFF2000) {
			atariRleCommand(!data && hw.guarded == 0x38000 ? ATARI_RLE_SUM : ATARI_RLE_DRAW);
		}
		return;
	} else if (at >= 0xFE8000 && at < 0xFE8A00) {
		atariPut(&atari.palette[at >> 1 & 0x7FF], data, mask);
		return;
	} else if (at >= 0xFD8000 && at < 0xFE0000) {
		atariKeptWrite(at, data, mask);
		return;
	} else if (at >= 0xF88000 && at < 0xF90000) {
		atariKeptUnlock();
		return;
	}
	switch (at) {
	case 0xF80000: atariKick(); break;
	case 0xF90000: atariSoundCommand(data >> 8, mask >> 8); break;
	case 0xF98000: atariSoundReset(); break;
	case 0xFA0000:
		if (mask & 0xFF) {
			atariRleControl((uint8_t) data);
		}
		break;
	case 0xFB0000: atariAsk(0, 1, false); break;
	case 0xFC8000: case 0xFC8002: case 0xFC8004: case 0xFC8006:
		if (hw.hasAdc) {
			adc0808Start(&board.adc, at >> 1 & 3, atariNow(), adcClocks(ADC0808_CLOCKS));
			atariStop();
		}
		break;
	default: break;
	}
}

static bool tested(void) {
	return !(*hw.in[0] & 0x4000);
}
static void blank(void) {
	atariRleBlank();
	atariAsk(0, 1, true);
}

// --- Picture ---

static void changesAt(int line) {              // (MAME draws the first line before its words are looked at)
	atariDrawTo(line || !arcMameLike ? line : 1);
}
static void line(int now) {
	if (now >= LETTER_ROWS * 8) {
		return;
	}
	const uint16_t* word = &atari.video[LETTERS + now / 8 * COLUMNS + ORDERS];
	changesAt(now);
	for (int i = 0; i < 8; i++, word += 2) {
		if (word[0] & 0x8000) {
			uint16_t const x = (uint16_t) (((word[0] >> 6) + hw.further) & SCROLLS);
			if (x != board.x) {
				changesAt(now + i);
				board.x = x;
			}
		}
		if (word[1] & 0x8000) {
			uint16_t const y = (uint16_t) (((word[1] >> 6) - (now + i)) & SCROLLS);
			if (y != board.y || (word[1] & 7) != board.tiles) {
				changesAt(now + i);
				board.y = y, board.tiles = word[1] & 7;
			}
		}
	}
}

static struct ArcCell tile(unsigned column, unsigned row) {
	uint16_t const data = atari.video[MAP + row * COLUMNS + column];
	return (struct ArcCell) { (unsigned) board.tiles << 12 | (data & 0xFFF), &atariPens[MAP_COLORS + (data >> 12 & 7) * 32], data >> 15, false };
}
static struct ArcCell letter(unsigned column, unsigned row) {
	uint16_t const data = atari.video[LETTERS + row * COLUMNS + column];
	return (struct ArcCell) { data & 0xFFF, letterPens[data >> 12], false, false };
}

static void draw(struct ArcCanvas* c, struct ArcCanvas* o) {
	(void) o;
	const uint16_t* const objects = atariRleDots();
	arcMap(c, &hw.tiles, COLUMNS, ROWS, board.x, board.y, false, false, tile);
	for (int i = c->top * WIDTH; i < c->bottom * WIDTH; i++) {
		c->dots[i] = objects[i] ? objects[i] : c->dots[i];
	}
	arcMap(c, &hw.letters, COLUMNS, LETTER_ROWS, 0, 0, false, false, letter);
}

static void color(unsigned at, uint32_t* colors) {
	colors[at] = atariColor(atari.palette[at]);
}

static bool tilesLoad(void) {                  // the highest bit of a dot is in the last fifth of the ROMs
	const struct ArcMemory* const from = arcMemory("tiles");
	if (!from) {
		return false;
	}
	uint32_t const part = from->size / 5;
	struct ArcLayout low = { .width = 8, .height = 8, .planes = 4, .count = 2 * part / 16, .step = 128, .plane = { 0, 1, 2, 3 } };
	struct ArcLayout high = { .width = 8, .height = 8, .planes = 1, .count = part / 8, .step = 64, .plane = { 4 * part * 8 } };
	for (unsigned i = 0; i < 8; i++) {
		low.x[i] = (i & 2 ? 0 : 2 * part * 8) + (i & 4) * 2 + (i & 1) * 4, low.y[i] = i * 16;
		high.x[i] = i, high.y[i] = i * 8;
	}
	struct ArcTiles top = { 0 };
	bool const good = arcTilesLoad(&hw.tiles, from, &low) && arcTilesLoad(&top, from, &high);
	for (size_t i = 0; good && i < (size_t) hw.tiles.count * 64; i++) {
		hw.tiles.dots[i] |= (uint8_t) (top.dots[i] << 4);
	}
	arcTilesFree(&top);
	return good;
}

// --- The boards ---

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.letters);
	atariRleUnload();
}

static void loaded(void) {
	atariRleLoaded();
	board.x &= SCROLLS, board.y &= SCROLLS, board.tiles &= 7, board.bank &= 3, board.primed &= 1, board.adc.busy &= 1;
	board.adc.done = board.adc.done < 0 ? 0 : board.adc.done;
}

#define OBJECT_WORDS .colors = 0x200, .picture = { 0x7FFF }, .color = { 0, 0xF0 }, .x = { 0, 0, 0xFFC0 }, .y = { 0, 0, 0, 0xFFC0 }, .size = { 0, 0, 0, 0, 0xFFFF }, \
	.flipX = { 0x8000 }
static const struct AtariRleWiring boatObjects = { .left = 0, .right = 255, OBJECT_WORDS, .order = { 0, 0, 0, 0, 0, 0xFF } };
static const struct AtariRleWiring pitObjects = { .left = 40, .right = 295, OBJECT_WORDS, .order = { 0, 0, 0, 0, 0, 0, 0xFF } };

static bool loadAny(uint32_t guarded, uint8_t chip) {
	memset(&hw, 0, sizeof(hw));
	bool const isPit = guarded == 0x38000;
	hw.guarded = guarded, hw.isCopy = isPit && !chip, hw.hasAdc = !isPit, hw.further = isPit ? 2 : 0;
	if (!atariWords(hw.rom, "maincpu", PROGRAM) || !tilesLoad() || !atariPackedLoad(&hw.letters, "chars") ||
		!atariRleLoad(&board.objects, isPit ? &pitObjects : &boatObjects, "rle", atari.video + LIST)) {
		return false;
	}
	for (unsigned i = 0; i < 16 * 16; i++) {   // (the second half of the colors has a background)
		letterPens[i / 16][i % 16] = i % 16 || i >= 8 * 16 ? (uint16_t) (LETTER_COLORS + i) : ARC_CLEAR;
	}
	static const char* const sticks[STICKS] = { "ADC0", "ADC1", "ADC2" };
	hw.in[0] = arcPort("IN0"), hw.in[1] = arcPort("IN1");
	for (unsigned i = 0; i < STICKS; i++) {
		hw.stick[i] = arcPort(sticks[i]);
	}
	struct Arc68kBus* const b = &atariBus[0];
	arc68kMap(b, 0x000000, PROGRAM - 1, hw.rom, NULL);
	arc68kMap(b, 0xFF0000, 0xFFFFFF, atari.video, atari.video);
	arc68kMap(b, 0xFF2000, 0xFF2FFF, atari.video + COMMAND, NULL);
	if (chip) {
		hw.guard = (struct AtariGuard) { { .chip = chip, .start = guarded, .end = guarded + BANK - 1, .mirror = 3 * BANK, .isWide = true }, hw.rom + guarded / 2, BANK };
		arc68kMap(b, guarded, guarded + 4 * BANK - 1, NULL, NULL);
		atariGuard(&hw.guard);
	} else if (hw.isCopy) {
		arc68kMap(b, guarded, guarded + 4 * BANK - 1, NULL, NULL);
	}
	arcStatePart(&board, sizeof(board), loaded);
	arcWork = (struct ArcWork) { (uint8_t*) (atari.video + REST), (VIDEO - REST) * 2, 0xFF7000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) (atari.video + LIST), (WORK - LIST) * 2, 0xFF0000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) (atari.video + WORK), (MAP - WORK) * 2, 0xFF1000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) (atari.video + MAP), (LETTERS - MAP) * 2, 0xFF4000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) (atari.video + LETTERS), (REST - LETTERS) * 2, 0xFF6000 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) atari.palette, PALETTE * 2, 0xFE8000 };
	return true;
}
static bool loadBoat(void) {
	return loadAny(0x78000, 116);
}
static bool loadPlain(void) {
	return loadAny(0x78000, 0);
}
static bool loadPit111(void) {
	return loadAny(0x38000, 111);
}
static bool loadPit112(void) {
	return loadAny(0x38000, 112);
}
static bool loadPit113(void) {
	return loadAny(0x38000, 113);
}
static bool loadPit114(void) {
	return loadAny(0x38000, 114);
}
static bool loadCopy(void) {
	return loadAny(0x38000, 0);
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.adc.result = 0xFF;
}
static void mix(int32_t* sums, unsigned n, int64_t frame) {  // (nothing to hear: its times go on to the next frame)
	(void) sums, (void) n;
	board.adc.done = board.adc.busy ? board.adc.done - frame : 0;
}

static const struct AtariJsaWiring soundWiring = {
	.kind = ATARI_JSA_II, .sides = ATARI_JSA_ONE, .gain = 0.6, .tested = tested, .answers = atariSoundAnswers, .asks = atariSoundAsks,
};
#define ALL \
	.pace = { .second = 14318181ll * 4, .dot = 8, .main = 4, .sound = 32 }, \
	.mame = { .second = 14318181ll * 7159090, .dot = 14318181, .main = 7159090, .sound = 57272740 }, .dots = 14318181 / 2.0, \
	.width = WIDTH, .height = HEIGHT, .lineDots = 456, .lines = 262, .mains = 1, .kept = 0x800, .sound = &soundWiring, .soundLevel = 2, .palette = PALETTE, \
	.color = color, .draw = draw, .read = read, .write = write, .unload = unload, .power = power, .blank = blank, .every = 8, .line = line, .next = next, \
	.happen = happen, .mix = mix
const struct AtariMachine hydraMachine = { .name = "hydra", ALL, .load = loadBoat }, hydrapMachine = { .name = "hydrap", ALL, .load = loadPlain };
const struct AtariMachine pfslap111 = { .name = "pfslap111", ALL, .load = loadPit111 }, pfslap112 = { .name = "pfslap112", ALL, .load = loadPit112 };
const struct AtariMachine pfslap113 = { .name = "pfslap113", ALL, .load = loadPit113 }, pfslap114 = { .name = "pfslap114", ALL, .load = loadPit114 };
const struct AtariMachine pitfightbMachine = { .name = "pitfightb", ALL, .load = loadCopy };
