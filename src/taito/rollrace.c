/* Copyright (c) Pierpaolo Prazzoli
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/rollrace.cpp (BSD-3-Clause). */

// Kaneko's board of 1983 that Taito sold: a Z80, a road that is whole pictures out of ROM, 32 objects of 32 dots, and characters whose columns
// move by themselves; and a second Z80 with three PSGs. (What makes the noises of the skates on the board, by itself, nobody has written down.)

#include "rollrace.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 24000000, TICKS_FRAME = BASE_HERTZ / 60,  // (60 frames a second is a guess)
	CPU_HERTZ = BASE_HERTZ / 8, SOUND_HERTZ = BASE_HERTZ / 16, STEP_HERTZ = SOUND_HERTZ / PSG_CLOCKS, STEPS = 4, SOUND_RATE = STEP_HERTZ / STEPS,
	BEAT = SOUND_HERTZ / 240,                               // the sound program's NMI
	WIDTH = 256, TOP = 16, HEIGHT = 224, SETS = 32, COLORS = 256,
	RAM = 0x1000, TEXT = 0x400, COLUMNS = 0x100, OBJECTS = 0x100, SOUND_RAM = 0x1000, ROAD = 0x400, ROAD_LOOKS = 0x4000, PSGS = 3,
};
enum Port { P1, P2, SYSTEM, DSW1, DSW2, PORTS };
enum Switch { TURNED = 0, ASKS = 1, FIRST_BANK = 4, UPPER_BANK = 5, OBJECT_BANK = 6 };  // (FC00-FC07, a bit each)

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock, stepClock;
	struct Psg psg[PSGS];
	uint8_t ram[RAM], text[TEXT], columns[COLUMNS], objects[OBJECTS], soundRam[SOUND_RAM];
	uint8_t switches, asked;                  // asked: the blank's NMI, until the program lets go of it
	uint8_t page, upsideDown, pen, color;     // the road's, and what is behind it
	uint8_t command, soundAsks, late;
	uint8_t spare[7];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* road;
	struct ArcTiles text, road8, objects[3];
	uint16_t pens[SETS][8];
	uint32_t colors[COLORS];
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct PsgWiring wiring;
static struct ArcStream notes[PSGS];

static bool on(enum Switch which) {
	return board.switches >> which & 1;
}

// --- The sound ---

static void psgTicks(uint64_t ticks) {
	int64_t const step = arcCycles(&board.stepClock, ticks);
	for (unsigned n = 0; n < PSGS; n++) {
		psgTo(&board.psg[n], &wiring, step, &notes[n]);
	}
}

static uint8_t soundRead(uint16_t at) {
	return at == 0x3000 ? board.command : 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	unsigned const n = (at >> 12) - 4;
	if (at == 0x3000) {
		board.soundAsks = data & 1;
	} else if (n < PSGS && (at & 0xFFF) < 2) {
		if (at & 1) {
			psgTicks(arcTicks(&board.soundClock, arcZ80Now()));
			psgWrite(&board.psg[n], &wiring, data);
		} else {
			psgAddress(&board.psg[n], data);
		}
	}
}

static void beat(int64_t now) {
	(void) now;
	board.sound.nmi |= board.soundAsks;
	board.sound.event += BEAT;
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

// --- The game's bus ---

static uint8_t readOther(uint16_t at) {
	switch (at) {
	case 0xD900: return 0x51;  // (its program wants it there)
	case 0xF800: return (uint8_t) *hw.port[P1];
	case 0xF801: return (uint8_t) *hw.port[P2];
	case 0xF802: return (uint8_t) *hw.port[SYSTEM];
	case 0xF804: return (uint8_t) *hw.port[DSW1];
	case 0xF805: return (uint8_t) *hw.port[DSW2];
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0xFC00 && at < 0xFC08) {
		board.switches = (uint8_t) ((board.switches & ~(1u << (at & 7))) | (data & 1u) << (at & 7));
		board.asked = board.asked && on(ASKS);
		return;
	}
	switch (at) {
	case 0xE800:
		soundTo(arcTicks(&board.clock, arcZ80Now()));
		board.command = data;
		break;
	case 0xF400:
		board.color = data & (SETS - 1);
		break;
	case 0xF801:
		board.pen = data;
		break;
	case 0xF802:
		board.page = data & 0x1F;
		break;
	case 0xF803:
		board.upsideDown = data & 1;
		break;
	default:
		break;
	}
	if (at == 0xF802) {
		board.page |= data & 0x80;
	}
}

// --- The picture ---

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	bool const turned = on(TURNED), down = board.upsideDown, mirrored = board.page >> 7;
	arcCanvasStart(&canvas, board.pen);
	const uint8_t* const road = hw.road + (board.page & 0x0F) * ROAD + (board.page & 0x10 ? (size_t) ROAD_LOOKS : 0);
	for (int i = ROAD - 1; i >= 0; i--) {
		int const across = i % 32, row = mirrored ? i / 32 : 31 - i / 32;
		// (a page past the ROM's sixteenth would have the looks for its tiles, and nothing for its looks: no program asks for one)
		unsigned const look = board.page & 0x10 ? 0 : road[i + ROAD_LOOKS];
		arcDraw(&canvas, &hw.road8, road[i] | (unsigned) look >> 6 << 8, hw.pens[board.color], turned, mirrored == down,
			(turned ? 31 - across : across) * 8, (down ? 31 - row : row) * 8 - TOP);
	}
	for (int i = 0x80 - 4; i >= 0; i -= 4) {
		const uint8_t* const o = board.objects + i;
		int const x = o[3] - 16, y = o[0] - 16;
		if (x && y) {
			unsigned const bank = o[1] & 0x40 ? 1 + on(OBJECT_BANK) : 0;
			arcDraw(&canvas, &hw.objects[bank], o[1] & 0x3F, hw.pens[o[2] & (SETS - 1)], turned, (o[1] >> 7) == down, turned ? 224 - x : x, (down ? 224 - y : y) - TOP);
		}
	}
	unsigned const bank = (on(FIRST_BANK) | on(UPPER_BANK) << 1) << 8;
	for (unsigned column = 0; column < 32; column++) {
		unsigned const from = TOP + board.columns[column * 2];
		const uint16_t* const pens = hw.pens[board.columns[column * 2 + 1] & (SETS - 1)];
		for (int at = -(int) (from & 7), row = (int) (from >> 3); at < HEIGHT; at += 8, row++) {
			arcDraw(&canvas, &hw.text, board.text[((unsigned) row & 31) * 32 + column] | bank, pens, turned, turned, (int) (turned ? 31 - column : column) * 8,
				turned ? HEIGHT - 8 - at : at);
		}
	}
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.soundClock.hertz = SOUND_HERTZ, board.stepClock.hertz = STEP_HERTZ;
	board.clock.base = board.soundClock.base = board.stepClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	board.clock.rest %= BASE_HERTZ, board.soundClock.rest %= BASE_HERTZ, board.stepClock.rest %= BASE_HERTZ;
	clocksSet();
	for (unsigned n = 0; n < PSGS; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&notes[n]);
	}
	board.sound.event = board.sound.event < -ARC_Z80_LATE || board.sound.event > BEAT ? BEAT : board.sound.event;
	board.page &= 0x9F, board.upsideDown &= 1, board.color &= SETS - 1, board.asked &= 1, board.soundAsks &= 1, board.late &= 1;
}

static bool colorsSet(const struct ArcMemory* proms) {
	if (!proms || proms->size < 3 * COLORS) {
		return false;
	}
	for (unsigned i = 0; i < COLORS; i++) {
		uint32_t color = 0;
		for (unsigned n = 0; n < 3; n++) {
			unsigned const bits = proms->data[n * COLORS + i];
			color = color << 8 | ((bits & 1) * 0x0E + (bits >> 1 & 1) * 0x1F + (bits >> 2 & 1) * 0x42 + (bits >> 3 & 1) * 0x90);
		}
		hw.colors[i] = color;
		hw.pens[i >> 3][i & 7] = i & 7 ? (uint16_t) i : ARC_CLEAR;
	}
	return true;
}

static bool tilesLoad(void) {
	static const char* const sets[3] = { "sprites_0", "sprites_1", "sprites_2" };
	uint32_t const plane = 0x2000 * 8;
	struct ArcLayout const small = { 8, 8, 3, 1024, 64, { 0, plane, 2 * plane }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	struct ArcLayout large = { 32, 32, 3, 64, 1024, { 2 * plane, plane, 0 }, { 0 }, { 0 } };
	const struct ArcMemory *const text = arcMemory("chars"), *const road = arcMemory("road");
	for (unsigned i = 0; i < 32; i++) {
		large.x[i] = (i >> 3) * 64 + (i & 7), large.y[i] = (i >> 3) * 256 + (i & 7) * 8;
	}
	for (unsigned n = 0; n < 3; n++) {
		const struct ArcMemory* const from = arcMemory(sets[n]);
		if (!from || !arcTilesLoad(&hw.objects[n], from, &large)) {
			return false;
		}
	}
	return text && road && arcTilesLoad(&hw.text, text, &small) && arcTilesLoad(&hw.road8, road, &small);
}

static void unload(void) {
	arcTilesFree(&hw.text);
	arcTilesFree(&hw.road8);
	for (unsigned n = 0; n < 3; n++) {
		arcTilesFree(&hw.objects[n]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "SYSTEM", "DSW1", "DSW2" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const second = arcMemory("audiocpu"), *const road = arcMemory("road_layout");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0xA000 || !second || second->size < 0x1000 || !road || road->size < 0x8000 || !colorsSet(arcMemory("proms")) || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.road = road->data;

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arcZ80Map(&bus, 0x0000, 0x9FFF, program->data, NULL);
	arcZ80Map(&bus, 0xC000, 0xCFFF, board.ram, board.ram);
	arcZ80Map(&bus, 0xE000, 0xE3FF, board.text, board.text);
	arcZ80Map(&bus, 0xE400, 0xE4FF, board.columns, board.columns);
	arcZ80Map(&bus, 0xF000, 0xF0FF, board.objects, board.objects);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.event = beat;
	arcZ80Map(&soundBus, 0x0000, 0x0FFF, second->data, NULL);
	arcZ80Map(&soundBus, 0x2000, 0x2FFF, board.soundRam, board.soundRam);
	wiring = (struct PsgWiring) { .steps = STEPS };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0xC000 };
	arcWatched[1] = (struct ArcWork) { board.text, sizeof(board.text), 0xE000 };
	arcWatched[2] = (struct ArcWork) { board.columns, 0x80, 0xE400 };
	arcWatched[3] = (struct ArcWork) { board.objects, sizeof(board.objects), 0xF000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned n = 0; n < PSGS; n++) {
		arcStreamPart(&notes[n]);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	board.sound.event = BEAT;
	for (unsigned n = 0; n < PSGS; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&notes[n], SOUND_RATE, SOUND_RATE, 0.1 * 0.5);
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	if (!board.late && on(ASKS)) {
		board.cpu.nmi |= !board.asked, board.asked = 1;
	}
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	soundTo(TICKS_FRAME);
	psgTicks(TICKS_FRAME);
	show();

	static int32_t sums[2 * ARC_SOUND_MAX], others[2 * ARC_SOUND_MAX];  // the first two are on the right, the third on the left
	unsigned const n = notes[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	memset(others, 0, 2 * n * sizeof(others[0]));
	arcStreamMix(&notes[2], sums, n);
	arcStreamMix(&notes[0], others, n);
	arcStreamMix(&notes[1], others, n);
	for (unsigned i = 0; i < n; i++) {
		sums[2 * i + 1] = others[2 * i + 1];
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
	int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	for (unsigned i = 0; i < PSGS; i++) {
		psgFrame(&board.psg[i], steps);
	}
}

static void mode(void) {
}

const struct ArcBoard rollraceBoard = { "Kaneko's board of 1983 with a road of pictures", load, unload, power, frame, mode };
