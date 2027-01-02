/* Copyright (c) Ernesto Corvi
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/kchamp.cpp, kchamp.h and kchamp_v.cpp (BSD-3-Clause). */

// Two boards of 1984 with a Z80 for the game and one for the sound: a map of letters, 64 sprites, two AY-3-8910, and voices from a DAC or, on
// the board for two players, from an MSM5205. That one's program is encrypted where opcodes are read.

#include "kchamp.h"

#include <stdio.h>
#include <string.h>

#include "../dac.h"
#include "../msm5205.h"
#include "../psg.h"
#include "../tiles.h"
#include "../slices.h"

enum {
	CRYSTAL = 12000000, DOTS_HERTZ = CRYSTAL / 2, TICKS_LINE = 768, LINES = 264, TICKS_FRAME = TICKS_LINE * LINES,
	WIDTH = 256, TOP = 16, HEIGHT = 224, CELLS = 32, LETTERS = CELLS * CELLS, LETTER_HUES = 128, HUES = 256,
	RAM = 0x4000, RAM_AT = 0xC000, SOUND_RAM = 0xA000, SOUND_RAM_AT = 0x6000, SPRITE_BYTES = 0x100, BANKS = 3,
	VCK = 384, TAKEN = 48,       // of the MSM5205, in the sound Z80's cycles: half a period, and from its end until the half byte is taken
	NMI_CYCLES = 0x8000,         // the other board's sound program is woken this often
};
enum Port { P1, P2, SYSTEM, DSW, PORTS };
enum Latch { FLIP, ASKS, SOUND_RUNS };

static struct {
	struct ArcZ80 main, sound;
	struct ArcClock clock, soundClock, stepClock;
	struct Psg psg[2];
	struct ArcDac dac;
	struct Msm5205 msm;
	uint8_t ram[RAM], soundRam[SOUND_RAM];
	uint8_t flip, asks, asking;              // the main Z80's NMI is wanted, and its line
	uint8_t latch, soundAsks, soundAsking;
	uint8_t silent, voice, lower, taking;    // the MSM5205 is in reset; its byte, whether that one's lower half is next, and whether it is about to be taken
	uint8_t late, asked, spare[2];           // whether the NMI was wanted when the blank came
} board;
static struct {
	bool versus;
	const uint32_t* port[PORTS];
	struct ArcTiles letters, sprites[BANKS];
	uint8_t opcodes[0x10000];
	uint32_t hues[HUES], soundHertz, every;
	unsigned steps;                          // of an AY to a sample
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct PsgWiring wiring;
static struct ArcStream notes[2], spoken;

// --- The sound ---

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static uint64_t mainTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static void psgsTo(uint64_t ticks) {
	for (unsigned n = 0; n < 2; n++) {
		psgTo(&board.psg[n], &wiring, arcCycles(&board.stepClock, ticks), &notes[n]);
	}
}

static void dacTo(int64_t cycle) {
	arcDacTo(&board.dac, hw.steps * PSG_CLOCKS * (hw.versus ? 2 : 4), cycle, &spoken);
}

static void soundNmi(void) {
	if (board.soundAsks) {
		board.sound.nmi |= !board.soundAsking, board.soundAsking = 1;
	}
}

static void soundEvent(int64_t now) {
	(void) now;
	if (!hw.versus) {
		soundNmi();
		board.sound.event += hw.every;
	} else if (!board.taking) {
		board.lower ^= 1, board.taking = 1;
		if (board.lower) {
			soundNmi();
		}
		board.sound.event += VCK + TAKEN;
	} else {
		int level = 0;
		if (board.silent) {
			msm5205Reset(&board.msm);
		} else {
			level = msm5205Next(&board.msm, board.lower ? board.voice & 15 : board.voice >> 4);
		}
		dacTo(board.sound.event);
		arcDacLevels(&board.dac, (int16_t) (level * 16), (int16_t) (level * 16));
		board.taking = 0;
		board.sound.event += VCK - TAKEN;
	}
}

static void soundControl(uint8_t data) {
	board.soundAsks = hw.versus ? data >> 1 & 1 : data >> 7;
	board.soundAsking &= board.soundAsks;
	if (hw.versus) {
		board.silent = !(data & 1);
	}
}

static uint8_t soundIn(uint16_t port) {
	if ((port & 0xFF) != (hw.versus ? 1 : 6)) {
		return 0xFF;
	}
	board.sound.irq = 0;
	return board.latch;
}

static void soundOut(uint16_t port, uint8_t data) {
	unsigned const at = port & 0xFF;
	if (at < 4) {
		struct Psg* const p = &board.psg[at >> 1];
		if (at & 1) {
			psgAddress(p, data);
		} else {
			psgTo(p, &wiring, arcCycles(&board.stepClock, arcTicks(&board.soundClock, arcZ80Now())), &notes[at >> 1]);
			psgWrite(p, &wiring, data);
		}
	} else if (at == 4 && hw.versus) {
		board.voice = data;
	} else if (at == 4) {
		dacTo(arcZ80Now());
		arcDacWrite(&board.dac, data);
	} else if (at == 5) {
		soundControl(data);
	}
}

static uint8_t nobodyRead(uint16_t address) {
	(void) address;
	return 0;
}

static void nobodyWrite(uint16_t address, uint8_t data) {
	(void) address, (void) data;
}

// --- The main processor's ports ---

static void soundHold(bool held) {
	uint64_t const now = mainTicks();
	soundTo(now);
	if (held) {
		arcZ80Reset(&board.sound);
		psgsTo(now);
		for (unsigned n = 0; n < 2; n++) {
			int64_t const at = board.psg[n].at, rest = board.psg[n].rest;
			psgPower(&board.psg[n]);
			board.psg[n].at = at, board.psg[n].rest = rest;
		}
		soundControl(0);
	}
	board.sound.held = held;
}

static void out(uint16_t port, uint8_t data) {
	unsigned const at = port & 0xFF, latches = hw.versus ? 0 : 0x80;
	if (at == (hw.versus ? 0x40 : 0xA8)) {
		soundTo(mainTicks());
		board.latch = data, board.sound.irq = 1;
	} else if (at == latches + FLIP) {
		board.flip = data & 1;
	} else if (at == latches + ASKS) {
		board.asks = data & 1, board.asking &= board.asks;
		if (arcZ80Now() <= cyclesBefore(&board.clock, TICKS_FRAME, DOTS_HERTZ)) {
			board.asked = board.asks;
		}
	} else if (at == latches + SOUND_RUNS && hw.versus && (data & 1) == board.sound.held) {
		soundHold(!(data & 1));
	}
}

static uint8_t in(uint16_t port) {
	unsigned const at = port & 0xFF;
	if (hw.versus) {
		return at == 0 ? (uint8_t) *hw.port[P1] : at == 0x40 ? (uint8_t) *hw.port[P2] : at == 0x80 ? (uint8_t) *hw.port[SYSTEM]
			: at == 0xC0 ? (uint8_t) *hw.port[DSW] : 0;
	}
	switch (at) {
	case 0x80: return (uint8_t) *hw.port[DSW];
	case 0x90: return (uint8_t) *hw.port[P1];
	case 0x98: return (uint8_t) *hw.port[P2];
	case 0xA0: return (uint8_t) *hw.port[SYSTEM];
	case 0xA8:
		soundTo(mainTicks());
		arcZ80Reset(&board.sound);
		return 0;
	default: return 0;
	}
}

// --- The picture ---

static uint16_t dots[WIDTH * WIDTH], pens[HUES / 4][4], seen[HUES / 4][4];
static struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = WIDTH };

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	const uint8_t* const letters = board.ram + (hw.versus ? 0x1000 : 0x2000);
	const uint8_t* const s = board.ram + (hw.versus ? 0x1800 : 0x2A00);
	int const moveX = hw.versus ? 0 : -8, moveY = hw.versus ? 0 : 7;
	arcCanvasStart(&canvas, 0);
	for (int i = 0; i < LETTERS; i++) {
		uint8_t const how = letters[LETTERS + i];
		arcDraw(&canvas, &hw.letters, letters[i] | (how & 7u) << 8, pens[LETTER_HUES / 4 + (how >> 3)], false, false, i % CELLS * 8, i / CELLS * 8);
	}
	for (unsigned i = 0; i < SPRITE_BYTES; i += 4) {
		uint8_t const how = s[i + 2];
		unsigned const bank = how >> 5 & 3;
		if (bank < BANKS) {
			arcDraw(&canvas, &hw.sprites[bank], s[i + 1] | (how & 0x10u) << 4, seen[how & 15], false, how & 0x80, s[i + 3] + moveX, 240 - s[i] + moveY);
		}
	}
	unsigned const turn = board.flip ? WIDTH - 1 : 0;
	uint32_t* to = arcPicture;
	for (unsigned y = TOP; y < TOP + HEIGHT; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			*to++ = hw.hues[dots[(y ^ turn) * WIDTH + (x ^ turn)]];
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CRYSTAL / 4 * arcCpuPercent / 100;
	board.soundClock.hertz = hw.soundHertz, board.stepClock.hertz = hw.soundHertz / (hw.versus ? 2 : 4) / PSG_CLOCKS;
	board.clock.base = board.soundClock.base = board.stepClock.base = CRYSTAL;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.main);
	arcZ80Loaded(&board.sound);
	clocksSet();
	board.clock.rest %= CRYSTAL, board.soundClock.rest %= CRYSTAL, board.stepClock.rest %= CRYSTAL;
	board.main.event = INT64_MAX;
	board.sound.event = board.sound.event < 0 || board.sound.event > 100000 ? 0 : board.sound.event;
	for (unsigned n = 0; n < 2; n++) {
		psgLoaded(&board.psg[n]);
		arcStreamLoaded(&notes[n]);
	}
	arcDacLoaded(&board.dac, hw.steps * PSG_CLOCKS * (hw.versus ? 2 : 4));
	msm5205Loaded(&board.msm);
	arcStreamLoaded(&spoken);
	board.flip &= 1, board.lower &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.letters);
	for (unsigned i = 0; i < BANKS; i++) {
		arcTilesFree(&hw.sprites[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	enum { PLANE = 0x4000 * 8, SPRITE_PLANE = 0xC000 * 8, HALF = 0x2000 * 8, BANK = 0x4000 * 8 };
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 2, .count = 2048, .step = 64, .plane = { PLANE, 0 } };
	for (unsigned i = 0; i < 8; i++) {
		l.x[i] = i, l.y[i] = i * 8;
	}
	bool good = arcTilesLoad(&hw.letters, arcMemory("gfx1"), &l);
	for (unsigned bank = 0; bank < BANKS && good; bank++) {
		unsigned const from = (BANKS - 1 - bank) * BANK;
		struct ArcLayout s = { .width = 16, .height = 16, .planes = 2, .count = 512, .step = 128, .plane = { from + SPRITE_PLANE, from } };
		for (unsigned i = 0; i < 16; i++) {
			s.x[i] = i < 8 ? i : HALF + i - 8, s.y[i] = i * 8;
		}
		good = arcTilesLoad(&hw.sprites[bank], arcMemory("gfx2"), &s);
	}
	return good;
}

// The first of its opcodes aren't encrypted: they are a chain of jumps, one of whose addresses is, and what it leads to
static void decrypt(uint8_t* program, bool chain) {
	for (unsigned i = 0; i < 0x10000; i++) {
		uint8_t const v = program[i];
		hw.opcodes[i] = (uint8_t) ((v & 0x55) | (v & 0x88) >> 2 | (v & 0x22) << 2);
	}
	if (chain) {
		hw.opcodes[0] = program[0];
		uint16_t at = (uint16_t) (program[1] | program[2] << 8);
		hw.opcodes[at] = program[at];
		program[(uint16_t) (at + 1)] ^= 0xEE;
		at = (uint16_t) (program[(uint16_t) (at + 1)] | program[(uint16_t) (at + 2)] << 8);
		hw.opcodes[at] = program[at];
		at = (uint16_t) (at + 2);
		hw.opcodes[at] = program[at];
	}
}

static void busesMake(const uint8_t* program, const uint8_t* sound) {
	memset(&bus, 0, sizeof(bus));
	memset(&soundBus, 0, sizeof(soundBus));
	bus.readOther = soundBus.readOther = nobodyRead, bus.writeOther = soundBus.writeOther = nobodyWrite;
	bus.in = in, bus.out = out, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.event = soundEvent;
	arcZ80Map(&bus, 0x0000, 0xBFFF, program, NULL);
	arcZ80Map(&bus, 0xC000, 0xDFFF, board.ram, board.ram);
	if (hw.versus) {
		arcZ80Map(&bus, 0xE000, 0xFFFF, program + 0xE000, NULL);
		for (unsigned page = 0; page < 0x100; page++) {
			bus.fetch[page] = hw.opcodes + page * 0x100;
		}
		arcZ80Map(&soundBus, 0x0000, 0x5FFF, sound, NULL);
		arcZ80Map(&soundBus, 0x6000, 0xFFFF, board.soundRam, board.soundRam);
	} else {
		arcZ80Map(&bus, 0xE000, 0xE7FF, board.ram + 0x2000, board.ram + 0x2000);
		arcZ80Map(&bus, 0xEA00, 0xFFFF, board.ram + 0x2A00, board.ram + 0x2A00);
		arcZ80Map(&soundBus, 0x0000, 0xDFFF, sound, NULL);
		arcZ80Map(&soundBus, 0xE000, 0xE2FF, board.soundRam, board.soundRam);
		memcpy(soundBus.fetch, soundBus.read, sizeof(soundBus.fetch));
		soundBus.longer = soundBus.longerOf = 1;    // each opcode takes it a cycle more
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "SYSTEM", "DSW" };
	memset(&hw, 0, sizeof(hw));
	const char* const machine = arcGame.set->machine;
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const sound = arcMemory("audiocpu"), *const proms = arcMemory("proms");
	bool const copy = !strcmp(machine, "kchamp_arfyc");
	hw.versus = !strcmp(machine, "kchampvs");
	if ((!hw.versus && !copy && strcmp(machine, "kchamp")) || !program || program->size < 0x10000 || !sound || sound->size < 0x10000 || !proms
		|| proms->size < 3 * HUES || !tilesLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < HUES; i++) {
		uint32_t const red = proms->data[i] & 15, green = proms->data[HUES + i] & 15, blue = proms->data[2 * HUES + i] & 15;
		hw.hues[i] = (red << 16 | green << 8 | blue) * 0x11;
		pens[i / 4][i & 3] = (uint16_t) i, seen[i / 4][i & 3] = i & 3 ? (uint16_t) i : ARC_CLEAR;
	}
	if (hw.versus) {
		decrypt(program->data, strcmp(arcGame.wiredAs->name, "kchampvs2") != 0);
	}
	hw.soundHertz = hw.versus ? 3000000 : copy ? 8867238 / 2 : 4000000, hw.steps = hw.versus ? 4 : 3;
	// (MAME leaves the copy's sound program with the other crystal's NMIs.)
	hw.every = copy && arcMameLike ? (uint32_t) ((uint64_t) NMI_CYCLES * hw.soundHertz / 4000000) : NMI_CYCLES;
	busesMake(program->data, sound->data);
	wiring = (struct PsgWiring) { .steps = (uint8_t) hw.steps };

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) CRYSTAL / TICKS_FRAME;
	arcOutput.soundRate = (double) hw.soundHertz / (hw.versus ? 2 : 4) / PSG_CLOCKS / hw.steps;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, 0x1000, RAM_AT };
	uint8_t* const letters = board.ram + (hw.versus ? 0x1000 : 0x2000);
	arcWatched[1] = (struct ArcWork) { letters, LETTERS, 0 };
	arcWatched[2] = (struct ArcWork) { letters + LETTERS, LETTERS, 0 };
	arcWatched[3] = (struct ArcWork) { board.ram + (hw.versus ? 0x1800 : 0x2A00), SPRITE_BYTES, 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes[0]);
	arcStreamPart(&notes[1]);
	arcStreamPart(&spoken);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.main);
	arcZ80Power(&board.sound);
	board.sound.event = hw.versus ? VCK : hw.every;
	board.sound.held = hw.versus;
	board.lower = 1, board.silent = 1;
	msm5205Reset(&board.msm);
	arcDacPower(&board.dac);
	for (unsigned n = 0; n < 2; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&notes[n], arcOutput.soundRate, arcOutput.soundRate, 0.3 * 0.5);
	}
	arcStreamSet(&spoken, arcOutput.soundRate, arcOutput.soundRate, hw.versus ? 0.5 : 0.3);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	if (board.asked && !board.late) {
		board.main.nmi |= !board.asking, board.asking = board.asks;
	}
	board.asked = board.asks;
	board.late = 0;
	arcZ80Run(&board.main, &bus, cyclesBefore(&board.clock, TICKS_FRAME, DOTS_HERTZ));
	soundTo(TICKS_FRAME);
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	psgsTo(TICKS_FRAME);
	dacTo(arcCycles(&board.soundClock, TICKS_FRAME));
	unsigned n = notes[0].count < spoken.count ? notes[0].count : spoken.count;
	n = (n < notes[1].count ? n : notes[1].count) - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes[0], sums, n);
	arcStreamMix(&notes[1], sums, n);
	arcStreamMix(&spoken, sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.main, arcClockFrame(&board.clock, TICKS_FRAME));
	int64_t const cycles = arcClockFrame(&board.soundClock, TICKS_FRAME), steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	arcZ80Frame(&board.sound, cycles);
	arcDacFrame(&board.dac, cycles);
	psgFrame(&board.psg[0], steps);
	psgFrame(&board.psg[1], steps);
}

static void mode(void) {
}

const struct ArcBoard kchampBoard = { "Data East's two boards of 1984 with two Z80s", load, unload, power, frame, mode };
