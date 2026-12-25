/* Copyright (c) Zsolt Vasvari
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sunelectronics/route16.cpp (BSD-3-Clause). */

// Sun Electronics' board of 1980 and 1981: two Z80s, each with a picture of its own in its RAM, two bits to a dot, that are laid over each
// other; an AY-3-8910; and on some an SN76477 for effects and a DAC with which the second Z80 speaks. Alpha Denshi's mahjong boards have the
// keys of a panel in place of the levers.

#include "route16.h"
#include "../dac.h"
#include "../psg.h"
#include "../sn76477.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 5000000, CPU_HERTZ = 2500000, SOUND_HERTZ = 1250000,  // a tick is a dot
	LINE = 320, LINES = 260, BLANK = 248, TICKS_FRAME = LINE * LINES,
	STEPS = 3,
	WIDTH = 256, HEIGHT = 240, TOP = 8,
	SHARED = 0x400, VIDEO = 0x4000, SECRET = 0x8000,
	SPOKEN_HERTZ = 48 * 60,                          // the second Z80's interrupts on spacecho's board: MAME's guess, from how it uses its DAC
	SLOW = 0x3000 * (HERTZ / 1000000), SOONER = 0x2000 * (HERTZ / 1000000),  // how long the ramps of speakres's volume controls take
};
enum Kind { SPEAKS = 1, RAMPS = 2, OFTEN = 4, PANEL = 8, SCRAMBLED = 16, COPIED = 32 };
enum Port { PLAYER1, PLAYER2, SWITCHES, KEYS, PORTS = KEYS + 8 };
static const struct Machine {
	char name[12];
	uint8_t kind;
} machines[] = {
	{ "route16", 0 }, { "routex", COPIED }, { "stratvox", SPEAKS }, { "speakres", SPEAKS | RAMPS }, { "spacecho", SPEAKS | RAMPS | OFTEN },
	{ "jongpute", PANEL }, { "vscompmj", PANEL | SCRAMBLED },
};

static struct {
	struct ArcZ80 cpu, sub;                          // the second's event: spacecho's interrupts
	struct ArcClock clock, subClock, stepClock, noiseClock, beat;
	struct Psg psg;
	struct Sn76477 effects;
	struct ArcDac dac;
	int64_t beats;                                   // of those interrupts, in this frame
	uint8_t shared[SHARED], video[2][VIDEO];
	int32_t ramp;                                    // ticks from when the ramps began to the frame's start
	uint8_t color[2];                                // what each picture's colors are, and whether the whole is turned (20 of the second)
	uint8_t rows;                                    // of the panel: those that are read
	uint8_t late;
	uint8_t spare[4];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t* proms;
	struct Sn76477Rates effects;
	uint32_t colors[8];
	uint8_t opcodes[SECRET];
} hw;
static struct ArcZ80Bus bus, subBus;
static struct ArcStream noise, effect, spoken;
static int drawn;                                    // the lines that are, since the last blank

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static void subTo(uint64_t ticks) {
	arcZ80Run(&board.sub, &subBus, arcCycles(&board.subClock, ticks));
}

// --- Drawing ---

// Four dots to a byte, whose lower bits are in its lower half. Each picture's PROM gives three bits of color, and the two are joined
static void drawTo(int end) {
	if (arcPictureSkipped) {
		return;
	}
	end = end < HEIGHT ? end : HEIGHT;
	if (end <= drawn) {
		return;
	}
	bool const turned = board.color[1] & 0x20, layered = hw.machine->kind & (SPEAKS | PANEL);
	uint32_t shown[4][4];
	for (unsigned first = 0; first < 4; first++) {
		for (unsigned second = 0; second < 4; second++) {
			// The highest line of a PROM's address is a bit of the color as well, and leaves that picture dark; or for the second picture, a dot
			// of the first being there
			unsigned const one = (board.color[0] & 0x1Fu) << 2 | first, two = (board.color[1] & 0x1Fu) << 2 | second;
			unsigned const up1 = layered ? 0 : (board.color[0] & 2u) << 6, up2 = layered ? (first ? 0x80 : 0) : (board.color[1] & 2u) << 6;
			shown[first][second] = hw.colors[(hw.proms[up1 | one] | hw.proms[0x100 | up2 | two]) & 7];
		}
	}
	for (int y = drawn; y < end; y++) {
		const uint8_t *const first = board.video[0] + (TOP + y) * 64, *const second = board.video[1] + (TOP + y) * 64;
		uint32_t* const to = arcPicture + (turned ? HEIGHT - 1 - y : y) * WIDTH;
		for (int x = 0; x < WIDTH; x++) {
			unsigned const n = x & 3, one = first[x >> 2] >> n, two = second[x >> 2] >> n;
			to[turned ? WIDTH - 1 - x : x] = shown[(one & 1) | (one >> 3 & 2)][(two & 1) | (two >> 3 & 2)];
		}
	}
	drawn = end;
}

static void changes(void) {
	if (!arcMameLike) {
		drawTo((int) (nowTicks() / LINE) - (LINES - BLANK) - TOP);
	}
}

// --- Sound ---

// The AY-3-8910's port A works the SN76477's pins
static void effectsOut(unsigned port, uint8_t data) {
	if (port == 0 && (hw.machine->kind & SPEAKS)) {
		struct Sn76477* const s = &board.effects;
		sn76477To(s, &hw.effects, arcCycles(&board.noiseClock, nowTicks()), &effect);
		sn76477Off(s, data & 1);
		s->vcoBySlf = data >> 1 & 1, s->shape = data >> 2 & 3, s->mixer = data >> 4 & 7;
	}
}

static const struct PsgWiring wiring = { .steps = STEPS, .out = effectsOut };

static void psgOut(unsigned address, uint8_t data) {
	if (address) {
		psgAddress(&board.psg, data);
	} else {
		psgTo(&board.psg, &wiring, arcCycles(&board.stepClock, nowTicks()), &noise);
		psgWrite(&board.psg, &wiring, data);
	}
}

// --- The first Z80's bus ---

static uint8_t keysIn(unsigned first) {
	uint32_t data = 0;
	for (unsigned i = 0; i < 4; i++) {
		data |= board.rows >> i & 1 ? *hw.port[KEYS + first + i] : 0;
	}
	return (uint8_t) data;
}

static uint8_t readOther(uint16_t address) {
	unsigned const kind = hw.machine->kind;
	if ((address & 0xFC00) == 0x4000) {
		subTo(nowTicks());
		return board.shared[address & (SHARED - 1)];
	}
	switch (address) {
	case 0x4800:
		return (uint8_t) *hw.port[SWITCHES];
	case 0x5000:
		return kind & PANEL ? keysIn(4) : (uint8_t) *hw.port[PLAYER1];
	case 0x5800:
		return kind & PANEL ? keysIn(0) : (uint8_t) *hw.port[PLAYER2];
	case 0x6000:
		if (kind & RAMPS) {
			// A capacitor is let go of, and each control's voltage is reached in time
			int64_t const since = board.ramp + (int64_t) nowTicks();
			return (uint8_t) ~((since > SLOW ? 5 : 0) | (since > SOONER ? 2 : 0));
		}
		return 0;
	case 0x6400:
		return kind & COPIED ? 0xFB : 0;             // (what the copy asks once, at its start)
	case 0x6900:
		return kind & SCRAMBLED ? psgRead(&board.psg, &wiring) : 0;
	}
	return 0;
}

static void writeOther(uint16_t address, uint8_t data) {
	unsigned const kind = hw.machine->kind;
	if ((address & 0xFC00) == 0x4000) {
		subTo(nowTicks());
		board.shared[address & (SHARED - 1)] = data;
		return;
	}
	switch (address) {
	case 0x4800: case 0x5000:
		subTo(nowTicks());
		changes();
		board.color[address >> 12 & 1] = data;
		break;
	case 0x5800:
		if (kind & PANEL) {
			board.rows = data;
		} else if (kind & RAMPS) {
			board.ramp = -(int32_t) nowTicks();
		}
		break;
	case 0x6800: case 0x6900:
		if (kind & PANEL) {
			psgOut(address >> 8 & 1, data);
		}
		break;
	}
}

static uint8_t nothing(uint16_t address) {
	(void) address;
	return 0;
}

static void portOut(uint16_t port, uint8_t data) {
	if (!(hw.machine->kind & PANEL)) {
		psgOut(port >> 8 & 1, data);
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

// --- The second's ---

static void subWrite(uint16_t address, uint8_t data) {
	if (address == 0x2800 && (hw.machine->kind & SPEAKS)) {
		arcDacTo(&board.dac, STEPS, arcCycles(&board.stepClock, arcTicks(&board.subClock, arcZ80Now())), &spoken);
		arcDacWrite(&board.dac, data ^ 0x80);
	}
}

static void nowhere(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void subTaken(void) {
	board.sub.irq = 0;
}

static void beatNext(void) {
	board.sub.event = hw.machine->kind & OFTEN ? arcCycles(&board.subClock, arcTicks(&board.beat, board.beats + 1)) : INT64_MAX;
}

static void beatComes(int64_t now) {
	(void) now;
	board.sub.irq = 1;
	board.beats++;
	beatNext();
}

// --- Loading ---

// What the MB8841 on a board of its own answers isn't known: its program isn't dumped. So the questions are taken out, as in MAME
static void questionsOut(uint8_t* program) {
	static const struct { char init[16]; uint16_t at; uint8_t with[3]; uint8_t count; } changed[] = {
		{ "route16", 0x105, { 0, 0, 0 }, 3 }, { "route16", 0x731, { 0, 0, 0 }, 3 }, { "route16", 0x0E9, { 0x3A }, 1 }, { "route16", 0x747, { 0xC3, 0x56, 0x07 }, 3 },
		{ "route16a", 0x0E9, { 0x3A }, 1 }, { "route16a", 0x754, { 0xC3, 0x63, 0x07 }, 3 }, { "route16a", 0x105, { 0, 0, 0 }, 3 }, { "route16a", 0x72A, { 0, 0, 0 }, 3 },
		{ "route16c", 0x0E9, { 0x3A }, 1 }, { "route16c", 0x754, { 0xC3, 0x63, 0x07 }, 3 },
		{ "route16d", 0x0E9, { 0x3A }, 1 }, { "route16d", 0x105, { 0, 0, 0 }, 3 }, { "route16d", 0x735, { 0, 0, 0 }, 3 }, { "route16d", 0x74B, { 0xC3, 0x5A, 0x07 }, 3 },
	};
	for (unsigned i = 0; i < sizeof(changed) / sizeof(changed[0]); i++) {
		if (!strcmp(arcGame.set->init, changed[i].init)) {
			memcpy(program + changed[i].at, changed[i].with, changed[i].count);
		}
	}
}

// vscompmj's opcodes: some of bits 0, 2, 4 and 6 are turned over, by the others, bits 0 to 2 and the address's lowest line
static void descramble(const uint8_t* program) {
	static const uint8_t over[2][8][8] = {
		{ { 0x04, 0x01, 0x14, 0x14, 0x05, 0x10, 0x54, 0x05 }, { 0x15, 0x51, 0x01, 0x44, 0x50, 0x44, 0x11, 0x50 }, { 0x14, 0x50, 0x41, 0x15, 0x50, 0x15, 0x15, 0x41 },
			{ 0x11, 0x04, 0x40, 0x11, 0x11, 0x45, 0x10, 0x14 }, { 0x40, 0x00, 0x15, 0x00, 0x01, 0x44, 0x14, 0x54 }, { 0x11, 0x40, 0x00, 0x00, 0x14, 0x01, 0x54, 0x51 },
			{ 0x05, 0x45, 0x10, 0x55, 0x51, 0x15, 0x55, 0x11 }, { 0x00, 0x41, 0x51, 0x10, 0x01, 0x44, 0x50, 0x50 } },
		{ { 0x41, 0x41, 0x45, 0x54, 0x44, 0x40, 0x55, 0x41 }, { 0x14, 0x14, 0x04, 0x45, 0x44, 0x01, 0x05, 0x05 }, { 0x40, 0x14, 0x01, 0x11, 0x45, 0x14, 0x04, 0x50 },
			{ 0x04, 0x40, 0x55, 0x55, 0x44, 0x40, 0x55, 0x55 }, { 0x01, 0x05, 0x14, 0x10, 0x01, 0x00, 0x04, 0x04 }, { 0x10, 0x04, 0x51, 0x01, 0x04, 0x04, 0x45, 0x51 },
			{ 0x11, 0x01, 0x44, 0x44, 0x05, 0x15, 0x10, 0x05 }, { 0x00, 0x14, 0x05, 0x00, 0x01, 0x41, 0x04, 0x40 } },
	};
	for (unsigned i = 0; i < SECRET; i++) {
		unsigned const from = program[i];
		hw.opcodes[i] = (uint8_t) (from ^ over[i & 1][(from >> 4 & 1) | (from >> 5 & 6)][from & 7]);
	}
}

static void clocksSet(void) {
	board.clock.hertz = board.subClock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock.base = board.subClock.base = HERTZ;
	board.stepClock.hertz = SOUND_HERTZ, board.stepClock.base = (uint64_t) HERTZ * PSG_CLOCKS;
	board.noiseClock.hertz = SN76477_HERTZ, board.noiseClock.base = HERTZ;
	board.beat.hertz = SPOKEN_HERTZ, board.beat.base = HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= HERTZ, board.subClock.rest %= HERTZ, board.stepClock.rest %= board.stepClock.base, board.noiseClock.rest %= HERTZ, board.beat.rest %= HERTZ;
	arcZ80Loaded(&board.cpu), arcZ80Loaded(&board.sub);
	psgLoaded(&board.psg), arcStreamLoaded(&noise);
	sn76477Loaded(&board.effects), arcStreamLoaded(&effect);
	arcDacLoaded(&board.dac, STEPS), arcStreamLoaded(&spoken);
	board.beats = board.beats < 0 ? -1 : 0, board.late &= 1;  // (one that was due in a frame's last cycle comes in the next)
	beatNext();
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static void busesSet(const uint8_t* program, const uint8_t* sub) {
	unsigned const kind = hw.machine->kind;
	memset(&bus, 0, sizeof(bus)), memset(&subBus, 0, sizeof(subBus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothing, bus.out = portOut, bus.acknowledge = taken;
	arcZ80Map(&bus, 0x0000, kind ? 0x3FFF : 0x2FFF, program, NULL);
	arcZ80Map(&bus, 0x8000, 0xBFFF, board.video[0], board.video[0]);
	if (kind & SCRAMBLED) {
		arcZ80Map(&bus, 0x7000, 0x7FFF, program + 0x7000, NULL);
		for (unsigned page = 0; page < SECRET >> 8; page++) {
			bus.fetch[page] = hw.opcodes + (page << 8);
		}
	}
	subBus.readOther = nothing, subBus.writeOther = subWrite, subBus.in = nothing, subBus.out = nowhere, subBus.acknowledge = subTaken, subBus.event = beatComes;
	arcZ80Map(&subBus, 0x0000, 0x1FFF, sub, NULL);
	arcZ80Map(&subBus, 0x4000, 0x43FF, board.shared, board.shared);  // (when the first Z80 comes to it, the second has got as far)
	arcZ80Map(&subBus, 0x8000, 0xBFFF, board.video[1], board.video[1]);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "DSW", "KEY0", "KEY1", "KEY2", "KEY3", "KEY4", "KEY5", "KEY6", "KEY7" };
	struct ArcMemory* const program = arcMemory("cpu1");
	const struct ArcMemory *const sub = arcMemory("cpu2"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = strcmp(arcGame.set->machine, machines[i].name) ? hw.machine : &machines[i];
	}
	if (!hw.machine || !program || program->size < SECRET || !sub || sub->size < 0x2000 || !proms || proms->size < 0x200) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	questionsOut(program->data);
	if (hw.machine->kind & SCRAMBLED) {
		descramble(program->data);
	}
	hw.proms = proms->data;
	bool const swapped = hw.machine->kind & PANEL;
	for (unsigned i = 0; i < 8; i++) {
		hw.colors[i] = (i & 2 ? 0x00FF00u : 0) | (i & 1 ? (swapped ? 0x0000FFu : 0xFF0000u) : 0) | (i & 4 ? (swapped ? 0xFF0000u : 0x0000FFu) : 0);
	}
	struct Sn76477Parts const parts = { .noise = 47e3, .filter = 150e3, .filterCap = 1e-9, .decay = 3.3e6, .envelopeCap = 1e-6, .attack = 4.7e3, .amplitude = 200e3,
		.feedback = 55e3, .vcoVolts = 5.0 * 2 / 12, .vcoCap = 22e-9, .vco = 100e3, .pitchVolts = 5, .slfCap = 1e-6, .slf = 75e3, .oneShotCap = 2.2e-6, .oneShot = 4.7e3 };
	sn76477Rates(&hw.effects, &parts);
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	busesSet(program->data, sub->data);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0, arcOutput.soundRate = (double) SOUND_HERTZ / PSG_CLOCKS / STEPS;
	arcWork = arcWatched[0] = (struct ArcWork) { board.shared, SHARED, 0x4000 };
	arcWatched[1] = (struct ArcWork) { board.video[0], VIDEO, 0x8000 };
	arcWatched[2] = (struct ArcWork) { board.video[1], VIDEO, 0x8000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&noise);
	if (hw.machine->kind & SPEAKS) {
		arcStreamPart(&effect), arcStreamPart(&spoken);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu), arcZ80Power(&board.sub);
	board.cpu.event = INT64_MAX, board.cpu.vector = board.sub.vector = 0xFF;
	psgPower(&board.psg), sn76477Power(&board.effects), arcDacPower(&board.dac);
	sn76477Off(&board.effects, true);
	arcStreamSet(&noise, arcOutput.soundRate, arcOutput.soundRate, 0.5 * 0.5);
	arcStreamSet(&effect, (double) SN76477_HERTZ / SN76477_STEPS, arcOutput.soundRate, 0.5);
	arcStreamSet(&spoken, arcOutput.soundRate, arcOutput.soundRate, 0.25);
	beatNext();
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	drawn = 0;
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	subTo(TICKS_FRAME);
	drawTo(HEIGHT);

	int64_t const end = arcCycles(&board.stepClock, TICKS_FRAME);
	psgTo(&board.psg, &wiring, end, &noise);
	unsigned n = noise.count - 1;
	if (hw.machine->kind & SPEAKS) {
		arcDacTo(&board.dac, STEPS, end, &spoken);
		sn76477To(&board.effects, &hw.effects, arcCycles(&board.noiseClock, TICKS_FRAME), &effect);
		n = spoken.count - 1 < n ? spoken.count - 1 : n;
	}
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&noise, sums, n);
	int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	psgFrame(&board.psg, steps);
	if (hw.machine->kind & SPEAKS) {
		arcStreamMix(&spoken, sums, n), arcStreamMix(&effect, sums, n);
		arcDacFrame(&board.dac, steps);
		sn76477Frame(&board.effects, arcClockFrame(&board.noiseClock, TICKS_FRAME));
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sub, arcClockFrame(&board.subClock, TICKS_FRAME));
	board.beats -= hw.machine->kind & OFTEN ? arcClockFrame(&board.beat, TICKS_FRAME) : 0;
	beatNext();
	board.ramp += board.ramp < SLOW ? TICKS_FRAME : 0;
}

static void mode(void) {
}

const struct ArcBoard route16Board = { "Sun Electronics' route16 and speakres", load, unload, power, frame, mode };
