/* Copyright (c) ElSemi, Roberto Fresca
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's misc/efdt.cpp (BSD-3-Clause). */

// Niemer's board of 1981: a Z80, a map whose columns move by themselves, text, eight objects and eight shots, and a 6802 with two AY-3-8910s

#include "efdt.h"
#include "../cpu6801.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {                                                  // ticks: the Z80's cycles
	FRAMES = 60, CPU_HERTZ = 3072000, SOUND_HERTZ = 3579545, PSG_HERTZ = 1789772, TICKS_FRAME = CPU_HERTZ / FRAMES, ASK_EVERY = 2048, STEPS_SAMPLE = 4,
	MIX_HERTZ = 48000, SAMPLES = MIX_HERTZ / FRAMES, WIDTH = 256, HEIGHT = 224, TOP = 16, RAM = 0x800, VIDEO = 0x1000, SOUND_RAM = 0x400, COLORS = 256, CHIPS = 2,
};
enum { MAP = 0, COLUMNS = 0x800, OBJECTS = 0x840, SHOTS = 0x860, TEXT = 0xC00, EACH = 8 };  // in the video memory
enum Port { P1, P2, PORTS };

static struct {
	struct ArcZ80 cpu;
	struct Arc6801 sound;
	struct ArcClock soundClock, stepClock;
	struct Psg psg[CHIPS];
	int64_t ask;                                   // when the 6802 gets its next interrupt, in its cycles
	uint8_t ram[RAM], video[VIDEO], soundRam[SOUND_RAM];
	uint8_t sent[4];                               // what the Z80 wrote last to the four places that go to the sound
	uint8_t command, control;                      // and what the sound sees of it
	uint8_t bits[2];                               // two 74LS259s
	uint8_t asking;                                // the Z80's NMI line is held
	uint8_t late;
	uint8_t spare[6];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles tiles, objects, text;
	uint32_t colors[COLORS];
} hw;
static struct ArcZ80Bus bus;
static struct Arc6801Bus soundBus;
static struct ArcStream notes[CHIPS];

// --- The sound ---

static uint8_t firstRead(unsigned port) {
	return port ? board.control : board.command;
}

static uint8_t secondRead(unsigned port) {
	(void) port;
	return board.control;
}

static struct PsgWiring const wiring[CHIPS] = { { .steps = STEPS_SAMPLE, .in = firstRead }, { .steps = STEPS_SAMPLE, .in = secondRead } };

static void notesTo(unsigned n, uint64_t ticks) {
	psgTo(&board.psg[n], &wiring[n], arcCycles(&board.stepClock, ticks), &notes[n]);
}

// What an AY-3-8910 puts on its port B, or what floats there: the first can take a request back, the second writes the whole
static void answer(unsigned n, uint8_t data) {
	board.control = n ? data : data & 4 ? board.control & (uint8_t) ~2 : board.control;
}

static uint8_t soundRead(uint16_t at) {
	if (at >= 0x8000 && at < 0x8000 + SOUND_RAM) {
		return board.soundRam[at - 0x8000];
	}
	unsigned const n = at >> 10 & 1;
	return at == 0x9000 || at == 0x9400 ? psgRead(&board.psg[n], &wiring[n]) : 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	unsigned const n = at >> 10 & 1;
	struct Psg* const psg = &board.psg[n];
	if (at >= 0x8000 && at < 0x8000 + SOUND_RAM) {
		board.soundRam[at - 0x8000] = data;
	} else if (at == 0x9000 || at == 0x9400) {
		uint8_t const before = psg->chip.regs[7];
		notesTo(n, arcTicks(&board.soundClock, board.sound.clock));
		psgWrite(psg, &wiring[n], data);
		bool const out = psg->chip.regs[7] & 0x80;
		if ((before ^ psg->chip.regs[7]) & 0x80 || (psg->chip.address == 15 && out)) {
			answer(n, out ? psg->chip.regs[15] : 0xFF);
		}
	} else if (at == 0x9200 || at == 0x9600) {
		psgAddress(psg, data);
	}
}

static void soundTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.soundClock, ticks);
	for (; board.ask <= until; board.ask += ASK_EVERY) {
		arc6801Run(&board.sound, &soundBus, board.ask);
		arc6801Once(&board.sound);
	}
	arc6801Run(&board.sound, &soundBus, until);
}

// --- The main bus ---

static uint8_t readOther(uint16_t at) {
	return at >= 0x8800 && at < 0x8804 ? board.sent[at & 3] : at >= 0x9000 && at < 0x9800 ? (uint8_t) *hw.port[at >> 10 & 1] : 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0x8800 && at < 0x8804) {
		soundTo((uint64_t) arcZ80Now());
		board.sent[at & 3] = data;
		board.command = at & 3 ? board.command : data;
		board.control |= (at & 3) == 1 && data & 8 ? 2 : 0;
	} else if ((at & 0xFFF8) == 0xB400 || (at & 0xFFF8) == 0xB800) {
		uint8_t* const bits = &board.bits[at >> 11 & 1];
		*bits = (uint8_t) ((*bits & ~(1u << (at & 7))) | (data & 1u) << (at & 7));
		board.asking &= board.bits[0];
	}
}

static uint8_t in(uint16_t port) {
	(void) port;
	return 0;
}

static void out(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

// --- The picture ---

static const uint16_t* pens(unsigned first, unsigned count) {
	static uint16_t some[8];
	some[0] = ARC_CLEAR;
	for (unsigned i = 1; i < count; i++) {
		some[i] = (uint16_t) ((first + i) & (COLORS - 1));
	}
	return some;
}

static struct ArcCell textCell(unsigned column, unsigned row) {
	return (struct ArcCell) { board.video[TEXT + row * 32 + column], pens(0x38, 2), false, false };
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	unsigned const bank = board.bits[0] >> 7 | (board.bits[1] & 3u) << 1;
	const uint8_t* const v = board.video;
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.text, 32, 32, 0, TOP, false, false, textCell);
	for (unsigned i = 0; i < 0x400; i++) {
		const uint8_t* const column = v + COLUMNS + (i & 31) * 2;  // how far it is moved, and its color
		arcDraw(&canvas, &hw.tiles, v[MAP + i] | bank << 8, pens(column[1] * 8u, 8), false, false, (int) (i & 31) * 8, (((int) (i / 32 * 8) - column[0]) & 0xFF) - TOP);
	}
	for (const uint8_t* o = v + OBJECTS; o < v + OBJECTS + 4 * EACH; o += 4) {
		if (o[0] || o[3]) {
			arcDraw(&canvas, &hw.objects, (o[1] & 0x3Fu) | bank << 6, pens((o[2] & 7u) * 8, 8), o[1] & 0x40, o[1] & 0x80, o[3], ((240 - o[0]) & 0xFF) - TOP);
		}
	}
	for (const uint8_t* s = v + SHOTS; s < v + SHOTS + 4 * EACH; s += 4) {
		unsigned const line = (0x100u - s[1]) & 0xFF;
		if (line >= TOP && line < TOP + HEIGHT) {
			dots[(line - TOP) * WIDTH + ((0xF8u - s[3]) & 0xFF)] = 7;
		}
	}
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void clocksSet(uint64_t rest, uint64_t stepRest) {
	arcClockSet(&board.soundClock, SOUND_HERTZ, 4 * CPU_HERTZ);
	arcClockSet(&board.stepClock, PSG_HERTZ, PSG_CLOCKS * CPU_HERTZ);
	board.soundClock.rest = rest % board.soundClock.base, board.stepClock.rest = stepRest % board.stepClock.base;
}

static void stateLoaded(void) {
	clocksSet(board.soundClock.rest, board.stepClock.rest);
	arcZ80Loaded(&board.cpu);
	arc6801Loaded(&board.sound);
	for (unsigned n = 0; n < CHIPS; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&notes[n]);
	}
	board.ask = board.ask < 0 || board.ask > ASK_EVERY ? ASK_EVERY : board.ask;
	board.asking &= 1, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.objects);
	arcTilesFree(&hw.text);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static struct ArcLayout const small = { 8, 8, 3, 0x600, 64, { 0, 0x18000, 0x30000 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	static struct ArcLayout const letters = { 8, 8, 1, 0x100, 64, { 0 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	struct ArcLayout large = { 16, 16, 3, 0x180, 256, { 0, 0x18000, 0x30000 }, { 0 }, { 0 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const proms = arcMemory("prom");
	const struct ArcMemory *const tiles = arcMemory("gfx1"), *const text = arcMemory("gfx2");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < 16; i++) {
		large.x[i] = (i & 8) * 8 + (i & 7), large.y[i] = (i & 8) * 16 + (i & 7) * 8;
	}
	if (!program || program->size < 0x8000 || !sound || sound->size < 0x2000 || !proms || proms->size < COLORS || !tiles || tiles->size < 0x9000 || !text
			|| text->size < 0x800 || !arcTilesLoad(&hw.tiles, tiles, &small) || !arcTilesLoad(&hw.objects, tiles, &large) || !arcTilesLoad(&hw.text, text, &letters)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.port[P1] = arcPort("P1"), hw.port[P2] = arcPort("P2");
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const bits = proms->data[i];
		hw.colors[i] = i & 7 ? (bits >> 3 & 7) << 21 | (bits & 7) << 13 | (bits >> 6) << 6 : 0;
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0x8000, 0x87FF, board.ram, board.ram);
	arcZ80Map(&bus, 0xA000, 0xAFFF, board.video, board.video);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.kind = ARC_6802, soundBus.read = soundRead, soundBus.write = soundWrite;
	for (unsigned i = 0; i < 0x20; i++) {
		soundBus.pages[0xE0 + i] = sound->data + i * 0x100;
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = MIX_HERTZ;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0x8000 };
	arcWatched[1] = (struct ArcWork) { board.video, VIDEO, 0xA000 };
	arcWatched[2] = (struct ArcWork) { board.soundRam, SOUND_RAM, 0x8000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes[0]);
	arcStreamPart(&notes[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet(0, 0);
	arcZ80Power(&board.cpu);
	arc6801Power(&board.sound, &soundBus);
	for (unsigned n = 0; n < CHIPS; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&notes[n], (double) PSG_HERTZ / PSG_CLOCKS / STEPS_SAMPLE, MIX_HERTZ, 0.5);
		answer(n, 0xFF);
	}
	board.ask = ASK_EVERY;
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * SAMPLES];
	if (!board.late && board.bits[0] & 1 && !board.asking) {
		board.cpu.nmi = board.asking = 1;
	}
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, TICKS_FRAME);
	soundTo(TICKS_FRAME);
	show();
	memset(sums, 0, sizeof(sums));
	for (unsigned n = 0; n < CHIPS; n++) {
		notesTo(n, TICKS_FRAME);
		arcStreamMix(&notes[n], sums, SAMPLES);
	}
	arcSoundFinish(sums, SAMPLES);
	arcZ80Frame(&board.cpu, TICKS_FRAME);
	int64_t const cycles = arcClockFrame(&board.soundClock, TICKS_FRAME), steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	arc6801Frame(&board.sound, cycles);
	board.ask -= cycles;
	psgFrame(&board.psg[0], steps);
	psgFrame(&board.psg[1], steps);
}

static void mode(void) {
}

const struct ArcBoard efdtBoard = { "Niemer's board of 1981", load, unload, power, frame, mode };
