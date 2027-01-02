/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cinematronics/cinemat.cpp, cinemat_v.cpp and cinemat_a.cpp (BSD-3-Clause). */

// Cinematronics' vector boards of 1977 to 1982: a processor of logic chips (cpuccpu.h) that moves the beam itself. demon and qb3 have a sound board
// with a Z80 and three AY-3-8910s. The others' sounds are circuits of transistors and logic chips, which nothing here works out: they are silent.

#include "cinemat.h"
#include "../cpuccpu.h"
#include "../psg.h"
#include "../vector.h"
#include "../z80ctc.h"

#include <stdio.h>
#include <string.h>

enum {
	TICKS = 19923000 / 4, FRAME = 1 << 17, SAMPLES = 1264, Z80_HERTZ = 3579545, PARTS = 128,  // ticks: the processor's cycles
	WORDS = 0x100, BANKS = 4, SOUND_RAM = 0x400, QUEUE = 16, PSGS = 3, PSG_STEPS = 4, WHITE = 0xFFFFFF, HALF_WHITE = 0x808080,
};
enum Light { TWO_LEVELS, LEVELS_16, LEVELS_64, COLORS, QB3_COLORS };
enum Pin { COIN_DONE = 5, LIGHT = 6, CHOICE = 7, SHIFT_IN = 4 };
enum Port { INPUTS, SWITCHES, WHEEL, GEAR, PAD1, PAD2, ANALOG_X, ANALOG_Y, DIAL, PORTS };

static const struct Model {
	const char* name;
	bool stick;                                            // what a JMI looks at is tailg's stick, and not the sign
	uint8_t size;                                          // of the program, in KiB
	uint8_t light;
	uint16_t right, bottom;                                // the area's last place
} models[] = {
	{ "spacewar", true, 4, TWO_LEVELS, 1023, 767 }, { "barrier", false, 4, TWO_LEVELS, 1023, 767 }, { "speedfrk", true, 8, TWO_LEVELS, 1023, 767 },
	{ "starhawk", false, 4, TWO_LEVELS, 1023, 767 }, { "sundance", false, 8, LEVELS_16, 1023, 767 }, { "tailg", true, 8, TWO_LEVELS, 1023, 767 },
	{ "warrior", false, 8, TWO_LEVELS, 1023, 767 }, { "armora", false, 16, TWO_LEVELS, 1023, 767 }, { "ripoff", false, 8, TWO_LEVELS, 1023, 767 },
	{ "starcas", false, 8, TWO_LEVELS, 1023, 767 }, { "solarq", false, 16, LEVELS_64, 1023, 767 }, { "boxingb", false, 32, COLORS, 1024, 788 },
	{ "wotw", false, 16, TWO_LEVELS, 1120, 767 }, { "wotwc", false, 16, COLORS, 1023, 767 }, { "demon", false, 16, TWO_LEVELS, 1024, 805 },
	{ "qb3", false, 32, QB3_COLORS, 1120, 780 },
};

static struct {
	struct ArcCcpu cpu;
	struct ArcZ80 sound;
	struct ArcClock soundClock, stepClock;
	struct Z80Ctc timers;
	struct Psg psg[PSGS];
	uint16_t ram[BANKS][WORDS];
	uint8_t soundRam[SOUND_RAM];
	uint8_t queue[QUEUE], queueIn, queueOut;               // what the sound board is asked for
	uint8_t pins;                                          // the eight outputs
	uint8_t bank, gear, coin, coinWas, gearWas;
	uint8_t late, portB, silent;
	uint8_t spare[3];
	uint32_t light;
	int32_t lastX, lastY;                                  // where the beam is, from the area's corner
	int16_t heldX, heldY;                                  // qb3's, which its color hardware gives back
	uint8_t spares[4];
} board;
static struct {
	const struct Model* is;
	const uint8_t* rom;
	uint16_t mask;
	bool twoChips;                                         // the program's halves are far apart
	const uint32_t *port[PORTS], *gears;
	bool wheel, pads, dial, soundBoard;
	uint8_t sound[0x2000];
} hw;
static struct ArcCcpuBus bus;
static struct ArcZ80Bus soundBus;
static struct ArcStream tones;

// --- The beam ---

static void line(int x, int y, int toX, int toY, unsigned shift) {
	int const bright = x == toX && y == toY ? 0x1FF * (int) shift / 8 : 0xFF;  // (how long it stays at one place)
	if (x != board.lastX || y != board.lastY) {
		arcVectorAdd(x * 65536, y * 65536, 0, 0);
	}
	arcVectorAdd(toX * 65536, toY * 65536, board.light, bright > 0xFF ? 0xFF : bright);
	board.lastX = toX, board.lastY = toY;
}

static uint32_t shade(unsigned red, unsigned green, unsigned blue) {
	return red << 16 | green << 8 | blue;
}

static void lightSet(bool high) {
	unsigned const x = (unsigned) board.cpu.x & 0xFFF, y = (unsigned) board.cpu.y & 0xFFF;
	if (hw.is->light == TWO_LEVELS) {
		board.light = high ? HALF_WHITE : WHITE;
		return;
	} else if (!high) {
		board.heldX = board.cpu.x, board.heldY = board.cpu.y;  // (qb3's hardware doesn't move the beam while this is low)
		return;
	}
	switch (hw.is->light) {
	case LEVELS_16: board.light = ((x & 15) + 1) * 255 / 16 * 0x10101u; break;
	case LEVELS_64: board.light = ((~x >> 2 & 63) + 1) * 255 / 64 * 0x10101u; break;
	case COLORS: board.light = shade((~x & 15) * 17, (~x >> 4 & 15) * 17, (~x >> 8 & 15) * 17); break;
	default:
		board.light = shade((~y & 7) * 255 / 7, (~y >> 3 & 7) * 255 / 7, (~y >> 6 & 3) * 85);
		board.cpu.x = board.heldX, board.cpu.y = board.heldY;
		break;
	}
}

// --- The processor's ports ---

static const uint8_t* opcodes(uint16_t at) {
	at &= hw.mask;
	return hw.rom + (hw.twoChips ? (at & 0xFFF) | (at & 0x2000) >> 1 : at);
}

static bool stick(void) {                                  // tailg's: a comparator with what the beam's place is
	uint32_t const at = *hw.port[board.pins >> CHOICE & 1 ? ANALOG_X : ANALOG_Y] - (uint32_t) (((board.cpu.x & 0xFFF) ^ 0x800) - 0x800);
	return at < 0x800;
}

static uint8_t pads(unsigned which) {                      // sundance's keys are wired together
	static const struct { uint8_t pad; uint16_t keys; } wires[16] = {
		{ PAD1, 0x155 }, { 0 }, { 0 }, { 0 }, { 0 }, { 0 }, { 0 }, { 0 },
		{ PAD2, 0x1A1 }, { PAD1, 0x1A1 }, { PAD2, 0x155 }, { 0 }, { PAD1, 0x093 }, { PAD2, 0x093 }, { PAD1, 0x048 }, { PAD2, 0x048 },
	};
	return wires[which].keys ? !(*hw.port[wires[which].pad] & wires[which].keys) : *hw.port[INPUTS] >> which & 1;
}

static uint8_t in(unsigned at) {
	static const uint8_t order[8] = { 2, 5, 4, 3, 0, 1, 6, 7 };
	if (at == 0x17) {
		return !board.coin;
	} else if (at >= 0x10) {
		return *hw.port[SWITCHES] >> order[at & 7] & 1;
	} else if (hw.pads) {
		return pads(at);
	} else if (hw.wheel && at < 4) {
		static const uint8_t ways[7] = { 0xE, 0x6, 0x2, 0x0, 0x3, 0x7, 0xF };
		int const turned = (int8_t) *hw.port[WHEEL] / 8;
		return ways[(turned > 3 ? 3 : turned < -3 ? -3 : turned) + 3] >> at & 1;
	} else if (hw.wheel && at < 7) {
		return board.gear != at - 4;
	} else if (hw.dial && at >= 12) {
		return *hw.port[DIAL] >> (at - 12 + (board.pins >> CHOICE & 1 ? 0 : 4)) & 1;
	} else if (hw.is->light == QB3_COLORS && at == 15) {   // whether the picture's end isn't near
		int64_t const left = FRAME - board.cpu.clock;
		return left / (FRAME / 100) >= 10;
	}
	return *hw.port[INPUTS] >> at & 1;
}

static void queuePut(uint8_t data) {
	board.queue[board.queueIn] = data & 15;
	board.queueIn = (board.queueIn + 1) % QUEUE;
}

static void soundTo(int64_t ticks);

static void out(unsigned pin, bool high) {
	if (hw.is->light == QB3_COLORS && (pin == 0 || pin == 4)) {
		if (pin) {
			soundTo(board.cpu.clock);
			queuePut((uint8_t) board.cpu.a);
		} else {
			board.bank = board.cpu.p & (BANKS - 1);
			bus.ram = board.ram[board.bank];
		}
		return;
	}
	uint8_t const bit = (uint8_t) (1 << pin), was = board.pins;
	board.pins = (uint8_t) (high ? was | bit : was & ~bit);
	if (board.pins == was) {
		return;
	}
	if (pin == LIGHT) {
		lightSet(high);
	} else if (pin == COIN_DONE && high) {
		board.coin = 0;
	} else if (pin == SHIFT_IN && high && hw.soundBoard) {
		soundTo(board.cpu.clock);
		queuePut((uint8_t) ~board.pins);
	}
}

// --- demon's and qb3's sound board ---

static void tonesTo(uint64_t ticks);

static uint8_t psgIn(unsigned port) {
	return port ? board.portB : (uint8_t) (board.queue[board.queueOut] | (board.queueIn != board.queueOut) << 4);
}

static void psgOut(unsigned port, uint8_t data) {
	if (!port || !(board.psg[0].chip.regs[7] & 0x80)) {
		return;
	}
	uint8_t const rose = data & ~board.portB;
	if (rose & 1) {
		board.queueOut = (board.queueOut + 1) % QUEUE;
	}
	if (rose & 2) {
		board.queueIn = board.queueOut = 0;
	}
	board.silent = (data ^ board.portB) & 4 ? data >> 2 & 1 : board.silent;
	board.portB = data;
}

static const struct PsgWiring wirings[PSGS] = { { .steps = PSG_STEPS, .in = psgIn, .out = psgOut }, { .steps = PSG_STEPS }, { .steps = PSG_STEPS } };

static int32_t withoutFirst(void* of, const int32_t level[3]) {    // (a filter hangs on the first chip's first channel, and no sound)
	(void) of;
	return board.silent ? 0 : level[1] + level[2];
}

static int32_t together(void* of, const int32_t level[3]) {
	(void) of;
	return board.silent ? 0 : level[0] + level[1] + level[2];
}

static struct ArcStream others[PSGS - 1];

static void tonesTo(uint64_t ticks) {
	for (unsigned i = 0; i < PSGS; i++) {
		psgToThrough(&board.psg[i], &wirings[i], arcCycles(&board.stepClock, ticks), i ? &others[i - 1] : &tones, i ? together : withoutFirst, NULL);
	}
}

static uint8_t soundRead(uint16_t at) {
	unsigned const chip = (at >> 12) - 4u;
	return chip < PSGS && (at & 0xFFE) == 0 ? psgRead(&board.psg[chip], &wirings[chip]) : 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	unsigned const chip = (at >> 12) - 4u;
	if (chip >= PSGS || (at & 0xFFE) != 2) {
		return;
	}
	struct Psg* const p = &board.psg[chip];
	if (at & 1) {
		psgAddress(p, data);
	} else {
		tonesTo(arcTicks(&board.soundClock, arcZ80Now()));
		uint8_t const was = p->chip.regs[7];
		psgWrite(p, &wirings[chip], data);
		if (!chip && (was ^ p->chip.regs[7]) & ~was & 0x80) {
			psgOut(1, p->chip.regs[15]);
		}
	}
}

static void soundOut(uint16_t at, uint8_t data) {
	at &= 0xFF;
	if (at < 4 || (at >= 0x1C && at < 0x20)) {
		z80CtcTo(&board.timers, arcZ80Now(), NULL);
		z80CtcWrite(&board.timers, at & 3, data, arcZ80Now());
		arcZ80Stop();
	}
}

static void soundTaken(void) {
	z80CtcTaken(&board.timers);
}

static void soundReturned(void) {
	z80CtcReturned(&board.timers);
	arcZ80Stop();
}

static void soundTo(int64_t ticks) {
	if (!hw.soundBoard) {
		return;
	}
	int64_t const until = arcCycles(&board.soundClock, (uint64_t) ticks);
	while (board.sound.clock < until) {
		z80CtcTo(&board.timers, board.sound.clock, NULL);
		int const vector = z80CtcAsks(&board.timers);
		board.sound.irq = vector >= 0;
		board.sound.vector = (uint8_t) (vector >= 0 ? vector : 0xFF);
		int64_t const next = z80CtcNext(&board.timers);
		arcZ80Run(&board.sound, &soundBus, next > board.sound.clock && next < until ? next : until);
	}
}

// --- The board ---

static void clocksSet(void) {
	arcClockRate(&board.soundClock, Z80_HERTZ, TICKS);
	arcClockRate(&board.stepClock, Z80_HERTZ, (uint64_t) TICKS * PSG_CLOCKS);
}

static void stateLoaded(void) {
	clocksSet();
	arcCcpuLoaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	z80CtcLoaded(&board.timers);
	arcStreamLoaded(&tones);
	for (unsigned i = 0; i < PSGS; i++) {
		psgLoaded(&board.psg[i]);
		if (i) {
			arcStreamLoaded(&others[i - 1]);
		}
	}
	board.queueIn %= QUEUE, board.queueOut %= QUEUE, board.bank &= BANKS - 1;
	bus.ram = board.ram[board.bank];
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "INPUTS", "SWITCHES", "WHEEL", "GEAR", "PAD1", "PAD2", "ANALOGX", "ANALOGY", "DIAL" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu");
	const char *const machine = arcGame.set->machine, *const init = arcGame.set->init;
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(models) / sizeof(models[0]); i++) {
		hw.is = !strcmp(models[i].name, machine) ? &models[i] : hw.is;
	}
	hw.soundBoard = !strcmp(machine, "demon") || !strcmp(machine, "qb3");
	if (!hw.is || !program || program->size < hw.is->size * 1024u || (hw.soundBoard && (!sound || sound->size < sizeof(hw.sound)))) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.gears = arcPort("GEARRAW");
	hw.rom = program->data, hw.twoChips = hw.is->size == 8;
	hw.mask = (uint16_t) (hw.twoChips ? 0x3FFF : hw.is->size * 1024 - 1);
	hw.wheel = !strcmp(init, "speedfrk"), hw.pads = !strcmp(init, "sundance"), hw.dial = !strcmp(init, "boxingb");
	bus = (struct ArcCcpuBus) { .opcodes = opcodes, .in = in, .out = out, .outside = hw.is->stick ? stick : NULL, .line = line };
	if (hw.soundBoard) {
		memcpy(hw.sound, sound->data, sizeof(hw.sound));
		if (hw.is->light == QB3_COLORS) {
			hw.sound[0x11DC] = 0x09;                       // (a command that the game sends as its cube turns would have the program write over itself)
		}
		memset(&soundBus, 0, sizeof(soundBus));
		soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.out = soundOut;
		soundBus.acknowledge = soundTaken, soundBus.returned = soundReturned;
		arcZ80Map(&soundBus, 0x0000, 0x1FFF, hw.sound, NULL);
		arcZ80Map(&soundBus, 0x3000, 0x33FF, board.soundRam, board.soundRam);
	}

	struct ArcVectorArea const area = { 0, hw.is->right, 0, hw.is->bottom };
	arcVectorLoad(&area, ARC_VECTOR_POINTS, false, ARC_VECTOR_FLIP_Y | (!strcmp(machine, "solarq") ? ARC_VECTOR_FLIP_X : 0));
	arcOutput.frameRate = (double) TICKS / FRAME, arcOutput.soundRate = SAMPLES * arcOutput.frameRate;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), 0 };
	arcWatched[1] = (struct ArcWork) { board.soundRam, SOUND_RAM, 0x3000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&tones);
	arcStreamPart(&others[0]);
	arcStreamPart(&others[1]);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	arcClockSet(&board.soundClock, Z80_HERTZ, TICKS);
	arcClockSet(&board.stepClock, Z80_HERTZ, (uint64_t) TICKS * PSG_CLOCKS);
	arcCcpuPower(&board.cpu);
	arcZ80Power(&board.sound);
	z80CtcPower(&board.timers);
	double const rate = (double) Z80_HERTZ / PSG_CLOCKS / PSG_STEPS;
	arcStreamSet(&tones, rate, arcOutput.soundRate, 0.125);
	for (unsigned i = 0; i < PSGS; i++) {
		psgPower(&board.psg[i]);
		if (i) {
			arcStreamSet(&others[i - 1], rate, arcOutput.soundRate, 0.125);
		}
	}
	bus.ram = board.ram[0];
	board.light = WHITE, board.portB = 0xFF, board.late = arcMameLike;
	board.coinWas = (uint8_t) (*hw.port[SWITCHES] & 0x80), board.gearWas = (uint8_t) *hw.gears;
	arcVectorClear();
}

static void inputs(void) {
	uint8_t const coin = (uint8_t) (*hw.port[SWITCHES] & 0x80), gears = (uint8_t) *hw.gears;
	if (coin != board.coinWas && !coin) {
		board.coin = 1;
	}
	for (unsigned i = 0; i < 4; i++) {
		board.gear = gears & ~board.gearWas & 1 << i ? (uint8_t) i : board.gear;
	}
	board.coinWas = coin, board.gearWas = gears;
}

static void frame(void) {
	static int32_t sums[2 * SAMPLES];
	clocksSet();
	inputs();
	if (!board.late) {
		arcCcpuPicture(&board.cpu);
	}
	board.late = 0;
	for (unsigned i = 1; i <= PARTS; i++) {
		arcCcpuRun(&board.cpu, &bus, FRAME / PARTS * i);
		soundTo(FRAME / PARTS * i);
	}
	arcVectorShow();
	arcVectorClear();

	memset(sums, 0, sizeof(sums));
	if (hw.soundBoard) {
		tonesTo(FRAME);
		arcStreamMix(&tones, sums, SAMPLES);
		arcStreamMix(&others[0], sums, SAMPLES);
		arcStreamMix(&others[1], sums, SAMPLES);
		int64_t const steps = arcClockFrame(&board.stepClock, FRAME), cycles = arcClockFrame(&board.soundClock, FRAME);
		for (unsigned i = 0; i < PSGS; i++) {
			psgFrame(&board.psg[i], steps);
		}
		arcZ80Frame(&board.sound, cycles);
		z80CtcFrame(&board.timers, cycles);
	}
	arcSoundFinish(sums, SAMPLES);
	arcCcpuFrame(&board.cpu, FRAME);
}

static void mode(void) {
}

const struct ArcBoard cinematBoard = { "Cinematronics' vector boards", load, unload, power, frame, mode };
