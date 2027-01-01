/* Copyright (c) Mark McDougall, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seibu/stfight.cpp and stfight_dev.cpp (BSD-3-Clause). */

// Seibu's board of empcity (1986): an encrypted Z80, two maps in ROMs of 128 by 256 tiles of 16 dots, a map of text, 128 sprites that lie before or
// behind the front map, a 68705 that watches the coins and plays recorded sounds through an MSM5205, and a second Z80 with two YM2203s.

#include "stfight.h"
#include "../cpu6805.h"
#include "../msm5205.h"
#include "../tiles.h"
#include "opnsound.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 3000000, CHIP_HERTZ = 1500000, BASE_HERTZ = 12000000, TICKS_FRAME = BASE_HERTZ / 60, LINES = 256,
	BEAT = 1500, CAPTURE = 938,              // the MSM5205's 8 kHz; and when it takes a nibble after its clock's rise: at the fall, and 6 of its cycles
	WIDTH = 256, HEIGHT = 224, TOP = 16, PROGRAM = 0x8000, BANK = 0x4000, BANKED = 0x10000, BANKS = 2, CLEAR = 15,
	COLORS = 256, BODIES = 0x1000, BODY = 32, LETTERS = 0x400, BEHIND = 0x100,
	TURNED = 0x01, FRONT_ON = 0x10, REAR_ON = 0x20, BODIES_ON = 0x40, TEXT_ON = 0x80,
	COIN_1 = 0x01, COIN_2 = 0x02, SILENT = 0x04, NO_NMI = 0x08, EMPTY = 0x10, READ = 0x20,
	RST_08 = 0xCF, RST_10 = 0xD7,
};
enum Port { P1, P2, START, DSW0, DSW1, COIN, PORTS };

static struct {
	struct ArcZ80 cpu;
	struct ArcClock clock, guardClock;
	struct Arc6805 guard;
	int64_t beatAt, captureAt;               // the MSM5205's next ones, in ticks
	uint8_t work[0x1000];
	uint8_t bodies[BODIES];
	uint8_t letters[2 * LETTERS];
	uint8_t palette[2 * COLORS];
	uint8_t regs[9];                         // the maps' places, and what is seen
	uint8_t bodyBank;
	uint8_t coins;                           // low: one came
	uint8_t told, untold;                    // to the 68705; and whether it has read that
	uint8_t from;                            // where the recorded sound begins, in 256 bytes
	uint8_t pins;                            // the 68705's port C
	uint8_t half;                            // of the MSM5205's clock's beats, for the 68705's /INT
	uint32_t at;                             // the next nibble
	struct Msm5205 voice;
	uint8_t nibble, late, spare[2];
} board;
static struct {
	const uint32_t* port[PORTS];
	uint8_t* program;
	const uint8_t* samples;
	uint32_t sampleSize;
	const uint8_t *rearMap, *frontMap, *colors[4];  // rear, front, sprites, text
	struct ArcTiles letters, front, rear, bodies;
	uint8_t opcodes[PROGRAM];
	uint16_t pens[32 * 16], letterPens[16 * 4];
} hw;
static struct ArcZ80Bus bus;
static struct Arc6805Bus guardBus;
static struct ArcStream voice;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- The 68705 and what it plays ---

static uint8_t guardIn(unsigned port) {
	return port == 1 ? (uint8_t) (*hw.port[COIN] << 6 | (board.untold ? 0 : EMPTY) | (board.told & 15)) : 0xFF;
}

static void guardOut(unsigned port, uint8_t data, uint8_t driven) {
	(void) driven;
	if (port == 0) {
		board.from = data;
	} else if (port == 1) {
		board.untold &= data & READ ? 1 : 0;
	} else {
		uint8_t const fell = board.pins & ~data;
		board.coins &= (uint8_t) ~(fell & (COIN_1 | COIN_2));
		if (fell & SILENT) {
			board.at = (uint32_t) board.from << 9;
		}
		if (fell & NO_NMI) {
			board.cpu.nmi |= 1;
		}
		board.pins = data;
	}
}

static void guardTo(uint64_t ticks) {
	int64_t const until = (int64_t) ticks;
	while (board.beatAt <= until || board.captureAt <= until) {
		bool const beat = board.beatAt < board.captureAt;
		arc6805Run(&board.guard, &guardBus, arcCycles(&board.guardClock, (uint64_t) (beat ? board.beatAt : board.captureAt)));
		if (beat) {
			arc6805Line(&board.guard, board.half);
			board.half ^= 1;
			if (!(board.pins & SILENT)) {
				uint32_t const at = board.at >> 1 & 0x7FFF;
				uint8_t const both = at < hw.sampleSize ? hw.samples[at] : 0;
				board.nibble = board.at & 1 ? both & 15 : both >> 4;
				board.at++;
			}
			board.captureAt = board.beatAt + CAPTURE, board.beatAt += BEAT;
			continue;
		}
		if (board.pins & SILENT) {
			msm5205Reset(&board.voice);
		} else {
			msm5205Next(&board.voice, board.nibble);
		}
		int const level = board.voice.level & ~3;
		arcStreamAdd(&voice, level, level);
		board.captureAt = INT64_MAX;
	}
	arc6805Run(&board.guard, &guardBus, arcCycles(&board.guardClock, ticks));
}

static void voiceMix(int32_t* sums, unsigned count) {
	arcStreamMix(&voice, sums, count);
}

// --- The picture ---

static struct ArcCell rearCell(unsigned column, unsigned row) {
	unsigned const at = (column & 0x0E) >> 1 | (row & 0x0F) << 3 | (column & 0x70) << 3 | (row & 0x80) << 3 | (row & 0x10) << 7 | (column & 1) << 12 | (row & 0x60) << 8;
	unsigned const looks = hw.rearMap[0x8000 + at];
	return (struct ArcCell) { ((looks & 0x80) << 1 | hw.rearMap[at]) * 2 + (looks >> 5 & 1), hw.pens + (looks & 7) * 16, false, false };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	unsigned const at = (column & 0x0F) | (row & 0x0F) << 4 | (column & 0x70) << 4 | (row & 0xF0) << 7;
	unsigned const looks = hw.frontMap[0x8000 + at];
	return (struct ArcCell) { (looks & 0x80) << 2 | (looks & 0x20) << 3 | hw.frontMap[at], hw.pens + (looks & 7) * 16, false, false };
}

static struct ArcCell letterCell(unsigned column, unsigned row) {
	unsigned const at = row * 32 + column, looks = board.letters[LETTERS + at];
	return (struct ArcCell) { (looks & 0x80) << 1 | board.letters[at], hw.letterPens + (looks & 15) * 4, looks & 0x20, looks & 0x40 };
}

enum { DOTS = WIDTH * HEIGHT };
enum Layer { REAR, FRONT, BODY_LAYER, TEXT };
// Each layer's dots go through a PROM of its own to one of its 64 colors
static void layerPut(uint8_t* to, const uint16_t* from, enum Layer layer, unsigned mask, unsigned is) {
	static const uint8_t first[] = { 0x00, 0x40, 0x80, 0xC0 };
	for (unsigned i = 0; i < DOTS; i++) {
		if (from[i] != ARC_CLEAR && (from[i] & mask) == is) {
			uint8_t const color = hw.colors[layer][from[i] & 0xFF];
			if (layer != TEXT || (color & 15) != 15) {  // (the text's clear dots are known only behind the PROM)
				to[i] = (uint8_t) ((color & 0x3F) + first[layer]);
			}
		}
	}
}

static void bodiesDraw(struct ArcCanvas* c) {
	for (int i = BODIES - BODY; i >= 0; i -= BODY) {
		const uint8_t* const s = &board.bodies[i];
		int const x = s[3] >= 0xF0 && s[1] & 0x80 ? s[3] - 0x100 : s[3];
		if (s[2]) {
			arcDraw(c, &hw.bodies, (board.bodyBank & 4u) << 7 | (board.bodyBank & 1u) << 8 | s[0], hw.pens + ((s[1] & 15) | (s[1] & 0x20) >> 1) * 16,
				s[1] & 0x10, false, x, s[2] - TOP);
		}
	}
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint16_t dots[DOTS], bodies[DOTS];
	static uint8_t picture[DOTS];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT }, bodyCanvas = { .dots = bodies, .width = WIDTH, .height = HEIGHT };
	uint8_t const on = board.regs[7];
	uint32_t colors[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const low = board.palette[i], high = board.palette[COLORS + i];
		colors[i] = (low >> 4) * 0x11u << 16 | (low & 15) * 0x11u << 8 | (high & 15) * 0x11u;
	}
	memset(picture, 0, sizeof(picture));
	arcCanvasStart(&bodyCanvas, ARC_CLEAR);
	bodiesDraw(&bodyCanvas);
	if (on & REAR_ON) {
		arcCanvasStart(&canvas, ARC_CLEAR);
		arcMap(&canvas, &hw.rear, 128, 256, board.regs[4] | board.regs[5] << 8, (board.regs[6] | board.regs[8] << 8) + TOP, false, false, rearCell);
		layerPut(picture, dots, REAR, 0, 0);
	}
	if (on & BODIES_ON) {
		layerPut(picture, bodies, BODY_LAYER, BEHIND, BEHIND);
	}
	if (on & FRONT_ON) {
		arcCanvasStart(&canvas, ARC_CLEAR);
		arcMap(&canvas, &hw.front, 128, 256, board.regs[0] | board.regs[1] << 8, (board.regs[2] | board.regs[3] << 8) + TOP, false, false, frontCell);
		layerPut(picture, dots, FRONT, 0, 0);
	}
	if (on & BODIES_ON) {
		layerPut(picture, bodies, BODY_LAYER, BEHIND, 0);
	}
	if (on & TEXT_ON) {
		arcCanvasStart(&canvas, ARC_CLEAR);
		arcMap(&canvas, &hw.letters, 32, 32, 0, TOP, false, false, letterCell);
		layerPut(picture, dots, TEXT, 0, 0);
	}
	for (unsigned i = 0; i < DOTS; i++) {
		// (where the program puts things while it turns the picture isn't known: here it is the same picture the other way round)
		arcPicture[i] = colors[picture[on & TURNED && !arcMameLike ? DOTS - 1 - i : i]];
	}
}

// --- The Z80's bus ---

static uint8_t readOther(uint16_t at) {
	switch (at) {
	case 0xC200: return (uint8_t) *hw.port[P1];
	case 0xC201: return (uint8_t) *hw.port[P2];
	case 0xC202: return (uint8_t) *hw.port[START];
	case 0xC203: return (uint8_t) *hw.port[DSW0];
	case 0xC204: return (uint8_t) *hw.port[DSW1];
	case 0xC205:
		guardTo(nowTicks());
		return board.coins;
	default: return at >= 0xD800 && at < 0xD809 ? board.regs[at - 0xD800] : 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	switch (at) {
	case 0xC500: opnSoundSend(nowTicks(), data | 0x80); break;
	case 0xC600:
		guardTo(nowTicks());
		board.told = data & 15, board.untold = 1;
		break;
	case 0xC700:                                 // (the coins are seen)
		guardTo(nowTicks());
		board.coins |= ~data & (COIN_1 | COIN_2);
		break;
	case 0xC807: board.bodyBank = data; break;
	default:
		if (at >= 0xD800 && at < 0xD809) {
			board.regs[at - 0xD800] = data;
		}
		break;                                   // (C804: the coins' counters; C806 isn't known)
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- The board's side ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.guardClock.hertz = HERTZ / 4;
	board.clock.base = board.guardClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= BASE_HERTZ, board.guardClock.rest %= BASE_HERTZ;
	arcZ80Loaded(&board.cpu);
	arc6805Loaded(&board.guard);
	msm5205Loaded(&board.voice);
	arcStreamLoaded(&voice);
	board.beatAt = board.beatAt < 0 || board.beatAt > 2 * BEAT ? BEAT / 2 : board.beatAt;
	board.captureAt = board.captureAt < 0 ? 0 : board.captureAt;
	board.half &= 1, board.untold &= 1, board.nibble &= 15;
}

static void unload(void) {
	arcTilesFree(&hw.letters), arcTilesFree(&hw.front), arcTilesFree(&hw.rear), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(struct ArcTiles* to, const char* tag, bool pairs) {
	const struct ArcMemory* const m = arcMemory(tag);
	struct ArcLayout l = { .width = 16, .height = pairs ? 32 : 16, .planes = 4, .count = pairs ? 512 : 1024, .step = pairs ? 1024 : 512 };
	if (!m || m->size < 0x20000) {
		return false;
	}
	for (unsigned i = 0; i < 4; i++) {
		l.plane[i] = (i < 2 ? 0x80000 : 0) + (pairs ? 4 - (i & 1) * 4 : (i & 1) * 4);
	}
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = (i & 3) + (i & 4) * 2 + (i & 8) * (pairs ? 64 : 32), l.y[i] = i * 16, l.y[16 + i] = 256 + i * 16;
	}
	if (!arcTilesLoad(to, m, &l)) {
		return false;
	}
	if (pairs) {                                 // (of the rear map's tiles, two at a time lie in each other's gaps)
		to->height = 16, to->count *= 2;
	}
	return true;
}

static bool lettersLoad(void) {
	const struct ArcMemory* const m = arcMemory("stfight_vid:tx_gfx");
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 2, .count = 512, .step = 128, .plane = { 4, 0 } };
	for (unsigned i = 0; i < 8; i++) {
		l.x[i] = (i & 3) + (i & 4) * 2, l.y[i] = i * 16;
	}
	return m && m->size >= 0x2000 && arcTilesLoad(&hw.letters, m, &l);
}

static inline unsigned bit(unsigned of, unsigned n) {
	return of >> n & 1;
}

// The program's first half is encrypted, opcodes and data each their own way
static void decrypt(void) {
	for (unsigned at = 0; at < PROGRAM; at++) {
		unsigned const s = hw.program[at], kept = s & 0xA6;
		hw.opcodes[at] = (uint8_t) (kept | (bit(s, 1) ^ bit(s, 3)) << 6 | (bit(~s, 6) ^ bit(at, 7)) << 4 | (bit(~s, 0) ^ bit(at, 1)) << 3 | (bit(s, 1) ^ bit(s, 4)));
		hw.program[at] = (uint8_t) (kept | (bit(~s, 0) ^ bit(s, 1)) << 6 | (bit(s, 3) ^ bit(at, 0)) << 4 | (bit(s, 4) ^ bit(at, 4)) << 3 | (bit(~s, 6) ^ bit(at, 0)));
	}
}

static const uint8_t* bytes(const char* tag, uint32_t atLeast) {
	const struct ArcMemory* const m = arcMemory(tag);
	return m && m->size >= atLeast ? m->data : NULL;
}

static bool load(char* problem, size_t size) {
	static const char* const portNames[PORTS] = { "P1", "P2", "START", "DSW0", "DSW1", "COIN" };
	static const struct OpnSoundWires wires = {
		.memory = true, .chip = { 0xC000, 0xC800 }, .latch = 0xF000, .ram = 0xF800, .rom = 0x8000, .hertz = HERTZ, .chipHertz = CHIP_HERTZ,
		.fm = 0.10, .psg = 0.15, .divider = 2, .once = true, .more = voiceMix,
	};
	const char* const name = arcGame.set->machine;
	bool const plain = !strcmp(name, "empcityubl");
	memset(&hw, 0, sizeof(hw));
	if (!plain && strcmp(name, "stfight")) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", name);
		return false;
	}
	const struct ArcMemory* const samples = arcMemory("adpcm");
	hw.program = (uint8_t*) bytes("maincpu", BANKED + BANKS * BANK);
	hw.rearMap = bytes("stfight_vid:bg_map", 0x10000), hw.frontMap = bytes("stfight_vid:fg_map", 0x10000);
	hw.colors[REAR] = bytes("stfight_vid:bg_clut", 0x100), hw.colors[FRONT] = bytes("stfight_vid:fg_clut", 0x100);
	hw.colors[BODY_LAYER] = bytes("stfight_vid:spr_clut", 0x100), hw.colors[TEXT] = bytes("stfight_vid:tx_clut", 0x100);
	guardBus = (struct Arc6805Bus) { .program = bytes("mcu", 0x800), .in = guardIn, .out = guardOut };
	if (!hw.program || !samples || !hw.rearMap || !hw.frontMap || !hw.colors[0] || !hw.colors[1] || !hw.colors[2] || !hw.colors[3] || !guardBus.program
		|| !lettersLoad() || !tilesLoad(&hw.front, "stfight_vid:fg_gfx", false) || !tilesLoad(&hw.rear, "stfight_vid:bg_gfx", true)
		|| !tilesLoad(&hw.bodies, "stfight_vid:spr_gfx", false) || !opnSoundLoad(&wires, arcMemory("audiocpu"), BASE_HERTZ)) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	hw.samples = samples->data, hw.sampleSize = samples->size;
	for (unsigned i = 0; i < 32 * 16; i++) {
		hw.pens[i] = i % 16 == CLEAR ? ARC_CLEAR : (uint16_t) i;
	}
	for (unsigned i = 0; i < 16 * 4; i++) {
		hw.letterPens[i] = (uint16_t) i;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(portNames[i]);
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	if (!plain) {
		decrypt();
	}
	arcZ80Map(&bus, 0x0000, PROGRAM - 1, hw.program, NULL);
	for (unsigned page = 0; !plain && page < PROGRAM / 256; page++) {
		bus.fetch[page] = hw.opcodes + page * 256;
	}
	arcZ80Map(&bus, 0x8000, 0xBFFF, hw.program + BANKED, NULL);  // (the other bank is never asked for)
	arcZ80Map(&bus, 0xC000, 0xC1FF, board.palette, board.palette);
	arcZ80Map(&bus, 0xD000, 0xD7FF, board.letters, board.letters);
	arcZ80Map(&bus, 0xE000, 0xEFFF, board.work, board.work);
	arcZ80Map(&bus, 0xF000, 0xFFFF, board.bodies, board.bodies);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.aspect = 4.0 / 3.0, arcOutput.frameRate = 60;
	arcWork = (struct ArcWork) { board.work, sizeof(board.work), 0xE000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { board.bodies, sizeof(board.bodies), 0xF000 };
	arcWatched[2] = (struct ArcWork) { board.letters, sizeof(board.letters), 0xD000 };
	arcWatched[3] = (struct ArcWork) { board.palette, sizeof(board.palette), 0xC000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&voice);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.late = arcMameLike;                    // (MAME's screens start at a blank that nobody is told of)
	board.coins = COIN_1 | COIN_2, board.pins = 0xFF, board.from = 0xFF, board.told = 15;
	board.beatAt = BEAT / 2, board.captureAt = INT64_MAX;
	board.regs[7] = FRONT_ON | REAR_ON | TEXT_ON;  // (the program tells of its RAM before it has written here)
	clocksSet();
	opnSoundPower();
	arcStreamSet(&voice, (double) BASE_HERTZ / BEAT, arcOutput.soundRate, 0.50 * 8);
	arc6805Power(&board.guard, &guardBus);
	arcZ80Power(&board.cpu);
}

static void ask(uint8_t restart) {
	board.cpu.irq = 1, board.cpu.vector = restart;
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	if (!board.late) {
		ask(RST_08);
		opnSoundAsk(0);
	}
	for (uint32_t at = BEAT / 2; at <= TICKS_FRAME; at += BEAT / 2) {  // (the 68705 can bring the other's NMI)
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, at));
		guardTo(at);
		if (at == TICKS_FRAME / 2 + (TICKS_FRAME / 2 % (BEAT / 2) ? BEAT / 2 - TICKS_FRAME / 2 % (BEAT / 2) : 0)) {
			opnSoundAsk(TICKS_FRAME / 2);
			if (!board.late) {
				ask(RST_10);
			}
		}
	}
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	guardTo(TICKS_FRAME);
	board.late = 0;
	draw();
	opnSoundFrame(TICKS_FRAME);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	board.guard.clock -= arcClockFrame(&board.guardClock, TICKS_FRAME);
	board.beatAt -= TICKS_FRAME;
	board.captureAt -= board.captureAt == INT64_MAX ? 0 : TICKS_FRAME;
}

static void mode(void) {
}

const struct ArcBoard stfightBoard = { "Seibu's board of empcity", load, unload, power, frame, mode };
