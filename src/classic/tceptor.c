/* Copyright (c) BUT
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/tceptor.cpp and tceptor_v.cpp (BSD-3-Clause), and the converter after its machine/adc0808.cpp (Dirk Best, BSD-3-Clause). */

// Namco's board of five processors: a 6809, a 68000 that places the sprites and the road, two 65C02s for the YM2151 and for speech, and a 63701 for the
// switches and the eight voices of the CUS30. The stick and the pedal go through a converter.

#include "tceptor.h"
#include "namcoroad.h"
#include "turns.h"
#include "../cpu6502.h"
#include "../cpu6801.h"
#include "../cpu6809.h"
#include "../dac.h"
#include "../tiles.h"
#include "../wsg8.h"
#include "../ym2151.h"

#include <stdio.h>
#include <string.h>

enum { MAIN, MUSIC, SPEECH, PAINTER, OTHER, CPUS };
enum {
	HERTZ = 49152000, FRAME = 811008,                                // its crystal, and the 16.5 ms of a picture
	MAIN_CYCLE = 32, SOUND_CYCLE = 24, WIDE_CYCLE = 4, OTHER_CYCLE = 32,
	SAMPLE = HERTZ / WSG8_RATE, SAMPLES = FRAME / SAMPLE,
	FM_HERTZ = 3579545,
	SPEECH_STEPS = 32, SPEECH_RATE = HERTZ / SOUND_CYCLE / SPEECH_STEPS,
	SLICE = HERTZ / 6000, MIXED = HERTZ / 50,                        // MAME: the longest turn, and when it mixes its sound
	STEP = 64, CONVERSION = 64 * STEP,                               // the converter's clock, and how long it takes
	WIDTH = 272, HEIGHT = 224, LEFT = 16,                            // LEFT: the first column seen
	RAM = 0x4000, TILES_AT = 0x1800, PAINTS_AT = 0x1C00, MAPS_AT = 0x2000, SHARED = 0x2000, OWN = 0x4000, KEPT = 0x1800, SPRITES = 0x40,
	COLORS = 0x400, TABLE = 0xC00, ALWAYS_CLEAR = 0x3FF, MASK = 0x3FE,
	WIDE = 0x10000,                                                  // each half of the 68000's program
};
enum { IDLE, STARTED, READY, CONVERTS };                              // the converter's states
static const int cycles[CPUS] = { MAIN_CYCLE, SOUND_CYCLE, SOUND_CYCLE, WIDE_CYCLE, OTHER_CYCLE };

static struct {
	struct Arc6809 main;
	struct Arc6502 sound[2];
	struct Arc68k painter;
	struct Arc6801 other;
	int64_t at[CPUS];              // the same clocks, as if they ran at their own pace
	struct Wsg8 wsg;
	struct Ym2151 fm;
	struct ArcClock fmClock;
	struct ArcDac dac;
	int64_t mixes;                 // when MAME's sound comes next
	uint64_t mixedPart;            // (what is left of the time to it below a unit)
	int64_t converted;             // when the converter gets to its next state
	uint16_t own[OWN / 2], road[NAMCO_ROAD_WORDS];
	uint16_t sprites[4 * SPRITES], shown[4 * SPRITES];                // as the 68000 has written them, and as they were at the blank
	uint8_t ram[RAM], shared[SHARED];
	uint8_t kept[KEPT];
	uint8_t soundRam[0x100], stacks[2][0x100], more[0x100], said[0x100], extra[0x10];  // shared by the 65C02s, their own, and shared with the 63701
	uint8_t otherOwn[0x150], otherTop[0x40], otherRam[0x800];
	uint16_t x[2];
	uint8_t y[2];
	uint8_t mainCalls, wideCalls, otherCalls, late;
	uint8_t converter, channel, value;
	uint8_t spare[5];
} board;
static struct {
	const uint32_t *in[2], *switches[2], *levels[3];
	const uint8_t *music, *speech;
	struct ArcTiles text, back, small, large;
	struct NamcoRoadView road;
	uint16_t textPens[256][4], backPens[64][8], spritePens[64][16];
	bool masks[64];
	uint32_t colors[COLORS];
	struct Turns turns;
	struct Wsg8Wiring waves;
} hw;
static struct Arc6809Bus mainBus;
static struct Arc6502Bus soundBus[2];
static struct Arc68kBus wide;
static struct Arc6801Bus otherBus;
static struct ArcStream voices, tones, speech;
static unsigned running;           // which processor

static int64_t units(void) {       // while it accesses something
	switch (running) {
	case MAIN: return board.main.clock * MAIN_CYCLE * 100 / arcCpuPercent;
	case PAINTER: return arc68kNow() * WIDE_CYCLE * 100 / arcCpuPercent;
	case OTHER: return board.other.clock * OTHER_CYCLE;
	default: return board.sound[running - MUSIC].clock * SOUND_CYCLE;
	}
}

static int64_t now(void) {
	int64_t const at = units();
	return at < 0 ? 0 : at > FRAME ? FRAME : at;
}

// --- Sound ---

static void voicesTo(int64_t at) {
	wsg8To(&board.wsg, &hw.waves, at / SAMPLE, &voices);
}

static uint8_t voicesRead(uint16_t at) {
	voicesTo(now());
	return wsg8Read(&board.wsg, &hw.waves, at);
}

static void voicesWrite(uint16_t at, uint8_t data) {
	if (wsg8Heard(&hw.waves, at & 0x3FF)) {
		voicesTo(now());
	}
	wsg8Write(&board.wsg, &hw.waves, at, data);
}

static int64_t fmNow(void) {
	return arcCycles(&board.fmClock, (uint64_t) now());
}

static uint8_t musicRead(uint16_t at) {
	if (at >> 1 == 0x2000 >> 1) {
		return ym2151Read(&board.fm, at & 1, fmNow());
	}
	return at >> 4 == 0x0300 >> 4 ? board.extra[at & 15] : 0;
}

static void musicWrite(uint16_t at, uint8_t data) {
	if (at >> 1 == 0x2000 >> 1) {
		ym2151To(&board.fm, fmNow(), &tones);
		ym2151Write(&board.fm, at & 1, data);
	} else if (at >> 4 == 0x0300 >> 4) {
		board.extra[at & 15] = data;
	}
}

static uint8_t speechRead(uint16_t at) {
	(void) at;
	return 0;
}

static void speechWrite(uint16_t at, uint8_t data) {
	if (at == 0x4000) {
		arcDacTo(&board.dac, SPEECH_STEPS, now() / SOUND_CYCLE, &speech);
		arcDacWrite(&board.dac, data);
	}
}

// --- The 6809's bus ---

static uint8_t level(void) {
	return board.channel >= 1 && board.channel <= 3 ? (uint8_t) *hw.levels[board.channel - 1] : 0;
}

static void convert(void) {                             // the converter's next state
	switch (board.converter) {
	case STARTED: board.converter = READY, board.converted += STEP; break;
	case READY: board.converter = CONVERTS, board.value = level(), board.converted += CONVERSION; break;
	default: board.converter = IDLE, board.value = level(), board.converted = INT64_MAX; break;
	}
}

static uint8_t mainRead(uint16_t at) {
	if (at >> 10 == 0x4000 >> 10) {
		return voicesRead(at);
	}
	return at >> 3 == 0x4F00 >> 3 ? board.value : 0;
}

static void mainWrite(uint16_t at, uint8_t data) {
	if (at >> 10 == 0x4000 >> 10) {
		voicesWrite(at, data);
	} else if (at >> 3 == 0x4F00 >> 3) {
		board.channel = at & 7, board.converter = STARTED, board.converted = units() + STEP;
		arc6809Stop();
	} else if (at >> 3 == 0x5000 >> 3) {
		unsigned const map = at >> 2 & 1;
		switch (at & 3) {
		case 0: board.x[map] = (uint16_t) ((board.x[map] & 0xFF) | data << 8); break;
		case 1: board.x[map] = (uint16_t) ((board.x[map] & 0xFF00) | data); break;
		case 2: board.y[map] = data; break;
		default: break;
		}
	} else if (at == 0x8000 || at == 0x8800) {
		board.mainCalls = at >> 11 & 1;
	}
}

// --- The 68000's bus ---

static uint16_t wideRead(uint32_t at, uint16_t mask) {
	(void) mask;
	return at >> 14 == 0x700000 >> 14 ? board.shared[at >> 1 & (SHARED - 1)] : 0;
}

static void wideWrite(uint32_t at, uint16_t data, uint16_t mask) {
	if (at >> 14 == 0x700000 >> 14) {
		if (mask & 0xFF) {
			board.shared[at >> 1 & (SHARED - 1)] = (uint8_t) data;
		}
	} else if (at >> 9 == 0x400000 >> 9) {
		uint16_t* const to = &board.sprites[at >> 1 & 0xFF];
		*to = (uint16_t) ((*to & ~mask) | (data & mask));
	} else if (at >> 1 == 0x600000 >> 1) {
		board.wideCalls = data != 0;
	}
}

static void wideTaken(int which) {
	(void) which;
	arc68kIrq(&board.painter, 0);
}

// --- The 63701's bus ---

static uint8_t switches(const uint32_t* const* two, unsigned odd) {  // every other one of both rows, the other way round
	uint8_t value = 0;
	for (unsigned i = 0; i < 4; i++) {
		value |= (uint8_t) ((*two[0] >> (2 * i + odd) & 1) << (3 - i) | (*two[1] >> (2 * i + odd) & 1) << (7 - i));
	}
	return value;
}

static uint8_t otherRead(uint16_t at) {
	switch (at >> 8) {
	case 0x10: case 0x11: case 0x12: case 0x13: return voicesRead(at);
	case 0x14: case 0x15: return at < 0x154E ? board.otherOwn[at - 0x1400] : 0;
	case 0x17: return at >= 0x17C0 ? board.otherTop[at & 0x3F] : 0;
	case 0x20: return board.said[at & 0xFF];
	case 0x21: return at < 0x2102 ? switches(hw.switches, !(at & 1)) : 0;
	case 0x22: return at < 0x2202 ? switches(hw.in, !(at & 1)) : 0;
	default: break;
	}
	if (at >= 0xC000 && at < 0xE000) {
		return at < 0xC800 ? board.otherRam[at & 0x7FF] : board.kept[at - 0xC800];
	}
	return 0;
}

static void otherWrite(uint16_t at, uint8_t data) {
	if (at >> 10 == 0x1000 >> 10) {
		voicesWrite(at, data);
	} else if (at >= 0x1400 && at < 0x154E) {
		board.otherOwn[at - 0x1400] = data;
	} else if (at >> 6 == 0x17C0 >> 6) {
		board.otherTop[at & 0x3F] = data;
	} else if (at >> 8 == 0x20) {
		board.said[at & 0xFF] = data;
	} else if (at == 0x8000 || at == 0x8800) {
		board.otherCalls = at >> 11 & 1;
	} else if (at >= 0xC000 && at < 0xE000) {
		*(at < 0xC800 ? &board.otherRam[at & 0x7FF] : &board.kept[at - 0xC800]) = data;
	}
}

static uint8_t portIn(unsigned which) {
	(void) which;
	return 0xFF;
}

static void portOut(unsigned which, uint8_t data, uint8_t driven) {
	(void) which, (void) data, (void) driven;
}

// --- The picture: the canvas holds the numbers of colors ---

static uint16_t dots[WIDTH * HEIGHT], behind[WIDTH * HEIGHT];
static struct ArcCanvas canvas = { dots, WIDTH, HEIGHT, 0, 0, 0, 0 };

static struct ArcCell cellOf(const uint8_t* map, uint32_t first, unsigned column, unsigned row) {
	const uint8_t* const two = map + 2 * (row * 64 + column);
	return (struct ArcCell) { first | ((two[1] & 3u) << 8 | two[0]), hw.backPens[two[1] >> 2], false, false };
}

static struct ArcCell cellLeft(unsigned column, unsigned row) {
	return cellOf(board.ram + MAPS_AT, 0, column, row);
}

static struct ArcCell cellRight(unsigned column, unsigned row) {
	return cellOf(board.ram + MAPS_AT + 0x1000, 0x400, column, row);
}

struct Shape {
	const uint8_t* dots;           // in cells of 32 by 32
	int size;                      // 16: it is one of the four parts of such a cell
};

static void spriteDraw(struct Shape shape, const uint16_t* pens, bool flipX, bool flipY, int x, int y, uint32_t scaleX, uint32_t scaleY) {
	int const width = (int) ((scaleX * (uint32_t) shape.size + 0x8000) >> 16), height = (int) ((scaleY * (uint32_t) shape.size + 0x8000) >> 16);
	if (width < 1 || height < 1) {
		return;
	}
	int const across = (shape.size << 16) / width, down = (shape.size << 16) / height;
	int const left = x < 0 ? -x : 0, right = x + width > WIDTH ? WIDTH - x : width, bottom = y + height > HEIGHT ? HEIGHT - y : height;
	for (int j = y < 0 ? -y : 0; j < bottom; j++) {
		const uint8_t* const line = shape.dots + (((flipY ? height - 1 - j : j) * down) >> 16) * 32;
		uint16_t* const to = dots + (y + j) * WIDTH + x;
		for (int i = left; i < right; i++) {
			uint16_t const pen = pens[line[((flipX ? width - 1 - i : i) * across) >> 16]];
			to[i] = pen == ARC_CLEAR ? to[i] : pen;
		}
	}
}

static struct Shape shapeOf(uint32_t tile, bool isLarge) {
	if (isLarge) {                 // (its cells are in another order in the ROMs)
		uint32_t const cell = (tile & 0x7F) | (tile & 0x180) << 1 | (tile & 0x200 ? 0 : 0x80);
		return (struct Shape) { hw.large.dots + (size_t) cell * 1024, 32 };
	}
	return (struct Shape) { hw.small.dots + (size_t) (tile >> 2 & 0x7F) * 1024 + (tile & 1) * 16 + (tile >> 1 & 1) * 16 * 32, 16 };
}

static void spritesDraw(int layer) {
	bool masked = false;
	for (unsigned i = 0; i < SPRITES; i++) {
		const uint16_t *const shape = &board.shown[2 * i], *const place = &board.shown[2 * SPRITES + 2 * i];
		uint32_t const wideness = (shape[1] & 0xFC00u) << 1, tallness = (shape[0] & 0xFC00u) << 1;
		if (7 - (shape[1] >> 6 & 15) != layer || !wideness || !tallness) {
			continue;
		}
		bool const isLarge = place[0] & 0x2000;
		unsigned const color = shape[1] & 0x3F;
		if (hw.masks[color] && !masked) {                // what it covers is there again when this layer's sprites are done
			memcpy(behind, dots, sizeof(behind));
			masked = true;
		}
		spriteDraw(shapeOf(shape[0] & (isLarge ? 0x3FF : 0x1FF), isLarge), hw.spritePens[color], place[0] >> 14 & 1, place[0] >> 15,
			(place[1] & 0x3FF) - 64 - LEFT, 512 - (place[0] & 0x3FF) - 78, wideness + 0x800, (isLarge ? tallness : 2 * tallness) + 0x800);
	}
	for (unsigned i = 0; masked && i < WIDTH * HEIGHT; i++) {
		dots[i] = dots[i] == MASK ? behind[i] : dots[i];
	}
}

static void show(void) {
	arcCanvasStart(&canvas, 0);
	int const middle = 144 - ((int) ((unsigned) (board.x[0] + board.x[1]) & 0x1FF) - 288) / 2 - LEFT;
	canvas.right = middle + 1 < 0 ? 0 : middle + 1 > WIDTH ? WIDTH : middle + 1;
	arcMap(&canvas, &hw.back, 64, 32, (board.x[0] + 12u + LEFT) & 0x1FF, (board.y[0] + 20u) & 0xFF, false, false, cellLeft);
	canvas.left = middle < 0 ? 0 : middle > WIDTH ? WIDTH : middle, canvas.right = WIDTH;
	arcMap(&canvas, &hw.back, 64, 32, (board.x[1] + 20u + LEFT) & 0x1FF, (board.y[1] + 20u) & 0xFF, false, false, cellRight);
	canvas.left = 0;
	for (int layer = 0; layer < 8; layer++) {
		namcoRoadDraw(&canvas, NULL, 0, board.road, &hw.road, 2 * (unsigned) layer);
		namcoRoadDraw(&canvas, NULL, 0, board.road, &hw.road, 2 * (unsigned) layer + 1);
		spritesDraw(layer);
	}
	for (unsigned column = 0; column < WIDTH / 8; column++) {
		unsigned const first = column == 0 ? 32 * 31 + 2 : column == WIDTH / 8 - 1 ? 2 : 32 * 2 + column - 1;  // the two outer ones lie across
		unsigned const step = column == 0 || column == WIDTH / 8 - 1 ? 1 : 32;
		for (unsigned row = 0; row < HEIGHT / 8; row++) {
			unsigned const at = first + row * step;
			arcDraw(&canvas, &hw.text, board.ram[TILES_AT + at], hw.textPens[board.ram[PAINTS_AT + at]], false, false, (int) column * 8, (int) row * 8);
		}
	}
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Turns ---

static int64_t next(void) {
	return board.converted < board.mixes ? board.converted : board.mixes;
}

static void happen(int64_t until) {
	for (int64_t at = next(); at <= until; at = next()) {
		if (board.converted <= at) {
			convert();
		} else {
			board.mixes += turnsMixed(HERTZ, &board.mixedPart);
		}
	}
}

static int64_t paced(int64_t clock) {
	return arcCpuPercent == 100 ? clock : (clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}

static int64_t faster(int64_t until) {
	return (until * arcCpuPercent + 99) / 100;
}

static void runMain(int64_t until) {
	running = MAIN;
	arc6809Run(&board.main, &mainBus, faster(until));
	board.at[MAIN] = paced(board.main.clock);
}

static void runSound(unsigned which, int64_t until) {    // (the sound's processors keep their own time)
	running = MUSIC + which;
	arc6502Run(&board.sound[which], &soundBus[which], until);
	board.at[MUSIC + which] = board.sound[which].clock;
}

static void runMusic(int64_t until) {
	runSound(0, until);
}

static void runSpeech(int64_t until) {
	runSound(1, until);
}

static void runPainter(int64_t until) {
	running = PAINTER;
	arc68kRun(&board.painter, &wide, faster(until));
	board.at[PAINTER] = paced(board.painter.clock);
}

static void runOther(int64_t until) {
	running = OTHER;
	arc6801Run(&board.other, &otherBus, until);
	board.at[OTHER] = board.other.clock;
}

// --- The board ---

static void fmClockSet(void) {
	board.fmClock.hertz = FM_HERTZ, board.fmClock.base = HERTZ;
}

static void loadedState(void) {
	arc6809Loaded(&board.main);
	arc6502Loaded(&board.sound[0]);
	arc6502Loaded(&board.sound[1]);
	arc68kLoaded(&board.painter);
	arc6801Loaded(&board.other);
	wsg8Loaded(&board.wsg);
	ym2151Loaded(&board.fm);
	arcDacLoaded(&board.dac, SPEECH_STEPS);
	fmClockSet();
	board.fmClock.rest %= board.fmClock.base;
	arcStreamLoaded(&voices);
	arcStreamLoaded(&tones);
	arcStreamLoaded(&speech);
	int64_t const clocks[CPUS] = { board.main.clock, board.sound[0].clock, board.sound[1].clock, board.painter.clock, board.other.clock };
	for (unsigned i = 0; i < CPUS; i++) {
		board.at[i] = clocks[i];
	}
	board.mixes = board.mixes < 0 || board.mixes > MIXED ? MIXED : board.mixes;
	board.mixedPart &= UINT32_MAX;
	board.converter &= 3, board.channel &= 7;
	bool const waits = board.converter != IDLE && board.converted >= 0 && board.converted <= CONVERSION;
	board.converter = waits ? board.converter : IDLE, board.converted = waits ? board.converted : INT64_MAX;
	board.mainCalls &= 1, board.wideCalls &= 1, board.otherCalls &= 1, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.text);
	arcTilesFree(&hw.back);
	arcTilesFree(&hw.small);
	arcTilesFree(&hw.large);
}

static bool tilesLoad(void) {
	struct ArcMemory *const text = arcMemory("txtiles"), *const back = arcMemory("bgtiles");
	const struct ArcMemory *const small = arcMemory("spr16tiles"), *const large = arcMemory("spr32tiles");
	if (!text || !back || back->size < 0x10000 || !small || !large) {
		return false;
	}
	for (unsigned i = 0x4000; i-- > 0;) {               // the background's third plane: a byte has two tiles' lines in it
		uint8_t const two = back->data[0x8000 + i];
		back->data[0x8000 + 2 * i] = two >> 4, back->data[0x8000 + 2 * i + 1] = two & 15;
	}
	struct ArcLayout t = { .width = 8, .height = 8, .planes = 2, .count = 512, .step = 128, .plane = { 0, 4 } };
	struct ArcLayout b = { .width = 8, .height = 8, .planes = 3, .count = 2048, .step = 128, .plane = { 0x40004, 0, 4 } };
	for (unsigned i = 0; i < 8; i++) {
		t.x[i] = (i < 4 ? 64 : 0) + (i & 3), t.y[i] = 8 * i;
		b.x[i] = (i >> 2) * 8 + (i & 3), b.y[i] = 16 * i;
	}
	struct ArcLayout s = { .width = 32, .height = 32, .planes = 4, .count = 128, .step = 2048, .plane = { 0, 4, 0x40000, 0x40004 } };
	for (unsigned i = 0; i < 32; i++) {
		s.x[i] = (i >> 2) * 8 + (i & 3), s.y[i] = 64 * i;
	}
	struct ArcLayout l = s;
	l.count = 1024, l.plane[2] = 0x200000, l.plane[3] = 0x200004;
	return arcTilesLoad(&hw.text, text, &t) && arcTilesLoad(&hw.back, back, &b) && arcTilesLoad(&hw.small, small, &s) && arcTilesLoad(&hw.large, large, &l);
}

static void colorsLoad(const uint8_t* p) {
	for (unsigned i = 0; i < COLORS; i++) {
		hw.colors[i] = (uint32_t) (p[i] & 15) * 0x110000 | (uint32_t) (p[COLORS + i] & 15) * 0x1100 | (p[2 * COLORS + i] & 15u) * 0x11;
	}
	const uint8_t* const table = p + TABLE;
	for (unsigned i = 0; i < 0x400; i++) {
		hw.textPens[i >> 2][i & 3] = table[i] == 7 ? ARC_CLEAR : table[i];
		uint16_t const color = (uint16_t) (table[0x400 + i] | 0x300);
		hw.spritePens[i >> 4][i & 15] = color == ALWAYS_CLEAR ? ARC_CLEAR : color;
		hw.masks[i >> 4] |= color == MASK;
	}
	for (unsigned i = 0; i < 0x200; i++) {
		hw.backPens[i >> 3][i & 7] = (uint16_t) i;
	}
	for (unsigned i = 0; i < 0x100; i++) {
		hw.road.pens[i] = table[0x800 + i] == table[0x8FF] ? ARC_CLEAR : (uint16_t) (table[0x800 + i] | 0x200);
	}
	hw.road.left = -64 - LEFT;
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	memset(&mainBus, 0, sizeof(mainBus));
	memset(soundBus, 0, sizeof(soundBus));
	memset(&wide, 0, sizeof(wide));
	memset(&otherBus, 0, sizeof(otherBus));
	const struct ArcMemory *const main = arcMemory("maincpu"), *const music = arcMemory("audiocpu1"), *const talk = arcMemory("audiocpu2");
	const struct ArcMemory *const inside = arcMemory("mcu"), *const outside = arcMemory("mcusub"), *const p = arcMemory("proms");
	struct ArcMemory* const painter = arcMemory("sub");
	bool fine = main && main->size >= 0x10000 && music && music->size >= 0x10000 && talk && talk->size >= 0x10000;
	fine = fine && inside && outside && outside->size >= 0x4000 && painter && painter->size >= 0x100000 + WIDE && p && p->size >= TABLE + 0x900;
	if (!fine || !tilesLoad()) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		unload();
		return false;
	}
	colorsLoad(p->data);
	static const char* const levels[3] = { "PEDAL", "STICKX", "STICKY" };
	for (unsigned i = 0; i < 3; i++) {
		hw.levels[i] = arcPort(levels[i]);
	}
	hw.in[0] = arcPort("IN0"), hw.in[1] = arcPort("IN1"), hw.switches[0] = arcPort("DSW1"), hw.switches[1] = arcPort("DSW2");
	hw.waves = (struct Wsg8Wiring) { .sides = true };

	mainBus.readOther = mainRead, mainBus.writeOther = mainWrite;
	arc6809Map(&mainBus, 0x0000, 0x3FFF, board.ram, board.ram);
	arc6809Map(&mainBus, 0x6000, 0x7FFF, board.shared, board.shared);
	arc6809Map(&mainBus, 0x8000, 0xFFFF, main->data + 0x8000, NULL);

	soundBus[0].readOther = musicRead, soundBus[0].writeOther = musicWrite, soundBus[1].readOther = speechRead, soundBus[1].writeOther = speechWrite;
	for (unsigned i = 0; i < 2; i++) {
		soundBus[i].kind = ARC_65C02;
		arc6502Map(&soundBus[i], 0x0000, 0x00FF, board.soundRam, board.soundRam);
		arc6502Map(&soundBus[i], 0x0100, 0x01FF, board.stacks[i], board.stacks[i]);
		arc6502Map(&soundBus[i], 0x8000, 0xFFFF, (i ? talk : music)->data + 0x8000, NULL);
	}
	arc6502Map(&soundBus[0], 0x0200, 0x02FF, board.more, board.more);
	arc6502Map(&soundBus[0], 0x3000, 0x30FF, board.said, board.said);

	arcWordsToHost(painter->data, painter->size & ~1u);
	wide.readOther = wideRead, wide.writeOther = wideWrite, wide.acknowledge = wideTaken;
	arc68kMap(&wide, 0x000000, WIDE - 1, painter->data, NULL);
	arc68kMap(&wide, 0x100000, 0x100000 + WIDE - 1, painter->data + 0x100000, NULL);
	arc68kMap(&wide, 0x200000, 0x200000 + OWN - 1, board.own, board.own);
	arc68kMap(&wide, 0x500000, 0x51FFFF, NULL, board.road);

	otherBus.kind = ARC_63701, otherBus.program = inside->data, otherBus.size = inside->size;
	otherBus.read = otherRead, otherBus.write = otherWrite, otherBus.in = portIn, otherBus.out = portOut;
	for (unsigned i = 0; i < 0x40; i++) {
		otherBus.pages[0x80 + i] = outside->data + (i << 8);
	}
	static void (*const runs[CPUS])(int64_t) = { runMain, runMusic, runSpeech, runPainter, runOther };
	for (unsigned i = 0; i < CPUS; i++) {
		hw.turns.cpus[i] = (struct TurnsCpu) { runs[i], &board.at[i], cycles[i], NULL, 0 };
	}
	hw.turns.count = CPUS, hw.turns.longest = SLICE, hw.turns.next = next, hw.turns.happen = happen;

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / FRAME, arcOutput.soundRate = WSG8_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcKept = (struct ArcKept) { board.kept, KEPT };
	arcWork = (struct ArcWork) { board.ram, RAM, 0x0000 };
	arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0x0000 };
	arcWatched[1] = (struct ArcWork) { board.shared, SHARED, 0x6000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.sprites, sizeof(board.sprites), 0x400000 };
	arcWatched[3] = (struct ArcWork) { board.soundRam, 0x100, 0x0000 };
	arcWatched[4] = (struct ArcWork) { board.said, 0x100, 0x3000 };
	arcWatched[5] = (struct ArcWork) { board.kept, KEPT, 0xC800 };
	arcWatched[6] = (struct ArcWork) { board.wsg.ram, WSG8_RAM, 0x4000 };
	arcStatePart(&board, sizeof(board), loadedState);
	arcStreamPart(&voices);
	arcStreamPart(&tones);
	arcStreamPart(&speech);
	memset(board.kept, 0xFF, KEPT);
	return true;
}

static void power(void) {
	static uint8_t before[KEPT];
	memcpy(before, board.kept, KEPT);
	memset(&board, 0, sizeof(board));
	memcpy(board.kept, before, KEPT);
	fmClockSet();
	board.converted = INT64_MAX, board.mixes = MIXED;
	running = MAIN;
	arc6809Power(&board.main, &mainBus);
	for (unsigned i = 0; i < 2; i++) {
		running = MUSIC + i;
		arc6502Power(&board.sound[i], &soundBus[i]);
	}
	running = PAINTER;
	arc68kPower(&board.painter, &wide);
	running = OTHER;
	arc6801Power(&board.other, &otherBus);
	wsg8Power(&board.wsg);
	ym2151Power(&board.fm);
	arcDacPower(&board.dac);
	arcStreamSet(&voices, WSG8_RATE, arcOutput.soundRate, 0.4);
	arcStreamSet(&tones, (double) FM_HERTZ / YM2151_SAMPLE, arcOutput.soundRate, 1.0);
	arcStreamSet(&speech, SPEECH_RATE, arcOutput.soundRate, 0.4);
	board.late = arcMameLike;                            // (MAME's screens start at a blank that nobody is told of)
}

static void blank(void) {                                // (an interrupt that is off is on again after one blank)
	memcpy(board.shown, board.sprites, sizeof(board.shown));
	if (board.mainCalls) {
		board.main.irq = board.main.irqOnce = 1;
	}
	if (board.wideCalls) {
		arc68kIrq(&board.painter, 1);
	}
	if (board.otherCalls) {
		arc6801Once(&board.other);
	}
	board.mainCalls = board.otherCalls = 1;
}

static void frame(void) {
	if (!board.late) {
		blank();
	}
	board.late = 0;
	turnsRun(&hw.turns, 0, FRAME);
	voicesTo(FRAME);
	ym2151To(&board.fm, arcCycles(&board.fmClock, FRAME), &tones);
	arcDacTo(&board.dac, SPEECH_STEPS, FRAME / SOUND_CYCLE, &speech);
	show();

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&voices, sums, SAMPLES);
	arcStreamMix(&tones, sums, SAMPLES);
	arcStreamMix(&speech, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);

	wsg8Frame(&board.wsg, SAMPLES);
	ym2151Frame(&board.fm, arcClockFrame(&board.fmClock, FRAME));
	arcDacFrame(&board.dac, FRAME / SOUND_CYCLE);
	board.main.clock -= (int64_t) FRAME / MAIN_CYCLE * arcCpuPercent / 100;
	arc6502Frame(&board.sound[0], FRAME / SOUND_CYCLE);
	arc6502Frame(&board.sound[1], FRAME / SOUND_CYCLE);
	arc68kFrame(&board.painter, (int64_t) FRAME / WIDE_CYCLE * arcCpuPercent / 100);
	arc6801Frame(&board.other, FRAME / OTHER_CYCLE);
	for (unsigned i = 0; i < CPUS; i++) {
		board.at[i] -= FRAME / cycles[i];
	}
	board.mixes -= FRAME;
	board.converted -= board.converted == INT64_MAX ? 0 : FRAME;
}

static void mode(void) {
}

const struct ArcBoard tceptorBoard = { "Namco's road shooter board", load, unload, power, frame, mode };
