/* Copyright (c) Aaron Giles, Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's bally/mcr68.cpp and bally/zwackery.cpp (BSD-3-Clause). */

// Midway's boards of 1984 to 1990 with a 68000 in the place of their MCR boards' Z80: one map of 32 x 30 tiles and sprites of 32 x 32 dots, on a picture
// of 512 x 480 of which thirty are shown a second, and a 6840 that counts its lines. The first of them has 4,096 colors, and tiles of two colors that a ROM
// chooses anew for each four by four dots, some of them before the sprites. Sound comes from boards of its own (midwaysound.h, williamssound.h).

#include "mcr68.h"
#include "midwaysound.h"
#include "turns.h"
#include "williamssound.h"
#include "../adc0844.h"
#include "../pia.h"
#include "../ptm6840.h"
#include "../tiles.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { WIDTH = 512, HEIGHT = 480, FRAMES = 30, SAMPLES = 48000 / FRAMES, COLUMNS = 32, TIMER_CYCLES = 10 };
#define NEVER INT64_MAX

enum Kind { MCR68, PIGSKIN, TRISPORT, ZWACKERY };                // where everything lies
enum Control { XENOPHOBE, SPYHUNT, BLASTED, ARCHRIVL, NONE };    // what the port for the sound does
static const struct Machine {
	const char* name;
	uint8_t kind, control, sounds, music;
	uint8_t clip;                                                // dots at each side where no sprite is seen
	int8_t left;                                                 // what is added to where they are
	uint16_t lead;                                               // how many of the timer's clocks before a frame's end the first interrupt comes
	uint16_t dog;                                                // blanks until the watchdog bites
} machines[] = {
	{ "xenophob", MCR68, XENOPHOBE, 1 << MIDWAY_GOOD, 0, 0, -4, 272, 8 }, { "blasted", MCR68, BLASTED, 1 << MIDWAY_GOOD, 0, 0, 0, 272, 8 },
	{ "intlaser", MCR68, BLASTED, 1 << MIDWAY_GOOD, 0, 0, 0, 272, 800 },
	{ "spyhunt2", MCR68, SPYHUNT, 1 << MIDWAY_GOOD | 1 << MIDWAY_SQUEAK, 0, 0, -6, 272, 8 },
	{ "archrivl", MCR68, ARCHRIVL, 0, WILLIAMS_MUSIC_B, 16, 0, 272, 8 }, { "archrivlb", MCR68, ARCHRIVL, 0, WILLIAMS_MUSIC_B, 16, 0, 272, 8 },
	{ "pigskin", PIGSKIN, ARCHRIVL, 0, WILLIAMS_MUSIC_C, 16, 0, 115, 8 }, { "trisport", TRISPORT, ARCHRIVL, 0, WILLIAMS_MUSIC_C, 0, 0, 115, 8 },
	{ "zwackery", ZWACKERY, NONE, 1 << MIDWAY_DELUXE, 0, 0, 0, 0, 0 },
};

enum Area { NOTHING, WORK, PICTURE, OBJECTS, PAINTS, TIMER, WATCHDOG, CONTROL, INPUTS, OTHERS, SWITCHES, GUARD };
static const uint8_t areas[3][32] = {                            // of each 64 KiB
	[MCR68] = { [7] = PICTURE, [9] = PAINTS, [10] = TIMER, [11] = WATCHDOG, [12] = CONTROL, [13] = INPUTS, [14] = OTHERS, [15] = SWITCHES },
	[PIGSKIN] = { [8] = OTHERS, [10] = SWITCHES, [12] = PAINTS, [14] = WATCHDOG, [18] = GUARD, [22] = OBJECTS, [24] = TIMER, [26] = CONTROL, [30] = INPUTS },
	[TRISPORT] = { [8] = OTHERS, [10] = SWITCHES, [18] = PAINTS, [20] = OBJECTS, [24] = TIMER, [26] = CONTROL, [28] = WATCHDOG, [30] = INPUTS },
};

static struct {
	struct Arc68k cpu;
	struct Ptm6840 timer;
	struct Adc0844 adc;
	struct Pia pia[3];
	int64_t at;                         // the processor's clock, as if it ran at its own pace
	int64_t early;                      // how far its first cycle lies before the frame's start, in units
	int64_t rings, stops;               // when the first interrupt comes, and goes
	uint32_t line;                      // the next one
	uint16_t ram[0x2000], picture[0x800], more[0x800], objects[0x800], paints[0x1000];
	uint16_t control, dog;
	uint8_t guard[5];
	uint8_t ringing, kick;              // the first interrupt's line; zwackery's to the watchdog, as it was last
	uint8_t late;
} board;

static struct {
	const struct Machine* m;
	struct Turns turns;
	int64_t units, frame;               // to a second and to a frame
	int32_t unit;                       // to a cycle of the processor
	const uint32_t *in[3], *analog[4], *wheel, *other[4];
	uint32_t colors[0x1000];
	struct ArcTiles tiles, sprites;
	uint8_t* painted;                   // zwackery's tiles with their colors
	bool fewTiles;                      // a tile's last bit doesn't name it, but puts it before the sprites
} hw;
static struct Arc68kBus bus;
static uint16_t dots[HEIGHT][WIDTH];
static uint8_t marks[HEIGHT][WIDTH];
static bool isRunning;

// --- Time ---

static int64_t paced(int64_t clock) {
	return arcCpuPercent == 100 ? clock : (clock * 100 + arcCpuPercent - 1) / arcCpuPercent;
}

static int64_t eventAt;
static int64_t unitsNow(void) {
	if (!isRunning) {
		return eventAt;
	}
	int64_t const now = paced(arc68kNow()) * hw.unit - board.early;
	return now > 0 ? now : 0;
}

static int64_t clockUnits(void) {        // to a clock of the timer's
	return (int64_t) TIMER_CYCLES * hw.unit;
}

static void stop(void) {                 // what comes next may have changed
	if (isRunning) {
		arc68kStop();
	}
}

// --- What asks for an interrupt ---

static void asksLook(void) {
	int level = 0;
	if (hw.m->kind == ZWACKERY) {
		level = board.timer.asks ? 6 : piaAsks(&board.pia[0], 0) || piaAsks(&board.pia[0], 1) ? 5 : 0;
	} else {
		level = board.timer.asks ? 2 : board.ringing;
	}
	arc68kIrq(&board.cpu, level);
}

static void timerTo(int64_t now) {
	ptm6840To(&board.timer, clockUnits(), now);
}

static uint8_t timerRead(unsigned at) {
	int64_t const now = unitsNow();
	timerTo(now);
	uint8_t const data = ptm6840Read(&board.timer, at, clockUnits(), now);
	asksLook();
	return data;
}

static void timerWrite(unsigned at, uint8_t data) {
	int64_t const now = unitsNow();
	timerTo(now);
	ptm6840Write(&board.timer, at, data, clockUnits(), now);
	asksLook();
	stop();
}

static void pulse(unsigned which, int64_t now) {
	ptm6840Clock(&board.timer, which, false, clockUnits(), now);
	ptm6840Clock(&board.timer, which, true, clockUnits(), now);
}

// --- Ports ---

static uint16_t in(unsigned n) {
	return hw.in[n] ? (uint16_t) *hw.in[n] : 0xFFFF;
}

static unsigned way(unsigned n) {        // a stick that tells 49 places apart: seven each way
	static const uint8_t codes[8] = { 7, 3, 1, 0, 12, 14, 15, 15 };
	return hw.other[n] ? codes[*hw.other[n] >> 4 & 7] : 0;
}

static uint16_t inputsRead(void) {
	uint16_t data = in(0);
	if (hw.m->control == SPYHUNT) {
		data = (uint16_t) (data | (midwayStatus(MIDWAY_GOOD) & 1) << 5 | adc0844Read(&board.adc) << 8);
	}
	return data;
}

static uint16_t othersRead(void) {
	switch (hw.m->control == SPYHUNT ? 0 : hw.m->kind + 1) {
	case 0: return (uint16_t) (in(1) | (midwayStatus(MIDWAY_SQUEAK) & 1) << 7);
	case MCR68 + 1:
		return hw.other[0] ? (uint16_t) (way(3) << 12 | way(2) << 8 | way(1) << 4 | way(0)) : in(1);
	case PIGSKIN + 1: return (uint16_t) (in(1) | way(0) << 12 | way(1) << 8);
	default:                             // a ball
		return (uint16_t) (in(1) | (hw.other[0] ? (*hw.other[0] & 0x3C) << 6 : 0) | (hw.other[1] ? (*hw.other[1] & 0x3C) << 10 : 0));
	}
}

static uint16_t switchesRead(void) {
	return hw.m->kind == PIGSKIN ? (uint16_t) (in(2) | way(2) << 12 | way(3) << 8) : in(2);
}

static void controlWrite(uint16_t data, uint16_t mask) {
	uint16_t const c = board.control = (uint16_t) ((board.control & ~mask) | (data & mask));
	int64_t const now = unitsNow();
	switch (hw.m->control) {
	case XENOPHOBE: midwayWrite(MIDWAY_GOOD, 0, (uint8_t) ((c & 15) << 1 | (c >> 4 & 1)), now); break;
	case BLASTED: midwayWrite(MIDWAY_GOOD, 0, c >> 8 & 31, now); break;
	case SPYHUNT:
		midwayWrite(MIDWAY_SQUEAK, 0, c >> 8 & 31, now);
		midwayHold(MIDWAY_GOOD, !(c & 0x2000), now);
		midwayWrite(MIDWAY_GOOD, 0, c >> 8 & 31, now);
		adc0844Start(&board.adc, c >> 3 & 15, now, hw.units / 1000000 * ADC0844_MICROSECONDS);
		break;
	default: williamsWrite(c & 0x7FF, now); break;
	}
	stop();
}

static void guardWrite(uint8_t data) {
	memmove(board.guard, board.guard + 1, 4);
	board.guard[4] = data;
}

static uint8_t guardRead(void) {         // a chip that answers some orders
	const uint8_t* const g = board.guard;
	return g[4] == 0xC7 && g[3] == 0x7B && g[2] != 0x36 ? 7 : 0;
}

// --- Memory ---

static uint32_t threes(unsigned bits) {
	return bits << 5 | bits << 2 | bits >> 1;
}

static uint32_t fives(unsigned bits) {
	return bits << 3 | bits >> 2;
}

static void paint(unsigned n, uint16_t data) {
	board.paints[n] = data;
	if (hw.m->kind == ZWACKERY) {
		hw.colors[n] = fives(~data >> 10 & 31) << 16 | fives(~data & 31) << 8 | fives(~data >> 5 & 31);
	} else {
		hw.colors[n] = threes(data >> 6 & 7) << 16 | threes(data & 7) << 8 | threes(data >> 3 & 7);
	}
}

static uint16_t merged(uint16_t old, uint16_t data, uint16_t mask) {
	return (uint16_t) ((old & ~mask) | (data & mask));
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	unsigned const at = address & 0xFFFF;
	switch (areas[hw.m->kind][address >> 16 & 31]) {
	case OBJECTS: return at < 0x800 ? board.objects[at / 2] : 0xFFFF;
	case TIMER:
		if (at >= 16) {
			return 0xFFFF;
		}
		return hw.m->kind == MCR68 ? 0xFF00 | timerRead(at / 2) : mask & 0xFF00 ? (uint16_t) (timerRead(at / 2) << 8 | 0xFF) : 0xFFFF;
	case INPUTS: return inputsRead();
	case OTHERS: return othersRead();
	case SWITCHES: return switchesRead();
	case GUARD: return at < 2 ? guardRead() : 0xFFFF;
	default: return 0xFFFF;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	unsigned const at = address & 0xFFFF;
	switch (areas[hw.m->kind][address >> 16 & 31]) {
	case OBJECTS:
		if (at < 0x800) {
			board.objects[at / 2] = merged(board.objects[at / 2], data, mask);
		}
		break;
	case PAINTS:
		if (at < 0x80) {
			paint(at / 2, merged(board.paints[at / 2], data, mask));
		}
		break;
	case TIMER:
		if (at < 16 && hw.m->kind == MCR68) {
			timerWrite(at / 2, (uint8_t) data);
		} else if (at < 16 && mask & 0xFF00) {
			timerWrite(at / 2, (uint8_t) (data >> 8));
		}
		break;
	case WATCHDOG: board.dog = hw.m->dog; break;
	case CONTROL: controlWrite(data, mask); break;
	case GUARD:
		if (at < 2 && mask & 0xFF) {
			guardWrite((uint8_t) data);
		}
		break;
	default: break;
	}
}

// --- zwackery's memory and ports ---

static uint8_t firstIn(unsigned port) {
	return port ? (uint8_t) in(0) : 0xFF;
}

static void firstOut(unsigned port, uint8_t data, uint8_t driven) {
	(void) driven;
	if (!port) {
		if (data & 0x80 && !board.kick) {
			board.dog = 3 * FRAMES + 1;
		}
		board.kick = data >> 7;
	}
}

static uint8_t secondIn(unsigned port) {
	return port ? (uint8_t) ((hw.other[0] ? *hw.other[0] : 0xFF) | (hw.wheel ? *hw.wheel >> 2 & 0x3E : 0)) : (uint8_t) in(1);
}

static void secondOut(unsigned port, uint8_t data, uint8_t driven) {
	(void) driven;
	if (!port) {
		midwayWrite(MIDWAY_DELUXE, 0, data >> 4, unitsNow());
		stop();
	}
}

static void secondLine(unsigned port, bool high) {
	if (!port) {
		midwayAsk(MIDWAY_DELUXE, high, unitsNow());
		stop();
	}
}

static uint8_t thirdIn(unsigned port) {
	return port ? (uint8_t) in(2) : hw.other[1] ? (uint8_t) *hw.other[1] : 0xFF;
}
static const struct PiaBus firstBus = { firstIn, firstOut, NULL, asksLook, false };
static const struct PiaBus secondBus = { secondIn, secondOut, secondLine, NULL, false };
static const struct PiaBus thirdBus = { thirdIn, NULL, NULL, NULL, false };

static uint16_t deepRead(uint32_t address, uint16_t mask) {
	unsigned const at = address >> 1 & 3;
	switch (address >> 12) {
	case 0x100:
		if ((address & 0xFFF) < 16 && mask & 0xFF00) {
			uint8_t const data = timerRead(address >> 1 & 7);
			arc68kWait(14);
			return (uint16_t) (data << 8 | 0xFF);
		}
		return 0xFFFF;
	case 0x104: return (address & 0xFFF) < 8 && mask & 0xFF00 ? (uint16_t) (piaRead(&board.pia[0], &firstBus, at) << 8 | 0xFF) : 0xFFFF;
	case 0x108: return (address & 0xFFF) < 8 && mask & 0xFF ? 0xFF00 | piaRead(&board.pia[1], &secondBus, at) : 0xFFFF;
	case 0x10C: return (address & 0xFFF) < 8 && mask & 0xFF ? 0xFF00 | piaRead(&board.pia[2], &thirdBus, at) : 0xFFFF;
	case 0xC00: return 0xFF00 | board.objects[address >> 1 & 0x7FF];
	default: return 0xFFFF;
	}
}

static void deepWrite(uint32_t address, uint16_t data, uint16_t mask) {
	unsigned const at = address >> 1 & 3, low = address & 0xFFF;
	switch (address >> 12) {
	case 0x100:
		if (low < 16 && mask & 0xFF00) {
			timerWrite(low >> 1, (uint8_t) (data >> 8));
		}
		break;
	case 0x104:
		if (low < 8 && mask & 0xFF00) {
			piaWrite(&board.pia[0], &firstBus, at, (uint8_t) (data >> 8));
		}
		break;
	case 0x108: case 0x10C:
		if (low < 8 && mask & 0xFF) {
			bool const isThird = address >> 12 == 0x10C;
			piaWrite(&board.pia[isThird ? 2 : 1], isThird ? &thirdBus : &secondBus, at, (uint8_t) data);
		}
		break;
	case 0x802: case 0x803: {
		unsigned const n = address >> 1 & 0xFFF;
		paint(n, merged(board.paints[n], data, mask));
		break;
	}
	case 0xC00:
		if (mask & 0xFF) {
			board.objects[low / 2] = data & 0xFF;
		}
		break;
	default: break;
	}
}

// --- The picture ---

static void tilesDraw(bool isBefore) {   // all, or those before the sprites
	for (unsigned n = 0; n < COLUMNS * (HEIGHT / 16); n++) {
		unsigned const data = (board.picture[2 * n] & 0xFF) | (board.picture[2 * n + 1] & 0xFF) << 8;
		if (isBefore && !(hw.fewTiles && data & 0x8000)) {
			continue;
		}
		const uint8_t* const from = hw.tiles.dots + (size_t) (((data & 0x3FF) | (data >> 4 & 0xC00)) % hw.tiles.count) * 64;
		unsigned const across = data & 0x400 ? 15 : 0, down = data & 0x800 ? 15 : 0, color = (~data >> 12 & 3) << 4;
		for (unsigned y = 0; y < 16; y++) {
			uint16_t* const to = &dots[n / COLUMNS * 16 + y][n % COLUMNS * 16];
			for (unsigned x = 0; x < 16; x++) {
				unsigned const dot = from[((y ^ down) >> 1) * 8 + ((x ^ across) >> 1)];
				to[x] = dot || !isBefore ? (uint16_t) (color | dot) : to[x];
			}
		}
	}
}

static void paintedDraw(bool isBefore) { // zwackery's
	for (unsigned n = 0; n < COLUMNS * (HEIGHT / 16); n++) {
		unsigned const data = board.picture[n], color = data >> 13 << 8;
		if (isBefore && !color) {
			continue;
		}
		const uint8_t* const from = hw.painted + (data & 0x3FF) * 256;
		unsigned const across = data & 0x800 ? 15 : 0, down = data & 0x1000 ? 15 : 0;
		for (unsigned y = 0; y < 16; y++) {
			uint16_t* const to = &dots[n / COLUMNS * 16 + y][n % COLUMNS * 16];
			for (unsigned x = 0; x < 16; x++) {
				unsigned const dot = from[(y ^ down) * 16 + (x ^ across)];
				to[x] = dot & 0x80 || !isBefore ? (uint16_t) (color | dot) : to[x];
			}
		}
	}
}

static void spritesDraw(unsigned priority) {  // the first in the list are the last to be seen, and one of their colors hides them
	bool const isDeep = hw.m->kind == ZWACKERY;
	int const count = hw.m->kind == MCR68 ? 0x800 : 0x400, first = hw.m->clip, last = WIDTH - hw.m->clip;
	memset(marks, 0, sizeof(marks));
	for (int i = (isDeep ? 0x800 : count) - 4; i >= 0; i -= 4) {
		const uint16_t* const s = &board.objects[i];
		unsigned const flags = s[1] & 0xFF, code = (s[2] & 0xFF) | (isDeep ? 0 : (flags & 8) << 5 | (flags & 0xC0) << 3);
		if (!code) {
			continue;
		}
		unsigned color, across = 0, down = 0;
		int x, y = (241 - (s[0] & 0xFF)) * 2;
		if (isDeep) {
			color = (~flags >> 2 & 15) | (flags & 2) << 3;
			if ((color == 7) != priority) {
				continue;
			}
			color = 0x800 | color << 4;
			across = flags & 0x40 ? 0 : 31, down = flags & 0x80 ? 31 : 0;
			x = (231 - (s[3] & 0xFF)) * 2;
			x += x <= -32 ? 512 : 0;
		} else {
			if ((flags >> 2 & 1) != priority) {
				continue;
			}
			color = (~flags & 3) << 4;
			across = flags & 0x10 ? 31 : 0, down = flags & 0x20 ? 31 : 0;
			x = (s[3] & 0xFF) * 2 + hw.m->left;
			x -= x > 0x1F0 ? 0x200 : 0;
		}
		const uint8_t* const from = hw.sprites.dots + (size_t) (code % hw.sprites.count) * 1024;
		for (int k = y < 0 ? -y : 0; k < 32 && y + k < HEIGHT; k++) {
			for (int j = x < first ? first - x : 0; j < 32 && x + j < last; j++) {
				unsigned const dot = from[((unsigned) k ^ down) * 32 + ((unsigned) j ^ across)];
				if (dot && !marks[y + k][x + j]) {
					marks[y + k][x + j] = 1;
					if (dot & 7) {
						dots[y + k][x + j] = (uint16_t) (color | dot);
					}
				}
			}
		}
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	void (*const draw)(bool) = hw.m->kind == ZWACKERY ? paintedDraw : tilesDraw;
	draw(false);
	spritesDraw(0);
	draw(true);
	spritesDraw(1);
	for (unsigned y = 0; y < HEIGHT; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			arcPicture[y * WIDTH + x] = hw.colors[dots[y][x]];
		}
	}
}

// --- Turns ---

static int64_t lineAt(void) {
	return board.line < HEIGHT ? board.line * (hw.frame / HEIGHT) : NEVER;
}

static int64_t next(void) {
	int64_t const times[] = { lineAt(), ptm6840Next(&board.timer), board.adc.done, board.rings, board.stops, hw.m->sounds ? midwayNext() : williamsNext() };
	int64_t first = times[0];
	for (unsigned i = 1; i < sizeof(times) / sizeof(times[0]); i++) {
		first = times[i] < first ? times[i] : first;
	}
	return first;
}

static void lineStart(int64_t now) {
	timerTo(now);
	if (!board.line) {
		pulse(0, now);
		board.rings = hw.m->kind == ZWACKERY ? NEVER : now + hw.frame - hw.m->lead * clockUnits();
	} else if (hw.m->kind == ZWACKERY && (board.line == 474 || board.line == 475)) {
		piaFirst(&board.pia[0], &firstBus, 0, board.line == 474);
	}
	pulse(2, now);
	board.line++;
}

static void happen(int64_t now) {
	for (int64_t at = next(); at <= now; at = next()) {
		eventAt = at;
		if (lineAt() <= at) {
			lineStart(at);
		} else if (ptm6840Next(&board.timer) <= at) {
			timerTo(at);
		} else if (board.adc.done <= at) {
			uint8_t levels[4];
			for (unsigned i = 0; i < 4; i++) {
				levels[i] = hw.analog[i] ? (uint8_t) *hw.analog[i] : 0xFF;
			}
			adc0844Done(&board.adc, levels, 4);
		} else if (board.rings <= at) {
			board.ringing = 1, board.rings = NEVER, board.stops = at + hw.frame / HEIGHT;
		} else if (board.stops <= at) {
			board.ringing = 0, board.stops = NEVER;
		} else if (hw.m->sounds) {
			midwayHappen(at);
		} else {
			williamsHappen(at);
		}
		asksLook();
	}
}

static void run(int64_t until) {
	isRunning = true;
	arc68kRun(&board.cpu, &bus, (until * arcCpuPercent + 99) / 100);
	isRunning = false;
	board.at = paced(board.cpu.clock);
}

// --- The board ---

static void reset(void) {
	arc68kReset(&board.cpu, &bus);
	ptm6840Reset(&board.timer);
	board.rings = board.stops = NEVER, board.ringing = 0;
	board.dog = hw.m->dog;
	board.line = HEIGHT;                                 // (its lines are counted from the next one's start)
	if (hw.m->kind == ZWACKERY) {
		piaReset(&board.pia[0], &firstBus);
		piaReset(&board.pia[1], &secondBus);
		piaReset(&board.pia[2], &thirdBus);
	}
	if (hw.m->sounds) {
		midwayReset();
	} else {
		williamsReset();
	}
	asksLook();
}

static void stateLoaded(void) {
	arc68kLoaded(&board.cpu);
	ptm6840Loaded(&board.timer);
	for (unsigned i = 0; i < 3; i++) {
		piaLoaded(&board.pia[i]);
	}
	board.early = board.early < 0 || board.early >= hw.unit ? 0 : board.early;
	board.line = board.line > HEIGHT ? HEIGHT : board.line;
	board.rings = board.rings < 0 ? NEVER : board.rings, board.stops = board.stops < 0 ? NEVER : board.stops;
	board.adc.done = board.adc.done < 0 ? NEVER : board.adc.done;
	board.ringing &= 1, board.kick &= 1, board.late &= 1;
	board.at = paced(board.cpu.clock);
	for (unsigned i = 0; i < (hw.m->kind == ZWACKERY ? 0x1000u : 64u); i++) {
		paint(i, board.paints[i]);
	}
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	free(hw.painted);
	memset(&hw, 0, sizeof(hw));
}

static bool paintedLoad(const struct ArcMemory* tiles, const struct ArcMemory* choice) {
	if (!tiles || tiles->size < 0x8000 || !choice || choice->size < 0x8000 || !(hw.painted = malloc(1024 * 256))) {
		return false;
	}
	for (unsigned at = 0; at < 1024 * 256; at++) {
		unsigned const code = at >> 8, y = at >> 4 & 15, x = at & 15;
		unsigned const bit = code * 128 + (y >> 2) * 32 + (y & 2 ? 0 : 4) + (x >> 2) * 8 + (3 - (x & 3));
		bool const isSet = tiles->data[(y & 1 ? 0x4000 : 0) + bit / 8] & 0x80 >> (bit & 7);
		hw.painted[at] = choice->data[code * 32 + ((y & 12) | x >> 2) * 2 + isSet];
	}
	return true;
}

static bool picturesLoad(void) {
	bool const isDeep = hw.m->kind == ZWACKERY;
	const struct ArcMemory* const tiles = arcMemory("gfx1");
	const struct ArcMemory* const sprites = arcMemory(isDeep ? "sprites" : "gfx2");
	if (!tiles || !sprites) {
		return false;
	}
	uint32_t const half = tiles->size / 2 * 8, quarter = sprites->size / 4 * 8;
	struct ArcLayout tile = { 8, 8, 4, tiles->size / 32, 128, { half, half + 1, 0, 1 }, { 0 }, { 0 } };
	struct ArcLayout sprite = { 32, 32, 4, sprites->size / 512, 1024, { 0, 1, 2, 3 }, { 0 }, { 0 } };
	for (uint32_t i = 0; i < 32; i++) {
		if (i < 8) {
			tile.x[i] = 2 * i, tile.y[i] = 16 * i;
		}
		sprite.x[i] = (i >> 1 & 3) * quarter + (i >> 3) * 8 + (i & 1) * 4, sprite.y[i] = 32 * i;
	}
	return arcTilesLoad(&hw.sprites, sprites, &sprite) && hw.sprites.count &&
		(isDeep ? paintedLoad(tiles, arcMemory("bg_color")) : arcTilesLoad(&hw.tiles, tiles, &tile) && hw.tiles.count);
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	const char* const machine = strcmp(arcGame.set->machine, "zwackery") ? arcGame.set->init : "zwackery";
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		if (!strcmp(machines[i].name, machine)) {
			hw.m = &machines[i];
		}
	}
	struct ArcMemory* const rom = arcMemory("maincpu");
	if (!hw.m || !rom || rom->size < 0x40000) {
		snprintf(problem, size, "this set isn't one that the board knows");
		return false;
	} else if (!picturesLoad()) {
		snprintf(problem, size, "this set's tiles or sprites are missing");
		unload();
		return false;
	}
	bool const isDeep = hw.m->kind == ZWACKERY;
	hw.fewTiles = !isDeep && hw.tiles.count < 0x1000;
	arcWordsToHost(rom->data, rom->size);

	static const char* const inputs[3] = { "IN0", "IN1", "DSW" };
	static const char* const others[4][4] = { { "49WAYX1", "49WAYY1", "49WAYX2", "49WAYY2" }, { "49WAYX1", "49WAYY1", "49WAYX2", "49WAYY2" },
		{ "AN1", "AN2" }, { "IN2", "IN3" } };
	static const char* const analog[4] = { "AN1", "AN2", "AN3", "AN4" };
	for (unsigned i = 0; i < 3; i++) {
		hw.in[i] = arcPort(inputs[i]);
	}
	for (unsigned i = 0; i < 4; i++) {
		hw.other[i] = others[hw.m->kind][i] ? arcPort(others[hw.m->kind][i]) : NULL;
		hw.analog[i] = hw.m->control == SPYHUNT ? arcPort(analog[i]) : NULL;
	}
	hw.wheel = isDeep ? arcPort("IN5") : NULL;

	// Time: units of which every processor's cycle, the timer's clock and a line have a whole number
	hw.units = isDeep ? INT64_C(459144000000) : INT64_C(308952000000);
	hw.unit = (int32_t) (hw.units / (isDeep ? 7652400 : 7723800));
	hw.frame = hw.units / FRAMES;

	memset(&bus, 0, sizeof(bus));
	if (isDeep) {
		bus.readOther = deepRead, bus.writeOther = deepWrite;
		arc68kMap(&bus, 0x000000, 0x037FFF, rom->data, NULL);
		arc68kMap(&bus, 0x080000, 0x080FFF, board.ram, board.ram);
		arc68kMap(&bus, 0x084000, 0x084FFF, board.more, board.more);
		arc68kMap(&bus, 0x800000, 0x800FFF, board.picture, board.picture);
		arc68kMap(&bus, 0x802000, 0x803FFF, board.paints, NULL);
	} else {
		static const uint32_t ram[] = { 0x060000, 0x140000, 0x100000 }, picture[] = { 0x070000, 0x100000, 0x160000 };
		bus.readOther = readOther, bus.writeOther = writeOther;
		for (uint32_t at = 0; at < 0x1000000; at += 0x200000) {
			arc68kMap(&bus, at, at + 0x3FFFF, rom->data, NULL);
			arc68kMap(&bus, at + ram[hw.m->kind], at + ram[hw.m->kind] + 0x3FFF, board.ram, board.ram);
			arc68kMap(&bus, at + picture[hw.m->kind], at + picture[hw.m->kind] + 0xFFF, board.picture, board.picture);
			if (hw.m->kind == MCR68) {
				arc68kMap(&bus, at + 0x071000, at + 0x071FFF, board.more, board.more);
				arc68kMap(&bus, at + 0x080000, at + 0x080FFF, board.objects, board.objects);
			}
		}
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES, arcOutput.soundRate = SAMPLES * FRAMES;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { ARC_BIG(board.ram), isDeep ? 0x1000 : 0x4000, isDeep ? 0x80000 : hw.m->kind == MCR68 ? 0x60000 : hw.m->kind == PIGSKIN ? 0x140000 : 0x100000 };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), arcWork.address };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.picture, sizeof(board.picture), 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.more, sizeof(board.more), 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.objects, 0x800, 0 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.paints, 0x80, 0 };
	if (hw.m->kind == TRISPORT) {
		arcKept.data = (uint8_t*) board.ram, arcKept.size = sizeof(board.ram);
	}
	arcStatePart(&board, sizeof(board), stateLoaded);
	struct MidwayWiring sounds = { .boards = hw.m->sounds, .units = hw.units, .frame = hw.frame };
	double const loud = hw.m->control == SPYHUNT ? 0.5 : 1.0;
	sounds.gain[MIDWAY_GOOD] = sounds.gain[MIDWAY_SQUEAK] = sounds.gain[MIDWAY_DELUXE] = loud;
	struct WilliamsWiring const music = { .kind = (enum WilliamsBoard) hw.m->music, .tag = "bg", .units = hw.units, .gain = 1.0 };
	if (!(hw.m->sounds ? midwayLoad(&sounds, problem, size) : williamsLoad(&music, problem, size))) {
		unload();
		return false;
	}
	return true;
}

static void power(void) {
	static uint16_t kept[sizeof(board.ram) / 2];
	memcpy(kept, board.ram, sizeof(kept));
	memset(&board, 0, sizeof(board));
	if (hw.m->kind == TRISPORT) {
		memcpy(board.ram, kept, sizeof(kept));
	}
	for (unsigned i = 0; i < sizeof(hw.colors) / sizeof(hw.colors[0]); i++) {
		paint(i, hw.m->kind == ZWACKERY ? 0x7FFF : 0);   // black
	}
	isRunning = false, eventAt = 0;
	adc0844Power(&board.adc);
	for (unsigned i = 0; i < 3; i++) {
		piaPower(&board.pia[i]);
	}
	arc68kPower(&board.cpu, &bus);
	if (hw.m->sounds) {
		midwayPower();
	} else {
		williamsPower();
	}
	reset();
	board.late = 1;
}

static void frame(void) {
	board.line = 0;
	eventAt = 0;
	if (board.late || (board.dog && !--board.dog)) {     // (MAME's screens start at a blank that nobody is told of)
		if (!board.late) {
			reset();
		}
		board.line = arcMameLike || !board.late ? HEIGHT : 0;
	}
	hw.turns = (struct Turns) { .cpus = { { run, &board.at, hw.unit, NULL, (int32_t) board.early } }, .longest = hw.frame / 2,
		.fine = hw.m->control == SPYHUNT ? hw.units / 2000000 : 4 * hw.unit, .fineUntil = hw.m->sounds ? &midwayFineUntil : NULL, .next = next, .happen = happen };
	hw.turns.count = 1 + (hw.m->sounds ? midwayCpus(&hw.turns.cpus[1]) : williamsCpus(&hw.turns.cpus[1]));
	turnsRun(&hw.turns, 0, hw.frame);
	show();

	static int32_t sums[2 * SAMPLES];
	memset(sums, 0, sizeof(sums));
	if (hw.m->sounds) {
		midwayMix(sums, SAMPLES);
	} else {
		williamsMix(hw.frame, sums, SAMPLES);
	}
	arcSoundFinish(sums, SAMPLES);

	int64_t const whole = hw.frame + board.early, cycles = whole / hw.unit;
	board.early = whole % hw.unit;
	arc68kFrame(&board.cpu, cycles * arcCpuPercent / 100);
	board.at = paced(board.cpu.clock);
	ptm6840Frame(&board.timer, hw.frame);
	int64_t* const times[] = { &board.adc.done, &board.rings, &board.stops };
	for (unsigned i = 0; i < 3; i++) {
		*times[i] -= *times[i] == NEVER ? 0 : hw.frame;
	}
	if (hw.m->sounds) {
		midwayFrame();
	} else {
		williamsFrame(hw.frame);
	}
	board.late = 0;
}

static void mode(void) {
}

const struct ArcBoard mcr68Board = { "Midway's MCR boards with a 68000", load, unload, power, frame, mode };
const struct ArcBoard zwackeryBoard = { "Midway's first board with a 68000", load, unload, power, frame, mode };
