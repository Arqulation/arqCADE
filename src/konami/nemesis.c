/* Copyright (c) Bryan McPhail, Couriersud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/nemesis.cpp and nemesis_v.cpp, and emu/video/resnet.cpp (BSD-3-Clause). */

#include "nemesis.h"
#include "layers.h"
#include "small.h"
#include "../adc0804.h"

#include <string.h>

// Everything on the picture's side comes from 18.432 MHz: dots of 6.144 MHz, 384 to a line and 264 lines. Times are in dots.
enum { MAIN_HERTZ = 9216000, HCRASH_HERTZ = 6144000, SOUND_HERTZ = 3579545, SLOW_HERTZ = 1789772, PSG_HERTZ = 1789772 };
enum { FIRST = 16, BLANK = 240, WIDTH = 256, MIDDLE = 120 };
enum { MAIN, SOUND };                                 // processors
enum { IN0, IN1, IN2, IN3, DSW0, DSW1, TEST, WHEEL, ACCEL };  // ports
enum { OUTS, SETS, LEVELS, SPEECH_LINES, CHOICE, LATCH, LOCKS };  // small.registers: the last levels of the board's own lines, and the byte for the sound
enum { SHARED = 0x0000, SHARED_SIZE = 0x4000, SOUND_RAM = 0x4000, SOUND_RAM_SIZE = 0x800, RAM_ALL = 0x4800 };  // small.ram
enum { CHARS = 0x8000, DOTS = CHARS * 4, MAPS = 4, MAP = 0x800, SCROLL = 0x1000, SPRITES = 0x1000, LIST = 0x800, COLORS = 0x800 };  // words, or dots
enum { ADC_CITY_HERTZ = 606061, ADC_HCRASH_HERTZ = 640000 };  // (citybomb's comes from 10 k and 150 pF; nobody has measured the other)

static struct {
	uint16_t work[0x8000], extra[0x2000], boot[0x800];  // in the 68000's words, as all of these
	uint16_t chars[CHARS], maps[MAPS][MAP], scroll[SCROLL], sprites[SPRITES], colors[2 * COLORS];
	uint16_t bubble[4];                               // the bubble memory's controller
	struct Adc0804 converter;                         // (in cycles of the 68000 since the board was switched on)
	uint8_t lines;                                    // that it has counted for its timer
	uint8_t spare[7];
} board;

// --- What is where ---

enum What {
	P_END,
	P_ROM, P_DATA, P_DIAGNOSTIC,                      // memories that the 68000 has at hand
	P_WORK, P_EXTRA, P_BOOT, P_MAPS, P_SCROLL, P_SPRITES, P_COLORS,
	P_CHARS,                                          // the same, but to read
	P_SHARED,                                         // the sound processor's RAM, on the lower half
	P_PORT, P_WHEEL,                                  // to read
	P_LATCH, P_DOG, P_CHOICE, P_SPARE,                // to write
	P_SWITCHES,                                       // two LS259s, one on each half
	P_LATCHES,                                        // or two latches that take the whole byte
	P_CONVERTER,
	P_BUBBLE,
};
struct Place {
	uint32_t first, last;
	uint8_t what, n;                                  // n: a port
};
static const struct Place nemesisPlaces[] = {
	{ 0x000000, 0x03FFFF, P_ROM, 0 }, { 0x040000, 0x04FFFF, P_CHARS, 0 }, { 0x050000, 0x051FFF, P_SCROLL, 0 }, { 0x052000, 0x055FFF, P_MAPS, 0 },
	{ 0x056000, 0x057FFF, P_SPRITES, 0 }, { 0x05A000, 0x05AFFF, P_COLORS, 0 }, { 0x05C000, 0x05C001, P_LATCH, 0 }, { 0x05C400, 0x05C401, P_PORT, DSW0 },
	{ 0x05C402, 0x05C403, P_PORT, DSW1 }, { 0x05C800, 0x05C801, P_DOG, 0 }, { 0x05CC00, 0x05CC01, P_PORT, IN0 }, { 0x05CC02, 0x05CC03, P_PORT, IN1 },
	{ 0x05CC04, 0x05CC05, P_PORT, IN2 }, { 0x05CC06, 0x05CC07, P_PORT, TEST }, { 0x05E000, 0x05E00F, P_SWITCHES, 0 }, { 0x060000, 0x067FFF, P_WORK, 0 },
	{ 0x070000, 0x070001, P_WHEEL, 0 }, { 0 },        // (the last on konamigt only: on the others nothing reads there)
};
#define GX400_PLACES \
	{ 0x010000, 0x01FFFF, P_WORK, 0 }, { 0x020000, 0x027FFF, P_SHARED, 0 }, { 0x030000, 0x03FFFF, P_CHARS, 0 }, { 0x050000, 0x051FFF, P_SCROLL, 0 }, \
	{ 0x052000, 0x055FFF, P_MAPS, 0 }, { 0x056000, 0x057FFF, P_SPRITES, 0 }, { 0x05A000, 0x05AFFF, P_COLORS, 0 }, { 0x05C000, 0x05C001, P_LATCH, 0 }, \
	{ 0x05C402, 0x05C403, P_PORT, DSW0 }, { 0x05C404, 0x05C405, P_PORT, DSW1 }, { 0x05C406, 0x05C407, P_PORT, TEST }, { 0x05C800, 0x05C801, P_DOG, 0 }, \
	{ 0x05CC00, 0x05CC01, P_PORT, IN0 }, { 0x05CC02, 0x05CC03, P_PORT, IN1 }, { 0x05CC04, 0x05CC05, P_PORT, IN2 }, { 0x05E000, 0x05E00F, P_SWITCHES, 0 }
#define GX400_ROMS { 0x000000, 0x00FFFF, P_ROM, 0 }, { 0x080000, 0x0BFFFF, P_DATA, 0 }
#define BUBBLE_PLACES { 0x000000, 0x000FFF, P_BOOT, 0 }, { 0x040000, 0x040007, P_BUBBLE, 0 }, { 0x078000, 0x07FFFF, P_DIAGNOSTIC, 0 }
#define MORE_RAM { 0x070000, 0x073FFF, P_EXTRA, 0 }
#define MORE_INPUTS { 0x070000, 0x070001, P_WHEEL, 0 }
static const struct Place gx400Places[] = { GX400_PLACES, GX400_ROMS, { 0 } };
static const struct Place gradiusPlaces[] = { GX400_PLACES, GX400_ROMS, MORE_RAM, { 0 } };
static const struct Place rf2Places[] = { GX400_PLACES, GX400_ROMS, MORE_INPUTS, { 0 } };
static const struct Place bubblePlaces[] = { GX400_PLACES, BUBBLE_PLACES, { 0 } };
static const struct Place bubbleGradiusPlaces[] = { GX400_PLACES, BUBBLE_PLACES, MORE_RAM, { 0 } };
static const struct Place bubbleRf2Places[] = { GX400_PLACES, BUBBLE_PLACES, MORE_INPUTS, { 0 } };
static const struct Place salamandPlaces[] = {
	{ 0x000000, 0x07FFFF, P_ROM, 0 }, { 0x080000, 0x087FFF, P_WORK, 0 }, { 0x090000, 0x091FFF, P_COLORS, 0 }, { 0x0A0000, 0x0A0001, P_LATCHES, 0 },
	{ 0x0C0000, 0x0C0001, P_LATCH, 0 }, { 0x0C0002, 0x0C0003, P_PORT, DSW0 }, { 0x0C0004, 0x0C0005, P_DOG, 0 }, { 0x0C2000, 0x0C2001, P_PORT, IN0 },
	{ 0x0C2002, 0x0C2003, P_PORT, IN1 }, { 0x0C2004, 0x0C2005, P_PORT, IN2 }, { 0x0C2006, 0x0C2007, P_PORT, DSW1 }, { 0x100000, 0x103FFF, P_MAPS, 0 },
	{ 0x120000, 0x12FFFF, P_CHARS, 0 }, { 0x180000, 0x180FFF, P_SPRITES, 0 }, { 0x190000, 0x191FFF, P_SCROLL, 0 }, { 0 },
};
static const struct Place blkpnthrPlaces[] = {
	{ 0x000000, 0x07FFFF, P_ROM, 0 }, { 0x080000, 0x081FFF, P_COLORS, 0 }, { 0x090000, 0x097FFF, P_WORK, 0 }, { 0x0A0000, 0x0A0001, P_LATCHES, 0 },
	{ 0x0C0000, 0x0C0001, P_LATCH, 0 }, { 0x0C0002, 0x0C0003, P_PORT, DSW0 }, { 0x0C0004, 0x0C0005, P_DOG, 0 }, { 0x0C2000, 0x0C2001, P_PORT, IN0 },
	{ 0x0C2002, 0x0C2003, P_PORT, IN1 }, { 0x0C2004, 0x0C2005, P_PORT, IN2 }, { 0x0C2006, 0x0C2007, P_PORT, DSW1 }, { 0x100000, 0x103FFF, P_MAPS, 0 },
	{ 0x104000, 0x105FFF, P_MAPS, 0 }, { 0x120000, 0x12FFFF, P_CHARS, 0 }, { 0x180000, 0x181FFF, P_SCROLL, 0 }, { 0x190000, 0x190FFF, P_SPRITES, 0 }, { 0 },
};
static const struct Place hcrashPlaces[] = {
	{ 0x000000, 0x00FFFF, P_ROM, 0 }, { 0x040000, 0x05FFFF, P_DATA, 0 }, { 0x080000, 0x083FFF, P_WORK, 0 }, { 0x090000, 0x091FFF, P_COLORS, 0 },
	{ 0x0A0000, 0x0A0001, P_LATCHES, 0 }, { 0x0C0000, 0x0C0001, P_LATCH, 0 }, { 0x0C0002, 0x0C0003, P_PORT, DSW0 }, { 0x0C0004, 0x0C0005, P_PORT, DSW1 },
	{ 0x0C0006, 0x0C0007, P_PORT, TEST }, { 0x0C0008, 0x0C0009, P_DOG, 0 }, { 0x0C000A, 0x0C000B, P_PORT, IN0 }, { 0x0C2000, 0x0C2001, P_WHEEL, 0 },
	{ 0x0C2800, 0x0C280F, P_SPARE, 0 }, { 0x0C4000, 0x0C4001, P_PORT, IN1 }, { 0x0C4000, 0x0C4001, P_CHOICE, 0 }, { 0x0C4002, 0x0C4003, P_CONVERTER, 0 },
	{ 0x100000, 0x103FFF, P_MAPS, 0 }, { 0x120000, 0x12FFFF, P_CHARS, 0 }, { 0x180000, 0x180FFF, P_SPRITES, 0 }, { 0x190000, 0x191FFF, P_SCROLL, 0 }, { 0 },
};
static const struct Place citybombPlaces[] = {
	{ 0x000000, 0x01FFFF, P_ROM, 0 }, { 0x080000, 0x087FFF, P_WORK, 0 }, { 0x0E0000, 0x0E1FFF, P_COLORS, 0 }, { 0x0F0000, 0x0F0001, P_PORT, DSW1 },
	{ 0x0F0002, 0x0F0003, P_PORT, IN2 }, { 0x0F0004, 0x0F0005, P_PORT, IN1 }, { 0x0F0006, 0x0F0007, P_PORT, IN0 }, { 0x0F0008, 0x0F0009, P_PORT, DSW0 },
	{ 0x0F0010, 0x0F0011, P_LATCH, 0 }, { 0x0F0018, 0x0F0019, P_DOG, 0 }, { 0x0F0020, 0x0F0021, P_CONVERTER, 0 }, { 0x0F8000, 0x0F8001, P_LATCHES, 0 },
	{ 0x100000, 0x1BFFFF, P_DATA, 0 }, { 0x200000, 0x20FFFF, P_CHARS, 0 }, { 0x210000, 0x213FFF, P_MAPS, 0 }, { 0x300000, 0x301FFF, P_SCROLL, 0 },
	{ 0x310000, 0x310FFF, P_SPRITES, 0 }, { 0 },
};
static const struct Place nyanpaniPlaces[] = {
	{ 0x000000, 0x01FFFF, P_ROM, 0 }, { 0x040000, 0x047FFF, P_WORK, 0 }, { 0x060000, 0x061FFF, P_COLORS, 0 }, { 0x070000, 0x070001, P_PORT, DSW1 },
	{ 0x070002, 0x070003, P_PORT, IN2 }, { 0x070004, 0x070005, P_PORT, IN1 }, { 0x070006, 0x070007, P_PORT, IN0 }, { 0x070008, 0x070009, P_PORT, DSW0 },
	{ 0x070010, 0x070011, P_LATCH, 0 }, { 0x070018, 0x070019, P_DOG, 0 }, { 0x078000, 0x078001, P_LATCHES, 0 }, { 0x100000, 0x13FFFF, P_DATA, 0 },
	{ 0x200000, 0x203FFF, P_MAPS, 0 }, { 0x210000, 0x21FFFF, P_CHARS, 0 }, { 0x300000, 0x300FFF, P_SPRITES, 0 }, { 0x310000, 0x311FFF, P_SCROLL, 0 }, { 0 },
};

enum Out { O_NONE, O_LOCK_1, O_LOCK_2, O_LOCKS, O_SOUND, O_SOUND_NMI, O_LEVEL_4, O_CHOICE };  // what a line of the first latch is for
enum Beat {                                           // which interrupts there are when
	BEAT_1, BEAT_2,                                   // that level, at the blank
	BEAT_HCRASH,                                      // 1 at the blank, and 2 at the first line
	BEAT_GT,                                          // the same, but the first in every other frame
	BEAT_GX400,                                       // and 4 in the middle, and the sound processor's NMI in the blank
	BEAT_BUBBLE,                                      // 2 at the first line, and 1 with every other; 4 by a timer
};
static const struct Kind {
	const struct Place* places;
	const uint8_t* outs;
	uint8_t levels[2];                                // that the second latch's lowest two lines switch on
	uint8_t beat;
	uint8_t swapped;                                  // the maps' and the scrolls' RAM have the second map first,
	uint8_t colorsFirst;                              // or the tiles' colors before their numbers
	bool words;                                       // a color is one word, and not two bytes
	uint32_t converter;                               // the ADC0804's clock,
	uint8_t busy, busyAt;                             // its line, which is high until a result is there, and the port that has it
}* kind;

static struct {
	uint8_t dots[DOTS];                               // of the tiles and sprites, one to a byte
	const struct ArcMemory* data;
	const struct ArcMemory* diagnostic;
	const struct ArcMemory* bubbles;
	uint32_t levels[32];                              // of a color's five bits
} hw;

// --- The 68000 ---

static void ask(unsigned level) {
	if (small.registers[LEVELS] >> level & 1) {
		smallLevel(MAIN, level, true);
	}
}

static void levelOn(unsigned level, bool on) {
	uint8_t* const all = &small.registers[LEVELS];
	*all = (uint8_t) (on ? *all | 1u << level : *all & ~(1u << level));
	if (!on) {
		smallLevel(MAIN, level, false);
	}
}

static void lock(unsigned slots, bool on) {
	small.registers[LOCKS] = (uint8_t) (on ? small.registers[LOCKS] | slots : small.registers[LOCKS] & ~slots);
	arcCoinLocks(slots, on ? slots : 0);
}

static void outSet(enum Out what, bool on) {
	switch (what) {
	case O_LOCK_1: lock(1, on); break;
	case O_LOCK_2: lock(2, on); break;
	case O_LOCKS: lock(3, on); break;
	case O_SOUND:
		if (on) {
			smallTo(SOUND);
			smallIrqOnce(SOUND);
		}
		break;
	case O_SOUND_NMI:
		smallTo(SOUND);
		smallNmi(SOUND, on);
		break;
	case O_LEVEL_4: levelOn(4, on); break;
	case O_CHOICE: small.registers[CHOICE] = !on; break;
	default: break;
	}
}

static void outsWrite(uint8_t now) {
	unsigned const changed = small.registers[OUTS] ^ now;
	small.registers[OUTS] = now;
	for (unsigned i = 0; i < 8; i++) {
		if (changed >> i & 1) {
			outSet(kind->outs[i], now >> i & 1);
		}
	}
}

static void setsWrite(uint8_t now) {
	small.registers[SETS] = now;
	levelOn(kind->levels[0], now & 1);
	levelOn(kind->levels[1], now & 2);
	smallHw.turnX = now & 4, smallHw.turnY = now & 8;
}

static uint8_t withLine(uint8_t all, unsigned n, unsigned data) {
	return (uint8_t) ((all & ~(1u << n)) | (data & 1) << n);
}

static uint8_t converted(void) {                      // what is on the converter's input
	switch (small.registers[CHOICE] & 15) {
	case 0x0: case 0xC: return smallPort(ACCEL);
	case 0x1: case 0xD: return smallPort(WHEEL);
	default: return 0xFF;
	}
}

static void converterTo(void) {
	adc0804To(&board.converter, (int64_t) smallCycles(MAIN), converted());
}

static uint16_t wheelRead(void) {
	enum { BRAKE = 0x20, GAS = 0x40 };
	uint8_t const pedals = smallPort(IN3);
	return (uint16_t) ((pedals & BRAKE ? 0x0300 : 0) | (pedals & GAS ? 0xF000 : 0) | (smallPort(WHEEL) & 0x7F));
}

// The controller copies a page of the bubble memory into the RAM that it shares with the 68000. (How long that takes nobody has measured, nor how
// it writes.)
static void bubbleWrite(unsigned at, uint16_t data, uint16_t mask) {
	enum { PAGE = 0x90, PAGE_DATA = 0x80, TO = 0xF00 / 2, PLACE = 0, DO = 1, READ = 1 };
	board.bubble[at] = (uint16_t) ((board.bubble[at] & ~mask) | (data & mask));
	if (at != DO) {
		smallLevel(MAIN, 5, false);
	} else if (board.bubble[DO] == READ) {
		uint32_t const from = (board.bubble[PLACE] & 0x7FFu) * PAGE;
		if (from + PAGE <= hw.bubbles->size) {
			const uint8_t* const page = hw.bubbles->data + from;
			for (unsigned i = 0; i < PAGE_DATA / 2; i++) {
				board.boot[TO + i] = (uint16_t) (page[2 * i] | page[2 * i + 1] << 8);
			}
			board.bubble[PLACE] = (uint16_t) (page[PAGE_DATA] | page[PAGE_DATA + 1] << 8);
		}
		smallLevelOnce(MAIN, 5);
	}
}

static void dotsMake(unsigned at) {
	uint16_t const word = board.chars[at];
	uint8_t* const to = hw.dots + 4 * at;
	to[0] = word >> 12, to[1] = word >> 8 & 15, to[2] = word >> 4 & 15, to[3] = word & 15;
}

static const struct Place* placeOf(uint32_t address, bool writes) {
	for (const struct Place* p = kind->places; p->what; p++) {
		bool const reads = p->what == P_PORT || p->what == P_WHEEL;
		if (address >= p->first && address <= p->last && !(writes ? reads : p->what == P_CHOICE)) {
			return p;
		}
	}
	return NULL;
}

static uint16_t mainRead(uint32_t address, uint16_t mask) {
	(void) mask;
	const struct Place* const p = placeOf(address, false);
	switch (p ? p->what : P_END) {
	case P_PORT:
		if (kind->busy && p->n == kind->busyAt) {
			converterTo();
			return (uint16_t) ((*smallHw.port[p->n] & ~(uint32_t) kind->busy) | (board.converter.ready ? 0 : kind->busy));
		}
		return (uint16_t) *smallHw.port[p->n];
	case P_WHEEL: return smallHw.port[WHEEL] && *smallHw.port[WHEEL] != 0xFFFFFFFF ? wheelRead() : 0;
	case P_SHARED:
		smallTo(SOUND);
		return small.ram[SHARED + (address - p->first) / 2];
	case P_CONVERTER:
		converterTo();
		return adc0804Read(&board.converter);
	case P_BUBBLE: return board.bubble[(address - p->first) / 2];
	default: return 0;
	}
}

static void mainWrite(uint32_t address, uint16_t data, uint16_t mask) {
	const struct Place* const p = placeOf(address, true);
	unsigned const at = p ? (address - p->first) / 2 : 0;
	bool const low = mask & 0xFF, high = mask & 0xFF00;
	switch (p ? p->what : P_END) {
	case P_CHARS:
		board.chars[at] = (uint16_t) ((board.chars[at] & ~mask) | (data & mask));
		dotsMake(at);
		break;
	case P_COLORS:                                    // (two RAMs of eight bits, both on the lower half)
		board.colors[at] = low ? data & 0xFF : board.colors[at];
		break;
	case P_SHARED:
		smallTo(SOUND);
		small.ram[SHARED + at] = low ? (uint8_t) data : small.ram[SHARED + at];
		break;
	case P_LATCH:
		smallTo(SOUND);
		small.registers[LATCH] = low ? (uint8_t) data : small.registers[LATCH];
		break;
	case P_DOG: smallWatchdog(); break;
	case P_CHOICE:
		converterTo();
		small.registers[CHOICE] = low ? (uint8_t) data : small.registers[CHOICE];
		break;
	case P_SWITCHES:
		if (high) {
			outsWrite(withLine(small.registers[OUTS], at, data >> 8));
		}
		if (low) {
			setsWrite(withLine(small.registers[SETS], at, data));
		}
		break;
	case P_LATCHES:
		if (high) {
			converterTo();
			outsWrite((uint8_t) (data >> 8));
		}
		if (low) {
			setsWrite((uint8_t) data);
		}
		break;
	case P_CONVERTER:
		converterTo();
		adc0804Start(&board.converter, (int64_t) smallCycles(MAIN), (int64_t) ADC0804_CLOCKS * smallHw.machine->cpus[MAIN].hertz / kind->converter);
		break;
	case P_BUBBLE: bubbleWrite(at, data, mask); break;
	default: break;
	}
}

static void line(unsigned n) {
	enum { TIMER = 72 };
	bool const other = small.odd, blank = n == BLANK, first = n == 0;
	uint8_t const beat = kind->beat;
	if (blank && (beat == BEAT_1 || beat == BEAT_HCRASH || ((beat == BEAT_GT || beat == BEAT_GX400) && other))) {
		ask(1);
	}
	if (beat == BEAT_2 ? blank : beat != BEAT_1 && first) {
		ask(2);
	}
	if (beat == BEAT_GX400 && n == MIDDLE) {
		ask(4);
	}
	if (beat == BEAT_GX400 && (blank || n == FIRST)) {
		smallNmi(SOUND, blank);
	}
	if (beat == BEAT_BUBBLE) {
		if (first && other) {
			ask(1);
		}
		if (++board.lines >= TIMER) {                 // (its counter doesn't begin anew with a picture)
			board.lines = 0;
			ask(4);
		}
	}
}

// --- The sound side of the first of them: two PSGs, the second of which drives the 005289's pins, and on some a chip that speaks out of a RAM ---

enum { SECOND_PSG, FIRST_PSG, WAVES, SPEECH };
enum { LD_1 = 0x1000, LD_2 = 0x2000 };

static uint8_t timerIn(unsigned port) {
	bool const busy = smallHw.machine->chips[SPEECH].kind == SMALL_S_VLM && smallSoundRead(SPEECH, 0);
	return port ? 0xFF : (uint8_t) (0xD0 | (smallCycles(SOUND) / 512 & 15) | (busy ? 0x20 : 0));
}

static void wavesOut(unsigned port, uint8_t data) {
	smallSoundWrite(WAVES, port, data);
}

static uint8_t oldRead(uint16_t address) {
	switch (address) {
	case 0xE001: return small.registers[LATCH];
	case 0xE086: return smallSoundRead(FIRST_PSG, 1);
	case 0xE205: return smallSoundRead(SECOND_PSG, 1);
	default: return 0;
	}
}

static void speechLines(unsigned now, uint8_t data) {
	enum { TAKES = 0x08, ST = 0x20, RST = 0x40 };
	if (~now & small.registers[SPEECH_LINES] & TAKES) {
		smallSoundWrite(SPEECH, 0, data);
	}
	smallSoundWrite(SPEECH, 1, (now & ST) != 0);
	smallSoundWrite(SPEECH, 2, (now & RST) != 0);
	small.registers[SPEECH_LINES] = (uint8_t) now;
}

static void oldWrite(uint16_t address, uint8_t data) {
	enum { FILTERS = 0xE007, CAPACITOR = 0x800, SPEECH_BITS = 0x78 };
	if ((address & 0xF000) == 0xA000) {
		smallSoundWrite(WAVES, LD_1 | (address & 0xFFF), data);
	} else if ((address & 0xF000) == 0xC000) {
		smallSoundWrite(WAVES, LD_2 | (address & 0xFFF), data);
	} else if ((address & FILTERS) == FILTERS) {
		// Only its address counts, as for the speech chip's lines. (MAME doesn't look at it on nemesis and konamigt, and never has a capacitor there.)
		bool const on = (address & CAPACITOR) && !(arcMameLike && kind->places == nemesisPlaces);
		for (unsigned i = 0; i < 3; i++) {
			smallSoundFilter(SECOND_PSG, i, on);
		}
	} else if ((address & ~SPEECH_BITS) == 0xE000 && smallHw.machine->chips[SPEECH].kind == SMALL_S_VLM) {
		speechLines(address & SPEECH_BITS, data);
	}
	switch (address) {
	case 0xE003: smallSoundWrite(WAVES, 2, 0); break;
	case 0xE004: smallSoundWrite(WAVES, 3, 0); break;
	case 0xE005: smallSoundWrite(SECOND_PSG, 0, data); break;
	case 0xE006: smallSoundWrite(FIRST_PSG, 0, data); break;
	case 0xE106: smallSoundWrite(FIRST_PSG, 1, data); break;
	case 0xE405: smallSoundWrite(SECOND_PSG, 1, data); break;
	default: break;
	}
}

// --- And of the later ones: a chip with an FM voice, a 007232, and one that speaks or an SCC ---

enum { FM, PCM, THIRD };

static void volumeOut(unsigned port, uint8_t data) {
	(void) port;
	smallSoundVolume(PCM, 0, (uint8_t) ((data >> 4) * 0x11), 0);
	smallSoundVolume(PCM, 1, 0, (uint8_t) ((data & 15) * 0x11));
}

static uint8_t salamandRead(uint16_t address) {
	if ((address & 0xFFF0) == 0xB000 && (address & 15) < 14) {
		return smallSoundRead(PCM, address & 15);
	}
	switch (address) {
	case 0xA000: return small.registers[LATCH];
	case 0xC000: case 0xC001: return smallSoundRead(FM, address & 1);
	case 0xE000: return smallHw.machine->chips[THIRD].kind == SMALL_S_VLM ? smallSoundRead(THIRD, 0) : 0;
	default: return 0;
	}
}

static void salamandWrite(uint16_t address, uint8_t data) {
	bool const speaks = smallHw.machine->chips[THIRD].kind == SMALL_S_VLM;
	if ((address & 0xFFF0) == 0xB000 && (address & 15) < 14) {
		smallSoundWrite(PCM, address & 15, data);
	} else if ((address & 0xFFFE) == 0xC000) {
		smallSoundWrite(FM, address & 1, data);
	} else if (address == 0xD000 && speaks) {
		smallSoundWrite(THIRD, 0, data);
	} else if (address == 0xF000 && speaks) {
		smallSoundWrite(THIRD, 2, data & 1);
		smallSoundWrite(THIRD, 1, data >> 1 & 1);
	}
}

static uint8_t cityRead(uint16_t address) {
	if ((address & 0xFF00) == 0x9800) {
		return smallSoundRead(THIRD, address & 0xFF);
	}
	if ((address & 0xFFF0) == 0xB000 && (address & 15) < 14) {
		return smallSoundRead(PCM, address & 15);
	}
	return (address & 0xFFFE) == 0xA000 ? smallSoundRead(FM, address & 1) : address == 0xD000 ? small.registers[LATCH] : 0;
}

static void cityWrite(uint16_t address, uint8_t data) {
	if ((address & 0xFF00) == 0x9800) {
		smallSoundWrite(THIRD, address & 0xFF, data);
	} else if ((address & 0xFFF0) == 0xB000 && (address & 15) < 14) {
		smallSoundWrite(PCM, address & 15, data);
	} else if ((address & 0xFFFE) == 0xA000) {
		smallSoundWrite(FM, address & 1, data);
	} else if (address == 0xC000) {
		smallSoundBanks(PCM, data & 3, data >> 2 & 3);
	}
}

// --- The picture ---

// Two maps of 64 x 32 tiles, which each line can move sideways, and each column of a map up or down. A tile says which of four depths it has: the
// maps' parts are drawn one after the other, the second map's before the first one's, and those of every other depth hide the sprites.
struct Column {                                       // eight dots of a line
	const uint8_t* dots;
	uint16_t color;
	uint8_t depth;
	bool all, turned;                                 // no dot is clear; from right to left
};
enum { SEEN_COLUMNS = WIDTH / 8 + 1, HIDES = 2, SHOWS = 1 };

static unsigned columnsOf(struct Column* c, unsigned n, unsigned line, unsigned x) {
	enum { TILES = 64, X_HIGH = 0x100, Y_AT = 0x780, Y_COLUMNS = 0x40 };
	unsigned const other = kind->swapped, shift = smallHw.turnX ? TILES / 2 : 0;
	const uint16_t* const ys = board.scroll + Y_AT + ((n ^ other ^ 1) * Y_COLUMNS);
	const uint16_t* const numbers = board.maps[(n ^ other) + (kind->colorsFirst ? 2 : 0)];
	const uint16_t* const colors = board.maps[(n ^ other) + (kind->colorsFirst ? 0 : 2)];
	unsigned depths = 0;
	for (unsigned i = 0; i < SEEN_COLUMNS; i++, c++) {
		unsigned const column = (x / 8 + i) % TILES, y = (line + ys[(column + shift) % TILES]) & 0xFF, at = y / 8 * TILES + column;
		uint16_t const number = numbers[at], color = colors[at];
		unsigned const row = number & 0x800 ? 7 - y % 8 : y % 8;
		c->dots = number & 0xF800 ? hw.dots + (number & 0x7FF) * 64 + row * 8 : NULL;
		c->color = (uint16_t) ((color & 0x7F) << 4), c->turned = color & 0x80;
		c->all = !(number & 0x2000) || (number & 0xC000) == 0x4000;
		bool const hides = number & 0x1000;
		c->depth = (uint8_t) (hides | (hides || (number & 0x4000)) << 1);
		depths |= c->dots ? 1u << c->depth : 0;
	}
	return depths;
}

static void columnsDraw(struct KonamiPicture* p, int y, const struct Column* c, unsigned fine, unsigned depth) {
	uint16_t* const dots = p->dots + (size_t) y * (size_t) p->width;
	uint8_t* const marks = p->marks + (size_t) y * (size_t) p->width;
	uint8_t const mark = depth & 1 ? HIDES : SHOWS;
	for (int left = -(int) fine; left < WIDTH; left += 8, c++) {
		if (!c->dots || c->depth != depth) {
			continue;
		}
		for (int i = left < 0 ? -left : 0; i < 8 && left + i < WIDTH; i++) {
			uint8_t const dot = c->dots[c->turned ? 7 - i : i];
			if (dot || c->all) {
				dots[left + i] = c->color | dot, marks[left + i] |= mark;
			}
		}
	}
}

// Of the two bits that turn the picture one turns the maps from left to right, and the sprites both ways; the other one only the maps, from top to
// bottom. A game can have its maps upside down all the time and set just this one: then the sprites, and the lines' places in the memory of the
// scrolls, stand the other way round to the maps. (The whole picture is turned at its end.)
static bool apart(void) {
	return smallHw.turnX != smallHw.turnY;
}

static void mapsShow(struct KonamiPicture* p) {
	enum { TURNED = -0x107, X_HIGH = 0x100, X_AT = 0x200 };
	static struct Column columns[2][SEEN_COLUMNS];
	for (int y = p->from; y < p->to; y++) {
		unsigned const line = (unsigned) (y + p->top), at = apart() ? 0xFF - line : line;
		unsigned depths[2], fine[2];
		for (unsigned n = 0; n < 2; n++) {
			const uint16_t* const xs = board.scroll + (n ^ kind->swapped) * X_AT;
			unsigned const x = (unsigned) ((xs[at] & 0xFF) + (xs[X_HIGH + at] & 1) * 0x100 + (smallHw.turnX ? TURNED : 0)) & 0x1FF;
			fine[n] = x % 8, depths[n] = columnsOf(columns[n], n, line, x);
		}
		for (unsigned depth = 0; depth < 4; depth += 2) {
			for (int n = 1; n >= 0; n--) {
				for (unsigned i = depth; i < depth + 2; i++) {
					if (depths[n] >> i & 1) {
						columnsDraw(p, y, columns[n], fine[n], i);
					}
				}
			}
		}
	}
}

static void spriteDraw(struct KonamiPicture* p, const struct KonamiClip* clip, const uint16_t* s) {
	static const uint8_t sizes[8][2] = { { 32, 32 }, { 16, 32 }, { 32, 16 }, { 64, 64 }, { 8, 8 }, { 16, 8 }, { 8, 16 }, { 16, 16 } };
	enum { UNIT = 128, FULL = 0x80 };                 // dots to a sprite's number, and the zoom at which it has its own size
	unsigned const how = s[1], color = s[4];
	unsigned const number = (!(s[2] & 0xFF00) && (s[3] & 0xFF00) != 0xFF00 ? s[3] : s[3] & 0xFF) + ((color & 0xC0) << 2);
	unsigned const zoom = (s[2] & 0xFF) | (how & 0xC0) << 2;
	if (((s[2] & 0xFF) == 0xFF && !number) || !zoom) {
		return;
	}
	unsigned const width = sizes[how >> 3 & 7][0], height = sizes[how >> 3 & 7][1], size = width * height;
	uint32_t const scale = (FULL << 16) / zoom + 0x02AB;
	int const across = (int) ((scale * width + 0x8000) >> 16), down = (int) ((scale * height + 0x8000) >> 16);
	int x = (int) (s[5] & 0xFF) - (color & 1 ? 0x100 : 0), y = s[6] & 0xFF;
	if (arcMameLike) {                                // (it rounds a sprite's size down to find its place in a picture that is turned, but not to draw it)
		x += smallHw.turnX ? (int) (scale * width >> 16) - across : 0;
		y += smallHw.turnY && !apart() ? (int) (scale * height >> 16) - down : 0;
	}
	struct KonamiStamp const stamp = { .dots = hw.dots + number * UNIT / size % (DOTS / size) * size, .columns = (uint8_t) width, .rows = (uint8_t) height,
		.color = (color & 0x1E) << 3, .under = 1u << HIDES | 1u << (HIDES | SHOWS), .last = 15, .turnX = how & 1, .turnY = !(color & 0x20) == apart() };
	int const tall = arcMameLike && smallHw.turnX ? (int) (scale * height >> 16) : down;
	konamiStamp(p, clip, &stamp, x, apart() ? 0x100 - tall - y : y, across, down);
}

static void spritesShow(struct KonamiPicture* p) {    // those with the highest number in front, and of equal ones the last
	enum { WORDS = 8, COUNT = LIST / WORDS };
	struct KonamiClip const clip = konamiClip(p);
	uint8_t next[COUNT], last[256];
	uint8_t used[256] = { 0 };
	for (unsigned i = 0; i < COUNT; i++) {
		uint8_t const depth = (uint8_t) board.sprites[i * WORDS];
		next[i] = last[depth], used[depth] |= used[depth] ? 2 : 1;
		next[i] = used[depth] == 1 ? (uint8_t) i : next[i];  // (the first of a depth is its own next)
		last[depth] = (uint8_t) i;
	}
	for (int depth = 255; depth >= 0; depth--) {
		if (used[depth]) {
			unsigned i = last[depth];
			spriteDraw(p, &clip, board.sprites + i * WORDS);
			for (; next[i] != i; i = next[i]) {
				spriteDraw(p, &clip, board.sprites + next[i] * WORDS);
			}
		}
	}
}

static void show(struct KonamiPicture* p) {
	konamiPictureFill(p, 0);
	mapsShow(p);
	spritesShow(p);
}

static void colors(uint32_t* to) {
	static uint16_t words[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		uint16_t const color = board.colors[i];
		if (kind->words) {
			to[i] = hw.levels[color & 31] << 16 | hw.levels[color >> 5 & 31] << 8 | hw.levels[color >> 10 & 31];
		} else {
			words[i] = (uint16_t) (board.colors[2 * i] << 8 | (board.colors[2 * i + 1] & 0xFF));
		}
	}
	if (!kind->words) {
		konamiColorsBgr(words, COLORS, to);
	}
}

// --- Loading ---

// A color's five bits pull a wire to ground through a resistor each where they are 0, against one of 1 k to the supply; a transistor follows, which
// takes 0.7 V.
static void levelsSet(void) {
	static const double ohms[5] = { 4700, 2400, 1200, 620, 300 };
	double const supply = 5.0, up = 1000, low = 0.05, lost = 0.7;
	double level[32];
	for (unsigned i = 0; i < 32; i++) {
		double pull = 1 / up, volts = supply / up;
		for (unsigned bit = 0; bit < 5; bit++) {
			pull += i >> bit & 1 ? 0 : 1 / ohms[bit], volts += i >> bit & 1 ? 0 : low / ohms[bit];
		}
		double const out = volts / pull - lost;
		level[i] = (int) ((out > 0 ? out : 0) * 255 / supply + 0.4);  // (MAME's rounding)
	}
	for (unsigned i = 0; i < 32; i++) {
		hw.levels[i] = (uint32_t) ((level[i] - level[0]) * 255 / (level[31] - level[0]) + 0.5);
	}
}

// bs_twinbee's bubble memory is dumped without the two bits that lead each byte and the pages' numbers
static bool bubblesMake(void) {
	enum { PAGES = 0x806, FROM = 0x80, TO = 0x90 };
	const struct ArcMemory* const from = arcMemory("bubblememory_temp");
	struct ArcMemory* const to = arcMemory("bubblememory");
	if (!from || !to || from->size < PAGES * FROM || to->size < PAGES * TO) {
		return false;
	}
	memset(to->data, 0, to->size);
	for (unsigned page = 0; page < PAGES; page++) {
		const uint8_t* const f = from->data + page * FROM;
		uint8_t* const t = to->data + page * TO;
		for (unsigned i = 0; i < FROM; i++) {
			t[i] |= f[i] >> 6, t[i + 1] |= (uint8_t) (f[i] << 2);
		}
		for (unsigned i = 0; i < FROM + 2; i += 2) {
			uint8_t const first = t[i];
			t[i] = t[i + 1], t[i + 1] = first;
		}
		t[FROM + 3] = (uint8_t) (page >> 8), t[FROM + 2] = (uint8_t) page;
	}
	return true;
}

static void map(void) {
	smallHw.turnX = small.registers[SETS] & 4, smallHw.turnY = small.registers[SETS] & 8;
}

static void* memoryOf(enum What what, uint32_t* size) {
	switch (what) {
	case P_WORK: *size = sizeof(board.work); return board.work;
	case P_EXTRA: *size = sizeof(board.extra); return board.extra;
	case P_BOOT: *size = sizeof(board.boot); return board.boot;
	case P_MAPS: *size = sizeof(board.maps); return board.maps;
	case P_SCROLL: *size = sizeof(board.scroll); return board.scroll;
	case P_SPRITES: *size = sizeof(board.sprites); return board.sprites;
	case P_COLORS: *size = sizeof(board.colors); return board.colors;
	case P_CHARS: *size = sizeof(board.chars); return board.chars;
	default: *size = 0; return NULL;
	}
}

static const uint8_t* romOf(enum What what, uint32_t size) {
	const struct ArcMemory* const m = what == P_DATA ? hw.data : hw.diagnostic;
	return what == P_ROM ? smallRom(MAIN, 0, size) : m && m->size >= size ? m->data : NULL;
}

static bool placesLoad(void) {
	for (const struct Place* p = kind->places; p->what; p++) {
		uint32_t const size = p->last + 1 - p->first;
		uint32_t have;
		void* const memory = memoryOf(p->what, &have);
		if (p->what <= P_DIAGNOSTIC) {
			const uint8_t* const rom = romOf(p->what, size);
			if (!rom) {
				return false;
			}
			smallMap16(MAIN, p->first, p->last, rom, NULL);
		} else if (memory && have >= size) {
			bool const apart = p->what == P_CHARS || (p->what == P_COLORS && !kind->words);
			smallMap16(MAIN, p->first, p->last, memory, apart ? NULL : memory);
		}
		if (p->what == P_WORK) {
			arcWork = (struct ArcWork) { (uint8_t*) board.work, size, p->first };
		}
	}
	return true;
}

static void loaded(void) {
	for (unsigned i = 0; i < CHARS; i++) {
		dotsMake(i);
	}
	board.converter.busy &= 1, board.converter.ready &= 1;
	arcCoinLocks(3, small.registers[LOCKS] & 3);
}

static const struct SmallMachine machines[];
static const struct Kind kinds[];

static bool boardLoad(void) {
	const char* const init = arcGame.set->init;
	uint8_t* const ram = small.ram;
	kind = &kinds[smallHw.machine - machines];
	hw.data = arcMemory("maindata"), hw.diagnostic = arcMemory("diagnostic"), hw.bubbles = arcMemory("bubblememory");
	bool const bubbles = kind->beat == BEAT_BUBBLE;
	if (hw.data) {
		arcWordsToHost(hw.data->data, hw.data->size);
	}
	if ((bubbles && !hw.bubbles) || (init && !strcmp(init, "bs_twinbee_init") && !bubblesMake()) || !placesLoad()) {
		return false;
	}
	bool const shares = smallHw.machine->cpus[SOUND].read == oldRead && kind->places != nemesisPlaces;
	uint32_t const size = shares ? 0x2000 : smallHw.machine->cpus[SOUND].read == oldRead ? 0x4000 : 0x8000;
	const uint8_t* const program = smallRom(SOUND, 0, size);
	if (!program) {
		return false;
	}
	smallMap(SOUND, 0, size - 1, program, NULL);
	if (shares) {
		smallMap(SOUND, 0x4000, 0x7FFF, ram + SHARED, ram + SHARED);
		smallSoundMemory(SPEECH, ram + SOUND_RAM, SOUND_RAM_SIZE);
	}
	unsigned const at = shares || size == 0x8000 ? 0x8000 : 0x4000;
	smallMap(SOUND, at, at + SOUND_RAM_SIZE - 1, ram + SOUND_RAM, ram + SOUND_RAM);
	levelsSet();
	arcStatePart(&board, sizeof(board), NULL);
	arcWatched[0] = (struct ArcWork) { (uint8_t*) board.work, sizeof(board.work), 0 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.chars, sizeof(board.chars), 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.maps, sizeof(board.maps), 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.scroll, 0x1000, 0 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.sprites, 0x1000, 0 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.colors, sizeof(board.colors), 0 };
	arcWatched[6] = (struct ArcWork) { ram + SOUND_RAM, SOUND_RAM_SIZE, 0 };
	return true;
}

static void power(void) {
	enum { BOOT = 0x1E0, COPIED = 0x240 };
	memset(&board, 0, sizeof(board));
	memset(hw.dots, 0, sizeof(hw.dots));
	if (kind->beat == BEAT_BUBBLE) {                  // The controller lets the 68000 go when it has copied the first program, and says so here.
		memcpy(board.boot, smallRom(MAIN, 0, BOOT), BOOT);
		board.bubble[3] = COPIED;
	}
}

static void reset(void) {
	smallHw.turnX = smallHw.turnY = false;
	board.lines = 0;
	arcCoinLocks(3, 0);
}

// --- The machines ---

static const uint8_t nemesisOuts[8] = { O_LOCKS, O_NONE, O_SOUND };
static const uint8_t konamigtOuts[8] = { O_LOCK_2, O_LOCK_1, O_SOUND };
static const uint8_t gx400Outs[8] = { O_LOCK_1, O_LOCK_2, O_SOUND, O_NONE, O_NONE, O_NONE, O_NONE, O_LEVEL_4 };
static const uint8_t bubbleOuts[8] = { O_LOCK_1, O_LOCK_2, O_SOUND, O_NONE, O_SOUND_NMI, O_NONE, O_NONE, O_LEVEL_4 };
static const uint8_t salamandOuts[8] = { O_NONE, O_LOCK_1, O_LOCK_2, O_SOUND };
static const uint8_t citybombOuts[8] = { O_NONE, O_LOCK_1, O_LOCK_2, O_SOUND, O_CHOICE };

// Each output of the second PSG has 1 k after its own 356 ohms, 10 k to ground and a capacitor of 33 nF that can be switched to it.
#define PSGS { .kind = SMALL_S_PSG, .hertz = PSG_HERTZ, .gain = 1.0, .out = wavesOut, .ohms = 1356.0 * 10000 / 11356, .farads = { 33e-9 } }, \
	{ .kind = SMALL_S_PSG, .hertz = PSG_HERTZ, .gain = 0.2, .tied = true, .in = timerIn }
#define WAVES_AT(level) { .kind = SMALL_S_WAVES, .hertz = SOUND_HERTZ, .gain = level, .rom = "k005289" }
#define RAM_SPEECH { .kind = SMALL_S_VLM, .hertz = SOUND_HERTZ, .gain = 0.7 }
#define ROM_SPEECH(level) { .kind = SMALL_S_VLM, .hertz = SOUND_HERTZ, .gain = level, .rom = "vlm", .most = 0x4000 }
#define SAMPLES(level) { .kind = SMALL_S_PCM, .hertz = SOUND_HERTZ, .gain = level, .rom = "k007232", .out = volumeOut }
#define END { .kind = SMALL_S_END }
static const struct SmallChip nemesisChips[] = { PSGS, WAVES_AT(0.35), END };
static const struct SmallChip konamigtChips[] = { PSGS, WAVES_AT(0.6), END };
static const struct SmallChip gx400Chips[] = { PSGS, WAVES_AT(0.35), RAM_SPEECH, END };
static const struct SmallChip rf2Chips[] = { PSGS, WAVES_AT(0.6), RAM_SPEECH, END };
static const struct SmallChip salamandChips[] = {
	{ .kind = SMALL_S_OPM, .hertz = SOUND_HERTZ, .gain = 1.2, .sides = true, .swapped = true }, SAMPLES(0.08), ROM_SPEECH(2.5), END,
};
static const struct SmallChip blkpnthrChips[] = { { .kind = SMALL_S_OPM, .hertz = SOUND_HERTZ, .gain = 1.0, .sides = true }, SAMPLES(0.1), END };
static const struct SmallChip hcrashChips[] = { { .kind = SMALL_S_OPM, .hertz = SOUND_HERTZ, .gain = 0.5, .sides = true }, SAMPLES(0.1), ROM_SPEECH(2.0), END };
static const struct SmallChip cityChips[] = {
	{ .kind = SMALL_S_OPL, .hertz = SOUND_HERTZ, .gain = 1.0 }, SAMPLES(0.3), { .kind = SMALL_S_SCC, .hertz = SOUND_HERTZ, .gain = 0.38 }, END,
};

#define MACHINE .hertz = SMALL_HERTZ_18, .width = WIDTH, .first = FIRST, .seen = BLANK - FIRST, .ram = RAM_ALL, .dogWaits = true, \
	.ports = { "IN0", "IN1", "IN2", "IN3", "DSW0", "DSW1", "TEST", "WHEEL", "ACCEL" }, \
	.load = boardLoad, .power = power, .reset = reset, .map = map, .line = line, .colors = colors, .show = show, .loaded = loaded
#define MAIN_CPU(speed) { .kind = SMALL_68000, .hertz = speed, .rom = "maincpu", .read16 = mainRead, .write16 = mainWrite }
#define OLD { MAIN_CPU(MAIN_HERTZ), { .kind = SMALL_Z80, .hertz = SLOW_HERTZ, .rom = "audiocpu", .read = oldRead, .write = oldWrite } }
#define NEW(speed) { MAIN_CPU(speed), { .kind = SMALL_Z80, .hertz = SOUND_HERTZ, .rom = "audiocpu", .read = salamandRead, .write = salamandWrite } }
#define CITY { MAIN_CPU(MAIN_HERTZ), { .kind = SMALL_Z80, .hertz = SOUND_HERTZ, .rom = "audiocpu", .read = cityRead, .write = cityWrite } }

static const struct SmallMachine machines[] = {
	{ .name = "nemesis", MACHINE, .chips = nemesisChips, .cpus = OLD },
	{ .name = "konamigt", MACHINE, .chips = konamigtChips, .cpus = OLD },
	{ .name = "gx400", MACHINE, .chips = gx400Chips, .cpus = OLD },
	{ .name = "gradius", MACHINE, .chips = gx400Chips, .cpus = OLD },
	{ .name = "rf2_gx400", MACHINE, .chips = rf2Chips, .cpus = OLD },
	{ .name = "bubsys", MACHINE, .chips = gx400Chips, .cpus = OLD },
	{ .name = "bs_gradius", MACHINE, .chips = gx400Chips, .cpus = OLD },
	{ .name = "bs_rf2", MACHINE, .chips = rf2Chips, .cpus = OLD },
	{ .name = "salamand", MACHINE, .chips = salamandChips, .cpus = NEW(MAIN_HERTZ) },
	{ .name = "blkpnthr", MACHINE, .chips = blkpnthrChips, .cpus = NEW(MAIN_HERTZ) },
	{ .name = "hcrash", MACHINE, .chips = hcrashChips, .cpus = NEW(HCRASH_HERTZ) },
	{ .name = "citybomb", MACHINE, .chips = cityChips, .cpus = CITY },
	{ .name = "nyanpani", MACHINE, .chips = cityChips, .cpus = CITY },
};
enum { MACHINES = sizeof(machines) / sizeof(machines[0]) };
static const struct Kind kinds[MACHINES] = {
	{ nemesisPlaces, nemesisOuts, { 1, 0 }, BEAT_1, 0, 0, true, 0, 0, 0 },
	{ nemesisPlaces, konamigtOuts, { 2, 1 }, BEAT_GT, 0, 0, true, 0, 0, 0 },
	{ gx400Places, gx400Outs, { 2, 1 }, BEAT_GX400, 0, 0, true, 0, 0, 0 },
	{ gradiusPlaces, gx400Outs, { 2, 1 }, BEAT_GX400, 0, 0, true, 0, 0, 0 },
	{ rf2Places, gx400Outs, { 2, 1 }, BEAT_GX400, 0, 0, true, 0, 0, 0 },
	{ bubblePlaces, bubbleOuts, { 2, 1 }, BEAT_BUBBLE, 0, 0, true, 0, 0, 0 },
	{ bubbleGradiusPlaces, bubbleOuts, { 2, 1 }, BEAT_BUBBLE, 0, 0, true, 0, 0, 0 },
	{ bubbleRf2Places, bubbleOuts, { 2, 1 }, BEAT_BUBBLE, 0, 0, true, 0, 0, 0 },
	{ salamandPlaces, salamandOuts, { 1, 2 }, BEAT_1, 1, 0, false, 0, 0, 0 },
	{ blkpnthrPlaces, salamandOuts, { 2, 1 }, BEAT_2, 0, 1, false, 0, 0, 0 },
	{ hcrashPlaces, salamandOuts, { 2, 1 }, BEAT_HCRASH, 1, 0, false, ADC_HCRASH_HERTZ, 0x40, IN1 },
	{ citybombPlaces, citybombOuts, { 1, 2 }, BEAT_1, 0, 0, false, ADC_CITY_HERTZ, 0x80, IN2 },
	{ nyanpaniPlaces, salamandOuts, { 1, 2 }, BEAT_1, 0, 0, false, 0, 0, 0 },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, MACHINES, problem, size);
}

const struct ArcBoard nemesisBoard = { "Konami nemesis", load, smallUnload, smallPower, smallFrame, smallMode };
