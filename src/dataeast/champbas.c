/* Copyright (c) Ernesto Corvi, Jarek Parchanski, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's alpha/champbas.cpp (BSD-3-Clause). */

// Alpha Denshi's boards of 1982 to 1984: a Z80 with a map of letters and eight or sixteen sprites of 16 by 16 dots. Most have a helper chip with a
// program of its own (an ALPHA-8201 or a kin of it) and a second Z80, which plays speech through one DAC or two and, on exctsccr's board, the AY-3-8910s
// as well.

#include "champbas.h"

#include <stdio.h>
#include <string.h>

#include "../alpha8201.h"
#include "../dac.h"
#include "../psg.h"
#include "../tiles.h"

enum {
	TICKS = 18432000 / 6, SIDE = 256, TOP = 16, HEIGHT = 224, CELLS = 32, SPRITES = 0x10, HUES = 32, PROMS = 0x20,
	LINE = 192, LINES = 264,             // the hardware's frame, as far as is known: MAME has rounder rates
	SOUND_HERTZ = 14318181 / 4, HELPER_HERTZ = TICKS / 8 / ALPHA8201_CLOCKS,
	NMI_TICKS = TICKS / 4000, IRQ_TICKS = TICKS / 75,  // of exctsccr's sound: the second is a guess, and is the music's tempo
	PATIENCE = 16,                     // blanks that the watchdog waits
	RATE = 48000, PSG_STEPS = 4, DAC_TICKS = TICKS / RATE, PSGS = 4, DACS = 2,
};
enum Port { P1, P2, SWITCHES, SYSTEM, PORTS };
enum Line { INTERRUPT = 0x01, GROUP = 0x04, UPRIGHT = 0x08, HUES_ABOVE = 0x10, HELPER_GO = 0x40, HELPER_BUS = 0x80 };  // of the main processor's latch
enum Look { TWO_PLANES, THREE_PLANES };
enum Sound { NO_VOICE, ONE_VOICE, TWO_VOICES };                // the second Z80: none; for a DAC; for two and the AY-3-8910s
struct Machine {
	const char* name;
	uint8_t look, sound;
	bool helper, answers;                // answers: a protection that works its answer out of the address alone
	bool lettersAbove;                   // talbot: the letters have the upper half of the colors, the sprites the lower
	uint16_t more[2];                    // where there is more of its program
	bool crossed;                        // its AY-3-8910 has its two addresses the other way round
	uint8_t psgs;
	uint32_t psgHertz[PSGS];
	double psgGain, dacGain, rate;
};
#define ONE_PSG .psgs = 1, .psgHertz = { 1536000 }
#define CHAMPBAS ONE_PSG, .sound = ONE_VOICE, .psgGain = 0.3, .dacGain = 0.7, .rate = 60
#define EXCTSCCR .look = THREE_PLANES, .helper = true
static const struct Machine machines[] = {
	{ .name = "talbot", .helper = true, .lettersAbove = true, ONE_PSG, .psgGain = 0.5, .rate = 60 },
	{ .name = "champbas", CHAMPBAS }, { .name = "champbasj", CHAMPBAS, .helper = true }, { .name = "champbasja", CHAMPBAS, .answers = true },
	{ .name = "champbasjb", CHAMPBAS }, { .name = "champbb2", CHAMPBAS, .helper = true, .more = { 0x7800 } },
	{ .name = "champbb2j", CHAMPBAS, .helper = true, .more = { 0x7800 }, .crossed = true },
	{ .name = "tbasebal", CHAMPBAS, .more = { 0x7800, 0x6800 } },  // (nothing is known of what its 68705 does: the game never asks it)
	{ .name = "exctsccr", EXCTSCCR, .sound = TWO_VOICES, .psgs = 4, .psgHertz = { 1940000, 14318181 / 8, 14318181 / 8, 14318181 / 8 }, .psgGain = 0.08,
		.dacGain = 0.3, .rate = 60.54 },   // (the first one's clock is set by hand: this is what one was found at)
	{ .name = "exctscc2", EXCTSCCR, .sound = TWO_VOICES, .psgs = 2, .psgHertz = { 14318181 / 8, 14318181 / 8 }, .psgGain = 0.08, .dacGain = 0.3, .rate = 60.54 },
	{ .name = "exctsccrb", EXCTSCCR, CHAMPBAS },
};

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock, helperClock, psgClock[PSGS];
	struct Alpha8201 helper;
	struct Psg psg[PSGS];
	struct ArcDac dac[DACS];
	uint32_t rest;                       // of the frame's length: the part of a tick
	uint32_t nmiAt, irqAt;               // the sound's next interrupts
	uint8_t lines, turned, latch;
	uint8_t blanks;                      // since the watchdog was last reset
	uint8_t spare[4];
	uint8_t letters[0x800], ram[0x800], more[0x400], shared[0x400], soundRam[0x800];
	uint8_t sprites[2][SPRITES];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t *helperRom;
	struct ArcTiles letters, sprites, others;
	uint32_t hues[HUES];
	uint32_t length, part;               // of a frame, in ticks and 2^32ths of one
	uint32_t ticks;                      // of this frame
} hw;
static struct ArcZ80Bus bus, soundBus;
static uint16_t pens[128][4], clearPens[128][4], letterPens[16][8], spritePens[16][8], otherPens[16][16];
static uint16_t dots[SIDE * SIDE];
static struct ArcCanvas canvas = { .dots = dots, .width = SIDE, .height = SIDE };
static struct ArcStream notes[PSGS], spoken[DACS];
static const struct PsgWiring wiring = { .steps = PSG_STEPS };

// --- Sound ---

static void psgWork(unsigned n, uint64_t ticks, bool address, uint8_t data) {
	psgTo(&board.psg[n], &wiring, arcCycles(&board.psgClock[n], ticks), &notes[n]);
	if (address) {
		psgAddress(&board.psg[n], data);
	} else {
		psgWrite(&board.psg[n], &wiring, data);
	}
}

static uint64_t soundTicks(void) {
	return arcTicks(&board.soundClock, arcZ80Now());
}

static void voice(unsigned n, uint8_t data) {  // six bits
	arcDacTo(&board.dac[n], DAC_TICKS, (int64_t) soundTicks(), &spoken[n]);
	arcDacWrite(&board.dac[n], (uint8_t) (data << 2));
}

static uint8_t oneRead(uint16_t a) {
	return a >> 13 == 3 ? board.latch : 0;
}

static void oneWrite(uint16_t a, uint8_t data) {
	if (a >> 13 == 5) {
		board.latch = 0;
	} else if (a >> 13 == 6) {
		voice(0, data);
	}
}

static uint8_t twoRead(uint16_t a) {
	return a == 0xC00D ? board.latch : 0;
}

static void twoWrite(uint16_t a, uint8_t data) {
	if (a == 0xC008 || a == 0xC009) {
		voice(a & 1, data);
	} else if (a == 0xC00C) {
		board.latch = 0;
	}
}

static uint8_t nothingIn(uint16_t port) {
	(void) port;
	return 0;
}

static void twoOut(uint16_t port, uint8_t data) {
	unsigned const at = (port & 0xFF) - 0x82u, n = hw.machine->psgs == 2 ? (at >> 2) - 2 : at >> 2;
	if (at < 16 && !(at & 2) && n < hw.machine->psgs) {
		psgWork(n, soundTicks(), at & 1, data);
	}
}

static void soundTaken(void) {
	board.sound.irq = 0;
}

static void soundTo(uint64_t ticks) {
	if (hw.machine->sound == TWO_VOICES) {
		for (;;) {
			uint32_t const next = board.nmiAt < board.irqAt ? board.nmiAt : board.irqAt;
			if (next > ticks) {
				break;
			}
			arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, next));
			if (next == board.nmiAt) {
				board.sound.nmi = 1, board.nmiAt += NMI_TICKS;
			}
			if (next == board.irqAt) {
				board.sound.irq = 1, board.irqAt += IRQ_TICKS;
			}
		}
	}
	if (hw.machine->sound != NO_VOICE) {
		arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
	}
}

// --- The game's Z80 ---

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static void helperTo(uint64_t ticks) {
	alpha8201Run(&board.helper, hw.helperRom, arcCycles(&board.helperClock, ticks));
}

static void line(uint8_t which, bool on) {
	if (on == ((board.lines & which) != 0)) {
		return;
	}
	board.lines ^= which;
	switch (which) {
	case INTERRUPT: board.cpu.irq = on ? board.cpu.irq : 0; break;
	case UPRIGHT: board.turned = !on; break;
	case HELPER_GO: case HELPER_BUS:
		if (hw.machine->helper) {
			helperTo(nowTicks());
			(which == HELPER_GO ? alpha8201Go : alpha8201Bus)(&board.helper, on);
		}
		break;
	default: break;
	}
}

static uint8_t mainRead(uint16_t a) {
	const struct Machine* const m = hw.machine;
	if (a >= 0x6000 && a < 0x6400) {
		if (m->helper) {
			helperTo(nowTicks());
			return board.helper.shared[a & 0x3FF];
		}
		return board.shared[a & 0x3FF];
	} else if (m->answers && a >> 8 == 0x68) {
		return (uint8_t) ((a & 1 ? 0x80 : 0) | (a & 0x40 ? 0x19 : 0));
	}
	switch (a & ~0x20) {
	case 0xA000: return a & 0x20 ? 0 : (uint8_t) *hw.port[P1];
	case 0xA040: return a & 0x20 ? 0 : (uint8_t) *hw.port[P2];
	case 0xA080: return (uint8_t) ((*hw.port[SWITCHES] & 0x7F) | (board.blanks >> 2 & 1) << 7);
	case 0xA0C0: return a & 0x20 ? 0 : (uint8_t) *hw.port[SYSTEM];
	default: return 0;
	}
}

static void mainWrite(uint16_t a, uint8_t data) {
	const struct Machine* const m = hw.machine;
	if (a >= 0x6000 && a < 0x6400) {
		if (m->helper) {
			helperTo(nowTicks());
		}
		(m->helper ? board.helper.shared : board.shared)[a & 0x3FF] = data;
	} else if (a >> 12 == 7) {
		if (m->sound != TWO_VOICES) {
			psgWork(0, nowTicks(), (a & 1) != m->crossed, data);
		}
	} else if ((a & ~7) == 0xA000) {
		line((uint8_t) (1u << (a & 7)), data & 1);
	} else if ((a & ~15) == 0xA060) {
		board.sprites[0][a & 15] = data;
	} else if ((a & ~15) == 0xA040) {
		board.sprites[1][a & 15] = data;
	} else if (a == 0xA080) {
		soundTo(nowTicks());
		board.latch = data;
	} else if (a == 0xA0C0) {
		board.blanks = 0;
	}
}

// --- The picture ---

static struct ArcCell letterCell(unsigned column, unsigned row) {
	unsigned const n = row * CELLS + column, look = board.letters[CELLS * CELLS + n], bank = board.lines & GROUP ? 0x100 : 0;
	if (hw.machine->look == THREE_PLANES) {
		return (struct ArcCell) { .tile = bank | board.letters[n], .pens = letterPens[look & 15] };
	}
	bool const above = hw.machine->lettersAbove || board.lines & HUES_ABOVE;
	return (struct ArcCell) { .tile = (hw.machine->lettersAbove ? 0 : bank) | board.letters[n], .pens = pens[(above ? 0x40 : 0) | 0x20 | (look & 0x1F)] };
}

static void spriteDraw(const struct ArcTiles* tiles, const uint8_t* where, unsigned look, uint32_t tile, const uint16_t* its) {
	int const x = where[1] - 16, y = 255 - where[0];
	arcDraw(&canvas, tiles, tile, its, !(look & 1), !(look & 2), x, y);
	if (hw.machine->look == TWO_PLANES) {
		arcDraw(&canvas, tiles, tile, its, !(look & 1), !(look & 2), x + SIDE, y);
	}
}

static void show(void) {
	enum { LOOKS = 0x7F0 };              // of the sprites, at the end of the RAM
	const struct Machine* const m = hw.machine;
	bool const above = board.lines & HUES_ABOVE && !m->lettersAbove;
	arcCanvasStart(&canvas, 0);
	arcMap(&canvas, &hw.letters, CELLS, CELLS, 0, 0, board.turned, board.turned, letterCell);
	for (int n = SPRITES - 2; n >= 0; n -= 2) {
		if (m->look == TWO_PLANES) {
			const uint8_t* const look = &board.ram[LOOKS + n];
			uint32_t const bank = board.lines & GROUP && !m->lettersAbove ? 0x40 : 0;
			spriteDraw(&hw.sprites, &board.sprites[0][n], look[0], look[0] >> 2 | bank, clearPens[(above ? 0x40 : 0) | (look[1] & 0x1F)]);
		} else {
			const uint8_t* const look = &board.letters[n];
			spriteDraw(&hw.sprites, &board.sprites[0][n], look[0], look[0] >> 2 | (look[1] << 2 & 0x40), spritePens[look[1] & 15]);
		}
	}
	for (int n = SPRITES - 2; n >= 0 && m->look == THREE_PLANES; n -= 2) {
		const uint8_t* const look = &board.ram[n];
		spriteDraw(&hw.others, &board.sprites[1][n], look[0], look[0] >> 2, otherPens[look[1] & 15]);
	}
	arcCanvasShow(&canvas, 0, TOP, hw.hues);
}

// --- Loading ---

// The letters and the sprites lie mixed in the same ROMs: the second half of the first and the first half of the second change places
static void halvesSwap(uint8_t* one, uint8_t* other, unsigned size) {
	for (unsigned i = 0; i < size; i++) {
		uint8_t const its = one[size + i];
		one[size + i] = other[i], other[i] = its;
	}
}

static bool tilesLoad(const struct Machine* m) {
	enum { PART = 0x1000 };              // the third plane's ROM: four bits of each byte are the letters', and four the sprites'
	bool const three = m->look == THREE_PLANES;
	struct ArcMemory *const one = arcMemory("gfx1"), *const two = arcMemory("gfx2"), *const others = arcMemory("gfx3");
	size_t const size = three ? 4 * PART : m->lettersAbove ? PART : 2 * PART;
	if (!one || !two || one->size < size || two->size < size || (three && (!others || others->size < 2 * PART))) {
		return false;
	}
	if (!m->lettersAbove) {
		halvesSwap(one->data, two->data, PART);
	}
	for (unsigned i = 0; three && i < PART; i++) {
		uint8_t const letters = one->data[2 * PART + i], sprites = one->data[3 * PART + i];
		two->data[2 * PART + i] = sprites & 15, two->data[3 * PART + i] = sprites >> 4;
		one->data[2 * PART + i] = letters & 15, one->data[3 * PART + i] = letters >> 4;
	}
	uint32_t const half = (uint32_t) size / 2 * 8;
	struct ArcLayout a = { .width = 8, .height = 8, .planes = three ? 3 : 2, .count = (three ? half : 2 * half) / 128, .step = 128 };
	struct ArcLayout b = { .width = 16, .height = 16, .planes = a.planes, .count = a.count / 4, .step = 512 };
	struct ArcLayout c = { .width = 16, .height = 16, .planes = 4, .count = PART * 8 / 512, .step = 512, .plane = { PART * 8, PART * 8 + 4, 0, 4 } };
	static const uint16_t parts[4] = { 64, 128, 192, 0 };
	for (unsigned i = 0; i < 3; i++) {
		static const uint8_t low[3] = { 0, 4 };
		a.plane[i] = b.plane[i] = !three ? low[i] : i ? low[i - 1] : half + 4;
	}
	for (unsigned i = 0; i < 16; i++) {
		b.x[i] = c.x[i] = parts[i / 4] + i % 4, b.y[i] = c.y[i] = (i / 8) * 256 + i % 8 * 8;
		if (i < 8) {
			a.x[i] = (i < 4 ? 64 : 0) + i % 4, a.y[i] = i * 8;
		}
	}
	return arcTilesLoad(&hw.letters, one, &a) && arcTilesLoad(&hw.sprites, two, &b) && (!three || arcTilesLoad(&hw.others, others, &c));
}

static void colorsMake(const uint8_t* prom, bool three) {
	static const uint8_t weights[2][3] = { { 33, 71, 151 }, { 0x21, 0x47, 0x97 } }, blues[2][2] = { { 81, 174 }, { 0x47, 0x97 } };
	for (unsigned i = 0; i < HUES; i++) {
		unsigned levels[3] = { 0, 0, 0 };
		for (unsigned bit = 0; bit < 3; bit++) {
			levels[0] += prom[i] >> bit & 1 ? weights[three][bit] : 0, levels[1] += prom[i] >> (3 + bit) & 1 ? weights[three][bit] : 0;
			levels[2] += bit < 2 && prom[i] >> (6 + bit) & 1 ? blues[three][bit] : 0;
		}
		hw.hues[i] = levels[0] << 16 | levels[1] << 8 | levels[2];
	}
	const uint8_t* const table = prom + PROMS;
	for (unsigned i = 0; i < 0x200 && !three; i++) {
		unsigned const hue = table[i & 0xFF] & 15;
		pens[i / 4][i % 4] = (uint16_t) (hue | (i >> 4 & 0x10));
		clearPens[i / 4][i % 4] = hue ? pens[i / 4][i % 4] : ARC_CLEAR;
	}
	for (unsigned i = 0; i < 0x100 && three; i++) {
		unsigned const at = (i & 3) | (i >> 1 & 0x7C) | (i << 5 & 0x80), other = table[0x100 + i] & 15;
		uint16_t const hue = (uint16_t) ((table[at] & 15) | (i >> 3 & 0x10));
		if (i < 0x80) {
			letterPens[i / 8][i % 8] = hue;
		} else {
			spritePens[i / 8 - 16][i % 8] = i % 8 ? hue : ARC_CLEAR;
		}
		otherPens[i / 16][i % 16] = other ? (uint16_t) (0x10 | other) : ARC_CLEAR;
	}
}

static void busesMake(const uint8_t* program, const uint8_t* sound) {
	const struct Machine* const m = hw.machine;
	memset(&bus, 0, sizeof(bus));
	memset(&soundBus, 0, sizeof(soundBus));
	arcZ80Map(&bus, 0, 0x5FFF, program, NULL);
	for (unsigned i = 0; i < 2; i++) {
		if (m->more[i]) {
			arcZ80Map(&bus, m->more[i], (uint16_t) (m->more[i] + 0x7FF), program + m->more[i], NULL);
		}
	}
	if (m->sound == TWO_VOICES) {
		arcZ80Map(&bus, 0x7C00, 0x7FFF, board.more, board.more);
	}
	arcZ80Map(&bus, 0x8000, 0x87FF, board.letters, board.letters);
	arcZ80Map(&bus, 0x8800, 0x8FFF, board.ram, board.ram);
	bus.readOther = mainRead, bus.writeOther = mainWrite;
	if (m->sound == ONE_VOICE) {
		arcZ80Map(&soundBus, 0, 0x5FFF, sound, NULL);
		for (unsigned at = 0xE000; at < 0x10000; at += 0x400) {
			arcZ80Map(&soundBus, (uint16_t) at, (uint16_t) (at + 0x3FF), board.soundRam, board.soundRam);
		}
		soundBus.readOther = oneRead, soundBus.writeOther = oneWrite;
	} else if (m->sound == TWO_VOICES) {
		arcZ80Map(&soundBus, 0, 0x8FFF, sound, NULL);
		arcZ80Map(&soundBus, 0xA000, 0xA7FF, board.soundRam, board.soundRam);
		soundBus.readOther = twoRead, soundBus.writeOther = twoWrite, soundBus.in = nothingIn, soundBus.out = twoOut;
	}
	soundBus.acknowledge = soundTaken;
}

static void clocksSet(void) {
	const struct Machine* const m = hw.machine;
	board.clock.hertz = (uint64_t) TICKS * arcCpuPercent / 100, board.helperClock.hertz = HELPER_HERTZ;
	board.soundClock.hertz = m->sound == TWO_VOICES ? SOUND_HERTZ : TICKS;
	board.clock.base = board.helperClock.base = board.soundClock.base = TICKS;
	for (unsigned i = 0; i < PSGS; i++) {
		board.psgClock[i].hertz = m->psgHertz[i], board.psgClock[i].base = (uint64_t) TICKS * PSG_CLOCKS;
	}
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= board.clock.base, board.helperClock.rest %= board.helperClock.base, board.soundClock.rest %= board.soundClock.base;
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	alpha8201Loaded(&board.helper);
	for (unsigned i = 0; i < hw.machine->psgs; i++) {
		board.psgClock[i].rest %= board.psgClock[i].base;
		psgLoaded(&board.psg[i]);
		arcStreamLoaded(&notes[i]);
	}
	for (unsigned i = 0; i < hw.machine->sound; i++) {
		arcDacLoaded(&board.dac[i], DAC_TICKS);
		arcStreamLoaded(&spoken[i]);
	}
	board.nmiAt %= NMI_TICKS + 1, board.irqAt %= IRQ_TICKS + 1;
}

static void unload(void) {
	arcTilesFree(&hw.letters);
	arcTilesFree(&hw.sprites);
	arcTilesFree(&hw.others);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "DSW", "SYSTEM" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const proms = arcMemory("proms");
	const struct ArcMemory* const helper = arcMemory("alpha_8201:mcu");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(machines[i].name, arcGame.set->machine) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	bool const whole = m && program && program->size >= 0x10000 && proms && proms->size >= PROMS + (m->look == THREE_PLANES ? 0x200 : 0x100)
		&& (m->sound == NO_VOICE || (sound && sound->size >= 0x10000)) && (!m->helper || (helper && helper->size >= ALPHA8201_ROM));
	if (!whole || !tilesLoad(m)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.helperRom = m->helper ? helper->data : NULL;
	colorsMake(proms->data, m->look == THREE_PLANES);
	busesMake(program->data, sound ? sound->data : NULL);
	double const length = arcMameLike ? TICKS / m->rate : LINE * LINES;
	hw.length = (uint32_t) length, hw.part = (uint32_t) ((length - hw.length) * 4294967296.0);

	arcOutput.width = SIDE, arcOutput.height = HEIGHT, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = TICKS / length, arcOutput.soundRate = RATE;
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned i = 0; i < m->psgs; i++) {
		arcStreamPart(&notes[i]);
	}
	for (unsigned i = 0; i < m->sound; i++) {
		arcStreamPart(&spoken[i]);
	}
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0x8800 };
	arcWatched[1] = (struct ArcWork) { board.letters, sizeof(board.letters), 0x8000 };
	arcWatched[2] = (struct ArcWork) { board.more, sizeof(board.more), 0x7C00 };
	arcWatched[3] = (struct ArcWork) { board.sprites[0], sizeof(board.sprites), 0xA060 };
	return true;
}

// --- Running ---

static void power(void) {
	const struct Machine* const m = hw.machine;
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	alpha8201Power(&board.helper);
	board.nmiAt = NMI_TICKS, board.irqAt = IRQ_TICKS;
	board.turned = 1;                                 // (the latch starts with zeros, and some programs never write this line)
	for (unsigned i = 0; i < m->psgs; i++) {
		psgPower(&board.psg[i]);
		arcStreamSet(&notes[i], (double) m->psgHertz[i] / PSG_CLOCKS / PSG_STEPS, RATE, m->psgGain / 2);
	}
	for (unsigned i = 0; i < m->sound; i++) {
		arcDacPower(&board.dac[i]);
		arcStreamSet(&spoken[i], RATE, RATE, m->dacGain / 2);
	}
}

static unsigned soundFrame(int32_t* sums) {
	const struct Machine* const m = hw.machine;
	for (unsigned i = 0; i < m->psgs; i++) {
		psgTo(&board.psg[i], &wiring, arcCycles(&board.psgClock[i], hw.ticks), &notes[i]);
		psgFrame(&board.psg[i], arcClockFrame(&board.psgClock[i], hw.ticks));
	}
	for (unsigned i = 0; i < m->sound; i++) {
		arcDacTo(&board.dac[i], DAC_TICKS, hw.ticks, &spoken[i]);
		arcDacFrame(&board.dac[i], hw.ticks);
	}
	unsigned const n = (m->sound ? spoken[0].count : notes[0].count) - 1;  // (where there is no DAC, the AY-3-8910 has the output's rate)
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	for (unsigned i = 0; i < m->psgs; i++) {
		arcStreamMix(&notes[i], sums, n);
	}
	for (unsigned i = 0; i < m->sound; i++) {
		arcStreamMix(&spoken[i], sums, n);
	}
	return n;
}

// What the watchdog does. The memories keep what they hold.
static void restart(void) {
	arcZ80Reset(&board.cpu);
	arcZ80Reset(&board.sound);
	board.lines = board.blanks = board.cpu.irq = 0, board.turned = 1;
	if (hw.machine->helper) {
		helperTo(0);
		alpha8201Go(&board.helper, false);
		alpha8201Bus(&board.helper, false);
	}
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	uint64_t const rest = (uint64_t) board.rest + hw.part;
	hw.ticks = hw.length + (uint32_t) (rest >> 32), board.rest = (uint32_t) rest;
	clocksSet();
	if (++board.blanks >= PATIENCE) {
		restart();
	}
	board.cpu.irq |= board.lines & INTERRUPT;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, hw.ticks));
	soundTo(hw.ticks);
	if (hw.machine->helper) {
		helperTo(hw.ticks);
	}
	show();
	arcSoundFinish(sums, soundFrame(sums));
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, hw.ticks));
	if (hw.machine->sound != NO_VOICE) {
		arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, hw.ticks));
	}
	if (hw.machine->helper) {
		board.helper.clock -= arcClockFrame(&board.helperClock, hw.ticks);
	}
	if (hw.machine->sound == TWO_VOICES) {
		board.nmiAt -= hw.ticks, board.irqAt -= hw.ticks;
	}
}

static void mode(void) {
}

const struct ArcBoard champbasBoard = { "Alpha Denshi's boards of 1982 to 1984", load, unload, power, frame, mode };
