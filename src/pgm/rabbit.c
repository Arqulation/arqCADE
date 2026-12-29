/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's metro/rabbit.cpp (BSD-3-Clause). */

// The board VG5330: a 68EC020 and Imagetek's I5000, which makes the picture and the sound (i5000snd.c). Four maps that can each be shrunk and grown,
// sprites of 16 x 16 dots that are drawn into a large picture of their own, of which a window is shown shrunk or grown, and a copier for packed maps.
// The chip gathers what asks for an interrupt as Imagetek's earlier ones do: the program clears a cause by writing a 1 to it, and a mask holds others
// back. MAME has a random number there instead.

#include "rabbit.h"
#include "i5000snd.h"
#include "../eeprom.h"
#include "../simd.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 24000000, CHIP_HERTZ = 40000000, FRAMES = 60, BASE = 120000000, TICKS_FRAME = BASE / FRAMES, NEVER = INT32_MAX,
	WIDTH = 320, HEIGHT = 224, MIX_RATE = 48000, SAMPLES = MIX_RATE / FRAMES,
	MAPS = 4, MAP_COLUMNS = 128, MAP_ROWS = 32, MAP_WORDS = 2 * MAP_COLUMNS * MAP_ROWS, COLORS = 0x4000, RAM = 0x10000, SPRITES = 0x4000,
	SPRITE_LEVEL = 9, SPRITE_SPACE = 0x1000, SPRITE_HALF = 0x800000, WINDOW = 0x201, WINDOW_UNIT = 0x80,
	BLIT_MICROS = 500, BLANK_LEVEL = 6, BLIT_LEVEL = 4, BLANK_CAUSE = 0x08, BLIT_CAUSE = 0x20, BUSY = 0x80,
	PICTURE_ROM = 0x1000000, MAP_ROM = 0x600000,
};

static struct {
	struct Arc68020 cpu;
	struct ArcClock clock, soundClock;
	struct I5000Snd sound;
	uint16_t map[MAPS][MAP_WORDS];
	uint16_t sprites[SPRITES / 2], colors[2 * COLORS], ram[RAM / 2];
	uint32_t place[MAPS][6];        // each map's registers
	uint32_t window[7];             // the sprites'
	uint32_t copier[4];
	uint32_t random;                // MAME's
	int32_t copied;                 // when the copier is done, or NEVER
	uint16_t masked, asked;         // the chip's causes for an interrupt
	uint8_t blank, copy;            // the same as MAME has them: held until the 68EC020 takes them
	uint8_t late;
	uint8_t spare[1];
} board;
static struct Eeprom eeprom;
static struct {
	const uint8_t *pictures, *tiles;
	const uint32_t* port;
	uint32_t eepromBit;
	struct I5000Rom samples;
} hw;
static struct Arc68020Bus bus;
static struct ArcStream voices;
static uint16_t shown[WINDOW][WINDOW + 1];  // the window of the sprites' picture

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68020Now());
}

static void asks(void) {
	unsigned const causes = board.asked & ~board.masked;
	bool const blank = arcMameLike ? board.blank : causes & BLANK_CAUSE, copy = arcMameLike ? board.copy : causes & BLIT_CAUSE;
	board.cpu.irq = blank ? BLANK_LEVEL : copy ? BLIT_LEVEL : 0;
}

static void ask(unsigned cause) {
	board.asked |= (uint16_t) cause;
	board.blank |= cause == BLANK_CAUSE, board.copy |= cause == BLIT_CAUSE;
	asks();
}

static void acknowledge(int level) {
	if (level == BLANK_LEVEL) {
		board.blank = 0;
	} else {
		board.copy = 0;
	}
	asks();
}

// --- The copier ---

// It unpacks a part of a map from the pictures' ROM: pairs of a number and an order, 0 for so many words, 2 for one word so many times, 3 for the next
// row. It fills the maps' upper or lower halves.
static void copierRuns(void) {
	uint32_t at = (board.copier[0] & 0xFFFFF) << 1;
	unsigned const first = board.copier[1] >> 16 & 0xFF, map = board.copier[2] >> 13 & (MAPS - 1), half = board.copier[2] & 1;
	unsigned row = board.copier[1] & 0xFF, column = first;
	while (at < PICTURE_ROM - 0x400) {
		unsigned const count = hw.pictures[at], order = hw.pictures[at + 1];
		at += 2;
		if (order == 3) {
			column = first, row++;
		} else if (order == 0 && !count) {
			break;
		} else if (order == 0 || order == 2) {
			for (unsigned i = 0; i < count; i++) {
				if (row < MAP_ROWS) {  // (below lies nothing)
					board.map[map][2 * (row * MAP_COLUMNS + (column & (MAP_COLUMNS - 1))) + half] = (uint16_t) (hw.pictures[at + 1] << 8 | hw.pictures[at]);
				}
				column = (column + 1) & (MAP_COLUMNS - 1);
				at += order ? 0 : 2;
			}
			at += order;
		}
	}
	board.copied = (int32_t) (now() + (uint64_t) BASE * BLIT_MICROS / 1000000);
	arc68020Stop();
}

// --- The 68EC020's bus ---

static void put(uint32_t* to, uint32_t data, uint32_t mask) {
	*to = (*to & ~mask) | (data & mask);
}

static int32_t eepromNow(void) {
	return (int32_t) (now() / (BASE / 1000000));
}

static void soundTo(uint64_t ticks) {
	i5000sndTo(&board.sound, &hw.samples, arcCycles(&board.soundClock, ticks), &voices);
}

static uint32_t statusRead(void) {
	if (!arcMameLike) {
		return (uint32_t) board.masked << 16 | board.asked | (board.copied != NEVER ? BUSY : 0);
	}
	board.random = 1664525 * board.random + 1013904223;
	return board.random >> 16 | board.random << 16;
}

static uint32_t readOther(uint32_t at, uint32_t mask) {
	at &= 0xFFFFFC;
	if (at == 0x200000) {
		return (*hw.port & ~hw.eepromBit) | (eepromOut(&eeprom, eepromNow()) ? hw.eepromBit : 0);
	} else if (at == 0x400010) {
		return statusRead();
	} else if (at - 0x400900 < 0x100) {
		unsigned const n = (at & 0xFF) / 2;
		soundTo(now());
		return (mask >> 16 ? (uint32_t) i5000sndRead(&board.sound, n) << 16 : 0) | (mask & 0xFFFF ? i5000sndRead(&board.sound, n + 1) : 0);
	} else if (at - 0x440000 < 0x40000) {  // (the pictures' ROM, whose bank MAME doesn't know)
		const uint8_t* const from = hw.pictures + (at - 0x440000);
		return (uint32_t) from[3] << 24 | (uint32_t) from[2] << 16 | (uint32_t) from[1] << 8 | from[0];
	}
	return 0;
}

static void writeOther(uint32_t at, uint32_t data, uint32_t mask) {
	at &= 0xFFFFFC;
	uint32_t const chip = at - 0x400000;
	if (at == 0x200000 && mask == 0xFF000000) {
		eepromSet(&eeprom, data >> 26 & 1, data >> 25 & 1, data >> 24 & 1, eepromNow());
	} else if (chip == 0x10) {
		board.masked = (uint16_t) ((board.masked & ~(mask >> 16)) | (data & mask) >> 16);
		board.asked &= (uint16_t) ~(data & mask);
		asks();
	} else if (chip - 0x100 < 0x80 && (chip & 0x1F) < 0x18) {
		put(&board.place[chip >> 5 & 3][chip >> 2 & 7], data, mask);
	} else if (chip - 0x200 < sizeof(board.window)) {
		put(&board.window[(chip & 0x1F) / 4], data, mask);
	} else if (chip - 0x700 < sizeof(board.copier)) {
		put(&board.copier[(chip & 15) / 4], data, mask);
		if (chip == 0x70C) {
			copierRuns();
		}
	} else if (chip - 0x900 < 0x100) {
		soundTo(now());
		if (mask >> 16 == 0xFFFF) {
			i5000sndWrite(&board.sound, &hw.samples, (chip & 0xFF) / 2, (uint16_t) (data >> 16));
		}
		if ((mask & 0xFFFF) == 0xFFFF) {
			i5000sndWrite(&board.sound, &hw.samples, (chip & 0xFF) / 2 + 1, (uint16_t) data);
		}
	}
}

// --- The picture ---

// A line of a map. Each of its cells has a tile of 16 or of 256 colors: 16 x 16 dots, or 8 x 8 on the last map. The highest color of a tile is clear.
static inline uint32_t fourBytes(const uint8_t* from) {  // the first in the lowest
	return from[0] | (uint32_t) from[1] << 8 | (uint32_t) from[2] << 16 | (uint32_t) from[3] << 24;
}

static inline void eightOver(uint16_t* to, Dots seen, Dots dots) {
	dotsStore(to, dotsPick(seen, dots, dotsLoad(to)));
}

// A line of a map in its own size, eight dots at a time
static void plainLine(uint16_t* to, unsigned n, unsigned y, unsigned x) {
	unsigned const side = n == MAPS - 1 ? 8 : 16, width = MAP_COLUMNS * side, inside = x & 7;
	uint16_t room[WIDTH + 16];                       // 0 where it is clear: a map's colors begin at 2000
	for (unsigned at = 0; at < inside + WIDTH; at += 8) {
		unsigned const across = ((x & ~7u) + at) & (width - 1);
		const uint16_t* const entry = &board.map[n][2 * (y / side * MAP_COLUMNS + across / side)];
		unsigned const bank = entry[0] & 15, down = (entry[0] & 0x2000 ? ~y : y) & (side - 1);
		uint32_t const tile = entry[1] + (bank == 8 ? 0x10000u : bank == 12 ? 0x20000u : 0);
		bool const deep = entry[0] & 0x1000, flipX = entry[0] & 0x4000;
		uint32_t const bytes = side * side >> !deep, group = (across ^ (flipX ? side - 1 : 0)) & (side - 1) & ~7u;
		const uint8_t* const dots = hw.tiles + (tile * 32 & ~(bytes - 1)) + down * (side >> !deep) + (group >> !deep);
		unsigned const color = entry[0] >> 4 & 0xFF;
		if (deep) {
			Dots const pens = dotsTurned(dots, flipX);
			dotsStore(room + at, (Dots) (pens != 255) & (pens + (uint16_t) ((color & 15) * 256 + 0x2000)));
		} else {
			Dots const pens = dotsOf(fourBytes(dots), flipX);
			dotsStore(room + at, (Dots) (pens != 15) & (pens + (uint16_t) ((entry[0] & 0x8000 ? color & 0x3F : color) * 16 + 0x2000)));
		}
	}
	for (unsigned i = 0; i < WIDTH; i += 8) {
		Dots const dots = dotsLoad(room + inside + i);
		eightOver(to + i, (Dots) (dots != 0), dots);
	}
}

static void mapLine(uint16_t* to, unsigned n, int line) {
	const uint32_t* const r = board.place[n];
	bool const small = n == MAPS - 1;
	unsigned const side = small ? 8 : 16, width = MAP_COLUMNS * side, height = MAP_ROWS * side;
	uint32_t const step = (r[3] & 0xFFF) << 5;
	uint32_t x = (r[1] & 0xFFFF) << 12;
	unsigned const y = (((r[1] >> 16) << 12) + (uint32_t) line * ((r[4] >> 16 & 0xFFF) << 5)) >> 16 & (height - 1);
	if (step == 0x10000) {
		plainLine(to, n, y, x >> 16);
		return;
	}
	unsigned cell = ~0u, color = 0, flipX = 0;
	const uint8_t* dots = NULL;
	bool deep = false;
	for (unsigned i = 0; i < WIDTH; i++, x += step) {
		unsigned const across = x >> 16 & (width - 1);
		if (across / side != cell) {
			cell = across / side;
			const uint16_t* const entry = &board.map[n][2 * (y / side * MAP_COLUMNS + cell)];
			unsigned const bank = entry[0] & 15, down = (entry[0] & 0x2000 ? ~y : y) & (side - 1);
			uint32_t const tile = entry[1] + (bank == 8 ? 0x10000u : bank == 12 ? 0x20000u : 0);
			deep = entry[0] & 0x1000, flipX = entry[0] & 0x4000 ? side - 1 : 0;
			color = entry[0] >> 4 & 0xFF;
			color = deep ? (color & 15) * 256 + 0x2000 : (entry[0] & 0x8000 ? color & 0x3F : color) * 16 + 0x2000;
			uint32_t const bytes = side * side >> !deep;
			dots = hw.tiles + (tile * 32 & ~(bytes - 1)) + down * (side >> !deep);
		}
		unsigned const dot = (across & (side - 1)) ^ flipX, pen = deep ? dots[dot] : dots[dot >> 1] >> (dot & 1) * 4 & 15;
		if (pen != (deep ? 255 : 15)) {
			to[i] = (uint16_t) (color + pen);
		}
	}
}

// What the window shows of the sprites' picture. The first of the list lies above the others.
static void spritesDraw(unsigned startX, unsigned startY, unsigned columns, unsigned rows) {
	unsigned count = board.window[5] >> 16 & 0xFFF;
	count = count < SPRITES / 8 ? count : SPRITES / 8;
	for (unsigned i = 0; i < rows; i++) {
		memset(shown[i], 0, columns * sizeof(shown[0][0]));
	}
	while (count--) {
		const uint16_t* const s = &board.sprites[4 * count];
		int const x = (int) ((s[1] & 0xFFF) ^ 0x800) - 0x800 + 24, y = (int) (s[0] & 0xFFF) - 24;
		const uint8_t* const tile = hw.pictures + ((uint32_t) (s[2] & 1) << 16 | s[3]) * 64;
		unsigned const color = (s[2] >> 4 & 0xFF) * 16;
		for (int down = 0; down < 16; down++) {
			unsigned const row = ((unsigned) (y + down) - startY) & (SPRITE_SPACE - 1);
			if (y + down < 0 || y + down >= SPRITE_SPACE || row >= rows) {
				continue;
			}
			const uint8_t* const line = tile + (s[1] & 0x4000 ? 15 - down : down) * 4;
			for (int across = 0; across < 16; across++) {
				unsigned const left = ((unsigned) (x + across) - startX) & (SPRITE_SPACE - 1);
				if (!(across & 7) && x + across >= 0 && left + 8 <= columns) {
					bool const turned = s[1] & 0x8000;
					const uint8_t* const at = line + ((across < 8) == turned ? SPRITE_HALF : 0);
					uint32_t const pairs = at[1] | (uint32_t) at[0] << 8 | (uint32_t) at[3] << 16 | (uint32_t) at[2] << 24;
					if (pairs != UINT32_MAX) {
						Dots const pens = dotsOf((pairs >> 4 & 0x0F0F0F0F) | (pairs & 0x0F0F0F0F) << 4, !turned);
						eightOver(&shown[row][left], (Dots) (pens != 15), pens + (uint16_t) color);
					}
					across += 7;
					continue;
				}
				unsigned const column = ((unsigned) (x + across) - startX) & (SPRITE_SPACE - 1), dot = (unsigned) (s[1] & 0x8000 ? across : 15 - across);
				if (x + across < 0 || column >= columns) {
					continue;
				}
				unsigned const pen = line[(dot < 8 ? SPRITE_HALF : 0) + ((dot >> 1 & 3) ^ 1)] >> (dot & 1 ? 0 : 4) & 15;
				if (pen != 15) {
					shown[row][column] = (uint16_t) (color + pen);
				}
			}
		}
	}
}

static struct {
	unsigned columns, rows;
	uint32_t wide, high;            // in 1/128 dots
	uint32_t across, down;          // the picture's dots for one of the window's, in 2^-16
} window;

static void windowSet(void) {
	unsigned const grown = (board.window[1] & 0x1FF) >> 1;  // (how far it is shrunk or grown, for its middle to stay where it is)
	uint32_t const wide = (board.window[2] & 0xFFFF) + WINDOW_UNIT, high = (board.window[3] & 0xFFFF) + WINDOW_UNIT;
	window.wide = wide, window.high = high;
	window.columns = (wide + WINDOW_UNIT - 1) / WINDOW_UNIT, window.rows = (high + WINDOW_UNIT - 1) / WINDOW_UNIT;
	window.across = ((uint32_t) (WIDTH * WINDOW_UNIT) << 16) / wide, window.down = ((uint32_t) (HEIGHT * WINDOW_UNIT) << 16) / high;
	spritesDraw((board.window[0] & 0xFFF) - grown, (board.window[1] >> 16 & 0xFFF) - grown, window.columns, window.rows);
}

static uint16_t windowColumns[WIDTH];              // which of the window's each of the screen's is

static void windowLine(uint16_t* to, int line) {
	if (!arcMameLike) {
		const uint16_t* const from = shown[(uint32_t) line * window.high / (HEIGHT * WINDOW_UNIT)];
		for (unsigned i = 0; i < WIDTH && window.wide == WIDTH * WINDOW_UNIT; i += 8) {  // (in its own size)
			Dots const dots = dotsLoad(from + i);
			eightOver(to + i, (Dots) (dots != 0), dots);
		}
		for (unsigned i = 0; i < WIDTH && window.wide != WIDTH * WINDOW_UNIT; i++) {
			unsigned const dot = from[windowColumns[i]];
			to[i] = dot ? (uint16_t) dot : to[i];
		}
		return;
	}
	// (MAME puts each of the window's dots where it belongs: of those that meet the last one stays, and a grown window has gaps)
	for (unsigned row = (unsigned) (((uint64_t) line << 16) / window.down); row < window.rows && (int) (row * window.down >> 16) <= line; row++) {
		for (unsigned i = 0; i < window.columns && (int) (row * window.down >> 16) == line; i++) {
			unsigned const x = i * window.across >> 16;
			if (shown[row][i] && x < WIDTH) {
				to[x] = shown[row][i];
			}
		}
	}
}

static void pictureDraw(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint32_t colors[COLORS];
	uint16_t dots[WIDTH];
	for (unsigned i = 0; i < COLORS; i++) {  // (green, red, blue)
		unsigned const green = board.colors[2 * i] & 0xFF, others = board.colors[2 * i + 1];
		colors[i] = (uint32_t) (others & 0xFF00) << 8 | green << 8 | (others & 0xFF);
	}
	windowSet();
	for (unsigned i = 0; i < WIDTH; i++) {
		windowColumns[i] = (uint16_t) (i * window.wide / (WIDTH * WINDOW_UNIT));
	}
	for (int line = 0; line < HEIGHT; line++) {
		uint32_t* const to = arcPicture + line * WIDTH;
		memset(dots, 0, sizeof(dots));
		for (unsigned level = 15; level; level--) {
			for (unsigned n = MAPS; n--;) {
				if ((board.place[n][0] >> 24 & 15) == level) {
					mapLine(dots, n, line);
				}
			}
			if (level == SPRITE_LEVEL) {
				windowLine(dots, line);
			}
		}
		for (unsigned i = 0; i < WIDTH; i++) {
			to[i] = dots[i] ? colors[dots[i]] : 0;  // (black where nothing is: every map begins at 2000)
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) HERTZ * arcCpuPercent / 100, BASE);
	arcClockRate(&board.soundClock, CHIP_HERTZ, (uint64_t) BASE * I5000_SAMPLE);
}

static void stateLoaded(void) {
	clocksSet();
	arc68020Loaded(&board.cpu);
	i5000sndLoaded(&board.sound, &hw.samples);
	arcStreamLoaded(&voices);
	board.copied = board.copied < 0 ? 0 : board.copied;
	board.blank &= 1, board.copy &= 1, board.late &= 1;
}

static void eepromsLoaded(void) {
	eepromLoaded(&eeprom);
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory *const program = arcMemory("maincpu"), *const pictures = arcMemory("gfx1"), *const tiles = arcMemory("gfx2");
	const struct ArcMemory *const samples = arcMemory("i5000snd"), *const before = arcMemory("eeprom");
	struct ArcPortLine line;
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x200000 || !pictures || pictures->size < PICTURE_ROM || !tiles || tiles->size < MAP_ROM || !samples ||
			samples->size < 0x400000) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.pictures = pictures->data, hw.tiles = tiles->data;
	hw.samples = (struct I5000Rom) { samples->data, (uint32_t) samples->size / 2 };
	hw.port = arcPort("INPUTS"), hw.eepromBit = arcPortLines("INPUTS", &line, 1) ? line.mask : 0;

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	arcWordsToHost(program->data, program->size);
	arc68020Map(&bus, 0x000000, 0x1FFFFF, program->data, NULL);
	for (uint32_t i = 0; i < MAPS; i++) {
		arc68020Map(&bus, 0x480000 + i * sizeof(board.map[0]), 0x480000 + (i + 1) * sizeof(board.map[0]) - 1, board.map[i], board.map[i]);
	}
	arc68020Map(&bus, 0x494000, 0x497FFF, board.sprites, board.sprites);
	arc68020Map(&bus, 0x4A0000, 0x4AFFFF, board.colors, board.colors);
	arc68020Map(&bus, 0xFF0000, 0xFFFFFF, board.ram, board.ram);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = FRAMES;
	arcOutput.soundRate = MIX_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(board.ram), sizeof(board.ram), 0xFF0000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.map, sizeof(board.map), 0x480000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.sprites, sizeof(board.sprites), 0x494000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.colors, sizeof(board.colors), 0x4A0000 };
	arcKept = (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };
	memset(eeprom.data, 0xFF, sizeof(eeprom.data));
	if (before && before->size == sizeof(eeprom.data)) {
		memcpy(eeprom.data, before->data, sizeof(eeprom.data));
	}
	arcStatePart(&eeprom, sizeof(eeprom), eepromsLoaded);
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&voices);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc68020Power(&board.cpu, &bus);
	i5000sndPower(&board.sound, &hw.samples);
	arcStreamSet(&voices, (double) CHIP_HERTZ / I5000_SAMPLE, MIX_RATE, 1.0 / 16);
	eepromPower(&eeprom, EEPROM_WORDS);
	board.random = 0x9D14ABD7, board.masked = 0xFFFF, board.copied = NEVER;
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * SAMPLES];
	clocksSet();
	if (!board.late) {
		ask(BLANK_CAUSE);
	}
	board.late = 0;
	for (int32_t at = 0; at < TICKS_FRAME;) {
		int32_t const next = board.copied < TICKS_FRAME ? board.copied : TICKS_FRAME;
		int64_t const cycles = arcCycles(&board.clock, (uint64_t) next);
		arc68020Run(&board.cpu, &bus, cycles);
		if (board.cpu.clock < cycles) {  // (the copier was started)
			continue;
		}
		at = next;
		if (at >= board.copied) {
			board.copied = NEVER;
			ask(BLIT_CAUSE);
		}
	}
	pictureDraw();
	soundTo(TICKS_FRAME);
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&voices, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);
	i5000sndFrame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
	arc68020Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	board.copied -= board.copied == NEVER ? 0 : TICKS_FRAME;
	eepromFrame(&eeprom, 1000000 / FRAMES);
}

static void mode(void) {
}

const struct ArcBoard rabbitBoard = { "Metro's board with a 68EC020 and Imagetek's I5000", load, unload, power, frame, mode };
