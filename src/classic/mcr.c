/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's bally/mcr.cpp, mcr_m.cpp, mcr_v.cpp, mcr3.cpp and mcr3_v.cpp (BSD-3-Clause). */

// Midway's MCR boards of 1981 to 1987: a Z80 with a CTC, one map of 32 x 30 tiles and sprites of 32 x 32 dots, on a picture of 512 x 480 that is
// shown in two halves, line about line, sixty of them a second. The tiles' dots are twice as large as the sprites'. A later one scrolls its map and
// has letters before it. Sound comes from boards of its own (midwaysound.h).

#include "mcr.h"
#include "midwaysound.h"
#include "turns.h"
#include "../samples.h"
#include "../tiles.h"
#include "../z80ctc.h"

#include <stdio.h>
#include <string.h>

enum { WIDTH = 512, HEIGHT = 480, COLUMNS = 32, ROWS = 30, FRAMES = 30, SAMPLES = 48000 / FRAMES };
enum { IO_EARLY = 3 };                  // the cycles before the end of an IN or an OUT at which it is on the bus
#define NEVER INT64_MAX

enum Family { FIRST, SECOND, THIRD, MONO, SCROLLS };
enum Special {
	NOTHING, SOLARFOX, KICK, DPOKER, WACKO, TWOTIGER, KROOZR, JOURNEY, DOTRONE, DEMODERB, DEMODERM, SARGE, MAXRPM, RAMPAGE, POWERDRV, STARGRDS, SPYHUNT, CRATER,
	TURBOTAG,
};
static const struct Machine {
	const char* init;
	uint8_t family, special, sounds, still;
	uint8_t front;                      // journey's sprites have 64 colors of their own
} machines[] = {
	{ "solarfox", FIRST, SOLARFOX, 1 << MIDWAY_SSIO, 0, 0 }, { "kick", FIRST, KICK, 1 << MIDWAY_SSIO, 0, 0 },
	{ "dpoker", FIRST, DPOKER, 1 << MIDWAY_SSIO, 0, 0 }, { "mcr_90010", SECOND, NOTHING, 1 << MIDWAY_SSIO, 0, 0 },
	{ "wacko", SECOND, WACKO, 1 << MIDWAY_SSIO, 0, 0 }, { "twotiger", SECOND, TWOTIGER, 1 << MIDWAY_SSIO, 0, 0 },
	{ "kroozr", SECOND, KROOZR, 1 << MIDWAY_SSIO, 0, 0 }, { "journey", SECOND, JOURNEY, 1 << MIDWAY_SSIO, 0, 0x40 },
	{ "mcr_91490", THIRD, NOTHING, 1 << MIDWAY_SSIO, 0, 0 }, { "dotrone", THIRD, DOTRONE, 1 << MIDWAY_SSIO | 1 << MIDWAY_TALK, 0, 0 },
	{ "nflfoot", THIRD, DOTRONE, 1 << MIDWAY_SSIO | 1 << MIDWAY_TALK, 0, 0 },
	{ "demoderb", THIRD, DEMODERB, 1 << MIDWAY_SSIO | 1 << MIDWAY_SQUEAK, 1 << MIDWAY_SSIO, 0 },
	{ "demoderm", MONO, DEMODERM, 1 << MIDWAY_SQUEAK, 0, 0 }, { "sarge", MONO, SARGE, 1 << MIDWAY_SQUEAK, 0, 0 },
	{ "maxrpm", MONO, MAXRPM, 1 << MIDWAY_SQUEAK, 0, 0 }, { "rampage", MONO, RAMPAGE, 1 << MIDWAY_GOOD, 0, 0 },
	{ "powerdrv", MONO, POWERDRV, 1 << MIDWAY_GOOD, 0, 0 }, { "stargrds", MONO, STARGRDS, 1 << MIDWAY_GOOD, 0, 0 },
	{ "spyhunt", SCROLLS, SPYHUNT, 1 << MIDWAY_SSIO | 1 << MIDWAY_DELUXE, 0, 0 }, { "crater", SCROLLS, CRATER, 1 << MIDWAY_SSIO, 0, 0 },
	{ "turbotag", SCROLLS, TURBOTAG, 1 << MIDWAY_SSIO | 1 << MIDWAY_DELUXE, 1 << MIDWAY_DELUXE, 0 },
};

static struct {
	struct ArcZ80 cpu;
	struct Z80Ctc ctc;
	struct ArcSamples samples;
	int64_t at;                         // the Z80's clock, as if it ran at its own pace
	int64_t early;                      // how far its first cycle lies before the frame's start, in units
	int64_t converts;                   // when a converter has done
	int64_t coins[2];                   // dpoker: when a coin has gone in, and when its hopper moves on
	uint32_t line;                      // the next one
	uint32_t frames;
	uint8_t ram[0x800], sprites[0x200], video[0x800], letters[0x400], more[0x200], paints[0x80];
	uint8_t dog;                        // the blanks that are left until it bites
	uint8_t turned;                     // the picture, for the player on the other side
	uint8_t second;                     // which of two sets of switches is read
	uint8_t output;                     // what was last written to the switches' second port
	uint8_t converted, channel, latched, reads, starts;  // the converters
	uint8_t gears[2], levers;           // maxrpm
	uint8_t coin, coinBefore;
	uint8_t scrollX[2], scrollY[2];
	uint8_t late, spare[3];
} board;

static struct {
	const struct Machine* m;
	struct Turns turns;
	int64_t frame;
	int32_t unit;
	unsigned width;
	uint8_t* rom;
	const uint32_t* in[5];              // IP0 to IP4, or MONO.IP0 to MONO.IP4
	const uint32_t* other[4];           // what else a machine has
	uint32_t colors[132];
	struct ArcTiles tiles, sprites, letters;
	int spriteLeft, spriteRight;        // a shift of the first kind's sprites, and with the picture turned
	unsigned scrolled;
	bool mirrorX, mirrorY;              // the picture is seen in a mirror
} hw;
static struct ArcZ80Bus bus;
static struct ArcStream recorded;
static uint8_t dots[HEIGHT][WIDTH], marks[HEIGHT][WIDTH];
static bool isRunning;

// --- Time ---

static int64_t paced(int64_t clock) {
	return arcCpuPercent == 100 ? clock : (clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}

static int64_t cycleNow(void) {                        // the CTC's as well
	int64_t const now = isRunning ? arcZ80Now() - IO_EARLY : board.cpu.clock;
	return now > 0 ? paced(now) : 0;
}

static int64_t unitsOf(int64_t cycle) {
	return cycle * hw.unit - board.early;
}

static int64_t unitsNow(void) {
	return unitsOf(cycleNow());
}

static int64_t after(int64_t nanoseconds) {
	return unitsNow() + hw.frame * FRAMES / 1000000 * nanoseconds / 1000;
}

// --- The CTC ---

static void ctcOut(unsigned channel, bool high, int64_t now) {
	if (!channel) {
		z80CtcLine(&board.ctc, 1, high, now, ctcOut);
	}
}

static void ctcAsks(void) {
	int const vector = z80CtcAsks(&board.ctc);
	board.cpu.irq = vector >= 0;
	board.cpu.vector = vector >= 0 ? (uint8_t) vector : board.cpu.vector;
}

static void ctcTo(int64_t now) {
	z80CtcTo(&board.ctc, now, ctcOut);
	ctcAsks();
}

static void acknowledge(void) {
	z80CtcTaken(&board.ctc);
	ctcAsks();
}

static void returned(void) {
	z80CtcReturned(&board.ctc);
	ctcAsks();
}

// --- Switches ---

static uint8_t in(unsigned which) {
	return (uint8_t) *hw.in[which];
}

static uint8_t other(unsigned which) {
	return (uint8_t) *hw.other[which];
}

static uint8_t switches(unsigned which) {
	uint8_t const own = in(which);
	switch (hw.m->special) {
	case SOLARFOX:
		if (which == 0) {
			uint8_t const seen = board.turned ? own | 0x08 : (uint8_t) ((own & ~0x14) | 0x08 | (own & 0x08) >> 1 | (in(2) & 0x01) << 4);
			return (own & ~0x1C) | (seen & 0x1C);
		}
		return which == 1 ? (board.turned ? own : own >> 4) | 0xF0 : own;
	case KICK: return which == 1 ? (own & 0x0F) | (uint8_t) (other(0) << 4) : own;
	case DPOKER:
		if (which == 0) {
			uint8_t seen = own | (board.coin >> 1 & 1);
			seen ^= (seen << 1 & 0x80) | board.coin;
			return (own & ~0x8E) | (seen & 0x8E);
		}
		return own;
	case WACKO: return board.second && (which == 1 || which == 2) ? other(which - 1) : own;
	case KROOZR: return which == 1 ? (own & ~0x47) | (other(0) & 0x80) >> 1 | (other(0) & 0x70) >> 4 : own;
	case DEMODERB: case DEMODERM: {
		if (which != 1 && which != 2) {
			return own;
		}
		uint8_t const seen = own | (uint8_t) (other((which - 1) * 2 + board.second) << 2);
		return hw.m->special == DEMODERM ? seen : (own & 3) | (seen & 0xFC);
	}
	case MAXRPM:
		if (which == 1) {
			return board.latched;
		} else if (which == 2) {               // both players' gears, moved by their levers
			static const uint8_t codes[5] = { 0x00, 0x05, 0x06, 0x01, 0x02 };
			uint8_t const levers = other(0), pulled = board.levers & ~levers, start = in(0);
			for (unsigned i = 0; i < 2; i++) {
				if (!(start & (i ? 0x04 : 0x08))) {
					board.gears[i] = 0;
				}
				if (pulled >> (2 * i) & 1 && board.gears[i] < 4) {
					board.gears[i]++;
				}
				if (pulled >> (2 * i + 1) & 1 && board.gears[i] > 0) {
					board.gears[i]--;
				}
			}
			board.levers = levers;
			return (uint8_t) ~((codes[board.gears[0]] << 4) + codes[board.gears[1]]);
		}
		return own;
	case RAMPAGE: return which == 4 ? own | (uint8_t) (midwayStatus(MIDWAY_GOOD) << 7) : own;
	case POWERDRV: return which == 2 ? own | (uint8_t) (midwayStatus(MIDWAY_GOOD) << 7) : own;
	case STARGRDS:
		if (which == 0) {
			uint8_t const seen = board.second ? (own & ~0x0A) | (other(0) & 0x0A) : own;
			return (seen & ~0x10) | (midwayStatus(MIDWAY_GOOD) << 4 & 0x10);
		}
		return own;
	case SPYHUNT: case TURBOTAG:
		return which == 1 ? (own & ~0x60) | ((own | midwayStatus(MIDWAY_DELUXE) << 5) & 0x60) : which == 2 ? (board.reads ? board.converted : 0xFF) : own;
	case DOTRONE: return which == 2 && !strcmp(hw.m->init, "nflfoot") ? own & 0x7F : own;  // (a line from its fourth processor, which isn't here)
	default: return own;
	}
}

static void play(unsigned channel, unsigned sound, bool on) {
	if (!arcSamplePlaying(&board.samples, channel)) {
		arcSampleStart(&board.samples, channel, sound, true);
	}
	board.samples.channel[channel].paused = !on;
}

static void coinsOut(uint8_t data) {
	board.turned = data >> 6 & 1;
}

static void second(uint8_t data) {                     // the switches' second output port, which each game has for something else
	switch (hw.m->special) {
	case WACKO: board.second = data & 1; break;
	case TWOTIGER: play(0, 0, data & 2), play(1, 1, data & 2); break;
	case JOURNEY: play(0, 0, data & 1); break;
	case DOTRONE:
		midwayWrite(MIDWAY_TALK, 0, data & 15, unitsNow());
		midwayAsk(MIDWAY_TALK, data >> 4 & 1, unitsNow());
		arcZ80Stop();
		break;
	case DEMODERB: case DEMODERM:
		if (data & 0xC0) {
			board.second = data & 0x40 && (!(data & 0x80) || hw.m->special == DEMODERM);
		}
		midwayWrite(MIDWAY_SQUEAK, 0, data, unitsNow());
		arcZ80Stop();
		break;
	case SPYHUNT: case TURBOTAG: {
		board.second = data >> 7;
		bool const high = data >> 6 & 1;
		if (high && board.starts && board.converts == NEVER) {
			board.converts = after(100909);    // (74 of its own clocks, which a resistor and a capacitor set)
		}
		board.reads = board.starts = !high;
		board.output = data;
		midwayWrite(MIDWAY_DELUXE, 0, data & 15, unitsNow());
		midwayAsk(MIDWAY_DELUXE, data >> 4 & 1, unitsNow());
		arcZ80Stop();
		break;
	}
	}
}

static void sixth(uint8_t data) {                      // the same of the boards with one board for all
	switch (hw.m->special) {
	case DEMODERM: second(data); break;
	case SARGE:
		midwayWrite(MIDWAY_SQUEAK, 0, data, unitsNow());
		arcZ80Stop();
		break;
	case MAXRPM:
		if (!(data & 0x80)) {
			board.latched = board.converted;
		}
		if (!(data & 0x60)) {
			board.channel = (uint8_t) ((board.second & 4) << 1 | (board.second & 8) >> 1 | (board.second & 3));
			board.converts = after(40000);
		}
		midwayWrite(MIDWAY_SQUEAK, 0, data, unitsNow());
		arcZ80Stop();
		break;
	case RAMPAGE: case POWERDRV: case STARGRDS: {
		bool const isGuards = hw.m->special == STARGRDS;
		midwayHold(MIDWAY_GOOD, !(data >> (isGuards ? 6 : 5) & 1), unitsNow());
		midwayWrite(MIDWAY_GOOD, 0, isGuards ? (uint8_t) (data << 1 | data >> 7) : data, unitsNow());
		arcZ80Stop();
		break;
	}
	}
}

static void converted(void) {
	board.converts = NEVER;
	if (hw.m->special == SPYHUNT) {
		board.converted = other(board.second);
	} else if (hw.m->special == TURBOTAG) {
		board.converted = board.second ? other(1) : (uint8_t) (other(0) + 5 * (board.frames & 1));
	} else {                                           // (one with four channels, which can also give how far two are apart)
		static const uint8_t pairs[8][2] = { { 1, 2 }, { 2, 1 }, { 3, 4 }, { 4, 3 }, { 1, 4 }, { 2, 4 }, { 3, 4 }, { 0, 0 } };
		const uint32_t* const channels[4] = { hw.in[1], hw.other[1], hw.other[2], hw.other[3] };
		unsigned const way = board.channel & 15;
		if (way >= 4 && way < 8) {
			board.converted = (uint8_t) *channels[way - 4];
		} else if (way == 15) {
			board.converted = 0;
		} else {
			const uint8_t* const pair = pairs[way >= 12 ? way - 8 : way & 3];
			int const level = 0xFF - ((int) (*channels[pair[1] - 1] & 0xFF) - (int) (*channels[pair[0] - 1] & 0xFF));
			board.converted = (uint8_t) (level < 0 ? 0 : level > 0xFF ? 0xFF : level);
		}
	}
}

// --- Colors ---

static uint32_t threes(unsigned red, unsigned green, unsigned blue) {  // three bits each
	unsigned const r = red << 5 | red << 2 | red >> 1, g = green << 5 | green << 2 | green >> 1, b = blue << 5 | blue << 2 | blue >> 1;
	return r << 16 | g << 8 | b;
}

static void paint(unsigned color, unsigned data) {
	board.paints[2 * color] = (uint8_t) data, board.paints[2 * color + 1] = (uint8_t) (data >> 8);
	unsigned const red = data >> 6 & 7, green = data & 7, blue = data >> 3 & 7;
	if (hw.m->family == FIRST) {
		hw.colors[color] = ((data >> 8 & 15) * 0x11) << 16 | ((data & 15) * 0x11) << 8 | (data >> 4 & 15) * 0x11;
	} else if (hw.m->special == JOURNEY) {             // (the sprites', some of them a little brighter)
		uint32_t const tile = (red << 5 | red << 1) << 16 | (green << 5 | green << 1) << 8 | (blue << 5 | blue << 1);
		hw.colors[color] = tile;
		hw.colors[color + 0x40] = tile | ((color & 0x31) == 0x31 ? 0x111111 : 0);
	} else {
		hw.colors[color] = threes(red, green, blue);
	}
}

static void ninth(unsigned at, uint8_t data) {         // nine bits a color, the last out of the address
	paint(at >> 1 & 0x3F, data | (at & 1u) << 8);
}

// --- Memory ---

static uint8_t readOther(uint16_t at) {
	if (hw.m->special == TWOTIGER && at >= 0xE800) {
		return board.video[(at << 1 & 0x7FE) | (at >> 10 & 1)];
	} else if (hw.m->special == TURBOTAG && at >> 8 == 0x0B) {  // (what its chip against copies gives)
		return at != 0x0B53 ? hw.rom[at] : arcZ80Pc() >= 0x0B29 && arcZ80Pc() < 0x0B2D ? 0x82 : 0x92;
	}
	return 0xFF;
}

static void writeOther(uint16_t at, uint8_t data) {
	switch (hw.m->family) {
	case FIRST:
		if (at >= 0xF400 && at < 0xFC00) {
			unsigned const color = at & 0x1F, was = board.paints[2 * color] | (unsigned) board.paints[2 * color + 1] << 8;
			paint(color, at < 0xF800 ? (was & 0xFF00) | data : (was & 0x00FF) | (unsigned) data << 8);
		}
		break;
	case SECOND:
		if (hw.m->special == TWOTIGER) {
			unsigned const to = (at << 1 & 0x7FE) | (at >> 10 & 1);
			board.video[to] = data;
			if ((to & 0x780) == 0x780) {
				paint((at & 0x400) >> 5 | (at >> 1 & 0x1F), data | (at & 1u) << 8);
			}
		} else if (at >= 0xE800) {                     // (its last 128 bytes are colors too)
			board.video[at & 0x7FF] = data;
			if ((at & 0x780) == 0x780) {
				ninth(at, data);
			}
		}
		break;
	case THIRD:
		if (at >= 0xF800) {
			ninth(at & 0x7F, data);
		}
		break;
	case MONO:
		if (at >> 10 == 0xEC00 >> 10) {
			ninth(at & 0x7F, data);
		}
		break;
	default:
		if (at >> 9 == 0xFA00 >> 9) {
			ninth(at & 0x7F, data);
		}
		break;
	}
}

static uint8_t portIn(uint16_t port) {
	unsigned const at = port & 0xFF;
	if (at >= 0xF0 && (at < 0xF4 || hw.m->family == MONO)) {
		int64_t const now = cycleNow();
		ctcTo(now);
		return z80CtcRead(&board.ctc, at & 3, now);
	} else if (hw.m->family == MONO) {
		return at < 0x80 && (at & 7) < 5 ? (at < 5 ? switches(at) : in(at & 7)) : 0xFF;
	} else if (at < 0x20) {
		return (at & 7) < 5 ? switches(at & 7) : (at & 7) == 7 ? midwayStatus(MIDWAY_SSIO) : 0xFF;
	} else if (hw.m->special == DPOKER && (at & 0xF3) == 0x20 && at != 0x20) {
		return other((at >> 2 & 3) - 1);
	}
	return 0xFF;
}

static void portOut(uint16_t port, uint8_t data) {
	unsigned const at = port & 0xFF;
	bool const isMono = hw.m->family == MONO;
	if (at >= 0xF0 && (at < 0xF4 || isMono)) {
		int64_t const now = cycleNow();
		ctcTo(now);
		z80CtcWrite(&board.ctc, at & 3, data, now);
		ctcAsks();
		arcZ80Stop();                                  // (its next event may come sooner now)
	} else if (isMono) {
		if (at < 0x80 && (at & 7) == 5) {
			if (hw.m->special == MAXRPM && at == 5) {
				board.second = data >> 1 & 15;
			} else if (hw.m->special == STARGRDS && at == 5) {
				board.second = data >> 1 & 1;
			}
			coinsOut(data);
		} else if (at == 6) {
			sixth(data);
		} else if (at < 0x80 && (at & 7) == 7) {
			board.dog = 16;
		}
	} else if (at < 4) {
		coinsOut(data);
	} else if (at < 8) {
		second(data);
	} else if (at >= 0x1C && at < 0x20) {
		midwayWrite(MIDWAY_SSIO, at & 3, data, unitsNow());
		arcZ80Stop();
	} else if (at == 0xE0) {
		board.dog = 16;
	} else if (hw.m->family == SCROLLS && at >= 0x84 && at < 0x87) {
		if (at == 0x84) {
			board.scrollX[0] = data;
		} else if (at == 0x85) {
			board.scrollX[1] = data & 7, board.scrollY[1] = data >> 7;
		} else {
			board.scrollY[0] = data;
		}
	} else if (hw.m->special == DPOKER && at == 0x34) {
		if (data & 0x40 & ~board.output) {
			board.coins[1] = after(500000000);
		}
		board.output = data;
	}
}

// --- The picture ---

static void tilesDraw(void) {
	unsigned const flip = board.turned ? 7 : 0;
	for (unsigned place = 0; place < COLUMNS * ROWS; place++) {
		unsigned const column = place % COLUMNS, row = place / COLUMNS;
		unsigned const data = hw.m->family == FIRST ? board.video[place] : board.video[2 * place] | (unsigned) board.video[2 * place + 1] << 8;
		unsigned tile, color, mark, flips;
		switch (hw.m->family) {
		case FIRST: tile = data, color = 0, mark = 1, flips = 0; break;
		case SECOND: tile = data & 0x1FF, color = data >> 11 & 3, mark = data >> 14, flips = data >> 9 & 3; break;
		case THIRD: tile = data & 0x3FF, color = data >> 12 & 3, mark = data >> 14, flips = data >> 10 & 3; break;
		default: tile = (data & 0x3FF) | (data >> 4 & 0x400), color = (data >> 12 & 3) ^ 3, mark = 0, flips = data >> 10 & 3; break;
		}
		const uint8_t* const from = hw.tiles.dots + (size_t) (tile % hw.tiles.count) * 64;
		unsigned const left = (flip ? COLUMNS - 1 - column : column) * 16, top = (flip ? ROWS - 1 - row : row) * 16;
		unsigned const across = (flips & 1 ? 7 : 0) ^ flip, down = (flips & 2 ? 7 : 0) ^ flip;
		for (unsigned y = 0; y < 16; y++) {
			const uint8_t* const line = from + ((y >> 1) ^ down) * 8;
			uint8_t* const to = &dots[top + y][left];
			for (unsigned x = 0; x < 16; x++) {
				to[x] = (uint8_t) (color << 4 | line[(x >> 1) ^ across]);
			}
			memset(&marks[top + y][left], (int) (mark << 4), 16);
		}
	}
}

static void spritesFirst(void) {                      // of the first two kinds: their dots are put together, and the tiles behind choose the colors
	for (unsigned i = 0; i < sizeof(board.sprites); i += 4) {
		const uint8_t* const s = &board.sprites[i];
		unsigned const flip = board.turned ? 31 : 0, across = (s[1] & 0x40 ? 31 : 0) ^ flip, down = (s[1] & 0x80 ? 31 : 0) ^ flip;
		int x = (s[2] - 4) * 2, y = (240 - s[0]) * 2;
		x = flip ? 466 - x + hw.spriteRight : x + hw.spriteLeft, y = flip ? 450 - y : y;
		const uint8_t* const from = hw.sprites.dots + (size_t) ((s[1] & 0x3F) % hw.sprites.count) * 1024;
		for (unsigned k = 0; k < 32; k++) {
			unsigned const line = (unsigned) (y + (int) k) & 0x1FF;
			if (line >= HEIGHT) {
				continue;
			}
			for (unsigned j = 0; j < 32; j++) {
				unsigned const at = (unsigned) (x + (int) j) & 0x1FF;
				uint8_t const dot = marks[line][at] |= from[(k ^ down) * 32 + (j ^ across)];
				if (dot & 7) {
					dots[line][at] = dot;
				}
			}
		}
	}
}

static void spritesLater(void) {                      // of the others: the first in the list are the last to be seen, and one of their colors hides them
	bool const wraps = hw.m->family == SECOND || hw.m->family == THIRD;
	memset(marks, 0, sizeof(marks));
	for (int i = sizeof(board.sprites) - 4; i >= 0; i -= 4) {
		const uint8_t* const s = &board.sprites[i];
		if (!wraps && !s[0]) {
			continue;
		}
		unsigned const flip = board.turned ? 31 : 0, across = (s[1] & 0x10 ? 31 : 0) ^ flip, down = (s[1] & 0x20 ? 31 : 0) ^ flip;
		unsigned const color = hw.m->special == SPYHUNT || hw.m->special == TURBOTAG ? 0 : (~s[1] & 3u) << 4 | hw.m->front;
		int x = (s[3] - 3) * 2, y = (241 - s[0]) * 2;
		x -= hw.m->family == SCROLLS ? 12 : 0;
		x = flip ? 480 - x : x, y = flip ? 452 - y : y;
		const uint8_t* const from = hw.sprites.dots + (size_t) ((s[2] | (s[1] & 8u) << 5) % hw.sprites.count) * 1024;
		for (int k = 0; k < 32; k++) {
			int const line = wraps ? (y + k) & 0x1FF : y + k;
			if (line < (wraps ? 2 : 0) || line >= HEIGHT) {
				continue;
			}
			for (int j = 0; j < 32; j++) {
				int const at = wraps ? (x + j) & 0x1FF : x + j;
				unsigned const dot = at < 0 || at >= WIDTH ? 0 : from[((unsigned) k ^ down) * 32 + ((unsigned) j ^ across)];
				if (dot && !marks[line][at]) {
					marks[line][at] = 1;
					if (dot & 7) {
						dots[line][at] = (uint8_t) (color | dot);
					}
				}
			}
		}
	}
}

static void scrolledDraw(void) {
	unsigned const left = (board.scrollX[0] | (unsigned) board.scrollX[1] << 8) * 2 + hw.scrolled, top = (board.scrollY[0] | (unsigned) board.scrollY[1] << 8) * 2;
	for (unsigned y = 0; y < HEIGHT; y++) {
		unsigned const my = (y + top) & 0x3FF, row = my >> 5;
		for (unsigned x = 0; x < hw.width; x++) {
			unsigned const mx = (x + left) & 0xFFF, data = board.video[(row & 15) | mx >> 6 << 4 | (row & 16) << 6];
			unsigned const line = ((my & 31) ^ (data & 0x40 ? 31 : 0)) >> 1;
			dots[y][x] = 0x30 | hw.tiles.dots[(size_t) (((data & 0x3F) | (data >> 1 & 0x40)) % hw.tiles.count) * 512 + line * 32 + ((mx & 63) >> 1)];
		}
	}
}

static void lettersDraw(void) {
	for (unsigned y = 0; y < HEIGHT; y++) {
		for (unsigned x = 0; x < hw.width; x++) {
			unsigned const mx = (x + 16) & 0x1FF, letter = board.letters[mx >> 4 << 5 | y >> 4];
			uint8_t const dot = hw.letters.dots[(size_t) (letter % hw.letters.count) * 64 + (y >> 1 & 7) * 8 + (mx >> 1 & 7)];
			dots[y][x] = dot ? 0x40 | dot : dots[y][x];
		}
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	if (hw.m->family == SCROLLS) {
		scrolledDraw();
		spritesLater();
		lettersDraw();
	} else {
		tilesDraw();
		if (hw.m->family == FIRST || (hw.m->family == SECOND && hw.m->special != JOURNEY)) {
			spritesFirst();
		} else {
			spritesLater();
		}
	}
	bool const across = hw.mirrorX && !arcMameLike, down = hw.mirrorY && !arcMameLike;  // (MAME leaves mirrors to what shows its picture)
	for (unsigned y = 0; y < HEIGHT; y++) {
		uint32_t* const to = arcPicture + y * hw.width;
		const uint8_t* const from = dots[down ? HEIGHT - 1 - y : y];
		for (unsigned x = 0; x < hw.width; x++) {
			to[x] = hw.colors[from[across ? hw.width - 1 - x : x]];
		}
	}
}

// --- Turns ---

static int64_t lineAt(void) {
	return board.line < HEIGHT ? board.line * hw.frame / HEIGHT : NEVER;
}

static int64_t ctcAt(void) {
	int64_t const at = z80CtcNext(&board.ctc);
	return at == NEVER ? at : unitsOf(at);
}

static int64_t next(void) {
	int64_t const times[] = { lineAt(), ctcAt(), board.converts, board.coins[0], board.coins[1], midwayNext() };
	int64_t first = times[0];
	for (unsigned i = 1; i < sizeof(times) / sizeof(times[0]); i++) {
		first = times[i] < first ? times[i] : first;
	}
	return first;
}

static void pulse(unsigned channel, int64_t cycle) {
	z80CtcLine(&board.ctc, channel, true, cycle, ctcOut);
	z80CtcLine(&board.ctc, channel, false, cycle, ctcOut);
	ctcAsks();
}

static void happen(int64_t now) {
	for (int64_t at = next(); at <= now; at = next()) {
		if (lineAt() <= at) {
			int64_t const cycle = (at + board.early) / hw.unit;
			ctcTo(cycle);
			if ((!board.line || board.line == HEIGHT / 2) && strcmp(hw.m->init, "nflfoot")) {
				pulse(2, cycle);
			}
			if (!board.line) {
				pulse(3, cycle);
			}
			board.line++;                              // (MAME comes by at each line, which ends every processor's turn)
		} else if (ctcAt() <= at) {
			ctcTo((at + board.early) / hw.unit);
		} else if (board.converts <= at) {
			converted();
		} else if (board.coins[0] <= at) {
			board.coins[0] = NEVER;
			board.coin &= (uint8_t) ~2;
		} else if (board.coins[1] <= at) {
			board.coins[1] = NEVER;
			if (board.output & 0x40) {
				board.coin ^= 8;
				board.coins[1] = at + hw.frame * FRAMES / 1000 * (board.coin & 8 ? 100 : 250);
			} else {
				board.coin &= (uint8_t) ~8;
			}
		} else {
			midwayHappen(at);
		}
	}
}

static void run(int64_t until) {
	isRunning = true;
	arcZ80Run(&board.cpu, &bus, (until * arcCpuPercent + 99) / 100);
	isRunning = false;
	board.at = paced(board.cpu.clock);
}

// --- The board ---

static void reset(void) {
	board.cpu.irq = 0;
	arcZ80Reset(&board.cpu);
	z80CtcReset(&board.ctc);
	board.turned = 0;
	board.dog = 16;
	midwayReset();
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	z80CtcLoaded(&board.ctc);
	board.early = board.early < 0 || board.early >= hw.unit ? 0 : board.early;
	board.line = board.line > HEIGHT ? HEIGHT : board.line;
	board.gears[0] = board.gears[0] > 4 ? 4 : board.gears[0], board.gears[1] = board.gears[1] > 4 ? 4 : board.gears[1];
	board.second &= 15, board.turned &= 1, board.late &= 1, board.scrollX[1] &= 7, board.scrollY[1] &= 1;
	for (unsigned i = 0; i < (hw.m->family == FIRST ? 32u : 64u); i++) {
		paint(i, board.paints[2 * i] | (unsigned) board.paints[2 * i + 1] << 8);
	}
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	arcTilesFree(&hw.letters);
	arcSamplesFree();
	memset(&hw, 0, sizeof(hw));
}

static bool picturesLoad(void) {
	const struct ArcMemory* const tiles = arcMemory("gfx1");
	const struct ArcMemory* const sprites = arcMemory("gfx2");
	const struct ArcMemory* const letters = arcMemory("gfx3");
	bool const scrolls = hw.m->family == SCROLLS;
	if (!tiles || !sprites || (scrolls && !letters)) {
		return false;
	}
	uint32_t const half = tiles->size / 2 * 8, quarter = sprites->size / 4 * 8;
	struct ArcLayout small = { 8, 8, 4, tiles->size / 32, 128, { half, half + 1, 0, 1 }, { 0 }, { 0 } }, large = { 32, 16, 4, tiles->size / 256, 1024,
		{ half, half + 1, 0, 1 }, { 0 }, { 0 } }, letter = { 8, 8, 2, scrolls ? letters->size / 16 : 0, 128, { 0, 1 }, { 0 }, { 0 } };
	struct ArcLayout sprite = { 32, 32, 4, sprites->size / 512, 1024, { 0, 1, 2, 3 }, { 0 }, { 0 } };
	for (uint32_t i = 0; i < 32; i++) {
		if (i < 8) {
			small.x[i] = letter.x[i] = 2 * i, small.y[i] = letter.y[i] = 16 * i;
		}
		large.x[i] = 2 * i, large.y[i] = i < 16 ? 64 * i : 0;
		sprite.x[i] = (i >> 1 & 3) * quarter + (i >> 3) * 8 + (i & 1) * 4, sprite.y[i] = 32 * i;
	}
	return arcTilesLoad(&hw.tiles, tiles, scrolls ? &large : &small) && arcTilesLoad(&hw.sprites, sprites, &sprite) &&
		(!scrolls || arcTilesLoad(&hw.letters, letters, &letter)) && hw.tiles.count && hw.sprites.count && (!scrolls || hw.letters.count);
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		if (!strcmp(machines[i].init, arcGame.set->init)) {
			hw.m = &machines[i];
		}
	}
	struct ArcMemory* const rom = arcMemory("maincpu");
	if (!hw.m || !rom || rom->size < 0x10000) {
		snprintf(problem, size, "this set isn't one that the board knows");
		return false;
	} else if (!picturesLoad()) {
		snprintf(problem, size, "this set's tiles or sprites are missing");
		unload();
		return false;
	}
	hw.rom = rom->data;
	hw.width = hw.m->family == SCROLLS ? HEIGHT : WIDTH;
	hw.spriteLeft = hw.m->special == SOLARFOX ? 16 : 0, hw.spriteRight = hw.m->special == KICK || hw.m->special == DPOKER ? 16 : 0;
	hw.mirrorX = hw.m->special == SOLARFOX || hw.m->special == CRATER || !strncmp(arcGame.wiredAs->name, "dotron", 6);
	hw.mirrorY = hw.m->special == KICK && strcmp(arcGame.wiredAs->name, "kickc");
	hw.scrolled = hw.m->special == CRATER ? 96 : hw.m->special == TURBOTAG ? 88 : 16;

	// Ports
	bool const isMono = hw.m->family == MONO;
	for (unsigned i = 0; i < 5; i++) {
		char tag[16];
		snprintf(tag, sizeof(tag), "%s%u", isMono ? "MONO.IP" : "ssio:IP", i);
		hw.in[i] = arcPort(tag);
	}
	static const struct { uint8_t special; const char* tags[4]; } others[] = {
		{ KICK, { "DIAL2" } }, { DPOKER, { "P24", "P28", "P2C" } }, { WACKO, { "ssio:IP1.ALT", "ssio:IP2.ALT" } }, { KROOZR, { "DIAL" } },
		{ DEMODERB, { "ssio:IP1.ALT1", "ssio:IP1.ALT2", "ssio:IP2.ALT1", "ssio:IP2.ALT2" } },
		{ DEMODERM, { "MONO.IP1.ALT1", "MONO.IP1.ALT2", "MONO.IP2.ALT1", "MONO.IP2.ALT2" } },
		{ MAXRPM, { "SHIFT", "MONO.IP1.ALT1", "MONO.IP1.ALT2", "MONO.IP1.ALT3" } }, { STARGRDS, { "MONO.IP0.ALT" } },
		{ SPYHUNT, { "ssio:IP2", "ssio:IP2.ALT" } }, { TURBOTAG, { "ssio:IP2", "ssio:IP2.ALT" } },
	};
	for (unsigned i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
		for (unsigned k = 0; k < 4 && others[i].special == hw.m->special; k++) {
			hw.other[k] = others[i].tags[k] ? arcPort(others[i].tags[k]) : NULL;
		}
	}

	// Time: units of which every processor's cycle has a whole number, those of Squawk & Talk's 3.579545 MHz crystal too
	bool const isSlow = hw.m->family == FIRST || hw.m->family == SECOND;
	int64_t const units = isSlow ? 312000000 : hw.m->sounds >> MIDWAY_TALK & 1 ? INT64_C(21477270000000) : hw.m->sounds & (1 << MIDWAY_GOOD | 1 << MIDWAY_DELUXE)
		? 120000000 : 30000000;
	hw.unit = (int32_t) (units / (isSlow ? 2496000 : 5000000));
	hw.frame = units / FRAMES;
	struct MidwayWiring wiring = { .boards = hw.m->sounds, .still = hw.m->still, .units = units, .frame = hw.frame };
	double const loud = hw.m->family >= MONO ? 0.8 : 1.0;
	wiring.gain[MIDWAY_SSIO] = 1.0, wiring.gain[MIDWAY_SQUEAK] = wiring.gain[MIDWAY_DELUXE] = loud, wiring.gain[MIDWAY_GOOD] = 0.75;
	wiring.gain[MIDWAY_TALK] = 1.0;

	// Memory
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut, bus.acknowledge = acknowledge, bus.returned = returned;
	uint16_t ramAt = 0xE000;
	switch (hw.m->family) {
	case FIRST:
		ramAt = 0x7000;
		arcZ80Map(&bus, 0, 0x6FFF, hw.rom, NULL);
		arcZ80Map(&bus, 0x7000, 0x77FF, board.ram, board.ram);
		arcZ80Map(&bus, 0x7800, 0x7FFF, board.ram, board.ram);
		if (hw.m->special == DPOKER) {
			arcZ80Map(&bus, 0x8000, 0x81FF, board.more, board.more);
		}
		arcZ80Map(&bus, 0xF000, 0xF1FF, board.sprites, board.sprites);
		arcZ80Map(&bus, 0xF200, 0xF3FF, board.sprites, board.sprites);
		arcZ80Map(&bus, 0xFC00, 0xFFFF, board.video, board.video);
		break;
	case SECOND:
		ramAt = 0xC000;
		arcZ80Map(&bus, 0, 0xBFFF, hw.rom, NULL);
		for (unsigned at = 0xC000; at < 0xE000; at += 0x800) {
			arcZ80Map(&bus, (uint16_t) at, (uint16_t) (at + 0x7FF), board.ram, board.ram);
		}
		for (unsigned at = 0xE000; at < 0x10000; at += 0x200) {
			if (!(at & 0x800)) {
				arcZ80Map(&bus, (uint16_t) at, (uint16_t) (at + 0x1FF), board.sprites, board.sprites);
			}
		}
		if (hw.m->special != TWOTIGER) {
			for (unsigned at = 0xE800; at < 0x10000; at += 0x1000) {  // (colors are written to the last page of it)
				arcZ80Map(&bus, (uint16_t) at, (uint16_t) (at + 0x7FF), board.video, board.video);
				bus.write[(at + 0x700) >> 8] = NULL;
			}
		}
		break;
	case THIRD:
		arcZ80Map(&bus, 0, 0xDFFF, hw.rom, NULL);
		arcZ80Map(&bus, 0xE000, 0xE7FF, board.ram, board.ram);
		arcZ80Map(&bus, 0xE800, 0xE9FF, board.sprites, board.sprites);
		arcZ80Map(&bus, 0xEA00, 0xEBFF, board.sprites, board.sprites);
		arcZ80Map(&bus, 0xF000, 0xF7FF, board.video, board.video);
		break;
	case MONO:
		arcZ80Map(&bus, 0, 0xDFFF, hw.rom, NULL);
		arcZ80Map(&bus, 0xE000, 0xE7FF, board.ram, board.ram);
		arcZ80Map(&bus, 0xE800, 0xE9FF, board.sprites, board.sprites);
		arcZ80Map(&bus, 0xEA00, 0xEBFF, board.more, board.more);
		arcZ80Map(&bus, 0xF000, 0xF7FF, board.video, board.video);
		arcZ80Map(&bus, 0xF800, 0xFFFF, hw.rom + 0xF800, NULL);
		break;
	default:
		ramAt = 0xF000;
		arcZ80Map(&bus, 0, 0xDFFF, hw.rom, NULL);
		arcZ80Map(&bus, 0xE000, 0xE7FF, board.video, board.video);
		arcZ80Map(&bus, 0xE800, 0xEBFF, board.letters, board.letters);
		arcZ80Map(&bus, 0xEC00, 0xEFFF, board.letters, board.letters);
		arcZ80Map(&bus, 0xF000, 0xF7FF, board.ram, board.ram);
		arcZ80Map(&bus, 0xF800, 0xF9FF, board.sprites, board.sprites);
		if (hw.m->special == TURBOTAG) {
			bus.fetch[0x0B] = hw.rom + 0x0B00, bus.read[0x0B] = NULL;
		}
		break;
	}

	arcOutput.width = hw.width, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES, arcOutput.soundRate = SAMPLES * FRAMES;
	arcOutput.aspect = 4.0 / 3.0;
	unsigned const videos = hw.m->family == FIRST ? 0x400 : 0x800;
	arcWork = (struct ArcWork) { board.ram, sizeof(board.ram), ramAt };
	arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), ramAt };
	arcWatched[1] = (struct ArcWork) { board.video, videos, hw.m->family == FIRST ? 0xFC00 : hw.m->family == SECOND ? 0xE800 : hw.m->family == SCROLLS ? 0xE000 : 0xF000 };
	arcWatched[2] = (struct ArcWork) { board.sprites, sizeof(board.sprites), hw.m->family == FIRST ? 0xF000 : hw.m->family == SECOND ? 0xE000
		: hw.m->family == SCROLLS ? 0xF800 : 0xE800 };
	arcKept.data = board.ram, arcKept.size = sizeof(board.ram);
	memset(board.ram, isMono || hw.m->family == SCROLLS ? 0 : 0xFF, sizeof(board.ram));
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&recorded);
	if (hw.m->special == JOURNEY || hw.m->special == TWOTIGER) {
		static const char* const journeys[] = { "sepways", NULL };
		static const char* const tigers[] = { "left", "right", NULL };
		arcSamplesLoad(hw.m->special == JOURNEY ? "journey" : "twotiger", hw.m->special == JOURNEY ? journeys : tigers, problem, size);
	}
	if (!midwayLoad(&wiring, problem, size)) {
		unload();
		return false;
	}
	return true;
}

static void power(void) {
	static uint8_t before[sizeof(board.ram)];
	memcpy(before, board.ram, sizeof(before));
	memset(&board, 0, sizeof(board));
	memcpy(board.ram, before, sizeof(before));
	board.converts = board.coins[0] = board.coins[1] = NEVER;
	board.coinBefore = 1;
	arcZ80Power(&board.cpu);
	z80CtcPower(&board.ctc);
	arcSamplesPower(&board.samples);
	board.samples.channel[0].side = hw.m->special == TWOTIGER ? 1 : 0, board.samples.channel[1].side = 2;
	arcStreamSet(&recorded, arcOutput.soundRate, arcOutput.soundRate, 0.25);
	midwayPower();
	reset();
	for (unsigned i = 0; i < sizeof(hw.colors) / sizeof(hw.colors[0]); i++) {
		hw.colors[i] = 0;
	}
	if (hw.m->family == SCROLLS) {                       // the letters', which are fixed
		hw.colors[65] = 0x00FF00, hw.colors[66] = 0x0000FF, hw.colors[67] = 0xFFFFFF;
	}
	board.late = arcMameLike;                            // (MAME's screens start at a blank that nobody is told of)
}

static void frame(void) {
	if (!board.late && !--board.dog) {
		reset();
	}
	if (hw.m->special == DPOKER) {                       // a coin falls through when the switch is let go
		uint8_t const now = in(0) & 1;
		if (now && !board.coinBefore) {
			board.coin |= 2;
			board.coins[0] = hw.frame * FRAMES / 10;
		}
		board.coinBefore = now;
	}
	board.line = board.late ? HEIGHT : 0;
	hw.turns = (struct Turns) { .cpus = { { run, &board.at, hw.unit, NULL, (int32_t) board.early } }, .longest = hw.frame, .fine = hw.frame * FRAMES / 2000000,
		.fineUntil = &midwayFineUntil, .next = next, .happen = happen };
	hw.turns.count = 1 + midwayCpus(&hw.turns.cpus[1]);
	turnsRun(&hw.turns, 0, hw.frame);
	show();

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	midwayMix(sums, SAMPLES);
	arcSamplesTo(&board.samples, SAMPLES, (unsigned) (SAMPLES * FRAMES), &recorded);
	arcStreamMix(&recorded, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);

	int64_t const whole = hw.frame + board.early, cycles = whole / hw.unit;
	board.early = whole % hw.unit;
	arcZ80Frame(&board.cpu, cycles * arcCpuPercent / 100);
	board.at = paced(board.cpu.clock);
	z80CtcFrame(&board.ctc, cycles);
	board.converts -= board.converts == NEVER ? 0 : hw.frame;
	board.coins[0] -= board.coins[0] == NEVER ? 0 : hw.frame;
	board.coins[1] -= board.coins[1] == NEVER ? 0 : hw.frame;
	midwayFrame();
	board.frames++;
	board.late = 0;
}

static void mode(void) {
}

const struct ArcBoard mcrBoard = { "Midway's MCR boards", load, unload, power, frame, mode };
