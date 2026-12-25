/* Copyright (c) Manuel Abadia, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's gaelco/splash.cpp and gaelco/splash_v.cpp (BSD-3-Clause). */

// Gaelco's board of 1992 whose pictures are painted dot by dot, and what another maker made of it: a 68000, 256 lines of 512 dots with two maps and
// objects over them, and a Z80 with a YM3812 and an MSM5205, with a YM2203, or with two MSM5205s and a chip that the program asks for numbers.

#include "splash.h"
#include "../dac.h"
#include "../eeprom.h"
#include "../msm5205.h"
#include "../tiles.h"
#include "../ym2203.h"
#include "../ym3812.h"

#include <stdio.h>
#include <string.h>

enum {
	TICKS_FRAME = 2000000, CPU_HERTZ = 12000000, STROKES_HERTZ = 3840,
	RAM = 0x8000, PIXELS = 0x20000, VIDEO = 0x1000, OBJECTS = 0x1000, COLORS = 0x800, SOUND_RAM = 0x1000, SOUND_BANK = 0x8000,  // words, and bytes
	FRONT = 0x000, BACK = 0x800, PLACES = 0xC00,           // of the video memory: the maps, and how far down they are
	TOP = 16, HEIGHT = 240, WIDEST = 384, PIXEL_COLORS = 0x300,
	CAPTURE = 6, VOICES = 2,
};
enum Kind { PAINTED, COPIED, ASKED, BALL };                // (the last is like the one before it, but for its bus and a cipher)

static struct {
	struct Arc68k cpu;
	struct ArcZ80 sound;
	struct ArcClock clock, soundClock, voiceClock, strokeClock;
	struct Ym3812 opl;
	struct Ym2203 opn;
	struct ArcDac dac;
	struct Voice {
		int64_t next;                                      // when it takes its next nibble, in its clocks
		struct Msm5205 chip;
		int16_t level;
		uint8_t data, second, asks, spare;                 // the byte it plays; its second half comes next; the Z80 wants to know when it is through
	} voice[VOICES];
	int64_t stroke;                                        // the next of the Z80's regular NMIs
	uint16_t ram[RAM], pixels[PIXELS], video[VIDEO], objects[OBJECTS], shades[COLORS], more[0x800];
	uint16_t painted;                                      // how the dots' colors are to be read
	uint16_t turns;
	uint8_t soundRam[SOUND_RAM];
	uint8_t command, waiting, soundBank, blank;            // the byte for the Z80 and whether it waits; ... the blank's interrupt is asked for
	uint8_t quiet, through;                                // the voice is held in reset; a bit for each voice that wants another byte
	uint8_t number[3];                                     // of the chip that is asked: what it adds to, and what it was given
	uint8_t late;
	uint8_t spare[2];
} board;
static struct {
	enum Kind kind;
	uint32_t base;                                         // ticks a second
	unsigned left, width, sample, shift;                   // ... the Z80's cycles to a sample of the output, where an object's color is in its word
	const uint32_t* port[5];
	const struct ArcMemory* sounds;
	struct ArcTiles small, large;
} hw;
static struct Eeprom eeprom;
static struct Arc68kBus bus;
static struct ArcZ80Bus soundBus;
static struct ArcStream fm, notes, said;

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static int32_t microseconds(void) {
	return (int32_t) (now() / (hw.base / 1000000));
}

// --- The sound ---

static void chipTo(int64_t cycle) {
	if (hw.kind == PAINTED) {
		ym3812To(&board.opl, cycle, &fm);
	} else if (hw.kind == COPIED) {
		ym2203To(&board.opn, cycle, &fm, &notes);
	}
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static void soundBankSet(void) {
	uint32_t const at = (hw.kind == COPIED ? 0x10000 : 0) + board.soundBank * (uint32_t) SOUND_BANK;
	arcZ80Map(&soundBus, 0x8000, 0xFFFF, at + SOUND_BANK <= hw.sounds->size ? hw.sounds->data + at : NULL, NULL);
}

static void soundIrq(void) {                               // (COPIED's: the chip's own, or the blank's, which goes first)
	board.sound.irq = ym2203Irq(&board.opn) || board.blank;
	board.sound.vector = board.blank ? 0xDF : 0xCF;
}

static void eventNext(void) {
	int64_t next = INT64_MAX;
	if (hw.kind == COPIED) {
		next = ym2203Next(&board.opn);
	} else {
		uint64_t at = arcTicks(&board.voiceClock, board.voice[0].next);
		uint64_t const other = hw.kind == PAINTED ? arcTicks(&board.strokeClock, board.stroke) : arcTicks(&board.voiceClock, board.voice[1].next);
		at = other < at ? other : at;
		next = arcCycleFrom(&board.soundClock, (int64_t) at);
	}
	board.sound.event = next;
}

// The first half of a byte has gone out when the second is due. Without a new byte the last one's zeros go on.
static void voiceTakes(unsigned n) {
	struct Voice* const v = &board.voice[n];
	unsigned const nibble = v->data >> 4;
	bool const plays = hw.kind == PAINTED || v->asks || v->second;
	if (plays) {
		v->data = (uint8_t) (v->data << 4), v->second ^= 1;
		if (hw.kind != PAINTED && !v->second) {
			board.through |= (uint8_t) (1u << n);
			board.sound.irq = 1;
		}
	}
	v->spare = plays ? (uint8_t) nibble : v->spare;        // (the chip goes on with the last one it was given)
	if (n == 0 && board.quiet) {
		msm5205Reset(&v->chip);
		v->level = 0;
	} else {
		v->level = (int16_t) msm5205Next(&v->chip, v->spare);
	}
}

static void soundEvent(int64_t cycle) {
	if (hw.kind == COPIED) {
		chipTo(cycle);
		soundIrq();
		eventNext();
		return;
	}
	arcDacTo(&board.dac, hw.sample, cycle, &said);
	for (unsigned n = 0; n < (hw.kind == PAINTED ? 1 : VOICES); n++) {
		if (arcCycleFrom(&board.soundClock, (int64_t) arcTicks(&board.voiceClock, board.voice[n].next)) <= cycle) {
			voiceTakes(n);
			board.voice[n].next += n ? 96 : 48;
		}
	}
	if (hw.kind == PAINTED && arcCycleFrom(&board.soundClock, (int64_t) arcTicks(&board.strokeClock, board.stroke)) <= cycle) {
		board.sound.nmi = 1;
		board.stroke++;
	}
	int16_t const level = (int16_t) ((board.voice[0].level + board.voice[1].level) * 8);
	arcDacLevels(&board.dac, level, level);
	eventNext();
}

static uint8_t commandRead(void) {
	if (hw.kind != COPIED) {
		board.waiting = 0;
		board.sound.irq = hw.kind == PAINTED ? 0 : board.sound.irq;
	}
	return board.command;
}

static uint8_t soundRead(uint16_t at) {
	if (hw.kind != PAINTED) {
		return 0;
	} else if (at == 0xE800) {
		return commandRead();
	} else if ((at & 0xFFFE) == 0xF000) {
		chipTo(arcZ80Now());
		return ym3812Read(&board.opl, at & 1);
	}
	return 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (hw.kind != PAINTED) {
		return;
	} else if (at == 0xD800) {
		board.voice[0].data = data;
	} else if (at == 0xE000) {
		board.quiet = !(data & 1);
	} else if ((at & 0xFFFE) == 0xF000) {
		chipTo(arcZ80Now());
		ym3812Write(&board.opl, at & 1, data);
	}
}

static uint8_t soundIn(uint16_t port) {
	port &= 0xFF;
	if (hw.kind == PAINTED) {
		return 0;
	} else if (hw.kind != COPIED) {
		return port == 3 ? commandRead() : port == 4 ? (uint8_t) ~board.through : 0;
	} else if ((port & 0xFE) == 0x10) {
		int64_t const at = arcZ80Now();
		chipTo(at);
		return ym2203Read(&board.opn, port & 1, at);
	}
	return port == 0x70 ? commandRead() : port >= 0x20 && port < 0x24 ? 0xFF : 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (port == 2 && hw.kind != COPIED) {
		board.soundBank = data & 15;
		soundBankSet();
	} else if (port < 2 && hw.kind != COPIED) {
		board.voice[port].data = data, board.voice[port].second = 0;
		board.through &= (uint8_t) ~(1u << port);
	} else if (port == 6 || port == 7) {
		board.voice[port & 1].asks |= hw.kind != COPIED;   // (any byte: MAME takes them all for a yes)
	} else if (hw.kind != COPIED) {
		return;
	} else if ((port & 0xFE) == 0x10) {
		int64_t const at = arcZ80Now();
		chipTo(at);
		ym2203Write(&board.opn, port & 1, data, at);
		soundIrq();
		eventNext();
	} else if (port == 0x31) {
		board.soundBank = data & 15;
		soundBankSet();
	} else if (port == 0x37) {
		board.blank = 0;
		soundIrq();
	} else if (port == 0x40) {
		board.waiting = 0;
	}
}

static void soundAcknowledge(void) {
	board.sound.irq = hw.kind == PAINTED || hw.kind == COPIED ? board.sound.irq : 0;
}

static void commandWrite(uint8_t data) {
	soundTo(now());
	if (hw.kind == PAINTED) {
		board.sound.irq = 1;
	} else {
		board.sound.nmi |= !board.waiting;
	}
	board.command = data, board.waiting = 1;
}

// --- The chip that is asked for numbers ---

enum How { ADDS, ZERO, FIRST, SECOND };                    // to the number it has, or what it begins again with
static uint16_t numberAsked(uint32_t at) {
	static struct {
		uint32_t at;
		uint8_t how, by;
	} const answers[] = {
		{ 0x107060, FIRST, 0 }, { 0x10727C, ADDS, 0x13 }, { 0x1074F2, ADDS, 0x22 }, { 0x1076AE, ADDS, 0x44 }, { 0x107762, ADDS, 0x6A },
		{ 0x110026, ZERO, 0 }, { 0x11024A, ADDS, 0x03 }, { 0x1104C2, ADDS, 0x08 }, { 0x110644, ADDS, 0x12 }, { 0x110736, ADDS, 0x70 },
		{ 0x100020, SECOND, 0 }, { 0x100246, ADDS, 0x00 }, { 0x1004AE, ADDS, 0x00 }, { 0x100624, ADDS, 0x00 }, { 0x10072A, ADDS, 0x00 },
		{ 0x104A74, ZERO, 0 }, { 0x10482E, ADDS, 0x12 }, { 0x104CEE, ADDS, 0x04 }, { 0x104E96, ADDS, 0x37 }, { 0x104F58, ADDS, 0x77 }, { 0x12708A, ZERO, 0 },
		{ 0x12728A, ADDS, 0x01 }, { 0x127516, ADDS, 0x02 }, { 0x1276C6, ADDS, 0x03 }, { 0x127774, ADDS, 0x00 }, { 0x1700D6, ZERO, 0 },
		{ 0x1702C4, ADDS, 0x00 }, { 0x17054E, ADDS, 0x7C }, { 0x170702, ADDS, 0x30 }, { 0x17078E, ADDS, 0x28 }, { 0x1770F2, ZERO, 0 },
		{ 0x177340, ADDS, 0x02 }, { 0x177564, ADDS, 0x04 }, { 0x177734, ADDS, 0x25 }, { 0x1777A6, ADDS, 0x16 }, { 0x107702, ADDS, 0x6A },
		{ 0x1400A4, ZERO, 0 }, { 0x1402B8, ADDS, 0x15 }, { 0x140526, ADDS, 0x03 }, { 0x1406E8, ADDS, 0x55 }, { 0x140780, ADDS, 0x44 }, { 0x10002E, ZERO, 0 },
		{ 0x10024E, ADDS, 0x17 }, { 0x1104C6, ADDS, 0x0F }, { 0x110648, ADDS, 0x12 }, { 0x110732, ADDS, 0x70 }, { 0x100026, ZERO, 0 },
		{ 0x10024A, ADDS, 0x17 }, { 0x105042, ZERO, 0 }, { 0x105262, ADDS, 0x51 }, { 0x1054D4, ADDS, 0x22 }, { 0x105662, ADDS, 0x00 },
		{ 0x105756, ADDS, 0x03 }, { 0x183110, ZERO, 0 }, { 0x18334E, ADDS, 0x09 }, { 0x183588, ADDS, 0x01 }, { 0x183766, ADDS, 0x63 },
		{ 0x1837D2, ADDS, 0x65 },
	};
	uint32_t const pc = arc68kPc();
	if (pc == 0x4772 || pc == 0x478A) {                    // (the program's test of the memory that it takes the chip for)
		return pc == 0x4772 ? 0 : 0x55;
	}
	for (unsigned i = 0; i < sizeof(answers) / sizeof(answers[0]); i++) {
		if (at != answers[i].at) {
			continue;
		} else if (answers[i].how == ADDS) {
			return (uint8_t) (board.number[0] + answers[i].by);
		}
		board.number[0] = answers[i].how == ZERO ? 0 : answers[i].how == FIRST ? board.number[1] & 0x7F : board.number[2];
		return 0;
	}
	return 0;
}

// --- The 68000's bus ---

static bool asked(void) {
	return hw.kind == ASKED || hw.kind == BALL;
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	at &= 0xFFFFFE;
	if (at - 0x840000 < 8) {
		return (uint16_t) *hw.port[at >> 1 & 3];
	} else if (at == 0x840008 && asked()) {
		return (uint16_t) ((*hw.port[4] & ~1u) | (unsigned) eepromOut(&eeprom, microseconds()));
	} else if (asked() && at - 0xD00000 < 2 * OBJECTS) {
		return board.objects[(at - 0xD00000) / 2] | 0xFF00;
	} else if (hw.kind == ASKED && at >> 20 == 1) {
		return numberAsked(at);
	} else if (hw.kind == COPIED && at == 0xA00000) {
		return board.turns ^= 0x100;
	}
	return 0;
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE;
	bool const upper = mask & 0xFF00, lower = mask & 0xFF;
	if (asked() && at - 0xD00000 < 2 * OBJECTS) {
		uint16_t* const to = &board.objects[(at - 0xD00000) / 2];
		*to = (uint16_t) ((*to & ~mask) | (data & mask) | 0xFF00);
	} else if (at == 0x84000A && asked()) {
		if (hw.kind == ASKED ? upper : lower) {
			unsigned const lines = hw.kind == ASKED ? data >> 8 : data;
			eepromSet(&eeprom, lines & 0x10, eeprom.clock, lines & 0x40, microseconds());
			eepromSet(&eeprom, lines & 0x10, lines & 0x20, lines & 0x40, microseconds());
		}
	} else if ((at & ~0x70u) == 0x84000A && !asked() && upper) {
		unsigned const n = at >> 4 & 7, locked = data & 0x100 ? 0 : 3;
		if (hw.kind == PAINTED && n < 2) {
			arcCoinLocks(1u << n, locked);
		} else if (hw.kind == COPIED && n == 1) {
			arcCoinLocks(3, locked);
		}
	} else if (at == 0x84000E && (hw.kind == ASKED ? upper : lower && hw.kind != BALL)) {
		commandWrite((uint8_t) (hw.kind == ASKED ? data >> 8 : data));
	} else if (hw.kind == COPIED && at == 0xE00000) {
		board.painted = (uint16_t) ((board.painted & ~mask) | (data & mask));
	} else if (hw.kind == ASKED && (at == 0x1007E4 || at == 0x1007E6)) {
		board.number[at == 0x1007E6 ? 1 : 2] = (uint8_t) data;
	}
}

static void acknowledge(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

// --- The picture ---

// How a painted dot's byte is read: the copied board has eight ways
static void pixelsRead(uint8_t* reads) {
	static struct {
		uint8_t order[7], turned;                          // where each bit comes from, the highest (bit 6) first, and which are the other way round
	} const ways[8] = {
		{ { 6, 5, 4, 3, 2, 1, 0 }, 0x7F }, { { 0, 1, 2, 3, 4, 5, 6 }, 0 }, { { 6, 5, 4, 3, 2, 1, 0 }, 0x55 }, { { 4, 6, 5, 1, 0, 3, 2 }, 0x7F },
		{ { 3, 2, 1, 0, 6, 5, 4 }, 0 }, { { 6, 4, 2, 0, 5, 3, 1 }, 0 }, { { 0, 6, 5, 4, 3, 2, 1 }, 0x7F }, { { 4, 3, 2, 1, 0, 6, 5 }, 0x55 },
	};
	bool const plain = hw.kind != COPIED || board.painted & 0xF8FF;
	for (unsigned i = 0; i < 256; i++) {
		unsigned to = i >> 7;
		for (unsigned bit = 0; bit < 7; bit++) {
			to = to << 1 | (i >> ways[board.painted >> 8 & 7].order[bit] & 1);
		}
		reads[i] = (uint8_t) (plain ? i : to ^ ways[board.painted >> 8 & 7].turned);
	}
}

static struct ArcCell cell(unsigned column, unsigned row) {
	static uint16_t pens[16];
	unsigned const data = board.video[FRONT + row * 64 + column];
	for (unsigned i = 0; i < 16; i++) {
		pens[i] = i ? (uint16_t) (data >> 12 << 4 | i) : ARC_CLEAR;
	}
	return (struct ArcCell) { 0x2000 + (data & 0xFFF), pens, false, false };
}

static struct ArcCell backCell(unsigned column, unsigned row) {
	static uint16_t pens[16];
	unsigned const data = board.video[BACK + row * 32 + column];
	for (unsigned i = 0; i < 16; i++) {
		pens[i] = i ? (uint16_t) (data >> 12 << 4 | i) : ARC_CLEAR;
	}
	return (struct ArcCell) { 0xC00 + (data >> 2 & 0x3FF), pens, data & 2, data & 1 };
}

static void show(void) {
	static uint16_t dots[WIDEST * HEIGHT];
	uint32_t colors[COLORS];
	uint8_t reads[256];
	struct ArcCanvas canvas = { .dots = dots, .width = (int) hw.width, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	pixelsRead(reads);
	for (unsigned y = 0; y < HEIGHT; y++) {
		const uint16_t* const line = board.pixels + ((y + TOP) & 0xFF) * 512;
		for (unsigned x = 0; x < hw.width; x++) {
			dots[y * hw.width + x] = PIXEL_COLORS + reads[line[(x + hw.left + 9) & 511] & 0xFF];
		}
	}
	arcMap(&canvas, &hw.large, 32, 32, (int) hw.left, board.video[PLACES + 1] + TOP, false, false, backCell);
	for (int i = 0x400 - 4; i >= 0; i -= 4) {
		const uint16_t* const o = board.objects + i;
		unsigned const how = o[3], more = o[0x400] >> hw.shift, color = asked() ? more & 0x7F : 0x10 + (more & 15);
		uint16_t pens[16];
		for (unsigned pen = 0; pen < 16; pen++) {
			pens[pen] = pen ? (uint16_t) (color << 4 | pen) : ARC_CLEAR;
		}
		arcDraw(&canvas, &hw.large, (o[0] & 0xFF) | (how & 15) << 8, pens, how & 0x40, how & 0x80,
				(int) ((o[2] & 0xFF) + (more & 0x80 ? 256 : 0)) - 8 - (int) hw.left, (int) ((240 - (o[1] & 0xFF)) & 0xFF) - TOP);
	}
	arcMap(&canvas, &hw.small, 64, 32, 4 + (int) hw.left, board.video[PLACES] + TOP, false, false, cell);
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const raw = board.shades[i], r = raw >> 10 & 31, g = raw >> 5 & 31, b = raw & 31;
		colors[i] = (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(void) {
	static uint32_t const soundHertz[] = { 3750000, 3000000, 6000000, 6000000 };
	arcClockRate(&board.clock, CPU_HERTZ, hw.base);
	arcClockRate(&board.soundClock, soundHertz[hw.kind], hw.base);
	arcClockRate(&board.voiceClock, hw.kind == PAINTED ? 384000 : 400000, hw.base);
	arcClockRate(&board.strokeClock, STROKES_HERTZ, hw.base);
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	ym3812Loaded(&board.opl);
	ym2203Loaded(&board.opn);
	arcDacLoaded(&board.dac, hw.sample);
	arcStreamLoaded(&fm);
	arcStreamLoaded(&notes);
	arcStreamLoaded(&said);
	for (unsigned n = 0; n < VOICES; n++) {
		struct Voice* const v = &board.voice[n];
		msm5205Loaded(&v->chip);
		v->next = v->next < 0 || v->next > 96 + CAPTURE ? 0 : v->next;
		v->asks &= 1, v->second &= 1, v->spare &= 15;
	}
	board.stroke = board.stroke < 0 || board.stroke > 1 ? 0 : board.stroke;
	board.soundBank &= 15, board.waiting &= 1, board.blank &= 1, board.quiet &= 1, board.through &= 3, board.late &= 1;
	if (hw.kind != PAINTED) {
		soundBankSet();
	}
	eventNext();
}

static void eepromStateLoaded(void) {
	eepromLoaded(&eeprom);
}

static void unload(void) {
	arcTilesFree(&hw.small);
	arcTilesFree(&hw.large);
	memset(&hw, 0, sizeof(hw));
}

static uint16_t bits(uint16_t from, const uint8_t* order) {
	unsigned to = 0;
	for (unsigned i = 0; i < 16; i++) {
		to = to << 1 | (from >> order[i] & 1);
	}
	return (uint16_t) to;
}

static void programSet(uint16_t* words, size_t count) {
	if (hw.kind == BALL) {                                 // (as far as MAME's authors have found it out)
		static struct {
			uint32_t from, to;
			uint16_t turned;
			uint8_t order[16];
		} const parts[] = {
			{ 0x0000, 0x2000, 0x85CC, { 12, 13, 15, 10, 9, 11, 8, 14, 5, 4, 3, 2, 1, 0, 7, 6 } },
			{ 0x2000, 0x4000, 0xB622, { 5, 4, 3, 2, 1, 0, 7, 6, 9, 8, 15, 14, 13, 12, 11, 10 } },
			{ 0x4000, 0x8000, 0xB66D, { 8, 9, 10, 11, 12, 13, 14, 15, 1, 0, 2, 3, 4, 5, 6, 7 } },
			{ 0x8000, 0x10000, 0xC8A6, { 1, 3, 0, 5, 7, 9, 11, 13, 15, 14, 12, 8, 10, 6, 4, 2 } },
			{ 0x60000, 0x80000, 0xFFFF, { 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 } },
		};
		for (unsigned n = 0; n < sizeof(parts) / sizeof(parts[0]); n++) {
			for (size_t i = parts[n].from / 2; i < parts[n].to / 2 && i < count; i++) {
				words[i] = bits(words[i] ^ parts[n].turned, parts[n].order);
			}
		}
	} else if (!strcmp(arcGame.set->init, "rebus")) { // (its chip hasn't been read out: MAME's way around it)
		static uint32_t const patches[][2] = {
			{ 0x196C0, 0x7200 }, { 0x196C2, 0x4CDF }, { 0x196C4, 0x7080 }, { 0x196C6, 0x4E73 }, { 0x3FFCAC, 0x4EF9 }, { 0x3FFCAE, 0x0001 }, { 0x3FFCB0, 0x96C0 },
			{ 0x3FF2FC, 0x4E71 }, { 0x3FF2FE, 0x4E71 }, { 0x3FF300, 0x4E71 }, { 0x3FF302, 0x4E71 }, { 0x3FF304, 0x4E71 }, { 0x3FF306, 0x4E71 },
		};
		for (unsigned i = 0; i < sizeof(patches) / sizeof(patches[0]); i++) {
			words[patches[i][0] / 2] = (uint16_t) patches[i][1];
		}
	}
}

static void memoriesMap(const struct ArcMemory* program) {
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	uint32_t const rom = hw.kind == PAINTED ? 0x400000 : hw.kind == COPIED ? 0x408000 : 0x80000;
	arc68kMap(&bus, 0, (program->size < rom ? (uint32_t) program->size : rom) - 1, program->data, NULL);
	arc68kMap(&bus, 0x800000, 0x83FFFF, board.pixels, board.pixels);
	arc68kMap(&bus, 0x880000, 0x881FFF, board.video, board.video);
	arc68kMap(&bus, 0x8C0000, 0x8C0FFF, board.shades, board.shades);
	if (hw.kind == PAINTED) {
		arc68kMap(&bus, 0x900000, 0x900FFF, board.objects, board.objects);
	} else if (hw.kind == COPIED) {
		arc68kMap(&bus, 0x408000, 0x408FFF, board.more, board.more);
		arc68kMap(&bus, 0xD00000, 0xD00FFF, board.objects, board.objects);
	}
	if (asked()) {
		arc68kMap(&bus, 0xFF0000, 0xFFFFFF, board.ram, board.ram);
	} else {
		arc68kMap(&bus, 0xFFC000, 0xFFFFFF, board.ram + 0x6000, board.ram + 0x6000);
	}
	if (hw.kind == ASKED) {
		arc68kMap(&bus, 0xFE0000, 0xFEFFFF, board.ram, board.ram);
	}

	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.out = soundOut;
	soundBus.event = soundEvent, soundBus.acknowledge = soundAcknowledge;
	if (hw.kind == PAINTED) {
		arcZ80Map(&soundBus, 0x0000, 0xD7FF, hw.sounds->data, NULL);
		arcZ80Map(&soundBus, 0xF800, 0xFFFF, board.soundRam, board.soundRam);
	} else {
		arcZ80Map(&soundBus, 0x0000, 0x6FFF, hw.sounds->data, NULL);
		arcZ80Map(&soundBus, 0x7000, 0x7FFF, board.soundRam, board.soundRam);
	}
}

static bool load(char* problem, size_t size) {
	static const char* const names[] = { "splash", "roldfrog", "funystrp", "ringball" };
	static const char* const tags[] = { "DSW1", "DSW2", "P1", "P2", "SYSTEM" };
	const char* const machine = arcGame.set->machine;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const gfx = arcMemory("gfx");
	enum { PLANE = 0x20000 * 8 };
	struct ArcLayout small = { 8, 8, 4, 0x4000, 64, { 0, PLANE, 2 * PLANE, 3 * PLANE }, { 0 }, { 0 } }, large = { 16, 16, 4, 0x1000, 256, { 0, PLANE, 2 * PLANE, 3 * PLANE }, { 0 }, { 0 } };
	for (unsigned i = 0; i < 16; i++) {
		small.x[i & 7] = i & 7, small.y[i & 7] = (i & 7) * 8;
		large.x[i] = i < 8 ? i : 120 + i, large.y[i] = i * 8;
	}
	memset(&hw, 0, sizeof(hw));
	bool known = false;
	for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		if (!strcmp(machine, names[i])) {
			hw.kind = (enum Kind) i, known = true;
		}
	}
	hw.sounds = arcMemory("audiocpu");
	if (!known || !program || program->size < (hw.kind == PAINTED || hw.kind == COPIED ? 0x400000 : 0x80000) || !hw.sounds || hw.sounds->size < 0x10000
			|| !gfx || gfx->size < 0x80000 || !arcTilesLoad(&hw.small, gfx, &small) || !arcTilesLoad(&hw.large, gfx, &large)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	for (unsigned i = 0; i < (asked() ? 5 : 4); i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	unsigned const frames = hw.kind == PAINTED ? 58 : 60;
	hw.base = frames * TICKS_FRAME;
	hw.left = asked() ? 0 : 16, hw.width = asked() ? 384 : 368;
	hw.sample = hw.kind == PAINTED ? YM3812_SAMPLE : hw.kind == COPIED ? YM2203_FM : 120;
	hw.shift = !strcmp(arcGame.set->init, "splash") || !strcmp(arcGame.set->init, "roldfrog") ? 8 : 0;
	arcWordsToHost(program->data, program->size);
	programSet((uint16_t*) program->data, program->size / 2);
	memoriesMap(program);

	arcOutput.width = (int) hw.width, arcOutput.height = HEIGHT;
	arcOutput.frameRate = frames;
	arcOutput.soundRate = (hw.kind == PAINTED ? 3750000.0 : hw.kind == COPIED ? 3000000.0 : 6000000.0) / hw.sample;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) (board.ram + 0x6000), 0x4000, 0xFFC000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.pixels, 2 * PIXELS, 0x800000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.video, 2 * VIDEO, 0x880000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.objects, OBJECTS, hw.kind == PAINTED ? 0x900000 : 0xD00000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.shades, 2 * COLORS, 0x8C0000 };
	arcWatched[5] = (struct ArcWork) { board.soundRam, SOUND_RAM, hw.kind == PAINTED ? 0xF800 : 0x7000 };
	arcWatched[6] = (struct ArcWork) { (uint8_t*) board.ram, 0xC000, 0xFF0000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&fm);
	arcStreamPart(&notes);
	arcStreamPart(&said);
	if (asked()) {
		memset(eeprom.data, 0xFF, sizeof(eeprom.data));
		arcKept = (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };
		arcStatePart(&eeprom, sizeof(eeprom), eepromStateLoaded);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.sound);
	ym3812Power(&board.opl);
	ym2203Power(&board.opn);
	arcDacPower(&board.dac);
	for (unsigned n = 0; n < VOICES; n++) {
		msm5205Reset(&board.voice[n].chip);
		board.voice[n].next = (n ? 96 : 48) + CAPTURE;
	}
	board.stroke = 1;
	board.turns = 0x100;
	arcStreamSet(&fm, arcOutput.soundRate, arcOutput.soundRate, hw.kind == PAINTED ? 0.80 : 1.0);
	arcStreamSet(&notes, arcOutput.soundRate * YM2203_FM / YM2203_PSG, arcOutput.soundRate, 0.20);
	arcStreamSet(&said, arcOutput.soundRate, arcOutput.soundRate, 0.80);
	if (asked()) {
		eepromPower(&eeprom, EEPROM_WORDS);
		board.sound.vector = 0x38;
	} else {
		arcCoinLocks(3, 3);
	}
	if (hw.kind != PAINTED) {
		soundBankSet();
	}
	eventNext();
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;                              // (MAME's screens start at a blank that nobody is told of)
}

static unsigned soundMix(int64_t passed, int32_t* sums) {
	unsigned n = 0;
	if (hw.kind == PAINTED || hw.kind == COPIED) {
		chipTo(passed);
		n = fm.count - 1;
		memset(sums, 0, 2 * n * sizeof(sums[0]));
		arcStreamMix(&fm, sums, n);
	}
	if (hw.kind == COPIED) {
		arcStreamMix(&notes, sums, n);
		return n;
	}
	arcDacTo(&board.dac, hw.sample, passed, &said);
	if (hw.kind != PAINTED) {
		n = said.count - 1;
		memset(sums, 0, 2 * n * sizeof(sums[0]));
	}
	arcStreamMix(&said, sums, n);
	return n;
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	if (!board.late) {
		arc68kIrq(&board.cpu, 6);
		if (hw.kind == COPIED) {
			board.blank = 1;
			soundIrq();
		}
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	soundTo(TICKS_FRAME);
	show();
	int64_t const passed = arcCycles(&board.soundClock, TICKS_FRAME);
	arcSoundFinish(sums, soundMix(passed, sums));
	arcDacFrame(&board.dac, hw.kind == COPIED ? 0 : passed);
	ym3812Frame(&board.opl, hw.kind == PAINTED ? passed : 0);
	ym2203Frame(&board.opn, hw.kind == COPIED ? passed : 0);
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	int64_t const clocks = arcClockFrame(&board.voiceClock, TICKS_FRAME);
	for (unsigned n = 0; n < VOICES; n++) {
		board.voice[n].next = hw.kind == COPIED || (n && hw.kind == PAINTED) ? 0 : board.voice[n].next - clocks;
	}
	int64_t const strokes = arcClockFrame(&board.strokeClock, TICKS_FRAME);
	board.stroke = hw.kind == PAINTED ? board.stroke - strokes : 0;
	eventNext();
	if (asked()) {
		eepromFrame(&eeprom, 1000000 / 60);
	}
}

static void mode(void) {
}

const struct ArcBoard splashBoard = { "Gaelco's board of 1992 with painted pictures", load, unload, power, frame, mode };
