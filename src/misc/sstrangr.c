/* Copyright (c) Zsolt Vasvari
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's yachiyo/sstrangr.cpp (BSD-3-Clause). */

// Yachiyo's boards of 1978 and 1979: an 8080, a picture of one bit a dot behind sheets of colored plastic, or with colors from a PROM, and an SN76477
// among noises that were recorded

#include "sstrangr.h"
#include "../cpu8080.h"
#include "../samples.h"
#include "../sn76477.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 6144000, CPU_HERTZ = 2048000, FRAMES = 60, TICKS_FRAME = BASE_HERTZ / FRAMES, TICKS_CYCLE = BASE_HERTZ / CPU_HERTZ, TICKS_STEP = BASE_HERTZ / SN76477_HERTZ,
	LINES = 262, WIDTH = 256, HEIGHT = 224, TOP = 32, RAM = 0x2000, ROM = 0x8000, MIX_HERTZ = 48000, SAMPLES = MIX_HERTZ / FRAMES,
};
enum Port { DSW, INPUTS, EXT, PORTS };
enum Noise { SHOT, LOST, HIT, STEP1, STEP2, STEP3, STEP4, SAUCER, BONUS, NOISES };

static struct {
	struct Arc8080 cpu;
	struct ArcClock clock;
	struct Sn76477 hum;
	struct ArcSamples samples;
	uint8_t ram[RAM];
	uint8_t last[2];                               // what the two sound ports hold
	uint8_t late;
	uint8_t spare[5];
} board;
static struct {
	const uint32_t* port[PORTS];
	uint8_t rom[ROM];
	const uint8_t* colors;                         // NULL: a black and white monitor
	struct Sn76477Rates hum;
} hw;
static struct Arc8080Bus bus;
static struct ArcStream hum, records;

static uint64_t now(void) {
	return arcTicks(&board.clock, board.cpu.clock);
}

static void humTo(uint64_t ticks) {
	sn76477To(&board.hum, &hw.hum, (int64_t) (ticks / TICKS_STEP), &hum);
}

static void recordsTo(uint64_t ticks) {
	unsigned const upTo = (unsigned) (ticks * MIX_HERTZ / BASE_HERTZ);
	if (upTo + 1 > records.count) {
		arcSamplesTo(&board.samples, upTo + 1 - records.count, MIX_HERTZ, &records);
	}
}

static uint8_t nowhereRead(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint8_t in(uint8_t port) {
	switch (port) {
	case 0x41: return (uint8_t) *hw.port[DSW];
	case 0x42: return (uint8_t) *hw.port[INPUTS];
	case 0x44: return (uint8_t) ((*hw.port[EXT] & 0xFE) | (now() * LINES < (uint64_t) TICKS_FRAME * (LINES - HEIGHT)));  // the blank
	default: return 0;
	}
}

static void out(uint8_t port, uint8_t data) {
	static uint8_t const sounds[2][5][2] = {       // by the port's bit: the channel, and 1 + the noise
		{ { 0 }, { 0, 1 + SHOT }, { 1, 1 + LOST }, { 2, 1 + HIT }, { 5, 1 + BONUS } }, { { 4, 1 + STEP1 }, { 4, 1 + STEP2 }, { 4, 1 + STEP3 }, { 4, 1 + STEP4 }, { 3, 1 + SAUCER } } };
	unsigned const n = port == 0x44;
	if (port != 0x42 && port != 0x44) {
		return;
	}
	uint8_t const rises = data & (uint8_t) ~board.last[n];
	recordsTo(now());
	humTo(now());
	for (unsigned i = 0; i < 5; i++) {
		if (rises >> i & 1 && sounds[n][i][1]) {
			arcSampleStart(&board.samples, sounds[n][i][0], sounds[n][i][1] - 1u, false);
		}
	}
	sn76477Off(&board.hum, !(data & 1));
	board.last[n] = data;
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// --- The picture ---

struct Sheet {
	uint16_t down, right;                          // seen upright, how far each piece reaches; those beside each other come one after the other
	uint32_t color;
};
static const struct Sheet upright[] = {
	{ 32, 67, 0x1DABFA }, { 32, 148, 0x0AEB9F }, { 32, 224, 0x1DABFA }, { 64, 224, 0xD43360 }, { 186, 224, 0xFFFF52 }, { 215, 224, 0xFFA500 }, { 231, 224, 0xFFFF52 },
	{ 256, 224, 0x1DABFA },
}, table[] = { { 64, 224, 0x1DABFA }, { 192, 224, 0xFFFF52 }, { 256, 224, 0x1DABFA } };

static uint32_t colorOf(unsigned at, unsigned x, unsigned y) {
	if (hw.colors) {
		unsigned const bits = hw.colors[(board.last[1] & 0x20 ? 0 : 0x200) + (at >> 9 << 5 | (at & 31))];
		return (bits & 1 ? 0xFF0000 : 0) | (bits & 4 ? 0x00FF00 : 0) | (bits & 2 ? 0x0000FF : 0);
	} else if (arcMameLike) {
		return 0xFFFFFF;
	}
	const struct Sheet* s = *hw.port[INPUTS] & 0x10 ? upright : table;
	while (s->down <= WIDTH - 1 - x || s->right <= y - TOP) {
		s++;
	}
	return s->color;
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	for (unsigned at = TOP * 32; at < RAM; at++) {
		unsigned const y = at / 32;
		uint32_t* const to = arcPicture + (y - TOP) * arcOutput.width + at % 32 * 8;
		for (unsigned i = 0; i < 8; i++) {
			unsigned const bit = board.last[1] & 0x20 ? 7 - i : i;
			to[i] = board.ram[at] >> bit & 1 ? colorOf(at, at % 32 * 8 + i, y) : 0;
		}
	}
}

// --- Loading ---

static void stateLoaded(void) {
	uint64_t const rest = board.clock.rest;
	arcClockSet(&board.clock, CPU_HERTZ, BASE_HERTZ);
	board.clock.rest = rest % board.clock.base;
	arc8080Loaded(&board.cpu);
	sn76477Loaded(&board.hum);
	arcStreamLoaded(&hum);
	arcStreamLoaded(&records);
	board.late &= 1;
}

static void unload(void) {
	arcSamplesFree();
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "DSW", "INPUTS", "EXT" };
	static const char* const noises[NOISES + 1] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", NULL };
	static struct Sn76477Parts const parts = { .attack = 100e3, .amplitude = 56e3, .feedback = 10e3, .vcoCap = 0.1e-6, .vco = 8.2e3, .pitchVolts = 5, .slfCap = 1e-6, .slf = 120e3 };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x2000 || (proms && proms->size < 0x400)) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	memcpy(hw.rom, program->data, program->size < ROM ? program->size : ROM);
	hw.colors = proms ? proms->data : NULL;
	sn76477Rates(&hw.hum, &parts);
	arcSamplesLoad("invaders", noises, problem, size);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = nowhereRead, bus.writeOther = nowhere, bus.in = in, bus.out = out, bus.acknowledge = acknowledge;
	for (unsigned half = 0; half < 2; half++) {    // the highest address line goes nowhere
		uint16_t const at = (uint16_t) (half * 0x8000);
		arc8080Map(&bus, at, at + 0x1FFF, hw.rom, NULL);
		arc8080Map(&bus, at + 0x2000, at + 0x3FFF, board.ram, board.ram);
		arc8080Map(&bus, at + 0x6000, at + 0x63FF, hw.rom + 0x6000, NULL);
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = MIX_HERTZ;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0x2000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&hum);
	arcStreamPart(&records);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcClockSet(&board.clock, CPU_HERTZ, BASE_HERTZ);
	arc8080Power(&board.cpu);
	board.cpu.vector = 0xFF;
	sn76477Power(&board.hum);
	board.hum.vcoBySlf = 1, board.hum.shape = 1;
	sn76477Off(&board.hum, true);
	arcSamplesPower(&board.samples);
	board.last[0] = board.last[1] = arcMameLike ? 0xFF : 0;
	arcStreamSet(&hum, MIX_HERTZ, MIX_HERTZ, 0.5);
	arcStreamSet(&records, MIX_HERTZ, MIX_HERTZ, 1.0);
	board.late = arcMameLike;  // (MAME's timers begin with a whole turn)
}

// From one blank's start to the next. Something asks for an interrupt twice in a picture.
static void frame(void) {
	static int32_t sums[2 * SAMPLES];
	board.cpu.irq |= !board.late;
	board.late = 0;
	arc8080Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME / 2));
	board.cpu.irq = 1;
	arc8080Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	humTo(TICKS_FRAME);
	recordsTo(TICKS_FRAME);
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&hum, sums, SAMPLES);
	arcStreamMix(&records, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);
	arc8080Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	sn76477Frame(&board.hum, TICKS_FRAME / TICKS_STEP);
}

static void mode(void) {
}

const struct ArcBoard sstrangrBoard = { "Yachiyo's boards", load, unload, power, frame, mode };
