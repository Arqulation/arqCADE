/* Copyright (c) Aaron Giles, David Haywood, Charles MacDonald
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segas16b.cpp, 315_5195.cpp and segaic16_m.cpp (BSD-3-Clause). */

// Sega's System 16B: a 68000 whose whole map is laid out by a chip the program sets (the 315-5195), and a Z80 with a
// YM2151 and a µPD7759 that speaks. Time is counted in dots.

#include "s16b.h"
#include "s16video.h"
#include "s5195.h"
#include "upd7759.h"

#include "../cpu8051.h"
#include "../filter.h"
#include "isgcard.h"
#include "mc8123.h"
#include "s16cipher.h"
#include "s16ports.h"

#include "msm6295.h"
#include "opll.h"
#include "opm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OPM_NAME(x) s16Opm##x
#include "opm.inc"
#define OPLL_NAME(x) s16Opll##x
#include "opll.inc"
struct Samples {
	const uint8_t* rom;
	uint32_t size;
};
#define MSM6295_NAME(x) s16Oki##x
#define MSM6295_BUS const struct Samples
#define MSM6295_ROM(m, s, a) ((a) < (m)->size ? (m)->rom[(a)] : 0)
#include "msm6295.inc"

enum {
	DOT_HERTZ = 25174800 / 4, TICKS_LINE = 400, LINES = 262, TICKS_FRAME = TICKS_LINE * LINES, LINE_BLANK = S16_HEIGHT, LINE_LATCH = 261,
	MAIN_HERTZ = 10000000, MCU_HERTZ = 8000000, Z80_HERTZ = 5000000, OPM_HERTZ = 4000000, SPEECH_STEP = 4,
	RAM_SMALL = 0x4000, RAM_LARGE = 0x40000,
	SMALL_AT = 0x40000,  // where the work RAM is kept on a board that has another RAM besides
	OPLL_HERTZ = 5000000, OPLL_STEP = 72, OKI_HERTZ = 1000000, SAMPLES_HERTZ = 8000, TICK_HERTZ = 10000,
	RAM_MIDDLE = 0x10000, COLORS_AT = 0x20000, COLORS_MORE = 0x1000,  // a board with 64 KiB and 4096 colors: the colors are in board.ram too
};

// The ROM boards, by Sega's numbers
enum RomBoard { ROMS_5358_SMALL, ROMS_5358, ROMS_5521, ROMS_5797, ROMS_KOREAN };  // (the 171-5704 is the 5521 as far as is known; the last isn't Sega's)
// What makes the sound: Sega's Z80, YM2151 and µPD7759, or on Philko's boards a YM2413 that the 68000 plays by itself, an MSM6295
// in the µPD7759's place, or the Z80 there with a plain DAC
enum Sound { SOUND_SEGA, SOUND_OPLL, SOUND_OKI, SOUND_DAC };
enum Stand { STAND_NONE, STAND_TTURF, STAND_WB3 };  // what is done in place of a controller nobody has read out
enum Extra { EXTRA_NONE, EXTRA_ANALOG, EXTRA_FOUR, EXTRA_TRACKS, EXTRA_PUNCH, EXTRA_COPY, EXTRA_HANDS, EXTRA_MAHJONG, EXTRA_PHILKO };

// What the mapper's eight regions lead to
enum Kind { AREA_ROM, AREA_RAM, AREA_SPRITES, AREA_TILES, AREA_TEXT, AREA_COLORS, AREA_IO, AREA_BANKS, AREA_MATH, AREA_COMPARE, AREA_LATCH, AREA_PORT, AREA_SCROLL, AREA_OPLL,
	AREA_CARD, AREA_GAME, AREA_SWITCH };
enum Fixed { FIXED_NONE, FIXED_SPLIT, FIXED_FPOINT, FIXED_FPOINT2, FIXED_LOCK, FIXED_JAIL, FIXED_CARD };  // boards without the mapper: copies, two of Philko's, and
                                        // one whose games come on cards

struct Compare {  // the 315-5250
	uint16_t regs[16];
	uint8_t bit, spare[3];
};

static struct {
	enum RomBoard roms;
	enum Extra extra;
	enum Fixed fixed;
	bool alwaysShown;           // the port that turns the picture on isn't there
	enum Sound sound;
	uint32_t mainHertz, z80Hertz;
	unsigned tickEvery;         // interrupts of level 2: one in this many of 10000 a second; 0 for none
	bool plainColors;           // five bits each of blue, green and red, from the bottom
	struct Samples samples;     // the MSM6295's
	const uint8_t* program;
	uint32_t programSize;
	const uint8_t* soundRom;
	uint32_t speechSize;
	uint32_t ramAt, ramSize;    // the work RAM, in board.ram
	struct S16Rom graphics;
	struct S5195Board map;
	const uint32_t* in[5];      // SERVICE, P1, UNUSED, P2, and P3/P4 stand elsewhere
	const uint32_t* dsw[2];
	const uint32_t* more[10];   // what a game's own controls are on
	const uint32_t* wheel;      // of a set whose P1, P2 and UNUSED are a wheel and a pedal; NULL for another
	const uint32_t* pedal;
	enum Stand stand;
	bool vblankIrq;             // the blank interrupts the 68000 (the controller does where there is one)
	bool mcuTime;               // the controller is what runs now
	const uint8_t* mcuRom;
	uint16_t* sprites16;        // the sprites' ROMs, where they are less than a bank
	const struct ArcMemory *game, *card, *starter;  // a card board's: the 68000's memory for the game, the card, and the program that copies it there
	const uint32_t* switches;   // on the card
	uint8_t* planes;            // its tiles as they were unpacked last
	struct IsgCardTo to[ISG_CARD_PLACES];
	uint8_t* soundOpcodes;      // an MC-8123's first 32 KiB
	unsigned drawn;             // lines of this picture made so far
	bool sprites;               // and its sprites, as their RAM is now
	uint16_t picture[S16_WIDTH * S16_HEIGHT];
} hw;

static struct {
	uint16_t ram[(RAM_LARGE + RAM_SMALL) / 2];
	uint8_t soundRam[0x800];
	struct S5195 chip;          // the mapper
	uint8_t soundBank;          // the speech ROM's bank as written
	struct S16Key key;
	uint8_t converter;          // what is left to read of a lever's place (an MSM6253)
	uint8_t late;               // power came on at the blank's start, and nobody is told of that blank, as MAME has it
	uint8_t asked;              // the 68000's levels that wait, where there are two
	uint8_t samplesOn, samplesLow, sample;  // the DAC's: the Z80 is asked for them, the half that is there, and the last
	uint8_t panel, panelLast;   // the row of a mahjong panel that is read, and the last write to it
	uint16_t scroll[20];        // the layers' places and pages on some copied boards
	uint16_t product[2];        // the 315-5248's two numbers
	struct Compare compare[2];
	struct IsgCard card;
	uint8_t inGame;             // a card board's 68000 has the game
	uint8_t spare[3];
	struct S16Video video;
	struct Upd7759 speech;
	int64_t opmAt, speechAt;    // how far each has run, in its own clocks from the frame's start
	int64_t tickAt;             // the next interrupt of level 2, in 10000ths of a tick
	int64_t sampleAt;           // when the DAC's next is wanted, in the Z80's clocks
	struct {
		struct ArcPair speech[2];
		struct ArcPole mixer;
		int64_t level;
	} out;                      // the filters after the sound chips
} board;

static struct Arc68k cpu;
static struct Arc8051 mcu;
static struct Arc68kBus mainBus;
static struct ArcZ80 z80_;
static struct ArcZ80Bus soundBus;
static struct {
	struct ArcClock main, z80, opm, speech, mcu;
} clocks;
static struct Opm opm;
static struct Opll opll;
static struct Msm6295 oki;
static struct ArcStream streams[2];

// --- What comes after the sound chips ---

// The music's halves meet in an amplifier that takes the top off; the speech goes there through two more, which take off all that isn't
// speech. Then a volume knob, here where MAME has it. (From the parts, as sega/nl_segas16b.cpp has them: Couriersud, CC0-1.0.)
#define MUSIC_GAIN 0.17623   // each half
#define SPEECH_GAIN 0.47858
static const struct ArcPairOf speechFirst = { 7690532, -441898209, 204224880 }, speechSecond = { 7195901, -374791346, 135139493 };  // 3,609 and 3,780 Hz
static const struct ArcPoleOf mixer = { 63472796, 13979556, 190983104 };  // 3,386 Hz
enum { BLOCKED = 163173 };   // 6 Hz

static void filtered(int32_t* sums, unsigned n) {
	static int32_t said[2 * ARC_SOUND_MAX];
	bool const speaks = hw.sound == SOUND_SEGA;
	memset(said, 0, 2 * n * sizeof(said[0]));
	arcStreamMix(&streams[1], said, n);
	for (unsigned i = 0; i < n; i++) {
		int32_t const speech = speaks ? arcPair(&board.out.speech[1], &speechSecond, arcPair(&board.out.speech[0], &speechFirst, said[2 * i])) : 0;
		int32_t const all = arcBlock(&board.out.level, BLOCKED, arcPole(&board.out.mixer, &mixer, speech - sums[2 * i]));
		sums[2 * i] = sums[2 * i + 1] = speaks ? all : all + said[2 * i];  // (one board's DAC comes in after it all)
	}
}

// --- The sound side ---

static void opmTo(int64_t clock) {
	static int16_t out[2 * 1024];
	if (hw.sound == SOUND_OPLL) {
		for (; clock - board.opmAt >= OPLL_STEP; board.opmAt += OPLL_STEP) {
			int32_t const sum = s16OpllClock(&opll);
			arcStreamAdd(&streams[0], sum, sum);
		}
		return;
	}
	while (board.opmAt < clock) {
		int64_t const some = clock - board.opmAt < 64 * 1000 ? clock - board.opmAt : 64 * 1000;
		unsigned const n = s16OpmRun(&opm, (uint32_t) some, out);
		for (unsigned i = 0; i < n; i++) {
			int32_t const both = out[2 * i] + out[2 * i + 1];
			arcStreamAdd(&streams[0], both, both);
		}
		board.opmAt += some;
	}
}

static int64_t opmNow(void) {
	return arcCycles(&clocks.opm, arcTicks(&clocks.z80, arcZ80Now()));
}

static int64_t speechNow(void) {
	return arcCycles(&clocks.speech, arcTicks(&clocks.z80, arcZ80Now()));
}

static void okiTo(int64_t clock) {
	static int32_t out[256];
	unsigned const divider = s16OkiDivider(&oki);
	while (clock - board.speechAt >= divider) {
		int64_t const due = (clock - board.speechAt) / divider;
		unsigned const n = due < 256 ? (unsigned) due : 256;
		if (!s16OkiRun(&hw.samples, &oki, out, n)) {
			memset(out, 0, n * sizeof(out[0]));
		}
		for (unsigned i = 0; i < n; i++) {
			arcStreamAdd(&streams[1], out[i], out[i]);
		}
		board.speechAt += (int64_t) n * divider;
	}
}

static void speechTo(int64_t clock) {
	struct Upd7759* const u = &board.speech;
	if (hw.sound == SOUND_OKI) {
		okiTo(clock);
		return;
	} else if (hw.sound == SOUND_DAC) {
		int32_t const level = (board.sample - 128) * 64;  // (eight of the AD7533's ten bits)
		for (; clock - board.speechAt >= SPEECH_STEP; board.speechAt += SPEECH_STEP) {
			arcStreamAdd(&streams[1], level, level);
		}
		return;
	}
	for (;;) {
		bool const busy = upd7759Busy(u);
		int64_t const room = clock - board.speechAt, step = busy && u->left < room ? u->left : room;
		int64_t const n = (board.speechAt + step) / SPEECH_STEP - board.speechAt / SPEECH_STEP;
		int32_t const level = busy ? u->sample * 128 : 0;
		for (int64_t i = 0; i < n; i++) {
			arcStreamAdd(&streams[1], level, level);
		}
		board.speechAt += step;
		if (!busy) {
			return;
		}
		u->left -= (int32_t) step;
		if (u->left > 0) {
			return;
		}
		if (upd7759Step(u)) {
			z80_.nmi = 1;  // it wants its next byte
		}
	}
}

// When the speech chip next does something, in the Z80's clocks
static void speechPlan(void) {
	if (hw.sound != SOUND_SEGA) {
		z80_.event = hw.sound == SOUND_DAC ? board.sampleAt : INT64_MAX;
		return;
	}
	z80_.event = upd7759Busy(&board.speech) ? arcCycles(&clocks.z80, arcTicks(&clocks.speech, board.speechAt + board.speech.left)) + 1 : INT64_MAX;
}

static void soundEvent(int64_t now) {
	if (hw.sound == SOUND_DAC) {
		for (; board.sampleAt <= now; board.sampleAt += hw.z80Hertz / SAMPLES_HERTZ) {
			z80_.nmi |= board.samplesOn;
		}
		z80_.event = board.sampleAt;
		return;
	}
	speechTo(arcCycles(&clocks.speech, arcTicks(&clocks.z80, now)));
	speechPlan();
	z80_.event = z80_.event <= now ? now + 1 : z80_.event;
}

static void mapSpeech(void) {
	uint8_t const b = board.soundBank;
	uint32_t at = 0;
	if (!hw.speechSize) {
		return;
	}
	switch (hw.roms) {
	case ROMS_5358_SMALL: case ROMS_5358:  // bits 2-5 choose a ROM each, low
		at = (uint32_t) (!(b & 0x20) ? 3 : !(b & 0x10) ? 2 : !(b & 0x08) ? 1 : 0) * 0x10000 + (b & 3) * 0x4000u;
		break;
	case ROMS_5521:
		at = (b >> 3 & 1) * 0x20000u + (b & 7) * 0x4000u;
		break;
	case ROMS_5797:
		at = (b >> 3 & 1) * 0x40000u + (b >> 4 & 1) * 0x20000u + (b & 7) * 0x4000u;
		break;
	case ROMS_KOREAN:
		break;
	}
	at %= hw.speechSize;
	uint32_t const size = hw.speechSize - at < 0x6000 ? hw.speechSize - at : 0x6000;
	arcZ80Map(&soundBus, 0x8000, 0xDFFF, NULL, NULL);
	arcZ80Map(&soundBus, 0x8000, (uint16_t) (0x8000 + size - 1), hw.soundRom + 0x10000 + at, NULL);
}

static uint8_t latchRead(void) {
	z80_.irq = 0;
	return board.chip.toSound;
}

static uint8_t soundRead(uint16_t address) {
	return address == (hw.fixed == FIXED_FPOINT ? 0xE000 : 0xE800) ? latchRead() : 0xFF;
}

static void soundTaken(void) {
	z80_.irq = hw.fixed == FIXED_SPLIT || hw.fixed == FIXED_JAIL ? 0 : z80_.irq;  // (this board's isn't held until the byte is read)
}

static void soundWrite(uint16_t address, uint8_t data) {
	(void) address, (void) data;
}

static uint8_t soundIn(uint16_t port) {
	switch (port >> 6 & 3) {
	case 0:
		if (port & 1) {
			int64_t const now = opmNow();
			return s16OpmStatus(&opm, (uint32_t) (now > board.opmAt ? now - board.opmAt : 0));
		}
		return 0xFF;
	case 2:
		if (hw.sound != SOUND_SEGA) {
			speechTo(speechNow());
			return hw.sound == SOUND_OKI ? s16OkiRead(&oki) : 0xFF;
		}
		speechTo(speechNow());
		speechPlan();
		return upd7759Busy(&board.speech) ? 0 : 0x80;
	case 3:
		return latchRead();
	default:
		return 0xFF;
	}
}

static void soundOut(uint16_t port, uint8_t data) {
	switch (port >> 6 & 3) {
	case 0:
		if (port & 1) {
			opmTo(opmNow());
			s16OpmWrite(&opm, data);
		} else {
			s16OpmAddress(&opm, data);
		}
		break;
	case 1:
		if (hw.sound == SOUND_DAC) {
			board.samplesOn = !(data & 0xC0);
			board.soundBank = data;
			mapSpeech();
		} else if (hw.speechSize) {
			// (In this order: with both going low at once nothing is to start.)
			speechTo(speechNow());
			upd7759Md(&board.speech, !(data & 0x80));
			upd7759Reset(&board.speech, data & 0x40);
			board.soundBank = data;
			mapSpeech();
			speechPlan();
		}
		break;
	case 2:
		speechTo(speechNow());
		if (hw.sound == SOUND_OKI) {
			s16OkiWrite(&hw.samples, &oki, data);
			break;
		} else if (hw.sound == SOUND_DAC) {  // the low half first and two bits up, then the high half, three times over
			if (!(port & 3)) {
				board.samplesLow = data >> 2 & 15;
			} else if ((port & 3) == 1) {
				board.sample = (uint8_t) (data << 4 | board.samplesLow);
			}
			break;
		}
		board.speech.fifo = data;
		speechPlan();
		break;
	default:
		break;
	}
}

// The time by the processor that is running, the 68000 or the controller
static uint64_t nowTicks(void) {
	return hw.mcuTime ? arcTicks(&clocks.mcu, mcu.clock) : arcTicks(&clocks.main, arc68kNow());
}

static void soundSync(void) {
	arcZ80Run(&z80_, &soundBus, arcCycles(&clocks.z80, nowTicks()));
}

// --- The picture ---

static void drawTo(unsigned line) {
	line = line > S16_HEIGHT ? S16_HEIGHT : line;
	if (line > hw.drawn) {
		if (!hw.sprites && board.video.shown) {
			s16Sprites(&board.video, &hw.graphics);
			hw.sprites = true;
		}
		s16Lines(&board.video, &hw.graphics, NULL, hw.drawn, line, hw.picture);
		hw.drawn = line;
	}
}

// Something the picture depends on is about to change: what the beam has passed is as it was.
static void drawNow(void) {
	uint64_t const line = nowTicks() / TICKS_LINE;  // from the blank's start
	if (line > LINES - LINE_BLANK) {
		drawTo((unsigned) line - (LINES - LINE_BLANK) + 1);
	}
}

static void drawColors(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint32_t rgb[2 * COLORS_MORE];
	unsigned const count = hw.graphics.deep ? COLORS_MORE : S16_COLORS;
	const uint16_t* const from = hw.graphics.deep ? board.ram + COLORS_AT / 2 : board.video.color;
	if (hw.plainColors) {
		static uint16_t sega[COLORS_MORE];  // as Sega's have them: each one's lowest bit apart, above the rest
		for (unsigned i = 0; i < count; i++) {
			unsigned const c = from[i], b = c & 31, g = c >> 5 & 31, r = c >> 10 & 31;
			sega[i] = (uint16_t) ((c & 0x8000) | (b & 1) << 14 | (g & 1) << 13 | (r & 1) << 12 | b >> 1 << 8 | g >> 1 << 4 | r >> 1);
		}
		s16Colors(sega, count, rgb);
	} else {
		s16Colors(from, count, rgb);
	}
	for (unsigned i = 0; i < S16_WIDTH * S16_HEIGHT; i++) {
		arcPicture[i] = hw.picture[i] == 0xFFFF ? 0 : rgb[hw.picture[i] & (2 * count - 1)];
	}
}

static void tileBank(unsigned n, uint8_t bank) {
	if (board.video.tileBank[n] != bank) {
		drawNow();
		board.video.tileBank[n] = bank;
	}
}

// --- The math chips of the 171-5797 ---

static void compare(struct Compare* c, bool keep) {
	int16_t const a = (int16_t) c->regs[0], b = (int16_t) c->regs[1], value = (int16_t) c->regs[2];
	int16_t const least = a < b ? a : b, most = a > b ? a : b;
	c->regs[7] = (uint16_t) (value < least ? least : value > most ? most : value);
	c->regs[3] = value < least ? 0x8000 : value > most ? 0x4000 : 0;
	if (keep) {
		c->regs[4] |= (uint16_t) ((c->regs[3] == 0) << (c->bit++ & 15));
	}
}

static uint16_t compareRead(const struct Compare* c, unsigned n) {
	switch (n & 15) {
	case 0: case 1: case 2: case 3: case 4: case 7:
		return c->regs[n & 15];
	case 5: case 6:
		return c->regs[(n & 15) - 4];
	default:
		return 0xFFFF;
	}
}

static void compareWrite(struct Compare* c, unsigned n, uint16_t data, uint16_t mask) {
	switch (n & 15) {
	case 0: case 1: case 2:
		s5195Put(&c->regs[n & 15], data, mask);
		compare(c, (n & 15) == 2);
		break;
	case 4:
		c->regs[4] = 0, c->bit = 0;
		break;
	case 6:
		s5195Put(&c->regs[2], data, mask);
		compare(c, false);
		break;
	default:
		break;
	}
}

static void soundByte(uint8_t data) {
	if (hw.sound == SOUND_OPLL) {
		return;  // (nobody is there to hear it)
	}
	soundSync();
	board.chip.toSound = data;
	z80_.irq = 1;
}

// --- The controller, an i8751 ---

static uint8_t mcuRead(uint16_t address) {
	unsigned const n = address & 0xFF;
	return n < 0x20 && n < 4 ? (uint8_t) s5195Read(n) : 0xFF;
}

static void mcuWrite(uint16_t address, uint8_t data) {
	if ((address & 0xFF) < 0x20) {
		s5195Write(address & 31, data);
	}
}

static uint8_t mcuIn(unsigned port) {
	return port == 1 ? (uint8_t) *hw.in[0] : 0xFF;
}

// (MAME's way for the two not to get in each other's: the 68000 stands still for 20,000 cycles.)
static void mcuOut(unsigned port, uint8_t data) {
	(void) data;
	if (port == 1) {
		int64_t const until = arcCycles(&clocks.main, nowTicks()) + 20000;
		cpu.clock = cpu.clock > until ? cpu.clock : until;
	}
}

static struct Arc8051Bus mcuBus = { .read = mcuRead, .write = mcuWrite, .in = mcuIn, .out = mcuOut };

static void mcuTo(uint64_t ticks) {
	hw.mcuTime = true;
	arc8051Run(&mcu, &mcuBus, arcCycles(&clocks.mcu, ticks));
	hw.mcuTime = false;
}

static void standIn(void) {
	uint16_t* const ram = board.ram;
	if (hw.stand == STAND_TTURF) {
		if (ram[0x1D0 / 2] & 0xFF00) {
			s5195Write(3, (uint8_t) ram[0x1D0 / 2]);
			ram[0x1D0 / 2] &= 0x00FF;
		}
		ram[0x1E6 / 2] = (uint16_t) (*hw.in[0] << 8);
		ram[0x1E8 / 2] = (uint16_t) (*hw.in[1] << 8);
		ram[0x1EA / 2] = (uint16_t) (*hw.in[3] << 8);
	} else if (hw.stand == STAND_WB3 && (ram[8 / 2] & 0x00FF)) {
		s5195Write(3, (uint8_t) (ram[8 / 2] >> 8));
		ram[8 / 2] &= 0xFF00;
	}
}

// --- Controls ---

static uint16_t portRead(uint32_t at) {
	unsigned const n = at >> 1 & 0x1FFF;
	unsigned const group = n >> 11 & 3;
	switch (group == 3 || (group == 1 && hw.extra >= EXTRA_HANDS) ? hw.extra : EXTRA_NONE) {
	case EXTRA_ANALOG:
		return (uint16_t) *hw.more[n >> 1 & 3];
	case EXTRA_FOUR:
		return (uint16_t) *hw.more[n & 3];
	case EXTRA_TRACKS:
		return (uint16_t) (*hw.more[n >> 1 & 7] << 4 >> (8 * (n & 1)));
	case EXTRA_PUNCH:
		if ((n & 0x18) == 0x10) {
			uint8_t const bit = board.converter >> 7;
			board.converter = (uint8_t) (board.converter << 1);
			return (uint16_t) ((cpu.bus & 0xFE) | bit);
		}
		if ((n & 0x18) == 0x18) {  // where the two handles are, by switches at their ends
			uint32_t const left = *hw.more[4], right = *hw.more[3];
			return (uint16_t) (0xF0 | (left < 0x40) << 3 | (left > 0xC0) << 2 | (right < 0x40) << 1 | (right > 0xC0));
		}
		break;
	case EXTRA_HANDS:  // two trackballs on µPD4701s, with the hands' strength on their switches, and a CXD1095
		if (group == 1) {
			if ((n & 3) == 2) {
				return (uint16_t) (*hw.more[8] | *hw.more[9] << 4);
			}
			break;
		}
		if (n & 0x10) {
			return (n & 15) < 2 ? (uint16_t) *hw.more[n & 1] : 0;
		} else {
			unsigned const which = n >> 3 & 1, power = *hw.more[6 + which] & 7;
			unsigned const count = (*hw.more[2 + 2 * which + (n >> 1 & 1)] & 0xFFF) | (power ? 8 | power : 0) << 12;
			return n & 1 ? (uint16_t) (count >> 8) : count & 0xFF;
		}
	case EXTRA_MAHJONG:
		if (group == 1 && ((n & 3) == 1 || (n & 3) == 2)) {
			uint8_t const row = (uint8_t) *hw.more[board.panel];
			return (n & 3) == 2 ? row : row != 0xFF ? 0xFF & ~(1u << board.panel) : 0xFF;
		}
		break;
	default:
		break;
	}
	switch (n >> 11 & 3) {
	case 1:
		if (hw.wheel && (n & 3)) {
			return (n & 3) == 1 ? s16Pedal(*hw.pedal, (uint8_t) *hw.in[1]) : s16Wheel(*hw.wheel, (n & 3) == 2);
		}
		return (uint16_t) *hw.in[n & 3];
	case 2:
		return (uint16_t) *hw.dsw[n & 1 ? 0 : 1];
	default:
		return cpu.bus;
	}
}

static void portWrite(uint32_t at, uint16_t data) {
	unsigned const n = at >> 1 & 0x1FFF;
	if (hw.extra == EXTRA_PUNCH && (n & 0x1818) == 0x1810) {
		static const uint8_t from[4] = { 0, 1, 2, 0 };
		board.converter = (uint8_t) *hw.more[from[n & 3]];
	}
	if (n >> 11 & 3) {
		return;
	}
	if (hw.extra == EXTRA_MAHJONG) {
		board.panel = (uint8_t) ((board.panel + (~board.panelLast & data & 4 ? 1 : 0)) % 6);
		board.panelLast = (uint8_t) data;
	}
	// Bit 6 turns the picture over, 5 lights the screen, 3 and 2 are lamps, 1 and 0 the coin counters
	uint8_t const flip = data >> 6 & 1, shown = hw.alwaysShown || (data >> 5 & 1);
	if (board.video.flip != flip || board.video.shown != shown) {
		drawNow();
		board.video.flip = flip, board.video.shown = shown;
	}
}

static uint16_t mainRead(const struct S5195Area* a, uint32_t at, uint16_t mask) {
	(void) mask;
	switch (a->kind) {
	case AREA_SPRITES:
		return board.video.sprite[at >> 1];
	case AREA_IO:
		return portRead(at);
	case AREA_PORT:
		return (uint16_t) *hw.more[a->at + (at >> 1)];
	case AREA_SCROLL:
		return board.scroll[at >> 1];
	case AREA_MATH:
		switch (at >> 12 & 3) {
		case 0: {
			int32_t const product = (int16_t) board.product[0] * (int16_t) board.product[1];
			unsigned const n = at >> 1 & 3;
			return n < 2 ? board.product[n] : (uint16_t) (n == 2 ? product >> 16 : product);
		}
		case 1:
			return compareRead(&board.compare[0], at >> 1);
		default:
			return cpu.bus;
		}
	case AREA_COMPARE:
		return compareRead(&board.compare[1], at >> 1);
	case AREA_CARD:
		return isgCardRead(&board.card, a->at + (at & ~1u), (uint16_t) *hw.switches);
	default:
		return cpu.bus;
	}
}

// --- The board whose games come on cards ---

// The tiles' planes have changed: at is a byte of theirs.
static void tilesChanged(uint32_t at) {
	const uint8_t* const planes = hw.to[1].data;
	uint32_t const plane = hw.to[1].size / 3, row = at % plane;
	uint8_t* const dots = hw.graphics.tiles + 8 * row;
	hw.planes[at] = planes[at];
	for (unsigned x = 0; x < 8; x++) {
		dots[x] = (uint8_t) ((planes[row] >> (7 - x) & 1) | (planes[plane + row] >> (7 - x) & 1) << 1 | (planes[2 * plane + row] >> (7 - x) & 1) << 2);
	}
}

// After a state, or power: those that aren't as they were unpacked last
static void tilesAgain(void) {
	enum { SOME = 4096 };
	for (uint32_t at = 0; at < hw.to[1].size; at += SOME) {
		if (memcmp(hw.planes + at, hw.to[1].data + at, SOME)) {
			for (uint32_t i = at; i < at + SOME; i++) {
				tilesChanged(i);
			}
		}
	}
}

static void gameMap(void) {
	hw.map.areas[0].read = board.inGame ? hw.game->data : hw.starter->data;
}

static void switchWrite(bool program, uint16_t data) {
	if (!program) {                                // the Z80 runs, from its reset on, or not
		soundSync();
		arcZ80Reset(&z80_);
		z80_.held = data != 0;
	} else if (data) {
		board.inGame = 1;
		gameMap();
		s5195Map();
	}
}

static void mainWrite(const struct S5195Area* a, uint32_t at, uint16_t data, uint16_t mask) {
	switch (a->kind) {
	case AREA_SPRITES:
		s5195Put(&board.video.sprite[at >> 1], data, mask);
		hw.sprites = false;
		break;
	case AREA_TEXT:
		if (at >= 0xE80) {  // the layers' places and pages
			drawNow();
		}
		s5195Put(&board.video.text[at >> 1], data, mask);
		break;
	case AREA_IO:
		portWrite(at, data);
		break;
	case AREA_LATCH:
		if (mask & 0xFF) {
			soundByte((uint8_t) data);
		}
		break;
	case AREA_SCROLL:
		s5195Put(&board.scroll[at >> 1], data, mask);
		break;
	case AREA_BANKS:
		if (mask & 0xFF) {
			tileBank(at >> 1 & 1, data & 7);
		}
		break;
	case AREA_MATH:
		switch (at >> 12 & 3) {
		case 0:
			s5195Put(&board.product[at >> 1 & 1], data, mask);
			break;
		case 1:
			compareWrite(&board.compare[0], at >> 1, data, mask);
			break;
		case 2:
			if (mask & 0xFF) {
				tileBank(at >> 1 & 1, data & 7);
			}
			break;
		default:
			break;
		}
		break;
	case AREA_COMPARE:
		compareWrite(&board.compare[1], at >> 1, data, mask);
		break;
	case AREA_CARD: case AREA_SWITCH:
		data = mask == 0xFF00 ? (uint16_t) (data & 0xFF00) | data >> 8 : mask == 0xFF ? (uint16_t) ((data & 0xFF) * 0x101) : data;  // (a byte is on both halves)
		if (a->kind == AREA_SWITCH) {
			switchWrite(at & 2, data);
		} else {
			isgCardWrite(&board.card, a->at + (at & ~1u), data);
		}
		break;
	case AREA_OPLL: {
		uint8_t const byte = (uint8_t) (mask & 0xFF00 ? data >> 8 : data);
		opmTo(arcCycles(&clocks.opm, nowTicks()));
		if (at & 2) {
			s16OpllWrite(&opll, byte);
		} else {
			s16OpllAddress(&opll, byte);
		}
		break;
	}
	default:
		break;  // (a write to a ROM is lost, and one set counts on it)
	}
}

// --- Interrupts of two levels ---

static void ask(int level) {
	board.asked |= (uint8_t) (1u << level);
	s5195Irq(board.asked & 0x10 ? 4 : 2);
}

static void bothTaken(int level) {
	board.asked &= (uint8_t) ~(1u << level) & 0x14;
	s5195Irq(board.asked & 0x10 ? 4 : board.asked ? 2 : 0);
}

// --- Loading ---

static void clockRates(void) {
	clocks.z80.hertz = hw.z80Hertz, clocks.opm.hertz = hw.sound == SOUND_OPLL ? OPLL_HERTZ : OPM_HERTZ;
	clocks.speech.hertz = hw.sound == SOUND_OKI ? OKI_HERTZ : UPD7759_CLOCK, clocks.mcu.hertz = MCU_HERTZ / ARC_8051_DIVIDER;
}

static void stateLoaded(void) {
	arc68kLoaded(&cpu);
	arcZ80Loaded(&z80_);
	s16OpmLoaded(&opm);
	s16OpllLoaded(&opll);
	s16OkiLoaded(&oki);
	arc8051Loaded(&mcu);
	arcStreamLoaded(&streams[0]);
	arcStreamLoaded(&streams[1]);
	s16VideoLoaded(&board.video);
	upd7759Loaded(&board.speech);
	board.opmAt = board.opmAt < -100000 || board.opmAt > 100000 ? 0 : board.opmAt;
	board.speechAt = board.speechAt < -100000 || board.speechAt > 100000 ? 0 : board.speechAt;
	board.out.level = board.out.level < -((int64_t) 1 << 59) || board.out.level > (int64_t) 1 << 59 ? 0 : board.out.level;
	struct ArcClock* const all = &clocks.main;
	for (unsigned i = 0; i < sizeof(clocks) / sizeof(*all); i++) {
		all[i].base = DOT_HERTZ;
		all[i].rest %= DOT_HERTZ;
	}
	clockRates();
	board.asked &= 0x14;
	board.sampleAt = board.sampleAt < 0 || board.sampleAt > 1000000 ? 0 : board.sampleAt;
	board.tickAt = board.tickAt < 0 || board.tickAt > (int64_t) 2 * TICKS_FRAME * TICK_HERTZ ? 0 : board.tickAt;
	board.panel %= 6;
	board.inGame &= 1;
	isgCardLoaded(&board.card);
	if (hw.fixed == FIXED_CARD) {
		gameMap();
		tilesAgain();
	}
	mapSpeech();
	s5195Map();
	s5195Irq(board.chip.irq & 7);
	speechPlan();
}

// An area as the tables below have it: where it is, and for the program and the work RAM what part of them
struct Place {
	uint8_t region, kind;
	uint32_t size, from;  // from: in the program or board.ram; which of hw.more, for a port
	uint32_t first, last;
};

static void area(unsigned n, const struct Place* p) {
	struct S5195Area* const a = &hw.map.areas[n];
	*a = (struct S5195Area) { .region = p->region, .kind = p->kind, .size = p->size, .there = UINT32_MAX, .first = p->first, .last = p->last };
	switch (p->kind) {
	case AREA_ROM:
		a->there = hw.programSize > p->from ? hw.programSize - p->from : 0;
		a->read = hw.program + (a->there ? p->from : 0);
		break;
	case AREA_RAM:
		a->read = a->write = (uint8_t*) board.ram + p->from;
		break;
	case AREA_TILES:
		a->read = a->write = (uint8_t*) board.video.tile;
		a->half = 0x10000;
		break;
	case AREA_TEXT:
		a->read = (const uint8_t*) board.video.text;  // (what is written changes the picture there and then)
		a->half = a->at = 0x10000;
		break;
	case AREA_COLORS:
		a->read = a->write = p->from ? (uint8_t*) board.ram + p->from : (uint8_t*) board.video.color;
		break;
	case AREA_BANKS:
		a->writeOnly = true;
		break;
	case AREA_PORT: case AREA_CARD:
		a->at = p->from;
		break;
	case AREA_GAME:
		a->read = hw.card->data;
		a->there = p->size;
		break;
	default:
		break;
	}
}

static void areas(void) {
	static const struct Place split[] = {
		{ 0, AREA_ROM, 0x40000, 0, 0x000000, 0x03FFFF }, { 0, AREA_RAM, 0x40000, 0, 0x200000, 0x23FFFF }, { 0, AREA_BANKS, 0x10000, 0, 0x3F0000, 0x3FFFFF },
		{ 0, AREA_TILES, 0x10000, 0, 0x400000, 0x40FFFF }, { 0, AREA_TEXT, 0x1000, 0, 0x410000, 0x410FFF }, { 0, AREA_SPRITES, 0x800, 0, 0x440000, 0x4407FF },
		{ 0, AREA_COLORS, 0x1000, 0, 0x840000, 0x840FFF }, { 0, AREA_IO, 0x4000, 0, 0xC40000, 0xC43FFF }, { 0, AREA_LATCH, 2, 0, 0x123406, 0x123407 },
		{ 0, AREA_RAM, 0x4000, SMALL_AT, 0xFFC000, 0xFFFFFF }, { 0 },
	};
	static const struct Place fpoint[] = {  // (its ports in the order of EXTRA_COPY's)
		{ 0, AREA_ROM, 0x100000, 0, 0x000000, 0x0BFFFF }, { 0, AREA_TILES, 0x10000, 0, 0x400000, 0x40FFFF }, { 0, AREA_TEXT, 0x1000, 0, 0x410000, 0x410FFF },
		{ 0, AREA_SPRITES, 0x1000, 0, 0x440000, 0x440FFF }, { 0, AREA_LATCH, 2, 0, 0x600006, 0x600007 }, { 0, AREA_PORT, 4, 3, 0x600000, 0x600003 },
		{ 0, AREA_PORT, 8, 0, 0x601000, 0x601005 }, { 0, AREA_COLORS, 0x1000, 0, 0x840000, 0x840FFF }, { 0, AREA_SCROLL, 0x40, 0, 0xC46000, 0xC46027 },
		{ 0, AREA_RAM, 0x4000, SMALL_AT, 0xFFC000, 0xFFFFFF }, { 0 },
	};
	static const struct Place fpoint2[] = {
		{ 0, AREA_ROM, 0x20000, 0, 0x000000, 0x01FFFF }, { 0, AREA_PORT, 2, 2, 0x02000E, 0x02000F }, { 0, AREA_SCROLL, 0x40, 0, 0x0A0000, 0x0A0027 },
		{ 0, AREA_TILES, 0x10000, 0, 0x400000, 0x40FFFF }, { 0, AREA_TEXT, 0x1000, 0, 0x410000, 0x410FFF }, { 0, AREA_SPRITES, 0x800, 0, 0x440000, 0x4407FF },
		{ 0, AREA_PORT, 2, 0, 0x443002, 0x443003 }, { 0, AREA_COLORS, 0x1000, 0, 0x840000, 0x840FFF }, { 0, AREA_PORT, 2, 4, 0x843018, 0x843019 },
		{ 0, AREA_LATCH, 2, 0, 0xFE0004, 0xFE0005 }, { 0, AREA_PORT, 2, 1, 0xFE000C, 0xFE000D }, { 0, AREA_RAM, 0x4000, SMALL_AT, 0xFFC000, 0xFFFFFF }, { 0 },
	};
	static const struct Place lock[] = {  // (the ports in the order of EXTRA_PHILKO's)
		{ 0, AREA_ROM, 0x100000, 0, 0x000000, 0x0BFFFF }, { 0, AREA_BANKS, 0x10000, 0, 0x3F0000, 0x3FFFFF }, { 0, AREA_TILES, 0x10000, 0, 0x400000, 0x40FFFF },
		{ 0, AREA_TEXT, 0x1000, 0, 0x410000, 0x410FFF }, { 0, AREA_SPRITES, 0x800, 0, 0x440000, 0x4407FF }, { 0, AREA_COLORS, 0x2000, COLORS_AT, 0x840000, 0x841FFF },
		{ 0, AREA_PORT, 8, 0, 0xC41000, 0xC41005 }, { 0, AREA_PORT, 4, 3, 0xC42000, 0xC42003 }, { 0, AREA_LATCH, 2, 0, 0x777706, 0x777707 },
		{ 0, AREA_RAM, RAM_MIDDLE, 0, 0xFF0000, 0xFFFFFF }, { 0 },
	};
	static const struct Place jail[] = {
		{ 0, AREA_ROM, 0x80000, 0, 0x000000, 0x07FFFF }, { 0, AREA_RAM, 0x40000, 0, 0x200000, 0x23FFFF }, { 0, AREA_BANKS, 0x10000, 0, 0x3F0000, 0x3FFFFF },
		{ 0, AREA_TILES, 0x10000, 0, 0x400000, 0x40FFFF }, { 0, AREA_TEXT, 0x1000, 0, 0x410000, 0x410FFF }, { 0, AREA_SPRITES, 0x800, 0, 0x440000, 0x4407FF },
		{ 0, AREA_COLORS, 0x1000, 0, 0x840000, 0x840FFF }, { 0, AREA_PORT, 8, 0, 0xC41000, 0xC41005 }, { 0, AREA_PORT, 4, 3, 0xC42000, 0xC42003 },
		{ 0, AREA_LATCH, 2, 0, 0x123406, 0x123407 }, { 0, AREA_RAM, 0x4000, SMALL_AT, 0xFFC000, 0xFFFFFF }, { 0 },
	};
	static const struct Place card[] = {
		{ 0, AREA_ROM, 0x100000, 0, 0x000000, 0x0FFFFF }, { 0, AREA_RAM, 0x40000, 0, 0x200000, 0x23FFFF }, { 0, AREA_BANKS, 0x10000, 0, 0x3F0000, 0x3FFFFF },
		{ 0, AREA_TILES, 0x10000, 0, 0x400000, 0x40FFFF }, { 0, AREA_TEXT, 0x1000, 0, 0x410000, 0x410FFF }, { 0, AREA_SPRITES, 0x800, 0, 0x440000, 0x4407FF },
		{ 0, AREA_COLORS, 0x1000, 0, 0x840000, 0x840FFF }, { 0, AREA_IO, 0x4000, 0, 0xC40000, 0xC43FFF }, { 0, AREA_CARD, 8, 0, 0xE00000, 0xE00007 },
		{ 0, AREA_CARD, 0x10, 0x10, 0xE80000, 0xE8000B }, { 0, AREA_GAME, 0x20000, 0, 0xEE0000, 0xEFFFFF }, { 0, AREA_LATCH, 2, 0, 0xFE0006, 0xFE0007 },
		{ 0, AREA_SWITCH, 4, 0, 0xFE0008, 0xFE000B }, { 0, AREA_RAM, 0x4000, SMALL_AT, 0xFFC000, 0xFFFFFF }, { 0 },
	};
	static const struct Place roms[][4] = {
		[ROMS_5358_SMALL] = { { 0, AREA_ROM, 0x20000, 0, 0, 0 }, { 1, AREA_ROM, 0x20000, 0x10000, 0, 0 }, { 2, AREA_ROM, 0x20000, 0x20000, 0, 0 } },
		[ROMS_5358] = { { 0, AREA_ROM, 0x20000, 0, 0, 0 }, { 1, AREA_ROM, 0x20000, 0x20000, 0, 0 }, { 2, AREA_ROM, 0x20000, 0x40000, 0, 0 } },
		[ROMS_5521] = { { 0, AREA_ROM, 0x40000, 0, 0, 0 }, { 1, AREA_ROM, 0x40000, 0x40000, 0, 0 }, { 2, AREA_BANKS, 0x10000, 0, 0, 0 } },
		[ROMS_5797] = { { 0, AREA_ROM, 0x80000, 0, 0, 0 }, { 1, AREA_MATH, 0x4000, 0, 0, 0 }, { 2, AREA_COMPARE, 0x10000, 0, 0, 0 } },
		[ROMS_KOREAN] = { { 0, AREA_ROM, 0x40000, 0, 0, 0 }, { 1, AREA_OPLL, 0x10000, 0, 0, 0 } },
	};
	const struct Place rest[] = {
		{ 3, AREA_RAM, hw.ramSize, 0, 0, 0 }, { 4, AREA_SPRITES, 0x800, 0, 0, 0 }, { 5, AREA_TILES, 2 * S16_TILE_WORDS, 0, 0, 0 },
		{ 5, AREA_TEXT, 2 * S16_TEXT_WORDS, 0, 0, 0 }, { 6, AREA_COLORS, 2 * S16_COLORS, 0, 0, 0 }, { 7, AREA_IO, 0x4000, 0, 0, 0 }, { 0 },
	};
	unsigned n = 0;
	static const struct Place* const fixed[] = { [FIXED_SPLIT] = split, [FIXED_FPOINT] = fpoint, [FIXED_FPOINT2] = fpoint2, [FIXED_LOCK] = lock, [FIXED_JAIL] = jail,
		[FIXED_CARD] = card };
	const struct Place* p = hw.fixed != FIXED_NONE ? fixed[hw.fixed] : roms[hw.roms];
	for (; p->size; p++) {
		area(n++, p);
	}
	for (p = rest; hw.fixed == FIXED_NONE && p->size; p++) {
		area(n++, p);
	}
}

// The tiles' ROMs: three, of a plane each. Sets from a collection for a console have them as one file of two dots a byte, whose highest bits are unused.
static struct ArcMemory* tilesFind(void) {
	struct ArcMemory* const packed = arcMemory("tiles:packed");
	uint32_t const plane = packed ? packed->size / 4 : 0;
	uint8_t* const planes = calloc(plane ? plane : 1, 3);
	if (!packed || !planes) {
		free(planes);
		return arcMemory("tiles");
	}
	for (uint32_t i = 0; i < 8 * plane; i++) {
		unsigned const dot = packed->data[i / 2] >> (i & 1 ? 0 : 4);
		for (unsigned n = 0; n < 3; n++) {
			planes[n * plane + i / 8] |= (uint8_t) ((dot >> n & 1) << (7 - i % 8));
		}
	}
	memcpy(packed->data, planes, 3 * (size_t) plane);
	packed->size = 3 * plane;
	free(planes);
	return packed;
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory* const program = arcMemory("maincpu");
	struct ArcMemory* const tiles = tilesFind();
	struct ArcMemory* const sprites = arcMemory("sprites");
	struct ArcMemory* const sound = arcMemory("soundcpu");
	memset(&hw, 0, sizeof(hw));
	static const struct {
		const char* init;
		uint8_t roms, extra;
	} boards[] = {
		{ "generic_5358_small", ROMS_5358_SMALL, EXTRA_NONE }, { "generic_5358", ROMS_5358, EXTRA_NONE }, { "generic_5521", ROMS_5521, EXTRA_NONE },
		{ "generic_5704", ROMS_5521, EXTRA_NONE }, { "generic_5797", ROMS_5797, EXTRA_NONE }, { "sdi_5358_small", ROMS_5358_SMALL, EXTRA_ANALOG },
		{ "exctleag_5358", ROMS_5358, EXTRA_ANALOG }, { "defense_5358_small", ROMS_5358_SMALL, EXTRA_ANALOG },
		{ "aliensyn7_5358_small", ROMS_5358_SMALL, EXTRA_NONE }, { "altbeas4_5521", ROMS_5521, EXTRA_NONE },
		{ "shinobi4_5521", ROMS_5521, EXTRA_NONE }, { "shinobi3_5358", ROMS_5358, EXTRA_NONE }, { "cencourt_5358", ROMS_5358, EXTRA_FOUR }, { "passshtj_5358", ROMS_5358, EXTRA_FOUR },
		{ "dunkshot_5358_small", ROMS_5358_SMALL, EXTRA_TRACKS },
		{ "timescan_5358_small", ROMS_5358_SMALL, EXTRA_NONE }, { "sjryuko_5358_small", ROMS_5358_SMALL, EXTRA_MAHJONG },
		{ "hwchamp_5521", ROMS_5521, EXTRA_PUNCH }, { "aceattac_5358", ROMS_5358, EXTRA_HANDS }, { "generic_bootleg", ROMS_5521, EXTRA_COPY }, { "fpointbla", ROMS_5521, EXTRA_COPY }, { "tturf_5704", ROMS_5521, EXTRA_NONE }, { "wb3_5704", ROMS_5521, EXTRA_NONE },
		{ "generic_korean", ROMS_KOREAN, EXTRA_NONE }, { "snapper", ROMS_KOREAN, EXTRA_NONE }, { "lockonph", ROMS_KOREAN, EXTRA_PHILKO },
		{ "isgsm", ROMS_5521, EXTRA_NONE }, { "shinfz", ROMS_5521, EXTRA_NONE }, { "tetrbx", ROMS_5521, EXTRA_NONE },
	};
	bool known = false;
	for (size_t i = 0; i < sizeof(boards) / sizeof(boards[0]); i++) {
		if (!strcmp(set->init, boards[i].init)) {
			hw.roms = boards[i].roms, hw.extra = boards[i].extra;
			known = true;
		}
	}
	bool const large = !strcmp(set->machine, "system16c");
	static const struct {
		const char* machine;
		uint8_t cipher;
		bool sound;
	} machines[] = {
		{ "system16b", S16_PLAIN, false }, { "system16b_5797", S16_PLAIN, false }, { "system16c", S16_PLAIN, false },
		{ "system16b_mc8123", S16_PLAIN, true }, { "system16b_fd1089a", S16_FD1089A, false }, { "system16b_fd1089b", S16_FD1089B, false },
		{ "system16b_fd1094", S16_FD1094, false }, { "system16b_fd1094_5797", S16_FD1094, false },
		{ "hwchamp", S16_PLAIN, false }, { "hwchamp_fd1094", S16_FD1094, false }, { "aceattacb_fd1094", S16_FD1094, false },
		{ "system16b_split", S16_APART, false }, { "fpointbl", S16_PLAIN, false }, { "fpointbla", S16_SWAPPED, false }, { "system16b_i8751", S16_PLAIN, false }, { "system16b_i8751_5797", S16_PLAIN, false },
		{ "atomicp", S16_PLAIN, false }, { "lockonph", S16_PLAIN, false }, { "dfjail", S16_PLAIN, false },
		{ "isgsm", S16_PLAIN, false },
	};
	bool there = false, soundCipher = false;
	enum S16Cipher cipher = S16_PLAIN;
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		if (!strcmp(set->machine, machines[i].machine)) {
			there = true;
			cipher = (enum S16Cipher) machines[i].cipher, soundCipher = machines[i].sound;
		}
	}
	known &= there;
	if (!known) {
		snprintf(problem, size, "arqCADE can't run this set yet (%s, %s)", set->machine, set->init);
		return false;
	}
	hw.sound = !strcmp(set->machine, "atomicp") ? SOUND_OPLL : !strcmp(set->machine, "lockonph") ? SOUND_OKI : !strcmp(set->machine, "dfjail") ? SOUND_DAC : SOUND_SEGA;
	hw.graphics.deep = hw.sound == SOUND_OKI;
	hw.plainColors = hw.sound == SOUND_OKI || hw.sound == SOUND_DAC;
	bool const cards = !strcmp(set->machine, "isgsm");
	hw.mainHertz = hw.plainColors ? 8000000 : cards ? 16000000 : MAIN_HERTZ;
	hw.z80Hertz = hw.sound == SOUND_OKI ? 4000000 : hw.sound == SOUND_DAC ? 8000000 : Z80_HERTZ;
	hw.tickEvery = !strcmp(set->init, "generic_korean") ? 1 : !strcmp(set->init, "snapper") ? 4 : 0;
	if (hw.sound == SOUND_DAC) {  // (its sound ROMs are switched as on Sega's 171-5521)
		hw.roms = ROMS_5521, hw.extra = EXTRA_PHILKO;
	}
	bool const bare = hw.sound == SOUND_OPLL;  // no sprites, and no processor for the sound
	if (!program || !tiles || (!bare && (!sprites || !sound || sound->size < 0x10000)) || !s16Tiles(&hw.graphics, tiles->data, (uint32_t) tiles->size)) {
		snprintf(problem, size, "arqCADE has no board for this set");
		return false;
	}
	arcWordsToHost(program->data, program->size);
	hw.program = program->data, hw.programSize = (uint32_t) program->size;
	if (cards) {
		struct ArcMemory* const starter = arcMemory("bios");
		struct ArcMemory* const card = arcMemory("gamecart_rgn");
		hw.to[0] = (struct IsgCardTo) { sprites->data, (uint32_t) sprites->size, NULL }, hw.to[1] = (struct IsgCardTo) { tiles->data, (uint32_t) tiles->size, tilesChanged };
		hw.to[2] = (struct IsgCardTo) { sound->data, (uint32_t) sound->size, NULL }, hw.to[3] = (struct IsgCardTo) { program->data, (uint32_t) program->size, NULL };
		hw.planes = calloc(1, tiles->size);
		if (!hw.planes || program->size < 0x100000 || tiles->size % 0x3000 || !isgCardLoad(set->init, starter, card, hw.to)) {
			snprintf(problem, size, "This set's start-up program or card is missing");
			return false;
		}
		hw.game = program, hw.card = card, hw.starter = starter, hw.switches = arcPort("CARDDSW");
		hw.program = starter->data;
	}
	if (!bare) {
		arcWordsToHost(sprites->data, sprites->size);
		hw.graphics.sprites = (const uint16_t*) (const void*) sprites->data;
		hw.graphics.spriteBanks = (uint32_t) (sprites->size / 0x20000);
	}
	if (!bare && !hw.graphics.spriteBanks) {  // (less than one: it repeats)
		hw.sprites16 = malloc(0x20000);
		for (uint32_t at = 0; hw.sprites16 && at < 0x20000; at++) {
			((uint8_t*) hw.sprites16)[at] = sprites->data[at % sprites->size];
		}
		hw.graphics.sprites = hw.sprites16, hw.graphics.spriteBanks = hw.sprites16 != NULL;
	}
	hw.graphics.bankShift = 12;
	if (!bare) {
		hw.soundRom = sound->data, hw.speechSize = (uint32_t) sound->size - 0x10000;
	}
	const struct ArcMemory* const samples = arcMemory("oki");
	if (hw.sound == SOUND_OKI && samples) {
		hw.samples = (struct Samples) { samples->data, (uint32_t) samples->size };
	}
	hw.vblankIrq = true;
	hw.fixed = !strcmp(set->machine, "system16b_split") ? FIXED_SPLIT : !strcmp(set->machine, "fpointbl") ? FIXED_FPOINT
		: !strcmp(set->machine, "fpointbla") ? FIXED_FPOINT2 : hw.sound == SOUND_OKI ? FIXED_LOCK : hw.sound == SOUND_DAC ? FIXED_JAIL : cards ? FIXED_CARD : FIXED_NONE;
	hw.alwaysShown = hw.fixed == FIXED_FPOINT || hw.fixed == FIXED_FPOINT2 || hw.sound != SOUND_SEGA;
	hw.graphics.spriteWords = hw.fixed == FIXED_FPOINT ? 0x800 : 0x400;
	hw.graphics.spriteLeft = hw.fixed == FIXED_FPOINT ? -75 : hw.fixed == FIXED_FPOINT2 ? -60 : -184;
	hw.graphics.spriteTop = hw.fixed == FIXED_FPOINT || hw.fixed == FIXED_FPOINT2 ? 2 : 0;
	if (!strncmp(set->machine, "system16b_i8751", 15)) {
		const struct ArcMemory* const rom = arcMemory("mcu");
		hw.stand = !strcmp(set->init, "tturf_5704") ? STAND_TTURF : !strcmp(set->init, "wb3_5704") ? STAND_WB3 : STAND_NONE;
		if (hw.stand == STAND_NONE) {
			if (!rom || rom->size != 0x1000) {
				snprintf(problem, size, "This set's protection controller is missing");
				return false;
			}
			hw.mcuRom = mcuBus.rom = rom->data, mcuBus.mask = 0xFFF;
			hw.vblankIrq = false;
		}
	}
	const struct ArcMemory* const soundKey = arcMemory("soundcpu:key");
	if (soundCipher && (!soundKey || soundKey->size < 0x2000)) {
		snprintf(problem, size, "This set's decryption key is missing");
		return false;
	}
	memset(&mainBus, 0, sizeof(mainBus));
	hw.map.chip = &board.chip, hw.map.cpu = &cpu, hw.map.bus = &mainBus;
	hw.map.fixed = hw.fixed != FIXED_NONE, hw.map.nothing = hw.fixed == FIXED_SPLIT ? 0xFFFF : 0;
	hw.map.read = mainRead, hw.map.write = mainWrite, hw.map.sound = soundByte;
	s5195Load(&hw.map);
	if (hw.tickEvery) {
		mainBus.acknowledge = bothTaken;
	}
	if (!s16CipherLoad(cipher, program, &mainBus, &board.key, problem, size)) {
		return false;
	}
	if (soundCipher) {
		hw.soundOpcodes = malloc(0x8000);
		if (!hw.soundOpcodes) {
			snprintf(problem, size, "There isn't enough memory");
			return false;
		}
		mc8123Decrypt(soundKey->data, sound->data, hw.soundOpcodes, 0x8000);
	}
	hw.ramSize = large ? RAM_LARGE : hw.fixed == FIXED_LOCK ? RAM_MIDDLE : RAM_SMALL;
	hw.ramAt = hw.fixed != FIXED_NONE && hw.fixed != FIXED_LOCK ? SMALL_AT : 0;
	static const char* const in[4] = { "SERVICE", "P1", "UNUSED", "P2" };
	static const char* const more[][10] = {
		[EXTRA_NONE] = { "" }, [EXTRA_ANALOG] = { "ANALOGX1", "ANALOGY1", "ANALOGX2", "ANALOGY2" }, [EXTRA_FOUR] = { "P1", "P2", "P3", "P4" },
		[EXTRA_TRACKS] = { "ANALOGX1", "ANALOGY1", "ANALOGX2", "ANALOGY2", "ANALOGX3", "ANALOGY3", "ANALOGX4", "ANALOGY4" },
		[EXTRA_PUNCH] = { "MONITOR", "RIGHT", "LEFT", "RIGHT_LIMIT", "LEFT_LIMIT" },
		[EXTRA_HANDS] = { "HANDX1", "HANDX2", "TRACKX1", "TRACKY1", "TRACKX2", "TRACKY2", "HANDY1", "HANDY2", "DIAL1", "DIAL2" },
		[EXTRA_PHILKO] = { "P1", "P2", "SERVICE", "DSW1", "DSW2" },
		[EXTRA_COPY] = { "SERVICE", "P1", "P2", "DSW2", "DSW1" },
		[EXTRA_MAHJONG] = { "MJ0", "MJ1", "MJ2", "MJ3", "MJ4", "MJ5" },
	};
	for (unsigned i = 0; i < 4; i++) {
		hw.in[i] = arcPort(in[i]);
	}
	for (unsigned i = 0; i < 10; i++) {
		hw.more[i] = arcPort(more[hw.extra][i] ? more[hw.extra][i] : "");
	}
	if (hw.extra == EXTRA_PUNCH || hw.extra == EXTRA_HANDS) {
		arcPortsHands(ARC_HANDS_PAIRS);
	}
	hw.graphics.shortCodes = !strcmp(set->init, "dunkshot_5358_small") || !strcmp(set->init, "timescan_5358_small") || !strcmp(set->init, "sjryuko_5358_small");
	hw.wheel = arcPort("STEER") != arcPort("") ? arcPort("STEER") : NULL, hw.pedal = arcPort("ACCEL");
	hw.dsw[0] = arcPort("DSW1"), hw.dsw[1] = arcPort("DSW2");
	areas();

	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.event = soundEvent, soundBus.acknowledge = soundTaken;
	if (!bare) {
		arcZ80Map(&soundBus, 0, hw.sound == SOUND_OKI ? 0xF7FF : 0x7FFF, hw.soundRom, NULL);
	}
	for (unsigned page = 0; hw.soundOpcodes && page < 0x80; page++) {
		soundBus.fetch[page] = hw.soundOpcodes + 256 * page;
	}
	arcZ80Map(&soundBus, 0xF800, 0xFFFF, board.soundRam, board.soundRam);

	arcOutput.width = S16_WIDTH, arcOutput.height = S16_HEIGHT;
	arcOutput.frameRate = (double) DOT_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = OPM_HERTZ / 64.0;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { ARC_BIG(board.ram + hw.ramAt), hw.ramSize, 0x1000000 - hw.ramSize };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.video.tile, sizeof(board.video.tile), 0x400000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.video.text, sizeof(board.video.text), 0x410000 };
	arcWatched[3] = hw.graphics.deep ? (struct ArcWork) { (uint8_t*) board.ram + COLORS_AT, 2 * COLORS_MORE, 0x840000 }
		: (struct ArcWork) { (uint8_t*) board.video.color, sizeof(board.video.color), 0x840000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.video.sprite, 2 * hw.graphics.spriteWords, 0x440000 };
	arcKept = (struct ArcKept) { (uint8_t*) board.ram + hw.ramAt, hw.ramSize };  // (its battery holds the work RAM)
	arcStatePart(&board, sizeof(board), NULL);
	for (unsigned i = 0; cards && i < ISG_CARD_PLACES; i++) {
		arcStatePart(hw.to[i].data, hw.to[i].size, NULL);
	}
	arcStatePart(&cpu, sizeof(cpu), NULL);
	arcStatePart(&clocks, sizeof(clocks), NULL);
	arcStatePart(&z80_, sizeof(z80_), NULL);
	if (hw.sound == SOUND_OPLL) {
		arcStatePart(&opll, sizeof(opll), NULL);
	} else {
		arcStatePart(&opm, sizeof(opm), NULL);
	}
	if (hw.sound == SOUND_OKI) {
		arcStatePart(&oki, sizeof(oki), NULL);
	}
	arcStatePart(&mcu, sizeof(mcu), NULL);
	arcStreamPart(&streams[0]);
	arcStreamPart(&streams[1]);
	arcStatePart(NULL, 0, stateLoaded);
	return true;
}

static void unload(void) {
	free(hw.graphics.tiles);
	free(hw.soundOpcodes);
	free(hw.sprites16);
	free(hw.planes);
	s16CipherFree();
	memset(&hw, 0, sizeof(hw));
}

static void power(void) {
	static uint16_t kept[sizeof(board.ram) / 2];
	memcpy(kept, board.ram, sizeof(kept));  // (what the battery held, put there before)
	memset(&board, 0, sizeof(board));
	memcpy((uint8_t*) board.ram + hw.ramAt, (const uint8_t*) kept + hw.ramAt, hw.ramSize);
	s16VideoPower(&board.video);
	// Which sprite ROMs a bank's four bits choose: a line for each on the older ROM board
	static const uint8_t lines[16] = { 0, 255, 255, 255, 255, 255, 255, 3, 255, 255, 255, 2, 255, 1, 0, 255 };
	for (unsigned i = 0; i < 16; i++) {
		board.video.spriteBank[i] = hw.roms == ROMS_5358 || hw.roms == ROMS_5358_SMALL ? lines[i] : (uint8_t) i;
	}
	arcClockSet(&clocks.main, (uint64_t) hw.mainHertz * arcCpuPercent / 100, DOT_HERTZ);
	arcClockSet(&clocks.z80, hw.z80Hertz, DOT_HERTZ);
	arcClockSet(&clocks.opm, OPM_HERTZ, DOT_HERTZ);
	arcClockSet(&clocks.speech, UPD7759_CLOCK, DOT_HERTZ);
	arcClockSet(&clocks.mcu, MCU_HERTZ / ARC_8051_DIVIDER, DOT_HERTZ);
	clockRates();
	memset(&mcu, 0, sizeof(mcu));
	arc8051Reset(&mcu);
	s16OpmPower(&opm);
	s16OpmReset(&opm);
	upd7759Power(&board.speech);
	s16OpllPower(&opll);
	s16OkiPower(&oki, false);
	if (hw.sound == SOUND_OPLL) {  // (its nine bits stand three up here)
		arcStreamSet(&streams[0], (double) OPLL_HERTZ / OPLL_STEP, arcOutput.soundRate, 128.0 / 9 / 8);
	} else {
		arcStreamSet(&streams[0], arcOutput.soundRate, arcOutput.soundRate, hw.sound == SOUND_OKI ? 0.5 : MUSIC_GAIN);
	}
	if (hw.sound == SOUND_OKI) {
		arcStreamSet(&streams[1], (double) OKI_HERTZ / s16OkiDivider(&oki), arcOutput.soundRate, 0.4 * 16);
	} else {
		arcStreamSet(&streams[1], (double) UPD7759_CLOCK / SPEECH_STEP, arcOutput.soundRate, hw.sound == SOUND_DAC ? 0.25 : SPEECH_GAIN);
	}
	board.sample = 128;
	board.sampleAt = hw.z80Hertz / SAMPLES_HERTZ;
	board.tickAt = (int64_t) DOT_HERTZ * hw.tickEvery;
	board.soundBank = 0xFF;
	mapSpeech();
	if (hw.speechSize && hw.sound != SOUND_OKI) {
		arcZ80Map(&soundBus, 0x8000, (uint16_t) (0x8000 + (hw.speechSize < 0x6000 ? hw.speechSize : 0x6000) - 1), hw.soundRom + 0x10000, NULL);
	}
	arcZ80Power(&z80_);
	z80_.vector = 0xFF;
	z80_.event = INT64_MAX;
	board.video.shown = hw.alwaysShown;
	if (hw.fixed == FIXED_CARD) {
		for (unsigned i = 0; i < ISG_CARD_PLACES; i++) {
			memset(hw.to[i].data, 0, hw.to[i].size);
		}
		isgCardPower(&board.card);
		tilesAgain();
		gameMap();
	}
	s5195Map();
	s16CipherReset();
	arc68kPower(&cpu, &mainBus);
	s5195Irq(0);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void latch(void) {
	struct S16Video* const v = &board.video;
	s16VideoLatch(v);
	if (hw.fixed != FIXED_FPOINT && hw.fixed != FIXED_FPOINT2) {
		return;
	}
	// These copies have the layers' places and pages in a RAM of their own, the other way up
	const uint16_t* const s = board.scroll;
	uint16_t const p = s[19];
	v->pages[0] = s[17], v->pages[1] = (uint16_t) (p << 12 | (p & 0xF0) << 4 | (p >> 4 & 0xF0) | p >> 12);
	v->down[0] = s[0], v->down[1] = (uint16_t) (s[8] + 2);
	v->across[0] = (uint16_t) (-s[4] - 1), v->across[1] = (uint16_t) (-s[12] - 1);
	v->pages[2] = v->pages[3] = v->down[2] = v->down[3] = v->across[2] = v->across[3] = 0;
}

// From one blank's start to the next
static void frame(void) {
	clocks.main.hertz = (uint64_t) hw.mainHertz * arcCpuPercent / 100;
	hw.drawn = 0, hw.sprites = false;
	if (hw.tickEvery && !board.late) {
		ask(4);
	} else if (hw.vblankIrq && !board.late) {
		s5195Irq(4);
		standIn();
	}
	for (unsigned i = 0; i < LINES; i++) {
		if (LINE_BLANK + i == LINE_LATCH) {
			latch();
		}
		if (hw.mcuRom) {
			mcu.int0 = i < LINES - LINE_BLANK && !board.late;
			mcuTo((uint64_t) i * TICKS_LINE + TICKS_LINE / 2);
		}
		for (; hw.tickEvery && board.tickAt < (int64_t) (i + 1) * TICKS_LINE * TICK_HERTZ; board.tickAt += (int64_t) DOT_HERTZ * hw.tickEvery) {
			arc68kRun(&cpu, &mainBus, arcCycles(&clocks.main, (uint64_t) board.tickAt / TICK_HERTZ));
			ask(2);
		}
		arc68kRun(&cpu, &mainBus, arcCycles(&clocks.main, (uint64_t) (i + 1) * TICKS_LINE));
		if (hw.sound != SOUND_OPLL) {
			arcZ80Run(&z80_, &soundBus, arcCycles(&clocks.z80, (uint64_t) (i + 1) * TICKS_LINE));
		}
	}
	board.late = 0;
	board.tickAt -= hw.tickEvery ? (int64_t) TICKS_FRAME * TICK_HERTZ : 0;
	if (hw.mcuRom) {
		mcuTo(TICKS_FRAME);
		mcu.clock -= arcClockFrame(&clocks.mcu, TICKS_FRAME);
	}
	drawTo(S16_HEIGHT);
	drawColors();

	static int32_t sums[2 * ARC_SOUND_MAX];
	opmTo(arcCycles(&clocks.opm, TICKS_FRAME));
	speechTo(arcCycles(&clocks.speech, TICKS_FRAME));
	unsigned const n = streams[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&streams[0], sums, n);
	if (hw.sound == SOUND_SEGA || hw.sound == SOUND_DAC) {
		filtered(sums, n);
	} else {
		arcStreamMix(&streams[1], sums, n);
	}
	arcSoundFinish(sums, n);
	int64_t const past = arcClockFrame(&clocks.z80, TICKS_FRAME);
	if (hw.sound != SOUND_OPLL) {
		arcZ80Frame(&z80_, past);
	}
	board.sampleAt -= hw.sound == SOUND_DAC ? past : 0;
	board.opmAt -= arcClockFrame(&clocks.opm, TICKS_FRAME);
	board.speechAt -= arcClockFrame(&clocks.speech, TICKS_FRAME);
	arc68kFrame(&cpu, arcClockFrame(&clocks.main, TICKS_FRAME));
	speechPlan();
}

static void mode(void) {
}

const struct ArcBoard s16bBoard = { "System 16B", load, unload, power, frame, mode };
