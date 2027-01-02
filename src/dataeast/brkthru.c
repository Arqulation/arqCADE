/* Copyright (c) Phil Stroffolino, Ernesto Corvi, Bryan McPhail, Nicola Salmoria, Stephane Humbert, Angelo Salese, Pierpaolo Prazzoli, Tomasz Slanina,
 *               David Haywood, Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/brkthru.cpp, dataeast/sidepckt.cpp, dataeast/exprraid.cpp, dataeast/shootout.cpp, dataeast/pcktgal.cpp,
 * dataeast/firetrap.cpp, dataeast/compgolf.cpp, dataeast/chanbara.cpp, dataeast/metlclsh.cpp and dataeast/thedeep.cpp (BSD-3-Clause). */

// Data East's 8-bit boards of 1985 to 1989 other than dec8.c's: a 6809, one of the 6502's family or a Z80, maybe an 8751 that guards the program,
// and a sound half as those have it, or its chips on the main processor. Each has a picture of its own, made of a few maps of tiles and of
// sprites, 256 dots wide.

#include "brkthru.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../cpu6502.h"
#include "../cpu6809.h"
#include "../cpu8051.h"
#include "../tiles.h"
#include "bac06.h"
#include "decosound.h"
#include "../slices.h"

enum {
	BASE_HERTZ = 12000000, TICKS_LINE = 2 * 384, TICKS_MICROSECOND = 12, GUARD_HERTZ = 8000000,
	WIDTH = 256, HEIGHT = 256, SLICE = 64,   // (the processors take turns twelve times a line where they wait for each other)
	NEAR = 8, BUSY = 200 * TICKS_MICROSECOND,  // (and much more often while the guard works on what it was told)
	MEMORY = 0x8000, OTHER = 0x800, PENS = 0x400, WATCHED = 0x800,
};
enum Main { MAIN_6809, MAIN_6502, MAIN_Z80, MAIN_SOUND };  // the last: the sound module's processor is the main one, or the only one
enum { LETTERS, SPRITES, TILES, MORE_TILES, TILE_SETS };
enum { PORTS = 8 };
struct Range {
	uint16_t from, to;
};
struct Machine {
	const char* name;
	uint8_t main, kind;            // the main processor, and which of the 6502's family it is
	uint32_t hertz;
	uint16_t lines;                // of a picture, each of 384 dots, 6 million of them a second
	uint8_t left, top, height;     // what is seen of it
	double refresh;                // where MAME has something else: the pictures a second,
	uint16_t blank, mameLines;     // how long the blank is in microseconds, and the lines
	bool tight;                    // the processors run in small slices
	const char* ports[PORTS];
	uint8_t blankPort, blankBit;   // where the program sees the blank
	bool blankLow;
	uint8_t coins[2][2];           // up to two ports with coins, and their bits
	bool coinsHigh;
	const struct Range* ram;       // the main processor's, the work RAM first
	uint32_t rom;                  // from where on it has its program as it is
	const struct DecoSound* sound;
	uint8_t (*read)(uint16_t address);
	void (*write)(uint16_t address, uint8_t data);
	void (*banks)(void);
	void (*blankStart)(void);
	void (*line)(unsigned line);   // at each line, the picture's first being 0
	void (*coin)(void);            // one comes in
	uint8_t (*guardIn)(unsigned port);
	void (*guardOut)(unsigned port, uint8_t data);
	bool (*pictures)(void);
	void (*draw)(void);
	uint16_t turned;               // darwin: this address line is the other way round
	uint16_t watched[7];           // for the comparison with MAME: how many more parts of its memory there are, and where, each of 0x800 bytes
};

static struct {
	struct Arc6809 m6809, sub;
	struct Arc6502 m6502;
	struct ArcZ80 z80;
	struct Arc8051 guard;
	struct ArcClock clock, subClock, guardClock;
	uint8_t memory[MEMORY];        // at its addresses, less the uppermost bit
	uint8_t other[OTHER];          // metlclsh: the second processor's, beside the map
	struct Bac06 chip;
	uint32_t length, rest;         // this picture's, in ticks, and what is left over of it
	uint32_t near;                 // up to when the processors go in small steps
	uint8_t scroll[8];
	uint8_t bank, bank2, soundBank, flip, enable, nmiLine, colors;
	uint8_t toGuard, fromGuard, guardPins, guardPort, strong;
	uint8_t coins, late, frames, answer, select;
	uint8_t spare[4];
} board;
static struct {
	const uint32_t* port[PORTS];
	const struct Machine* machine;
	const uint8_t *program, *banks, *sound;
	uint32_t programSize, banksSize;
	struct ArcTiles tiles[TILE_SETS];
	const uint8_t* map;            // exprraid: its map is in ROM
	uint32_t hues[PENS];
	uint8_t* wide;                 // a sound program that lies elsewhere in its ROMs than the processor sees it
	bool guarded;
} hw;
static struct Arc6809Bus bus6809, busSub;
static struct Arc6502Bus bus6502;
static struct ArcZ80Bus busZ80;
static struct Arc8051Bus busGuard;

// --- The main processor, whatever it is ---

static uint64_t nowTicks(void) {  // (while it runs)
	switch (hw.machine->main) {
	case MAIN_6809: return arcTicks(&board.clock, board.m6809.clock);
	case MAIN_6502: return arcTicks(&board.clock, board.m6502.clock);
	case MAIN_Z80: return arcTicks(&board.clock, arcZ80Now());
	default: return decoSoundNow();
	}
}

static uint64_t mameRate(void) {  // its dots or pictures a second
	return hw.machine->refresh > 0 ? (uint64_t) hw.machine->refresh : BASE_HERTZ / 2;
}

// The cycle in which the main processor reads a port: the fifth of a 6809's LDA, of which its clock is the start. A 6502's clock has the read's cycle in
// it already, except where that is from its own port (exprraid).
static int64_t readCycle(void) {
	enum { Z80_READ = 3 };
	switch (hw.machine->main) {
	case MAIN_6809: return board.m6809.clock + 4;
	case MAIN_6502: return board.m6502.clock - (hw.machine->kind != ARC_DECO_CPU16);
	default: return arcZ80Now() - (arcMameLike ? Z80_READ : 0);  // (MAME takes the data where a read begins, not at its end)
	}
}

static void mainMap(unsigned from, unsigned to, const uint8_t* read, uint8_t* write) {
	switch (hw.machine->main) {
	case MAIN_6809: arc6809Map(&bus6809, from, to, read, write); break;
	case MAIN_6502: arc6502Map(&bus6502, from, to, read, write); break;
	case MAIN_Z80: arcZ80Map(&busZ80, (uint16_t) from, (uint16_t) to, read, write); break;
	default:
		if (write) {
			decoSoundShare(from, to, write);
		} else {
			decoSoundMap(from, to, read);
		}
		break;
	}
}

static void mainNmi(void) {
	switch (hw.machine->main) {
	case MAIN_6809: arc6809Nmi(&board.m6809); break;
	case MAIN_6502: board.m6502.cpu.nmi = true; break;
	case MAIN_Z80: board.z80.nmi = 1; break;
	default: decoSoundNmi(); break;
	}
}

static void mainIrq(bool asks) {
	switch (hw.machine->main) {
	case MAIN_6809: board.m6809.irq = asks; break;
	case MAIN_6502: board.m6502.cpu.irq = asks; break;
	default: board.z80.irq = asks; break;
	}
}

static void mainRun(uint64_t ticks) {
	int64_t const until = cyclesBefore(&board.clock, ticks, mameRate());
	switch (hw.machine->main) {
	case MAIN_6809: arc6809Run(&board.m6809, &bus6809, until); break;
	case MAIN_6502: arc6502Run(&board.m6502, &bus6502, cyclesBefore6502(&board.clock, ticks, mameRate())); break;
	case MAIN_Z80: arcZ80Run(&board.z80, &busZ80, until); break;
	default: decoSoundTo(ticks); break;
	}
}

// --- What the boards have in common ---

static uint32_t blankTicks(void) {
	const struct Machine* const m = hw.machine;
	return arcMameLike && m->refresh > 0 ? (uint32_t) m->blank * TICKS_MICROSECOND : (uint32_t) (m->lines - m->height) * TICKS_LINE;
}

static bool isBlank(void) {
	const struct Machine* const m = hw.machine;
	if (m->main == MAIN_SOUND) {        // (the program is the sound's processor's)
		return !decoSoundIsOver(blankTicks()) || decoSoundSees(board.length);
	}
	int64_t const cycle = readCycle();
	return !isOver(&board.clock, cycle + (hw.machine->main == MAIN_6809), blankTicks(), mameRate()) || isThere(&board.clock, cycle, board.length, mameRate());
}

static uint8_t port(unsigned n) {
	const struct Machine* const m = hw.machine;
	uint8_t const data = (uint8_t) *hw.port[n];
	if (!m->blankBit || n != m->blankPort) {
		return data;
	}
	bool const blank = isBlank();
	return (uint8_t) ((data & ~m->blankBit) | (blank != m->blankLow ? m->blankBit : 0));
}

static void banked(unsigned from, unsigned to, const uint8_t* rom, uint32_t size, uint32_t at) {
	mainMap(from, to, at + (to - from) < size ? rom + at : NULL, NULL);
}

// The guard gets a word at the very time at which the main processor writes it. Programs know how long its answer takes and don't ask for it:
// thedeep's is there a few microseconds before the program counts on it. While its pin holds the flip-flop of that interrupt down, a new word
// does not ask again; the program reads the word after it.
static void guardTell(uint8_t data) {
	uint64_t const now = nowTicks();
	if (hw.guarded) {
		arc8051Run(&board.guard, &busGuard, arcCycles(&board.guardClock, now));
		board.near = (uint32_t) now + BUSY;
	}
	enum { RELEASE = 2 };
	board.toGuard = data, board.guard.int0 = (board.guardPins & RELEASE) != 0;
}

static void bankTo(uint8_t* bank, uint8_t data) {
	if (*bank != data) {
		*bank = data;
		hw.machine->banks();
	}
}

// The color of each dot: one that is as it is, one that isn't drawn if it is 0, and one that isn't and may be hidden behind what is under it
enum Pens { PLAIN, CLEAR_4, CLEAR_8, CLEAR_16, LOW_8, NOTHING, PEN_KINDS };
enum { LOW = 0x4000 };
static uint16_t pens[PEN_KINDS][PENS];
static uint16_t dots[3][WIDTH * HEIGHT];
static struct ArcCanvas back = { .dots = dots[0], .width = WIDTH, .height = HEIGHT }, middle = { .dots = dots[1], .width = WIDTH, .height = HEIGHT };
static struct ArcCanvas front = { .dots = dots[2], .width = WIDTH, .height = HEIGHT };

static void pensMake(void) {
	static const uint8_t sizes[] = { [PLAIN] = 1, [CLEAR_4] = 4, [CLEAR_8] = 8, [CLEAR_16] = 16, [LOW_8] = 8, [NOTHING] = 0 };
	for (unsigned kind = 0; kind < PEN_KINDS; kind++) {
		for (unsigned i = 0; i < PENS; i++) {
			bool const clear = !sizes[kind] || (sizes[kind] > 1 && !(i % sizes[kind]));
			pens[kind][i] = clear ? ARC_CLEAR : (uint16_t) (i | (kind == LOW_8 ? LOW : 0));
		}
	}
}

static void canvasesStart(uint16_t color) {
	arcCanvasStart(&back, color);
	arcCanvasStart(&middle, ARC_CLEAR);
	arcCanvasStart(&front, ARC_CLEAR);
}

// The letters over the sprites over the rest. hiding: which dots of the rest hide a sprite that is LOW; over: the others are over the letters too
static void compose(uint16_t hiding, bool over, bool flipped) {
	if (arcPictureSkipped) {
		return;
	}
	uint32_t* to = arcPicture;
	unsigned const turn = flipped ? 0xFF : 0;
	for (int y = 0; y < arcOutput.height; y++) {
		unsigned const line = ((unsigned) (hw.machine->top + y) ^ turn) * WIDTH;
		for (int x = 0; x < arcOutput.width; x++) {
			unsigned const at = line + ((unsigned) (hw.machine->left + x) ^ turn);
			uint16_t hue = dots[0][at];
			uint16_t const sprite = dots[1][at], letter = dots[2][at];
			if (sprite != ARC_CLEAR && !(sprite & LOW && hue & hiding)) {
				hue = sprite;
			}
			if (letter != ARC_CLEAR && (!over || sprite == ARC_CLEAR || sprite & LOW)) {
				hue = letter;
			}
			*to++ = hw.hues[hue & (PENS - 1)];
		}
	}
}

// Four bits a color, over the resistors of 1986 and later, red in the lowest
static uint32_t hueOf(unsigned word) {
	uint32_t hue = 0;
	for (unsigned part = 0; part < 3; part++, word >>= 4) {
		uint32_t const level = 0x0E * (word & 1) + 0x1F * (word >> 1 & 1) + 0x43 * (word >> 2 & 1) + 0x8F * (word >> 3 & 1);
		hue |= level << (16 - 8 * part);
	}
	return hue;
}

// Three bits of red and green and two of blue, on the boards before
static uint32_t oldHueOf(unsigned byte, bool wideBlue) {
	uint32_t const red = 0x21 * (byte & 1) + 0x47 * (byte >> 1 & 1) + 0x97 * (byte >> 2 & 1);
	uint32_t const green = 0x21 * (byte >> 3 & 1) + 0x47 * (byte >> 4 & 1) + 0x97 * (byte >> 5 & 1);
	uint32_t const blue = wideBlue ? 0x52 * (byte >> 6 & 1) + 0xAD * (byte >> 7) : 0x47 * (byte >> 6 & 1) + 0x97 * (byte >> 7);
	return red << 16 | green << 8 | blue;
}

static const struct ArcMemory* promsOf(size_t size) {
	const struct ArcMemory* const proms = arcMemory("proms");
	return proms && proms->size >= size ? proms : NULL;
}

// One PROM of red and green and one of blue
static bool huesPairs(unsigned count, bool redHigh) {
	const struct ArcMemory* const proms = promsOf(2 * count);
	for (unsigned i = 0; proms && i < count; i++) {
		uint8_t const pair = proms->data[i];
		hw.hues[i] = hueOf((redHigh ? (unsigned) (uint8_t) (pair << 4 | pair >> 4) : pair) | (unsigned) (proms->data[count + i] & 15) << 8);
	}
	return proms != NULL;
}

static bool huesOld(bool wideBlue) {
	const struct ArcMemory* const proms = promsOf(0x100);
	for (unsigned i = 0; proms && i < 0x100; i++) {
		hw.hues[i] = oldHueOf(proms->data[i], wideBlue);
	}
	return proms != NULL;
}

// --- The tiles ---

struct Shape {                     // where a tile's dots are; each group of eight or four is a row of them
	uint8_t size, planes, groups;
	uint32_t count, step, plane[4], x[4];
	bool turned;                   // each group is the other way round
	bool upward;                   // and the lines
};

static struct ArcLayout layoutOf(const struct Shape* s, uint32_t at) {
	struct ArcLayout l = { .width = s->size, .height = s->size, .planes = s->planes, .count = s->count, .step = s->step };
	unsigned const each = s->size / s->groups;
	for (unsigned i = 0; i < s->planes; i++) {
		l.plane[i] = at * 8 + s->plane[i];
	}
	for (unsigned i = 0; i < s->size; i++) {
		l.x[i] = s->x[i / each] + (s->turned ? each - 1 - i % each : i % each);
		l.y[i] = (s->upward ? s->size - 1 - i : i) * 8;
	}
	return l;
}

static bool tilesLoad(unsigned set, const char* tag, const struct Shape* s) {
	const struct ArcMemory* const from = arcMemory(tag);
	struct ArcLayout const l = layoutOf(s, 0);
	return from && arcTilesLoad(&hw.tiles[set], from, &l);
}

// A set put together from several with their planes in different places
static bool piecesLoad(unsigned set, const char* tag, const struct Shape* shapes, const uint32_t* at, unsigned pieces) {
	const struct ArcMemory* const from = arcMemory(tag);
	size_t const each = (size_t) shapes[0].count * shapes[0].size * shapes[0].size;
	struct ArcTiles* const all = &hw.tiles[set];
	*all = (struct ArcTiles) { malloc(each * pieces), shapes[0].count * pieces, shapes[0].size, shapes[0].size };
	bool good = from && all->dots;
	for (unsigned i = 0; good && i < pieces; i++) {
		struct ArcTiles piece = { NULL, 0, 0, 0 };
		struct ArcLayout const l = layoutOf(&shapes[i & 1], at[i]);
		good = arcTilesLoad(&piece, from, &l) && piece.count == shapes[0].count;
		if (good) {
			memcpy(all->dots + each * i, piece.dots, each);
		}
		arcTilesFree(&piece);
	}
	return good;
}

// --- brkthru and darwin ---

enum { ACROSS, ACROSS_HIGH, DOWN, DOWN_HIGH };

static uint8_t brkthruRead(uint16_t a) {
	a ^= hw.machine->turned;
	return a >= 0x1800 && a < 0x1804 ? port(a & 3) : 0;
}

static void brkthruWrite(uint16_t a, uint8_t data) {
	switch (a ^ hw.machine->turned) {
	case 0x1800: board.scroll[ACROSS] = data; break;
	case 0x1801:
		bankTo(&board.bank, data & 7);
		board.colors = data >> 2 & 14, board.flip = data >> 6 & 1, board.scroll[ACROSS_HIGH] = data >> 7;
		break;
	case 0x1802: decoSoundLatch(nowTicks(), data); break;
	case 0x1803:
		board.enable = data;
		if (data & 1) {
			mainIrq(false);
		}
		break;
	default: break;
	}
}

static void brkthruBanks(void) {
	banked(0x2000, 0x3FFF, hw.program, hw.programSize, 0x10000 + board.bank * 0x2000u);
}

static void brkthruBlank(void) {
	if (board.enable & 2) {
		mainNmi();
	}
}

static void brkthruCoin(void) {
	if (!(board.enable & 1)) {
		mainIrq(true);
	}
}

static struct ArcCell brkthruMap(unsigned column, unsigned row) {
	const uint8_t* const v = board.memory + (0xC00 ^ hw.machine->turned) + 2 * (column * 16 + row);
	return (struct ArcCell) { v[0] | (v[1] & 3u) << 8, pens[PLAIN] + 0x80 + 8 * (board.colors + (v[1] >> 2 & 1)), false, false };
}

static struct ArcCell brkthruText(unsigned column, unsigned row) {
	return (struct ArcCell) { board.memory[hw.machine->turned + row * 32 + column], pens[CLEAR_8], false, false };
}

static void brkthruDraw(void) {
	const uint8_t* s = board.memory + (0x1000 ^ hw.machine->turned);
	canvasesStart(0);
	arcMap(&back, &hw.tiles[TILES], 32, 16, (unsigned) board.scroll[ACROSS_HIGH] << 8 | board.scroll[ACROSS], 0, false, false, brkthruMap);
	for (unsigned i = 0; i < 0x100; i += 4, s += 4) {
		if (!(s[0] & 1)) {
			continue;
		}
		const uint16_t* const its = pens[s[0] & 8 ? CLEAR_8 : LOW_8] + 0x40 + (s[0] >> 5) * 8;
		uint32_t const code = s[1] + 128u * (s[0] & 6);
		int const x = 240 - s[3] < -7 ? 496 - s[3] : 240 - s[3], y = 240 - s[2];
		for (int again = 0; again <= 256; again += 256) {
			if (s[0] & 0x10) {
				arcDraw(&middle, &hw.tiles[SPRITES], code & ~1u, its, false, false, x, y - 16 + again);
			}
			arcDraw(&middle, &hw.tiles[SPRITES], s[0] & 0x10 ? code | 1 : code, its, false, false, x, y + again);
		}
	}
	arcMap(&front, &hw.tiles[LETTERS], 32, 32, 0, 0, false, false, brkthruText);
	compose(7, false, board.flip ^ (*hw.port[4] & 1));
}

static bool brkthruPictures(void) {
	static const struct Shape letters = { 8, 3, 2, 256, 64, { 0x1000 * 8 + 4, 0, 4 }, { 0x800 * 8, 0 }, false, false };
	static const struct Shape tiles[] = {
		{ 16, 3, 4, 128, 256, { 0x4000 * 8 + 4, 0, 4 }, { 0, 0x2000 * 8, 128, 0x2000 * 8 + 128 }, false, false },
		{ 16, 3, 4, 128, 256, { 0x3000 * 8, 0, 4 }, { 0, 0x2000 * 8, 128, 0x2000 * 8 + 128 }, false, false } };
	static const uint32_t at[] = { 0, 0x1000, 0x8000, 0x9000, 0x10000, 0x11000, 0x18000, 0x19000 };
	static const struct Shape sprites = { 16, 3, 2, 1024, 256, { 0x10000 * 8, 0x8000 * 8, 0 }, { 128, 0 }, false, false };
	return tilesLoad(LETTERS, "chars", &letters) && piecesLoad(TILES, "tiles", tiles, at, 8) && tilesLoad(SPRITES, "sprites", &sprites)
		&& huesPairs(256, false);
}

// --- sidepckt ---

static uint8_t sidepcktRead(uint16_t a) {
	return a >= 0x3000 && a < 0x3004 ? port(a & 3) : a == 0x300C ? board.scroll[DOWN] : a == 0x3014 && hw.guarded ? board.fromGuard : 0;
}

static void sidepcktWrite(uint16_t a, uint8_t data) {
	switch (a) {
	case 0x3004: decoSoundLatch(nowTicks(), data); break;
	case 0x300C: board.scroll[DOWN] = data & 0x3F; break;
	case 0x3018: guardTell(data); break;
	default: break;
	}
}

static uint8_t sidepcktGuardIn(unsigned n) {
	return n == 2 ? board.toGuard : 0xFF;
}

static void sidepcktGuardOut(unsigned n, uint8_t data) {
	if (n == 1) {
		board.fromGuard = data;
	} else if (n == 3) {
		board.m6809.firq = !(data & 1);
		if (~data & board.guardPins & 2) {
			board.guard.int0 = 0;
		}
		board.guardPins = data;
	}
}

static struct ArcCell sidepcktCell(unsigned column, unsigned row, enum Pens kind) {
	unsigned const at = row * 32 + column;
	uint8_t const how = board.memory[0x1800 + at];
	return (struct ArcCell) { board.memory[0x1000 + at] | (how & 7u) << 8, pens[kind] + 128 + 8 * ((how >> 3 & 2) | (how >> 5 & 1)), true, false };
}

static struct ArcCell sidepcktBack(unsigned column, unsigned row) {
	return sidepcktCell(column, row, PLAIN);
}

static struct ArcCell sidepcktFront(unsigned column, unsigned row) {
	return sidepcktCell(column, row, board.memory[0x1800 + row * 32 + column] & 0x80 ? CLEAR_8 : NOTHING);
}

// The map goes from the right to the left, though its tiles are as they are.
static void sidepcktDraw(void) {
	canvasesStart(0);
	arcMap(&back, &hw.tiles[LETTERS], 32, 32, 0, board.scroll[DOWN], true, false, sidepcktBack);
	arcMap(&front, &hw.tiles[LETTERS], 32, 32, 0, board.scroll[DOWN], true, false, sidepcktFront);
	for (const uint8_t* s = board.memory + 0x2000; s < board.memory + 0x2100; s += 4) {
		const uint16_t* const its = pens[CLEAR_8] + 8 * (s[1] >> 4);
		uint32_t const code = s[3] | (s[1] & 3u) << 8;
		arcDraw(&middle, &hw.tiles[SPRITES], code, its, s[1] & 8, s[1] & 4, s[2] - 2, s[0]);
		arcDraw(&middle, &hw.tiles[SPRITES], code, its, s[1] & 8, s[1] & 4, s[2] - 2 - 256, s[0]);
	}
	compose(0, false, false);
}

static bool sidepcktPictures(void) {
	static const struct Shape letters = { 8, 3, 1, 2048, 64, { 0, 0x8000 * 8, 0x10000 * 8 }, { 0 }, false, false };
	static const struct Shape sprites = { 16, 3, 2, 1024, 256, { 0, 0x8000 * 8, 0x10000 * 8 }, { 128, 0 }, false, false };
	return tilesLoad(LETTERS, "chars", &letters) && tilesLoad(SPRITES, "sprites", &sprites) && huesPairs(256, true);
}

// --- exprraid ---

enum { SCROLL_Y = 4, SCROLL_X = 5 };  // (the first four say which of the ROM's maps is in each quarter)

static uint8_t exprraidRead(uint16_t a) {
	return a >= 0x1800 && a < 0x1804 ? port(a & 3) : a == 0x2800 ? board.answer : a == 0x2801 ? 2 :
		a == hw.machine->turned && a ? port(4) : a >= 0x4000 ? hw.program[a] : 0;
}

static void exprraidWrite(uint16_t a, uint8_t data) {
	switch (a) {
	case 0x2000: mainIrq(false); break;
	case 0x2001: decoSoundLatch(nowTicks(), data); break;
	case 0x2002: board.flip = data & 1; break;
	case 0x2807: board.answer = data == 0x80 ? board.answer + 1 : data == 0x90 ? 0 : board.answer; break;
	default:
		if (a >= 0x2800 && a < 0x2807) {
			board.scroll[a & 7] = data;
		}
		break;
	}
}

static uint8_t exprraidIn(unsigned n) {
	return n == 1 ? port(4) : 0;
}

static void exprraidCoin(void) {
	if (hw.machine->kind == ARC_DECO_CPU16) {
		mainIrq(true);
	} else {
		mainNmi();
	}
}

static struct ArcCell exprraidCell(unsigned column, unsigned row, bool front) {
	const uint8_t* const v = hw.map + (board.scroll[(column >> 4) | (row >> 4) << 1] & 0x3F) * 0x100u + (row & 15) * 16 + (column & 15);
	uint8_t const how = v[0x4000];
	return (struct ArcCell) { v[0] | (how & 3u) << 8, pens[front && !(how & 0x80) ? NOTHING : PLAIN] + 8 * (how >> 3 & 3), how & 4, false };
}

static struct ArcCell exprraidBack(unsigned column, unsigned row) {
	return exprraidCell(column, row, false);
}

static struct ArcCell exprraidFront(unsigned column, unsigned row) {
	return exprraidCell(column, row, true);
}

static struct ArcCell exprraidText(unsigned column, unsigned row) {
	unsigned const at = row * 32 + column;
	uint8_t const how = board.memory[0xC00 + at];
	return (struct ArcCell) { board.memory[0x800 + at] | (how & 7u) << 8, pens[CLEAR_4] + 128 + 4 * (how >> 4 & 1), false, false };
}

static void exprraidDraw(void) {
	canvasesStart(0);
	for (unsigned half = 0; half < 2; half++) {  // (each half of the map goes across by itself)
		int const edge = 256 - board.scroll[SCROLL_Y];
		back.top = front.top = half ? edge : 0, back.bottom = front.bottom = half ? HEIGHT : edge;
		arcMap(&back, &hw.tiles[TILES], 32, 32, board.scroll[SCROLL_X + half], board.scroll[SCROLL_Y], false, false, exprraidBack);
		arcMap(&front, &hw.tiles[TILES], 32, 32, board.scroll[SCROLL_X + half], board.scroll[SCROLL_Y], false, false, exprraidFront);
	}
	front.top = 0;
	for (const uint8_t* s = board.memory + 0x600; s < board.memory + 0x800; s += 4) {
		const uint16_t* const its = pens[CLEAR_8] + 64 + 8 * ((s[1] & 3) | (s[1] >> 1 & 4));
		uint32_t const code = s[3] | (s[1] & 0xE0u) << 3;
		int const x = ((248 - s[2]) & 0xFF) - 8;
		arcDraw(&middle, &hw.tiles[SPRITES], code, its, s[1] & 4, false, x, s[0]);
		if (s[1] & 0x10) {
			arcDraw(&middle, &hw.tiles[SPRITES], code + 1, its, s[1] & 4, false, x, s[0] + 16);
		}
	}
	arcMap(&front, &hw.tiles[LETTERS], 32, 32, 0, 0, false, false, exprraidText);
	compose(0, false, board.flip);
}

static bool exprraidPictures(void) {
	static const struct Shape letters = { 8, 2, 2, 1024, 64, { 0, 4 }, { 0x2000 * 8, 0 }, false, false };
	static const struct Shape sprites = { 16, 3, 2, 2048, 256, { 0x20000 * 8, 0x10000 * 8, 0 }, { 128, 0 }, false, false };
	static const struct Shape tiles[] = {
		{ 16, 3, 4, 128, 256, { 4, 0x10000 * 8, 0x10000 * 8 + 4 }, { 0, 0x2000 * 8, 128, 0x2000 * 8 + 128 }, false, false },
		{ 16, 3, 4, 128, 256, { 0, 0x11000 * 8, 0x11000 * 8 + 4 }, { 0, 0x2000 * 8, 128, 0x2000 * 8 + 128 }, false, false } };
	static const uint32_t at[] = { 0, 0, 0x4000, 0x4000, 0x8000, 0x8000, 0xC000, 0xC000 };
	struct ArcMemory* const planes = arcMemory("bgtiles");
	const struct ArcMemory *const map = arcMemory("bgtilemap"), *const proms = promsOf(0x300);
	if (!planes || planes->size < 0x20000 || !map || map->size < 0x8000 || !proms) {
		return false;
	}
	for (unsigned i = 8; i--;) {   // each 4 KB of the first ROM is for two sets of tiles
		memcpy(planes->data + 0x2000 * i + 0x1000, planes->data + 0x1000 * i, 0x1000);
		memmove(planes->data + 0x2000 * i, planes->data + 0x1000 * i, 0x1000);
	}
	for (unsigned i = 0; i < 0x100; i++) {
		hw.hues[i] = hueOf((proms->data[i] & 15u) | (proms->data[0x100 + i] & 15u) << 4 | (proms->data[0x200 + i] & 15u) << 8);
	}
	hw.map = map->data;
	return tilesLoad(LETTERS, "chars", &letters) && tilesLoad(SPRITES, "sprites", &sprites) && piecesLoad(TILES, "bgtiles", tiles, at, 8);
}

// --- shootout ---

static uint8_t shootoutRead(uint16_t a) {
	return a >= 0x1000 && a < 0x1004 ? port(a & 3) : board.memory[a & (MEMORY - 1)];
}

static void shootoutWrite(uint16_t a, uint8_t data) {
	enum { WAIT = 399 };  // cycles, after the write's own
	switch (a) {
	case 0x1000: bankTo(&board.bank, data & 15); break;
	case 0x1001: board.flip = ~data & 1; break;
	case 0x1002: break;
	case 0x1003:
		decoSoundLatch(nowTicks(), data);
		board.m6502.clock += arcMameLike ? WAIT : 0;  // (MAME has it wait for the other's answer)
		break;
	default:
		if (a < 0x1100) {
			board.memory[a] = data;
		}
		break;
	}
}

static uint8_t shootoutjRead(uint32_t a) {
	return shootoutRead((uint16_t) a);
}

static void shootoutjWrite(uint32_t a, uint8_t data) {
	if (a >= 0x1004 && a < 0x1100) {
		board.memory[a] = data;
	}
}

static void shootoutPorts(unsigned n, uint8_t data) {
	if (n) {
		board.flip = ~data & 1;
	} else {
		bankTo(&board.bank, data & 15);
	}
}

static void shootoutBanks(void) {
	banked(0x4000, 0x7FFF, hw.program, hw.programSize, 0x8000 + board.bank * 0x4000u);
}

static struct ArcCell shootoutCell(unsigned from, unsigned column, unsigned row, uint8_t high, const uint16_t* its) {
	const uint8_t* const v = board.memory + from + row * 32 + column;
	return (struct ArcCell) { v[0] | (unsigned) (v[0x400] & high) << 8, its + 4 * (v[0x400] >> 4), false, false };
}

static struct ArcCell shootoutBack(unsigned column, unsigned row) {
	return shootoutCell(hw.machine->main == MAIN_SOUND ? 0x3800 : 0x2800, column, row, 7, pens[PLAIN]);
}

static struct ArcCell shootoutText(unsigned column, unsigned row) {
	return shootoutCell(hw.machine->main == MAIN_SOUND ? 0x3000 : 0x2000, column, row, 3, pens[CLEAR_4] + 128);
}

static void shootoutDraw(void) {
	bool const more = hw.machine->main != MAIN_SOUND;   // twice the sprites of the other boards
	const uint8_t* s = board.memory + (more ? 0x1800 : 0x2000);
	canvasesStart(0);
	arcMap(&back, &hw.tiles[TILES], 32, 32, 0, 0, false, false, shootoutBack);
	arcMap(&front, &hw.tiles[LETTERS], 32, 32, 0, 0, false, false, shootoutText);
	for (unsigned i = 0; i < 0x200; i += 4, s += 4) {
		if (!(s[1] & 1) || (s[1] & 2 && !(board.frames & 1))) {
			continue;
		}
		const uint16_t* const its = pens[s[1] & 8 ? LOW_8 : CLEAR_8] + 64;
		uint32_t const code = s[3] | ((unsigned) s[1] << (more ? 3 : 2) & 0x700);
		int const x = (240 - s[2]) & 0xFF, y = (240 - s[0]) & 0xFF;
		if (s[1] & 0x10) {
			arcDraw(&middle, &hw.tiles[SPRITES], code & ~1u, its, s[1] & 4, false, x, y - 16);
		}
		arcDraw(&middle, &hw.tiles[SPRITES], s[1] & 0x10 ? code | 1 : code, its, s[1] & 4, false, x, y);
	}
	compose(0, true, board.flip);
}

static bool shootoutPictures(void) {
	static const struct Shape letters = { 8, 2, 2, 1024, 64, { 0, 4 }, { 0x2000 * 8, 0 }, false, false };
	static const struct Shape tiles = { 8, 2, 2, 2048, 64, { 0, 4 }, { 0x4000 * 8, 0 }, false, false };
	static const struct Shape sprites = { 16, 3, 2, 2048, 256, { 0, 0x10000 * 8, 0x20000 * 8 }, { 128, 0 }, false, false };
	return tilesLoad(LETTERS, "chars", &letters) && tilesLoad(TILES, "tiles", &tiles) && tilesLoad(SPRITES, "sprites", &sprites) && huesOld(true);
}

// --- pcktgal ---

static uint8_t chipRead(enum Bac06Part part, unsigned address, bool lowFirst) {
	uint16_t const word = bac06Read(&board.chip, part, address >> 1);
	return (uint8_t) ((address & 1) != lowFirst ? word : word >> 8);
}

static void chipWrite(enum Bac06Part part, unsigned address, uint8_t data, bool lowFirst) {
	bool const single = part == BAC06_CONTROL || (part == BAC06_SCROLL && address >= 4), upper = !single && (address & 1) == lowFirst;
	bac06Write(&board.chip, part, address >> 1, (uint16_t) (upper ? data << 8 : data), upper ? 0xFF00 : 0xFF);
}

static uint8_t pcktgalRead(uint16_t a) {
	return a < 0x1000 ? chipRead(BAC06_MAP, a & 0x7FF, false) : a >= 0x1810 && a < 0x1820 ? chipRead(BAC06_SCROLL, a & 15, false) :
		a == 0x1800 ? port(0) : a == 0x1A00 ? port(1) : a == 0x1C00 ? port(2) : 0;
}

static void pcktgalWrite(uint16_t a, uint8_t data) {
	if (a < 0x1000) {
		chipWrite(BAC06_MAP, a & 0x7FF, data, false);
	} else if (a >= 0x1800 && a < 0x1808) {
		chipWrite(BAC06_CONTROL, a & 7, data, false);
	} else if (a >= 0x1810 && a < 0x1820) {
		chipWrite(BAC06_SCROLL, a & 15, data, false);
	} else if (a == 0x1A00) {
		decoSoundLatch(nowTicks(), data);
	} else if (a == 0x1C00) {
		bankTo(&board.bank, data & 3);
	}
}

static void pcktgalBanks(void) {
	banked(0x4000, 0x5FFF, hw.program, hw.programSize, board.bank & 1 ? 0x4000 : 0);
	banked(0x6000, 0x7FFF, hw.program, hw.programSize, board.bank & 2 ? 0x6000 : 0x2000);
}

static void pcktgalSoundBank(void) {
	decoSoundMap(0x4000, 0x7FFF, hw.sound + board.soundBank * 0x4000u);
}

static void pcktgalSound(uint32_t a, uint8_t data) {
	(void) a;
	board.soundBank = data >> 2 & 1;
	pcktgalSoundBank();
	decoSoundVoice(data & 2, true);
}

static bool copied(void) {
	return !strcmp(hw.machine->name, "bootleg");
}

static void chipDraw(const struct Bac06Look* look, unsigned colors) {
	uint8_t line[BAC06_WIDTH];
	for (int y = hw.machine->top; y < hw.machine->top + arcOutput.height; y++) {
		bac06Line(&board.chip, look, false, y, line);
		for (unsigned x = 0; x < WIDTH; x++) {
			dots[0][(unsigned) y * WIDTH + x] = (uint16_t) (colors + line[x]);
		}
	}
}

static void pcktgalDraw(void) {
	struct Bac06Look const look = { .small = &hw.tiles[LETTERS], .plain = copied() };
	canvasesStart(0);
	if (copied()) {  // (it has a plain map there, whatever its program tells a chip that isn't there)
		uint16_t control[4], scroll[4];
		memcpy(control, board.chip.control, sizeof(control)), memcpy(scroll, board.chip.scroll, sizeof(scroll));
		memset(board.chip.scroll, 0, sizeof(scroll));
		board.chip.control[0] = 3, board.chip.control[3] = 2;
		chipDraw(&look, 256);
		memcpy(board.chip.control, control, sizeof(control)), memcpy(board.chip.scroll, scroll, sizeof(scroll));
	} else {
		chipDraw(&look, 256);
	}
	for (const uint8_t* s = board.memory + 0x1000; s < board.memory + 0x1200; s += 4) {
		if (s[0] != 0xF8) {
			arcDraw(&middle, &hw.tiles[SPRITES], s[3] | (s[1] & 1u) << 8, pens[CLEAR_4] + 4 * (s[1] >> 4 & 7), s[1] & 4, s[1] & 2, 240 - s[2], 240 - s[0]);
		}
	}
	compose(0, false, bac06Flipped(&board.chip));
}

static bool pcktgalPictures(void) {
	static const struct Shape letters[] = {
		{ 8, 4, 1, 4096, 64, { 0x10000 * 8, 0, 0x18000 * 8, 0x8000 * 8 }, { 0 }, false, false },
		{ 8, 4, 1, 4096, 64, { 0x18000 * 8, 0x8000 * 8, 0x10000 * 8, 0 }, { 0 }, false, false } };
	static const struct Shape sprites[] = { { 16, 2, 2, 1024, 256, { 0x8000 * 8, 0 }, { 128, 0 }, false, false },
		{ 16, 2, 2, 1024, 256, { 0x8000 * 8, 0 }, { 128, 0 }, true, false } };
	struct ArcMemory* const chars = arcMemory("chars");
	for (size_t i = 0; chars && !copied() && i + 32 <= chars->size; i += 32) {  // an address line of the ROMs is the other way round
		uint8_t half[16];
		memcpy(half, chars->data + i, 16), memcpy(chars->data + i, chars->data + i + 16, 16), memcpy(chars->data + i + 16, half, 16);
	}
	return tilesLoad(LETTERS, "chars", &letters[copied()]) && tilesLoad(SPRITES, "sprites", &sprites[copied()]) && huesPairs(512, false);
}

// --- firetrap ---

// A copy without the guard: which coin it is, in two bits that are low then. Its program takes one when any of them falls.
static uint8_t firetrapCoin(void) {
	enum { ASKS_WHICH = 0x1188 };          // where the program is when it wants to know that
	uint8_t const coins = (uint8_t) ~*hw.port[2], which = coins & 0x10 ? 3 : coins & 0x40 ? 2 : coins >> 5 & 1;
	if (!arcMameLike) {
		return (uint8_t) ~which;
	} else if (arcZ80Pc() == ASKS_WHICH) { // (MAME has a coin taken when it is let go)
		return (uint8_t) ~board.answer;
	}
	board.answer = which ? which : board.answer;
	return which ? 0xFF : 0;
}

static uint8_t firetrapRead(uint16_t a) {
	if (a >= 0xF010 && a < 0xF015) {
		return port(a & 7);
	} else if (a != 0xF016) {
		return a >= 0xF800 && a < 0xF900 && !hw.guarded ? hw.program[a] : 0;
	}
	return hw.guarded ? board.fromGuard : firetrapCoin();
}

static void firetrapWrite(uint16_t a, uint8_t data) {
	switch (a) {
	case 0xF000: mainIrq(false); break;
	case 0xF001: decoSoundLatch(nowTicks(), data); break;
	case 0xF002: bankTo(&board.bank, data & 3); break;
	case 0xF003: board.flip = data != 0; break;
	case 0xF004:
		board.enable = ~data & 1;
		board.nmiLine &= board.enable;
		break;
	case 0xF005: guardTell(data); break;
	default:
		if (a >= 0xF008 && a < 0xF010) {
			board.scroll[a & 7] = data;
		}
		break;
	}
}

static void firetrapBanks(void) {
	banked(0x8000, 0xBFFF, hw.program, hw.programSize, 0x10000 + board.bank * 0x4000u);
}

static void nmiAsk(void) {
	if (board.enable && !board.nmiLine) {
		mainNmi();
		board.nmiLine = 1;
	}
}

static void firetrapLine(unsigned line) {
	if (!line) {
		nmiAsk();
	}
	if (line < 2) {
		board.guard.int1 = !line;
	}
}

// Coins as the guard sees them: bit 0 says that there is none
static uint8_t guardCoins(unsigned n) {
	uint8_t const coins = (uint8_t) *hw.port[n] & 0x0E;
	return coins | (coins == 0x0E);
}

static uint8_t firetrapGuardIn(unsigned n) {
	return n == 0 ? guardCoins(5) : n == 2 ? board.toGuard : 0xFF;
}

static void firetrapGuardOut(unsigned n, uint8_t data) {
	if (n == 1) {
		board.fromGuard = data;
	} else if (n == 3) {
		uint8_t const fell = (uint8_t) (~data & board.guardPins);
		if (fell & 1) {
			mainIrq(true);
		}
		if (fell & 2) {
			board.guard.int0 = 0;
		}
		board.guardPins = data;
	}
}

static uint8_t* firetrapSoundRom(unsigned bank) {
	return hw.wide + 0x4000 + 0x4000 * bank;
}

static void firetrapSoundBank(void) {
	decoSoundMap(0x4000, 0x7FFF, hw.sound + 0x8000 + board.soundBank * 0x4000u);
}

static void firetrapSound(uint32_t a, uint8_t data) {
	if (a < 0x2800) {
		decoSoundVoice(!(data & 1), data & 2);
	} else {
		board.soundBank = data & 1;
		firetrapSoundBank();
	}
}

static struct ArcCell firetrapCell(unsigned from, unsigned column, unsigned row, const uint16_t* its) {
	const uint8_t* const v = board.memory + from + (((row & 15) ^ 15) | (column & 15) << 4 | (row & 16) << 5 | (column & 16) << 6);
	uint8_t const how = v[0x100];
	return (struct ArcCell) { v[0] | (how & 3u) << 8, its + 16 * (how >> 4 & 3), how & 8, how & 4 };
}

static struct ArcCell firetrapBack(unsigned column, unsigned row) {
	return firetrapCell(0x5800, column, row, pens[PLAIN] + 0xC0);
}

static struct ArcCell firetrapOver(unsigned column, unsigned row) {
	return firetrapCell(0x5000, column, row, pens[CLEAR_16] + 0x80);
}

static struct ArcCell firetrapText(unsigned column, unsigned row) {
	const uint8_t* const v = board.memory + 0x6000 + ((row ^ 31) | column << 5);
	return (struct ArcCell) { v[0] | (v[0x400] & 1u) << 8, pens[CLEAR_4] + 4 * (v[0x400] >> 4), false, false };
}

static void firetrapDraw(void) {
	const uint8_t* const s = board.scroll;
	canvasesStart(0);
	arcMap(&back, &hw.tiles[MORE_TILES], 32, 32, (s[4] | (unsigned) s[5] << 8) & 0x1FF, -(s[6] | (unsigned) s[7] << 8) & 0x1FF, false, false, firetrapBack);
	arcMap(&back, &hw.tiles[TILES], 32, 32, (s[0] | (unsigned) s[1] << 8) & 0x1FF, -(s[2] | (unsigned) s[3] << 8) & 0x1FF, false, false, firetrapOver);
	for (const uint8_t* o = board.memory + 0x6800; o < board.memory + 0x6980; o += 4) {
		const uint16_t* const its = pens[CLEAR_16] + 0x40 + 16 * ((o[1] >> 2 & 2) | (o[1] & 1));
		uint32_t const code = o[3] | (o[1] & 0xC0u) << 2;
		bool const flipX = o[1] & 4, flipY = o[1] & 2;
		for (int x = o[2]; x >= o[2] - 256; x -= 256) {
			if (o[1] & 0x10) {
				arcDraw(&middle, &hw.tiles[SPRITES], code & ~1u, its, flipX, flipY, x, flipY ? o[0] : o[0] + 16);
				arcDraw(&middle, &hw.tiles[SPRITES], code | 1, its, flipX, flipY, x, flipY ? o[0] + 16 : o[0]);
			} else {
				arcDraw(&middle, &hw.tiles[SPRITES], code, its, flipX, flipY, x, o[0]);
			}
		}
	}
	arcMap(&front, &hw.tiles[LETTERS], 32, 32, 0, 0, false, false, firetrapText);
	compose(0, false, board.flip);
}

static bool firetrapPictures(void) {
	static const struct Shape letters = { 8, 2, 2, 512, 64, { 0, 4 }, { 0, 0x1000 * 8 }, true, true };
	static const struct Shape tiles = { 16, 4, 4, 1024, 256, { 0, 4, 0x10000 * 8, 0x10000 * 8 + 4 }, { 0, 0x8000 * 8, 128, 0x8000 * 8 + 128 }, true, true };
	static const struct Shape sprites = { 16, 4, 2, 1024, 256, { 0, 0x8000 * 8, 0x10000 * 8, 0x18000 * 8 }, { 0, 128 }, true, true };
	return tilesLoad(LETTERS, "chars", &letters) && tilesLoad(TILES, "tiles1", &tiles) && tilesLoad(MORE_TILES, "tiles2", &tiles)
		&& tilesLoad(SPRITES, "sprites", &sprites) && huesPairs(256, false);
}

// --- compgolf ---

static uint8_t compgolfRead(uint32_t a) {
	return a >= 0x3000 && a < 0x3004 ? port(a & 3) : 0;
}

static void compgolfWrite(uint32_t a, uint8_t data) {
	if (a == 0x3001) {
		board.scroll[ACROSS_HIGH] = data & 1, board.scroll[DOWN_HIGH] = data >> 1 & 1;
		bankTo(&board.bank, data >> 2 & 1);
	}
}

static void compgolfPorts(unsigned n, uint8_t data) {
	board.scroll[n ? DOWN : ACROSS] = data;
}

static void dataBanks(void) {
	banked(0x4000, 0x7FFF, hw.banks, hw.banksSize, board.bank * 0x4000u);
}

static struct ArcCell compgolfBack(unsigned column, unsigned row) {
	const uint8_t* const v = board.memory + 0x1800 + 2 * ((column & 15) | (row & 15) << 4 | (column & 16) << 4 | (row & 16) << 5);
	return (struct ArcCell) { v[1] | (v[0] & 1u) << 8, pens[PLAIN] + 8 * (v[0] >> 1 & 31), false, false };
}

static struct ArcCell compgolfText(unsigned column, unsigned row) {
	const uint8_t* const v = board.memory + 0x1000 + 2 * (row * 32 + column);
	return (struct ArcCell) { v[1] | (unsigned) v[0] << 8, pens[CLEAR_8] + 8 * (v[0] >> 2 & 15), false, false };
}

static void compgolfDraw(void) {
	const uint8_t* const c = board.scroll;
	canvasesStart(0);
	arcMap(&back, &hw.tiles[TILES], 32, 32, c[ACROSS] | (unsigned) c[ACROSS_HIGH] << 8, c[DOWN] | (unsigned) c[DOWN_HIGH] << 8, false, false, compgolfBack);
	arcMap(&front, &hw.tiles[LETTERS], 32, 32, 0, 0, false, false, compgolfText);
	for (const uint8_t* s = board.memory + 0x2000; s < board.memory + 0x2060; s += 4) {
		const uint16_t* const its = pens[CLEAR_8] + (s[0] & 8);
		uint32_t const code = s[1] | (s[0] & 0xC0u) << 2;
		arcDraw(&middle, &hw.tiles[SPRITES], code, its, s[0] & 4, false, 240 - s[3], s[2]);
		if (s[0] & 0x10) {
			arcDraw(&middle, &hw.tiles[SPRITES], code + 1, its, s[0] & 4, false, 240 - s[3], s[2] + 16);
		}
	}
	compose(0, true, false);
}

static bool compgolfPictures(void) {
	static const struct Shape sprites = { 16, 3, 2, 1024, 256, { 0, 0x8000 * 8, 0x10000 * 8 }, { 128, 0 }, false, false };
	static const struct Shape tiles = { 16, 3, 4, 512, 512, { 0x8000 * 8, 0, 4 }, { 0, 128, 256, 384 }, false, false };
	static const struct Shape letters = { 8, 3, 2, 1024, 128, { 0x4000 * 8 + 4, 0, 4 }, { 0, 64 }, false, false };
	struct ArcMemory* const to = arcMemory("bgtiles");
	const struct ArcMemory* const from = arcMemory("bgtiles2");
	if (!to || to->size < 0x10000 || !from || from->size < 0x4000) {
		return false;
	}
	for (unsigned i = 0; i < 0x4000; i++) {  // the third plane has two tiles' halves in each byte
		to->data[0x8000 + i] = (uint8_t) (from->data[i] << 4), to->data[0xC000 + i] = from->data[i] & 0xF0;
	}
	return tilesLoad(SPRITES, "sprites", &sprites) && tilesLoad(TILES, "bgtiles", &tiles) && tilesLoad(LETTERS, "chars", &letters) && huesOld(false);
}

// --- chanbara ---

static uint8_t chanbaraRead(uint32_t a) {
	return a >= 0x2000 && a < 0x2004 ? port(a & 3) : 0;
}

static void chanbaraPorts(unsigned n, uint8_t data) {
	if (!n) {
		board.scroll[DOWN] = data;
		return;
	}
	board.scroll[DOWN_HIGH] = data & 1, board.flip = data >> 1 & 1;
	bankTo(&board.bank, data >> 2 & 1);
}

static struct ArcCell chanbaraBack(unsigned column, unsigned row) {
	const uint8_t* const v = board.memory + 0x1800 + row * 16 + column;
	return (struct ArcCell) { v[0], pens[PLAIN] + 8 * (v[0x200] >> 1 & 31), false, v[0x200] & 1 };
}

static struct ArcCell chanbaraText(unsigned column, unsigned row) {
	const uint8_t* const v = board.memory + 0x800 + row * 32 + column;
	return (struct ArcCell) { v[0] | (v[0x400] & 1u) << 8, pens[CLEAR_4] + 0x40 + 4 * (v[0x400] >> 1 & 31), false, false };
}

static void chanbaraDraw(void) {
	canvasesStart(0);
	arcMap(&back, &hw.tiles[TILES], 16, 32, 0, board.scroll[DOWN] | (unsigned) board.scroll[DOWN_HIGH] << 8, false, false, chanbaraBack);
	arcMap(&front, &hw.tiles[LETTERS], 32, 32, 0, 0, false, false, chanbaraText);
	for (const uint8_t* s = board.memory + 0x1000; s < board.memory + 0x1080; s += 4) {
		uint8_t const more = s[0x80];
		if (!(s[0] & 1)) {
			continue;
		}
		const uint16_t* const its = pens[more & 0x80 ? CLEAR_8 : LOW_8] + 0x80 + 8 * (more & 15);
		uint32_t const code = s[1] | (more & 0x10u) << 5 | (more & 0x20u) << 5 | (more & 0x40u) << 2;
		bool const flipX = s[0] & 4, flipY = s[0] & 2;
		int const x = (240 - s[3]) & 0xFF, y = (240 - s[2]) & 0xFF;
		if (s[0] & 0x10) {
			arcDraw(&middle, &hw.tiles[SPRITES], (code & ~1u) | !flipY, its, flipX, flipY, x, y);
			arcDraw(&middle, &hw.tiles[SPRITES], (code & ~1u) | flipY, its, flipX, flipY, x, y - 16);
		} else {
			arcDraw(&middle, &hw.tiles[SPRITES], code, its, flipX, flipY, x, y);
		}
	}
	compose(7, false, board.flip);
}

static bool chanbaraPictures(void) {
	static const struct Shape letters = { 8, 2, 2, 512, 64, { 0, 4 }, { 0x1000 * 8, 0 }, false, false };
	static const struct Shape sprites = { 16, 3, 2, 2048, 256, { 0x20000 * 8, 0x10000 * 8, 0 }, { 128, 0 }, false, false };
	static const struct Shape tiles = { 16, 3, 4, 256, 256, { 0x4000 * 8, 0, 4 }, { 0x2000 * 8 + 128, 0, 0x2000 * 8, 128 }, false, false };
	struct ArcMemory* const to = arcMemory("gfx3");
	const struct ArcMemory *const from = arcMemory("gfx4"), *const proms = promsOf(0x300);
	if (!to || to->size < 0x8000 || !from || from->size < 0x2000 || !proms) {
		return false;
	}
	for (unsigned i = 0; i < 0x2000; i++) {
		uint8_t* const half = to->data + 0x4000 + (i & 0x1000) * 2 + (i & 0xFFF);
		half[0] = (uint8_t) (from->data[i] << 4), half[0x1000] = from->data[i] & 0xF0;
	}
	for (unsigned i = 0; i < 0x100; i++) {
		hw.hues[i] = (proms->data[i] * 2u & 15) * 0x110000 | (proms->data[0x100 + i] * 2u & 15) * 0x1100 | (proms->data[0x200 + i] * 2u & 15) * 0x11;
	}
	return tilesLoad(LETTERS, "gfx1", &letters) && tilesLoad(SPRITES, "sprites", &sprites) && tilesLoad(TILES, "gfx3", &tiles);
}

// --- metlclsh ---

enum { SCROLL_HOW = 0, SCROLL_LOW = 1 };

static uint8_t metlclshRead(uint32_t a) {
	return a >= 0xC000 && a < 0xC004 ? port(a & 3) : a >= 0xFFF0 ? hw.program[a] : 0;
}

static void metlclshWrite(uint32_t a, uint8_t data) {
	(void) data;
	if (a == 0xC0C2) {
		board.sub.irq = 1;
	} else if (a == 0xC0C3) {
		board.nmiLine &= 2;
	}
}

static uint8_t subRead(uint16_t a) {
	if (a >= 0xC000 && a < 0xC004) {
		return (uint8_t) (a == 0xC003 ? (*hw.port[3] & 0x7F) | (arcTicks(&board.subClock, board.sub.clock) < blankTicks() ? 0x80 : 0) : *hw.port[a & 3]);
	}
	return a >= 0xD000 && a < 0xD800 ? (board.bank ? board.memory[0x5000 + (a & 0x7FF)] : board.other[a & 0x7FF]) : 0;
}

static void subWrite(uint16_t a, uint8_t data) {
	if (a >= 0xD000 && a < 0xD800) {  // the map, or one bit of each byte of another memory
		if (board.select) {
			uint8_t* const other = &board.other[a & 0x7FF];
			*other = (uint8_t) ((*other & ~board.select) | (data & board.select));
		} else {
			board.memory[0x5000 + (a & 0x7FF)] = data;
		}
		return;
	}
	switch (a) {
	case 0xC000: board.colors = data & 4 ? board.colors : data & 3; break;
	case 0xC0C0:
		if (!(board.nmiLine & 1)) {
			mainNmi();
			board.nmiLine |= 1;
		}
		break;
	case 0xC0C1: board.sub.irq = 0; break;
	case 0xE301: board.flip = data & 1; break;
	case 0xE401: board.bank = data & 1, board.select = (uint8_t) (data & 1 ? 0 : 1u << (data >> 1 & 7)); break;
	case 0xE402: case 0xE403: board.scroll[a & 1] = data; break;
	case 0xE417: board.nmiLine &= 1; break;
	default: break;
	}
}

static void metlclshCoin(void) {
	if (!(board.nmiLine & 2)) {
		arc6809Nmi(&board.sub);
		board.nmiLine |= 2;
	}
}

static struct ArcCell metlclshBack(unsigned column, unsigned row) {
	unsigned const at = (row & 7) | (row & 8) << 4 | (column & 15) << 3 | (column & 16) << 4;
	return (struct ArcCell) { board.memory[0x5000 + at] + board.colors * 128u, pens[CLEAR_8] + 0x10, false, false };
}

static struct ArcCell metlclshCell(unsigned column, unsigned row, bool front) {
	const uint8_t* const v = board.memory + 0x5800 + row * 32 + column;
	return (struct ArcCell) { v[0] | (v[0x400] & 3u) << 8, pens[!(v[0x400] & 0x80) == front ? CLEAR_4 : NOTHING] + 0x20 + 4 * (v[0x400] >> 5 & 3), false, false };
}

static struct ArcCell metlclshText(unsigned column, unsigned row) {
	return metlclshCell(column, row, true);
}

static struct ArcCell metlclshUnder(unsigned column, unsigned row) {
	return metlclshCell(column, row, false);
}

static void metlclshDraw(void) {
	const uint8_t *const low = board.memory + 0x4800, *const high = board.memory + 0x4C00;
	for (unsigned i = 0; i < 0x30; i++) {
		hw.hues[i] = (low[i] & 15u) * 0x110000 | (low[i] >> 4) * 0x1100u | (high[i] & 15u) * 0x11;
	}
	canvasesStart(0x10);
	arcMap(&back, &hw.tiles[LETTERS], 32, 32, 0, 0, false, false, metlclshUnder);
	if (board.scroll[SCROLL_HOW] & 8) {
		arcMap(&back, &hw.tiles[TILES], 32, 16, board.scroll[SCROLL_LOW] | (board.scroll[SCROLL_HOW] & 2u) << 7, 0, true, false, metlclshBack);
	}
	for (const uint8_t* s = board.memory + 0x6800; s < board.memory + 0x6A00; s += 4) {
		if (!(s[0] & 1)) {
			continue;
		}
		const uint16_t* const its = pens[CLEAR_8] + (s[0] & 8);
		bool const flipX = s[0] & 4, flipY = s[0] & 2;
		uint32_t const code = s[1] | (s[0] & 0x60u) << 3;
		int const x = 240 - s[3] < -7 ? 496 - s[3] : 240 - s[3], y = 240 - s[2];
		for (int again = 0; again <= 256; again += 256) {
			if (s[0] & 0x10) {
				arcDraw(&middle, &hw.tiles[SPRITES], code & ~1u, its, flipX, flipY, x, y + (flipY ? 0 : -16) + again);
				arcDraw(&middle, &hw.tiles[SPRITES], code | 1, its, flipX, flipY, x, y + (flipY ? -16 : 0) + again);
			} else {
				arcDraw(&middle, &hw.tiles[SPRITES], code, its, flipX, flipY, x, y + again);
			}
		}
	}
	arcMap(&front, &hw.tiles[LETTERS], 32, 32, 0, 0, false, false, metlclshText);
	compose(0, false, board.flip);
}

static bool metlclshPictures(void) {
	static const struct Shape sprites = { 16, 3, 2, 1024, 256, { 0x10000 * 8, 0x8000 * 8, 0 }, { 128, 0 }, false, false };
	static const struct Shape tiles = { 16, 3, 2, 512, 256, { 0x8000 * 8, 0x4000 * 8, 0 }, { 0, 128 }, true, false };
	static const struct Shape letters = { 8, 2, 2, 1024, 64, { 0, 4 }, { 0x2000 * 8, 0 }, false, false };
	return tilesLoad(SPRITES, "sprites", &sprites) && tilesLoad(TILES, "bgtiles", &tiles) && tilesLoad(LETTERS, "fgtiles", &letters);
}

// --- thedeep ---

static uint8_t thedeepRead(uint16_t a) {
	if (a >= 0xF000 && a < 0xF800) {
		return chipRead(BAC06_MAP, a & 0x7FF, true);
	} else if (a >= 0xF800 && a < 0xF840) {
		return chipRead(BAC06_COLUMNS, a & 0x3F, true);
	}
	switch (a) {
	case 0xE000:
		mainIrq(false);
		return board.fromGuard;
	case 0xE004: {
		uint8_t const coin = board.answer;
		board.answer = 0;
		return coin;
	}
	case 0xE008: case 0xE009: case 0xE00A: case 0xE00B: return port(a & 3);
	default: return a >= 0xF840 && a < 0xF900 ? board.memory[a & (MEMORY - 1)] : 0;
	}
}

static void thedeepWrite(uint16_t a, uint8_t data) {
	if (a >= 0xF000 && a < 0xF800) {
		chipWrite(BAC06_MAP, a & 0x7FF, data, true);
	} else if (a >= 0xF800 && a < 0xF840) {
		chipWrite(BAC06_COLUMNS, a & 0x3F, data, true);
	} else if (a >= 0xF840 && a < 0xF900) {
		board.memory[a & (MEMORY - 1)] = data;
	} else if (a >= 0xE200 && a < 0xE208) {
		chipWrite(BAC06_CONTROL, a & 7, data, true);
	} else if (a >= 0xE210 && a < 0xE218) {
		chipWrite(BAC06_SCROLL, a & 7, data, true);
	} else if (a == 0xE000) {
		guardTell(data);
	} else if (a == 0xE004) {
		board.enable = data;
		board.nmiLine = data ? board.nmiLine : 0;
	} else if (a == 0xE00C) {
		decoSoundLatch(nowTicks(), data);
	}
}

static void thedeepLine(unsigned line) {
	if (!line) {
		nmiAsk();
	} else if (line == 127 || line == 128) {
		board.guard.int1 = line == 127;
	}
}

static uint8_t thedeepGuardIn(unsigned n) {
	return n == 0 ? guardCoins(4) : n == 2 ? board.toGuard : 0xFF;
}

static void thedeepGuardOut(unsigned n, uint8_t data) {
	enum { P2 = 0xA0 - 0x80 };
	if (n == 1) {
		board.flip = !(data & 1);
		bankTo(&board.bank, data >> 1 & 3);
	} else if (n == 2) {
		board.guardPort = data;
	} else if (n == 3) {
		uint8_t const fell = (uint8_t) (~data & board.guardPins);
		if (fell & 1) {
			mainIrq(true);
		}
		if (fell & 2) {
			board.guard.int0 = 0;
		}
		if (fell & 0x10) {
			board.answer = 1;
		}
		if (fell & 0x40) {
			board.fromGuard = board.guardPort;
		}
		board.strong |= fell >> 7;  // what the main processor wrote is on port 2 from here on, whatever its own latch pulls down
		board.guardPins = data;
	}
	if (board.strong) {
		board.guard.sfr[P2] = 0xFF;
	}
}

static struct ArcCell thedeepText(unsigned column, unsigned row) {
	const uint8_t* const v = board.memory + 0x6800 + 2 * (row * 32 + column);
	return (struct ArcCell) { v[0] | (unsigned) v[1] << 8, pens[CLEAR_4] + 4 * (v[1] >> 4), false, false };
}

static void thedeepDraw(void) {
	enum { LIST = 0x200 };
	static uint8_t lines[HEIGHT][BAC06_WIDTH];
	struct Bac06Look const look = { .large = &hw.tiles[TILES], .turned = true };
	uint16_t list[LIST];
	int const top = hw.machine->top, height = arcOutput.height;
	canvasesStart(0);
	chipDraw(&look, 0x100);
	for (unsigned i = 0; i < LIST; i++) {
		list[i] = (uint16_t) (board.memory[0x6400 + 2 * i] | board.memory[0x6401 + 2 * i] << 8);
	}
	mxc06Draw(list, LIST, &hw.tiles[SPRITES], false, board.frames & 1, top, top + height, lines);
	for (int y = 0; y < height; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			uint8_t const dot = lines[y][x];
			dots[1][(unsigned) (top + y) * WIDTH + x] = dot ? (uint16_t) (0x80 + (dot & 0x7F)) : ARC_CLEAR;
		}
	}
	arcMap(&front, &hw.tiles[LETTERS], 32, 32, 0, 0, false, false, thedeepText);
	compose(0, false, board.flip);
}

static bool thedeepPictures(void) {
	static const struct Shape letters = { 8, 2, 2, 1024, 64, { 0, 4 }, { 0x2000 * 8, 0 }, false, false };
	static const struct Shape tiles = { 16, 4, 2, 2048, 256, { 0, 0x10000 * 8, 0x20000 * 8, 0x30000 * 8 }, { 128, 0 }, false, false };
	const struct ArcMemory* const proms = promsOf(0x600);
	for (unsigned i = 0; proms && i < 0x200; i++) {
		uint8_t const pair = proms->data[0x400 + i];
		hw.hues[i] = (pair & 15u) * 0x110000 | (pair >> 4) * 0x1100u | (proms->data[0x200 + i] & 15u) * 0x11;
	}
	return proms && tilesLoad(LETTERS, "text", &letters) && tilesLoad(TILES, "bg_gfx", &tiles) && tilesLoad(SPRITES, "sprites", &tiles);
}

// --- The boards ---

#define THE_END { 0, 0 }
static const struct Range brkthruRam[] = { { 0x0400, 0x0BFF }, { 0x0000, 0x03FF }, { 0x0C00, 0x17FF }, THE_END };
static const struct Range darwinRam[] = { { 0x1400, 0x1BFF }, { 0x0000, 0x00FF }, { 0x1000, 0x13FF }, { 0x1C00, 0x1FFF }, THE_END };
static const struct Range sidepcktRam[] = { { 0x0000, 0x0FFF }, { 0x1000, 0x13FF }, { 0x1800, 0x1BFF }, { 0x2000, 0x20FF }, THE_END };
static const struct Range exprraidRam[] = { { 0x0000, 0x0FFF }, THE_END };
static const struct Range shootoutRam[] = { { 0x0000, 0x0FFF }, { 0x1100, 0x19FF }, { 0x2000, 0x2FFF }, THE_END };
static const struct Range shootoutjRam[] = { { 0x0000, 0x0FFF }, { 0x1100, 0x17FF }, { 0x2000, 0x21FF }, { 0x3000, 0x3FFF }, THE_END };
static const struct Range pcktgalRam[] = { { 0x0000, 0x07FF }, { 0x1000, 0x11FF }, THE_END };
static const struct Range firetrapRam[] = { { 0xC000, 0xCFFF }, { 0xD000, 0xE7FF }, { 0xE800, 0xE97F }, THE_END };
static const struct Range compgolfRam[] = { { 0x0000, 0x07FF }, { 0x1000, 0x20FF }, THE_END };
static const struct Range chanbaraRam[] = { { 0x0000, 0x07FF }, { 0x0800, 0x10FF }, { 0x1800, 0x1BFF }, THE_END };
static const struct Range metlclshRam[] = { { 0x8000, 0x9FFF }, { 0xC800, 0xC8FF }, { 0xCC00, 0xCCFF }, { 0xD800, 0xDFFF }, { 0xE800, 0xE9FF }, THE_END };
static const struct Range thedeepRam[] = { { 0xC000, 0xDFFF }, { 0xE400, 0xE7FF }, { 0xE800, 0xEFFF }, { 0xF900, 0xFFFF }, THE_END };

static const struct DecoPlace brkthruPlaces[] = { { 0x2000, 0x2001, DECO_OPL }, { 0x4000, 0x4000, DECO_LATCH }, { 0x6000, 0x6001, DECO_OPN } };
static const struct DecoPlace sidepcktPlaces[] = { { 0x1000, 0x1001, DECO_OPN }, { 0x2000, 0x2001, DECO_OPL }, { 0x3000, 0x3000, DECO_LATCH } };
static const struct DecoPlace exprraidPlaces[] = { { 0x2000, 0x2001, DECO_OPN }, { 0x4000, 0x4001, DECO_OPL }, { 0x6000, 0x6000, DECO_LATCH } };
static const struct DecoPlace shootoutPlaces[] = { { 0x4000, 0x4001, DECO_OPN }, { 0xA000, 0xA000, DECO_LATCH } };
static const struct DecoPlace shootoutjPlaces[] = { { 0x2800, 0x2801, DECO_OPN }, { 0x1000, 0x10FF, DECO_BOARD }, { 0x1800, 0x1800, DECO_BOARD } };
static const struct DecoPlace pcktgalPlaces[] = { { 0x0800, 0x0801, DECO_OPN }, { 0x1000, 0x1001, DECO_OPL }, { 0x1800, 0x1800, DECO_VOICE },
	{ 0x2000, 0x2000, DECO_BOARD }, { 0x3000, 0x3000, DECO_LATCH } };
static const struct DecoPlace firetrapPlaces[] = { { 0x1000, 0x1001, DECO_OPL }, { 0x2000, 0x2000, DECO_VOICE }, { 0x2400, 0x2400, DECO_BOARD },
	{ 0x2800, 0x2800, DECO_BOARD }, { 0x3400, 0x3400, DECO_LATCH } };
static const struct DecoPlace compgolfPlaces[] = { { 0x3800, 0x3801, DECO_OPN }, { 0x3000, 0x3003, DECO_BOARD } };
static const struct DecoPlace chanbaraPlaces[] = { { 0x3800, 0x3801, DECO_OPN }, { 0x2000, 0x2003, DECO_BOARD } };
static const struct DecoPlace metlclshPlaces[] = { { 0xD000, 0xD001, DECO_OPN }, { 0xE000, 0xE001, DECO_OPL }, { 0xC000, 0xC0FF, DECO_BOARD },
	{ 0xFFF0, 0xFFFF, DECO_BOARD } };
static const struct DecoPlace thedeepPlaces[] = { { 0x0800, 0x0801, DECO_OPN }, { 0x3000, 0x3000, DECO_LATCH } };

#define PLACES(list) .places = list, .count = sizeof(list) / sizeof(list[0])
#define TWO_CHIPS .opn = 1500000, .opl = 3000000, .oplAsks = true, .latchNmi = true, .hertz = 1500000, .programFrom = 0x8000
static const struct DecoSound brkthruSound = { TWO_CHIPS, PLACES(brkthruPlaces), .cpu = DECO_6809, .ramSize = 0x2000, .psgGain = 0.10, .fmGain = 0.50,
	.oplGain = 1.0 };
static const struct DecoSound sidepcktSound = { TWO_CHIPS, PLACES(sidepcktPlaces), .cpu = DECO_6502, .kind = ARC_6502, .ramSize = 0x1000, .psgGain = 0.25,
	.fmGain = 0.25, .oplGain = 1.0 };
static const struct DecoSound exprraidSound = { TWO_CHIPS, PLACES(exprraidPlaces), .cpu = DECO_6809, .ramSize = 0x2000, .psgGain = 0.30, .fmGain = 0.30,
	.oplGain = 0.60 };
static const struct DecoSound shootoutSound = { PLACES(shootoutPlaces), .cpu = DECO_6502, .kind = ARC_6502, .hertz = 1500000, .programFrom = 0xC000,
	.ramSize = 0x800, .opn = 1500000, .opnAsks = true, .latchNmi = true, .psgGain = 1.0, .fmGain = 1.0 };
#define SHOOTOUTJ_SOUND PLACES(shootoutjPlaces), .cpu = DECO_6502, .hertz = 2000000, .programFrom = 0x8000, .opn = 1500000, .opnAsks = true, \
	.psgGain = 1.0, .fmGain = 1.0, .read = shootoutjRead, .write = shootoutjWrite, .ports = shootoutPorts
static const struct DecoSound shootoutjSound = { SHOOTOUTJ_SOUND, .kind = ARC_6502 }, shootoutkSound = { SHOOTOUTJ_SOUND, .kind = ARC_DECO_222 };
#define PCKTGAL_SOUND PLACES(pcktgalPlaces), .cpu = DECO_6502, .hertz = 1500000, .programFrom = 0x8000, .ramSize = 0x800, .opn = 1500000, .opl = 3000000, \
	.opl2 = true, .voice = 384000, .voiceKind = DECO_VOICE_HOLD, .latchNmi = true, .latchEach = true, .psgGain = 0.60, .fmGain = 0.60, .oplGain = 1.0, \
	.voiceGain = 0.70, .write = pcktgalSound
static const struct DecoSound pcktgalSound222 = { PCKTGAL_SOUND, .kind = ARC_DECO_222 }, pcktgalSoundPlain = { PCKTGAL_SOUND, .kind = ARC_6502 };
static const struct DecoSound firetrapSoundHalf = { PLACES(firetrapPlaces), .cpu = DECO_6502, .kind = ARC_6502, .hertz = 1500000, .programFrom = 0x8000,
	.ramSize = 0x800, .opl = 3000000, .voice = 375000, .voiceKind = DECO_VOICE_LATE, .latchNmi = true, .oplGain = 1.0, .voiceGain = 0.30, .write = firetrapSound };
static const struct DecoSound compgolfSound = { PLACES(compgolfPlaces), .cpu = DECO_6809, .hertz = 2000000, .programFrom = 0x8000, .opn = 1500000,
	.opnAsks = true, .psgGain = 1.0, .fmGain = 1.0, .read = compgolfRead, .write = compgolfWrite, .ports = compgolfPorts };
static const struct DecoSound chanbaraSound = { PLACES(chanbaraPlaces), .cpu = DECO_6809, .hertz = 1500000, .programFrom = 0x8000, .opn = 1500000,
	.opnAsks = true, .psgGain = 1.0, .fmGain = 1.0, .read = chanbaraRead, .ports = chanbaraPorts };
static const struct DecoSound metlclshSound = { PLACES(metlclshPlaces), .cpu = DECO_6809, .hertz = 1500000, .programTo = 0x7FFF, .opn = 1500000, .opl = 3000000,
	.oplAsks = true, .psgGain = 0.10, .fmGain = 0.50, .oplGain = 0.50, .read = metlclshRead, .write = metlclshWrite };
static const struct DecoSound thedeepSound = { PLACES(thedeepPlaces), .cpu = DECO_6502, .kind = ARC_65C02, .hertz = 1500000, .programFrom = 0x8000,
	.ramSize = 0x800, .opn = 3000000, .opnAsks = true, .latchNmi = true, .psgGain = 1.0, .fmGain = 1.0 };

#define DECO_SCREEN .lines = 272, .top = 8, .height = 240
#define OLD_SCREEN .lines = 262, .top = 8, .height = 240
#define BRKTHRU .main = MAIN_6809, .hertz = 1500000, DECO_SCREEN, .ports = { "P1", "P2", "DSW1", "DSW2_COIN", "FLIP" }, .blankPort = 1, .blankBit = 0x80, \
	.blankLow = true, .coins = { { 3, 0xE0 } }, .rom = 0x4000, .sound = &brkthruSound, .read = brkthruRead, .write = brkthruWrite, .banks = brkthruBanks, \
	.blankStart = brkthruBlank, .coin = brkthruCoin, .pictures = brkthruPictures, .draw = brkthruDraw
#define SIDEPCKT .main = MAIN_6809, .hertz = 2000000, .lines = 272, .top = 16, .height = 224, .refresh = 58, .blank = 2500, \
	.ports = { "P1", "P2", "DSW1", "DSW2" }, .ram = sidepcktRam, .rom = 0x4000, .sound = &sidepcktSound, .read = sidepcktRead, .write = sidepcktWrite, \
	.blankStart = mainNmi, .pictures = sidepcktPictures, .draw = sidepcktDraw
#define EXPRRAID .main = MAIN_6502, .hertz = 1500000, OLD_SCREEN, .ports = { "DSW0", "IN1", "IN2", "DSW1", "IN0" }, .blankPort = 4, .blankBit = 2, \
	.ram = exprraidRam, .rom = 0x4000, .sound = &exprraidSound, .read = exprraidRead, .write = exprraidWrite, .coin = exprraidCoin, \
	.pictures = exprraidPictures, .draw = exprraidDraw
#define SHOOTOUT OLD_SCREEN, .ports = { "DSW1", "P1", "P2", "DSW2" }, .blankPort = 3, .blankBit = 0x80, .blankLow = true, .coins = { { 2, 0xC0 } }, \
	.coinsHigh = true, .banks = shootoutBanks, .coin = mainNmi, .pictures = shootoutPictures, .draw = shootoutDraw
#define PCKTGAL .main = MAIN_6502, .kind = ARC_6502, .hertz = 2000000, .lines = 272, .top = 16, .height = 224, .refresh = 60, .blank = 0, \
	.ports = { "P1", "P2", "DSW" }, .ram = pcktgalRam, .rom = 0x8000, .read = pcktgalRead, .write = pcktgalWrite, .banks = pcktgalBanks, \
	.blankStart = mainNmi, .pictures = pcktgalPictures, .draw = pcktgalDraw
#define FIRETRAP .main = MAIN_Z80, .hertz = 6000000, DECO_SCREEN, .ports = { "IN0", "IN1", "IN2", "DSW0", "DSW1", "COINS" }, .blankPort = 2, .blankBit = 0x80, \
	.ram = firetrapRam, .sound = &firetrapSoundHalf, .read = firetrapRead, .write = firetrapWrite, .banks = firetrapBanks, .line = firetrapLine, \
	.pictures = firetrapPictures, .draw = firetrapDraw
static const struct Machine machines[] = {
	{ .name = "brkthru", .watched = { 3, 0x0000, 0x0800, 0x1000 }, BRKTHRU, .ram = brkthruRam },
	{ .name = "darwin", .watched = { 3, 0x0000, 0x1000, 0x1800 }, BRKTHRU, .ram = darwinRam, .turned = 0x1000 },
	{ .name = "sidepckt", .watched = { 4, 0x0800, 0x1000, 0x1800, 0x2000 }, SIDEPCKT, .tight = true, .guardIn = sidepcktGuardIn, .guardOut = sidepcktGuardOut },
	{ .name = "sidepcktb", .watched = { 4, 0x0800, 0x1000, 0x1800, 0x2000 }, SIDEPCKT },
	{ .name = "exprraid", .watched = { 1, 0x0800 }, EXPRRAID, .kind = ARC_DECO_CPU16, .coins = { { 2, 0xC0 }, { 3, 0x40 } } },
	{ .name = "wexpressb2", .watched = { 1, 0x0800 }, EXPRRAID, .kind = ARC_6502, .coins = { { 2, 0xC0 }, { 3, 0x40 } }, .turned = 0x3800 },
	{ .name = "wexpressb3", .watched = { 1, 0x0800 }, EXPRRAID, .kind = ARC_6502, .coins = { { 2, 0xC0 }, { 3, 0x40 } }, .turned = 0xFFC0 },
	{ .name = "shootout", .watched = { 5, 0x0800, 0x1100, 0x1800, 0x2000, 0x2800 }, SHOOTOUT, .main = MAIN_6502, .kind = ARC_DECO_222, .hertz = 2000000, .ram = shootoutRam, .sound = &shootoutSound,
		.read = shootoutRead, .write = shootoutWrite },
	{ .name = "shootoutj", .watched = { 5, 0x0800, 0x1100, 0x2000, 0x3000, 0x3800 }, SHOOTOUT, .main = MAIN_SOUND, .hertz = 2000000, .ram = shootoutjRam, .sound = &shootoutjSound },
	{ .name = "shootoutk", .watched = { 5, 0x0800, 0x1100, 0x2000, 0x3000, 0x3800 }, SHOOTOUT, .main = MAIN_SOUND, .hertz = 2000000, .ram = shootoutjRam, .sound = &shootoutkSound },
	{ .name = "pcktgal", .watched = { 1, 0x1000 }, PCKTGAL, .sound = &pcktgalSound222 },
	{ .name = "pcktgal2", .watched = { 1, 0x1000 }, PCKTGAL, .sound = &pcktgalSoundPlain },
	{ .name = "bootleg", .watched = { 1, 0x1000 }, PCKTGAL, .sound = &pcktgalSound222 },
	{ .name = "firetrap", .watched = { 5, 0xC800, 0xD000, 0xD800, 0xE000, 0xE800 }, FIRETRAP, .tight = true, .guardIn = firetrapGuardIn, .guardOut = firetrapGuardOut },
	{ .name = "firetrapbl", .watched = { 5, 0xC800, 0xD000, 0xD800, 0xE000, 0xE800 }, FIRETRAP },
	{ .name = "compgolf", .watched = { 3, 0x1000, 0x1800, 0x2000 }, .main = MAIN_SOUND, .hertz = 2000000, .lines = 272, .left = 8, .top = 8, .height = 240, .refresh = 60, .blank = 2500,
		.ports = { "P1", "P2", "DSW1", "DSW2" }, .blankPort = 1, .blankBit = 0x80, .ram = compgolfRam, .sound = &compgolfSound, .banks = dataBanks,
		.blankStart = mainNmi, .pictures = compgolfPictures, .draw = compgolfDraw },
	{ .name = "chanbara", .watched = { 3, 0x0800, 0x1000, 0x1800 }, .main = MAIN_SOUND, .hertz = 1500000, DECO_SCREEN, .ports = { "DSW1", "SYSTEM", "P2", "P1" }, .blankPort = 1, .blankBit = 0x80,
		.ram = chanbaraRam, .sound = &chanbaraSound, .banks = dataBanks, .pictures = chanbaraPictures, .draw = chanbaraDraw },
	{ .name = "metlclsh", .watched = { 4, 0x8800, 0xC800, 0xD800, 0xE800 }, .main = MAIN_SOUND, .hertz = 1500000, DECO_SCREEN, .tight = true, .ports = { "IN0", "IN1", "IN2", "DSW" }, .blankPort = 3,
		.blankBit = 0x80, .coins = { { 2, 0xC0 }, { 3, 0x40 } }, .ram = metlclshRam, .sound = &metlclshSound, .coin = metlclshCoin,
		.pictures = metlclshPictures, .draw = metlclshDraw },
	{ .name = "thedeep", .watched = { 4, 0xC800, 0xD000, 0xE400, 0xE800 }, .main = MAIN_Z80, .hertz = 6000000, .lines = 272, .height = 248, .refresh = 60, .blank = 0, .mameLines = 248, .tight = true,
		.ports = { "e008", "e009", "e00a", "e00b", "COINS" }, .ram = thedeepRam, .sound = &thedeepSound, .read = thedeepRead, .write = thedeepWrite,
		.banks = firetrapBanks, .line = thedeepLine, .guardIn = thedeepGuardIn, .guardOut = thedeepGuardOut, .pictures = thedeepPictures,
		.draw = thedeepDraw },
};

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
	board.subClock = (struct ArcClock) { (uint64_t) 1500000 * arcCpuPercent / 100, BASE_HERTZ, board.subClock.rest };
	board.guardClock.hertz = GUARD_HERTZ, board.guardClock.base = (uint64_t) BASE_HERTZ * ARC_8051_DIVIDER;
}

static void banksMap(void) {
	if (hw.machine->banks) {
		hw.machine->banks();
	}
	if (hw.machine->sound->write == pcktgalSound) {
		pcktgalSoundBank();
	} else if (hw.machine->sound->write == firetrapSound) {
		firetrapSoundBank();
	}
}

static void stateLoaded(void) {
	arc6809Loaded(&board.m6809);
	arc6809Loaded(&board.sub);
	arc6502Loaded(&board.m6502);
	arcZ80Loaded(&board.z80);
	arc8051Loaded(&board.guard);
	board.m6502.event = board.z80.event = INT64_MAX;
	clocksSet();
	board.clock.rest %= board.clock.base, board.subClock.rest %= board.subClock.base, board.guardClock.rest %= board.guardClock.base;
	board.rest %= BASE_HERTZ;
	board.bank &= 15, board.soundBank &= 1, board.flip &= 1, board.late &= 1, board.nmiLine &= 3, board.colors &= 15;
	banksMap();
}

static void unload(void) {
	for (unsigned i = 0; i < TILE_SETS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	free(hw.wide);
	memset(&hw, 0, sizeof(hw));
}

static bool soundLoad(void) {
	const struct Machine* const m = hw.machine;
	const struct ArcMemory* from = arcMemory("audiocpu");
	struct DecoSound sound = *m->sound;
	from = from ? from : arcMemory("slave");
	if (m->main == MAIN_SOUND) {
		sound.program = hw.program;
	} else {
		if (!from) {
			return false;
		}
		sound.program = hw.sound = from->data;
	}
	// Some have their program lower in its ROMs than their processor sees it.
	uint32_t const start = m->main == MAIN_SOUND && m->sound->ports == shootoutPorts ? 0x8000 : m->sound == &shootoutSound ? 0xC000 :
		m->sound == &firetrapSoundHalf ? 0x8000 : 0;
	uint32_t const size = m->main == MAIN_SOUND ? hw.programSize : (uint32_t) from->size;
	if (start) {
		hw.wide = calloc(1, 0x10000);
		if (!hw.wide || size < 0x10000 - start) {
			return false;
		}
		memcpy(hw.wide + start, sound.program, 0x10000 - start);
		sound.program = hw.wide;
	} else if (size < 0x10000) {
		return false;
	}
	sound.mameRate = m->main == MAIN_SOUND ? (uint32_t) mameRate() : 0;
	decoSoundLoad(&sound, BASE_HERTZ);
	return true;
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(arcGame.set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	if (!m) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const guard = arcMemory("mcu"), *const sub = arcMemory("sub");
	const struct ArcMemory* const data = arcMemory("bgdata") ? arcMemory("bgdata") : arcMemory("user1");
	bool good = program && program->size >= 0x10000 && (!m->guardIn || (guard && guard->size >= 0x1000));
	good = good && (m->sound != &metlclshSound || (sub && sub->size >= 0x10000)) && (m->banks != dataBanks || data);
	if (good) {
		hw.program = program->data, hw.programSize = (uint32_t) program->size;
		hw.banks = data ? data->data : NULL, hw.banksSize = data ? (uint32_t) data->size : 0;
		hw.guarded = m->guardIn != NULL;
	}
	if (good && !strcmp(arcGame.wiredAs->name, "wexpressb1")) {  // a CPU16's program with a 6502's vectors
		for (unsigned i = 0; i < 6; i++) {
			static const uint16_t to[] = { 0xFFF7, 0xFFF6, 0xFFF1, 0xFFF0, 0xFFF3, 0xFFF2 };
			program->data[to[i]] = program->data[0xFFFA + i];
		}
	}
	good = good && m->pictures();
	pensMake();
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(m->ports[i] ? m->ports[i] : "none");
	}
	memset(&bus6809, 0, sizeof(bus6809));
	memset(&busSub, 0, sizeof(busSub));
	memset(&bus6502, 0, sizeof(bus6502));
	memset(&busZ80, 0, sizeof(busZ80));
	bus6809.readOther = bus6502.readOther = busZ80.readOther = m->read;
	bus6809.writeOther = bus6502.writeOther = busZ80.writeOther = m->write;
	bus6502.kind = (enum Arc6502Kind) m->kind, bus6502.in = exprraidIn;
	if (!good || !soundLoad()) {
		unload();
		snprintf(problem, size, "a memory is missing or too small");
		return false;
	}
	for (const struct Range* r = m->ram; r->to; r++) {
		mainMap(r->from, r->to | 0xFF, board.memory + (r->from & (MEMORY - 1)), board.memory + (r->from & (MEMORY - 1)));
	}
	if (m->main == MAIN_Z80) {
		mainMap(0, 0x7FFF, hw.program, NULL);
	} else if (m->sound == &shootoutSound) {
		mainMap(0x8000, 0xFFFF, hw.program, NULL);
	} else if (m->main != MAIN_SOUND) {
		mainMap(m->rom, 0xFFFF, hw.program + m->rom, NULL);
	}
	if (m->sound == &sidepcktSound) {  // (two memories are there twice)
		mainMap(0x1400, 0x17FF, board.memory + 0x1000, board.memory + 0x1000);
		mainMap(0x1C00, 0x1FFF, board.memory + 0x1800, board.memory + 0x1800);
	} else if (m->turned == 0xFFC0) {  // (the blank is to be seen in the midst of the program)
		mainMap(0xFF00, 0xFFFF, NULL, NULL);
	} else if (m->sound == &metlclshSound) {
		mainMap(0xA000, 0xBFFF, hw.program + 0xA000, NULL);
		busSub.readOther = subRead, busSub.writeOther = subWrite;
		arc6809Map(&busSub, 0, 0x7FFF, sub->data, NULL);
		arc6809Map(&busSub, 0x8000, 0x9FFF, board.memory, board.memory);
		arc6809Map(&busSub, 0xFF00, 0xFFFF, sub->data + 0xFF00, NULL);
	}
	if (hw.guarded) {
		busGuard = (struct Arc8051Bus) { .rom = guard->data, .mask = 0xFFF, .in = m->guardIn, .out = m->guardOut };
	}

	arcOutput.width = WIDTH - m->left, arcOutput.height = m->height;
	arcOutput.frameRate = arcMameLike && m->refresh > 0 ? m->refresh : (double) BASE_HERTZ / (m->lines * TICKS_LINE);
	arcOutput.aspect = 4.0 / 3.0;
	static uint8_t nothing[WATCHED];
	uint16_t const work = m->ram->from & (MEMORY - 1);
	arcWork = arcWatched[0] = (struct ArcWork) { board.memory + work, (size_t) (m->ram->to - m->ram->from + 1), m->ram->from };
	arcWatched[0].size = WATCHED;
	for (unsigned i = 1; i < 7; i++) {
		uint8_t* const part = i <= m->watched[0] ? board.memory + (m->watched[i] & (MEMORY - 1)) : nothing;
		arcWatched[i] = (struct ArcWork) { part, WATCHED, 0 };
	}
	arcWatched[7] = (struct ArcWork) { (uint8_t*) board.chip.map[0], WATCHED, 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	const struct Machine* const m = hw.machine;
	memset(&board, 0, sizeof(board));
	clocksSet();
	board.guardPins = 0xFF;
	decoSoundPower();
	banksMap();
	switch (m->main) {
	case MAIN_6809: arc6809Power(&board.m6809, &bus6809); break;
	case MAIN_6502: arc6502Power(&board.m6502, &bus6502); break;
	case MAIN_Z80: arcZ80Power(&board.z80); break;
	default: break;
	}
	if (m->sound == &metlclshSound) {
		arc6809Power(&board.sub, &busSub);
	}
	if (hw.guarded) {
		arc8051Reset(&board.guard);
	}
	board.m6502.event = board.z80.event = INT64_MAX, board.z80.vector = 0xFF;
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

static void coinsLook(void) {
	const struct Machine* const m = hw.machine;
	bool now = false, before = board.coins;
	for (unsigned i = 0; i < 2; i++) {
		uint8_t const data = (uint8_t) *hw.port[m->coins[i][0]];
		now = now || (m->coinsHigh ? data : (uint8_t) ~data) & m->coins[i][1];
	}
	board.coins = now;
	if (now && !before && m->coin) {
		m->coin();
	}
}

static void slice(uint64_t ticks) {
	mainRun(ticks);
	if (hw.machine->sound == &metlclshSound) {
		arc6809Run(&board.sub, &busSub, cyclesBefore(&board.subClock, ticks, mameRate()));
	}
	if (hw.guarded) {
		arc8051Run(&board.guard, &busGuard, arcCycles(&board.guardClock, ticks));
	}
}

// From one blank's start to the next
static void frame(void) {
	const struct Machine* const m = hw.machine;
	bool const other = arcMameLike && m->refresh > 0;
	clocksSet();
	board.length = (uint32_t) m->lines * TICKS_LINE;
	if (other) {
		uint32_t const rate = (uint32_t) (m->refresh * 1000);
		uint64_t const due = (uint64_t) BASE_HERTZ * 1000 + board.rest;
		board.length = (uint32_t) (due / rate), board.rest = (uint32_t) (due % rate);
	}
	coinsLook();
	if (!board.late && m->blankStart) {
		m->blankStart();
	}
	board.late = 0;
	unsigned const lines = other && m->mameLines ? m->mameLines : other ? 256 : m->lines, bottom = m->top + m->height;
	unsigned const step = m->tight ? SLICE : TICKS_LINE;
	uint64_t at = 0;
	for (unsigned line = 0; line < lines; line++) {
		uint64_t const end = (uint64_t) board.length * (line + 1) / lines;
		if (m->line) {
			m->line((line + bottom) % lines);
		}
		while (at < end) {
			uint64_t const next = at + (at < board.near ? NEAR : step);
			at = next < end ? next : end;
			slice(at);
		}
	}
	m->draw();
	board.frames++;

	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, decoSoundFrame(board.length, sums));
	int64_t const cycles = arcClockFrame(&board.clock, board.length);
	int64_t const subCycles = arcClockFrame(&board.subClock, board.length), guardCycles = arcClockFrame(&board.guardClock, board.length);
	switch (m->main) {
	case MAIN_6809: board.m6809.clock -= cycles; break;
	case MAIN_6502: arc6502Frame(&board.m6502, cycles); break;
	case MAIN_Z80: arcZ80Frame(&board.z80, cycles); break;
	default: break;
	}
	board.sub.clock -= m->sound == &metlclshSound ? subCycles : 0;
	board.guard.clock -= hw.guarded ? guardCycles : 0;
	board.m6502.event = board.z80.event = INT64_MAX;
	board.near = board.near > board.length ? board.near - board.length : 0;
}

static void mode(void) {
}

const struct ArcBoard brkthruBoard = { "Data East's 8-bit boards of 1985 to 1989", load, unload, power, frame, mode };
