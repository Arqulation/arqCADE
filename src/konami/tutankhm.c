/* Copyright (c) Mirko Buffoni, Chris Hardy
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/tutankhm.cpp, tutankhm_v.cpp and junofrst.cpp (BSD-3-Clause). */

#include "tutankhm.h"
#include "layers.h"
#include "small.h"
#include "timeplta.h"

#include <string.h>

// All of it comes from 18.432 MHz, dots of 6.144 MHz too. 32 KB of memory for the picture, two dots to a byte, the left one in the lower half, and 16
// colors in RAM. The interrupt comes with every second blank. small.ram has the memories where the program has them.
enum { MAIN_HERTZ = 1536000, BLANK = 240, FIRST = 16, SIDE = 256 };
enum { MAIN, SOUND, SPEECH };                         // processors
enum { SYSTEM, P1, P2, DSW1, DSW2 };                  // ports
enum { PICTURE = 0x0000, PICTURE_SIZE = 0x8000, COLORS = 0x8000, SCROLL = 0x8100, OTHERS = 0x8800, SOUND_RAM = 0x9000, RAM_ALL = 0x9400 };  // small.ram
enum { BANKS = 0x10000, BANK_SIZE = 0x1000 };
enum { BANK, ODD, LATCH, LATCH_2, ASKED, STATUS };    // small.registers
enum { DOTS = 3, STARS = (1 << 17) - 1, STAR_COLORS = 64, FIRST_STAR = 16, STILL = 192 };  // MAME's dots to one of the picture, the generator's period

static struct {
	uint64_t phase;                                   // of the clock that lets the stars blink
	uint8_t blink;
	uint8_t blitter[4];                               // where to (in dots) and where from
	uint8_t spare[3];
} board;
static struct {
	const uint8_t* shapes;                            // what the blitter copies
	uint32_t shapesSize;
	uint32_t table[256];                              // what a byte is as a color
	uint8_t stars[STARS];                             // its color, and bit 7 where there is one
} hw;

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.blink = 1;
}

static void unload(void) {
	hw.shapes = NULL;
}

static void colors(uint32_t* to) {
	for (unsigned i = 0; i < 16; i++) {
		to[i] = hw.table[small.ram[COLORS + i]];
	}
}

static void banksMap(void) {
	smallMap(MAIN, 0x9000, 0x9FFF, smallRom(MAIN, BANKS + small.registers[BANK] * BANK_SIZE, BANK_SIZE), NULL);
}

static void blankCame(unsigned asks) {                // the switch for the interrupt
	small.registers[ODD] ^= 1;
	if (small.registers[ODD] && smallIsOn(asks)) {
		smallIrq(MAIN, true);
	}
}

static bool commonLoad(void) {
	const uint8_t* const rom = smallRom(MAIN, 0xA000, 0x6000);
	bool const good = rom && smallRom(MAIN, BANKS, 16 * BANK_SIZE);
	enum { BRIGHTEST = 224, DOWN = 470 };             // (room is left for the stars, which are brighter)
	smallTable332(hw.table, DOWN, BRIGHTEST);
	arcStatePart(&board, sizeof(board), NULL);
	arcWatched[0] = (struct ArcWork) { small.ram + PICTURE, PICTURE_SIZE, 0 };
	arcWatched[1] = (struct ArcWork) { small.ram + COLORS, 16, 0 };
	arcWatched[2] = (struct ArcWork) { small.ram + OTHERS, 0x800, 0 };
	arcWork = (struct ArcWork) { small.ram + OTHERS, 0x800, OTHERS };
	smallMap(MAIN, 0x0000, 0x7FFF, small.ram, small.ram);
	smallMap(MAIN, 0xA000, 0xFFFF, rom, NULL);
	return good;
}

// --- tutankhm: a 6809E, the sound board of timeplt, and stars behind the picture ---

enum { ASKS, COUNTS_2 = 2, COUNTS_1, SPARKLES, SILENT, TURN_X, TURN_Y };  // the switches

// Galaxian's stars: a shift register of 17 bits that goes on twice for each dot, the second time for two thirds of it, and lets one shine where its
// upper eight bits are ones and the lowest isn't.
static void starsMake(void) {
	static const uint8_t levels[4] = { 0, 194, 214, 255 };  // of 150 ohms, 100, and both
	uint32_t shift = 0;
	for (unsigned i = 0; i < STARS; i++) {
		bool const shines = (shift & 0x1FE01) == 0x1FE00;
		hw.stars[i] = (uint8_t) ((~shift & 0x1F8) >> 3 | (shines ? 0x80 : 0));
		shift = shift >> 1 | (((shift >> 12) ^ ~shift) & 1) << 16;
	}
	for (unsigned i = 0; i < STAR_COLORS; i++) {
		uint32_t color = 0;
		for (unsigned wire = 0; wire < 3; wire++) {    // red has the upper two bits
			unsigned const bits = i >> (4 - 2 * wire);
			color = color << 8 | levels[(bits & 1) << 1 | (bits >> 1 & 1)];
		}
		smallHw.colors[FIRST_STAR + i] = color;
	}
}

static bool tutankhmLoad(void) {
	starsMake();
	return commonLoad() && timepltaLoad(small.ram + SOUND_RAM);
}

static uint8_t tutankhmRead(uint16_t at) {
	switch (at >> 8) {
	case 0x80: return small.ram[COLORS + (at & 15)];
	case 0x81:
		switch (at >> 4 & 15) {
		case 0: return small.ram[SCROLL];
		case 2: smallWatchdog(); return 0;
		case 6: return smallPort(DSW2);
		case 8: return smallPort(SYSTEM);
		case 10: return smallPort(P1);
		case 12: return smallPort(P2);
		case 14: return smallPort(DSW1);
		default: return 0;
		}
	default: return 0;
	}
}

static void tutankhmSwitch(unsigned n, uint8_t data) {
	if (smallIsOn(n) == (data & 1)) {
		return;
	}
	if (n == SPARKLES) {
		smallDraw();
	} else if (n == TURN_X || n == TURN_Y) {
		smallChange();
	}
	smallSwitch(n, data);
	if (n == ASKS && !(data & 1)) {
		smallIrq(MAIN, false);
	} else if (n == SILENT) {
		timepltaMute(data & 1);
	}
}

static void tutankhmWrite(uint16_t at, uint8_t data) {
	switch (at >> 8) {
	case 0x80:
		smallChange();
		small.ram[COLORS + (at & 15)] = data;
		break;
	case 0x81:
		if (at < 0x8110) {
			smallChange();
			small.ram[SCROLL] = data;
		}
		break;
	case 0x82: tutankhmSwitch(at & 7, data); break;
	case 0x83:
		small.registers[BANK] = data & 15;
		banksMap();
		break;
	case 0x86:
		timepltaTrigger(false);
		timepltaTrigger(true);
		break;
	case 0x87: timepltaLatch(data); break;
	default: break;
	}
}

static void tutankhmMap(void) {
	smallMap(MAIN, 0x8800, 0x8FFF, small.ram + OTHERS, small.ram + OTHERS);
	banksMap();
}

static void tutankhmLine(unsigned n) {
	enum { BLINK = 8316, PARTS = 10000 };             // a 555 with 100 and 10 kiloohms and 10 microfarads: this many ten thousandths of a second
	board.phase += (uint64_t) smallHw.dots * PARTS;
	if (board.phase >= (uint64_t) smallHw.hertz * BLINK) {
		board.phase -= (uint64_t) smallHw.hertz * BLINK;
		board.blink++;
	}
	if (n == BLANK) {
		blankCame(ASKS);
	}
}

static void starsDraw(uint16_t* to, unsigned y) {
	unsigned const gone = smallIsOn(TURN_X) ? 0 : 3;  // the quarter in which there are none
	uint32_t at = y * 512 % STARS;
	for (unsigned x = 0; x < SIDE; x++, to += DOTS) {
		bool const half = ~x >> 3 & 1;
		bool shines = ((y ^ half) & 1) && x >> 6 != gone;
		switch (board.blink & 3) {
		case 1: shines &= y & 1; break;
		case 2: shines &= y >> 1 & 1; break;
		case 3: shines &= half; break;
		default: break;
		}
		uint8_t const one = hw.stars[at], two = hw.stars[at + 1 < STARS ? at + 1 : 0];
		at = (at + 2) % STARS;
		if (shines && (one & 0x80)) {
			to[0] = FIRST_STAR + (one & 0x3F);
		}
		if (shines && (two & 0x80)) {
			to[1] = to[2] = FIRST_STAR + (two & 0x3F);
		}
	}
}

static void show(struct KonamiPicture* p, unsigned dots, bool turnX, bool turnY, unsigned scroll, bool stars) {
	unsigned const xorX = turnX ? 0xFF : 0, xorY = turnY ? 0xFF : 0;
	for (int line = p->from; line < p->to; line++) {
		uint16_t* to = p->dots + line * p->width;
		unsigned const y = (unsigned) (line + p->top);
		memset(to, 0, (size_t) p->width * sizeof(*to));
		if (stars) {
			starsDraw(to, y);
		}
		for (unsigned x = 0; x < SIDE; x++, to += dots) {
			unsigned const column = x ^ xorX, row = ((y ^ xorY) + (column < STILL ? scroll : 0)) & 0xFF;
			uint8_t const two = small.ram[PICTURE + row * (SIDE / 2) + column / 2];
			unsigned const dot = column & 1 ? two >> 4 : two & 15;
			// (MAME takes the dot beside it for part of a left one, so that no star is behind that either)
			bool const clear = column & 1 || !arcMameLike ? !dot : !two;
			for (unsigned i = 0; i < dots; i++) {
				to[i] = clear && to[i] ? to[i] : (uint16_t) dot;
			}
		}
	}
}

static void tutankhmShow(struct KonamiPicture* p) {
	show(p, DOTS, smallIsOn(TURN_X), smallIsOn(TURN_Y), small.ram[SCROLL], smallIsOn(SPARKLES));
}

// --- junofrst: a KONAMI-1, a blitter, and a sound side with a Z80, an AY-3-8910 and an 8039 that plays samples ---

enum { JUNO_ASKS, JUNO_COUNTS_2, JUNO_COUNTS_1, JUNO_TURN_X = 4, JUNO_TURN_Y };
enum { JUNO_PSG, JUNO_DAC };
enum { JUNO_SOUND_HERTZ = 1789773, JUNO_DAC_HERTZ = 3200000 };  // (the latter only says how finely the times of its changes are taken)

static uint8_t junoRead(uint16_t at) {
	switch (at) {
	case 0x8010: return smallPort(DSW2);
	case 0x801C: smallWatchdog(); return 0;
	case 0x8020: return smallPort(SYSTEM);
	case 0x8024: return smallPort(P1);
	case 0x8028: return smallPort(P2);
	case 0x802C: return smallPort(DSW1);
	default: return (at & 0xFFF0) == 0x8000 ? small.ram[at] : 0;
	}
}

// 16 x 16 dots out of a ROM of its own, but none that are 0. The lowest bit says whether they are drawn, or the places where they would be cleared.
static void junoBlit(void) {
	uint32_t from = (board.blitter[2] << 8 | board.blitter[3]) & 0xFFFCu, to = (uint32_t) (board.blitter[0] << 8 | board.blitter[1]);
	bool const draws = board.blitter[3] & 1;
	smallChange();
	for (unsigned y = 0; y < 16; y++, to += SIDE - 16) {
		for (unsigned x = 0; x < 16; x++, from++, to++) {
			uint8_t const two = from >> 1 < hw.shapesSize ? hw.shapes[from >> 1] : 0;
			uint8_t const dot = from & 1 ? two & 15 : two >> 4;
			uint8_t* const at = &small.ram[PICTURE + (to >> 1 & (PICTURE_SIZE - 1))];
			if (dot) {
				*at = (uint8_t) (to & 1 ? (*at & 0x0F) | (draws ? dot << 4 : 0) : (*at & 0xF0) | (draws ? dot : 0));
			}
		}
	}
}

static void junoWrite(uint16_t at, uint8_t data) {
	unsigned const n = at & 7;
	switch (at >> 4) {
	case 0x800:
		smallChange();
		small.ram[at] = data;
		break;
	case 0x803:
		if (n == JUNO_TURN_X || n == JUNO_TURN_Y) {
			smallChange();
		}
		if (at < 0x8038 && smallSwitch(n, data) && n == JUNO_ASKS && !(data & 1)) {
			smallIrq(MAIN, false);
		}
		break;
	case 0x804:
		if (at == 0x8040) {
			if (!small.registers[ASKED] && data == 1) {
				smallTo(SOUND);
				smallIrqOnce(SOUND);
			}
			small.registers[ASKED] = data;
		}
		break;
	case 0x805:
		if (at == 0x8050) {
			smallTo(SOUND);
			small.registers[LATCH] = data;
		}
		break;
	case 0x806:
		if (at == 0x8060) {
			small.registers[BANK] = data & 15;
			banksMap();
		}
		break;
	case 0x807:
		if (at < 0x8074) {
			board.blitter[at & 3] = data;
			if ((at & 3) == 3) {
				junoBlit();
			}
		}
		break;
	default: break;
	}
}

static uint8_t junoSoundRead(uint16_t at) {
	return at == 0x3000 ? small.registers[LATCH] : at == 0x4001 ? smallSoundRead(JUNO_PSG, 1) : 0;
}

static void junoSoundWrite(uint16_t at, uint8_t data) {
	switch (at) {
	case 0x4000: smallSoundWrite(JUNO_PSG, 0, data); break;
	case 0x4002: smallSoundWrite(JUNO_PSG, 1, data); break;
	case 0x5000:
		smallTo(SPEECH);
		small.registers[LATCH_2] = data;
		break;
	case 0x6000:
		smallTo(SPEECH);
		smallIrq(SPEECH, true);
		break;
	default: break;
	}
}

static uint8_t junoPsgIn(unsigned port) {             // its clock divided by 1024, and what the 8039 says
	if (port) {
		return 0xFF;
	}
	smallTo(SPEECH);
	return (uint8_t) ((smallCycles(SOUND) / 512 & 15) << 4 | small.registers[STATUS]);
}

static void junoPsgOut(unsigned port, uint8_t data) {
	for (unsigned i = 0; port && i < 3; i++) {
		smallSoundFilter(JUNO_PSG, i, data >> 2 * i & 3);
	}
}

static uint8_t junoSpeechRead(uint16_t at) {
	(void) at;
	return small.registers[LATCH_2];
}

static void junoSpeechOut(uint16_t port, uint8_t data) {
	if (port == SMALL_P1) {
		smallSoundWrite(JUNO_DAC, 0, data);
	} else if (port == SMALL_P2) {
		if (!(data & 0x80)) {
			smallIrq(SPEECH, false);
		}
		small.registers[STATUS] = data >> 4 & 7;
	}
}

static bool junoLoad(void) {
	const struct ArcMemory* const shapes = arcMemory("blitrom");
	const uint8_t* const sound = smallRom(SOUND, 0, 0x1000);
	if (!commonLoad() || !shapes || !sound) {
		return false;
	}
	hw.shapes = shapes->data, hw.shapesSize = (uint32_t) shapes->size;
	arcWork = (struct ArcWork) { small.ram + SCROLL, 0xF00, SCROLL };
	smallMap(SOUND, 0x0000, 0x0FFF, sound, NULL);
	smallMap(SOUND, 0x2000, 0x23FF, small.ram + SOUND_RAM, small.ram + SOUND_RAM);
	return true;
}

static void junoMap(void) {
	smallMap(MAIN, 0x8100, 0x8FFF, small.ram + SCROLL, small.ram + SCROLL);
	banksMap();
}

static void junoLine(unsigned n) {
	if (n == BLANK) {
		blankCame(JUNO_ASKS);
	}
}

static void junoShow(struct KonamiPicture* p) {
	show(p, arcMameLike ? DOTS : 1, smallIsOn(JUNO_TURN_X), smallIsOn(JUNO_TURN_Y), 0, false);
}

static const struct SmallChip junoChips[] = {
	{ .kind = SMALL_S_PSG, .hertz = JUNO_SOUND_HERTZ, .gain = 0.30, .in = junoPsgIn, .out = junoPsgOut, .ohms = 1000.0 * 2400 / 3400,
		.farads = { 47e-9, 220e-9 } },
	{ .kind = SMALL_S_DAC, .hertz = JUNO_DAC_HERTZ, .gain = 0.25 }, { .kind = SMALL_S_END },
};

// --- The machines ---

#define MACHINE .hertz = SMALL_HERTZ_18, .first = FIRST, .seen = BLANK - FIRST, .dogWaits = true, .ram = RAM_ALL, .unload = unload, .power = power, \
	.colors = colors

static const struct SmallMachine machines[] = {
	{ MACHINE, .name = "tutankhm", .width = SIDE * DOTS, .ports = { "IN0", "IN1", "IN2", "DSW1", "DSW2" },
		.cpus = { { SMALL_6809, MAIN_HERTZ, "maincpu", tutankhmRead, tutankhmWrite, NULL, NULL, false }, TIMEPLTA_SOUND }, .chips = timepltaChips,
		.load = tutankhmLoad, .map = tutankhmMap, .line = tutankhmLine, .show = tutankhmShow },
	{ MACHINE, .name = "junofrst", .width = SIDE, .mameDots = DOTS, .ports = { "SYSTEM", "P1", "P2", "DSW1", "DSW2" },
		.cpus = { { SMALL_KONAMI1, MAIN_HERTZ, "maincpu", junoRead, junoWrite, NULL, NULL, false },
			{ SMALL_Z80, JUNO_SOUND_HERTZ, "audiocpu", junoSoundRead, junoSoundWrite, NULL, NULL, false },
			{ SMALL_8039, 8000000, "mcu", junoSpeechRead, NULL, NULL, junoSpeechOut, false } }, .chips = junoChips,
		.load = junoLoad, .map = junoMap, .line = junoLine, .show = junoShow },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard tutankhmBoard = { "Konami tutankhm", load, smallUnload, smallPower, smallFrame, smallMode };
