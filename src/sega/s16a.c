/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segas16a.cpp (BSD-3-Clause). */

// Sega's System 16A, and the boards before it: a 68000 with a fixed map, an 8255 between it and everything else, and a
// Z80 with a YM2151 and, on most, a µPD7751 that plays samples. Time is counted in dots.

#include "s16a.h"
#include "s16cipher.h"
#include "s16ports.h"
#include "s16video.h"
#include "segacrp2.h"

#include "../cpu8051.h"
#include "../ppi.h"

#include "mcs48.h"
#include "opm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	DOT_HERTZ = 25174800 / 4, TICKS_LINE = 400, LINES = 262, TICKS_FRAME = TICKS_LINE * LINES, LINE_BLANK = S16_HEIGHT,
	MAIN_HERTZ = 10000000, MCU_HERTZ = 8000000, Z80_HERTZ = 4000000, OPM_HERTZ = 4000000,
	VOICE_HERTZ = 6000000 / 15, VOICE_STEP = 4,  // the µPD7751's cycles, and how many make a sample
	RAM = 0x4000,
	DC = 14,  // how slowly the capacitor after the samples' DAC follows
};

enum Extra { EXTRA_NONE, EXTRA_ANALOG, EXTRA_FOUR, EXTRA_BATS, EXTRA_HANDS, EXTRA_MAHJONG };

static struct {
	enum Extra extra;
	uint32_t programSize;
	const uint8_t* program;
	const uint8_t* soundRom;
	uint8_t* soundOpcodes;
	const uint8_t* voiceRom;     // the µPD7751's program, NULL for a board without one
	const uint8_t* voiceData;
	uint32_t voiceSize;
	struct S16Rom graphics;
	const uint32_t* in[4];       // SERVICE, P1, UNUSED, P2
	const uint32_t* dsw[2];
	const uint32_t* more[12];    // what a game's own controls are on
	bool wheel;                  // P1, P2 and UNUSED are a wheel and a pedal
	const uint8_t* mcuRom;
	bool standIn;                // what is done in place of a controller nobody has read out
	bool mcuTime;                // the controller is what runs now
	unsigned drawn;              // lines of this picture made so far
	bool sprites;                // and its sprites, as their RAM is now
	uint16_t picture[S16_WIDTH * S16_HEIGHT];
} hw;

static struct {
	uint16_t ram[RAM / 2];
	uint8_t soundRam[0x800];
	struct ArcPpi ppi;
	uint8_t video;               // the 8255's port B as last seen, and its port C
	uint8_t control;
	uint8_t toSound;
	uint8_t mcuControl;          // the controller's port 1
	struct S16Key key;
	uint8_t irq;
	uint8_t player;              // whose controls are read next
	uint8_t row;                 // of a mahjong panel
	uint8_t stance[2];           // the last of four switches pressed
	uint8_t late;                // power came on 38 lines after the blank's start, as MAME has it
	uint8_t pins;                // the YM2151's outputs: the µPD7751's /RESET and /INT
	uint8_t command;
	uint32_t sample;             // the address of a byte of the samples
	int32_t rest;                // what the capacitor holds
	int64_t opmAt, voiceAt;      // how far each has run, in its own clocks from the frame's start
	struct Mcs48 voice;
	struct S16Video picture;
} board;

static struct Arc68k cpu;
static struct Arc8051 mcu;
static struct Arc68kBus mainBus;
static struct ArcZ80 z80_;
static struct ArcZ80Bus soundBus;
static struct {
	struct ArcClock main, z80, opm, voice, mcu;
} clocks;
static struct Opm opm;
static struct ArcStream streams[2];

#define OPM_NAME(x) s16aOpm##x
#include "opm.inc"

// --- The µPD7751: an 8048 that turns the sample ROMs into sound ---

static uint8_t voiceIn(unsigned port) {
	switch (port) {
	case 0:
		return hw.voiceSize ? hw.voiceData[board.sample % hw.voiceSize] : 0xFF;
	case 2:
		return (uint8_t) (0x8F | (board.command & 7) << 4);
	default:
		return 0xFF;
	}
}

// Its 8243 holds the samples' address: ports 4 to 7 are its bits from the lowest.
static uint8_t voiceExpander(int op, int port, uint8_t data) {
	unsigned const shift = 4 * ((unsigned) port & 3);
	uint32_t const mask = 15u << shift & 0x3FFF, old = board.sample >> shift & 15;
	uint32_t const now = op == 1 ? data : op == 2 ? old | data : op == 3 ? old & data : old;
	board.sample = (board.sample & ~mask) | (now << shift & mask);
	return (uint8_t) old;
}

#define MCS48_NAME(x) s16aVoice##x
#define MCS48_BUS void
#define MCS48_ROM(m, a) hw.voiceRom[(a) & 0x3FF]
#define MCS48_XRD(m, a) ((void) (a), voiceIn(0))
#define MCS48_XWR(m, a, v) ((void) (a), (void) (v))
#define MCS48_IN(m, p) voiceIn(p)
#define MCS48_OUT(m, p, v) ((void) (p), (void) (v))
#define MCS48_T0(m) 0
#define MCS48_T1(m) 0
#define MCS48_INT(m) (board.pins >> 1 & 1)
#define MCS48_EXPANDER(m, op, p, v) voiceExpander(op, p, v)
#define MCS48_RAM_MASK 0x3F
#include "mcs48.inc"

static void voiceTo(int64_t clock) {
	while (hw.voiceRom && board.voiceAt < clock) {
		int64_t some = clock - board.voiceAt;
		int32_t const level = (board.voice.p1 - 128) * 256;
		if (board.pins & 1) {
			some = s16aVoiceStep(NULL, &board.voice);
		}
		int64_t const n = (board.voiceAt + some) / VOICE_STEP - board.voiceAt / VOICE_STEP;
		for (int64_t i = 0; i < n; i++) {
			int32_t const sound = level - (board.rest >> DC);
			board.rest += sound;
			arcStreamAdd(&streams[1], sound, sound);
		}
		board.voiceAt += some;
	}
}

static int64_t voiceNow(void) {
	return arcCycles(&clocks.voice, arcTicks(&clocks.z80, arcZ80Now()));
}

static void voicePins(uint8_t pins) {
	if (hw.voiceRom && pins != board.pins) {
		voiceTo(voiceNow());
		board.pins = pins;
		if (!(pins & 1)) {
			s16aVoiceReset(&board.voice);
		}
	}
}

// --- The sound side ---

static void opmTo(int64_t clock) {
	static int16_t out[2 * 1024];
	while (board.opmAt < clock) {
		int64_t const some = clock - board.opmAt < 64 * 1000 ? clock - board.opmAt : 64 * 1000;
		unsigned const n = s16aOpmRun(&opm, (uint32_t) some, out);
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

static void ppiPins(void);
static void mcuTo(uint64_t ticks);

static uint8_t latchRead(void) {
	arcPpiTaken(&board.ppi, 0);
	ppiPins();
	return board.toSound;
}

static uint8_t soundRead(uint16_t address) {
	return address == 0xE800 ? latchRead() : 0xFF;
}

static void soundWrite(uint16_t address, uint8_t data) {
	(void) address, (void) data;
}

static uint8_t soundIn(uint16_t port) {
	switch (port >> 6 & 3) {
	case 0:
		if (port & 1) {
			int64_t const now = opmNow();
			return s16aOpmStatus(&opm, (uint32_t) (now > board.opmAt ? now - board.opmAt : 0));
		}
		return 0xFF;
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
			s16aOpmWrite(&opm, data);
			voicePins((uint8_t) s16aOpmPins(&opm));
		} else {
			s16aOpmAddress(&opm, data);
		}
		break;
	case 2:
		if (hw.voiceRom) {
			// Bits 1 to 4 low choose a sample ROM each, 0 is A14 and 5 to 7 say what to play
			voiceTo(voiceNow());
			board.sample = (board.sample & 0x3FFF) | (data & 1u) << 14;
			for (unsigned i = 0; i < 4; i++) {
				if (!(data >> (i + 1) & 1) && hw.voiceSize > 0x8000 * i) {
					board.sample |= 0x8000 * i;
				}
			}
			board.command = data >> 5;
		}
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
		if (!hw.sprites && board.picture.shown) {
			s16aSprites(&board.picture, &hw.graphics);
			hw.sprites = true;
		}
		s16aLines(&board.picture, &hw.graphics, hw.drawn, line, hw.picture);
		hw.drawn = line;
	}
}

// Something the picture depends on is about to change: what the beam has passed is as it was.
static void drawNow(void) {
	uint64_t const line = nowTicks() / TICKS_LINE;  // from the blank's start
	if (line >= LINES - LINE_BLANK) {
		drawTo((unsigned) line - (LINES - LINE_BLANK) + 1);
	}
}

static void drawColors(void) {
	static uint32_t rgb[2 * S16_COLORS];
	s16Colors(board.picture.color, S16_COLORS, rgb);
	for (unsigned i = 0; i < S16_WIDTH * S16_HEIGHT; i++) {
		arcPicture[i] = hw.picture[i] == 0xFFFF ? 0 : rgb[hw.picture[i] & (2 * S16_COLORS - 1)];
	}
}

// --- What the 8255 leads to ---

static void show(bool shown) {
	if (board.picture.shown != shown) {
		drawNow();
		board.picture.shown = shown;
	}
}

// Port A is the byte for the Z80, whose NMI is /OBF. Port B: bit 7 turns the picture over, 6 is the controller's /INT1, 4 lights
// the screen, 3 and 2 are lamps (or choose what the control ports read), 1 and 0 the coin counters. Port C: 2 and 1 low give
// the layers' columns and rows places of their own; 0 low is said to mute the sound, which MAME doesn't do either.
static void ppiPins(void) {
	uint8_t const video = arcPpiPins(&board.ppi, 1, 0), control = arcPpiPins(&board.ppi, 2, 0);
	board.toSound = arcPpiPins(&board.ppi, 0, 0);
	if (video != board.video) {
		if (hw.extra == EXTRA_MAHJONG && (~board.video & video & 4)) {
			board.row = (uint8_t) ((board.row + 1) % 6);
		}
		if ((video ^ board.video) & 0x80) {
			drawNow();
			board.picture.flip = video >> 7;
		}
		if ((video ^ board.video) & 0x10) {
			show(video & 0x10);
		}
		if (((video ^ board.video) & 0x40) && hw.mcuRom) {
			if (!hw.mcuTime) {
				mcuTo(nowTicks());  // (it is behind, and a short one would pass it by)
			}
			mcu.int1 = !(video & 0x40);
		}
		board.video = video;
	}
	if (control != board.control) {
		if ((control ^ board.control) & 6) {
			drawNow();
			board.picture.columns = !(control & 4), board.picture.rows = !(control & 2);
		}
		if (board.control & ~control & 0x80) {
			z80_.nmi = 1;
		}
		board.control = control;
	}
}

// --- Controls ---

static uint16_t controls(unsigned n) {
	const uint32_t* const* const more = hw.more;
	unsigned const chosen = board.video >> 2 & 3;
	switch (hw.extra) {
	case EXTRA_ANALOG:
		if (n & 1) {
			return (uint16_t) *more[(n & 2) + (chosen & 1)];
		}
		break;
	case EXTRA_FOUR:
		if (n == 0) {
			board.player = 0;
		} else if (n == 1) {
			return (uint16_t) *more[board.player++ & 3];
		}
		break;
	case EXTRA_BATS: {  // two trackballs and two bats; a trackball's top bits are elsewhere
		uint32_t const roll[2] = { *more[chosen & 1], *more[2 + (chosen & 1)] };
		switch (n) {
		case 0:
			return (uint16_t) ((*hw.in[0] & 0x3F) | (roll[0] & 0x80) >> 1 | (roll[1] & 0x80));
		case 1: case 3:
			return (uint16_t) ((*more[6 + (n >> 1)] & 0x80) | (roll[n >> 1] & 0x7F));
		default:
			if (chosen & 1) {
				return (uint16_t) ((*more[4] >> 4 & 15) | (*more[5] & 0xF0));
			}
			for (unsigned p = 0; p < 2; p++) {
				for (unsigned i = 4; i-- > 0;) {
					if (!(*more[6 + p] >> i & 1)) {
						board.stance[p] = (uint8_t) i;
					}
				}
			}
			return (uint16_t) (board.stance[0] | board.stance[1] << 4);
		}
	}
	case EXTRA_HANDS:
		if (n & 1) {
			return (uint16_t) *more[(n & 2) * 2 + chosen];
		}
		if (n == 2) {
			return (uint16_t) (*more[8] | *more[9] << 4);
		}
		break;
	case EXTRA_MAHJONG:
		if (n == 1 || n == 2) {
			uint8_t const row = (uint8_t) *more[board.row];
			return n == 2 ? row : row != 0xFF ? 0xFF & ~(1u << board.row) : 0xFF;
		}
		break;
	default:
		break;
	}
	if (hw.wheel && n) {
		return n == 1 ? s16Pedal(*more[11], (uint8_t) *hw.in[1]) : s16Wheel(*more[10], n == 2);
	}
	return (uint16_t) *hw.in[n];
}

static uint16_t portRead(uint32_t address) {
	unsigned const n = address >> 1 & 0x1FFF;
	switch (n >> 11) {
	case 0:
		return arcPpiRead(&board.ppi, n & 3, 0);
	case 1:
		return controls(n & 3);
	case 2:
		return (uint16_t) *hw.dsw[n & 1];
	default:
		return hw.extra == EXTRA_HANDS && (n & 0x10) ? 0 : 0xFFFF;  // (its CXD1095 has nothing on it)
	}
}

// --- The 68000's map ---

enum Kind { NOTHING, PROGRAM, TILES, TEXT, SPRITES, COLORS, PORTS, WORK };

static enum Kind kindAt(uint32_t address) {
	if (!(address & 0xC40000)) {
		return PROGRAM;
	}
	switch (address & 0x470000) {
	case 0x400000: return TILES;
	case 0x410000: return TEXT;
	default: break;
	}
	switch (address & 0xC40000) {
	case 0x440000: return SPRITES;
	case 0x840000: return COLORS;
	case 0xC40000: return !(address & 0x20000) ? PORTS : address & 0x10000 ? WORK : NOTHING;
	default: return NOTHING;
	}
}

static void irq(int level) {
	board.irq = (uint8_t) level;
	arc68kIrq(&cpu, level);
}

static void irqTaken(int level) {
	(void) level;
	if (!hw.mcuRom) {  // (the controller holds its own until it has done with it)
		irq(0);
	}
}

static inline void put(uint16_t* at, uint16_t data, uint16_t mask) {
	*at = (uint16_t) ((*at & ~mask) | (data & mask));
}

static uint16_t mainRead(uint32_t address, uint16_t mask) {
	(void) mask;
	switch (kindAt(address)) {
	case SPRITES:
		return board.picture.sprite[address >> 1 & 0x3FF];
	case PORTS:
		return portRead(address);
	default:
		return 0xFFFF;
	}
}

static void mainWrite(uint32_t address, uint16_t data, uint16_t mask) {
	switch (kindAt(address)) {
	case SPRITES:
		put(&board.picture.sprite[address >> 1 & 0x3FF], data, mask);
		hw.sprites = false;
		break;
	case TEXT:
		if ((address & 0xFFF) >= 0xE80) {  // the layers' places and pages
			drawNow();
		}
		put(&board.picture.text[address >> 1 & 0x7FF], data, mask);
		break;
	case PORTS:
		if (!(address & 0x3000) && (mask & 0xFF)) {
			soundSync();
			arcPpiWrite(&board.ppi, address >> 1 & 3, (uint8_t) data);
			ppiPins();
		}
		break;
	default:
		break;
	}
}

static void mapAll(void) {
	for (uint32_t page = 0; page < ARC_68K_PAGES; page++) {
		uint32_t const address = page << ARC_68K_PAGE;
		uint8_t* write = NULL;
		const uint8_t* read = NULL;
		switch (kindAt(address)) {
		case PROGRAM:
			read = (address & 0x3FFFF) < hw.programSize ? hw.program + (address & 0x3FFFF) : NULL;
			break;
		case TILES:
			read = write = (uint8_t*) board.picture.tile + (address & 0x7FFF);
			break;
		case TEXT:
			read = (const uint8_t*) board.picture.text;
			break;
		case COLORS:
			read = write = (uint8_t*) board.picture.color;
			break;
		case WORK:
			read = write = (uint8_t*) board.ram + (address & 0x3FFF);
			break;
		default:
			break;
		}
		mainBus.read[page] = read, mainBus.write[page] = write;
	}
	s16CipherMap();
}

// --- The controller, an i8751 ---

// Where the 68000 has what the controller asks for, by bits 3 to 5 of its port 1; 0 for nowhere
static uint32_t mcuTarget(uint16_t address) {
	switch (board.mcuControl >> 3 & 7) {
	case 0:
		return address >= 0x4000 && address < 0x8000 ? 0xC70001 ^ (address & 0x3FFFu) : address >= 0x8000 && address < 0xC000 ? 0xC40001 ^ (address & 0x3FFFu) : 0;
	case 1:
		return address < 0x8000 ? 0x400001u ^ address : address < 0x9000 ? 0x410001 ^ (address & 0xFFFu) : 0;
	case 3:
		return 0x840001u ^ address;
	default:
		return 0;
	}
}

static uint8_t mcuRead(uint16_t address) {
	unsigned const where = board.mcuControl >> 3 & 7;
	if (where >= 5) {  // the program, for its sums
		uint32_t const at = (where - 5) * 0x10000 + address;
		return at < hw.programSize ? arc68kByteRead(&mainBus, at ^ 1) : 0xFF;
	}
	uint32_t const at = mcuTarget(address);
	return at ? arc68kByteRead(&mainBus, at) : 0xFF;
}

static void mcuWrite(uint16_t address, uint8_t data) {
	uint32_t const at = mcuTarget(address);
	if (at) {
		arc68kByteWrite(&mainBus, at, data);
	}
}

// Port 1: bit 6 holds the 68000 in reset, and the lowest three, low, ask it for an interrupt
static void mcuOut(unsigned port, uint8_t data) {
	if (port != 1) {
		return;
	}
	bool const hold = data & 0x40;
	if (hold) {
		show(true);
	}
	if (hold != cpu.held) {
		cpu.held = hold;
		if (hold) {
			arc68kStop();
		} else {
			s16CipherReset();
			arc68kReset(&cpu, &mainBus);
		}
	}
	irq(~data & 7);
	board.mcuControl = data;
}

static struct Arc8051Bus mcuBus = { NULL, 0, mcuRead, mcuWrite, NULL, mcuOut };

static void mcuTo(uint64_t ticks) {
	hw.mcuTime = true;
	arc8051Run(&mcu, &mcuBus, arcCycles(&clocks.mcu, ticks));
	hw.mcuTime = false;
}

// The controller of the one set whose own isn't read out keeps the time that is left: minutes, seconds in tens and ones, and
// 64 parts of one.
static void standIn(void) {
	uint16_t* const ram = board.ram + 0x200 / 2;
	uint8_t over = (uint8_t) (ram[0] >> 8), part = (uint8_t) ram[0], second = (uint8_t) (ram[1] >> 8), minute = (uint8_t) ram[1];
	if (part) {
		part--;
	} else if (!second && !minute) {
		over = 1;
	} else {
		part = 0x40;
		if (second) {
			second = (uint8_t) (second & 15 ? second - 1 : second - 0x10 + 9);
		} else {
			second = 0x59, minute--;
		}
	}
	ram[0] = (uint16_t) (over << 8 | part), ram[1] = (uint16_t) (second << 8 | minute);
}

// --- Loading ---

static void stateLoaded(void) {
	arc68kLoaded(&cpu);
	arcZ80Loaded(&z80_);
	s16aOpmLoaded(&opm);
	s16aVoiceLoaded(&board.voice);
	arc8051Loaded(&mcu);
	arcStreamLoaded(&streams[0]);
	arcStreamLoaded(&streams[1]);
	s16VideoLoaded(&board.picture);
	board.opmAt = board.opmAt < -100000 || board.opmAt > 100000 ? 0 : board.opmAt;
	board.voiceAt = board.voiceAt < -100000 || board.voiceAt > 100000 ? 0 : board.voiceAt;
	board.sample &= 0x1FFFF;
	int32_t const most = 1 << (15 + DC);
	board.rest = board.rest < -most || board.rest > most ? 0 : board.rest;
	board.row %= 6;
	board.stance[0] &= 3, board.stance[1] &= 3;
	struct ArcClock* const all = &clocks.main;
	for (unsigned i = 0; i < sizeof(clocks) / sizeof(*all); i++) {
		all[i].base = DOT_HERTZ;
		all[i].rest %= DOT_HERTZ;
	}
	clocks.z80.hertz = Z80_HERTZ, clocks.opm.hertz = OPM_HERTZ, clocks.voice.hertz = VOICE_HERTZ, clocks.mcu.hertz = MCU_HERTZ / ARC_8051_DIVIDER;
	mapAll();
	irq(board.irq & 7);
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory* const program = arcMemory("maincpu");
	struct ArcMemory* const tiles = arcMemory("gfx1");
	struct ArcMemory* const sprites = arcMemory("sprites");
	struct ArcMemory* const sound = arcMemory("soundcpu");
	memset(&hw, 0, sizeof(hw));
	static const struct {
		const char* init;
		uint8_t extra;
	} boards[] = {
		{ "generic", EXTRA_NONE }, { "dumpmtmt", EXTRA_NONE }, { "mjleague", EXTRA_BATS }, { "passsht16a", EXTRA_FOUR },
		{ "sdi", EXTRA_ANALOG }, { "sjryukoa", EXTRA_MAHJONG }, { "aceattaca", EXTRA_HANDS },
	};
	static const struct {
		const char* machine;
		uint8_t cipher;
		bool voice, controller, soundCipher;
	} machines[] = {
		{ "system16a", S16_PLAIN, true, false, false }, { "system16a_no7751", S16_PLAIN, false, false, false },
		{ "system16a_no7751p", S16_PLAIN, false, false, true }, { "system16a_i8751", S16_PLAIN, true, true, false },
		{ "system16a_fd1089a", S16_FD1089A, true, false, false }, { "system16a_fd1089b", S16_FD1089B, true, false, false },
		{ "system16a_fd1089a_no7751", S16_FD1089A, false, false, false }, { "system16a_fd1089b_no7751", S16_FD1089B, false, false, false },
		{ "system16a_fd1094", S16_FD1094, true, false, false }, { "system16a_fd1094_no7751", S16_FD1094, false, false, false },
		{ "aceattaca_fd1094", S16_FD1094, true, false, false },
	};
	bool known = false, there = false, voice = false, controller = false, soundCipher = false;
	enum S16Cipher cipher = S16_PLAIN;
	for (size_t i = 0; i < sizeof(boards) / sizeof(boards[0]); i++) {
		if (!strcmp(set->init, boards[i].init)) {
			hw.extra = (enum Extra) boards[i].extra;
			known = true;
		}
	}
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		if (!strcmp(set->machine, machines[i].machine)) {
			cipher = (enum S16Cipher) machines[i].cipher;
			voice = machines[i].voice, controller = machines[i].controller, soundCipher = machines[i].soundCipher;
			there = true;
		}
	}
	if (!known || !there) {
		snprintf(problem, size, "arqCADE can't run this set yet (%s, %s)", set->machine, set->init);
		return false;
	}
	if (!program || !tiles || !sprites || !sound || sound->size < 0x8000 || !s16Tiles(&hw.graphics, tiles->data, (uint32_t) tiles->size)) {
		snprintf(problem, size, "arqCADE has no board for this set");
		return false;
	}
	arcWordsToHost(program->data, program->size);
	arcWordsToHost(sprites->data, sprites->size);
	hw.program = program->data, hw.programSize = (uint32_t) program->size;
	hw.graphics.sprites = (const uint16_t*) (const void*) sprites->data;
	hw.graphics.spriteBanks = (uint32_t) (sprites->size / 0x10000);
	hw.graphics.spriteWords = 0x400;
	hw.graphics.spriteLeft = -189, hw.graphics.spriteTop = 1;
	hw.soundRom = sound->data;
	hw.standIn = !strcmp(set->init, "dumpmtmt");
	if (controller && !hw.standIn) {
		const struct ArcMemory* const rom = arcMemory("mcu");
		if (!rom || rom->size != 0x1000) {
			snprintf(problem, size, "This set's protection controller is missing");
			return false;
		}
		hw.mcuRom = mcuBus.rom = rom->data, mcuBus.mask = 0xFFF;
	}
	if (voice) {
		const struct ArcMemory* const rom = arcMemory("upd7751");
		const struct ArcMemory* const data = arcMemory("upd7751data");
		if (rom && rom->size >= 0x400 && data) {
			hw.voiceRom = rom->data, hw.voiceData = data->data, hw.voiceSize = (uint32_t) data->size;
		}
	}
	memset(&mainBus, 0, sizeof(mainBus));
	mainBus.readOther = mainRead, mainBus.writeOther = mainWrite, mainBus.acknowledge = irqTaken;
	if (!s16CipherLoad(cipher, program, &mainBus, &board.key, problem, size)) {
		return false;
	}
	if (soundCipher) {
		hw.soundOpcodes = malloc(0x8000);
		if (!hw.soundOpcodes) {
			snprintf(problem, size, "There isn't enough memory");
			return false;
		}
		segacrp2Decrypt(sound->data, hw.soundOpcodes);
	}
	static const char* const in[4] = { "SERVICE", "P1", "UNUSED", "P2" };
	static const char* const more[][10] = {
		[EXTRA_NONE] = { "" }, [EXTRA_ANALOG] = { "ANALOGX1", "ANALOGY1", "ANALOGX2", "ANALOGY2" }, [EXTRA_FOUR] = { "P1", "P2", "P3", "P4" },
		[EXTRA_BATS] = { "ANALOGX1", "ANALOGY1", "ANALOGX2", "ANALOGY2", "ANALOGZ1", "ANALOGZ2", "BUTTONS1", "BUTTONS2" },
		[EXTRA_HANDS] = { "P1", "TRACKX1", "TRACKY1", "HANDY1", "P2", "TRACKX2", "TRACKY2", "HANDY2", "DIAL1", "DIAL2" },
		[EXTRA_MAHJONG] = { "MJ0", "MJ1", "MJ2", "MJ3", "MJ4", "MJ5" },
	};
	for (unsigned i = 0; i < 4; i++) {
		hw.in[i] = arcPort(in[i]);
	}
	for (unsigned i = 0; i < 10; i++) {
		hw.more[i] = arcPort(more[hw.extra][i] ? more[hw.extra][i] : "");
	}
	hw.more[10] = arcPort("STEER"), hw.more[11] = arcPort("ACCEL");
	hw.wheel = hw.more[10] != arcPort("");
	if (hw.extra == EXTRA_HANDS) {
		arcPortsHands(ARC_HANDS_PAIRS);
	}
	hw.dsw[0] = arcPort("DSW1"), hw.dsw[1] = arcPort("DSW2");

	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.out = soundOut;
	arcZ80Map(&soundBus, 0, 0x7FFF, hw.soundRom, NULL);
	for (unsigned page = 0; hw.soundOpcodes && page < 0x80; page++) {
		soundBus.fetch[page] = hw.soundOpcodes + 256 * page;
	}
	arcZ80Map(&soundBus, 0xF800, 0xFFFF, board.soundRam, board.soundRam);

	arcOutput.width = S16_WIDTH, arcOutput.height = S16_HEIGHT;
	arcOutput.frameRate = (double) DOT_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = OPM_HERTZ / 64.0;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { (uint8_t*) board.ram, RAM, 0xC70000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.picture.tile, 0x8000, 0x400000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.picture.text, sizeof(board.picture.text), 0x410000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.picture.color, sizeof(board.picture.color), 0x840000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.picture.sprite, 2 * hw.graphics.spriteWords, 0x440000 };
	arcKept = (struct ArcKept) { (uint8_t*) board.ram, RAM };  // (its battery holds the work RAM)
	arcStatePart(&board, sizeof(board), NULL);
	arcStatePart(&cpu, sizeof(cpu), NULL);
	arcStatePart(&clocks, sizeof(clocks), NULL);
	arcStatePart(&z80_, sizeof(z80_), NULL);
	arcStatePart(&opm, sizeof(opm), NULL);
	arcStatePart(&mcu, sizeof(mcu), NULL);
	arcStreamPart(&streams[0]);
	arcStreamPart(&streams[1]);
	arcStatePart(NULL, 0, stateLoaded);
	return true;
}

static void unload(void) {
	free(hw.graphics.tiles);
	free(hw.soundOpcodes);
	s16CipherFree();
	memset(&hw, 0, sizeof(hw));
}

static void power(void) {
	static uint16_t kept[RAM / 2];
	memcpy(kept, board.ram, sizeof(kept));  // (what the battery held, put there before)
	memset(&board, 0, sizeof(board));
	memcpy(board.ram, kept, sizeof(kept));
	s16VideoPower(&board.picture);
	arcClockSet(&clocks.main, (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, DOT_HERTZ);
	arcClockSet(&clocks.z80, Z80_HERTZ, DOT_HERTZ);
	arcClockSet(&clocks.opm, OPM_HERTZ, DOT_HERTZ);
	arcClockSet(&clocks.voice, VOICE_HERTZ, DOT_HERTZ);
	arcClockSet(&clocks.mcu, MCU_HERTZ / ARC_8051_DIVIDER, DOT_HERTZ);
	s16aOpmPower(&opm);
	s16aOpmReset(&opm);
	s16aVoiceReset(&board.voice);
	board.rest = 127 * 256 * (1 << DC);
	arcStreamSet(&streams[0], arcOutput.soundRate, arcOutput.soundRate, hw.voiceRom ? 0.43 : 0.5);
	arcStreamSet(&streams[1], (double) VOICE_HERTZ / VOICE_STEP, arcOutput.soundRate, 0.4);
	arcZ80Power(&z80_);
	z80_.vector = 0xFF;
	z80_.event = INT64_MAX;
	arcPpiReset(&board.ppi);
	board.picture.columns = board.picture.rows = 1;
	z80_.nmi = 1;  // (the 8255's lines are low until the program sets it)
	mapAll();
	s16CipherReset();
	memset(&mcu, 0, sizeof(mcu));
	arc8051Reset(&mcu);
	mcu.int1 = 1;
	arc68kPower(&cpu, &mainBus);
	irq(0);
	if (hw.mcuRom) {
		board.mcuControl = 0xFF;  // (all its lines are high, so the 68000 waits for it)
		cpu.held = 1;
	}
	if (arcMameLike) {
		uint64_t const ticks = (LINES - LINE_BLANK) * TICKS_LINE;
		board.late = 1;
		cpu.clock = arcCycles(&clocks.main, ticks), z80_.clock = arcCycles(&clocks.z80, ticks), mcu.clock = arcCycles(&clocks.mcu, ticks);
	}
}

// From one blank's start to the next
static void frame(void) {
	clocks.main.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100;
	hw.drawn = 0, hw.sprites = false;
	if (!hw.mcuRom && !board.late) {
		irq(4);
		if (hw.standIn) {
			standIn();
		}
	}
	unsigned const parts = hw.mcuRom ? 4 : 1;  // the 68000 and the controller take turns of a quarter of a line
	for (unsigned i = 0; i < LINES; i++) {
		mcu.int0 = i < LINES - LINE_BLANK && !board.late;
		for (unsigned k = 1; k <= parts; k++) {
			uint64_t const until = (uint64_t) i * TICKS_LINE + TICKS_LINE * k / parts;
			arc68kRun(&cpu, &mainBus, arcCycles(&clocks.main, until));
			if (hw.mcuRom) {
				mcuTo(until);
			}
		}
		arcZ80Run(&z80_, &soundBus, arcCycles(&clocks.z80, (uint64_t) (i + 1) * TICKS_LINE));
	}
	board.late = 0;
	if (hw.mcuRom) {
		mcu.clock -= arcClockFrame(&clocks.mcu, TICKS_FRAME);
	}
	drawTo(S16_HEIGHT);
	drawColors();

	static int32_t sums[2 * ARC_SOUND_MAX];
	opmTo(arcCycles(&clocks.opm, TICKS_FRAME));
	voiceTo(arcCycles(&clocks.voice, TICKS_FRAME));
	unsigned const n = streams[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&streams[0], sums, n);
	if (hw.voiceRom) {
		arcStreamMix(&streams[1], sums, n);
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&z80_, arcClockFrame(&clocks.z80, TICKS_FRAME));
	board.opmAt -= arcClockFrame(&clocks.opm, TICKS_FRAME);
	int64_t const voice = arcClockFrame(&clocks.voice, TICKS_FRAME);
	board.voiceAt = hw.voiceRom ? board.voiceAt - voice : 0;
	arc68kFrame(&cpu, arcClockFrame(&clocks.main, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard s16aBoard = { "System 16A", load, unload, power, frame, mode };
