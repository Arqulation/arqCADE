/* Copyright (c) Vas Crabb, Juergen Buchmueller
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's zaccaria/laserbat.cpp, zaccaria/zaccaria_a.cpp and devices/sound/tms3615.cpp (BSD-3-Clause). */

// Zaccaria's boards of 1981: a 2650, three S2636s, a map of letters, one large sprite, two effects that have a place of their own on each line, and a logic
// array that makes a color out of it all. The older sound board has an SN76477, which isn't heard here, and two TMS3615s; the newer, 1B11107, has a 6802
// with two AY-3-8910s.

#include "laserbat.h"
#include "../cpu2650.h"
#include "../cpu6801.h"
#include "../pia.h"
#include "../psg.h"
#include "../s2636.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 14318181, LINE = 908, LINES = 312, TICKS_FRAME = LINE * LINES, TICKS_CYCLE = 4,  // ticks: the crystal's
	FIRST_LINE = 8, HEIGHT = 247, BLANK = FIRST_LINE + HEIGHT, LEFT = 171, WIDTH = LINE - 1 - LEFT, WIDE = 3, EDGE = 8,
	VECTOR = 0x0A, CHIPS = 3, CELLS = 0x400, MIXES = 0x10000,
	ORGAN_HERTZ = 250000, TONES = 13, TONE_LEVEL = 32768 / TONES,                            // the higher TMS3615's clock; the other has half of it
	SOUND_HERTZ = 3579545, STEPS_SAMPLE = 4, BEAT = 1024, NO_LOAD = 8,                       // the newer sound board's crystal; the 6802's cycles to a beat
	PVI_MET = 0xCB, PVI_BLANK = 0x40,
};
enum Port { ROW0, ROW1, SW1, SW2, ROW2, PORTS };
enum { PORT_A, PORT_B };
enum { SWEEPS = 1, SHELL_OR_SECOND = 2, SECOND = 4, LESS1 = 0x20, LESS2 = 0x40, THIRD_ROW = 0x80 };  // of `effects`, the lowest two and the two after them upside down
enum { NO_SHIP = 1, SWEEP_RAM = 0x10 };                                                              // of `ship`
enum { TURNED = 8, COCKTAIL = 0x10 };

struct Organ {
	int32_t left[TONES];
	uint32_t high;
};
static struct {
	struct Arc2650 cpu;
	struct Arc6801 melody;
	struct ArcClock clock, melodyClock, stepClock, organClock[2];
	struct Psg psg[2];
	struct Organ organ[2];
	int64_t organAt[2];
	int64_t beatAt;                      // the 6802's cycle of its next one
	uint32_t keys;
	struct Pia pia;
	struct S2636 pvi[CHIPS];
	uint8_t map[CELLS], sweeps[CELLS / 2], ram[CELLS];
	uint8_t effects, ship, across, down, control;
	uint8_t sound[2];                    // what the two ports to the sound board have
	uint8_t command, beat, load;         // the newer board's
	uint8_t asked;                       // its PIA's first interrupt line is on
	uint8_t late;
} board;
static struct {
	bool newer;
	const uint32_t* port[PORTS];
	const uint8_t *letters, *ship;
	uint8_t mix[MIXES];
	uint32_t colors[256];
} hw;
static struct Arc2650Bus bus;
static struct ArcStream notes[2];
static uint16_t dots[HEIGHT][WIDTH];     // what the logic array gets, of the lines drawn so far

static uint64_t now(void) {
	return arcTicks(&board.clock, board.cpu.clock);
}

// --- The older sound board ---

static void organTo(unsigned n, uint64_t ticks) {
	static const uint16_t divisors[TONES] = { 478, 451, 426, 402, 379, 358, 338, 319, 301, 284, 268, 253, 239 };
	struct Organ* const o = &board.organ[n];
	int32_t const hertz = ORGAN_HERTZ >> !n;
	uint32_t const keys = (n ? board.keys >> 12 & 0x1FFE : board.keys) & 0x1FFF;
	for (int64_t const end = arcCycles(&board.organClock[n], ticks); board.organAt[n] < end; board.organAt[n]++) {
		for (unsigned i = 0; i < TONES; i++) {
			o->left[i] -= hertz / divisors[i];
			if (o->left[i] <= 0) {
				o->left[i] += hertz / 8;
				o->high ^= 1u << i;
			}
		}
		int32_t const level = __builtin_popcount(o->high & keys) * TONE_LEVEL;
		arcStreamAdd(&notes[n], level, level);
	}
}

static void organWrite(uint8_t data) {
	uint8_t const before = board.sound[1], changed = data ^ before;
	organTo(0, now());
	organTo(1, now());
	board.keys = (board.keys & 0xFFFFFF) | (data & 2 ? 0x1000000 : 0);
	if (before & 0x10 && changed & 0x1C && before & 0x0C) {
		unsigned const shift = 8 * ((before >> 2 & 3) - 1);
		board.keys = (board.keys & ~(0xFFu << shift)) | (uint32_t) board.sound[0] << shift;
	}
}

// --- The newer one ---

static uint8_t command(unsigned port) {
	return port == PORT_B ? board.command : 0xFF;
}

static void loadSet(unsigned port, uint8_t data) {
	if (port == PORT_A) {
		board.load = data & 7;
	}
}
static const struct PsgWiring wirings[2] = { { .steps = STEPS_SAMPLE, .in = command, .out = loadSet }, { .steps = STEPS_SAMPLE } };

// The second chip's second channel goes through one of eight resistors, which the first one's port chooses.
static int32_t loaded(void* of, const int32_t level[3]) {
	static const uint16_t loads[NO_LOAD] = { 8200, 820, 3300, 150, 5600, 390, 1500, 47 };
	int32_t const second = board.load == NO_LOAD ? level[1] : (int32_t) ((int64_t) level[1] * 3 * loads[board.load] / (2 * (4700 + loads[board.load])));
	(void) of;
	return level[0] + second + level[2];
}

static void psgToTicks(uint64_t ticks) {
	int64_t const step = arcCycles(&board.stepClock, ticks);
	psgTo(&board.psg[0], &wirings[0], step, &notes[0]);
	psgToThrough(&board.psg[1], &wirings[1], step, &notes[1], loaded, NULL);
}

static void psgToNow(void) {
	psgToTicks(arcTicks(&board.melodyClock, board.melody.clock));
}

static uint8_t driven(void) {
	return piaPins(&board.pia, PORT_B) & board.pia.direction[PORT_B];
}

static uint8_t piaIn(unsigned port) {
	unsigned const control = driven();
	uint8_t data = 0xFF;
	if (port == PORT_A) {
		data &= (control & 0x03) == 0x01 ? psgRead(&board.psg[0], &wirings[0]) : 0xFF;
		data &= (control & 0x0C) == 0x04 ? psgRead(&board.psg[1], &wirings[1]) : 0xFF;
	}
	return data;
}

static void psgTake(unsigned n, bool address, uint8_t data) {
	psgToNow();
	if (address) {
		psgAddress(&board.psg[n], data);
	} else {
		psgWrite(&board.psg[n], &wirings[n], data);
	}
}

static void piaOut(unsigned port, uint8_t data, uint8_t drives) {
	unsigned const control = port == PORT_B ? data & drives : driven();
	uint8_t const wires = port == PORT_B ? piaPins(&board.pia, PORT_A) : data;
	if (control & 0x02) {
		psgTake(0, !(control & 0x01), wires);
	}
	if (control & 0x08) {
		psgTake(1, !(control & 0x04), wires);
	}
}

static void piaLines(void) {
	bool const asks = piaAsks(&board.pia, PORT_A);
	if (asks && !board.asked) {
		arc6801Nmi(&board.melody);
	}
	board.asked = asks;
	arc6801Line(&board.melody, piaAsks(&board.pia, PORT_B));
}
static const struct PiaBus piaBus = { .in = piaIn, .out = piaOut, .asks = piaLines };

static uint8_t melodyRead(uint16_t at) {
	return (at & 0xE00C) == 0x400C ? piaRead(&board.pia, &piaBus, at & 3) : 0xFF;
}

static void melodyWrite(uint16_t at, uint8_t data) {
	if ((at & 0xE00C) == 0x400C) {
		piaWrite(&board.pia, &piaBus, at & 3, data);
	}
}
static struct Arc6801Bus melodyBus = { .kind = ARC_6802, .read = melodyRead, .write = melodyWrite };

static void melodyTo(uint64_t ticks) {
	int64_t const end = arcCycles(&board.melodyClock, ticks);
	while (board.beatAt <= end) {
		arc6801Run(&board.melody, &melodyBus, board.beatAt);
		board.beatAt += BEAT, board.beat ^= 1;
		piaFirst(&board.pia, &piaBus, PORT_B, board.beat);
	}
	arc6801Run(&board.melody, &melodyBus, end);
}

static void soundWrite(unsigned n, uint8_t data) {
	if (!hw.newer) {
		if (n) {
			organWrite(data);
		}
	} else if (n) {
		bool const held = data >> 7;
		melodyTo(now());
		if (board.melody.held && !held) {
			board.melody.held = 0;
			arc6801Reset(&board.melody, &melodyBus);
		}
		board.melody.held = held;
	} else {
		melodyTo(now());
		piaFirst(&board.pia, &piaBus, PORT_A, data >> 5 & 1);
		board.command = data | 0xC0;
	}
	board.sound[n] = data;
}

// --- The 2650's bus ---

static uint8_t readOther(uint16_t at) {
	unsigned const page = at >> 8 & 0x1F;
	return page >= 0x15 && page < 0x18 ? s2636Read(&board.pvi[page - 0x15], (uint8_t) at) : 0xFF;
}

static void writeOther(uint16_t at, uint8_t data) {
	unsigned const page = at >> 8 & 0x1F;
	if (page >= 0x15 && page < 0x18) {
		s2636Write(&board.pvi[page - 0x15], (uint8_t) at, data);
	} else if (page >= 0x18 && page < 0x1C) {
		*(board.ship & SWEEP_RAM ? &board.sweeps[at & 0x1FF] : &board.map[at & 0x3FF]) = data;
	}
}

static uint8_t in(uint8_t port) {
	return port == 0 ? 0 : port == 2 ? (uint8_t) *hw.port[board.effects & THIRD_ROW ? ROW2 : board.control >> 4 & 3] : 0xFF;
}

static void out(uint8_t port, uint8_t data) {
	switch (port) {
	case 0: board.effects = data; break;
	case 1: board.ship = data; break;
	case 2: soundWrite(0, data); break;
	case 4: board.across = data; break;
	case 5: board.down = data; break;
	case 6: board.control = data; break;
	case 7: soundWrite(1, data); break;
	default: break;
	}
}

static void taken(void) {
	board.cpu.irq = 0;
}

static bool sense(void) {                // the vertical blank
	return now() < (uint64_t) (LINES - HEIGHT) * LINE;
}

// --- The picture ---

static void thrice(uint16_t* to, int x, unsigned bits) {
	for (int i = x; i < x + WIDE; i++) {
		if (i >= 0 && i < WIDTH) {
			to[i] |= (uint16_t) bits;
		}
	}
}

// Whether an effect covers this dot: it lies as far to both sides of the middle as its byte says.
static bool covered(unsigned x, unsigned value, unsigned mask) {
	unsigned const at = (x & 0x7F) | mask;
	return x & 0x80 ? at < ((value & 0x7F) | mask) : at > ((~value & 0x7F) | mask);
}

static void line(unsigned y) {
	static struct S2636Look const look = { -16, -8, WIDE, WIDTH };
	static uint8_t pvi[CHIPS][WIDTH];
	uint16_t* const to = dots[y];
	unsigned const mask = hw.newer ? 3 : 0;
	for (unsigned i = 0; i < CHIPS; i++) {
		s2636Line(&board.pvi[i], &look, pvi[i]);
	}
	unsigned const fixed = (board.effects >> 3 & 3u) << 14 | (board.ship >> 1 & 7u) << 2;
	for (unsigned x = 0; x < WIDTH; x++) {
		unsigned const met = ~(unsigned) (pvi[0][x] | pvi[1][x] | pvi[2][x]);
		to[x] = (uint16_t) (fixed | (met & 1) << 7 | (met & 2) << 5 | (met & 4) << 3);
	}
	unsigned const down = (y + EDGE) & 0xFF;
	for (unsigned column = 0; column * 8 * WIDE < WIDTH; column++) {
		const uint8_t* const shape = hw.letters + board.map[(down >> 3 << 5) | (column & 31)] * 8 + (down & 7);
		for (unsigned i = 0; i < 8; i++) {
			unsigned const bit = 7 - i;
			thrice(to, (int) (column * 8 + i + 1) * WIDE, (shape[0] >> bit & 1u) << 8 | (shape[0x800] >> bit & 1u) << 9 | (shape[0x1000] >> bit & 1u) << 10);
		}
	}
	unsigned const first = board.sweeps[down | 0x100], second = board.sweeps[down];
	bool const two = !(board.effects & SHELL_OR_SECOND);
	for (unsigned x = 0; (int) x * WIDE - EDGE * WIDE < WIDTH; x++) {
		bool const sweep1 = !(board.effects & SWEEPS) && covered(x, first, 0) != !(board.effects & LESS1);
		bool const sweep2 = two && board.effects & SECOND && covered(x, second, mask) != !(board.effects & LESS2);
		bool const shell = two && !(board.effects & SECOND) && ((x & 0xFF) | mask) == (second | mask);
		thrice(to, (int) x * WIDE - EDGE * WIDE, (shell ? 0x800u : 0) | (sweep1 ? 0x1000u : 0) | (sweep2 ? 0x2000u : 0));
	}
	int const row = (int) y + FIRST_LINE - ((256 - board.down) & 0xFF);
	if (!(board.ship & NO_SHIP) && row >= 0 && row < 32) {
		unsigned const shape = (hw.newer ? (board.sound[1] & 1u) << 11 : 0) | (board.ship >> 5 & 7u) << 8 | (unsigned) row << 3;
		for (int i = 0; i < 32; i++) {
			thrice(to, (((256 - board.across + 5) & 0xFF) + i - EDGE) * WIDE, hw.ship[shape | (unsigned) i >> 2] >> (6 - 2 * (i & 3)) & 3u);
		}
	}
}

static void show(void) {
	bool const turned = board.control & TURNED && !(*hw.port[ROW1] & COCKTAIL);
	uint32_t* to = arcPicture;
	for (unsigned y = 0; y < HEIGHT; y++) {
		const uint16_t* const from = dots[turned ? HEIGHT - 1 - y : y];
		for (unsigned x = 0; x < WIDTH; x++) {
			*to++ = hw.colors[hw.mix[from[turned ? WIDTH - 1 - x : x]]];
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) arcCpuPercent, TICKS_CYCLE * 100);
	arcClockRate(&board.melodyClock, SOUND_HERTZ, 4 * (uint64_t) HERTZ);
	arcClockRate(&board.stepClock, SOUND_HERTZ, 2 * PSG_CLOCKS * (uint64_t) HERTZ);
	arcClockRate(&board.organClock[0], ORGAN_HERTZ, 16 * (uint64_t) HERTZ);
	arcClockRate(&board.organClock[1], ORGAN_HERTZ, 8 * (uint64_t) HERTZ);
}

static void stateLoaded(void) {
	clocksSet();
	arc2650Loaded(&board.cpu);
	arc6801Loaded(&board.melody);
	piaLoaded(&board.pia);
	for (unsigned i = 0; i < 2; i++) {
		psgLoaded(&board.psg[i]);
		arcStreamLoaded(&notes[i]);
	}
	for (unsigned i = 0; i < CHIPS; i++) {
		s2636Loaded(&board.pvi[i]);
	}
	board.load = board.load > NO_LOAD ? NO_LOAD : board.load, board.beat &= 1, board.asked &= 1, board.late &= 1;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

// The logic array, a PLS100, as its file has it: after four bytes, for each of its 48 terms two fuses for each of the 16 inputs, of which the first one asks
// for a 0 and the second for a 1 unless it is blown, and one for each output; then the outputs' polarities.
static bool mixMake(const struct ArcMemory* fuses) {
	enum { INPUTS = 16, OUTPUTS = 8, TERMS = 48, PART = 2 * INPUTS + OUTPUTS };
	if (!fuses || fuses->size < 4 + (TERMS * PART + OUTPUTS + 7) / 8) {
		return false;
	}
	const uint8_t* const fuse = fuses->data + 4;
	for (unsigned term = 0; term < TERMS; term++) {
		unsigned zero = 0, one = 0, sets = 0;     // the inputs that have to be 0, and 1
		for (unsigned i = 0; i < INPUTS; i++) {
			unsigned const at = term * PART + 2 * i;
			zero |= !(fuse[at >> 3] >> (at & 7) & 1) << i, one |= !(fuse[(at + 1) >> 3] >> ((at + 1) & 7) & 1) << i;
		}
		for (unsigned i = 0; i < OUTPUTS; i++) {
			unsigned const at = term * PART + 2 * INPUTS + i;
			sets |= !(fuse[at >> 3] >> (at & 7) & 1) << i;
		}
		for (unsigned in = 0; sets && in < MIXES; in++) {
			hw.mix[in] |= !(in & zero) && !(~in & one) ? (uint8_t) sets : 0;
		}
	}
	for (unsigned in = 0; in < MIXES; in++) {
		hw.mix[in] ^= fuse[TERMS * PART / 8];
	}
	return true;
}

static void colorsSet(void) {
	static const uint8_t older[2][8] = { { 0, 107, 120, 173, 255, 255, 255, 255 }, { 0, 0, 60, 121, 241, 255, 255, 255 } };
	static const uint8_t newer[2][8] = { { 0, 40, 51, 87, 123, 189, 224, 255 }, { 0, 70, 165, 255 } };
	for (unsigned i = 0; i < 256; i++) {
		unsigned const r = (i & 1) << 1 | (i >> 3 & 1) << 2 | (i >> 6 & 1), g = (i >> 1 & 1) << 1 | (i >> 4 & 1) << 2 | i >> 7, b = (i >> 2 & 1) | (i >> 5 & 1) << 1;
		const uint8_t (*const levels)[8] = hw.newer ? newer : older;
		hw.colors[i] = (uint32_t) levels[0][r] << 16 | (uint32_t) levels[0][g] << 8 | levels[1][hw.newer ? b : b << 1 | 1];
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "ROW0", "ROW1", "SW1", "SW2", "ROW2" };
	static const uint16_t places[][2] = { { 0x0000, 0x13FF }, { 0x2000, 0x33FF }, { 0x3800, 0x3BFF }, { 0x4000, 0x53FF }, { 0x6000, 0x73FF }, { 0x7800, 0x7BFF } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const letters = arcMemory("gfx1"), *const ship = arcMemory("gfx2");
	const struct ArcMemory* const melody = arcMemory("audiopcb:melodycpu");
	memset(&hw, 0, sizeof(hw));
	hw.newer = !strcmp(arcGame.set->machine, "catnmous");
	if (!program || program->size < 0x8000 || !letters || letters->size < 0x1800 || !ship || ship->size < (hw.newer ? 0x1000u : 0x800u)
			|| (hw.newer && (!melody || melody->size < 0x10000)) || !mixMake(arcMemory("gfxmix"))) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.letters = letters->data, hw.ship = ship->data;
	colorsSet();

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = in, bus.out = out, bus.acknowledge = taken, bus.sense = sense;
	for (unsigned i = 0; i < sizeof(places) / sizeof(places[0]); i++) {
		arc2650Map(&bus, places[i][0], places[i][1], program->data + places[i][0], NULL);
	}
	for (unsigned at = 0x1C00; at < 0x8000; at += 0x2000) {
		arc2650Map(&bus, (uint16_t) at, (uint16_t) (at + 0x3FF), board.ram, board.ram);
	}
	memset(melodyBus.pages, 0, sizeof(melodyBus.pages));
	for (unsigned page = 0xC0; hw.newer && page < 0x100; page++) {
		melodyBus.pages[page] = page < 0xD0 || page >= 0xE0 ? melody->data + page * 256 : NULL;
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME;
	arcOutput.soundRate = hw.newer ? (double) SOUND_HERTZ / (2 * PSG_CLOCKS * STEPS_SAMPLE) : ORGAN_HERTZ / 8;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, CELLS, 0x1C00 };
	arcWatched[1] = (struct ArcWork) { board.map, CELLS, 0 };
	arcWatched[2] = (struct ArcWork) { board.sweeps, CELLS / 2, 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes[0]);
	arcStreamPart(&notes[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(dots, 0, sizeof(dots));
	clocksSet();
	arc2650Power(&board.cpu);
	board.cpu.vector = VECTOR;
	arc6801Power(&board.melody, &melodyBus);
	piaPower(&board.pia);
	board.beatAt = BEAT, board.load = NO_LOAD;
	board.effects = SWEEPS | SHELL_OR_SECOND | LESS1 | LESS2, board.ship = NO_SHIP;
	for (unsigned i = 0; i < CHIPS; i++) {
		s2636Power(&board.pvi[i]);
	}
	for (unsigned i = 0; i < 2; i++) {
		psgPower(&board.psg[i]);
		arcStreamSet(&notes[i], hw.newer ? arcOutput.soundRate : (ORGAN_HERTZ >> !i) / 8, arcOutput.soundRate, hw.newer ? 0.50 * 0.5 : 1.0);
	}
	board.late = arcMameLike;            // (MAME's screens start at a blank that nobody is told of)
}

static void soundFrame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	if (hw.newer) {
		melodyTo(TICKS_FRAME);
		psgToTicks(TICKS_FRAME);
	} else {
		organTo(0, TICKS_FRAME);
		organTo(1, TICKS_FRAME);
	}
	unsigned const n = notes[1].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes[0], sums, n);
	arcStreamMix(&notes[1], sums, n);
	arcSoundFinish(sums, n);
	if (hw.newer) {
		int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME), cycles = arcClockFrame(&board.melodyClock, TICKS_FRAME);
		psgFrame(&board.psg[0], steps);
		psgFrame(&board.psg[1], steps);
		arc6801Frame(&board.melody, cycles);
		board.beatAt -= cycles;
	} else {
		board.organAt[0] -= arcClockFrame(&board.organClock[0], TICKS_FRAME);
		board.organAt[1] -= arcClockFrame(&board.organClock[1], TICKS_FRAME);
	}
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	board.cpu.irq |= !board.late;
	board.late = 0;
	for (unsigned i = 0; i < CHIPS; i++) {
		s2636Blank(&board.pvi[i]);
		board.pvi[i].memory[PVI_MET] |= PVI_BLANK;
	}
	for (unsigned y = 0; y < HEIGHT; y++) {
		arc2650Run(&board.cpu, &bus, arcCycles(&board.clock, (LINES - HEIGHT + y) * LINE));
		line(y);
	}
	arc2650Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	soundFrame();
	arc2650Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard laserbatBoard = { "Zaccaria's boards of 1981", load, unload, power, frame, mode };
