/* Copyright (c) David Haywood, Paul Priest
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nmk/macrossp.cpp (BSD-3-Clause). */

// Banpresto's BP964 and BP965 of 1996 and 1997 (macrossp, quizmoon), with NMK's custom chips: a 68EC020, three maps that can be stretched line by line and one
// of text, stretched sprites that may let half of what is behind them through, 256 colors a tile; the sound of a 68000 with an ES5506.

#include "macrossp.h"
#include "../es5506.h"
#include "plain.h"
#include "../simd.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 384, LINES = 256, LINE = 1600, FRAMES = 60, FRAME = LINES * LINE, CLOCK = 25000000, SOUND = 16000000,
	COLORS = 0x1000, MAPS = 3, TEXT = 3, CELLS = 0x2000, SPRITE = 6, LIST = 0x400 * SPRITE, COUNTER = 0xF10000, HANDS_OVER = 1250,
	STRETCHED = 0x68, MIDDLE_X = 184, MIDDLE_Y = 120, WORDS = 0x200000, BRIGHTEST = 40, DARKEST = 252,
};

static struct {
	const uint8_t *sprites, *tiles[MAPS];   // a byte a dot already
	uint32_t spriteCount, tileCount[MAPS];
	struct ArcTiles text;
	struct Es5506Rom voices[ES5506_ROMS];
	struct Arc68kBus bus;
	const uint32_t *inputs, *switches;
	uint16_t height;
	bool counts;                            // MAME leaves out the loop in which its program waits
} hw;
static struct {
	uint16_t ram[0x10000], list[LIST], cells[MAPS + 1][CELLS], lines[MAPS + 1][0x100], places[MAPS + 1][6], color[2 * COLORS];
	uint16_t taken[2][LIST];                // the lists of the last blank and of the one before, which is drawn
	uint16_t command;
	uint8_t waits, odd;                     // the command hasn't been taken yet; a bit that changes with each look at the answer
	uint8_t shade;                          // FF until the picture is darkened
	uint8_t spare[3];
} board;
static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	struct Es5506 chip;
	uint16_t ram[0x4000];
	int64_t at;                             // of the next sample, in the clocks that the 68000 and the chip share
} side;
static struct ArcStream notes;

// --- The sound ---

static void rateSet(void) {
	arcStreamRate(&notes, (double) SOUND / es5506Clocks(&side.chip), arcOutput.soundRate);
}

static void voicesTo(int64_t now) {
	for (; side.at <= now; side.at += es5506Clocks(&side.chip)) {
		int32_t out[2 * ES5506_PAIRS], left = 0, right = 0;
		es5506Sample(&side.chip, hw.voices, out);
		for (unsigned i = 0; i < 2 * ES5506_PAIRS; i += 2) {
			left += out[i], right += out[i + 1];
		}
		arcStreamAdd(&notes, left, right);
	}
}

static uint16_t soundRead(uint32_t address, uint16_t mask) {
	if (address >= 0x400000 && address < 0x400080 && mask & 0xFF) {
		voicesTo(arc68kNow());
		return es5506Read(&side.chip, address >> 1 & 63, 0);
	}
	if (address == 0x600000) {
		board.waits = 0;
		return board.command;
	}
	return 0;
}

static void soundWrite(uint32_t address, uint16_t data, uint16_t mask) {
	if (address >= 0x400000 && address < 0x400080 && mask & 0xFF) {
		uint8_t const active = side.chip.active;
		voicesTo(arc68kNow());
		es5506Write(&side.chip, address >> 1 & 63, (uint8_t) data);
		if (side.chip.active != active) {
			rateSet();
		}
	}
}

static void soundTaken(int level) {
	(void) level;
	arc68kIrq(&side.cpu, 0);
}

static void soundTo(uint32_t ticks) {
	int64_t const until = arcCycles(&side.clock, ticks);
	while (side.cpu.clock < until) {
		arc68kRun(&side.cpu, &hw.bus, until);
	}
}

static void soundFrame(uint32_t ticks, int32_t* sums, unsigned n) {
	voicesTo(arcCycles(&side.clock, ticks));
	arcStreamMix(&notes, sums, n);
	int64_t const passed = arcClockFrame(&side.clock, ticks);
	arc68kFrame(&side.cpu, passed);
	side.at -= passed;
}

// --- The main processor ---

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	if (address >> 12 == COUNTER >> 12) {
		return board.ram[(address & 0x1FFFF) / 2];
	}
	switch (address) {
	case 0xB00000: return (uint16_t) (*hw.inputs >> 16);
	case 0xB00002: return (uint16_t) *hw.inputs;
	case 0xB00006:
		soundTo((uint32_t) plainNow());
		board.odd ^= 1;
		return (uint16_t) (board.waits << 1 | board.odd);
	case 0xB0000C: return (uint16_t) (*hw.switches >> 16);
	case 0xB0000E: return (uint16_t) *hw.switches;
	default: return 0;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	uint32_t const now = (uint32_t) plainNow();
	if (address >> 12 == COUNTER >> 12) {
		uint16_t* const word = &board.ram[(address & 0x1FFFF) / 2];
		if (hw.counts && address == 0xF1015A && data == (uint16_t) (*word + 1) && now < FRAME) {
			arc68020Wait((unsigned) ((uint64_t) (FRAME - now) * CLOCK / (FRAMES * FRAME)) + 4);  // to the next blank, whose interrupt has to come before the comparison behind this
		}
		plainPut(word, data, mask);
	} else if (address == 0xB00012) {
		board.shade = data >> 8 == 0xFF ? board.shade : (uint8_t) (data >> 8);
	} else if (address == 0xC00000) {
		soundTo(now);
		board.command = data, board.waits = 1;
		arc68kIrq(&side.cpu, 2);
		if (arcMameLike) {
			arc68020Wait(HANDS_OVER);        // (MAME has the main processor stand still for 50 us)
		}
	}
}

// --- The picture ---

static uint32_t colors[COLORS + 1];         // the last: where nothing is
static uint16_t seen[WIDTH * LINES];        // the maps and the text, as numbers of colors
static uint8_t marks[WIDTH * LINES];        // by which of the maps' priorities a dot is covered: a bit each, and FF where a sprite has been

// Where MAME takes any color, as nobody knows what the hardware does, this takes the first
static unsigned colorOf(unsigned mode, uint32_t attribute) {
	return mode == 0x800 ? (attribute >> 15 & 0x1C) : mode == 0x400 ? (attribute >> 17 & 31) : 0;
}

static void mapLine(unsigned map, unsigned y, uint8_t mark) {
	const uint16_t *const place = board.places[map], *const cells = board.cells[map];
	uint16_t* const to = seen + (size_t) y * WIDTH;
	uint32_t x = (uint32_t) (place[1] & 0x3FF) << 16, down = (uint32_t) (place[0] & 0x3FF) << 16, step = 0x10000;
	if (place[4] >> 12 == 14) {              // stretched around the middle of the picture: 40 is the size that it has
		uint32_t const stepDown = (uint32_t) (place[4] & 0x1FF) << 10;
		step = (uint32_t) board.lines[map][y] << 10;
		x -= MIDDLE_X * (step - 0x10000), down += y * stepDown - MIDDLE_Y * (stepDown - 0x10000);
	} else {
		down += y << 16;
	}
	unsigned const row = down >> 20 & 63, line = down >> 16 & 15;
	uint8_t* const covered = marks + (size_t) y * WIDTH;
	for (unsigned i = 0; i < WIDTH; ) {      // a cell of the map after another
		unsigned const column = x >> 20 & 63;
		const uint16_t* const cell = cells + (row * 64 + column) * 2;
		const uint8_t* const dots = hw.tiles[map] + (size_t) (cell[1] % hw.tileCount[map]) * 256 + (line ^ (cell[0] & 0x8000 ? 15 : 0)) * 16;
		unsigned const turned = cell[0] & 0x4000 ? 15 : 0, first = 0x800 + colorOf(place[1] & 0xC00, (uint32_t) cell[0] << 16) * 64;
		do {
			if (step == 0x10000 && !(x >> 16 & 7) && i + 8 <= WIDTH) {  // in its own size: eight dots at once
				uint64_t eight;
				memcpy(&eight, dots + (((x >> 16 & 15) ^ turned) & 8), sizeof(eight));
				if (eight) {
					Dots const pens = dotsBytes(turned ? __builtin_bswap64(eight) : eight), solid = (Dots) (pens != 0);
					dotsStore(to + i, dotsPick(solid, (pens + (uint16_t) first) & (COLORS - 1), dotsLoad(to + i)));
					dotsMark(covered + i, solid & mark);
				}
				i += 8, x += 8 * step;
				continue;
			}
			uint8_t const pen = dots[(x >> 16 & 15) ^ turned];
			if (pen) {
				to[i] = (uint16_t) ((first + pen) % COLORS);
				covered[i] |= mark;
			}
			i++, x += step;
		} while (i < WIDTH && (x >> 20 & 63) == column);
	}
}

static void textDraw(void) {
	static uint16_t dots[WIDTH * LINES], pens[16];
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = hw.height };
	arcCanvasStart(&c, ARC_CLEAR);
	for (int row = 0; row < hw.height / 16; row++) {
		for (int column = 0; column < WIDTH / 16; column++) {
			const uint16_t* const cell = board.cells[TEXT] + (row * 64 + column) * 2;
			for (unsigned i = 1; i < 16; i++) {
				pens[i] = (uint16_t) ((0x800 + (cell[0] >> 1 & 127) * 16 + i) % COLORS);
			}
			pens[0] = ARC_CLEAR;
			arcDraw(&c, &hw.text, cell[1], pens, false, false, column * 16, row * 16);
		}
	}
	for (int i = 0; i < WIDTH * hw.height; i += 8) {
		Dots const now = dotsLoad(dots + i), solid = (Dots) (now != (uint16_t) ARC_CLEAR);
		dotsStore(seen + i, dotsPick(solid, now, dotsLoad(seen + i)));
		dotsMark(marks + i, solid & 8);
	}
}

static uint32_t halfOf(uint32_t a, uint32_t b) {
	return (a & 0xFEFEFE) / 2 + (b & 0xFEFEFE) / 2 + (a & b & 0x010101);
}

enum { MOST = 65 };                         // dots of a tile on the screen, at a sprite's largest
struct Look {                               // how the tiles of a sprite are drawn
	const uint32_t* colors;
	int width, height;                       // on the screen
	uint8_t across[MOST], down[MOST];        // the tile's dot for each of these
	uint8_t under;                           // the marks that hide it
	bool half;
};

static inline void eightPut(const struct Look* l, int at, Dots pens) {
	Dots const solid = (Dots) (pens != 0), open = solid & (Dots) ((dotsWide(marks + at) & l->under) == 0);
	uint16_t which[8];
	uint64_t any[2];
	dotsMark(marks + at, solid & 0xFF);      // (no other sprite is seen there, even where this one is hidden)
	memcpy(any, &open, sizeof(any));
	if (any[0] | any[1]) {
		dotsStore(which, pens & open);
		for (int i = 0; i < 8; i++) {
			uint32_t const under = arcPicture[at + i], color = l->colors[which[i]];
			arcPicture[at + i] = !which[i] ? under : l->half ? halfOf(under, color) : color;
		}
	}
}

static void tileDraw(const struct Look* l, uint32_t tile, int left, int top) {
	const uint8_t* const dots = hw.sprites + (size_t) (tile % hw.spriteCount) * 256;
	int const from = left < 0 ? -left : 0, count = (left + l->width < WIDTH ? l->width : WIDTH - left) - from;
	const uint8_t* const across = l->across + (from < MOST ? from : 0);
	for (int y = top < 0 ? -top : 0; y < l->height && top + y < hw.height; y++) {
		const uint8_t* const row = dots + l->down[y] * 16;
		int const at = (top + y) * WIDTH + left + from;
		for (int i = 0; i < count; i++) {
			if (i + 8 <= count) {
				uint64_t eight;
				if (l->width == 16 && !((from + i) & 7)) {  // in its own size
					memcpy(&eight, row + (across[i] & 8), sizeof(eight));
					eight = across[i] & 7 ? __builtin_bswap64(eight) : eight;
				} else {
					uint8_t const pens[8] = { row[across[i]], row[across[i + 1]], row[across[i + 2]], row[across[i + 3]], row[across[i + 4]],
						row[across[i + 5]], row[across[i + 6]], row[across[i + 7]] };
					memcpy(&eight, pens, sizeof(eight));
				}
				if (eight) {
					eightPut(l, at + i, dotsBytes(eight));
				}
				i += 7;
				continue;
			}
			uint8_t const pen = row[across[i]];
			if (pen) {
				if (!(marks[at + i] & l->under)) {
					arcPicture[at + i] = l->half ? halfOf(arcPicture[at + i], l->colors[pen]) : l->colors[pen];
				}
				marks[at + i] = 0xFF;        // (no other sprite is seen there, even where this one is hidden)
			}
		}
	}
}

static int sizeOf(int zoom) {               // of a tile; one that is made smaller gets a little more, so that no seams are left
	return ((zoom << 8) + (zoom < 0x100 ? 0x600 : 0)) * 16 + 0x8000;
}

static void spriteDraw(const uint16_t* s) {
	int const wide = s[1] >> 10 & 15, high = s[0] >> 10 & 15, zoomX = s[3] & 0x3FF, zoomY = s[2] & 0x3FF;
	int const x = (s[1] & 0x3FF) - (s[1] & 0x200) * 2, y = (s[0] & 0x3FF) - (s[0] & 0x200) * 2;
	unsigned const mode = s[1] >> 14, first = mode == 2 ? s[4] >> 1 & 0x1C : mode == 1 ? s[4] >> 3 & 31 : 0;
	struct Look look = { .colors = colors + first * 64, .width = sizeOf(zoomX) >> 16, .height = sizeOf(zoomY) >> 16, .under = (uint8_t) (0xF << (s[4] >> 10 & 3)),
		.half = s[4] & 0x2000 };
	bool const flipX = s[4] & 0x4000, flipY = s[4] & 0x8000;
	if (!look.width || !look.height) {
		return;
	}
	int const stepX = 0x100000 / look.width, stepY = 0x100000 / look.height;  // dots of the tile, in 2^-16
	for (int i = 0; i < look.width; i++) {
		look.across[i] = (uint8_t) ((flipX ? look.width - 1 - i : i) * stepX >> 16);
	}
	for (int i = 0; i < look.height; i++) {
		look.down[i] = (uint8_t) ((flipY ? look.height - 1 - i : i) * stepY >> 16);
	}
	for (int row = 0, n = 0; row <= high; row++) {
		for (int column = 0; column <= wide; column++, n++) {
			int const across = (flipX ? wide - column : column) * zoomX * 16, down = (flipY ? high - row : row) * zoomY * 16;
			tileDraw(&look, s[5] + (uint32_t) n, x + (across >> 8), y + (down >> 8));
		}
	}
}

static void draw(void) {
	unsigned const dark = board.shade <= BRIGHTEST || board.shade > DARKEST ? 0 : (unsigned) (board.shade - BRIGHTEST) * 255 / (DARKEST - BRIGHTEST);
	unsigned const light = arcMameLike ? 255 : 255 - dark;  // (MAME darkens only what it shows on a screen, not its pictures)
	uint8_t levels[256];
	for (unsigned i = 0; i < 256; i++) {
		levels[i] = (uint8_t) (i * light / 255);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const red = board.color[2 * i] >> 8, green = board.color[2 * i] & 0xFF, blue = board.color[2 * i + 1] >> 8;
		colors[i] = (uint32_t) levels[red] << 16 | (uint32_t) levels[green] << 8 | levels[blue];
	}
	for (int i = 0; i < WIDTH * hw.height; i++) {
		seen[i] = COLORS;
	}
	memset(marks, 0, sizeof(marks));
	for (unsigned level = 0; level < 4; level++) {
		for (unsigned map = MAPS; map--;) {  // (of two maps of the same priority the first is in front)
			if (board.places[map][1] >> 14 == level) {
				for (unsigned y = 0; y < hw.height; y++) {
					mapLine(map, y, (uint8_t) (1 << level));
				}
			}
		}
	}
	textDraw();
	for (int i = 0; i < WIDTH * hw.height; i++) {
		arcPicture[i] = colors[seen[i]];
	}
	for (unsigned i = LIST; i; i -= SPRITE) {  // where two of them meet, the last one of the list is seen
		spriteDraw(board.taken[1] + i - SPRITE);
	}
}

static void blank(void) {
	memcpy(board.taken[1], board.taken[0], sizeof(board.taken[0]));
	memcpy(board.taken[0], board.list, sizeof(board.taken[0]));
}

// --- Loading ---

static bool memoriesLoad(void) {
	static const char* const tags[MAPS] = { "bgtiles0", "bgtiles1", "bgtiles2" };
	static const char* const voices[2] = { "ensoniq.0", "ensoniq.2" };
	const struct ArcMemory *const sprites = arcMemory("sprites"), *const text = arcMemory("fgtiles");
	struct ArcMemory* const program = arcMemory("audiocpu");
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 4, .count = text ? (uint32_t) text->size / 128 : 0, .step = 1024, .plane = { 0, 1, 2, 3 } };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = i * 4, l.y[i] = i * 64;
	}
	if (!sprites || sprites->size < 256 || !text || !program || program->size < 0x100000 || !arcTilesLoad(&hw.text, text, &l)) {
		return false;
	}
	hw.sprites = sprites->data, hw.spriteCount = (uint32_t) sprites->size / 256;
	for (unsigned n = 0; n < MAPS; n++) {
		const struct ArcMemory* const from = arcMemory(tags[n]);
		if (!from || from->size < 256) {
			return false;
		}
		hw.tiles[n] = from->data, hw.tileCount[n] = (uint32_t) from->size / 256;
	}
	for (unsigned n = 0; n < 2; n++) {       // (either has two of the chip's four megaword pairs)
		struct ArcMemory* const from = arcMemory(voices[n]);
		if (from) {
			arcWordsToHost(from->data, from->size);
			uint32_t const words = (uint32_t) from->size / 2, low = words < WORDS ? words : WORDS;
			hw.voices[2 * n] = (struct Es5506Rom) { (const uint16_t*) (const void*) from->data, low };
			hw.voices[2 * n + 1] = (struct Es5506Rom) { (const uint16_t*) (const void*) from->data + low, words - low < WORDS ? words - low : WORDS };
		} else if (!n) {
			return false;
		}
	}
	arcWordsToHost(program->data, program->size);
	arc68kMap(&hw.bus, 0x000000, 0x0FFFFF, program->data, NULL);
	arc68kMap(&hw.bus, 0x200000, 0x207FFF, side.ram, side.ram);
	hw.bus.readOther = soundRead, hw.bus.writeOther = soundWrite, hw.bus.acknowledge = soundTaken;
	return true;
}

static void stateLoaded(void) {
	plainLoaded();
	board.waits &= 1, board.odd &= 1;
	side.clock.hertz = SOUND, side.clock.base = FRAMES * FRAME;
	side.clock.rest %= side.clock.base;
	arc68kLoaded(&side.cpu);
	es5506Loaded(&side.chip);
	int64_t const most = 2 * ES5506_CLOCKS * 32;
	side.at = side.at < -most ? -most : side.at > most ? most : side.at;
	rateSet();
	arcStreamLoaded(&notes);
}

static void unload(void) {
	arcTilesFree(&hw.text);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	bool const quiz = !strcmp(arcGame.set->machine, "quizmoon");
	memset(&hw, 0, sizeof(hw));
	hw.height = quiz ? 224 : 240;
	hw.inputs = arcPort("INPUTS"), hw.switches = arcPort("DSW");
	hw.counts = arcMameLike && !strcmp(arcGame.set->init, "macrossp");
	struct Plain with = {                       // (60 frames a second are MAME's guess; the board's lines were measured at 15.83 kHz)
		.m68020 = true, .hertz = CLOCK, .ticks = FRAMES * FRAME, .line = LINE, .lines = LINES, .bottom = hw.height, .width = WIDTH, .height = hw.height,
		.rom = 0x400000, .asks = { { hw.height, 3 } }, .read = readOther, .write = writeOther, .others = soundTo, .draw = draw, .blank = blank, .mix = soundFrame,
		.side = { .rate = SOUND / (ES5506_CLOCKS * 32) },
		.ram = { { 0xF00000, hw.counts ? 0x10000 : sizeof(board.ram), board.ram }, { 0xF11000, 0xF000, board.ram + 0x11000 / 2 }, { 0x800000, sizeof(board.list), board.list },
			{ 0xA00000, sizeof(board.color), board.color } },
	};
	for (unsigned n = 0; n <= MAPS; n++) {
		uint32_t const at = 0x900000 + n * 0x8000;
		with.ram[4 + n] = (struct PlainRam) { at, sizeof(board.cells[n]), board.cells[n] };
		with.ram[8 + n] = (struct PlainRam) { at + 0x4200, sizeof(board.lines[n]), board.lines[n] };
		with.ram[12 + n] = (struct PlainRam) { at + 0x5000, sizeof(board.places[n]), board.places[n] };
	}
	if ((!quiz && strcmp(arcGame.set->machine, "macrossp")) || !memoriesLoad() || !plainLoad(&with)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	arcWork = (struct ArcWork) { ARC_BIG(board.ram), sizeof(board.ram), 0xF00000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.list, sizeof(board.list), 0x800000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.cells, sizeof(board.cells), 0x900000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.lines, sizeof(board.lines), 0x904200 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.places, sizeof(board.places), 0x905000 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0xA00000 };
	arcStatePart(&side, sizeof(side), NULL);
	arcStreamPart(&notes);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(&side, 0, sizeof(side));
	board.shade = 0xFF;
	plainPower();
	arcClockSet(&side.clock, SOUND, FRAMES * FRAME);
	es5506Power(&side.chip);
	arcStreamSet(&notes, (double) SOUND / es5506Clocks(&side.chip), arcOutput.soundRate, 1.6 / 16);
	arc68kPower(&side.cpu, &hw.bus);
}

static void mode(void) {
}

const struct ArcBoard macrosspBoard = { "Banpresto's BP964", load, unload, power, plainFrame, mode };
