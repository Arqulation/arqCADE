/* Copyright (c) Alex Pasadyn, Howie Cohen, Frank Palazzolo, Ernesto Corvi, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/turbo.cpp, sega/turbo_v.cpp and sega/turbo_a.cpp (BSD-3-Clause). */

// Sega's three boards of 1981 and 1982 whose objects grow as they come nearer. Eight circuits play an object's line of dots each, out of ROMs of its
// own and at the pace of an oscillator that the object sets, so that a slower one makes it wider. PROMs decide which of them is seen before the
// characters and what is behind: a road made of sums on the first board, nothing on the second, and on the third a sky out of a ROM with stars that a
// second Z80 draws. The picture is made at twice the dots of the characters. The sounds are circuits that nobody has measured, played from
// recordings, and the scores are on digits of lamps beside the screen, behind an 8279 that also reads eight switches.

#include "turbo.h"
#include "../panel.h"
#include "../ppi.h"
#include "../samples.h"
#include "../tiles.h"
#include "segacrpt.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	BASE_HERTZ = 19968000, CPU_DIVIDER = 4, TICKS_LINE = 320 * CPU_DIVIDER, LINES = 264, TICKS_FRAME = LINES * TICKS_LINE,
	SPAN = 256, HEIGHT = 224, BLANK = LINES - HEIGHT, FINER = 2, WIDTH = SPAN * FINER,
	LEVELS = 8, OBJECTS = 16, OBJECT = 8, OBJECT_RAM = 0x400, FEW_OBJECTS = 0x80,
	RAM = 0x800, MAP = 0x800, PLACES = 0x400, STARS = 0xE000, COLORS = 0x400, DIGITS = 16, MIX_HERTZ = 48000,
};
enum Kind { ROAD, SEA, SPACE };
enum Port { IN0, IN1, DSW1, DSW2, DSW3, DIAL, PEDAL, PORTS };

static struct {
	struct ArcZ80 cpu, second;
	struct ArcClock clock, secondClock, mixClock;
	struct ArcSamples samples;
	int64_t sampled;                      // the recordings' samples made in this frame
	struct ArcPpi ppi[4];
	uint8_t pins[3];                      // of the one for the sounds
	uint8_t from[4][2];                   // which way and how far off each of the second board's sounds is
	uint8_t collision;                    // the road's: what has touched since it was last cleared
	uint8_t dial;                         // where the wheel was when the program last asked for it to be zero
	uint8_t latch;                        // the first board's eight outputs
	uint8_t late, quiet, engine;
	struct {
		uint8_t mode, at, digits[DIGITS];
		uint8_t step, reading;
	} panel;                              // the 8279
	uint8_t spare[5];
	uint8_t ram[RAM], map[MAP], places[PLACES], objects[OBJECT_RAM], secondRam[RAM], stars[STARS];
} board;
static struct {
	enum Kind kind;
	const uint32_t* port[PORTS];
	const uint8_t *proms, *road, *sky;
	const uint8_t* objects;               // the levels' ROMs, one after another
	uint32_t part, whole, back;           // the size of one; how much of a dot's time each of its dots takes; and the bit for those that go backwards
	const uint8_t* heights;               // whether an object's line is the last one's again, by how high it is
	const uint8_t* ends;                  // by an object's dot: 1 for one that is seen, 2 for one that ends the line
	uint32_t paces[256];
	uint8_t* opcodes;
	struct ArcTiles characters;
	uint32_t colors[COLORS];
} hw;
static struct ArcZ80Bus bus, secondBus;
static struct ArcStream records;
static uint16_t dots[HEIGHT][WIDTH];
static unsigned drawn;                    // the lines of this frame that are in it

static uint64_t now(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static uint8_t input(enum Port n) {
	return (uint8_t) *hw.port[n];
}

static uint8_t pins(unsigned chip, unsigned port) {
	return arcPpiPins(&board.ppi[chip], port, 0);
}

// --- The picture ---

static struct {
	uint32_t dots[WIDTH];                 // what the levels show: a bit of each in every byte, one byte for each of a dot's bits
	uint8_t seen[WIDTH];                  // which of them show something
	uint8_t kinds[SPAN], beside[SPAN];    // the road: what it is there, and whether the line has been off it yet
} line;

// One level's part of a line: an object starts where the program says, and ends with a dot that means so.
static void play(unsigned level, const uint8_t* starts, uint32_t at, uint32_t pace) {
	static const uint32_t spread[16] = {
		0x00000000, 0x00000001, 0x00000100, 0x00000101, 0x00010000, 0x00010001, 0x00010100, 0x00010101,
		0x01000000, 0x01000001, 0x01000100, 0x01000101, 0x01010000, 0x01010001, 0x01010100, 0x01010101,
	};
	const uint8_t* const rom = hw.objects + level * hw.part;
	bool const besideOnly = hw.kind == ROAD && level > 2;
	uint32_t rest = 0;
	unsigned dot = 0;
	bool on = false;
	for (unsigned x = 0; x < SPAN; x++) {
		on |= starts[x] >> level & 1;
		if (!on || (besideOnly && !line.beside[x])) {
			continue;
		}
		for (unsigned i = x * FINER; on && i < (x + 1) * FINER; i++) {
			line.dots[i] |= spread[dot] << level;
			line.seen[i] |= (uint8_t) ((hw.ends[dot] & 1) << level);
			for (rest += pace; rest >= hw.whole; rest -= hw.whole) {
				dot = rom[at >> 1 & (hw.part - 1)] >> (at & 1 ? 0 : 4) & 15;
				on = on && !(hw.ends[dot] & 2);
				at += at & hw.back ? UINT32_MAX : 1;
			}
		}
	}
}

// Which of the objects are on a line, and their dots. An object's place in the ROM goes on by its width with each line, except where it is made
// higher: then the PROM has some lines come again. The circuits keep that place in the object's own memory.
static void objectsLine(unsigned y) {
	uint8_t const turn = hw.kind == ROAD ? 0xFF : 0;
	uint32_t at[LEVELS] = { 0 }, pace[LEVELS] = { 0 };
	unsigned on = 0;
	for (unsigned n = 0; n < OBJECTS; n++) {
		uint8_t* const o = board.objects + n * OBJECT;
		uint32_t sum = y + (o[0] ^ turn);
		bool const begun = sum >> 8 & 1;
		sum += (y + (o[1] ^ turn)) << 8;
		if (!begun || (sum >> 16 & 1)) {
			continue;
		}
		unsigned place = o[6] | (unsigned) o[7] << 8;
		if (!(hw.heights[(sum & 0xFF) | (o[3] & 8u) << 5] >> (o[3] & 7) & 1)) {
			place = (place + (o[4] | (unsigned) o[5] << 8)) & 0xFFFF;
			o[6] = (uint8_t) place, o[7] = (uint8_t) (place >> 8);
		}
		on |= 1u << n;
		at[n % LEVELS] = hw.kind == ROAD ? place : place << 1;
		pace[n % LEVELS] = hw.paces[o[2]];
	}
	memset(line.dots, 0, sizeof(line.dots));
	memset(line.seen, 0, sizeof(line.seen));
	if (!on) {
		return;
	}
	uint8_t starts[SPAN];
	for (unsigned x = 0; x < SPAN; x++) {
		uint8_t const low = hw.kind == ROAD ? board.places[x] : board.places[x * 2], high = hw.kind == ROAD ? board.places[x + SPAN] : board.places[x * 2 + 1];
		starts[x] = (uint8_t) ((low & on) | (high & on >> 8));
	}
	for (unsigned level = 0; level < LEVELS; level++) {
		if ((on | on >> 8) >> level & 1) {
			play(level, starts, at[level], pace[level]);
		}
	}
}

// The characters' dots, with six bits of their codes above them as a color
static void charactersLine(unsigned y, uint8_t to[SPAN]) {
	for (unsigned column = 0; column < SPAN / 8; column++) {
		uint8_t const code = board.map[y / 8 * 32 + column];
		const uint8_t* const tile = hw.characters.dots + code * 64 + y % 8 * 8;
		for (unsigned x = 0; x < 8; x++) {
			to[column * 8 + x] = (uint8_t) ((code & 0xFC) | tile[x]);
		}
	}
}

// The road's five edges are sums of a place out of a ROM and of the dot's: a PROM makes of them which part of the road a dot is in.
static void roadLine(unsigned y, uint16_t* to) {
	const uint8_t *const looks = hw.proms, *const kinds = hw.proms + 0x20, *const touches = hw.proms + 0x40, *const more = hw.proms + 0x60;
	const uint8_t *const fronts = hw.proms + 0x100, *const colors = hw.proms + 0x600, *const levels = hw.proms + 0x800, *const parts = hw.proms + 0xC00;
	uint8_t const bend = pins(0, 2), side = pins(0, 1), looksOf = pins(1, 2), control = pins(3, 2);
	uint8_t const down = (uint8_t) (y + pins(0, 0)) ^ (bend & 0x80 ? 0 : 0xFF);
	unsigned const bank = control >> 4 & 7, order = control & 15;
	uint8_t edges[2][4];
	unsigned look[2];
	for (unsigned half = 0; half < 2; half++) {
		uint8_t const select = pins(1, half);
		for (unsigned i = 0; i < 4; i++) {
			edges[half][i] = hw.road[i << 12 | (unsigned) (select >> (i & 2 ? 4 : 0) & 15) << 8 | down];
		}
		unsigned const at = (looksOf >> (half ? 4 : 0) & 15) | (bank & 1) << 4;
		look[half] = looks[at] | (unsigned) more[at] << 8;
	}
	const uint8_t* const middle = hw.road + 0x4000 + ((bend & 0x3Fu) << 5);
	uint8_t beside = 0;
	for (unsigned x = 0; x < SPAN; x++) {
		const uint8_t* const edge = edges[(x + side) >> 8];
		unsigned const area = (edge[0] + x) >> 8 | ((edge[1] + x) >> 8) << 1 | ((edge[2] + x) >> 8) << 2 | ((edge[3] + x) >> 8) << 3 | (middle[x >> 3] << (x & 7) & 0x80u) >> 3;
		line.kinds[x] = kinds[area];
		beside |= kinds[area] & 0x20;
		line.beside[x] = beside;
	}
	objectsLine(y);

	uint8_t characters[SPAN];
	charactersLine(y, characters);
	uint32_t lastDots = 0;
	unsigned last = UINT32_MAX;
	uint16_t color = 0;
	for (unsigned i = 0; i < WIDTH; i++) {
		unsigned const x = i / FINER, half = (x + side) >> 8, kind = line.kinds[x], front = x < 8 ? 0 : characters[x - 8];
		unsigned const all = half << 16 | kind << 8 | front;
		uint32_t const shown = line.dots[i];
		if (all != last || shown != lastDots) {
			last = all, lastDots = shown;
			board.collision |= touches[(shown >> 24 & 7) | (kind & 0x30) >> 1];
			unsigned const ink = fronts[front], level = levels[shown >> 25 | (order & 7) << 7];
			unsigned const which = parts[(level & 7) | (shown >> 21 & 8) | (front & 0x80) >> 3 | (ink & 8) << 2 | (kind & 7) << 6 | (order & 8) << 6] & 15;
			// Sixteen inputs for each of the three colors: the eight levels, the characters, the road's five, always and never
			unsigned const red = (shown & 0xFF) | (ink & 1) << 8 | (look[half] & 0x1F) << 9 | 0x4000;
			unsigned const green = (shown >> 8 & 0xFF) | (ink & 2) << 7 | (look[half] & 0x3E0) << 4 | 0x4000;
			unsigned const blue = (shown >> 16 & 0xFF) | (ink & 4) << 6 | (look[half] & 0x7C00) >> 1 | 0x4000;
			color = colors[which | (~red >> which & 1) << 4 | (~green >> which & 1) << 5 | (~blue >> which & 1) << 6 | (bank & 6) << 6];
		}
		to[i] = color;
	}
}

static uint8_t seenDot(uint32_t shown, unsigned level) {
	shown >>= level;
	return (uint8_t) ((shown & 1) | (shown >> 7 & 2) | (shown >> 14 & 4) | (shown >> 21 & 8));
}

static void seaLine(unsigned y, uint16_t* to) {
	const uint8_t *const colors = hw.proms, *const fronts = hw.proms + 0x200, *const levels = hw.proms + 0x500, *const aside = hw.proms + 0x920;
	uint8_t const order = pins(0, 0), bank = pins(0, 2) & 15;
	bool const eye = pins(0, 1) & 0x10;   // (the characters are elsewhere for one eye than for the other)
	uint8_t characters[SPAN];
	charactersLine(y, characters);
	objectsLine(y);
	for (unsigned i = 0; i < WIDTH; i++) {
		unsigned const x = i / FINER, front = characters[eye ? (aside[x >> 3] & 31u) << 3 | (x & 7) : x], ink = fronts[front];
		unsigned level = 0;
		if (front & 0x80 || !(ink & 15)) {
			level = levels[(line.seen[i] ^ 0xFFu) | (order & 2u) << 7] >> (order & 1 ? 4 : 0);
		}
		to[i] = colors[(level & 8 ? seenDot(line.dots[i], level & 7) : ink & 15) | (level & 8) << 1 | (unsigned) bank << 5];
	}
}

static void spaceLine(unsigned y, uint16_t* to) {
	const uint8_t *const aside = hw.proms, *const fronts = hw.proms + 0x500, *const colors = hw.proms + 0x700;
	unsigned const frontBank = (pins(0, 2) & 3u) << 7, bank = (pins(1, 2) & 7u) << 7, sky = hw.sky[y | (pins(0, 1) & 0x1Fu) << 8];
	uint8_t characters[SPAN];
	charactersLine(y, characters);
	objectsLine(y);
	for (unsigned i = 0; i < WIDTH; i++) {
		unsigned const x = i / FINER, front = characters[(aside[((x >> 3) - 1) & 31] & 31u) << 3 | (x & 7)];
		unsigned const ink = fronts[(front & 3) | (front & 0xF8) >> 1 | frontBank];
		unsigned level = 0;
		while (level < LEVELS && !(line.seen[i] >> level & 1)) {
			level++;
		}
		if (!(ink & 0x80) || (level == LEVELS && !(ink & 0x40))) {
			to[i] = (uint16_t) ((ink & 0x3C) << 2 | (ink & 6) << 1 | (ink & 1));
		} else if (level < LEVELS) {
			to[i] = colors[seenDot(line.dots[i], level) | level << 4 | bank];
		} else if (board.stars[y * SPAN + x] & 1) {
			to[i] = 0xFF;
		} else {
			to[i] = (uint16_t) ((sky & 0xC0) | (sky & 0x30) << 4 | (sky & 15) << 2);
		}
	}
}

// The lines that the beam has begun by now
static void linesTo(uint64_t ticks) {
	int const begun = (int) ((ticks + 1) / TICKS_LINE) - BLANK + 1;  // (MAME's lines begin half a dot early)
	for (int const end = begun < HEIGHT ? begun : HEIGHT; (int) drawn < end; drawn++) {
		(hw.kind == ROAD ? roadLine : hw.kind == SEA ? seaLine : spaceLine)(drawn, dots[drawn]);
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	bool const mirror = hw.kind == SEA && !arcMameLike;  // (this one is looked at in a mirror)
	for (unsigned y = 0; y < HEIGHT; y++) {
		uint32_t* const to = arcPicture + y * WIDTH;
		for (unsigned x = 0; x < WIDTH; x++) {
			to[x] = hw.colors[dots[y][mirror ? WIDTH - 1 - x : x] & (COLORS - 1)];
		}
	}
}

// --- The sounds ---

static void recordsTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.mixClock, ticks);
	if (until > board.sampled) {
		arcSamplesTo(&board.samples, (unsigned) (until - board.sampled), MIX_HERTZ, &records);
		board.sampled = until;
	}
}

static const char* const roadSounds[] = { "01", "02", "03", "04", "05", "06", "skidding", "idle", "ambulanc", NULL };
static const char* const seaSounds[] = { "01", "02", "03", "04", "05", "06", "07", "08", "09", "11", "12", NULL };
static const char* const spaceSounds[] = { "alarm0", "alarm1", "alarm2", "alarm3", "exp", "fire", "rebound", "hit", "shipsnd1", NULL };

struct Cue { uint8_t port, bit, channel, sound; };

static void cues(const struct Cue* c, unsigned count, const uint8_t* fell) {
	for (const struct Cue* const end = c + count; c < end; c++) {
		if (fell[c->port] >> c->bit & 1) {
			arcSampleStart(&board.samples, c->channel, c->sound, false);
		}
	}
}

static void holds(unsigned channel, unsigned sound, bool on) {
	if (!on) {
		arcSampleStop(&board.samples, channel);
	} else if (!arcSamplePlaying(&board.samples, channel)) {
		arcSampleStart(&board.samples, channel, sound, true);
	}
}

static void roadSoundsSet(const uint8_t* is, const uint8_t* fell) {
	static const struct Cue list[] = { { 0, 0, 0, 5 }, { 0, 1, 1, 0 }, { 0, 2, 1, 1 }, { 0, 3, 1, 2 }, { 0, 4, 1, 3 }, { 0, 6, 2, 4 }, { 0, 7, 3, 5 }, { 1, 7, 2, 6 } };
	cues(list, sizeof(list) / sizeof(list[0]), fell);
	if (fell[1] & 0x40) {
		holds(4, 8, true);
	} else if (is[1] & 0x40) {
		holds(4, 8, false);
	}
	holds(5, 7, (is[2] & 0x0C) != 0x0C);
	board.samples.channel[5].rate = (uint32_t) ((uint64_t) arcSampleRate(7) * (21 + (is[1] & 0x3Fu) * 4) / 21);  // (as the car goes faster)
}

// A sound with a place: how far to the right it is, and how far off
static void placed(unsigned which) {
	unsigned const far = board.from[which][0], right = board.from[which][1];
	for (unsigned side = 0; side < 2; side++) {
		unsigned const part = right == 7 ? 0 : side ? right : 6 - right;
		board.samples.channel[which * 2 + side].volume = (uint16_t) ((15 - far) * part * 256 / (16 * 6));
	}
}

static void seaSoundsSet(const uint8_t* is, const uint8_t* rose) {
	for (unsigned which = 0; which < 4; which++) {
		if (!(rose[1] >> which & 1)) {
			continue;
		}
		board.from[which][0] = is[0] & 15, board.from[which][1] = is[0] >> 4 & 7;
		if (which < 3) {
			holds(which * 2, which, true);
			holds(which * 2 + 1, which, true);
		}
		placed(which);
	}
	if (rose[2] & 0x01) {
		arcSampleStart(&board.samples, 8, is[2] & 0x02 ? 6 : 5, false);
	}
	if (rose[2] & 0x04) {
		arcSampleStart(&board.samples, 9, 7, false);
	}
	if (rose[2] & 0x08) {
		arcSampleStart(&board.samples, 6, is[0] & 0x80 ? 4 : 3, false);
		arcSampleStart(&board.samples, 7, is[0] & 0x80 ? 4 : 3, false);
		placed(3);
	}
	if (rose[2] & 0x10) {
		arcSampleStart(&board.samples, 10, is[2] & 0x20 ? 10 : 9, false);
	}
	holds(11, 8, true);
	board.samples.channel[11].volume = is[2] & 0x40 ? 0 : 256;
	board.quiet = is[2] >> 7;
}

static void spaceSoundsSet(const uint8_t* is, const uint8_t* rose, const uint8_t* fell) {
	static const struct Cue list[] = { { 0, 6, 0, 0 }, { 0, 7, 0, 1 }, { 1, 0, 0, 2 }, { 1, 1, 0, 3 }, { 1, 2, 1, 5 }, { 1, 3, 2, 4 }, { 1, 4, 3, 7 }, { 1, 5, 4, 6 } };
	cues(list, sizeof(list) / sizeof(list[0]), fell);
	if (rose[0] & 0x10) {
		board.samples.channel[3].volume = (uint16_t) ((is[0] & 7) * 256 / 7);
	}
	if (rose[0] & 0x20) {
		board.engine = is[0] & 15;
	}
	if (rose[1] & 0x40) {
		holds(5, 8, true);
	} else if (!(is[1] & 0x40)) {
		holds(5, 8, false);
	}
	board.samples.channel[5].rate = (uint32_t) ((uint64_t) arcSampleRate(8) * (401 + board.engine * 4u) / 401);
	board.quiet = !(is[1] >> 7);
}

static void soundsSet(uint64_t ticks) {
	unsigned const chip = hw.kind == ROAD ? 2 : 1;
	uint8_t is[3], rose[3], fell[3];
	recordsTo(ticks);
	for (unsigned n = 0; n < 3; n++) {
		is[n] = pins(chip, n), rose[n] = is[n] & (uint8_t) ~board.pins[n], fell[n] = board.pins[n] & (uint8_t) ~is[n];
	}
	if (hw.kind == ROAD) {
		roadSoundsSet(is, fell);
	} else if (hw.kind == SEA) {
		seaSoundsSet(is, rose);
	} else {
		spaceSoundsSet(is, rose, fell);
	}
	memcpy(board.pins, is, sizeof(is));
}

// --- The second Z80 ---

static void secondTo(uint64_t ticks) {
	arcZ80Run(&board.second, &secondBus, arcCycles(&board.secondClock, ticks));
}

// It is called while a command waits, and takes it as it reads any port.
static void secondCalled(void) {
	board.second.irq = !(pins(0, 2) & 0x80);
}

static uint8_t secondIn(uint16_t port) {
	(void) port;
	arcPpiTaken(&board.ppi[0], 0);
	secondCalled();
	return pins(0, 0);
}

static void secondWrite(uint16_t at, uint8_t data) {
	if (at < STARS) {
		board.stars[at] = data & 1;
	}
}

// --- The main bus ---

static uint8_t nothing(uint16_t port) {
	(void) port;
	return 0;
}

static void nowhere(uint16_t port, uint8_t data) {
	(void) port, (void) data;
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// Two lamps behind a disc in the pedal
static uint8_t pedal(void) {
	uint8_t const down = input(PEDAL);
	return (uint8_t) (((down >> 6) ^ (down >> 7) ^ 3) & 3);
}

// The 8279: its first mode with switches shows them as they are, the others are for keys and nobody reads them.
static uint8_t panelRead(unsigned at) {
	if (at & 1) {
		return 0;
	}
	if (board.panel.reading) {
		uint8_t const digits = board.panel.digits[board.panel.at];
		board.panel.at = (board.panel.at + board.panel.step) % DIGITS;
		return digits;
	}
	return (board.panel.mode & 6) == 4 ? input(DSW1) ^ 0xFF : 0;
}

static void panelWrite(unsigned at, uint8_t data) {
	if (!(at & 1)) {
		board.panel.digits[board.panel.at] = data;
		board.panel.at = (board.panel.at + board.panel.step) % DIGITS;
		return;
	}
	switch (data >> 5) {
	case 0:
		board.panel.mode = data & 0x1F;
		break;
	case 2:
		board.panel.reading = 0;
		break;
	case 3: case 4:
		board.panel.reading = data >> 5 == 3;
		board.panel.at = data & 15, board.panel.step = data >> 4 & 1;
		break;
	case 6:
		if (data & 0x11) {
			memset(board.panel.digits, (data & 0x0C) == 0x0C ? 0xFF : (data & 0x0C) == 8 ? 0x20 : 0, DIGITS);
		}
		board.panel.at = 0;
		break;
	default:
		break;
	}
}

static uint8_t ppiRead(unsigned chip, unsigned port) {
	uint8_t outside = 0;
	if (hw.kind == ROAD && chip == 3) {
		outside = port == 0 ? (uint8_t) (input(DIAL) - board.dial) : port == 1 ? input(DSW2) : 0;
	} else if (hw.kind == SPACE && chip == 0) {
		secondTo(now());
	}
	return arcPpiRead(&board.ppi[chip], port, outside);
}

static void ppiWrite(unsigned chip, unsigned port, uint8_t data) {
	uint64_t const ticks = now();
	bool const sounds = chip == (hw.kind == ROAD ? 2u : 1u);
	if (hw.kind == SPACE && chip == 0) {
		secondTo(ticks);
	}
	if (!arcMameLike) {
		linesTo(ticks);
	}
	arcPpiWrite(&board.ppi[chip], port, data);
	if (sounds) {
		soundsSet(ticks);
	} else if (hw.kind == SPACE) {
		secondCalled();
	}
}

// Where the first board's objects are in its memory's 256 addresses
static unsigned objectAt(uint16_t at) {
	return (at & 7) | (at & 0xF0) >> 1;
}

static uint8_t readRoad(uint16_t at) {
	switch (at >> 8) {
	case 0xF8: case 0xF9: case 0xFA: case 0xFB:
		return ppiRead(at >> 8 & 3, at & 3);
	case 0xFC:
		return panelRead(at);
	case 0xFD:
		return (uint8_t) ((input(IN0) & 0xFC) | pedal());
	case 0xFE:
		linesTo(now());
		return (uint8_t) ((input(DSW3) & 0xF0) | (board.collision & 15));
	default:
		return at >> 11 == 0xA000 >> 11 ? board.objects[objectAt(at)] : 0;
	}
}

static void mapWrite(uint16_t at, uint8_t data) {
	if ((at & (MAP - 1)) < 0x400) {
		if (hw.kind == SPACE) {
			secondTo(now());  // (its stars are in the lines that this draws)
		}
		linesTo(now());
	}
	board.map[at & (MAP - 1)] = data;
}

static void writeRoad(uint16_t at, uint8_t data) {
	switch (at >> 11) {
	case 0xA000 >> 11:
		board.objects[objectAt(at)] = data;
		break;
	case 0xA800 >> 11:
		board.latch = (uint8_t) ((board.latch & ~(1u << (at & 7))) | (data & 1u) << (at & 7));
		break;
	case 0xB800 >> 11:
		board.dial = input(DIAL);
		break;
	case 0xE000 >> 11:
		mapWrite(at, data);
		break;
	case 0xE800 >> 11:
		linesTo(now());
		board.collision = 0;
		break;
	case 0xF800 >> 11:
		if (at < 0xFC00) {
			ppiWrite(at >> 8 & 3, at & 3, data);
		} else if (at < 0xFD00) {
			panelWrite(at, data);
		}
		break;
	default:
		break;
	}
}

static uint8_t readSea(uint16_t at) {
	switch (at >> 11) {
	case 0xA800 >> 11:
		return input((at & 3) < 2 ? IN0 + (at & 3) : DSW2 + (at & 1));
	case 0xE800 >> 11: case 0xF000 >> 11:
		return ppiRead(at >> 12 & 1, at & 3);
	case 0xF800 >> 11:
		return panelRead(at);
	default:
		return 0;
	}
}

static void writeSea(uint16_t at, uint8_t data) {
	switch (at >> 11) {
	case 0xE000 >> 11:
		mapWrite(at, data);
		break;
	case 0xE800 >> 11: case 0xF000 >> 11:
		ppiWrite(at >> 12 & 1, at & 3, data);
		break;
	case 0xF800 >> 11:
		panelWrite(at, data);
		break;
	default:
		break;
	}
}

static uint8_t gathered(uint8_t from, const uint8_t* bits) {
	return (uint8_t) ((from >> bits[0] & 1) | (from >> bits[1] & 1) << 1 | (from >> bits[2] & 1) << 2 | (from >> bits[3] & 1) << 3);
}

static uint8_t readSpace(uint16_t at) {
	static const uint8_t bits[2][4] = { { 0, 3, 4, 6 }, { 1, 2, 5, 7 } };
	switch (at >> 11) {
	case 0xC800 >> 11: case 0xD000 >> 11:
		return ppiRead(at >> 12 & 1, at & 3);
	case 0xD800 >> 11:
		return panelRead(at);
	case 0xE800 >> 11:
		if (at & 2) {
			return (uint8_t) (gathered(input(DSW1), bits[at & 1]) | gathered(input(DSW2), bits[at & 1]) << 4);
		}
		return at & 1 ? input(IN1) : input(DSW2) & 2 ? input(IN0) : (uint8_t) ((input(IN0) & 0xCF) | pedal() << 4);
	default:
		return 0;
	}
}

static void writeSpace(uint16_t at, uint8_t data) {
	switch (at >> 11) {
	case 0xC000 >> 11:
		mapWrite(at, data);
		break;
	case 0xC800 >> 11: case 0xD000 >> 11:
		ppiWrite(at >> 12 & 1, at & 3, data);
		break;
	case 0xD800 >> 11:
		panelWrite(at, data);
		break;
	default:
		break;
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) BASE_HERTZ / CPU_DIVIDER * arcCpuPercent / 100, board.secondClock.hertz = BASE_HERTZ / CPU_DIVIDER;
	board.mixClock.hertz = MIX_HERTZ;
	board.clock.base = board.secondClock.base = board.mixClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.second);
	board.clock.rest %= BASE_HERTZ, board.secondClock.rest %= BASE_HERTZ, board.mixClock.rest %= BASE_HERTZ;
	arcStreamLoaded(&records);
	clocksSet();
	board.cpu.event = board.second.event = INT64_MAX;
	board.sampled = 0, board.late &= 1, board.panel.at %= DIGITS, board.panel.step &= 1, board.panel.reading &= 1;
	for (unsigned n = 0; n < 4; n++) {
		board.from[n][0] &= 15, board.from[n][1] &= 7;
	}
}

static void unload(void) {
	arcTilesFree(&hw.characters);
	free(hw.opcodes);
	memset(&hw, 0, sizeof(hw));
}

// The oscillator's pace for each number that an object can have, in 2^-24 of a dot's: two resistors turn it into a voltage, and that into a pace by the
// curves in the 74LS624's data sheet. (MAME's sums; the first board's resistors are to be turned, and these are as measured on one.)
static void pacesSet(double offset, double gain, double farads) {
	for (unsigned number = 0; number < 256; number++) {
		double volts = 2200.0 * (5.0 / (1500.0 + gain) * ((double) (number ^ 0xFF) / 256.0)) + 5.0 * 1000.0 / (3800.0 + 1000.0 + offset), hertz;
		volts = volts > 5.0 ? 5.0 : volts;
		hertz = -0.9892942 * log10(farads) - 0.0309697 * volts * volts + 0.344079975 * volts - 4.086395841;
		hertz = pow(10.0, hertz);
		hw.paces[number] = (uint32_t) (hertz / (5e6 * FINER) * 16777216.0);
	}
}

static void colorsSet(void) {
	static const struct ArcWire usual[3] = { { 3, { 1000, 470, 220 }, 470, 0 }, { 3, { 1000, 470, 220 }, 470, 0 }, { 2, { 470, 220 }, 470, 0 } };
	static const struct ArcWire more[3] = { { 3, { 1000, 500, 250 }, 1000, 0 }, { 3, { 1000, 500, 250 }, 1000, 0 }, { 4, { 2200, 1000, 500, 250 }, 1000, 0 } };
	uint8_t levels[3][256];
	arcWires(hw.kind == SPACE ? more : usual, 3, levels);
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const blue = hw.kind == SPACE ? (i >> 8 & 3) | (i >> 6 & 3) << 2 : i >> 6 & 3;
		hw.colors[i] = (uint32_t) levels[0][i & 7] << 16 | (uint32_t) levels[1][i >> 3 & 7] << 8 | levels[2][blue];
	}
}

// The first board's encrypted program: four tables by where a byte is, of 32 by its own upper bits
static void decrypt(uint8_t* rom, uint32_t size) {
	static const uint8_t with[4][32] = {
		{ 0x00, 0x44, 0x0c, 0x48, 0x00, 0x44, 0x0c, 0x48, 0xa0, 0xe4, 0xac, 0xe8, 0xa0, 0xe4, 0xac, 0xe8,
		  0x60, 0x24, 0x6c, 0x28, 0x60, 0x24, 0x6c, 0x28, 0xc0, 0x84, 0xcc, 0x88, 0xc0, 0x84, 0xcc, 0x88 },
		{ 0x00, 0x44, 0x18, 0x5c, 0x14, 0x50, 0x0c, 0x48, 0x28, 0x6c, 0x30, 0x74, 0x3c, 0x78, 0x24, 0x60,
		  0x60, 0x24, 0x78, 0x3c, 0x74, 0x30, 0x6c, 0x28, 0x48, 0x0c, 0x50, 0x14, 0x5c, 0x18, 0x44, 0x00 },
		{ 0x00, 0x00, 0x28, 0x28, 0x90, 0x90, 0xb8, 0xb8, 0x28, 0x28, 0x00, 0x00, 0xb8, 0xb8, 0x90, 0x90,
		  0x00, 0x00, 0x28, 0x28, 0x90, 0x90, 0xb8, 0xb8, 0x28, 0x28, 0x00, 0x00, 0xb8, 0xb8, 0x90, 0x90 },
		{ 0x00, 0x14, 0x88, 0x9c, 0x30, 0x24, 0xb8, 0xac, 0x24, 0x30, 0xac, 0xb8, 0x14, 0x00, 0x9c, 0x88,
		  0x48, 0x5c, 0xc0, 0xd4, 0x78, 0x6c, 0xf0, 0xe4, 0x6c, 0x78, 0xe4, 0xf0, 0x5c, 0x48, 0xd4, 0xc0 },
	};
	static const uint8_t which[6] = { 0, 2, 3, 3, 0, 2 };  // by the 4 KiB, for the even ones of its four parts; the odd have the second table
	for (uint32_t at = 0; at < size; at++) {
		unsigned const by = rom[at] >> 2;
		rom[at] ^= with[at >> 10 & 1 ? 1 : which[at >> 12]][(rom[at] & 0x80 ? by ^ 0x3F : by) & 31];
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "DSW1", "DSW2", "DSW3", "DIAL", "PEDAL" };
	static const uint8_t ends[3][16] = {
		{ 0, 0, 0, 0, 2, 2, 2, 2, 0, 0, 0, 0, 0, 0, 0, 0 }, { 0, 1, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1, 0, 1, 1, 2 }, { 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2 },
	};
	static const struct Fits { const char* machine; enum Kind kind; uint32_t code, objects, proms, heights; } fits[] = {
		{ "turbo", ROAD, 0x6000, 0x20000, 0x1000, 0x200 }, { "subroc3d", SEA, 0xA000, 0x40000, 0x940, 0x300 },
		{ "buckrogu", SPACE, 0x8000, 0x40000, 0xB00, 0x100 }, { "buckroge", SPACE, 0x8000, 0x40000, 0xB00, 0x100 },
	};
	const char* const machine = arcGame.set->machine;
	const struct Fits* f = fits;
	const struct Fits* const end = fits + sizeof(fits) / sizeof(fits[0]);
	const struct ArcMemory *const program = arcMemory("maincpu"), *const objects = arcMemory("sprites"), *const proms = arcMemory("proms");
	const struct ArcMemory *const text = arcMemory("fgtiles"), *const road = arcMemory("road"), *const sky = arcMemory("bgcolor"), *const second = arcMemory("subcpu");
	memset(&hw, 0, sizeof(hw));
	while (f < end && strcmp(f->machine, machine)) {
		f++;
	}
	bool right = f < end && program && program->size >= f->code && objects && objects->size >= f->objects && proms && proms->size >= f->proms && text && text->size >= 0x1000
		&& (f->kind != ROAD || (road && road->size >= 0x4800)) && (f->kind != SPACE || (sky && sky->size >= 0x2000 && second && second->size >= 0x2000));
	if (right) {
		struct ArcLayout const l = { 8, 8, 2, 256, 64, { 0x4000, 0 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
		right = arcTilesLoad(&hw.characters, text, &l);
	}
	if (right && !strcmp(machine, "buckroge")) {
		hw.opcodes = malloc(f->code);
		right = hw.opcodes && segacrptDecrypt(5014, program->data, hw.opcodes, f->code);
	}
	if (!right) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	if (!strcmp(arcGame.set->init, "turbo_enc")) {
		decrypt(program->data, f->code);
	}
	hw.kind = f->kind;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.proms = proms->data, hw.heights = proms->data + f->heights, hw.objects = objects->data, hw.ends = ends[hw.kind];
	hw.road = road ? road->data : NULL, hw.sky = sky ? sky->data : NULL;
	hw.part = f->objects / LEVELS, hw.whole = hw.kind == ROAD ? 0x1000000 : 0x800000, hw.back = hw.kind == ROAD ? 0x8000 : 0x10000;
	pacesSet(hw.kind == ROAD ? 310.0 : 1200.0, hw.kind == ROAD ? 910.0 : hw.kind == SEA ? 1200.0 : 820.0, hw.kind == ROAD ? 100e-12 : 220e-12);
	colorsSet();

	memset(&bus, 0, sizeof(bus));
	bus.readOther = hw.kind == ROAD ? readRoad : hw.kind == SEA ? readSea : readSpace, bus.writeOther = hw.kind == ROAD ? writeRoad : hw.kind == SEA ? writeSea : writeSpace;
	bus.in = nothing, bus.out = nowhere, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, (uint16_t) (f->code - 1), program->data, NULL);
	uint16_t const map = hw.kind == SPACE ? 0xC000 : 0xE000, places = hw.kind == ROAD ? 0xB000 : hw.kind == SEA ? 0xA000 : 0xE000;
	uint16_t const ram = hw.kind == ROAD ? 0xF000 : hw.kind == SEA ? 0xB000 : 0xF800;
	arcZ80Map(&bus, map, map + (MAP - 1), board.map, NULL);
	arcZ80Map(&bus, places, places + (PLACES - 1), board.places, board.places);
	arcZ80Map(&bus, ram, (uint16_t) (ram + (RAM - 1)), board.ram, board.ram);
	if (hw.kind == ROAD) {
		arcZ80Map(&bus, places + PLACES, places + (2 * PLACES - 1), board.places, board.places);
	} else {
		arcZ80Map(&bus, places + PLACES, places + (PLACES + OBJECT_RAM - 1), board.objects, board.objects);
	}
	if (hw.kind == SPACE) {
		for (unsigned page = 0; hw.opcodes && page < f->code >> 8; page++) {
			bus.fetch[page] = hw.opcodes + (page << 8);
		}
		memset(&secondBus, 0, sizeof(secondBus));
		secondBus.readOther = nothing, secondBus.writeOther = secondWrite, secondBus.in = secondIn, secondBus.out = nowhere;
		arcZ80Map(&secondBus, 0x0000, 0x1FFF, second->data, NULL);
		for (unsigned at = 0xE000; at < 0x10000; at += RAM) {
			arcZ80Map(&secondBus, (uint16_t) at, (uint16_t) (at + (RAM - 1)), board.secondRam, board.secondRam);
		}
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = MIX_HERTZ;
	arcOutput.aspect = 4.0 / 3.0;
	arcOutput.panel = true;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), ram };
	arcWatched[1] = (struct ArcWork) { board.map, sizeof(board.map), map };
	arcWatched[2] = (struct ArcWork) { board.places, sizeof(board.places), places };
	arcWatched[3] = (struct ArcWork) { board.objects, FEW_OBJECTS, 0 };
	arcWatched[4] = (struct ArcWork) { board.stars, sizeof(board.stars), 0 };  // (all zeros on the boards that have none)
	arcStatePart(&board, hw.kind == SPACE ? sizeof(board) : (size_t) (board.secondRam - (uint8_t*) &board), stateLoaded);
	arcStreamPart(&records);
	arcSamplesLoad(hw.kind == ROAD ? "turbo" : hw.kind == SEA ? "subroc3d" : "buckrog", hw.kind == ROAD ? roadSounds : hw.kind == SEA ? seaSounds : spaceSounds, problem, size);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.second);
	board.cpu.event = board.second.event = INT64_MAX;
	for (unsigned n = 0; n < 4; n++) {
		arcPpiReset(&board.ppi[n]);
	}
	board.panel.mode = 8, board.panel.step = 1;
	arcSamplesPower(&board.samples);
	arcStreamSet(&records, MIX_HERTZ, MIX_HERTZ, 0.25);
	if (hw.kind == ROAD) {  // (the front's speakers and the middle's: those in the middle are heard on both sides)
		board.samples.channel[1].volume = board.samples.channel[2].volume = board.samples.channel[5].volume = 512;
	} else if (hw.kind == SEA) {
		for (unsigned n = 0; n < 8; n++) {
			board.samples.channel[n].side = n & 1 ? 2 : 1;
		}
	}
	soundsSet(0);
	secondCalled();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void panelShow(void);

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	drawn = 0;
	board.cpu.irq |= !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	if (hw.kind == SPACE) {
		secondTo(TICKS_FRAME);
	}
	linesTo(TICKS_FRAME);
	show();
	recordsTo(TICKS_FRAME);
	unsigned const n = records.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&records, sums, n);
	if (board.quiet) {
		memset(sums, 0, 2 * n * sizeof(sums[0]));
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	if (hw.kind == SPACE) {
		arcZ80Frame(&board.second, arcClockFrame(&board.secondClock, TICKS_FRAME));
	}
	arcClockFrame(&board.mixClock, TICKS_FRAME);
	board.sampled = 0;
	panelShow();
}

// The digits beside the screen, two to a byte of the 8279's, and the road's two gauges
static void panelShow(void) {
	enum { INK = 0xE0E0E0, LIT = 0xFF2028, BACK = 0x101418, TOP = 3, LABEL = 7, NONE = 0xFF };
	struct Best { uint8_t score[6]; uint8_t bests, best[5][6]; };
	static const struct Best places[] = {              // which digit is where, from the left
		[ROAD] = { { 31, 30, 29, 28, 27, NONE }, 5, { { 26, 25, 24, 23, 22, NONE }, { 21, 20, 19, 18, 17, NONE }, { 16, 15, 14, 13, 12, NONE },
			{ 11, 10, 9, 8, 7, NONE }, { 6, 5, 4, 3, 2, NONE } } },
		[SEA] = { { 4, 5, 2, 3, 0, 1 }, 3, { { 10, 11, 8, 9, 6, 7 }, { 16, 17, 14, 15, 12, 13 }, { 22, 23, 20, 21, 18, 19 } } },
		[SPACE] = { { 4, 3, 2, 1, 0, NONE }, 5, { { 9, 8, 7, 6, 5, NONE }, { 14, 13, 12, 11, 10, NONE }, { 19, 18, 17, 16, 15, NONE },
			{ 24, 23, 22, 21, 20, NONE }, { 29, 28, 27, 26, 25, NONE } } },
	};
	static const uint8_t segments[16] = { 0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7C, 0x07, 0x7F, 0x67, 0x58, 0x4C, 0x62, 0x69, 0x78, 0x00 };  // (a 74LS48's)
	const struct Best* const at = &places[hw.kind];
	struct { uint8_t digits[DIGITS], revs, speed; } is;
	memset(&is, 0, sizeof(is));
	memcpy(is.digits, board.panel.digits, DIGITS);
	if (hw.kind == ROAD) {
		is.revs = board.pins[1] & 0x3F, is.speed = board.pins[2] >> 4;
	}
	if (arcPanelOpen(56, BACK, &is, sizeof(is))) {
		arcPanelText(8, TOP, LABEL, "SCORE", INK);
		for (unsigned i = 0; i < 6 && at->score[i] != NONE; i++) {
			arcPanelDigit(8 + 14 * i, 13, 17, segments[is.digits[at->score[i] >> 1] >> (at->score[i] & 1 ? 4 : 0) & 15], LIT);
		}
		double const step = 304.0 / at->bests;
		for (unsigned n = 0; n < at->bests; n++) {
			char const place[2] = { (char) ('1' + n), 0 };
			arcPanelText(8 + step * n, 41, LABEL, place, INK);
			for (unsigned i = 0; i < 6 && at->best[n][i] != NONE; i++) {
				arcPanelDigit(17 + step * n + 8 * i, 38, 11, segments[is.digits[at->best[n][i] >> 1] >> (at->best[n][i] & 1 ? 4 : 0) & 15], LIT);
			}
		}
		for (unsigned i = 0; hw.kind == ROAD && i < 20; i++) {  // (as many lamps as MAME's layout has)
			uint32_t const revs = i < 14 ? 0x28E020 : i < 18 ? 0xE0E028 : LIT;
			arcPanelBox(150 + 8 * i, 13, 7, 4, 3 * i < is.revs ? revs : 0x202428);
			arcPanelBox(150 + 8 * i, 27, 7, 4, 3 * i < 4u * is.speed ? 0xE0E0E0 : 0x202428);
		}
		if (hw.kind == ROAD) {
			arcPanelText(150, 5, 6, "RPM", INK), arcPanelText(150, 19, 6, "SPEED", INK);
		}
	}
	arcPanelShow();
}

static void mode(void) {
}

const struct ArcBoard turboBoard = { "Sega's Z80-3D", load, unload, power, frame, mode };
