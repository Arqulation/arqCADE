/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seta/downtown.cpp (BSD-3-Clause). */

// A 68000 with the X1-001 for the sprites and, on all but the first board, one layer of the X1-012. On the earlier boards a 65C02 reads the controls and
// the coins into 2 KB that both processors see, and the 68000 plays the X1-010 itself (the first board's 65C02 has a YM2203 and a YM3812 instead).
// On the later two the 65C02 plays it, with a byte each way between the two.

#include "downtown.h"
#include "setavideo.h"
#include "../cpu6502.h"
#include "../upd4701.h"
#include "../x1010.h"
#include "../ym2203.h"
#include "../ym3812.h"

#include <stdio.h>
#include <string.h>

#define NEVER INT64_MAX

enum {
	CRYSTAL = 16000000, FM_HERTZ = CRYSTAL / 4, SOUND_RATE = 48000, RATE_PARTS = 10000,
	LINES = 256, TICKS_LINE = 10000, TICKS_FRAME = LINES * TICKS_LINE,
	NMI_LINE = 240, IRQ_LINE = 112, TIMER_LINES = 16,  // of the picture, at which the 65C02 is interrupted; and every so many on the first board
	STEP_LINES = 64, LATE_LINE = 248,                  // the later boards' 68000: every so many on level 4, and on level 2
	BEATS = 240,                                       // MAME's interrupts a second for calibr50's 65C02
	DOG_SECONDS = 3, REPLY_WAIT = 100,
	PAGE = 0x1000, WORK = 0x10000, SMALL_WORK = 0x4000, BANK = 0x4000, BANKS_AT = 0xC000, SHARED = 0x800, SUB_RAM = 0x200, GUARDED = 0x100,
	OPEN_COLORS = 0x200, ROM_COLORS = 0x100, MORE_TILES = 0x4000,
};
enum Map { TNDRCADE, DOWNTOWN, CALIBR50, USCLSSIC };
enum Panel { PLAIN, LEVERS, SWAPPED };   // how the 65C02 sees the controls
enum Guard { NONE, WORDS, KEEPS, SUMS };  // what the chip against copies does

struct Machine {
	const char* name;
	enum Map map;
	enum Panel panel;
	enum Guard guard;
	uint32_t rate;                    // pictures in 10,000 s
	uint8_t level;                    // of the 68000's interrupt at the blank
	uint16_t top, height;
	int8_t across, acrossTurned;      // how far on the board has the sprites, and those of a picture turned over; and its layer
	int16_t layer, layerTurned;
};
static const struct Machine machines[] = {
	{ "tndrcade", TNDRCADE, PLAIN, NONE, 600000, 2, 16, 224, 0, 0, 0, 0 },
	{ "twineagl", DOWNTOWN, PLAIN, WORDS, 574200, 3, 8, 240, 0, 0, 0, -3 },
	{ "downtown", DOWNTOWN, LEVERS, KEEPS, 574200, 2, 8, 240, 1, 0, -1, 0 },
	{ "metafox", DOWNTOWN, SWAPPED, SUMS, 591845, 3, 16, 224, 0, 0, 16, -19 },
	{ "arbalest", DOWNTOWN, SWAPPED, NONE, 591845, 3, 16, 224, 0, 1, -2, -1 },
	{ "calibr50", CALIBR50, PLAIN, NONE, 574200, 0, 8, 240, -1, 2, -3, -2 },
	{ "usclssic", USCLSSIC, PLAIN, NONE, 600000, 0, 8, 240, 1, 2, 0, -1 },
};

static struct {
	struct Arc68k cpu;
	struct Arc6502 sub;
	struct ArcClock clock, subClock, waveClock, fmClock, beatClock, mixClock;
	struct SetaVideo video;
	struct X1010 waves;
	struct Ym2203 opn;
	struct Ym3812 opl;
	struct Upd4701 counter;
	int64_t dog;                      // when the watchdog resets the board, or NEVER
	uint16_t work[WORK / 2];
	uint16_t colors[PAGE / 2];
	uint16_t more[2][PAGE / 2];       // the later boards' RAM behind the layer's, and usclssic's further one
	uint8_t shared[SHARED];
	uint8_t subRam[SUB_RAM];
	uint8_t tileBank[4];              // what the numbers of the last 512 tiles stand for, by quarters
	uint8_t latch[2];                 // for the 65C02, and from it
	uint8_t waits;                    // the first of them isn't taken yet
	uint8_t asked;                    // the 68000's interrupts, a bit a level
	uint8_t reset;                    // the bit whose rise resets the 65C02
	uint8_t bank;                     // the 65C02's register: its ROM in the upper half
	uint8_t second;                   // usclssic: the second player's ball and buttons are read
	uint8_t zeroed;                   // its counters are held at 0
	uint8_t high;                     // it shows the upper half of its tiles
	uint8_t late;
	int64_t beats;                    // that the 65C02 has had in this frame
	uint8_t spare[4];
} board;
static uint16_t kept[PAGE / 2];           // calibr50's memory with a battery
static uint8_t guarded[GUARDED];          // the one in the chip against copies
static struct {
	const struct Machine* is;
	uint64_t base;                    // ticks a second
	unsigned blank;                   // the line of the picture at which its blank starts
	struct SetaWiring video;
	struct X1010Rom samples;
	const uint8_t* program;           // the 65C02's
	unsigned banks;
	const uint32_t *port[2], *coins, *switches, *lever[2], *buttons, *ball[2][2];
} hw;
static uint32_t colors[SETA_COLORS];
static uint16_t registers[3];             // the layer's as the last picture had them, to be watched
static int drawn;                         // lines of the present picture
static struct Arc68kBus bus;
static struct Arc6502Bus subBus;
static struct ArcStream waves, fm, psg, opl;

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static uint64_t subNow(void) {
	return arcTicks(&board.subClock, board.sub.clock);
}

static bool isLater(void) {
	return hw.is->map >= CALIBR50;
}

// --- Sound ---

static void wavesTo(uint64_t ticks) {
	uint32_t i = waves.count;
	bool const silent = isLater() && !(board.bank & 2);
	for (x1010To(&board.waves, &hw.samples, arcCycles(&board.waveClock, ticks), &waves); i < waves.count; i++) {
		waves.left[i] = waves.right[i] = silent ? 0 : waves.left[i] + waves.right[i];  // (one speaker)
	}
}

static void fmTo(uint64_t ticks) {
	int64_t const clock = arcCycles(&board.fmClock, ticks);
	ym2203To(&board.opn, clock, &fm, &psg);
	ym3812To(&board.opl, clock, &opl);
}

static uint8_t opnRead(unsigned port) {
	fmTo(subNow());
	unsigned const reg = board.opn.address;
	if (port && (reg & 0xFE) == 0x0E && !(board.opn.psg.regs[7] >> (reg == 0x0E ? 6 : 7) & 1)) {
		return (uint8_t) (reg == 0x0E ? *hw.switches >> 8 : *hw.switches);
	}
	return ym2203Read(&board.opn, port, arcCycles(&board.fmClock, subNow()));
}

// --- The 65C02's bus ---

static void bankSet(void) {
	const uint8_t* const at = hw.program + BANKS_AT + (hw.banks > 1 ? (board.bank >> 4) % hw.banks * BANK : 0);
	arc6502Map(&subBus, 0x8000, 0xBFFF, at, NULL);
}

static uint8_t panelRead(unsigned n) {
	uint8_t const coins = (uint8_t) *hw.coins, first = (uint8_t) *hw.port[0], second = (uint8_t) *hw.port[1];
	unsigned const lever = hw.is->panel == LEVERS ? ~(0x800u >> (*hw.lever[n >> 2 & 1] % 12)) & 0xFFF : 0;
	switch (hw.is->panel) {
	case PLAIN: return n == 0 ? first : n == 1 ? second : n == 2 ? coins : 0;
	case SWAPPED: return n == 0 ? coins : n == 2 ? first : n == 6 ? second : 0;
	default:
		switch (n) {
		case 0: return (uint8_t) ((coins & 0xF0) | lever >> 8);
		case 4: return (uint8_t) (lever >> 8);
		case 1: case 5: return (uint8_t) lever;
		case 2: return first;
		case 6: return second;
		default: return 0xFF;
		}
	}
}

static uint8_t subRead(uint16_t at) {
	if (isLater()) {
		if (at < X1010_RAM) {
			wavesTo(subNow());
			return x1010Read(&board.waves, at ^ 0x1000);
		}
		return at == 0x4000 ? board.latch[0] : 0;
	} else if (at >= 0x1000 && at < 0x1008) {
		return panelRead(at & 7);
	} else if (hw.is->map == TNDRCADE) {
		return at == 0x800 ? 0xFF : at == 0x2000 || at == 0x2001 ? opnRead(at & 1) : 0;
	}
	return at == 0x800 || at == 0x801 ? board.latch[at & 1] : 0;
}

static void subWrite(uint16_t at, uint8_t data) {
	if (isLater()) {
		if (at < X1010_RAM) {
			wavesTo(subNow());
			x1010Write(&board.waves, at ^ 0x1000, data);
		} else if (at == 0x4000) {
			wavesTo(subNow());
			board.bank = data;
			bankSet();
			board.waits &= data >> 3 & 1;
			board.sub.cpu.irq &= data >> 2 & 1;
		} else if (at == 0xC000) {
			board.latch[1] = data;
			board.sub.clock += arcMameLike ? REPLY_WAIT : 0;  // (MAME gives the 68000 this long to take it)
		}
	} else if (at == 0x1000) {
		board.bank = data;
		bankSet();
		arcCoinLocks(3, ~data >> 2 & 3u);
		board.sub.cpu.irq = 0;
	} else if (hw.is->map == TNDRCADE && (at & 0xEFFE) == 0x2000) {
		fmTo(subNow());
		if (at & 0x1000) {
			ym3812Write(&board.opl, at & 1, data);
		} else {
			ym2203Write(&board.opn, at & 1, data, arcCycles(&board.fmClock, subNow()));
		}
	}
}

static void subTo(uint64_t ticks) {
	arc6502Run(&board.sub, &subBus, arcCycles(&board.subClock, ticks));
}

// Before the 68000 looks at something that the 65C02 may change. (MAME's runs a line of the picture behind.)
static void subUpToNow(void) {
	if (!arcMameLike) {
		subTo(now());
	}
}

// --- The 68000's bus, where it isn't memory ---

static void asks(void) {
	int level = 0;
	for (unsigned bits = board.asked; bits >>= 1;) {
		level++;
	}
	arc68kIrq(&board.cpu, level);
}

static uint16_t isOver(unsigned level) {
	subTo(now());
	board.asked &= (uint8_t) ~(1u << level);
	asks();
	return 0;
}

static void latchWrite(unsigned n, uint8_t data) {
	subTo(now());
	board.latch[n] = data;
	if (isLater()) {
		board.sub.cpu.nmi |= !board.waits;
		board.waits = 1;
	}
}

static void subReset(void) {
	subTo(now());
	board.sub.cpu.nmi = false;
	arc6502Reset(&board.sub, &subBus);
}

static uint16_t dogKicked(void) {
	board.dog = (int64_t) (now() + hw.base * DOG_SECONDS);
	return 0;
}

static uint16_t spritesRead(uint32_t at) {
	const struct X1001* const x = &board.video.sprites;
	return at / 2 < X1001_LINES ? x->lines[at / 2] : x->control[at / 2 & 3];
}

static void spritesWrite(uint32_t at, uint16_t data, uint16_t mask) {
	struct X1001* const x = &board.video.sprites;
	if (mask & 0xFF) {
		*(at / 2 < X1001_LINES ? &x->lines[at / 2] : &x->control[at / 2 & 3]) = (uint8_t) data;
	}
}

static uint8_t switchesRead(uint32_t at) {
	return (uint8_t) (*hw.switches >> (at & 2 ? 0 : 8));
}

// The chip against copies. One keeps what is written, the high scores among it, and says its own name when it is asked to.
static uint16_t guardRead(uint32_t at) {
	static const uint8_t name[] = "WALTZ0";
	unsigned const word = at >> 1 & (GUARDED - 1);
	if (hw.is->guard == KEEPS && at - 0x200000 < 0x200) {
		return guarded[0x7C] == 0xA3 && word >= 0x80 && word < 0x86 ? name[word - 0x80] : guarded[word];
	} else if (hw.is->guard == WORDS && at - 0x200100 < 0x10) {
		return guarded[word & 7];
	} else if (hw.is->guard == SUMS && at - 0x21C000 < 0x4000) {
		unsigned const sum = (at - 0x21C000) / 2;
		return (uint16_t) (sum == 0 ? 0x3D : sum == 0x800 ? 0x76 : sum == 0x1000 ? 0x10 : sum * 0x1F);
	}
	return 0;
}

static void guardWrite(uint32_t at, uint16_t data, uint16_t mask) {
	unsigned const word = at >> 1 & (GUARDED - 1);
	if (!(mask & 0xFF)) {
		return;
	} else if (hw.is->guard == KEEPS && at - 0x200000 < 0x200) {
		guarded[word] = (uint8_t) data;
	} else if (hw.is->guard == WORDS && at - 0x200100 < 0x10) {
		guarded[word & 7] = (uint8_t) data;
	}
}

static uint8_t sharedRead(uint32_t at) {
	subUpToNow();
	return board.shared[at >> 1 & (SHARED - 1)];
}

static uint8_t counterRead(uint32_t at) {
	uint8_t const pressed = hw.is->map == USCLSSIC ? ~*hw.buttons >> (board.second ? 4 : 0) & 7 : 0;
	return upd4701Read(&board.counter, at >> 1 & 3, pressed);
}

static uint16_t earlyRead(uint32_t at) {
	uint32_t const sprites = hw.is->map == TNDRCADE ? 0x600000 : 0xD00000, shared = hw.is->map == TNDRCADE ? 0xA00000 : 0xB00000;
	if (at - shared < SHARED * 2) {
		return sharedRead(at);
	} else if (at - sprites < 0x608) {
		return spritesRead(at - sprites);
	} else if (hw.is->map == TNDRCADE) {
		return 0;
	} else if (at - 0x100000 < X1010_SPACE) {
		wavesTo(now());
		return x1010ReadWord(&board.waves, (at - 0x100000) / 2);
	}
	return at - 0x600000 < 4 ? switchesRead(at) : guardRead(at);
}

static uint16_t calibr50Read(uint32_t at) {
	if (at - 0xD00000 < 0x608) {
		return spritesRead(at - 0xD00000);
	} else if (at - 0xA00010 < 8) {
		return counterRead(at);
	}
	switch (at) {
	case 0x100000: return isOver(4);
	case 0x300000: return isOver(2);
	case 0x400000: return dogKicked();
	case 0x600000: case 0x600002: return switchesRead(at);
	case 0xA00000: case 0xA00002: return (uint16_t) *hw.port[at >> 1 & 1];
	case 0xA00008: return (uint16_t) *hw.coins;
	case 0xA00018:
		upd4701Reset(&board.counter, 0);
		upd4701Reset(&board.counter, 1);
		return 0;
	case 0xB00000:
		subUpToNow();
		return board.latch[1];
	default: return 0;
	}
}

static uint16_t usclssicRead(uint32_t at) {
	if (at - 0x800000 < 0x608) {
		return spritesRead(at - 0x800000);
	} else if (at - 0xA00000 < 6) {
		return board.video.layer[0].control[(at - 0xA00000) / 2];
	} else if (at - 0xB40000 < 8) {
		return counterRead(at);
	} else if (at - 0xB40018 < 8) {
		static const uint8_t shifts[4] = { 8, 12, 0, 4 };
		return *hw.switches >> shifts[(at - 0xB40018) / 2] & 15;
	}
	return at == 0xB40010 ? (uint16_t) *hw.coins : at == 0xB80000 ? isOver(4) : 0;
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	(void) mask;
	at &= 0xFFFFFE;
	return hw.is->map == USCLSSIC ? usclssicRead(at) : hw.is->map == CALIBR50 ? calibr50Read(at) : earlyRead(at);
}

static void drawTo(int line) {
	if (line > drawn) {
		setaVideoDraw(&board.video, &hw.video, drawn, line);
		drawn = line;
	}
}

static void flagWrite(uint16_t data, uint16_t mask) {
	if (mask & 0xFF00) {
		board.video.sprites.opaque = (uint8_t) (data >> 8);
	}
}

static void subControl(unsigned word, uint8_t data) {
	if (word >= 2) {
		latchWrite(word - 2, data);
	} else if (!word) {
		if (data & 1 && !board.reset) {
			subReset();
		}
		board.reset = data & 1;
	}
}

static void earlyWrite(uint32_t at, uint16_t data, uint16_t mask) {
	bool const first = hw.is->map == TNDRCADE;
	uint32_t const sprites = first ? 0x600000 : 0xD00000, shared = first ? 0xA00000 : 0xB00000, control = first ? 0x800000 : 0xA00000;
	if (at - shared < SHARED * 2) {
		subUpToNow();
		if (mask & 0xFF) {
			board.shared[at >> 1 & (SHARED - 1)] = (uint8_t) data;
		}
	} else if (at - sprites < 0x608) {
		spritesWrite(at - sprites, data, mask);
	} else if (at - control < 8) {
		if (mask & 0xFF) {
			subControl((at - control) / 2, (uint8_t) data);
		}
	} else if (at == (first ? 0x200000u : 0x300000u)) {
		isOver(2);
	} else if (at == (first ? 0x400000u : 0xC00000u)) {
		flagWrite(data, mask);
	} else if (first) {
		return;
	} else if (at - 0x100000 < X1010_SPACE) {
		wavesTo(now());
		x1010WriteWord(&board.waves, (at - 0x100000) / 2, data, mask);
	} else if (at - 0x400000 < 8 && mask & 0xFF) {
		board.tileBank[at >> 1 & 3] = (uint8_t) data;
	} else if (at == 0x500000 && mask & 0xFF) {
		if (!(data & 0x30)) {
			isOver(1);
			isOver(3);
		}
	} else if (at - 0x800000 < 6) {
		x1012Write(&board.video.layer[0], (at - 0x800000) / 2, data, mask);
	} else {
		guardWrite(at, data, mask);
	}
}

static void calibr50Write(uint32_t at, uint16_t data, uint16_t mask) {
	if (at - 0xD00000 < 0x608) {
		spritesWrite(at - 0xD00000, data, mask);
	} else if (at - 0x800000 < 6) {  // (the road is bent by moving the layer line by line)
		drawTo((int) (now() / TICKS_LINE + hw.blank) - LINES + 1);
		x1012Write(&board.video.layer[0], (at - 0x800000) / 2, data, mask);
	} else if (at == 0x300000) {
		isOver(2);
	} else if (at == 0xC00000) {
		flagWrite(data, mask);
	} else if (at == 0xB00000 && mask & 0xFF) {
		latchWrite(0, (uint8_t) data);
	} else if (at == 0x500000 && mask & 0xFF) {
		bool const held = !(data & 0x10);
		subTo(now());
		if (!held && board.sub.held) {
			subReset();
		}
		board.sub.held = held;
	}
}

static void ballMoves(void) {
	for (unsigned axis = 0; axis < 2; axis++) {
		upd4701Move(&board.counter, axis, *hw.ball[board.second][axis]);
		if (board.zeroed) {
			upd4701Reset(&board.counter, axis);
		}
	}
}

static void usclssicControl(uint8_t data) {
	board.high = data >> 4 & 1;
	board.zeroed = data >> 7;
	if (board.second != (data >> 6 & 1)) {
		board.second = data >> 6 & 1;
		for (unsigned axis = 0; axis < 2; axis++) {
			board.counter.last[axis] = *hw.ball[board.second][axis] & 0xFFF;
		}
	}
	ballMoves();
	arcCoinLocks(3, ~data >> 2 & 3u);
}

static void usclssicWrite(uint32_t at, uint16_t data, uint16_t mask) {
	if (at - 0x800000 < 0x608) {
		spritesWrite(at - 0x800000, data, mask);
	} else if (at - 0xA00000 < 6) {
		x1012Write(&board.video.layer[0], (at - 0xA00000) / 2, data, mask);
	} else if (at == 0x900000) {
		flagWrite(data, mask);
	} else if (at == 0xB4000A) {
		isOver(2);
	} else if (at == 0xB40018) {
		dogKicked();
	} else if (at == 0xB40000 && mask & 0xFF) {
		usclssicControl((uint8_t) data);
	} else if (at == 0xB40010 && mask & 0xFF) {
		latchWrite(0, (uint8_t) data);
	}
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE;
	if (hw.is->map == USCLSSIC) {
		usclssicWrite(at, data, mask);
	} else if (hw.is->map == CALIBR50) {
		calibr50Write(at, data, mask);
	} else {
		earlyWrite(at, data, mask);
	}
}

// --- Loading ---

static uint16_t bankedTile(uint16_t code) {
	return (code & 0x3E00) == 0x3E00 ? (uint16_t) ((code & 0x7F) | board.tileBank[code >> 7 & 3] >> 1 << 7) : code;
}

static uint16_t halvedTile(uint16_t code) {
	return (uint16_t) (code + (board.high ? MORE_TILES : 0));
}

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) CRYSTAL / 2 * arcCpuPercent / 100, hw.base);
	arcClockRate(&board.subClock, CRYSTAL / 8, hw.base);
	arcClockRate(&board.waveClock, CRYSTAL, hw.base * X1010_SAMPLE);
	arcClockRate(&board.fmClock, FM_HERTZ, hw.base);
	arcClockRate(&board.beatClock, BEATS, hw.base);
	arcClockRate(&board.mixClock, SOUND_RATE, hw.base);
}

static void stateLoaded(void) {
	clocksSet();
	arc68kLoaded(&board.cpu);
	arc6502Loaded(&board.sub);
	x1010Loaded(&board.waves);
	if (hw.is->map == TNDRCADE) {
		ym2203Loaded(&board.opn);
		ym3812Loaded(&board.opl);
	}
	arcStreamLoaded(&waves);
	arcStreamLoaded(&fm);
	arcStreamLoaded(&psg);
	arcStreamLoaded(&opl);
	board.dog = board.dog < 0 ? 0 : board.dog;
	board.beats = board.beats < -1 || board.beats > 1 ? 0 : board.beats;
	board.second &= 1, board.zeroed &= 1, board.high &= 1, board.reset &= 1, board.waits &= 1, board.late &= 1;
	bankSet();
}

static void unload(void) {
	setaVideoFree(&hw.video);
	memset(&hw, 0, sizeof(hw));
}

static bool videoLoad(void) {
	static const struct X1012Colors four = { 0, 0x1F, 0xF }, six = { OPEN_COLORS, 0x1C, 0x3F };
	const struct Machine* const m = hw.is;
	const struct ArcMemory* const layers[2] = { arcMemory("tiles"), NULL };
	enum SetaTiles const tiles[2] = { m->map == USCLSSIC ? SETA_6 : SETA_4, SETA_4 };
	struct X1012Colors const way = m->map == USCLSSIC ? six : four;
	hw.video.top = m->top, hw.video.width = 384, hw.video.height = m->height;
	hw.video.layers = m->map != TNDRCADE;
	hw.video.sprites = (struct X1001Rom) { .bank = 0x1000, .down = 0xE, .downTurned = -0x12, .backDown = -1, .backDownTurned = 1,
		.across = m->across, .acrossTurned = m->acrossTurned, .banked = true };
	hw.video.layer[0] = (struct X1012Wiring) { .colors = { way, way }, .left = m->layer, .leftTurned = m->layerTurned,
		.number = m->map == DOWNTOWN ? bankedTile : m->map == USCLSSIC ? halvedTile : NULL };
	return setaVideoLoad(&hw.video, arcMemory("sprites"), SETA_PLAIN, layers, tiles);
}

static void memoryMap(const struct ArcMemory* program) {
	uint16_t* const codes = board.video.sprites.codes;
	uint16_t* const map = board.video.layer[0].map;
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arc68kMap(&bus, 0, (uint32_t) program->size - 1, program->data, NULL);
	switch (hw.is->map) {
	case TNDRCADE:
		arc68kMap(&bus, 0x380000, 0x380FFF, board.colors, board.colors);
		arc68kMap(&bus, 0xC00000, 0xC03FFF, codes, codes);
		arc68kMap(&bus, 0xE00000, 0xE03FFF, board.work, board.work);
		arc68kMap(&bus, 0xFFC000, 0xFFFFFF, board.work, board.work);
		return;
	case USCLSSIC:
		arc68kMap(&bus, 0xB00000, 0xB00FFF, board.colors, board.colors);
		arc68kMap(&bus, 0xC00000, 0xC03FFF, codes, codes);
		arc68kMap(&bus, 0xD00000, 0xD03FFF, map, map);
		arc68kMap(&bus, 0xD04000, 0xD04FFF, board.more[0], board.more[0]);
		arc68kMap(&bus, 0xE00000, 0xE00FFF, board.more[1], board.more[1]);
		break;
	case CALIBR50:
		arc68kMap(&bus, 0x200000, 0x200FFF, kept, kept);
		arc68kMap(&bus, 0x904000, 0x904FFF, board.more[0], board.more[0]);
		// fall through
	case DOWNTOWN:
		arc68kMap(&bus, 0x700000, 0x700FFF, board.colors, board.colors);
		arc68kMap(&bus, 0x900000, 0x903FFF, map, map);
		arc68kMap(&bus, 0xE00000, 0xE03FFF, codes, codes);
		break;
	}
	for (uint32_t at = hw.is->map == DOWNTOWN ? 0xF00000 : 0xFF0000; at < 0x1000000; at += WORK) {
		arc68kMap(&bus, at, at + WORK - 1, board.work, board.work);
	}
}

static void subMap(void) {
	memset(&subBus, 0, sizeof(subBus));
	subBus.kind = ARC_65C02;
	subBus.readOther = subRead, subBus.writeOther = subWrite;
	arc6502Map(&subBus, 0xC000, 0xFFFF, hw.program + 0xC000, NULL);
	if (!isLater()) {
		uint16_t const own = hw.is->map == TNDRCADE ? 0x6000 : 0x7000;
		arc6502Map(&subBus, 0, SUB_RAM - 1, board.subRam, board.subRam);
		arc6502Map(&subBus, 0x5000, 0x5000 + SHARED - 1, board.shared, board.shared);
		arc6502Map(&subBus, own, 0x7FFF, hw.program + own, NULL);
	}
}

static void portsLoad(void) {
	hw.port[0] = arcPort("P1"), hw.port[1] = arcPort("P2"), hw.coins = arcPort("COINS"), hw.switches = arcPort("DSW");
	hw.lever[0] = arcPort("ROT1"), hw.lever[1] = arcPort("ROT2"), hw.buttons = arcPort("BUTTONS");
	for (unsigned player = 0; player < 2; player++) {
		static const char* const names[2][2] = { { "TRACK1_X", "TRACK1_Y" }, { "TRACK2_X", "TRACK2_Y" } };
		for (unsigned axis = 0; axis < 2; axis++) {
			hw.ball[player][axis] = hw.is->map == CALIBR50 ? hw.lever[axis] : arcPort(names[player][axis]);
		}
	}
}

static bool load(char* problem, size_t size) {
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const second = arcMemory("sub"), *const samples = arcMemory("x1snd"), *const colorRom = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	memset(&board, 0, sizeof(board));
	memset(colors, 0, sizeof(colors));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]) && !hw.is; i++) {
		hw.is = strcmp(machines[i].name, arcGame.set->machine) ? NULL : &machines[i];
	}
	if (!hw.is || !program || program->size < 0x10000 || program->size > 0x100000 || !second || second->size < BANKS_AT + BANK ||
			(hw.is->map != TNDRCADE && (!samples || !samples->size)) || (hw.is->map == USCLSSIC && (!colorRom || colorRom->size < 0x400)) || !videoLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.base = (uint64_t) hw.is->rate * TICKS_FRAME / RATE_PARTS;
	hw.blank = hw.is->top + hw.is->height;
	hw.program = second->data, hw.banks = (unsigned) (second->size - BANKS_AT) / BANK;
	if (samples) {
		x1010Load(&hw.samples, samples->data, samples->size);
	}
	if (!strcmp(hw.is->name, "arbalest") && program->size > 0x80010) {
		memset(program->data + 0x80000, 0, 0x10);  // (the program looks for a debugger's ROM here, and MAME shows it none)
	}
	arcWordsToHost(program->data, program->size);
	memoryMap(program);
	subMap();
	portsLoad();
	for (unsigned i = 0; hw.is->map == USCLSSIC && i < 0x200; i++) {  // (half of the sprites' colors and of the layer's are in a ROM)
		uint16_t const word = (uint16_t) (colorRom->data[2 * i] << 8 | colorRom->data[2 * i + 1]);
		setaColors(&colors[i < ROM_COLORS ? OPEN_COLORS + ROM_COLORS + i : i], &word, 1);
	}
	memset(kept, 0, sizeof(kept));
	memset(guarded, hw.is->guard == KEEPS ? 0xFF : 0, sizeof(guarded));
	if (hw.is->map == CALIBR50) {
		arcKept = (struct ArcKept) { (uint8_t*) kept, sizeof(kept) };
	} else if (hw.is->guard == KEEPS) {
		arcKept = (struct ArcKept) { guarded, sizeof(guarded) };
	}

	arcOutput.width = hw.video.width, arcOutput.height = hw.is->height;
	arcOutput.frameRate = (double) hw.is->rate / RATE_PARTS;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.work, hw.is->map == TNDRCADE ? SMALL_WORK : WORK,
		hw.is->map == TNDRCADE ? 0xE00000 : hw.is->map == DOWNTOWN ? 0xF00000 : 0xFF0000 };
	arcWatched[0].size = WORK;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.colors, 0x400, 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.video.layer[0].map, sizeof(board.video.layer[0].map), 0 };
	arcWatched[3] = (struct ArcWork) { board.shared, sizeof(board.shared), 0 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.video.sprites.codes, sizeof(board.video.sprites.codes), 0 };
	arcWatched[5] = (struct ArcWork) { board.video.sprites.lines, sizeof(board.video.sprites.lines), 0 };
	arcWatched[6] = (struct ArcWork) { (uint8_t*) registers, sizeof(registers), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStatePart(kept, sizeof(kept), NULL);
	arcStatePart(guarded, sizeof(guarded), NULL);
	arcStreamPart(&waves);
	arcStreamPart(&fm);
	arcStreamPart(&psg);
	arcStreamPart(&opl);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	if (hw.is->guard == WORDS) {
		memset(guarded, 0, sizeof(guarded));
	}
	clocksSet();
	x1001Power(&board.video.sprites);
	x1010Power(&board.waves);
	ym2203Power(&board.opn);
	ym3812Power(&board.opl);
	arcStreamSet(&waves, (double) CRYSTAL / X1010_SAMPLE, SOUND_RATE, 0.5 * X1010_LEVEL);
	arcStreamSet(&fm, (double) FM_HERTZ / YM2203_FM, SOUND_RATE, 0.35);
	arcStreamSet(&psg, (double) FM_HERTZ / YM2203_PSG, SOUND_RATE, 0.35);
	arcStreamSet(&opl, (double) FM_HERTZ / YM3812_SAMPLE, SOUND_RATE, 0.5);
	bankSet();
	arc68kPower(&board.cpu, &bus);
	arc6502Power(&board.sub, &subBus);
	board.sub.event = INT64_MAX;
	board.dog = NEVER;
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// The watchdog has the whole board start again, but for its memories
static void restart(void) {
	board.asked = board.waits = 0;
	board.dog = NEVER;
	board.bank = 0;
	board.sub.cpu.irq = 0, board.sub.cpu.nmi = false, board.sub.held = 0;
	bankSet();
	arc68kReset(&board.cpu, &bus);
	arc6502Reset(&board.sub, &subBus);
}

static void subIrq(void) {
	board.sub.cpu.irq = 1;
}

// The interrupts at the start of a line of the picture
static void lineStarts(unsigned line) {
	bool const step = line % STEP_LINES == 0, blank = line == hw.blank;
	switch (hw.is->map) {
	case CALIBR50: case USCLSSIC:
		board.asked |= (uint8_t) ((step ? 1u << 4 : 0) | (line == LATE_LINE ? 1u << 2 : 0));
		if (hw.is->map == USCLSSIC ? blank : step && !arcMameLike) {
			subIrq();
		}
		break;
	default:
		board.asked |= (uint8_t) (blank ? 1u << hw.is->level : 0);
		board.sub.cpu.nmi |= line == NMI_LINE;
		if (hw.is->map == TNDRCADE ? line % TIMER_LINES == 0 : line == IRQ_LINE) {
			subIrq();
		}
		break;
	}
	asks();
}

static void runTo(uint64_t until) {
	bool const beating = hw.is->map == CALIBR50 && arcMameLike;
	uint64_t const beat = beating ? arcTicks(&board.beatClock, board.beats + 1) : until;
	if (beat < until) {
		arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, beat));
		subTo(beat);
		subIrq();
		board.beats++;
	}
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, until));
	subTo(until);
}

static void picture(void) {
	drawTo(X1001_HEIGHT);
	memcpy(registers, board.video.layer[0].control, sizeof(registers));
	if (hw.is->map == USCLSSIC) {
		setaColors(colors, board.colors + ROM_COLORS, ROM_COLORS);
		setaColors(colors + OPEN_COLORS, board.colors, ROM_COLORS);
	} else {
		setaColors(colors, board.colors, OPEN_COLORS);
	}
	setaVideoShow(&hw.video, colors);
}

static void sound(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const samples = (unsigned) arcClockFrame(&board.mixClock, TICKS_FRAME);
	memset(sums, 0, sizeof(sums));
	if (hw.is->map == TNDRCADE) {
		fmTo(TICKS_FRAME);
		arcStreamMix(&fm, sums, samples);
		arcStreamMix(&psg, sums, samples);
		arcStreamMix(&opl, sums, samples);
		int64_t const clocks = arcClockFrame(&board.fmClock, TICKS_FRAME);
		ym2203Frame(&board.opn, clocks);
		ym3812Frame(&board.opl, clocks);
	} else {
		wavesTo(TICKS_FRAME);
		arcStreamMix(&waves, sums, samples);
		x1010Frame(&board.waves, arcClockFrame(&board.waveClock, TICKS_FRAME));
	}
	arcSoundFinish(sums, samples);
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	drawn = 0;
	if (isLater()) {
		ballMoves();
	}
	for (unsigned i = 0; i < LINES; i++) {
		if (i || !board.late) {
			lineStarts((hw.blank + i) % LINES);
		}
		runTo((uint64_t) (i + 1) * TICKS_LINE);
		if ((int64_t) (i + 1) * TICKS_LINE >= board.dog) {
			restart();
		}
	}
	board.late = 0;
	picture();
	sound();
	board.dog -= board.dog == NEVER ? 0 : TICKS_FRAME;
	board.beats -= hw.is->map == CALIBR50 && arcMameLike ? arcClockFrame(&board.beatClock, TICKS_FRAME) : 0;
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arc6502Frame(&board.sub, arcClockFrame(&board.subClock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard downtownBoard = { "Seta's 68000 and 65C02 boards", load, unload, power, frame, mode };
