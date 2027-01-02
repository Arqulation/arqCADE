/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/atarigt.cpp, atarigt.h and atarigt_v.cpp (BSD-3-Clause). */

// Atari's board GT of 1994: a 68EC020, the objects and maps of GX2 (atarig42.c), and CAGE for the sound (cage.h). Its colors go through RAM twice: what the
// maps and the objects show picks one of 15 bits, and a second set of objects one that is laid over it; five bits of each together pick how bright a part of
// the color is. A guard sits in the address range of that RAM.

#include "../adc0808.h"
#include "../cage.h"
#include "atarirle.h"

#include <stdlib.h>
#include <string.h>

enum { WIDTH = 336, HEIGHT = 240, PROGRAM = 0x200000, WORK = 0x80000, COLOR_WORDS = 0x40000, SHADES = 0x8000 };
enum { MAP = 0x1000, LETTERS = 0x3000, LIST = 0x4000 };  // words of the maps' memory
enum { COLUMNS = 128, ROWS = 64, HALF = 64, LETTER_ROWS = 32, ORDERS = 48, TILE_COLORS = 32 };
enum { ADC_FIRST = 2, AXES = 4, SEEN = 4 };
enum { LATCH = 0x18000, OVERLAY = 0x10000, RED_GREEN = 0x20000, BLUE = 0x30000 };  // words of the colors'
enum { PICTURE_ASKS = 4, TIMER_ASKS = 6, SOUND_ASKS = 3 };
#define WHITE 0xFFFFFFu

static struct {
	struct AtariRle objects;
	uint16_t overlay[2][ATARI_RLE_DOTS];
	struct Cage cage;
	struct ArcClock cageClock;
	struct Later later;
	int64_t cageAt, tickAt;
	struct Adc0808 adc;
	uint16_t ram[WORK / 2], colors[COLOR_WORDS];
	uint32_t seen[SEEN];                       // the addresses that the guard saw last
	uint16_t answer;
	uint16_t x, y;
	uint8_t tiles, bank;                       // which of the map's, and of its colors
	uint8_t guard, ignores;
} board;
static struct {
	bool isSmall;                              // primrage: without the second set of objects, and with another guard
	uint16_t* rom;
	struct ArcTiles tiles, letters;
	const uint32_t *in[3], *axis[AXES];
	const uint16_t *map, *text;                // the lines under way
} hw;
static uint32_t shades[SHADES];
static uint16_t letterPens[16][16];

// --- The sound ---

static void cageAsks(unsigned why) {
	atariAsk(0, SOUND_ASKS, why != 0);
}
static void cageTo(int64_t until) {
	cageRun(&board.cage, (int64_t) arcCycles(&board.cageClock, (uint64_t) until));
	int64_t const at = (int64_t) arcTicks(&board.cageClock, board.cage.cpu.clock);
	board.cageAt = at < until ? until : at;    // (a clock of it is many units)
}
static void others(struct Turns* t) {
	t->cpus[t->count++] = (struct TurnsCpu) { cageTo, &board.cageAt, 1, NULL, 0 };
}

// --- Sticks ---

static int64_t adcTime(unsigned clocks) {
	return atariPace()->second / (14318181 / 16) * clocks;
}
static uint8_t adcRead(unsigned input) {
	if (hw.isSmall) {
		return 0xFF;
	}
	uint8_t const level = adc0808Read(&board.adc);
	adc0808Start(&board.adc, input, atariNow(), adcTime(ADC0808_CLOCKS));
	atariStop();
	return level;
}

// --- What happens by itself ---

static int64_t next(void) {
	int64_t const at = laterNext(&board.later), done = board.adc.busy ? board.adc.done : ATARI_NEVER;
	int64_t const first = at < done ? at : done;
	return first < board.tickAt ? first : board.tickAt;
}
static void happen(int64_t now) {
	struct LaterOne one;
	if (laterTake(&board.later, now, &one)) {
		cageWrite(&board.cage, (uint16_t) (one.spare[0] << 8 | one.spare[1]));
	} else if (board.tickAt <= now) {
		board.tickAt += atariPace()->second / 250;
		atariAsk(0, TIMER_ASKS, true);
	} else {
		static const uint8_t wired[8] = { AXES, AXES, 3, 0, AXES, AXES, 1, 2 };
		unsigned const axis = wired[board.adc.input & 7];
		adc0808Done(&board.adc, axis < AXES ? (uint8_t) *hw.axis[axis] : 0);
	}
}

// --- The colors and their guard ---

static void shade(unsigned at) {
	shades[at] = (uint32_t) board.colors[RED_GREEN + at] << 8 | (board.colors[BLUE + at] & 0xFF);
}
static void colorWrite(uint32_t at, uint16_t data, uint16_t mask) {
	unsigned const word = at >> 1 & (COLOR_WORDS - 1);
	atariPut(&board.colors[word], data, mask);
	if (word >= RED_GREEN && (word & 0xFFFF) < SHADES) {
		shade(word & (SHADES - 1));
	}
}

static void see(uint32_t at) {
	uint32_t* const s = board.seen;
	memmove(s, s + 1, (SEEN - 1) * sizeof(*s));
	s[SEEN - 1] = at;
	if (!hw.isSmall || board.guard) {
		return;
	}
	if (s[1] == 0xDCC7C4 && s[2] == 0xDCC7C4 && s[3] == 0xDC4010) {
		board.guard = 1;
	} else if (s[0] == 0xDCC7CA && s[1] == 0xDCC7CA && s[2] == 0xDCC7C6 && s[3] == 0xDC4022) {
		board.guard = 2;
	} else if (s[0] == 0xDCC7C0 && s[1] == 0xDCC7C0 && s[2] == 0xDC80F2 && s[3] == 0xDC7AF2) {
		board.guard = 3;
	}
}
static uint16_t guardedRead(uint32_t at) {
	uint16_t const data = board.colors[at >> 1 & (COLOR_WORDS - 1)];
	see(at);
	if (!hw.isSmall) {
		return at == 0xDB8700 || at == 0xDB87C0 ? 0xFFFF : data;
	} else if (at == 0xDC4700) {
		return 0x8000;
	} else if ((at == 0xDCC7C2 && board.guard == 2) || (at == 0xDCC7C4 && board.guard == 1)) {
		bool const isAnswer = board.guard == 2;
		board.guard = 0;
		return isAnswer ? board.answer : data;
	}
	return data;
}
static void guardedWrite(uint32_t at, uint16_t data, uint16_t mask) {
	if (!board.ignores) {
		colorWrite(at, data, mask);
	}
	see(at);
	if (!hw.isSmall) {
		board.ignores = at == 0xDB0000 ? data == 0x18 : board.ignores;
	} else if (board.guard == 2) {
		board.answer = (uint16_t) ((((int32_t) at - 0xDC7800) >> 1) * 0x6915 + 0x6915);
	} else if (board.guard == 3 && at == 0xDC4700) {
		board.guard = 0;
	}
}

// --- Memory ---

static uint32_t read(uint32_t at, uint32_t mask) {
	if (at >= 0xD80000 && at < 0xE00000) {
		uint32_t const high = mask >> 16 ? guardedRead(at) : 0u;
		return high << 16 | (mask & 0xFFFF ? guardedRead(at + 2) : 0u);
	} else if (at >= 0xD20000 && at < 0xD21000) {
		return (uint32_t) (atariKeptRead(at & 0xFFF) & 0xFF) << 24 | (uint32_t) (atariKeptRead((at & 0xFFF) + 2) & 0xFF) << 8;
	} else if (at >= 0xD00010 && at < 0xD00020) {
		uint32_t const high = mask & 0xFF000000 ? (uint32_t) adcRead(at >> 1 & 6) << 24 : 0;
		return high | (mask & 0xFF00 ? (uint32_t) adcRead((at >> 1 & 6) | 1) << 8 : 0);
	}
	switch (at) {
	case 0xC00000: {
		uint32_t const low = mask & 0xFFFF ? cageStatus(&board.cage) : 0u;
		return (mask >> 16 ? (uint32_t) cageRead(&board.cage) << 16 : 0) | low;
	}
	case 0xE80000: return *hw.in[0];
	case 0xE82000: {
		uint32_t const ready = !hw.isSmall && !(board.adc.busy && board.adc.done > atariNow()) ? 8 : 0;
		uint32_t const v = ((*hw.in[1] ^ 1) & (hw.isSmall ? 0xFF7Fu : 0xFF77u)) | ready | (atariBlank() ? 0x80 : 0);
		return v << 16 | v;
	}
	case 0xE82004: {
		uint32_t const v = (*hw.in[2] ^ (atari.asks[0] >> PICTURE_ASKS & 1u) ^ (atari.asks[0] >> TIMER_ASKS & 1u) << 1) & 0xFFFF;
		return v << 16 | v;
	}
	default: return 0;
	}
}

static void write(uint32_t at, uint32_t data, uint32_t mask) {
	if (at >= 0xD80000 && at < 0xE00000) {
		if (mask >> 16) {
			guardedWrite(at, (uint16_t) (data >> 16), (uint16_t) (mask >> 16));
		}
		if (mask & 0xFFFF) {
			guardedWrite(at + 2, (uint16_t) data, (uint16_t) mask);
		}
		return;
	} else if (at >> 12 == 0xD7A) {
		uint16_t* const to = &atari.video[at >> 1 & 0x7FFE];
		atariPut(to, (uint16_t) (data >> 16), (uint16_t) (mask >> 16));
		atariPut(to + 1, (uint16_t) data, (uint16_t) mask);
		if (at == 0xD7A200 && mask & 0xFFFF) {
			atariRleCommand((data & 0xFFFF) == 2 ? ATARI_RLE_SUM : ATARI_RLE_DRAW);
		}
		return;
	} else if (at >= 0xD20000 && at < 0xD21000) {
		atariKeptWrite(at & 0xFFF, (uint16_t) (data >> 24), mask >> 24 & 0xFF);
		atariKeptWrite((at & 0xFFF) + 2, (uint16_t) (data >> 8), mask >> 8 & 0xFF);
		return;
	} else if (at >> 16 == 0xD4) {
		atariKeptUnlock();
		return;
	}
	switch (at) {
	case 0xC00000:
		if (mask & 0xFFFF) {
			cageControl(&board.cage, (uint16_t) data);
		}
		if (mask >> 16) {
			laterAdd(&board.later, atariNow(), 0, 0);
			struct LaterOne* const one = &board.later.list[board.later.count - 1];
			one->spare[0] = (uint8_t) (data >> 24), one->spare[1] = (uint8_t) (data >> 16);
			atariStop();
		}
		break;
	case 0xE08000:
		if (mask & 0xFF000000) {
			atariRleControl(data >> 27 & 7);
		}
		if (mask & 0xFF0000) {
			cageHold(&board.cage, !(data >> 21 & 1));
		}
		break;
	case 0xE0A000: atariAsk(0, TIMER_ASKS, false); break;
	case 0xE0C000: atariAsk(0, PICTURE_ASKS, false); break;
	default: break;
	}
}

static void blank(void) {
	atariRleBlank();
	atariAsk(0, PICTURE_ASKS, true);
}

// --- Picture ---

static void changesAt(int line) {              // (MAME draws the first line before its words are looked at)
	atariDrawTo(line || !arcMameLike ? line : 1);
}
static void line(int now) {
	if (now >= LETTER_ROWS * 8) {
		return;
	}
	const uint16_t* word = &atari.video[LETTERS + now / 8 * HALF + ORDERS];
	for (int i = 0; i < 8; i++, word += 2) {
		if (word[0] & 0x8000) {
			uint16_t const x = word[0] >> 5 & 0x3FF;
			uint8_t const bank = word[0] & 0x1F;
			if (x != board.x || bank != board.bank) {
				changesAt(now + i);
				board.x = x, board.bank = bank;
			}
		}
		if (word[1] & 0x8000) {
			uint16_t const y = (uint16_t) (((word[1] >> 6) - (now + i)) & 0x1FF);
			uint8_t const tiles = word[1] & 15;
			if (y != board.y || tiles != board.tiles) {
				changesAt(now + i);
				board.y = y, board.tiles = tiles;
			}
		}
	}
}

static struct ArcCell tile(unsigned column, unsigned row) {
	uint16_t const data = atari.video[MAP + (column < HALF ? HALF * ROWS : 0) + row * HALF + column % HALF];
	unsigned const color = ((unsigned) board.bank << 3) + (data >> 12 & 7);
	return (struct ArcCell) { (unsigned) board.tiles << 12 | (data & 0xFFF), &atariPens[color * TILE_COLORS], data >> 15, false };
}
static struct ArcCell letter(unsigned column, unsigned row) {
	uint16_t const data = atari.video[LETTERS + row * HALF + column];
	return (struct ArcCell) { data & 0xFFF, letterPens[data >> 12], false, false };
}
static void draw(struct ArcCanvas* c, struct ArcCanvas* o) {
	arcMap(c, &hw.tiles, COLUMNS, ROWS, board.x, board.y, false, false, tile);
	arcMap(o, &hw.letters, HALF, LETTER_ROWS, 0, 0, false, false, letter);
	hw.map = c->dots, hw.text = o->dots;
}

static bool goesFirst(unsigned object, unsigned map) {
	unsigned const before = map >> 10 & 7;
	return object & 0x3F && ((object >> ATARI_PRIORITY >= before && !(before & 4)) || !(map & 0x3F));
}
static void paint(int top, int bottom) {
	unsigned const latch = board.colors[LATCH];
	const uint16_t *const first = board.colors + ((latch & 0x08) << 10), *const second = board.colors + OVERLAY + ((latch & 0x30) << 8);
	const uint32_t* const shade = shades + ((latch & 0xC0) << 7);
	const uint16_t *const objects = atariRleDots(), *const overlay = atariRleEffects();
	for (int i = top * WIDTH; i < bottom * WIDTH; i++) {
		unsigned const map = hw.map[i], text = hw.text[i], object = objects[i];
		uint32_t color;
		if (hw.isSmall) {
			bool const isFirst = goesFirst(object, map) || (object & 0x3F && object & 0x800);
			unsigned const c = first[text & 0x8F ? text & 0xFF : isFirst ? 0x1000 | (object & 0x7FF) : map & 0xFFF];
			color = (shade[c >> 10 & 31] & 0xFF0000) | (shade[c >> 5 & 31] & 0xFF00) | (shade[c & 31] & 0xFF);
		} else {
			unsigned const over = overlay[i], third = (over & 0xE00) << 1;
			bool const isFirst = goesFirst(object, map);
			unsigned c = first[text & 0x8F ? text & 0xFF : isFirst ? 0x1000 | (object & 0xFFF) : map & 0xFFF];
			unsigned t = second[text & 0x8F ? over & 0xFF : isFirst ? 0x400 | (over & 0x3FF) : over & 0x3FF];
			bool const isOff = !(map & 0x1000) && t & 0x8000, isPlain = c & 0x8000 || (map & 0x1000 && map & 0x3F);
			c = isOff ? 0 : c, t = isPlain ? 0 : t;
			color = (shade[third | (c >> 10 & 31) | (t >> 5 & 0x3E0)] & 0xFF0000) | (shade[third | (c >> 5 & 31) | (t & 0x3E0)] & 0xFF00)
				| (shade[third | (c & 31) | (t << 5 & 0x3E0)] & 0xFF);
		}
		arcPicture[i] = latch & 7 && (!(map & 0x3F) || !(map & 0x2000)) ? WHITE : color;
	}
}

// --- The boards ---

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.letters);
	atariRleUnload();
	cageUnload();
	free(hw.rom);
	hw.rom = NULL;
}

static void shadesMake(void) {
	for (unsigned i = 0; i < SHADES; i++) {
		shade(i);
	}
}
static void clockSet(void) {
	atariClock(&board.cageClock, CAGE_HERTZ, false);
}
static void loaded(void) {
	atariRleLoaded();
	cageLoaded(&board.cage);
	laterLoaded(&board.later);
	clockSet();
	board.cageAt = (int64_t) arcTicks(&board.cageClock, board.cage.cpu.clock);
	board.tickAt = board.tickAt < 0 || board.tickAt > atariPace()->second / 250 ? 0 : board.tickAt;
	board.x &= 0x3FF, board.y &= 0x1FF, board.tiles &= 15, board.bank &= 31;
	board.adc.busy &= 1, board.adc.done = board.adc.done < 0 ? 0 : board.adc.done;
	shadesMake();
}

static const struct AtariRleWiring objectWords = {
	.left = 0, .right = WIDTH - 1, .colors = 0, .picture = { 0x7FFF }, .color = { 0, 0x0FF0 }, .x = { 0, 0, 0xFFC0 }, .y = { 0, 0, 0, 0xFFC0 },
	.size = { 0, 0, 0, 0, 0xFFFF }, .flipX = { 0x8000 }, .order = { 0, 0, 0, 0, 0, 0, 0xFF }, .priority = { 0, 0x0E00 }, .effect = { 0, 0x8000 },
	.effects = board.overlay,
};

static bool loadAny(bool isSmall, uint32_t waits) {
	memset(&hw, 0, sizeof(hw));
	hw.isSmall = isSmall;
	hw.rom = calloc(PROGRAM / 2, sizeof(uint16_t));
	struct CageWiring const sound = { .waits = waits, .asks = cageAsks };
	if (!hw.rom || !atariWords(hw.rom, "maincpu", PROGRAM) || !atariSixLoad(&hw.tiles) || !atariPackedLoad(&hw.letters, "chars") ||
		!atariRleLoad(&board.objects, &objectWords, "rle", atari.video + LIST) ) {
		return false;
	}
	atariChip = cageChip;
	if (!cageLoad(&board.cage, &sound)) {
		return false;
	}
	atariChip = NULL;
	for (unsigned i = 0; i < 16 * 16; i++) {
		letterPens[i / 16][i % 16] = (uint16_t) i;
	}
	static const char *const axes[AXES] = { "AN1", "AN2", "AN3", "AN4" }, *const ports[3] = { "P1_P2", "SERVICE", "COIN" };
	for (unsigned i = 0; i < AXES; i++) {
		hw.axis[i] = arcPort(axes[i]);
		hw.in[i % 3] = arcPort(ports[i % 3]);
	}
	arcStatePart(&board, sizeof(board), loaded);
	struct Arc68020Bus* const b = &atariTwentyBus;
	arc68020Map(b, 0, PROGRAM - 1, hw.rom, NULL);
	arc68020Map(b, 0xD70000, 0xD7FFFF, atari.video, atari.video);
	arc68020Map(b, 0xD7A000, 0xD7AFFF, atari.video + 0x5000, NULL);
	arc68020Map(b, 0xF80000, 0xFFFFFF, board.ram, board.ram);
	b->readOther = read, b->writeOther = write;
	arcWork = (struct ArcWork) { ARC_BIG(board.ram), WORK, 0xF80000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) atari.video, 0x10000, 0xD70000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.colors, COLOR_WORDS * 2, 0xD80000 };
	return true;
}
static bool loadTmek(void) {
	return loadAny(false, 0x4FAD);
}
static bool loadPrimrage(void) {
	return loadAny(true, 0x42F2);
}
static bool loadPrimrage20(void) {
	return loadAny(true, 0x48A4);
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.adc.result = 0xFF;
	atariClock(&board.cageClock, CAGE_HERTZ, true);
	board.tickAt = atariPace()->second / 250;
	cagePower(&board.cage);
	shadesMake();
}
static void mix(int32_t* sums, unsigned n, int64_t frame) {
	static const uint8_t sides[CAGE_CHANNELS] = { 2, 1, 1, 2 };
	cageMix(&board.cage, sides, sums, n);
	cageFrame(&board.cage, (int64_t) arcClockFrame(&board.cageClock, (uint64_t) frame));
	board.cageAt = (int64_t) arcTicks(&board.cageClock, board.cage.cpu.clock);
	board.adc.done = board.adc.busy ? board.adc.done - frame : 0;
	laterFrame(&board.later, frame);
	board.tickAt -= frame;
}

#define GT .pace = { .second = 25000000ll * 7159090, .dot = 25000000, .main = 7159090, .sound = 7159090 }, \
	.mame = { .second = 25000000ll * 7159090, .dot = 25000000, .main = 7159090, .sound = 7159090 }, .dots = 14318181 / 2.0, \
	.width = WIDTH, .height = HEIGHT, .lineDots = 456, .lines = 262, .kept = 0x800, .isTwenty = true, .isPlain = true, .colorsAtOnce = true, .draw = draw, \
	.paint = paint, .unload = unload, .power = power, .blank = blank, .every = 8, .line = line, .next = next, .happen = happen, .others = others, .mix = mix
const struct AtariMachine tmekMachine = { .name = "tmek", GT, .load = loadTmek };
const struct AtariMachine primrageMachine = { .name = "primrage", GT, .load = loadPrimrage }, primrage20Machine = { .name = "primrage20", GT, .load = loadPrimrage20 };
