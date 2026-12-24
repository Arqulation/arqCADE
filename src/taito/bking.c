/* Copyright (c) Mike Balfour, Zsolt Vasvari
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/bking.cpp (BSD-3-Clause). */

// Taito's golf boards of 1982 to 1984, played with a trackball: a map of characters, two balls and a crow over it. All four are lines to one
// PROM of colors, which so decides what is seen where some are in one place. A chip looks for where a ball touches something of the
// ground. The sound is a Z80's with two AY-3-8910s and a DAC, and the last of the three games has a 68705 and more ROM.

#include "bking.h"
#include "../dac.h"
#include "../psg.h"
#include "../taitoguard.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 12000000, TICKS_FRAME = BASE_HERTZ / 60,  // (its authors' guess)
	CPU_HERTZ = 3000000, GUARD_HERTZ = 3000000 / 4,
	STEP = 2 * PSG_CLOCKS, STEPS = 4, SAMPLE = STEP * STEPS,  // of the sound chips, in the sound Z80's cycles: 46,875 samples a second
	SOUND_ASK = 81920,                                     // and between two of its interrupts
	WIDTH = 256, LINES_ALL = 256, TOP = 16, HEIGHT = 224,
	RAM = 0x400, FIELD = 0x800, EXTRA = 0x1000, MASKS = 32, PENS = 128, PALETTES = 4,
	WATCHDOG = 180,                                        // blanks
};
enum { BALL_1, BALL_2, CROW, OBJECTS };
enum Port { IN0, IN1, DSWA, DSWB, DSWC, BALL_1X, BALL_1Y, BALL_2X, BALL_2Y, PORTS };

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock, guardClock;
	struct TaitoGuard guard;
	struct Psg psg[2];
	struct ArcDac dac;
	uint8_t ram[RAM], field[FIELD], soundRam[RAM];
	uint8_t x[OBJECTS], y[OBJECTS], shape[OBJECTS];
	uint8_t crowTurned, turned, palette, player;
	uint8_t looks, kind, found[4];            // looks: for which ball the chip is to look, by how often it was told; kind: of ground
	uint8_t toSound, full, asks;              // the byte to the sound, that it is still to be read, and that this may interrupt
	uint8_t stopped;                          // the sound
	uint8_t extra[2];                         // the address in the ROM that the last has more of
	uint8_t quiet, watched, late;             // blanks since the program last said that it runs, once it has
	uint8_t spare[2];
} board;
static struct {
	const uint32_t* port[PORTS];
	bool guarded;
	const uint8_t *masks, *extra;
	struct ArcTiles characters, objects[OBJECTS];
	uint32_t colors[2][PALETTES * PENS];      // and MAME's
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct TaitoGuardWiring wiring;
static struct PsgWiring chips[2];
static struct ArcStream noises[2], voice;

static uint8_t input(enum Port n) {
	return (uint8_t) *hw.port[n];
}

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static void guardTo(uint64_t ticks) {
	if (hw.guarded) {
		taitoGuardRun(arcCycles(&board.guardClock, ticks));
	}
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static void latchSet(bool full, bool asks) {
	board.sound.nmi |= full && asks && !(board.full && board.asks);
	board.full = full, board.asks = asks;
}

// --- The buses ---

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint8_t portIn(uint16_t port) {
	uint8_t const n = (uint8_t) port;
	if (n < 5) {
		return input(IN0 + n);
	} else if (n < 7) {
		return input(BALL_1X + board.player * 2 + (n - 5));
	} else if (n < 0x20) {
		return (uint8_t) (board.found[(n - 7) / 8] << 4);
	} else if (!hw.guarded) {
		return 0;
	}
	switch (n) {
	case 0x2F:
		guardTo(nowTicks());
		return taitoGuardRead();
	case 0x4F:
		guardTo(nowTicks());
		return (uint8_t) ((board.guard.toFull ? 0 : 1) | (board.guard.fromFull ? 2 : 0));
	case 0x60: return hw.extra[(board.extra[1] << 8 | board.extra[0]) & (EXTRA - 1)];
	case 0x6F: return 0x31;  // (which it takes for a good ROM)
	default: return 0;
	}
}

static void portOut(uint16_t port, uint8_t data) {
	uint8_t const n = (uint8_t) port;
	switch (n) {
	case 0x00: case 0x02: case 0x04:
		board.x[n / 2] = (uint8_t) -data;
		break;
	case 0x01: case 0x03: case 0x05:
		board.y[n / 2] = (uint8_t) -data;
		break;
	case 0x06:
		board.looks++;
		break;
	case 0x07:
		board.quiet = 0, board.watched = 1;
		break;
	case 0x08:
		arcCoinLocks(15, data & 1 ? 0 : 15);
		board.player = data >> 1 & 1, board.turned = data >> 2 & 1, board.shape[CROW] = data >> 4;
		break;
	case 0x09:
		board.shape[BALL_1] = data & 7, board.shape[BALL_2] = data >> 3 & 7, board.kind = data >> 6;
		break;
	case 0x0A:
		board.crowTurned = !(data & 1), board.palette = data >> 1 & 3;
		if (board.stopped != (data >> 3 & 1)) {
			soundTo(nowTicks());
			board.stopped = data >> 3 & 1;
		}
		break;
	case 0x0B:
		soundTo(nowTicks());
		board.toSound = 0;
		for (unsigned i = 0; i < 8; i++) {  // (its lines are crossed)
			board.toSound |= (uint8_t) ((data >> i & 1) << (7 - i));
		}
		latchSet(true, board.asks);
		break;
	case 0x0D:
		board.looks = 0;
		memset(board.found, 0, sizeof(board.found));
		break;
	case 0x2F:
		if (hw.guarded) {
			guardTo(nowTicks());
			taitoGuardWrite(data);
		}
		break;
	case 0x6F: case 0x8F:
		board.extra[n == 0x6F] = data;
		break;
	default:
		break;
	}
}

static void chipTo(unsigned n) {
	psgTo(&board.psg[n], &chips[n], arcZ80Now() / STEP, &noises[n]);
}

static uint8_t soundRead(uint16_t at) {
	switch (at) {
	case 0x4401: case 0x4403: {
		unsigned const n = at >> 1 & 1;
		chipTo(n);
		return psgRead(&board.psg[n], &chips[n]);
	}
	case 0x4800:
		latchSet(false, board.asks);
		return board.toSound;
	case 0x4802:
		latchSet(board.full, false);
		return 0;
	default: return 0;
	}
}

static void soundWrite(uint16_t at, uint8_t data) {
	unsigned const n = at >> 1 & 1;
	switch (at) {
	case 0x4400: case 0x4402:
		psgAddress(&board.psg[n], data);
		break;
	case 0x4401: case 0x4403:
		chipTo(n);
		psgWrite(&board.psg[n], &chips[n], data);
		break;
	case 0x4802:
		latchSet(board.full, true);
		break;
	default:
		break;
	}
}

static void voiceWrite(unsigned port, uint8_t data) {
	if (port == 0) {
		arcDacTo(&board.dac, SAMPLE, arcZ80Now(), &voice);
		arcDacWrite(&board.dac, data);
	}
}

static void soundAsks(int64_t now) {
	(void) now;
	board.sound.irq = 1, board.sound.event += SOUND_ASK;
}

static void soundTaken(void) {
	board.sound.irq = 0;
}

static void mainTaken(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

// The first dot of a ball that is on ground of the kind: where in the map it is
static void look(const uint16_t* dots) {
	if (board.looks != 6 && board.looks != 3) {
		return;
	}
	unsigned const n = board.looks == 6 ? BALL_1 : BALL_2;
	const uint8_t *const ball = hw.objects[n].dots + board.shape[n] * 128, *const mask = hw.masks + board.kind * 8;
	for (unsigned y = 0; y < 16; y++) {
		for (unsigned x = 0; x < 8; x++) {
			if (ball[y * 8 + x] && mask[dots[((board.y[n] + y) & 255) * WIDTH + ((board.x[n] + x) & 255)] & 7]) {
				unsigned const column = ((board.x[n] + x) / 8 + 1) & 31, row = (board.y[n] + y) / 8 & 31;
				unsigned const place = (n == BALL_1 ? 0xC00 : 0x400) | (board.turned ? 31 - row : row) << 5 | (board.turned ? 31 - column : column);
				for (unsigned i = 0; i < 4; i++) {
					board.found[i] = place >> (4 * i) & 15;
				}
				return;
			}
		}
	}
}

static void object(uint16_t* dots, unsigned n, unsigned shift, bool turned, int x, int y) {
	const struct ArcTiles* const t = &hw.objects[n];
	const uint8_t* const from = t->dots + (size_t) board.shape[n] * t->width * t->height;
	for (int j = 0; j < t->height; j++) {
		for (int i = 0; i < t->width; i++) {
			uint8_t const dot = from[(turned ? t->height - 1 - j : j) * t->width + (turned ? t->width - 1 - i : i)];
			if (dot && x + i >= 0 && x + i < WIDTH && y + j >= 0 && y + j < LINES_ALL) {
				uint16_t* const to = dots + (y + j) * WIDTH + x + i;
				*to = (uint16_t) ((arcMameLike ? 0 : *to) | dot << shift);  // (on MAME the last one hides the others)
			}
		}
	}
}

static struct ArcCell cell(unsigned column, unsigned row) {
	static const uint16_t pens[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
	const uint8_t* const c = board.field + (row * 32 + column) * 2;
	return (struct ArcCell) { c[0] | (c[1] & 3u) << 8, pens, c[1] >> 2 & 1, c[1] >> 3 & 1 };
}

static void show(void) {
	static uint16_t dots[WIDTH * LINES_ALL];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = LINES_ALL, .right = WIDTH, .bottom = LINES_ALL };
	arcMap(&canvas, &hw.characters, 32, 32, 0, 0, board.turned, board.turned, cell);
	look(dots);
	object(dots, BALL_1, 3, false, board.x[BALL_1], board.y[BALL_1]);
	object(dots, BALL_2, 4, false, board.x[BALL_2], board.y[BALL_2]);
	object(dots, CROW, 5, board.crowTurned, board.crowTurned ? board.x[CROW] - 16 : 256 - board.x[CROW], board.crowTurned ? board.y[CROW] - 16 : 256 - board.y[CROW]);
	arcCanvasShow(&canvas, 0, TOP, hw.colors[arcMameLike] + board.palette * PENS);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.soundClock.hertz = CPU_HERTZ, board.guardClock.hertz = GUARD_HERTZ;
	board.clock.base = board.soundClock.base = board.guardClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	board.clock.rest %= BASE_HERTZ, board.soundClock.rest %= BASE_HERTZ, board.guardClock.rest %= BASE_HERTZ;
	clocksSet();
	if (hw.guarded) {
		taitoGuardLoaded();
	}
	psgLoaded(&board.psg[0]);
	psgLoaded(&board.psg[1]);
	arcDacLoaded(&board.dac, SAMPLE);
	arcStreamLoaded(&noises[0]);
	arcStreamLoaded(&noises[1]);
	arcStreamLoaded(&voice);
	board.shape[BALL_1] &= 7, board.shape[BALL_2] &= 7, board.shape[CROW] &= 15, board.palette &= 3, board.player &= 1, board.turned &= 1, board.kind &= 3;
	board.sound.event = board.sound.event < -ARC_Z80_LATE || board.sound.event > SOUND_ASK ? SOUND_ASK : board.sound.event;
	board.full &= 1, board.asks &= 1, board.stopped &= 1, board.watched &= 1, board.late &= 1;
}

static void colorsSet(const uint8_t* prom) {
	static const struct ArcWire wires[3] = { { 3, { 220, 390, 820 }, 0, 0 }, { 3, { 220, 390, 820 }, 0, 0 }, { 2, { 220, 390 }, 0, 0 } };
	static uint8_t levels[3][256];
	arcWires(wires, 3, levels);
	for (unsigned i = 0; i < PALETTES * PENS; i++) {
		uint32_t const warm = (uint32_t) levels[0][prom[i] & 7] << 16 | (uint32_t) levels[1][prom[i] >> 3 & 7] << 8;
		hw.colors[0][i] = warm | levels[2][prom[i] >> 6], hw.colors[1][i] = warm | levels[1][prom[i] >> 6];  // (MAME takes the green's for the blue)
	}
}

static void unload(void) {
	arcTilesFree(&hw.characters);
	for (unsigned n = 0; n < OBJECTS; n++) {
		arcTilesFree(&hw.objects[n]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "DSWA", "DSWB", "DSWC", "TRACK0_X", "TRACK0_Y", "TRACK1_X", "TRACK1_Y" };
	static const struct ArcLayout characters = { 8, 8, 3, 1024, 64, { 0, 0x10000, 0x20000 }, { 7, 6, 5, 4, 3, 2, 1, 0 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	static const struct ArcLayout ball = { 8, 16, 1, 8, 128, { 0 }, { 7, 6, 5, 4, 3, 2, 1, 0 }, { 0, 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88, 96, 104, 112, 120 } };
	static const struct ArcLayout crow = { 16, 32, 2, 16, 1024, { 0, 4 }, { 771, 770, 769, 768, 515, 514, 513, 512, 259, 258, 257, 256, 3, 2, 1, 0 },
		{ 248, 240, 232, 224, 216, 208, 200, 192, 184, 176, 168, 160, 152, 144, 136, 128, 120, 112, 104, 96, 88, 80, 72, 64, 56, 48, 40, 32, 24, 16, 8, 0 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const field = arcMemory("playfield");
	const struct ArcMemory *const objects[OBJECTS] = { arcMemory("ball1"), arcMemory("ball2"), arcMemory("crow") };
	const struct ArcMemory *const masks = arcMemory("collision_detection"), *const colors = arcMemory("proms"), *const guard = arcMemory("bmcu:mcu"), *const extra = arcMemory("extra");
	memset(&hw, 0, sizeof(hw));
	hw.guarded = !strcmp(arcGame.set->machine, "bking3");
	bool good = program && program->size >= 0x8000 && sound && sound->size >= 0xF000 && field && field->size >= 0x6000 && masks && masks->size >= MASKS
		&& colors && colors->size >= PALETTES * PENS && (!hw.guarded || (guard && guard->size >= 0x800 && extra && extra->size >= EXTRA));
	for (unsigned n = 0; n < OBJECTS; n++) {
		good = good && objects[n] && objects[n]->size >= 0x800 && arcTilesLoad(&hw.objects[n], objects[n], n == CROW ? &crow : &ball);
	}
	if (!good || !arcTilesLoad(&hw.characters, field, &characters)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.masks = masks->data, hw.extra = hw.guarded ? extra->data : NULL;
	colorsSet(colors->data);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = nothing, bus.writeOther = nowhere, bus.in = portIn, bus.out = portOut, bus.acknowledge = mainTaken;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0x8000, 0x83FF, board.ram, board.ram);
	arcZ80Map(&bus, 0x9000, 0x97FF, board.field, board.field);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = nothing, soundBus.out = nowhere;
	soundBus.event = soundAsks, soundBus.acknowledge = soundTaken;
	arcZ80Map(&soundBus, 0x0000, 0x2FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x4000, 0x43FF, board.soundRam, board.soundRam);
	arcZ80Map(&soundBus, 0xE000, 0xEFFF, sound->data + 0xE000, NULL);
	chips[0] = (struct PsgWiring) { .steps = STEPS }, chips[1] = (struct PsgWiring) { .steps = STEPS, .out = voiceWrite };
	if (hw.guarded) {
		wiring = (struct TaitoGuardWiring) { .program = guard->data };
		taitoGuardWire(&board.guard, &wiring);
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = (double) CPU_HERTZ / SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0x8000 };
	arcWatched[1] = (struct ArcWork) { board.field, sizeof(board.field), 0x9000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&noises[0]);
	arcStreamPart(&noises[1]);
	arcStreamPart(&voice);
	return true;
}

// --- Running ---

static void reset(void) {
	arcZ80Reset(&board.cpu);
	arcZ80Reset(&board.sound);
	board.cpu.irq = board.sound.irq = 0;
	if (hw.guarded) {
		taitoGuardHold(true);
		taitoGuardHold(false);
	}
	for (unsigned n = 0; n < 2; n++) {
		int64_t const at = board.psg[n].at, rest = board.psg[n].rest;
		psgPower(&board.psg[n]);
		board.psg[n].at = at, board.psg[n].rest = rest;
	}
	memset(board.x, 0, sizeof(board.x));
	memset(board.y, 0, sizeof(board.y));
	memset(board.shape, 0, sizeof(board.shape));
	memset(board.found, 0, sizeof(board.found));
	board.crowTurned = board.palette = board.player = board.looks = board.kind = board.asks = 0;
	board.extra[0] = board.extra[1] = 0;
	board.quiet = board.watched = 0;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	board.cpu.vector = board.sound.vector = 0xFF;
	if (hw.guarded) {
		taitoGuardPower();
	}
	for (unsigned n = 0; n < 2; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&noises[n], arcOutput.soundRate, arcOutput.soundRate, 0.25 * 0.5);
	}
	arcDacPower(&board.dac);
	arcStreamSet(&voice, arcOutput.soundRate, arcOutput.soundRate, 0.25);
	reset();
	board.sound.event = SOUND_ASK;
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	if (!board.late) {
		if (board.watched && ++board.quiet >= WATCHDOG) {
			reset();
		}
		board.cpu.irq = 1;
	}
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	soundTo(TICKS_FRAME);
	guardTo(TICKS_FRAME);
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	int64_t const cycles = arcCycles(&board.soundClock, TICKS_FRAME);
	psgTo(&board.psg[0], &chips[0], cycles / STEP, &noises[0]);
	psgTo(&board.psg[1], &chips[1], cycles / STEP, &noises[1]);
	arcDacTo(&board.dac, SAMPLE, cycles, &voice);
	unsigned const n = noises[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&noises[0], sums, n);
	arcStreamMix(&noises[1], sums, n);
	arcStreamMix(&voice, sums, n);
	if (board.stopped) {
		memset(sums, 0, 2 * n * sizeof(sums[0]));
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	int64_t const passed = arcClockFrame(&board.soundClock, TICKS_FRAME);
	arcZ80Frame(&board.sound, passed);
	psgFrame(&board.psg[0], passed / STEP);
	psgFrame(&board.psg[1], passed / STEP);
	arcDacFrame(&board.dac, passed);
	if (hw.guarded) {
		board.guard.cpu.clock -= arcClockFrame(&board.guardClock, TICKS_FRAME);
	}
}

static void mode(void) {
}

const struct ArcBoard bkingBoard = { "Taito's golf boards of 1982 to 1984", load, unload, power, frame, mode };
