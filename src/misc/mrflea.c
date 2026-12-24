/* Copyright (c) Phil Stroffolino
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's pacific/mrflea.cpp (BSD-3-Clause). */

// Pacific Novelty's board of 1982: a Z80 with a map of characters and 64 objects, and another with four PSGs, which reads the controls through two of
// them. They talk by two 8255s with a byte on its way in either direction, and an 8259 has the second one's interrupts.

#include "mrflea.h"
#include "../pic8259.h"
#include "../ppi.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 12000000, TICKS_FRAME = HERTZ / 60, TICKS_CYCLE = 3, TICKS_SOUND = 2, TICKS_STEP = 48, STEPS_SAMPLE = 5,
	LINES = 256, HEIGHT = 248, WIDTH = 256, BLANK = TICKS_FRAME / LINES * (LINES - HEIGHT) + TICKS_FRAME % LINES * (LINES - HEIGHT) / LINES,
	RAM = 0x1000, MAP = 0x800, OBJECTS = 0x100, COLORS = 32, SOUND_RAM = 0x100, CHIPS = 4,
};
enum Port { INPUTS0, INPUTS1, DSW1, DSW2, UNKNOWN, PORTS };
enum { MAIN, SOUND, SIDES };
enum { BYTE_WAITS = 0x08 };                            // of the second 8255's port C: the interrupt for a byte of the first Z80's

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock, stepClock;
	struct Psg psg[CHIPS];
	struct ArcPpi link[SIDES];
	struct Pic8259 pic;
	uint8_t ram[RAM], map[MAP], objects[OBJECTS], colors[0x100], soundRam[2][SOUND_RAM];
	uint8_t bank, late;
	uint8_t spare[6];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles tiles, objects;
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct ArcStream notes[CHIPS];

// --- The two Z80s' link ---

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static void linkWrite(unsigned side, unsigned port, uint8_t data) {
	struct ArcPpi *const from = &board.link[side], *const to = &board.link[side ^ 1];
	unsigned const sends = side == MAIN ? 0 : 1;       // the port that bytes go out by; those that come in have the other
	arcPpiWrite(from, port, data);
	if (port == sends) {
		arcPpiStrobe(to, sends, arcPpiPins(from, sends, 0xFF));
	} else if (port == 3 && data & 0x80) {
		arcPpiTaken(to, sends ^ 1);                    // (what was there is lost)
	}
	pic8259Line(&board.pic, 0, arcPpiPins(&board.link[SOUND], 2, 0xFF) & BYTE_WAITS);
	board.sound.irq = pic8259Irq(&board.pic);
}

static uint8_t linkRead(unsigned side, unsigned port) {
	unsigned const comes = side == MAIN ? 1 : 0;
	if (port != comes) {
		return arcPpiRead(&board.link[side], port, 0xFF);
	}
	uint8_t const data = arcPpiTake(&board.link[side], comes);
	arcPpiTaken(&board.link[side ^ 1], comes);
	pic8259Line(&board.pic, 0, arcPpiPins(&board.link[SOUND], 2, 0xFF) & BYTE_WAITS);
	board.sound.irq = pic8259Irq(&board.pic);
	return data;
}

// --- The sound ---

static uint8_t inputsRead(unsigned port) {
	return (uint8_t) *hw.port[port ? INPUTS0 : INPUTS1];
}

static uint8_t switchesRead(unsigned port) {
	return (uint8_t) *hw.port[port ? DSW1 : DSW2];
}

static uint8_t unknownRead(unsigned port) {
	return port ? 0xFF : (uint8_t) *hw.port[UNKNOWN];
}

static struct PsgWiring const wiring[CHIPS] = {
	{ .steps = STEPS_SAMPLE, .in = inputsRead }, { .steps = STEPS_SAMPLE }, { .steps = STEPS_SAMPLE, .in = switchesRead }, { .steps = STEPS_SAMPLE, .in = unknownRead },
};

static uint8_t soundIn(uint16_t port) {
	unsigned const n = port >> 1 & 3;
	switch (port & 0xF0) {
	case 0x10: {
		uint8_t const data = (port & 0x0F) < 2 ? pic8259Read(&board.pic, port & 1) : 0;
		board.sound.irq = pic8259Irq(&board.pic);
		return data;
	}
	case 0x20: return (port & 0x0F) < 4 ? linkRead(SOUND, port & 3) : 0;
	case 0x40: return (port & 0x09) == 0 ? psgRead(&board.psg[n], &wiring[n]) : 0;
	default: return 0;
	}
}

static void soundOut(uint16_t port, uint8_t data) {
	unsigned const n = port >> 1 & 3;
	switch (port & 0xF0) {
	case 0x10:
		if ((port & 0x0F) < 2) {
			pic8259Write(&board.pic, port & 1, data);
			board.sound.irq = pic8259Irq(&board.pic);
		}
		break;
	case 0x20:
		if ((port & 0x0F) < 4) {
			linkWrite(SOUND, port & 3, data);
		}
		break;
	case 0x40:
		if (!(port & 8)) {
			psgTo(&board.psg[n], &wiring[n], arcCycles(&board.stepClock, arcTicks(&board.soundClock, arcZ80Now())), &notes[n]);
			if (port & 1) {
				psgAddress(&board.psg[n], data);
			} else {
				psgWrite(&board.psg[n], &wiring[n], data);
			}
		}
		break;
	}
}

static uint8_t nowhereRead(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

// --- The main bus ---

static uint8_t in(uint16_t port) {
	if ((port & 0xFC) != 0x40) {
		return 0;
	}
	soundTo(arcTicks(&board.clock, arcZ80Now()));
	return linkRead(MAIN, port & 3);
}

static void out(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if ((port & 0xFC) == 0x40) {
		soundTo(arcTicks(&board.clock, arcZ80Now()));
		linkWrite(MAIN, port & 3, data);
	} else if (port == 0x60) {
		board.bank = data;
	}
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// A character's code and an object's have a ninth bit: which of two addresses each was written to
static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0xE000 && at < 0xE800) {
		board.map[at & 0x3FF] = data;
		board.map[0x400 | (at & 0x3FF)] = at >> 10 & 1;
	} else if (at >= 0xEC00 && at < 0xED00) {
		unsigned const n = at & 0xFF;
		if (n & 2) {
			board.objects[n | 1] = n & 1;
			board.objects[n & ~1u] = data;
		} else {
			board.objects[n] = data;
		}
	}
}

// --- The picture ---

static struct ArcCell cell(unsigned column, unsigned row) {
	static uint16_t const pens[16] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
	unsigned const at = row * 32 + column, bank = (board.bank & 0x04u) << 8 | (board.bank & 0x10u) << 5;
	return (struct ArcCell) { bank + (board.map[at] | (unsigned) board.map[0x400 + at] << 8), pens, false, false };
}

static void show(void) {
	static uint16_t const pens[16] = { ARC_CLEAR, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31 };
	static uint16_t dots[WIDTH * HEIGHT];
	uint32_t colors[COLORS];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const low = board.colors[2 * i], high = board.colors[2 * i + 1];
		colors[i] = ((high & 15) << 16 | (low >> 4) << 8 | (low & 15)) * 0x11;
	}
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.tiles, 32, 32, 0, 0, false, false, cell);
	canvas.left = 16, canvas.right = WIDTH - 24;
	for (unsigned i = 0; i < OBJECTS; i += 4) {
		const uint8_t* const o = &board.objects[i];
		unsigned const tile = o[2] | (unsigned) o[3] << 8;
		arcDraw(&canvas, &hw.objects, tile, pens, false, false, o[1] - 3, o[0] - 13);
		arcDraw(&canvas, &hw.objects, tile, pens, false, false, o[1] - 3, o[0] - 13 + 256);
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocks(void) {
	arcClockSet(&board.clock, 1, TICKS_CYCLE);
	arcClockSet(&board.soundClock, 1, TICKS_SOUND);
	arcClockSet(&board.stepClock, 1, TICKS_STEP);
}

static void stateLoaded(void) {
	uint64_t const rests[3] = { board.clock.rest, board.soundClock.rest, board.stepClock.rest };
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	pic8259Loaded(&board.pic);
	for (unsigned n = 0; n < CHIPS; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&notes[n]);
	}
	clocks();
	board.clock.rest = rests[0] % TICKS_CYCLE, board.soundClock.rest = rests[1] % TICKS_SOUND, board.stepClock.rest = rests[2] % TICKS_STEP;
	board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "DSW1", "DSW2", "UNKNOWN" };
	static struct ArcLayout const small = { 8, 8, 4, 0x800, 256, { 0, 1, 2, 3 }, { 0, 4, 8, 12, 16, 20, 24, 28 }, { 0, 32, 64, 96, 128, 160, 192, 224 } };
	struct ArcLayout large = { 16, 16, 4, 0x200, 256, { 0, 0x20000, 0x40000, 0x60000 }, { 0 }, { 0 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("subcpu"), *const tiles = arcMemory("chars"), *const objects = arcMemory("sprites");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < 16; i++) {
		large.x[i] = i, large.y[i] = 16 * i;
	}
	if (!program || program->size < 0xC000 || !sound || sound->size < 0x4000 || !tiles || tiles->size < 0x10000 || !objects || objects->size < 0x10000
			|| !arcTilesLoad(&hw.tiles, tiles, &small) || !arcTilesLoad(&hw.objects, objects, &large)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = nowhereRead, bus.writeOther = writeOther, bus.in = in, bus.out = out, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0xBFFF, program->data, NULL);
	arcZ80Map(&bus, 0xC000, 0xCFFF, board.ram, board.ram);
	arcZ80Map(&bus, 0xE000, 0xE7FF, board.map, NULL);
	arcZ80Map(&bus, 0xE800, 0xE8FF, board.colors, board.colors);
	arcZ80Map(&bus, 0xEC00, 0xECFF, board.objects, NULL);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = nowhereRead, soundBus.writeOther = nowhere, soundBus.in = soundIn, soundBus.out = soundOut;
	arcZ80Map(&soundBus, 0x0000, 0x0FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x2000, 0x3FFF, sound->data + 0x2000, NULL);
	arcZ80Map(&soundBus, 0x8000, 0x80FF, board.soundRam[0], board.soundRam[0]);
	arcZ80Map(&soundBus, 0x9000, 0x90FF, board.soundRam[1], board.soundRam[1]);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = 60;
	arcOutput.soundRate = (double) HERTZ / TICKS_STEP / STEPS_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, RAM, 0xC000 };
	arcWatched[1] = (struct ArcWork) { board.map, MAP, 0xE000 };
	arcWatched[2] = (struct ArcWork) { board.objects, OBJECTS, 0xEC00 };
	arcWatched[3] = (struct ArcWork) { board.colors, 2 * COLORS, 0xE800 };
	arcWatched[4] = (struct ArcWork) { board.soundRam[0], SOUND_RAM, 0x8000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned n = 0; n < CHIPS; n++) {
		arcStreamPart(&notes[n]);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocks();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	arcPpiReset(&board.link[MAIN]);
	arcPpiReset(&board.link[SOUND]);
	pic8259Reset(&board.pic);
	for (unsigned n = 0; n < CHIPS; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&notes[n], arcOutput.soundRate, arcOutput.soundRate, 0.25 * 0.5);
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void blankSet(bool on) {                        // the second Z80 has an interrupt from it, too
	pic8259Line(&board.pic, 1, on);
	board.sound.irq = pic8259Irq(&board.pic);
}

static void runTo(uint64_t ticks) {
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, ticks));
	soundTo(ticks);
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	if (!board.late) {
		board.cpu.irq = 1;
		blankSet(true);
	}
	board.late = 0;
	runTo(BLANK);
	blankSet(false);
	runTo(TICKS_FRAME);
	show();
	unsigned count = 0;
	for (unsigned n = 0; n < CHIPS; n++) {
		psgTo(&board.psg[n], &wiring[n], arcCycles(&board.stepClock, TICKS_FRAME), &notes[n]);
		count = notes[n].count ? notes[n].count - 1 : 0;
	}
	memset(sums, 0, 2 * count * sizeof(sums[0]));
	int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	for (unsigned n = 0; n < CHIPS; n++) {
		arcStreamMix(&notes[n], sums, count);
		psgFrame(&board.psg[n], steps);
	}
	arcSoundFinish(sums, count);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard mrfleaBoard = { "Pacific Novelty's board of 1982", load, unload, power, frame, mode };
