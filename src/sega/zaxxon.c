/* Copyright (c) Nicola Salmoria, Stephane Humbert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/zaxxon.cpp, sega/zaxxon_v.cpp and sega/zaxxon_a.cpp (BSD-3-Clause). */

// Sega's boards of 1982 and 1983 with a landscape seen at a slant: a background of 256 by 4,096 dots out of ROMs, each of whose lines is half a dot
// further to the side than the last, 32 objects, and characters before them. The first boards' sound is circuits that nobody has measured, played
// from recordings; two games have the Universal Sound Board; and the last is a board of its own with a second Z80 and two SN76489As for the music.

#include "zaxxon.h"
#include "../ppi.h"
#include "../samples.h"
#include "../sn.h"
#include "../tiles.h"
#include "segacrpt.h"
#include "usb.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	BASE_HERTZ = 48660000, CPU_DIVIDER = 16, TICKS_LINE = 384 * 8, LINES = 264, TICKS_FRAME = LINES * TICKS_LINE,
	SPAN = 256, TOP = 16, HEIGHT = 224, OBJECTS = 32, OBJECT = 4, COLORS = 0x200, BLACK = COLORS,
	CODE = 0x6000, RAM = 0x1000, MAP = 0x400, OBJECT_RAM = 0x100, SOUND_RAM = 0x800,
	SOUND_HERTZ = 4000000, CALL_CYCLES = 0x4000,  // the sound's Z80 is called once in so many of its cycles
	RECORDS_MIX = 48000, NOISES_MIX = 62500, STATUS_WAIT = 200,
};
enum Has {
	SECOND = 1,         // the board of 1983, with other addresses and its own sound
	USB = 2,            // the Universal Sound Board
	STRAIGHT = 4,       // the background isn't slanted
	DIALS = 8,          // two dials, and inputs at other addresses besides
	BEFORE = 16,        // the objects are before the characters
	NEVER = 32,         // the picture is never turned
	BOTH = 64,          // one bit turns an object both ways
	BY_CODE = 128,      // a character's color goes by what it is rather than by where
};
enum Port { SW00, SW01, SW100, COIN, SERVICESW, DSW02, DSW03, SW04, SW0C, DIAL_0, DIAL_1, PORTS };

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock, noiseClock[2], mixClock;
	struct Sn noise[2];
	struct ArcSamples samples;
	int64_t sampled;                       // the recordings' samples made in this frame
	struct ArcPpi ppi;                     // on the main board, or the second kind's sound board
	uint8_t pins[3];                       // of it
	uint8_t latch[2];                      // two chips of eight bits, each set by itself
	uint8_t from[2];                       // the background's place, in pairs of lines
	uint8_t copy[4];                       // what the chip that copies objects has been told
	uint8_t coins, coinsWere, service;     // the coins held until the program has seen them
	uint8_t dial[2];
	uint8_t command;                       // for the second kind's sound
	uint8_t counts[2];                     // of reads, in a place whose use isn't known
	uint8_t late;
	uint8_t spare[2];
	uint8_t ram[RAM], map[MAP], looks[MAP], objects[OBJECT_RAM], soundRam[SOUND_RAM];
} board;
static struct {
	unsigned has;
	const uint32_t* port[PORTS];
	const uint8_t* land;                   // the background's map: codes, and in its second half their highest bits and colors
	uint32_t landMask;
	const uint8_t* looks;                  // the characters' colors
	uint8_t* opcodes;
	struct ArcTiles characters, ground, objects;
	uint32_t colors[COLORS + 1];
	struct ArcStream* usb;
	unsigned mix;
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct ArcStream noises[2], records;

static uint64_t now(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static bool latched(unsigned chip, unsigned bit) {
	return board.latch[chip] >> bit & 1;
}

static bool second(void) {
	return hw.has & SECOND;
}

static bool called(void) {  // the blank calls the program
	return second() ? latched(0, 7) : latched(1, 0);
}

// --- The sound ---

static void recordsTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.mixClock, ticks);
	if (until > board.sampled) {
		arcSamplesTo(&board.samples, (unsigned) (until - board.sampled), hw.mix, &records);
		board.sampled = until;
	}
}

// Each circuit is set off by a line that goes down. A held one sounds until it is up again; some don't start over while they sound.
enum How { ONCE, HELD, WHOLE, UNTIL };
struct Cue { uint8_t port, bit, channel, how; };
static const char* const firstSounds[] = { "03", "02", "01", "00", "11", "10", "08", "23", "21", "20", "05", "04", NULL };
static const struct Cue firstCues[] = {
	{ 0, 2, 10, HELD }, { 0, 3, 11, HELD }, { 0, 4, 0, HELD }, { 0, 5, 1, ONCE }, { 0, 6, 2, HELD }, { 0, 7, 3, HELD },
	{ 1, 4, 4, ONCE }, { 1, 5, 5, WHOLE }, { 1, 7, 6, ONCE }, { 2, 0, 7, ONCE }, { 2, 2, 8, ONCE }, { 2, 3, 9, WHOLE }, { 0xFF, 0, 0, ONCE },
};
static const char* const secondSounds[] = { "gorilla", "bass", "congal", "congah", "rim", NULL };
static const struct Cue secondCues[] = { { 1, 1, 0, WHOLE }, { 2, 0, 1, UNTIL }, { 2, 1, 2, UNTIL }, { 2, 2, 3, UNTIL }, { 2, 3, 4, UNTIL }, { 0xFF, 0, 0, ONCE } };

static void soundsSet(uint64_t ticks) {
	uint8_t pins[3], changed = 0;
	for (unsigned n = 0; n < 3; n++) {
		pins[n] = arcPpiPins(&board.ppi, n, 0);
		changed |= pins[n] ^ board.pins[n];
	}
	if (!changed) {
		return;
	}
	recordsTo(ticks);
	if (!second()) {  // the ship's engine is louder the lower it flies
		board.samples.channel[10].volume = board.samples.channel[11].volume = (uint16_t) (128 + ((pins[0] & 3) * 10291u >> 8));
	}
	for (const struct Cue* c = second() ? secondCues : firstCues; c->port != 0xFF; c++) {
		if (!((pins[c->port] ^ board.pins[c->port]) >> c->bit & 1)) {
			continue;
		}
		if (pins[c->port] >> c->bit & 1) {
			if (c->how == HELD || c->how == UNTIL) {
				arcSampleStop(&board.samples, c->channel);
			}
		} else if (c->how != WHOLE || !arcSamplePlaying(&board.samples, c->channel)) {
			arcSampleStart(&board.samples, c->channel, c->channel, c->how == HELD);
		}
	}
	memcpy(board.pins, pins, sizeof(pins));
}

// The second kind's sound board

static uint64_t soundNow(void) {
	return arcTicks(&board.soundClock, arcZ80Now());
}

static void noisesTo(uint64_t ticks) {
	for (unsigned n = 0; n < 2; n++) {
		snTo(&board.noise[n], n ? 1 : 4, arcCycles(&board.noiseClock[n], ticks), &noises[n]);
	}
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

static void soundEvent(int64_t clock) {
	(void) clock;
	board.sound.irq = 1;
	board.sound.event += CALL_CYCLES;
}

static void soundAcknowledge(void) {
	board.sound.irq = 0;
}

static uint8_t soundRead(uint16_t at) {
	return (at & 0xE000) == 0x8000 ? arcPpiRead(&board.ppi, at & 3, (at & 3) ? 0xFF : board.command) : 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	uint64_t const ticks = soundNow();
	switch (at >> 13) {
	case 3: case 5:
		noisesTo(ticks);
		snWrite(&board.noise[at >> 13 == 5], data);
		break;
	case 4:
		arcPpiWrite(&board.ppi, at & 3, data);
		soundsSet(ticks);
		break;
	default:
		break;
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

static uint8_t input(enum Port n) {
	return (uint8_t) *hw.port[n];
}

// A count that goes down as it turns right and up as it turns left, and which of the two it was last
static uint8_t dial(unsigned n) {
	uint8_t const moved = input(DIAL_0 + n);
	bool const right = moved < 0x80;
	board.dial[n] = (uint8_t) (right ? board.dial[n] - moved : board.dial[n] + moved);
	return (uint8_t) (board.dial[n] << 1 | right);
}

static uint8_t player(unsigned n) {
	return n ? input(SW01) : hw.has & USB ? dial(0) : input(SW00);
}

static uint8_t coins(void) {
	return (uint8_t) ((input(SW100) & 0x1F) | board.coins << 5);
}

static uint8_t readFirst(uint16_t at) {
	if ((at & 0xE700) == 0xC100) {
		return coins();
	}
	if (hw.has & DIALS) {
		if (at == 0xC80A) {
			uint8_t const count = board.counts[1];
			board.counts[1] = (uint8_t) (count + !++board.counts[0]);
			return count;
		}
		if ((at & 0xE700) == 0xC000 && at & 0x0C) {
			return (at & 0x0C) == 4 ? input(SW04) : (at & 0x0C) == 8 ? dial(1) : input(SW0C);
		}
	}
	if ((at & 0xE700) == 0xC000) {
		return at & 2 ? input(at & 1 ? DSW03 : DSW02) : player(at & 1);
	}
	if (hw.has & USB) {
		if ((at & 0xE0FF) != 0xE03C) {
			return 0;
		}
		uint8_t const status = segaUsbRead(now());
		if (arcMameLike) {
			arcZ80Wait(STATUS_WAIT);
		}
		return status;
	}
	return (at & 0xE0FC) == 0xE03C ? arcPpiRead(&board.ppi, at & 3, 0) : 0;
}

static uint8_t readSecond(uint16_t at) {
	if ((at & 0xE038) == 0xC008) {
		return coins();
	}
	if ((at & 0xE038) != 0xC000) {
		return 0;
	}
	return at & 2 ? input(at & 1 ? DSW03 : DSW02) : player(at & 1);
}

static void latchWrite(unsigned chip, unsigned bit, uint8_t data) {
	board.latch[chip] = (uint8_t) ((board.latch[chip] & ~(1u << bit)) | (data & 1u) << bit);
	board.coins &= board.latch[0] & 7;
	board.cpu.irq &= called();
}

static void writeFirst(uint16_t at, uint8_t data) {
	if ((at & 0xE700) == 0xC000) {
		latchWrite(0, at & 7, data);
	} else if ((at & 0xE0F4) == 0xE0F0) {
		bool const upper = at & 8;
		latchWrite(1, (upper ? 4 : 0) | (at & 3), data);
		if (upper && !(at & 2)) {
			board.from[at & 1] = data;
		}
	} else if (hw.has & USB) {
		if ((at & 0xE0FF) == 0xE03C) {
			segaUsbWrite(now(), data);
		}
	} else if ((at & 0xE0FC) == 0xE03C) {
		arcPpiWrite(&board.ppi, at & 3, data);
		soundsSet(now());
	}
}

// As the main program sees its memory
static uint8_t peek(uint16_t at) {
	const uint8_t* const page = bus.read[at >> 8];
	return page ? page[at & 0xFF] : 0;
}

// A chip that copies objects, each of five bytes in every 32: which of the 64 it is, and its four. (How long it takes is MAME's guess.)
static void copyWrite(unsigned at, uint8_t data) {
	board.copy[at] = data;
	if (at != 3 || data != 1) {
		return;
	}
	uint16_t from = (uint16_t) (board.copy[0] | board.copy[1] << 8);
	for (int n = board.copy[2]; n >= 0; n--, from = (uint16_t) (from + 0x20)) {
		uint8_t const to = (uint8_t) (peek(from) * OBJECT);
		for (unsigned i = 0; i < OBJECT; i++) {
			board.objects[(to + i) & 0xFF] = peek((uint16_t) (from + 1 + i));
		}
	}
	arcZ80Wait(board.copy[2] * 5);
}

static void writeSecond(uint16_t at, uint8_t data) {
	if ((at & 0xE000) != 0xC000) {
		return;
	}
	switch (at >> 3 & 7) {
	case 3: case 4:
		latchWrite((at >> 3 & 7) - 3, at & 7, data);
		break;
	case 5:
		if (!(at & 2)) {
			board.from[at & 1] = data;
		}
		break;
	case 6:
		copyWrite(at & 3, data);
		break;
	case 7:
		soundTo(now());
		board.command = data;
		break;
	default:
		break;
	}
}

// --- The picture ---

static bool turned(void) {
	return !(hw.has & NEVER) && !latched(0, 6);
}

static unsigned colorBank(void) {
	return second() && latched(1, 7) ? 0x100 : 0;
}

static void landscape(struct ArcCanvas* canvas) {
	bool const turn = turned();
	unsigned const flip = turn ? 0xFF : 0, color = (latched(1, second() ? 3 : 6) ? 0x80 : 0) + colorBank();
	unsigned const from = board.from[0] | (board.from[1] & 7u) << 8;
	for (unsigned y = 0; y < HEIGHT; y++) {
		unsigned const line = (y + TOP) ^ flip;
		unsigned const row = line + ((from << 1) ^ 0xFFF) + 1;
		uint16_t dots[SPAN];
		for (unsigned column = 0; column < SPAN / 8; column++) {
			unsigned const at = (row >> 3 & 0x1FF) * 32 + column, place = at & hw.landMask;
			unsigned const more = hw.land[place + hw.landMask + 1], code = hw.land[place] | (more & 3) << 8;
			const uint8_t* const tile = hw.ground.dots + (code % hw.ground.count) * 64 + (row & 7) * 8;
			for (unsigned x = 0; x < 8; x++) {
				dots[column * 8 + x] = (uint16_t) (color + (more >> 4) * 8 + tile[x]);
			}
		}
		// Half of the line's number is taken from the place across
		unsigned const aside = hw.has & STRAIGHT ? 0 : ((line >> 1) ^ 0xFF) + 1 + 0x3F;
		for (unsigned x = 0; x < SPAN; x++) {
			canvas->dots[y * SPAN + x] = dots[((x ^ flip) + aside) & 0xFF];
		}
	}
}

// The first line of an object: the board adds its place to the line's number, and shows it while the three highest bits are ones.
static int firstLine(uint8_t place, bool turn) {
	unsigned const flip = turn ? 0xFF : 0, add = place + (turn ? 0xF0u : 0xF2u);
	unsigned y = 0;
	while (y < 256 && ((add + (y ^ flip)) & 0xE0) != 0xE0) {
		y += 16;
	}
	while (((add + ((y - 1) ^ flip)) & 0xE0) == 0xE0) {
		y--;
	}
	return (int) (y + 1) & 0xFF;  // (they are made a line ahead)
}

static void objects(struct ArcCanvas* canvas) {
	bool const turn = turned();
	uint8_t const flip = turn ? 0xFF : 0;
	for (int n = OBJECTS - 1; n >= 0; n--) {
		const uint8_t* const o = board.objects + n * OBJECT;
		int const y = firstLine(o[0], turn), x = (((o[3] + 0xF0) ^ flip) - (turn ? 31 : 0)) & 0xFF;
		bool const flipY = (o[1] ^ flip) & 0x80;
		bool const flipX = second() ? (o[2] ^ flip) & 0x80 : (o[1] ^ flip) & (hw.has & BOTH ? 0x80 : 0x40);
		uint16_t pens[8] = { ARC_CLEAR };
		for (unsigned i = 1; i < 8; i++) {
			pens[i] = (uint16_t) ((o[2] & 0x1Fu) * 8 + colorBank() + i);
		}
		for (unsigned i = 0; i < 4; i++) {
			arcDraw(canvas, &hw.objects, o[1] % hw.objects.count, pens, flipX, flipY, x - (i & 1 ? SPAN : 0), y - TOP - (i & 2 ? SPAN : 0));
		}
	}
}

static struct ArcCell character(unsigned column, unsigned row) {
	static uint16_t pens[4];
	unsigned const at = row * 32 + column;
	unsigned const color = second() ? board.looks[at] & 0x1F : hw.looks[hw.has & BY_CODE ? board.map[at] : column + 32 * (row / 4)] & 0x0F;
	pens[0] = ARC_CLEAR;
	for (unsigned i = 1; i < 4; i++) {
		pens[i] = (uint16_t) ((color * 8 + i + (latched(1, 1) ? 0x80 : 0) + colorBank()) & (COLORS - 1));
	}
	return (struct ArcCell) { .tile = (board.map[at] | (second() && latched(1, 6) ? 0x100u : 0)) % hw.characters.count, .pens = pens };
}

static void show(void) {
	static uint16_t dots[SPAN * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = SPAN, .height = HEIGHT };
	arcCanvasStart(&canvas, BLACK);
	if (latched(second() ? 0 : 1, second() ? 5 : 7)) {
		landscape(&canvas);
	}
	if (!(hw.has & BEFORE)) {
		objects(&canvas);
	}
	arcMap(&canvas, &hw.characters, 32, 32, 0, TOP, turned(), turned(), character);
	if (hw.has & BEFORE) {
		objects(&canvas);
	}
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) BASE_HERTZ / CPU_DIVIDER * arcCpuPercent / 100, board.soundClock.hertz = SOUND_HERTZ;
	board.noiseClock[0].hertz = SOUND_HERTZ / SN_CLOCKS, board.noiseClock[1].hertz = SOUND_HERTZ / 4 / SN_CLOCKS;
	board.mixClock.hertz = hw.mix;
	board.clock.base = board.soundClock.base = board.noiseClock[0].base = board.noiseClock[1].base = board.mixClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	board.clock.rest %= BASE_HERTZ, board.soundClock.rest %= BASE_HERTZ, board.mixClock.rest %= BASE_HERTZ;
	for (unsigned n = 0; n < 2; n++) {
		board.noiseClock[n].rest %= BASE_HERTZ;
		snLoaded(&board.noise[n]);
		arcStreamLoaded(&noises[n]);
	}
	arcStreamLoaded(&records);
	clocksSet();
	board.cpu.event = INT64_MAX;
	board.sound.event = board.sound.event >= -ARC_Z80_LATE && board.sound.event <= CALL_CYCLES ? board.sound.event : CALL_CYCLES;
	board.sampled = 0, board.coins &= 7, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.characters);
	arcTilesFree(&hw.ground);
	arcTilesFree(&hw.objects);
	free(hw.opcodes);
	memset(&hw, 0, sizeof(hw));
}

static void colorsLoad(const uint8_t* prom, size_t size) {
	static const struct ArcWire wires[3] = { { 3, { 1000, 470, 220 }, 470, 0 }, { 3, { 1000, 470, 220 }, 470, 0 }, { 2, { 470, 220 }, 470, 0 } };
	uint8_t levels[3][256];
	arcWires(wires, 3, levels);
	for (unsigned i = 0; i < COLORS; i++) {
		uint8_t const bits = prom[i & (second() ? COLORS - 1 : 0xFF) & (size - 1)];
		hw.colors[i] = (uint32_t) levels[0][bits & 7] << 16 | (uint32_t) levels[1][bits >> 3 & 7] << 8 | levels[2][bits >> 6];
	}
}

static bool tilesLoad(void) {
	const struct ArcMemory *const text = arcMemory("gfx_tx"), *const ground = arcMemory("gfx_bg"), *const large = arcMemory("gfx_spr");
	if (!text || !ground || !large) {
		return false;
	}
	uint32_t const half = text->size / 2 * 8, third = ground->size / 3 * 8, part = large->size / 3 * 8;
	struct ArcLayout l = { 8, 8, 2, half / 64, 64, { half, 0 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	bool there = arcTilesLoad(&hw.characters, text, &l);
	l.planes = 3, l.count = third / 64, l.plane[0] = 2 * third, l.plane[1] = third, l.plane[2] = 0;
	there = there && arcTilesLoad(&hw.ground, ground, &l);
	l.width = l.height = 32, l.count = part / 1024, l.step = 1024, l.plane[0] = 2 * part, l.plane[1] = part;
	for (unsigned i = 0; i < 32; i++) {
		l.x[i] = i / 8 * 64 + i % 8, l.y[i] = i / 8 * 256 + i % 8 * 8;
	}
	return there && arcTilesLoad(&hw.objects, large, &l) && hw.characters.count && hw.ground.count && hw.objects.count;
}

// The Japanese sets' program: bits 7, 5, 3 and 1 of a byte are turned over by where it is and by bits 7, 5, 3 and 1 themselves.
static void unscramble(uint8_t* rom, uint8_t* opcodes) {
	static const uint8_t data[2][8] = { { 0x0a, 0x0a, 0x22, 0x22, 0xaa, 0xaa, 0x82, 0x82 }, { 0xa0, 0xaa, 0x28, 0x22, 0xa0, 0xaa, 0x28, 0x22 } };
	static const uint8_t code[8][8] = {
		{ 0x8a, 0x8a, 0x02, 0x02, 0x8a, 0x8a, 0x02, 0x02 }, { 0x80, 0x80, 0x08, 0x08, 0xa8, 0xa8, 0x20, 0x20 },
		{ 0x8a, 0x8a, 0x02, 0x02, 0x8a, 0x8a, 0x02, 0x02 }, { 0x02, 0x08, 0x2a, 0x20, 0x20, 0x2a, 0x08, 0x02 },
		{ 0x88, 0x0a, 0x88, 0x0a, 0xaa, 0x28, 0xaa, 0x28 }, { 0x80, 0x80, 0x08, 0x08, 0xa8, 0xa8, 0x20, 0x20 },
		{ 0x88, 0x0a, 0x88, 0x0a, 0xaa, 0x28, 0xaa, 0x28 }, { 0x02, 0x08, 0x2a, 0x20, 0x20, 0x2a, 0x08, 0x02 },
	};
	for (unsigned at = 0; at < CODE; at++) {
		unsigned const byte = rom[at], half = byte & 0x80 ? ~byte : byte;
		unsigned const which = (half >> 5 & 1) << 2 | (half >> 3 & 1) << 1 | (half >> 1 & 1);
		rom[at] = (uint8_t) (byte ^ data[at & 1][which]);
		opcodes[at] = (uint8_t) (byte ^ code[(at >> 8 & 1) << 2 | (at >> 4 & 1) << 1 | (at & 1)][which]);
	}
}

static const struct Machine {
	const char* name;
	unsigned chip, has;  // the encrypted Z80's number, or 1 for the scramble above
} machines[] = {
	{ "zaxxon", 0, 0 }, { "szaxxon", 1, 0 }, { "szaxxone", 5013, 0 }, { "futspye", 5061, BOTH }, { "congo", 0, SECOND },
	{ "razmataze", 5098, USB | STRAIGHT | DIALS | BY_CODE }, { "ixion", 5013, USB | STRAIGHT | BEFORE | NEVER },
};

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "SW00", "SW01", "SW100", "COIN", "SERVICESW", "DSW02", "DSW03", "SW04", "SW0C", "DIAL.0", "DIAL.1" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const land = arcMemory("tilemap_dat"), *const proms = arcMemory("proms");
	const struct ArcMemory* const sound = arcMemory("audiocpu");
	const struct Machine* m = machines;
	const struct Machine* const end = machines + sizeof(machines) / sizeof(machines[0]);
	memset(&hw, 0, sizeof(hw));
	while (m < end && strcmp(m->name, arcGame.set->machine)) {
		m++;
	}
	hw.has = m < end ? m->has : 0;
	hw.opcodes = malloc(CODE);
	uint32_t const code = second() ? 0x8000 : CODE;
	bool right = m < end && hw.opcodes && program && program->size >= code && land && land->size >= 2 && !(land->size & (land->size - 1)) && proms && proms->size >= 0x200
		&& (!second() || (sound && sound->size >= 0x2000)) && tilesLoad();
	if (right && m->chip == 1) {
		unscramble(program->data, hw.opcodes);
	} else if (right && m->chip) {
		right = segacrptDecrypt(m->chip, program->data, hw.opcodes, CODE);
	}
	if (!right) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.land = land->data, hw.landMask = land->size / 2 - 1, hw.looks = proms->data + 0x100;
	colorsLoad(proms->data, 0x200);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = second() ? readSecond : readFirst, bus.writeOther = second() ? writeSecond : writeFirst, bus.in = nothing, bus.out = nowhere;
	arcZ80Map(&bus, 0x0000, (uint16_t) (code - 1), program->data, NULL);
	for (unsigned page = 0; m->chip && page < CODE >> 8; page++) {
		bus.fetch[page] = hw.opcodes + (page << 8);
	}
	if (second()) {
		arcZ80Map(&bus, 0x8000, 0x8FFF, board.ram, board.ram);
		for (unsigned at = 0xA000; at < 0xC000; at += 2 * MAP) {
			arcZ80Map(&bus, (uint16_t) at, (uint16_t) (at + MAP - 1), board.map, board.map);
			arcZ80Map(&bus, (uint16_t) (at + MAP), (uint16_t) (at + 2 * MAP - 1), board.looks, board.looks);
		}
		memset(&soundBus, 0, sizeof(soundBus));
		soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = nothing, soundBus.out = nowhere;
		soundBus.event = soundEvent, soundBus.acknowledge = soundAcknowledge;
		arcZ80Map(&soundBus, 0x0000, 0x1FFF, sound->data, NULL);
		for (unsigned at = 0x4000; at < 0x6000; at += SOUND_RAM) {
			arcZ80Map(&soundBus, (uint16_t) at, (uint16_t) (at + SOUND_RAM - 1), board.soundRam, board.soundRam);
		}
	} else {
		arcZ80Map(&bus, 0x6000, 0x6FFF, board.ram, board.ram);
		for (unsigned at = 0x8000; at < 0xA000; at += MAP) {
			arcZ80Map(&bus, (uint16_t) at, (uint16_t) (at + MAP - 1), board.map, board.map);
		}
		for (unsigned at = 0xA000; at < 0xC000; at += OBJECT_RAM) {
			arcZ80Map(&bus, (uint16_t) at, (uint16_t) (at + OBJECT_RAM - 1), board.objects, board.objects);
		}
	}

	hw.mix = hw.has & USB ? USB_MIX_HERTZ : second() ? NOISES_MIX : RECORDS_MIX;
	arcOutput.width = SPAN, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = hw.mix;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), second() ? 0x8000 : 0x6000 };
	arcWatched[1] = (struct ArcWork) { board.map, sizeof(board.map), second() ? 0xA000 : 0x8000 };
	arcWatched[2] = (struct ArcWork) { board.objects, sizeof(board.objects), second() ? 0 : 0xA000 };
	arcWatched[3] = (struct ArcWork) { board.looks, sizeof(board.looks), 0xA400 };  // (all zeros on the boards that have none)
	arcStatePart(&board, sizeof(board), stateLoaded);
	if (hw.has & USB) {
		hw.usb = segaUsbLoad(BASE_HERTZ);
	} else {
		arcStreamPart(&records);
		arcSamplesLoad(second() ? "congo" : "zaxxon", second() ? secondSounds : firstSounds, problem, size);
	}
	if (second()) {
		arcStreamPart(&noises[0]);
		arcStreamPart(&noises[1]);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	board.sound.event = CALL_CYCLES;
	for (unsigned n = 0; n < 2; n++) {
		snPower(&board.noise[n]);
		arcStreamSet(&noises[n], NOISES_MIX, NOISES_MIX, 1.0);
	}
	arcPpiReset(&board.ppi);
	arcSamplesPower(&board.samples);
	arcStreamSet(&records, hw.mix, hw.mix, 0.25);
	if (hw.usb) {
		segaUsbPower(hw.mix, 1.0);
	}
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	uint8_t const pushed = input(COIN) & 7, tested = input(SERVICESW) & 1;
	board.coins |= pushed & ~board.coinsWere & board.latch[0];  // (a slot whose latch the program holds clear takes nothing)
	board.cpu.nmi |= tested && !board.service;
	board.coinsWere = pushed, board.service = tested;
	board.cpu.irq |= called() && !board.late;
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	show();
	unsigned n;
	if (hw.usb) {
		segaUsbFrame(TICKS_FRAME);
		n = hw.usb->count - 1;
	} else {
		if (second()) {
			soundTo(TICKS_FRAME);
			noisesTo(TICKS_FRAME);
		}
		recordsTo(TICKS_FRAME);
		n = records.count - 1;
	}
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(hw.usb ? hw.usb : &records, sums, n);
	if (second()) {
		arcStreamMix(&noises[0], sums, n);
		arcStreamMix(&noises[1], sums, n);
		arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
		for (unsigned i = 0; i < 2; i++) {
			snFrame(&board.noise[i], arcClockFrame(&board.noiseClock[i], TICKS_FRAME));
		}
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcClockFrame(&board.mixClock, TICKS_FRAME);
	board.sampled = 0;
}

static void mode(void) {
}

const struct ArcBoard zaxxonBoard = { "Sega's 834-0214", load, unload, power, frame, mode };
