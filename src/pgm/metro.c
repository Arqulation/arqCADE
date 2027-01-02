/* Copyright (c) Luca Elia, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's metro/metro.cpp and metro_v.cpp (BSD-3-Clause). */

// Metro's boards of 1992 to 1998, and those of others around the same chips: a 68000, one of Imagetek's drawing chips (i4100.c), and one of six kinds
// of sound (metrosound.c). The drawing chip gathers what asks for an interrupt: the picture's blank, the end of a packed map, each line on some, and
// on many something that comes at a rate of its own. Two of the boards have Konami's 053936 behind it, which turns a large map.

#include "metro.h"
#include "i4100.h"
#include "metrosound.h"
#include "../eeprom.h"
#include "../konami/k053936.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	LINES = 263, TICKS_LINE = 10000, TICKS_FRAME = LINES * TICKS_LINE, FRAME_PARTS = 10000,  // of which 582,328 come in a second
	NEVER = INT64_MAX, MIX_RATE = 48000, BLIT_MICROS = 500, BLANK_MICROS = 1500, TURNED_WIDTH = 392,
};
enum Wants { WANTS_BLANK = 1, WANTS_OUTSIDE = 2, WANTS_LINES = 4 };  // when the drawing chip is told: at the blank, at its number 5 too, at each line
enum Layout { PLAIN, STATUS_FIRST, STATUS_APART, SWITCHES_SECOND, COINS_FIRST, SHOOTER, SWITCHES_FIRST, PANEL, PUZZLE };

struct Machine {
	const char* name;
	enum I4100Kind kind;
	uint16_t width, height;
	uint32_t hertz;                 // the 68000's
	uint32_t rate;                  // pictures in 10,000 seconds, or 0 for the usual
	uint8_t wants;                  // enum Wants
	uint8_t blank, blit;            // the numbers of these interrupts
	uint16_t period;                // number 4 comes this often a second, or 0 for never
	uint8_t level;                  // what the 68000 gets it all as
	uint32_t ram, video, ports;     // addresses
	enum Layout layout;
	uint32_t matrix;                // the switches that are read by address lines, or 0
	uint32_t sound;                 // the sound chips on the 68000's bus
	uint32_t bank, higher;          // their sample ROM's bank: its lower bits, and the highest
	uint32_t eeprom, select;        // the EEPROM; and its select where that has an address of its own: each access then gives it a clock
	int8_t right[3];
	struct MetroSoundBoard s;
};
#define UPD_OPLL(slow) { .kind = METRO_OPLL, .okiHertz = 1200000, .okiSlow = slow, .fm = 0.90, .oki = 0.10 }
#define UPD_OPM { .kind = METRO_OPM, .okiHertz = 1200000, .fm = 0.80, .oki = 0.40 }
#define OPL4 { .kind = METRO_OPL4, .fm = 1.0 }
static const struct Machine machines[] = {
	{ "karatour", I4100, 320, 240, 12000000, 0, WANTS_BLANK | WANTS_OUTSIDE, 0, 2, 480, 2, 0xF00000, 0x800000, 0x400000, STATUS_FIRST, .s = UPD_OPLL(false) },
	{ "lastforg", I4100, 360, 224, 12000000, 0, WANTS_BLANK | WANTS_OUTSIDE, 0, 2, 480, 2, 0xC00000, 0x880000, 0x400000, STATUS_FIRST, .s = UPD_OPLL(false) },
	{ "pangpoms", I4100, 360, 224, 12000000, 0, WANTS_BLANK, 0, 2, 480, 2, 0xC00000, 0x400000, 0x800000, STATUS_APART, .s = UPD_OPLL(false) },
	{ "skyalert", I4100, 360, 224, 12000000, 0, WANTS_BLANK, 0, 2, 480, 2, 0xC00000, 0x800000, 0x400000, STATUS_APART, .s = UPD_OPLL(true) },
	{ "lastfort", I4100, 360, 224, 12000000, 0, WANTS_BLANK, 0, 2, 480, 2, 0x400000, 0x800000, 0xC00000, STATUS_APART, .s = UPD_OPLL(true) },
	{ "poitto", I4100, 360, 224, 12000000, 0, WANTS_BLANK, 0, 2, 480, 2, 0x400000, 0xC00000, 0x800000, PLAIN, .s = UPD_OPLL(false) },
	{ "dharma", I4220, 320, 224, 12000000, 0, WANTS_BLANK, 0, 2, 480, 2, 0x400000, 0x800000, 0xC00000, PLAIN, .s = UPD_OPLL(false) },
	{ "toride2g", I4220, 320, 224, 12000000, 0, WANTS_BLANK, 0, 2, 480, 2, 0x400000, 0xC00000, 0x800000, PLAIN, .s = UPD_OPLL(false) },
	{ "sankokushi", I4220, 320, 240, 12000000, 0, WANTS_BLANK | WANTS_OUTSIDE, 0, 2, 480, 2, 0x700000, 0x800000, 0xC00000, PLAIN, .s = UPD_OPLL(false) },
	{ "pururun", I4220, 320, 224, 12000000, 0, WANTS_BLANK, 0, 2, 480, 2, 0x800000, 0xC00000, 0x400000, PLAIN, .s = UPD_OPM },
	{ "daitorid", I4220, 320, 224, 16000000, 0, WANTS_BLANK, 0, 2, 480, 2, 0x800000, 0x400000, 0xC00000, PLAIN, .right = { 2, 2, 2 }, .s = UPD_OPM },
	{ "puzzli", I4220, 320, 224, 16000000, 0, WANTS_LINES, 0, 2, 0, 2, 0x800000, 0x400000, 0xC00000, PLAIN, .right = { 2, 2, 2 }, .s = UPD_OPM },
	{ "puzzlia", I4220, 320, 224, 16000000, 0, WANTS_LINES, 0, 2, 0, 2, 0x800000, 0xC00000, 0x400000, PLAIN, .right = { 2, 2, 2 }, .s = UPD_OPM },
	{ "msgogo", I4220, 320, 224, 16000000, 0, WANTS_BLANK, 0, 2, 60, 1, 0xF00000, 0x100000, 0x200000, COINS_FIRST, 0x300000, 0x400000,
		.right = { 2, 2, 2 }, .s = OPL4 },
	{ "balcube", I4220, 320, 224, 16000000, 0, WANTS_BLANK, 0, 2, 480, 1, 0xF00000, 0x600000, 0x500000, PLAIN, 0x400000, 0x300000,
		.right = { 2, 2, 2 }, .s = OPL4 },
	{ "daitoa", I4220, 320, 224, 16000000, 0, WANTS_BLANK, 0, 2, 480, 1, 0xF00000, 0x100000, 0x200000, PLAIN, 0x300000, 0x400000,
		.right = { 2, 2, 2 }, .s = OPL4 },
	{ "bangball", I4220, 320, 224, 16000000, 600000, WANTS_LINES, 0, 2, 0, 1, 0xF00000, 0xE00000, 0xD00000, PLAIN, 0xC00000, 0xB00000,
		.right = { 2, 2, 2 }, .s = OPL4 },
	{ "batlbubl", I4220, 320, 224, 16000000, 600000, WANTS_LINES, 0, 2, 0, 1, 0xF00000, 0x100000, 0x200000, SWITCHES_SECOND, 0x300000, 0x400000,
		.right = { 2, 2, 2 }, .s = OPL4 },
	{ "vmetal", I4220, 304, 224, 16000000, 0, WANTS_BLANK, 0, 2, 480, 1, 0xF00000, 0x100000, 0x200000, SHOOTER, 0x300000, 0x400000,
		.s = { .kind = METRO_MSM, .okiHertz = 1000000, .fm = 1.0, .oki = 0.50 } },
	{ "blzntrnd", I4220, 304, 224, 16000000, 0, WANTS_BLANK | WANTS_OUTSIDE, 0, 3, 480, 1, 0xF00000, 0x200000, 0xE00000, SWITCHES_FIRST,
		.s = { .kind = METRO_OPNB, .fm = 1.0, .oki = 0.75 } },
	{ "gstrik2", I4220, 304, 224, 16000000, 0, WANTS_BLANK | WANTS_OUTSIDE, 0, 3, 480, 1, 0xF00000, 0x200000, 0xE00000, SWITCHES_FIRST,
		.right = { 0, 8, 0 }, .s = { .kind = METRO_OPNB, .one = true, .fm = 0.25, .oki = 0.75 } },
	{ "dokyusei", I4300, 320, 224, 16000000, 0, WANTS_BLANK, 1, 3, 0, 0, 0xF00000, 0x400000, 0x478880, PANEL, .sound = 0xC00000, .bank = 0xA00000,
		.higher = 0x800000,
		.s = { .kind = METRO_OPLL_BUS, .okiHertz = 1056000, .fm = 0.90, .oki = 0.25 } },
	{ "dokyusp", I4300, 384, 224, 16000000, 0, WANTS_BLANK, 1, 3, 0, 0, 0xF00000, 0x200000, 0x278880, PANEL, .sound = 0x600000, .bank = 0x500000,
		.eeprom = 0xD00000, .select = 0xC00000, .s = { .kind = METRO_OPLL_BUS, .okiHertz = 2112000, .fm = 0.90, .oki = 0.25 } },
	{ "gakusai", I4300, 320, 240, 13333000, 0, WANTS_BLANK, 1, 3, 0, 0, 0xF00000, 0x200000, 0x278880, PANEL, .sound = 0x600000, .bank = 0x500000,
		.higher = 0xD00000, .eeprom = 0xC00000, .s = { .kind = METRO_OPLL_BUS, .okiHertz = 2112000, .fm = 2.00, .oki = 0.25 } },
	{ "gakusai2", I4300, 320, 240, 13333000, 0, WANTS_BLANK, 1, 3, 0, 0, 0xF00000, 0x600000, 0x678880, PANEL, .sound = 0xC00000, .bank = 0x900000,
		.higher = 0xA00000, .eeprom = 0xE00000, .s = { .kind = METRO_OPLL_BUS, .okiHertz = 2112000, .fm = 2.00, .oki = 0.25 } },
	{ "mouja", I4300, 320, 224, 16000000, 0, WANTS_BLANK, 1, 2, 0, 0, 0xF00000, 0x400000, 0x478880, PUZZLE, .sound = 0xC00000, .bank = 0x800000,
		.s = { .kind = METRO_OPLL_BUS, .okiHertz = 2062500, .okiFixed = 0x20000, .fm = 1.00, .oki = 0.25 } },
};
enum { PORT_WORDS = 8 };
static const char* const layouts[][PORT_WORDS] = {  // "?": whether the sound's processor has taken the last byte
	[PLAIN] = { "IN0", "IN1", "DSW0", "IN2" },
	[STATUS_FIRST] = { "?", "IN0", "IN1", "DSW0", NULL, "DSW1", "IN2" },
	[STATUS_APART] = { "?", NULL, "IN0", "IN1", "IN2", "DSW0", "DSW1", "IN3" },
	[SWITCHES_SECOND] = { "IN1", "DSW0", "IN0", "IN2" },
	[COINS_FIRST] = { "COINS", "JOYS" },
	[SHOOTER] = { "P1_P2", "SYSTEM" },
	[SWITCHES_FIRST] = { "DSW0", "DSW1", "IN0", "IN1", "IN2" },
	[PANEL] = { NULL, "IN0", "DSW0", "DSW1" },     // (the first is the panel's rows)
	[PUZZLE] = { "IN0", "IN1", "DSW0", "IN2" },
};

static struct {
	struct Arc68k cpu;
	struct ArcClock clock, periodClock, mixClock;
	struct I4100 video;
	uint16_t ram[0x10000 / 2];
	int64_t calls;                  // of interrupt 4 since the frame's start
	int64_t blit;                   // when the packed map that was begun is done, or NEVER
	int64_t timer;                  // when the timer of the board that has one is next up, or NEVER
	uint32_t timerStep;
	uint16_t rows;                  // of the panel that are read
	uint8_t outside;                // number 5 is let through
	uint8_t blanked;                // the picture's blank is on
	uint8_t gate, third;            // the stream's end reaches the 68000; and is there
	uint8_t ended;                  // the stream was over when last looked at
	uint8_t voice, more;            // the sample ROM's bank: its lower bits, and the highest
	uint8_t stopped;                // the 68000 was stopped to look at what is next
	uint8_t late;
	uint8_t eepromIn;
	uint8_t spare[4];
} board;
static struct {                     // on the boards with a turned map
	struct K053936 chip;
	uint16_t map[0x40000 / 2];
} turned;
static struct Eeprom eeprom;
static struct {
	const struct Machine* is;
	uint64_t base;                  // ticks a second
	const uint32_t* port[PORT_WORDS];
	bool status[PORT_WORDS];
	uint32_t busy;                  // the bit of the first port that says the same as the status, turned over
	const uint32_t *keys[5], *matrix[2];
	struct I4100Wiring video;
	const uint8_t* mapTiles;
	uint8_t* mapTilesMade;
	struct K053936Wiring turned;
} hw;
static struct Arc68kBus bus;
static int seen;                    // the lines of this picture that are drawn

static bool isTurned(void) {
	return hw.is->s.kind == METRO_OPNB;
}

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static uint64_t micros(unsigned n) {
	return hw.base * n / 1000000;
}

// --- Interrupts ---

static void asks(uint64_t ticks) {
	unsigned level = i4100Level(&board.video, &hw.video);
	level = hw.is->kind == I4300 ? level : level ? hw.is->level : 0;
	if (hw.is->s.kind == METRO_OPL4 && level < 2) {
		level = metroSoundIrq(ticks) ? 2 : level;
	}
	arc68kIrq(&board.cpu, board.third ? 3 : (int) level);
}

static int vector(int level) {
	return board.video.vector[level & 7];
}

// The sound chip's line may have changed
static void soundLooked(uint64_t ticks) {
	if (hw.is->s.kind == METRO_MSM) {
		uint8_t const ended = metroSoundIrq(ticks);
		board.third = ended != board.ended && board.gate ? ended : board.third;
		board.ended = ended;
	}
	asks(ticks);
	arc68kStop();
	board.stopped = 1;
}

// --- The 68000's bus ---

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

// Sixteen switches of each of two banks, whose bits come out where the address has a 0: all of them at once if it has more than one
static uint16_t matrixRead(uint32_t at) {
	unsigned const chosen = ~(at >> 1) & 0xFFFF;
	unsigned const first = *hw.matrix[0], second = *hw.matrix[1];
	return chosen ? (uint16_t) (((first & chosen) == chosen ? 0x40 : 0) | ((second & chosen) == chosen ? 0x80 : 0)) : 0xFFFF;
}

static uint16_t panelRead(void) {
	unsigned keys = 0x3F;
	for (unsigned n = 0; n < 5; n++) {
		keys &= board.rows >> (n + 1) & 1 ? 0x3F : *hw.keys[n];
	}
	return (uint16_t) (keys << 1 | 0xFF81);
}

static int32_t eepromNow(void) {
	return (int32_t) (now() * 1000000 / hw.base);
}

static void eepromPulse(void) {
	eepromSet(&eeprom, eeprom.selected, false, board.eepromIn, eepromNow());
	eepromSet(&eeprom, eeprom.selected, true, board.eepromIn, eepromNow());
}

static uint16_t portRead(unsigned word) {
	if (hw.status[word]) {
		return !metroSoundBusy(now());
	} else if (hw.is->layout == PANEL && !word) {
		return panelRead();
	}
	uint32_t const all = hw.port[word] ? *hw.port[word] : 0;
	return (uint16_t) (!word && hw.busy ? (all & ~hw.busy) | (metroSoundBusy(now()) ? hw.busy : 0) : all);
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	const struct Machine* const m = hw.is;
	uint32_t const port = (at & ~1u) - m->ports;
	(void) mask;
	at &= 0xFFFFFE;
	if (port < PORT_WORDS * 2) {
		return portRead(port / 2);
	} else if (at - m->video < I4100_SPACE) {
		return i4100Read(&board.video, &hw.video, at - m->video);
	} else if (m->matrix && at - m->matrix < 0x20000) {
		return matrixRead(at);
	} else if (m->sound && at == m->sound && m->s.kind != METRO_OPLL_BUS) {
		return metroSoundRead(m->s.kind == METRO_OPL4 ? METRO_FM : METRO_VOICE, now());
	} else if (m->s.kind == METRO_OPLL_BUS && at == m->sound + 0x100000) {
		return (uint16_t) (metroSoundRead(METRO_VOICE, now()) * (m->layout == PUZZLE ? 0x101 : 1));  // (there it is on both halves of the bus)
	} else if (m->eeprom && at == m->eeprom) {
		if (m->select) {
			eepromPulse();
		}
		return eepromOut(&eeprom, eepromNow());
	}
	return 0;
}

static void drawTo(int line);

// How long a map takes the unit isn't known. MAME has 500 us for any, with which puzzli's queue of them is only just emptied in time; here it is by the
// work, a dot's time for each byte read and each place written
static uint64_t blitTime(void) {
	enum { LEAST = 10, PART = 150 };
	return arcMameLike ? micros(BLIT_MICROS) : micros(LEAST) + hw.base / 1000 * board.video.work * PART / 1000000;
}

static void videoWrite(uint32_t at, uint16_t data, uint16_t mask) {
	if (hw.is->wants & WANTS_LINES && !arcMameLike && i4100Changes(&board.video, &hw.video, at, data, mask)) {
		drawTo((int) (now() / TICKS_LINE) + 1 - (LINES - hw.is->height));  // (the line that is being shown stays as it is)
	}
	unsigned const did = i4100Write(&board.video, &hw.video, at, data, mask);
	if (did & I4100_PINS) {
		board.outside = board.video.control >> 8 & 1;
	}
	if (did & I4100_BLITS) {
		board.blit = (int64_t) (now() + blitTime());
		board.stopped = 1;
		arc68kStop();
	}
	if (did & I4100_ASKS) {
		asks(now());
	}
}

static void banksSet(uint64_t ticks) {
	bool const parts = hw.is->s.okiFixed;  // (of eight parts one is seen, behind the first)
	metroSoundBank(parts ? ((board.voice >> 3 & 7u) - 1) * hw.is->s.okiFixed : ((board.more & 1u) << 3 | (board.voice & 7u)) * 0x40000, 0, ticks);
}

// The boards with the third chip have those for the sound on the 68000's bus, a megabyte for each
static void busWrite(uint32_t at, uint8_t data) {
	const struct Machine* const m = hw.is;
	if (at - m->sound < 4) {
		metroSoundWrite(METRO_FM + (at >> 1 & 1), data, now());
	} else if (at == m->sound + 0x100000) {
		metroSoundWrite(METRO_VOICE, data, now());
	} else if (at == m->bank) {
		board.voice = data;
		banksSet(now());
	} else if (at == m->higher) {
		board.more = data;
		banksSet(now());
	} else if (at == m->select) {
		eepromSet(&eeprom, data & 1, eeprom.clock, board.eepromIn, eepromNow());
	} else if (at == m->eeprom && m->select) {
		board.eepromIn = data & 1;
		eepromPulse();
	} else if (at == m->eeprom) {
		eepromSet(&eeprom, data >> 2 & 1, data >> 1 & 1, data & 1, eepromNow());
	}
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	const struct Machine* const m = hw.is;
	uint32_t const inVideo = (at & 0xFFFFFE) - m->video;
	at &= 0xFFFFFE;
	if (inVideo < I4100_SPACE) {
		if (inVideo == 0x788A8 && m->s.kind <= METRO_OPM) {
			if (mask & 0xFF) {
				metroSoundSay((uint8_t) data, now());
			}
		} else if (inVideo == 0x78888 && m->layout == PANEL) {
			put(&board.rows, data, mask);
		} else if (inVideo == 0x78834 && m->layout == PUZZLE) {
			double const hertz = 58.0 + (0xFF - (data & 0xFF)) / 2.2;
			board.timer = (int64_t) now(), board.timerStep = (uint32_t) ((double) hw.base / hertz);
			board.stopped = 1;
			arc68kStop();
		} else {
			videoWrite(inVideo, data, mask);
		}
	} else if (isTurned() && at >= 0x500000 && at < 0x501000) {
		put(&turned.chip.lines[(at & 0xFFE) / 2], data, mask);
	} else if (isTurned() && at >= 0x600000 && at < 0x600020) {
		put(&turned.chip.registers[(at & 0x1E) / 2], data, mask);
	} else if (isTurned() && at == 0xE00002) {
		metroSoundSay((uint8_t) (mask & 0xFF00 ? data >> 8 : data), now());
	} else if (m->s.kind == METRO_OPL4 && at - m->sound < 12 && mask & 0xFF) {
		metroSoundWrite(METRO_FM + (at >> 1 & 7), (uint8_t) data, now());
		soundLooked(now());
	} else if (m->s.kind == METRO_MSM) {
		if (at == m->ports && mask & 0xFF) {
			board.gate = data >> 6 & 1, board.third &= board.gate;
			arcCoinLocks(2, data & 2);
			metroSoundBank(0, data >> 4 & 1, now());
			asks(now());
		} else if (at - m->sound < 4 && mask & 0xFF) {
			metroSoundWrite(METRO_VOICE, (uint8_t) data, now());
		} else if (at - 0x500000 < 14) {
			if (at == 0x500000 && mask & 0xFF00) {
				metroSoundWrite(METRO_STREAM_RESET, 0, now());
			}
			if (mask & 0xFF) {
				metroSoundWrite(METRO_STREAM + (at >> 1 & 7), (uint8_t) data, now());
			}
			soundLooked(now());
		}
	} else if (m->layout == PUZZLE && at == m->sound + 0x100000) {
		metroSoundWrite(METRO_VOICE, (uint8_t) (mask & 0xFF ? data : data >> 8), now());
	} else if (m->s.kind == METRO_OPLL_BUS && at && mask & 0xFF) {
		busWrite(at, (uint8_t) data);
	}
}

// --- The picture ---

static void mapCell(unsigned column, unsigned row, struct K053936Cell* c) {
	if (hw.turned.small) {
		c->dots = hw.mapTiles + (turned.map[row * 256 + column] & 0x7FFFu) * 64;
	} else {
		unsigned const at = (row & 0x40) >> 6 | column << 1 | (row & 0x80) << 1 | (row & 0x3F) << 9;
		c->dots = hw.mapTiles + ((turned.map[at] & 0x7FFFu) >> 2) * 256;
	}
	c->color = 0xE00, c->turnX = 0;
}

static void under(uint16_t* dots, uint8_t* marks, int from, int to) {
	struct KonamiPicture p = { .width = hw.is->width, .height = hw.is->height, .from = from, .to = to, .dots = dots, .marks = marks };
	k053936Draw(&turned.chip, &hw.turned, &p, true, 0);
}

// The picture's lines up to this one, without it
static void drawTo(int line) {
	int const to = line < hw.is->height ? line : hw.is->height;
	if (to > seen) {
		i4100Draw(&board.video, &hw.video, seen, to, isTurned() ? under : NULL);
		seen = to;
	}
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) hw.is->hertz * arcCpuPercent / 100, hw.base);
	arcClockRate(&board.periodClock, hw.is->period ? hw.is->period : 1, hw.base);
	arcClockRate(&board.mixClock, MIX_RATE, hw.base);
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	board.outside &= 1, board.blanked &= 1, board.gate &= 1, board.third &= 1, board.ended &= 1, board.stopped = 0, board.late &= 1;
	board.calls = board.calls < 0 || board.calls > 1000 ? 0 : board.calls;
	board.blit = board.blit < 0 ? 0 : board.blit, board.timer = board.timer < 0 ? 0 : board.timer;
	board.timerStep = board.timer == NEVER || board.timerStep > TICKS_LINE ? board.timerStep : TICKS_LINE;
}

static void eepromsLoaded(void) {
	eepromLoaded(&eeprom);
}

static void unload(void) {
	free(hw.mapTilesMade);
	metroSoundUnload();
	memset(&hw, 0, sizeof(hw));
}

static uint8_t turnedBits(uint8_t data, const char* order) {  // order: which bit comes to each place, the highest first
	unsigned made = 0;
	for (unsigned i = 0; i < 8; i++) {
		made = made << 1 | (data >> (order[i] - '0') & 1u);
	}
	return (uint8_t) made;
}

// Some boards have the picture ROMs' data lines crossed
static void uncross(uint8_t* rom, size_t size) {
	const char* const name = arcGame.wiredAs->name;
	if (hw.is->s.kind == METRO_OPL4) {
		for (size_t i = 0; i < size; i += 2) {
			rom[i] = turnedBits(rom[i], "01234567");
		}
	} else if (!strcmp(hw.is->name, "dharma") && strcmp(name, "dharmaj")) {
		for (size_t i = 0; i + 3 < size && i < 0x200000; i += 4) {
			rom[i + 1] = turnedBits(rom[i + 1], "73245610");
			rom[i + 3] = turnedBits(rom[i + 3], "72543610");
		}
	}
}

// Tiles of 16 dots a side, each of four of 8 beside and beneath each other
static bool mapTilesMake(const struct ArcMemory* from) {
	hw.mapTilesMade = malloc(from->size);
	for (size_t i = 0; hw.mapTilesMade && i < from->size; i++) {
		size_t const down = i >> 4 & 15, across = i & 15;
		hw.mapTilesMade[i] = from->data[(i & ~(size_t) 0xFF) + (down >> 3) * 128 + (across >> 3) * 64 + (down & 7) * 8 + (across & 7)];
	}
	hw.mapTiles = hw.mapTilesMade;
	return hw.mapTilesMade;
}

static bool portsLoad(void) {
	static const char* const keys[5] = { "KEY0", "KEY1", "KEY2", "KEY3", "KEY4" };
	const char* const* const names = layouts[hw.is->layout];
	struct ArcPortLine lines[2];
	for (unsigned i = 0; i < PORT_WORDS; i++) {
		hw.status[i] = names[i] && names[i][0] == '?';
		hw.port[i] = names[i] && !hw.status[i] ? arcPort(names[i]) : NULL;
	}
	hw.busy = names[0] && !hw.status[0] && arcPortLines(names[0], lines, 2) ? lines[0].mask : 0;
	for (unsigned i = 0; i < 5; i++) {
		hw.keys[i] = arcPort(keys[i]);
	}
	hw.matrix[0] = arcPort("DSW0"), hw.matrix[1] = arcPort("IN2");
	return true;
}

static bool load(char* problem, size_t size) {
	static const char* const chips[] = { "vdp", "vdp2", "vdp3" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const tiles = arcMemory("gfx2"), *pictures = NULL;
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]) && !hw.is; i++) {
		hw.is = strcmp(machines[i].name, arcGame.set->machine) ? NULL : &machines[i];
	}
	pictures = hw.is ? arcMemory(chips[hw.is->kind]) : NULL;
	hw.base = hw.is ? (uint64_t) (hw.is->rate ? hw.is->rate : 582328) * TICKS_FRAME / FRAME_PARTS : 0;
	if (!program || program->size < 0x40000 || !pictures || !pictures->size || !metroSoundLoad(&hw.is->s, hw.base, MIX_RATE) ||
			(isTurned() && (!tiles || tiles->size < 0x200000))) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	uncross(pictures->data, pictures->size);
	hw.video = (struct I4100Wiring) {
		.kind = hw.is->kind, .rom = pictures->data, .size = (uint32_t) pictures->size, .width = hw.is->width, .height = hw.is->height,
		.right = { hw.is->right[0], hw.is->right[1], hw.is->right[2] }, .turnedWidth = TURNED_WIDTH, .turnedHeight = LINES, .late = isTurned(),
	};
	if (hw.is->s.kind == METRO_MSM) {
		hw.video.turnedWidth = hw.is->width, hw.video.turnedHeight = hw.is->height;
	}
	portsLoad();

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.vector = hw.is->kind == I4300 ? vector : NULL;
	arcWordsToHost(program->data, program->size);
	arc68kMap(&bus, 0, (uint32_t) program->size - 1, program->data, NULL);
	i4100Map(&board.video, &bus, hw.is->video);
	for (uint32_t i = 0; i < 16; i++) {
		arc68kMap(&bus, hw.is->ram + i * 0x10000, hw.is->ram + i * 0x10000 + 0xFFFF, board.ram, board.ram);
	}
	if (isTurned()) {
		bool const small = !strcmp(hw.is->name, "blzntrnd");
		hw.turned = (struct K053936Wiring) { .columns = small ? 256 : 128, .rows = small ? 512 : 256, .right = -77, .down = small ? -21 : -19, .small = small,
			.noWindow = true, .cell = mapCell };
		hw.mapTiles = tiles->data;
		if (!small && !mapTilesMake(tiles)) {
			unload();
			snprintf(problem, size, "Not enough memory");
			return false;
		}
		arc68kMap(&bus, 0x400000, 0x43FFFF, turned.map, turned.map);
		arcStatePart(&turned, sizeof(turned), NULL);
	}

	arcOutput.width = hw.is->width, arcOutput.height = hw.is->height;
	arcOutput.frameRate = (double) hw.base / TICKS_FRAME;
	arcOutput.soundRate = MIX_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(board.ram), sizeof(board.ram), hw.is->ram };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.video.map[0], sizeof(board.video.map[0]), hw.is->video };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.video.map[1], sizeof(board.video.map[1]), hw.is->video + 0x20000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.video.map[2], sizeof(board.video.map[2]), hw.is->video + 0x40000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.video.sprites, sizeof(board.video.sprites), hw.is->video + 0x74000 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.video.colors, sizeof(board.video.colors), hw.is->video + 0x72000 };
	arcWatched[6] = (struct ArcWork) { (uint8_t*) board.video.table, sizeof(board.video.table), hw.is->video + 0x78000 };
	arcWatched[7] = (struct ArcWork) { (uint8_t*) board.video.scroll, sizeof(board.video.scroll), 0 };
	if (hw.is->eeprom) {
		arcKept = (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };
		const struct ArcMemory* const before = arcMemory("eeprom");
		memset(eeprom.data, 0xFF, sizeof(eeprom.data));
		if (before && before->size == sizeof(eeprom.data)) {
			memcpy(eeprom.data, before->data, sizeof(eeprom.data));
		}
		arcStatePart(&eeprom, sizeof(eeprom), eepromsLoaded);
	}
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(&turned, 0, sizeof(turned));
	clocksSet();
	i4100Power(&board.video);
	arc68kPower(&board.cpu, &bus);
	metroSoundPower();
	eepromPower(&eeprom, EEPROM_WORDS);
	if (hw.is->bank) {
		banksSet(0);
	}
	board.blit = board.timer = NEVER;
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void blankStarts(void) {
	i4100Ask(&board.video, hw.is->blank);
	i4100Blank(&board.video);
	if (hw.is->wants & WANTS_LINES) {
		i4100Ask(&board.video, 4);
	} else if (hw.is->wants & WANTS_OUTSIDE && board.outside) {
		i4100Ask(&board.video, 5);
	}
	board.blanked = 1;
}

static uint64_t earlier(uint64_t a, uint64_t b) {
	return a < b ? a : b;
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	const struct Machine* const m = hw.is;
	uint64_t const blankEnd = arcMameLike ? micros(BLANK_MICROS) : (uint64_t) (LINES - m->height) * TICKS_LINE;
	uint64_t at = 0;
	int line = 0;  // the next one that begins
	clocksSet();
	seen = 0;
	if (!board.late) {
		blankStarts();
	}
	board.late = 0;
	asks(0);
	while (at < TICKS_FRAME) {
		uint64_t const called = m->period ? arcTicks(&board.periodClock, board.calls + 1) : UINT64_MAX;
		uint64_t const lineStart = m->wants & WANTS_LINES && line < m->height ? (uint64_t) (LINES - m->height + line) * TICKS_LINE : UINT64_MAX;
		uint64_t const sound = metroSoundNext();
		uint64_t next = earlier(TICKS_FRAME, earlier(called, lineStart));
		next = earlier(next, earlier((uint64_t) board.blit, (uint64_t) board.timer));
		next = earlier(next, sound == UINT64_MAX ? sound : sound + 1);
		next = board.blanked && blankEnd > at ? earlier(next, blankEnd) : next;
		next = next > at ? next : at;
		board.stopped = 0;
		arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, next));
		if (board.stopped) {  // (what comes next may have changed)
			uint64_t const reached = arcTicks(&board.clock, board.cpu.clock);
			at = reached < next ? reached : next;
			if (at < next) {
				continue;
			}
		}
		at = next;
		if (at >= called) {
			i4100Ask(&board.video, 4);
			board.calls++;
		}
		if (at >= lineStart) {
			if (arcMameLike) {
				drawTo(line + 1);
			}
			if (!(board.video.masked & 2)) {
				i4100Ask(&board.video, 1);
			}
			line++;
		}
		if ((int64_t) at >= board.blit) {
			i4100Ask(&board.video, m->blit);
			board.blit = NEVER;
		}
		if ((int64_t) at >= board.timer) {
			i4100Ask(&board.video, 0);
			board.timer += board.timerStep;
		}
		if (board.blanked && at >= blankEnd) {
			i4100Quiet(&board.video, 5);
			board.blanked = 0;
		}
		if (at > sound) {
			soundLooked(at);
		}
		asks(at);
	}
	drawTo(m->height);
	metroSoundTo(TICKS_FRAME);
	unsigned const samples = (unsigned) arcClockFrame(&board.mixClock, TICKS_FRAME);
	memset(sums, 0, sizeof(sums));
	metroSoundMix(sums, samples);
	arcSoundFinish(sums, samples);
	metroSoundFrame(TICKS_FRAME);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	uint64_t const calls = arcClockFrame(&board.periodClock, TICKS_FRAME);
	board.calls -= m->period ? (int64_t) calls : 0;
	board.blit = board.blit == NEVER ? NEVER : board.blit - TICKS_FRAME;
	board.timer = board.timer == NEVER ? NEVER : board.timer - TICKS_FRAME;
	eepromFrame(&eeprom, (int32_t) ((uint64_t) TICKS_FRAME * 1000000 / hw.base));
}

static void mode(void) {
}

const struct ArcBoard metroBoard = { "Metro's boards with Imagetek's chips", load, unload, power, frame, mode };
