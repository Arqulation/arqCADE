/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's vsystem/pspikes.cpp (BSD-3-Clause). */

// Video System's boards of 1990 to 1992: a 68000, one or two maps of 512 dots across, the back one with a place of its own for each line, and one or
// two pairs of sprite chips (vsspr.h). The maps' tiles come from banks that the program chooses. The first board's second pair has its tiles' numbers in
// a ROM, the others' are in RAM. The sound's side is in vssound.c. The copies have sprites of their own kinds in place of the chips, and simpler sound
// (vscopy.c).

#include "pspikes.h"
#include "vscopy.h"
#include "vssound.h"
#include "vsspr.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 512, LINES = 256, TICKS_LINE = 400, TICKS_FRAME = LINES * TICKS_LINE, TICKS_HERTZ = TICKS_FRAME / 100,  // to a hundredth of a hertz
	MAIN_HERTZ = 10000000, COLORS = 0x800, LISTS = 0x200,
};
enum Memory { NOTHING, WORK, MORE, BACK, FRONT, LOOKS, LOOKS_2, BODIES, ROWS, PALETTE, TEXT, OTHER, PHOTO, MEMORIES };
struct Area {
	uint8_t what;
	uint32_t at, size;
};
#define END { NOTHING, 0, 0 }
static const struct Area pspikesAreas[] = {
	{ WORK, 0x100000, 0x10000 }, { LOOKS, 0x200000, 0x4000 }, { BACK, 0xFF8000, 0x1000 }, { BODIES, 0xFFC000, 0xC00 }, { ROWS, 0xFFD000, 0x1000 },
	{ PALETTE, 0xFFE000, 0x1000 }, END,
}, spikes91Areas[] = {
	{ WORK, 0x100000, 0x10000 }, { LOOKS, 0x200000, 0x4000 }, { BACK, 0xFF8000, 0x1000 }, { TEXT, 0xFFA000, 0x2000 }, { BODIES, 0xFFC000, 0x1000 },
	{ ROWS, 0xFFD000, 0x1000 }, { PALETTE, 0xFFE000, 0x1000 }, END,
}, karatblzAreas[] = {
	{ BACK, 0x80000, 0x2000 }, { FRONT, 0x82000, 0x2000 }, { LOOKS, 0xA0000, 0x10000 }, { LOOKS_2, 0xB0000, 0x10000 }, { WORK, 0xC0000, 0x10000 },
	{ MORE, 0xF8000, 0x4000 }, { BODIES, 0xFC000, 0x800 }, { PALETTE, 0xFE000, 0x800 }, END,
}, spinlbrkAreas[] = {
	{ BACK, 0x80000, 0x1000 }, { FRONT, 0x82000, 0x1000 }, { WORK, 0xFF8000, 0x4000 }, { BODIES, 0xFFC000, 0x800 }, { ROWS, 0xFFD000, 0x200 },
	{ PALETTE, 0xFFE000, 0x800 }, END,
}, turbofrcAreas[] = {
	{ WORK, 0xC0000, 0x10000 }, { BACK, 0xD0000, 0x2000 }, { FRONT, 0xD2000, 0x2000 }, { LOOKS, 0xE0000, 0x4000 }, { LOOKS_2, 0xE4000, 0x4000 },
	{ MORE, 0xF8000, 0x4000 }, { BODIES, 0xFC000, 0x800 }, { ROWS, 0xFD000, 0x1000 }, { PALETTE, 0xFE000, 0x800 }, END,
}, aerofgtAreas[] = {
	{ WORK, 0xC0000, 0x10000 }, { BACK, 0xD0000, 0x2000 }, { FRONT, 0xD2000, 0x2000 }, { LOOKS, 0xE0000, 0x4000 }, { LOOKS_2, 0xE4000, 0x4000 },
	{ MORE, 0xF8000, 0x4000 }, { BODIES, 0xFC000, 0x800 }, { PALETTE, 0xFD000, 0x800 }, { ROWS, 0xFF000, 0x1000 }, END,
}, aerfbootAreas[] = {
	{ WORK, 0xC0000, 0x10000 }, { BACK, 0xD0000, 0x2000 }, { FRONT, 0xD2000, 0x2000 }, { LOOKS, 0xE0000, 0x4000 }, { LOOKS_2, 0xE4000, 0x4000 },
	{ MORE, 0xF8000, 0x4000 }, { OTHER, 0xFC000, 0x800 }, { PALETTE, 0xFD000, 0x800 }, { ROWS, 0xFF000, 0x1000 }, { BODIES, 0x108000, 0x4000 }, END,
}, wbbc97Areas[] = {
	{ WORK, 0x500000, 0x10000 }, { LOOKS, 0x600000, 0x6000 }, { PHOTO, 0xA00000, 0x40000 }, { BACK, 0xFF8000, 0x1000 }, { BODIES, 0xFFC000, 0x400 },
	{ ROWS, 0xFFD000, 0x1000 }, { PALETTE, 0xFFE000, 0x1000 }, END,
}, kickballAreas[] = {
	{ WORK, 0x100000, 0x10000 }, { LOOKS, 0x200000, 0x10000 }, { BACK, 0xFF8000, 0x1000 }, { BODIES, 0xFFC000, 0x400 }, { ROWS, 0xFFD000, 0x1000 },
	{ PALETTE, 0xFFE000, 0x1000 }, END,
};

enum Port { IN0, IN1, IN2, IN3, DSW, DSW1, DSW2, PORTS, WAITS, SPEECH, SPEECH_HIGH, NO_PORT };
enum Register {
	NO_REGISTER, LOOK, BANKS, SCROLL_X, FRONT_X, SCROLL_Y, FRONT_Y, SAY, SAY_HIGH, SPEAK, SPEAK_HIGH, SPEECH_BANK, HALF, FLIP, FLIP_HIGH, KARATE_BANKS,
	FLIP_AND_BANKS, TILES, FRONT_TILES, KICK_BANKS, PHOTO_ON,
};
static const struct Layout {                  // of the ports and the registers, a word each
	uint8_t reads[8], writes[8];
} pspikesPorts = {
	{ IN0, IN1, DSW, WAITS, NO_PORT, NO_PORT, NO_PORT, NO_PORT }, { LOOK, BANKS, SCROLL_Y, SAY },
}, pspikesbPorts = {
	{ IN0, IN1, DSW, SPEECH, NO_PORT, NO_PORT, NO_PORT, NO_PORT }, { NO_REGISTER, NO_REGISTER, SCROLL_Y, SPEAK, SPEECH_BANK },
}, pspikescPorts = {
	{ IN0, IN1, DSW, SPEECH, NO_PORT, NO_PORT, NO_PORT, NO_PORT }, { LOOK, BANKS, SCROLL_Y, SPEAK },
}, spikes91Ports = {
	{ IN0, IN1, DSW, WAITS, NO_PORT, NO_PORT, NO_PORT, NO_PORT }, { NO_REGISTER, BANKS, SCROLL_Y, SAY, HALF },
}, karatblzPorts = {
	{ IN0, IN1, IN2, IN3, DSW, WAITS, NO_PORT, NO_PORT }, { FLIP_HIGH, KARATE_BANKS, NO_REGISTER, SAY, SCROLL_X, SCROLL_Y, FRONT_X, FRONT_Y },
}, spinlbrkPorts = {
	{ IN0, IN1, DSW, NO_PORT, NO_PORT, NO_PORT, NO_PORT, NO_PORT }, { FLIP_AND_BANKS, FRONT_X, NO_REGISTER, SAY },
}, turbofrcPorts = {
	{ IN0, IN1, DSW, WAITS, IN2, NO_PORT, NO_PORT, NO_PORT }, { FLIP, SCROLL_Y, FRONT_X, FRONT_Y, TILES, FRONT_TILES, NO_REGISTER, SAY_HIGH },
}, aerofgtPorts = {
	{ IN0, IN1, DSW1, WAITS, DSW2, NO_PORT, NO_PORT, NO_PORT }, { FLIP, SCROLL_Y, FRONT_X, FRONT_Y, TILES, FRONT_TILES, NO_REGISTER, SAY_HIGH },
}, aerfbootPorts = {
	{ IN0, IN1, DSW1, NO_PORT, DSW2, NO_PORT, NO_PORT, NO_PORT }, { NO_REGISTER, SCROLL_Y, FRONT_X, FRONT_Y, TILES, FRONT_TILES, NO_REGISTER, SAY_HIGH },
}, aerfboo2Ports = {
	{ IN0, IN1, DSW1, SPEECH_HIGH, DSW2, NO_PORT, NO_PORT, NO_PORT },
	{ NO_REGISTER, SCROLL_Y, FRONT_X, FRONT_Y, TILES, FRONT_TILES, NO_REGISTER, SPEAK_HIGH },
}, wbbc97Ports = {
	{ IN0, IN1, DSW, WAITS, NO_PORT, NO_PORT, NO_PORT, NO_PORT }, { LOOK, BANKS, SCROLL_Y, SAY, NO_REGISTER, NO_REGISTER, NO_REGISTER, PHOTO_ON },
}, kickballPorts = {
	{ IN0, IN1, DSW, WAITS, NO_PORT, NO_PORT, NO_PORT, NO_PORT }, { LOOK, KICK_BANKS, SCROLL_Y, SAY },
};

enum Picture { ONE_MAP, KARATE, SPINAL, TWO_MAPS };
enum Shapes { CHIPS, SHAPES_B, SHAPES_91, SHAPES_AERO, SHAPES_AERO_2 };   // whose sprites
enum Tiles { LOW_FIRST, FOUR_ROMS, EIGHT_ROMS, TWO_ROMS, KICK_ROMS };     // how a tile's dots are in the ROMs
static const struct Machine {
	const char* name;
	const struct Area* areas;
	const struct Layout* ports;
	uint32_t portsAt, program;                // the bytes of the program's ROMs that are on the bus
	bool mirrored;                            // only the lower 20 address lines are looked at
	uint16_t rate;                            // blanks in a hundred seconds: those of 61.31 Hz have been measured
	uint8_t left, top;                        // of what is seen
	uint16_t width, height;
	enum Picture picture;
	enum Shapes shapes;
	enum Tiles tiles;
	uint8_t level;                            // the blank's interrupt
	bool copy;                                // whose sound is a copy's
	struct VsSoundWires sound;
	struct VsCopyWires copySound;
} machines[] = {
	{ "pspikes", pspikesAreas, &pspikesPorts, 0xFFF000, 0x40000, false, 6131, 4, 0, 352, 240, ONE_MAP, CHIPS, LOW_FIRST, 1, false,
		{ .chip = 0x18, .bank = 0x00, .latch = 0x14, .heard = 0x14, .banks = 4, .hertz = 5000000, .chipHertz = 8000000, .fm = 1, .psg = 0.75 }, { 0 } },
	{ "pspikesb", pspikesAreas, &pspikesbPorts, 0xFFF000, 0x40000, false, 6000, 4, 0, 352, 240, ONE_MAP, SHAPES_B, FOUR_ROMS, 1, true,
		{ 0 }, { .kind = VS_COPY_PLAIN, .okiHertz = 1056000, .gain = 1 } },
	{ "pspikesc", pspikesAreas, &pspikescPorts, 0xFFF000, 0x40000, false, 6000, 4, 0, 352, 240, ONE_MAP, CHIPS, LOW_FIRST, 1, true,
		{ 0 }, { .kind = VS_COPY_PLAIN, .okiHertz = 1056000, .high = true, .gain = 1 } },
	{ "spikes91", spikes91Areas, &spikes91Ports, 0xFFF000, 0x40000, false, 6000, 0, 4, 320, 224, ONE_MAP, SHAPES_91, FOUR_ROMS, 1, true,
		{ 0 }, { .kind = VS_COPY_2151, .hertz = 3000000, .gain = 0.5 } },
	{ "karatblz", karatblzAreas, &karatblzPorts, 0xFF000, 0x80000, true, 6000, 8, 0, 352, 240, KARATE, CHIPS, LOW_FIRST, 1, false,
		{ .chip = 0x18, .bank = 0x00, .latch = 0x14, .heard = 0x14, .banks = 4, .hertz = 4000000, .chipHertz = 8000000, .fm = 1, .psg = 0.75 }, { 0 } },
	{ "spinlbrk", spinlbrkAreas, &spinlbrkPorts, 0xFFF000, 0x40000, false, 6000, 8, 0, 352, 240, SPINAL, CHIPS, LOW_FIRST, 1, false,
		{ .chip = 0x18, .bank = 0x00, .latch = 0x14, .heard = 0x14, .banks = 4, .hertz = 5000000, .chipHertz = 8000000, .fm = 1, .psg = 0.75 }, { 0 } },
	{ "turbofrc", turbofrcAreas, &turbofrcPorts, 0xFF000, 0xC0000, true, 6131, 0, 0, 352, 240, TWO_MAPS, CHIPS, LOW_FIRST, 1, false,
		{ .chip = 0x18, .bank = 0x00, .latch = 0x14, .heard = 0x14, .banks = 4, .hertz = 5000000, .chipHertz = 8000000, .fm = 1, .psg = 0.75 }, { 0 } },
	{ "aerofgtb", aerofgtAreas, &aerofgtPorts, 0xFE000, 0x80000, false, 6000, 12, 0, 320, 224, TWO_MAPS, CHIPS, LOW_FIRST, 1, false,
		{ .chip = 0x00, .bank = 0x04, .latch = 0x0C, .heard = 0x08, .banks = 4, .hertz = 4000000, .chipHertz = 8000000, .fm = 1, .psg = 0.75 }, { 0 } },
	{ "aerfboot", aerfbootAreas, &aerfbootPorts, 0xFE000, 0x80000, false, 6000, 12, 0, 320, 224, TWO_MAPS, SHAPES_AERO, EIGHT_ROMS, 1, true,
		{ 0 }, { .kind = VS_COPY_Z80, .hertz = 4000000, .okiHertz = 1056000, .high = true, .firstBank = 0x20000, .gain = 1 } },
	{ "aerfboo2", aerofgtAreas, &aerfboo2Ports, 0xFE000, 0x80000, false, 6000, 12, 0, 320, 224, TWO_MAPS, SHAPES_AERO_2, TWO_ROMS, 2, true,
		{ 0 }, { .kind = VS_COPY_PLAIN, .okiHertz = 1056000, .high = true, .flat = true, .gain = 1 } },
	{ "wbbc97", wbbc97Areas, &wbbc97Ports, 0xFFF000, 0x400000, false, 6000, 14, 0, 342, 240, ONE_MAP, CHIPS, LOW_FIRST, 1, true, { 0 },
		{ .kind = VS_COPY_3812, .hertz = 4000000, .fmHertz = 3579545, .okiHertz = 1056000, .high = true, .flat = true, .gain = 1, .spoken = 0.5 } },
	{ "kickball", kickballAreas, &kickballPorts, 0xFFF000, 0x80000, false, 6000, 4, 0, 352, 240, ONE_MAP, CHIPS, KICK_ROMS, 1, true, { 0 },
		{ .kind = VS_COPY_PORTS, .hertz = 4000000, .fmHertz = 4000000, .okiHertz = 1000000, .flat = true, .gain = 1, .spoken = 1 } },
	{ "karatblzbl", karatblzAreas, &karatblzPorts, 0xFF000, 0x80000, true, 6000, 8, 0, 352, 240, KARATE, CHIPS, LOW_FIRST, 1, true, { 0 },
		{ .kind = VS_COPY_SPEECH, .hertz = 4000000, .fmHertz = 4000000, .okiHertz = 1000000, .gain = 1, .spoken = 1 } },
};

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	uint16_t work[0x8000], more[0x2000], maps[2][0x1000], looks[2][0x8000], bodies[0x2000], rows[0x800], palette[COLORS], text[0x1000], other[0x400];
	uint16_t scrollX[2], scrollY[2], tiles[2];
	uint8_t bank[8];                          // of the maps' tiles
	uint8_t mapColors, bodyColors, turned, half, late;
	uint8_t photoOn;                          // wbbc97's
	uint8_t spare[2];
} board;
static uint16_t photo[0x20000];               // its picture in 32,768 colors, 512 dots across, part of its state
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	uint16_t* program;
	const uint16_t* numbers;                  // of sprites' tiles, in a ROM
	uint32_t numbersCount;
	uint32_t looks[2];                        // how many are in RAM
	struct ArcTiles maps[2], bodies[2];
} hw;
static struct Arc68kBus bus;
static const struct { uint16_t* words; uint32_t size; } memories[MEMORIES] = {
	[WORK] = { board.work, sizeof(board.work) }, [MORE] = { board.more, sizeof(board.more) }, [BACK] = { board.maps[0], sizeof(board.maps[0]) },
	[FRONT] = { board.maps[1], sizeof(board.maps[1]) }, [LOOKS] = { board.looks[0], sizeof(board.looks[0]) },
	[LOOKS_2] = { board.looks[1], sizeof(board.looks[1]) }, [BODIES] = { board.bodies, sizeof(board.bodies) }, [ROWS] = { board.rows, sizeof(board.rows) },
	[PALETTE] = { board.palette, sizeof(board.palette) }, [TEXT] = { board.text, sizeof(board.text) }, [OTHER] = { board.other, sizeof(board.other) },
	[PHOTO] = { photo, sizeof(photo) },
};

static inline void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

// --- The picture ---

enum { CLEAR = 15, FRONT_PENS = 256, BODY_PENS = 512, BODY_PENS_ONE = 1024, HUE = 0x8000 };  // HUE: a dot of the photo, with its color
static uint16_t dots[LINES * WIDTH];
static uint8_t there[LINES * WIDTH];
static uint16_t numbers[COLORS];              // every color's own, for the sprites
static struct ArcCanvas canvas = { dots, WIDTH, LINES, 0, 0, WIDTH, LINES };

static struct ArcCell mapCell(unsigned l, unsigned at) {
	unsigned const w = board.maps[l][at];
	unsigned tile = 0, color = w >> 13;
	switch (hw.machine->picture) {
	case ONE_MAP: tile = (w & 0x0FFF) | (unsigned) board.bank[w >> 12 & 1] << 12, color += 8u * board.mapColors; break;
	case SPINAL:
		if (!l) {
			tile = (w & 0x0FFF) | (unsigned) board.bank[0] << 12, color = w >> 12;
			break;
		}
		// fall through
	case KARATE: tile = (w & 0x1FFF) | (unsigned) board.bank[l] << 13; break;
	case TWO_MAPS: tile = (w & 0x07FF) | (unsigned) board.bank[l * 4 + (w >> 11 & 3)] << 11; break;
	}
	return (struct ArcCell) { .tile = tile % hw.maps[l].count, .pens = numbers + (l ? FRONT_PENS : 0) + (color * 16 & (COLORS - 1)) };
}

// A line of a map from its dot (x, y) on. Turned, the board counts its 512 dots and 256 lines from the other end.
static void mapLine(unsigned l, int line, unsigned x, unsigned y, uint8_t mark) {
	unsigned const rows = hw.machine->picture == ONE_MAP ? 32 : 64, row = y & (rows * 8 - 1);
	size_t const from = (size_t) line * WIDTH;
	struct ArcCell cell = { 0 };
	unsigned last = ~0u;
	const uint8_t* tile = NULL;
	for (int i = canvas.left; i < canvas.right; i++) {
		unsigned const at = ((unsigned) (board.turned ? WIDTH - 1 - i : i) + x) & (WIDTH - 1);
		if (at >> 3 != last) {
			last = at >> 3;
			cell = mapCell(l, (row >> 3) * 64 + last);
			tile = hw.maps[l].dots + (size_t) cell.tile * 64 + (row & 7) * 8;
		}
		uint8_t const dot = tile[at & 7];
		if (dot != CLEAR || (!l && !board.photoOn)) {
			dots[from + (size_t) i] = cell.pens[dot];
			there[from + (size_t) i] |= l ? mark : 0;
		}
	}
}

static void mapsDraw(void) {
	enum Picture const picture = hw.machine->picture;
	enum Shapes const shapes = hw.machine->shapes;
	bool const turned = board.turned;
	int const least = shapes == SHAPES_AERO ? 174 : -11 - (turned ? 188 : 0) - (hw.machine->ports == &aerofgtPorts);
	int const front = shapes == SHAPES_AERO ? 172 : (turned ? -185 : -7) - (hw.machine->ports == &aerofgtPorts);
	for (int line = canvas.top; line < canvas.bottom; line++) {
		unsigned const from = (unsigned) (turned ? LINES - 1 - line : line);
		switch (picture) {
		case ONE_MAP: {
			unsigned const row = shapes == SHAPES_91 ? board.rows[from + 0xF8] + 0xAC : shapes == SHAPES_B ? board.rows[from] + 22 : board.rows[from];
			mapLine(0, line, row, from + board.scrollY[0], 0);
			break;
		}
		case KARATE:
			mapLine(0, line, board.scrollX[0] - 8u, from + board.scrollY[0], 0);
			mapLine(1, line, board.scrollX[1] - 4u, from + board.scrollY[1], 0);
			break;
		case SPINAL:
			mapLine(0, line, board.rows[from] - 8u, from, 0);
			mapLine(1, line, board.scrollX[1] - 4u, from, VS_FRONT);
			break;
		case TWO_MAPS:
			mapLine(0, line, board.rows[7] + (unsigned) least, from + board.scrollY[0] + (turned ? 0 : 2), 0);  // (one place for all the lines, as MAME has it)
			mapLine(1, line, board.scrollX[1] + (unsigned) front, from + board.scrollY[1] + (turned ? 0 : 2), VS_FRONT);
			break;
		}
	}
}

static uint32_t look(uint32_t number) {
	return board.looks[0][number % hw.looks[0]];
}

static uint32_t look2(uint32_t number) {
	return board.looks[1][number % hw.looks[1]];
}

static uint32_t lookRom(uint32_t number) {
	return hw.numbers[number % hw.numbersCount];
}

static void chipsDraw(void) {
	bool const spinal = hw.machine->picture == SPINAL, turned = board.turned, whole = hw.machine->shapes == SHAPES_AERO_2;
	bool const aero = hw.machine->ports == &aerofgtPorts;
	int const x = aero ? 3 : 0, y = aero ? -1 : 0;
	if (hw.machine->picture == ONE_MAP) {
		struct VsSprites const one = { board.bodies, &hw.bodies[0], numbers + BODY_PENS_ONE + 256 * board.bodyColors, look, 0, 0, false };
		vsSpritesDraw(&canvas, there, &one, VS_HIGH, false, turned);
		vsSpritesDraw(&canvas, there, &one, VS_LOW, false, turned);
		return;
	}
	struct VsSprites const chips[2] = {
		{ board.bodies, &hw.bodies[0], numbers + BODY_PENS, spinal ? NULL : look, x, y, whole },
		{ board.bodies + LISTS, &hw.bodies[1], numbers + BODY_PENS + 256, spinal ? lookRom : look2, x, y, whole },
	};
	for (unsigned i = 0; i < 4; i++) {        // from the front to the back
		bool const high = spinal ? i & 1 : !(i & 1);
		vsSpritesDraw(&canvas, there, &chips[spinal ? i >> 1 : 1 - (i >> 1)], high ? VS_HIGH : VS_LOW, spinal ? high : !high, turned);
	}
}

static void shapeDraw(const struct ArcTiles* tiles, uint32_t tile, unsigned color, bool flipX, int x, int y) {
	const uint16_t* const own = numbers + BODY_PENS_ONE + color * 16;
	uint16_t pens[16];
	memcpy(pens, own, sizeof(pens));
	pens[CLEAR] = ARC_CLEAR;
	arcDraw(&canvas, tiles, tile, pens, flipX, false, x, y);
	arcDraw(&canvas, tiles, tile, pens, flipX, false, x, y + 512);
}

static void shapesB(void) {                   // the last one in front; a sign ends the list
	for (unsigned i = 4; i < 0x600 && !(board.bodies[i - 1] & 0x8000); i += 4) {
		const uint16_t* const w = board.bodies + i;
		shapeDraw(&hw.bodies[0], w[0] & 0x1FFF, w[1] & 15, w[1] & 0x800, (w[2] & 0x1FF) - 34, 223 - (w[-1] & 0x1FF));
	}
}

static void shapes91(void) {
	for (unsigned i = 0x7FC; i >= 4; i -= 4) {
		const uint16_t* const w = board.bodies + i;
		if (w[0] & 0x1FFF) {
			shapeDraw(&hw.bodies[0], lookRom((w[0] & 0x1FFFu) | (unsigned) board.half << 13), w[3] >> 4 & 15, w[3] & 0x8000, (w[2] & 0x1FF) - 16,
				230 - (w[1] & 0xFF));
		}
	}
	for (unsigned i = 0; i < 0x800; i++) {
		unsigned const w = board.text[i];
		uint16_t pens[16];
		memcpy(pens, numbers + (w >> 13) * 16, sizeof(pens));
		pens[CLEAR] = ARC_CLEAR;
		arcDraw(&canvas, &hw.maps[0], w & 0x1FFF, pens, false, false, (int) (i & 63) * 8 + 24, (int) (i >> 6) * 8 + 8);
	}
}

static void shapesAero(void) {                // two lists, the last sprite of each in front; how long they are is in the back map's lines
	for (unsigned list = 0; list < 2; list++) {
		int const end = (board.rows[list ? 0x201 : 0x202] * 32 - 0x8000) / 2;
		for (int i = (list ? 0x1000 : 0x2000) - 4; i >= (end < 0 ? 0 : end); i -= 4) {
			const uint16_t* const w = board.bodies + i;
			unsigned const tile = (w[3] & 0x1FFFu) | (w[2] & 0x40 ? 0 : 0x2000), which = tile < 0x1000;
			struct VsCell const cell = {
				.dots = hw.bodies[which].dots + (size_t) (tile % hw.bodies[which].count) * 256,
				.pens = numbers + BODY_PENS + 256 * which + (w[2] & 15) * 16,
				.flipX = w[2] & 0x800, .flipY = w[2] & 0x8000, .scaleX = 32 + (w[1] >> 12), .scaleY = 32 + (w[0] >> 12),
			};
			vsCellDraw(&canvas, there, &cell, (((w[1] & 0x1FF) + 19) & 0x1FF) - 16, (((w[0] & 0x1FF) + 15) & 0x1FF) - 16, !(w[2] & 0x10));
		}
	}
}

static void photoDraw(void) {                 // (its first dot is at its seventeenth word)
	for (unsigned line = 0; line < LINES; line++) {
		for (unsigned i = 0; i < WIDTH; i++) {
			unsigned const x = (i - 10 + board.rows[line & 0x7F]) & (WIDTH - 1);
			dots[line * WIDTH + i] = HUE | photo[(16 + line * WIDTH + x) & 0x1FFFF] >> 1;
		}
	}
}

static void photoShow(const uint32_t* hues) { // the picture with the photo in it
	if (arcPictureSkipped) {
		return;
	}
	uint32_t* to = arcPicture;
	for (int y = canvas.top; y < canvas.bottom; y++) {
		for (int x = canvas.left; x < canvas.right; x++) {
			unsigned const c = dots[y * WIDTH + x], green = c >> 10 & 31, red = c >> 5 & 31, blue = c & 31;
			*to++ = c < HUE ? hues[c] : (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
		}
	}
}

static void draw(void) {
	static uint32_t hues[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.palette[i], red = c >> 10 & 31, green = c >> 5 & 31, blue = c & 31;
		hues[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
	}
	if (hw.machine->shapes == SHAPES_B) {     // (its banks are among the lines' places)
		board.bank[0] = (uint8_t) (board.rows[0x100] >> 12), board.bank[1] = board.rows[0x100] >> 8 & 15;
	}
	memset(there, 0, sizeof(there));
	if (board.photoOn) {
		photoDraw();
	}
	mapsDraw();
	switch (hw.machine->shapes) {
	case CHIPS: case SHAPES_AERO_2: chipsDraw(); break;
	case SHAPES_B: shapesB(); break;
	case SHAPES_91: shapes91(); break;
	case SHAPES_AERO: shapesAero(); break;
	}
	if (board.photoOn) {
		photoShow(hues);
		return;
	}
	arcCanvasShow(&canvas, hw.machine->left, hw.machine->top, hues);
}

// --- The bus ---

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static void taken(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

static uint16_t portRead(unsigned at) {
	uint8_t const which = at < 8 ? hw.machine->ports->reads[at] : NO_PORT;
	switch (which) {
	case NO_PORT: return 0;
	case WAITS: return hw.machine->copy ? vsCopyWaits(nowTicks()) : vsSoundWaits(nowTicks());
	case SPEECH: return vsCopyOkiRead(nowTicks());
	case SPEECH_HIGH: return (uint16_t) (vsCopyOkiRead(nowTicks()) << 8);
	default: return (uint16_t) *hw.port[which];
	}
}

static void say(uint8_t data) {
	if (hw.machine->copy) {
		vsCopySend(nowTicks(), data);
	} else {
		vsSoundSend(nowTicks(), data);
	}
}

static void tilesSet(unsigned l, uint16_t data, uint16_t mask) {
	put(&board.tiles[l], data, mask);
	for (unsigned i = 0; i < 4; i++) {
		board.bank[4 * l + i] = board.tiles[l] >> 4 * i & 15;
	}
}

static void portWrite(unsigned at, uint16_t data, uint16_t mask) {
	bool const low = mask & 0x00FF, high = mask & 0xFF00;
	switch (at < 8 ? hw.machine->ports->writes[at] : NO_REGISTER) {
	case LOOK:
		if (low) {
			board.bodyColors = data & 3, board.mapColors = data >> 2 & 7, board.turned = data >> 7 & 1;
		}
		break;
	case BANKS:
		if (low) {
			board.bank[0] = data >> 4 & 15, board.bank[1] = data & 15;
		}
		break;
	case KICK_BANKS:
		if (low) {
			board.bank[0] = data & 14, board.bank[1] = data & 15;
		}
		break;
	case PHOTO_ON: board.photoOn = data & mask ? 1 : 0; break;
	case KARATE_BANKS:
		if (high) {
			board.bank[0] = data >> 8 & 1, board.bank[1] = data >> 11 & 1;
		}
		break;
	case FLIP_AND_BANKS:
		board.turned = high ? data >> 15 & 1 : board.turned;
		if (low) {
			board.bank[0] = data & 7, board.bank[1] = data >> 3 & 7;
		}
		break;
	case FLIP: board.turned = low ? data >> 7 & 1 : board.turned; break;
	case FLIP_HIGH: board.turned = high ? data >> 15 & 1 : board.turned; break;
	case SCROLL_X: put(&board.scrollX[0], data, mask); break;
	case FRONT_X: put(&board.scrollX[1], data, mask); break;
	case SCROLL_Y: put(&board.scrollY[0], data, mask); break;
	case FRONT_Y: put(&board.scrollY[1], data, mask); break;
	case TILES: tilesSet(0, data, mask); break;
	case FRONT_TILES: tilesSet(1, data, mask); break;
	case HALF: board.half = data & 1; break;
	case SPEECH_BANK: vsCopyBank(nowTicks(), data & 3); break;
	case SAY: case SAY_HIGH:
		if (hw.machine->ports->writes[at] == SAY ? low : high) {
			say((uint8_t) (low && hw.machine->ports->writes[at] == SAY ? data : data >> 8));
		}
		break;
	case SPEAK:
		if (low) {
			vsCopyOkiWrite(nowTicks(), (uint8_t) data);
		}
		break;
	case SPEAK_HIGH:
		if (high) {
			vsCopyOkiWrite(nowTicks(), (uint8_t) (data >> 8));
		}
		break;
	default: break;
	}
}

static uint16_t* wordAt(uint32_t address) {   // in one of the memories that don't fill a page
	for (const struct Area* a = hw.machine->areas; a->what; a++) {
		if (address - a->at < a->size) {
			return memories[a->what].words + ((address - a->at) >> 1);
		}
	}
	return NULL;
}

static uint32_t lines(uint32_t address) {
	return hw.machine->mirrored ? address & 0xFFFFF : address;
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	address = lines(address);
	if (address - hw.machine->portsAt < 0x20) {
		return portRead((address - hw.machine->portsAt) >> 1);
	}
	const uint16_t* const word = wordAt(address);
	return word ? *word : 0;
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	address = lines(address);
	if (address - hw.machine->portsAt < 0x20) {
		portWrite((address - hw.machine->portsAt) >> 1, data, mask);
		return;
	}
	uint16_t* const word = wordAt(address);
	if (word) {
		put(word, data, mask);
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100;
	board.clock.base = (uint64_t) hw.machine->rate * TICKS_HERTZ;
	board.clock.rest %= board.clock.base;
}

static void stateLoaded(void) {
	clocksSet();
	board.late &= 1, board.photoOn &= hw.machine->areas == wbbc97Areas, board.turned &= 1, board.half &= 1, board.mapColors &= 7, board.bodyColors &= 3;
	for (unsigned i = 0; i < 8; i++) {
		board.bank[i] &= 15;
	}
	arc68kLoaded(&board.cpu);
}

static bool tilesLoad(struct ArcTiles* to, const char* tag, unsigned side, enum Tiles how, uint32_t start, uint32_t size) {
	const struct ArcMemory* const whole = arcMemory(tag);
	if (!whole || whole->size < start + size || !(size || whole->size)) {
		return false;
	}
	struct ArcMemory const part = { .data = whole->data + start, .size = size ? size : whole->size - start };
	uint32_t const bits = (uint32_t) part.size * 8;
	struct ArcLayout l = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = 4, .plane = { 0, 1, 2, 3 } };
	l.count = (uint32_t) part.size * 2 / (side * side), l.step = side * side * 4;
	for (unsigned i = 0; i < side; i++) {
		l.x[i] = (i ^ 1) * 4, l.y[i] = i * side * 4;
	}
	if (how == FOUR_ROMS || (how == EIGHT_ROMS && side == 8)) {      // a ROM for each bit of a dot's number
		uint32_t const each = how == FOUR_ROMS ? bits / 4 : whole->size * 8 / 4;
		bool const reversed = how == EIGHT_ROMS || (hw.machine->shapes == SHAPES_91 && side == 16);
		for (unsigned i = 0; i < 4; i++) {
			l.plane[i] = (reversed ? 3 - i : i) * each;
		}
		l.step = side * side, l.count = (how == FOUR_ROMS ? each : whole->size) / l.step;
		for (unsigned i = 0; i < side; i++) {
			l.x[i] = how == EIGHT_ROMS ? 7 - i : hw.machine->shapes == SHAPES_91 ? i : (i & 7) + (i >> 3) * 128;
			l.y[i] = i * (hw.machine->shapes == SHAPES_91 && side == 16 ? 16 : 8);
		}
	} else if (how == EIGHT_ROMS || (how == TWO_ROMS && side == 8)) {  // half of the dots in each of two
		static const uint8_t orders[2][8] = { { 2, 3, 10, 11, 0, 1, 8, 9 }, { 1, 0, 9, 8, 3, 2, 11, 10 } };
		for (unsigned i = 0; i < side; i++) {
			unsigned const at = orders[how == TWO_ROMS][i & 7];
			l.x[i] = ((at & 7) + (i >> 3) * 4) * 4 + (at >> 3) * (bits / 2);
			l.y[i] = i * side * 2;
		}
		l.step /= 2;
	} else if (how == KICK_ROMS && side == 16) {
		for (unsigned i = 0; i < 4; i++) {
			l.plane[i] = i * (bits / 4);
		}
		l.step = 256, l.count = bits / 4 / l.step;
		for (unsigned i = 0; i < 16; i++) {
			l.x[i] = (i & 8) + ((6 - (i & 6)) | (i & 1)), l.y[i] = i * 16;
		}
	} else if (how == TWO_ROMS) {
		for (unsigned i = 0; i < 16; i++) {
			l.x[i] = (i & 8 ? 60 : 28) - (i & 7) * 4, l.y[i] = i * 64;
		}
	}
	return l.count && arcTilesLoad(to, whole->size == part.size ? whole : &part, &l);
}

static bool allTiles(void) {
	enum Tiles const how = hw.machine->tiles;
	switch (hw.machine->shapes) {
	case SHAPES_AERO:
		return tilesLoad(&hw.maps[0], "gfx1", 8, how, 0, 0) && tilesLoad(&hw.maps[1], "gfx1", 8, how, 0x20000, 0) && tilesLoad(&hw.bodies[0], "gfx2", 16, how, 0, 0)
			&& tilesLoad(&hw.bodies[1], "spritegfx", 16, how, 0, 0);
	case SHAPES_AERO_2:
		return tilesLoad(&hw.maps[0], "gfx1", 8, how, 0, 0) && tilesLoad(&hw.maps[1], "gfx2", 8, how, 0, 0)
			&& tilesLoad(&hw.bodies[0], "spritegfx", 16, how, 0, 0x100000) && tilesLoad(&hw.bodies[1], "spritegfx", 16, how, 0x100000, 0x100000);
	default:
		return hw.machine->picture == ONE_MAP ? tilesLoad(&hw.maps[0], "gfx1", 8, how, 0, 0) && tilesLoad(&hw.bodies[0], "gfx2", 16, how, 0, 0)
			: tilesLoad(&hw.maps[0], "gfx1", 8, how, 0, 0) && tilesLoad(&hw.maps[1], "gfx2", 8, how, 0, 0)
			&& tilesLoad(&hw.bodies[0], "spritegfx", 16, how, 0, 0) && tilesLoad(&hw.bodies[1], "gfx4", 16, how, 0, 0);
	}
}

static void unload(void) {
	for (unsigned i = 0; i < 2; i++) {
		arcTilesFree(&hw.maps[i]), arcTilesFree(&hw.bodies[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

static void busSet(void) {
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	for (uint32_t at = 0; at < (hw.machine->mirrored ? 1u << 24 : 1); at += 0x100000) {
		arc68kMap(&bus, at, at + hw.machine->program - 1, hw.program, NULL);
		for (const struct Area* a = hw.machine->areas; a->what; a++) {
			if (!(a->size & 0xFFF)) {
				arc68kMap(&bus, at + a->at, at + a->at + a->size - 1, memories[a->what].words, memories[a->what].words);
			}
			if (a->what == LOOKS || a->what == LOOKS_2) {
				hw.looks[a->what - LOOKS] = a->size / 2;
			}
		}
	}
}

static bool soundLoad(uint32_t base) {
	const struct ArcMemory* const program = arcMemory("audiocpu");
	if (!hw.machine->copy) {
		const struct ArcMemory* const banks = arcMemory("soundbank");
		if (!program || program->size < 0x8000 || !banks || banks->size < 0x20000) {
			return false;
		}
		vsSoundLoad(&hw.machine->sound, program->data, banks->data, base);
		return true;
	}
	static const struct ArcMemory none = { 0 };
	const struct ArcMemory* const samples = arcMemory(hw.machine->copySound.kind == VS_COPY_SPEECH ? "upd" : "oki");
	bool const z80 = hw.machine->copySound.kind != VS_COPY_PLAIN;
	if ((z80 && (!program || program->size < 0x10000)) || (hw.machine->copySound.kind != VS_COPY_2151 && !samples)) {
		return false;
	}
	vsCopyLoad(&hw.machine->copySound, z80 ? program->data : NULL, samples ? samples : &none, base);
	return true;
}

// kickball's first ROM of sprites has two of its data lines the other way round
static void linesCross(void) {
	struct ArcMemory* const m = (struct ArcMemory*) arcMemory("gfx2");
	for (size_t i = 0; m && i < 0x80000 && i < m->size; i++) {
		uint8_t const d = m->data[i];
		m->data[i] = (uint8_t) ((d & 0x9F) | (d & 0x40) >> 1 | (d & 0x20) << 1);
	}
}

static bool load(char* problem, size_t size) {
	static const char* const portNames[PORTS] = { "IN0", "IN1", "IN2", "IN3", "DSW", "DSW1", "DSW2" };
	const char* const name = arcGame.set->machine;
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(name, machines[i].name) ? &machines[i] : hw.machine;
	}
	if (!hw.machine) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", name);
		return false;
	}
	struct ArcMemory* const program = (struct ArcMemory*) arcMemory("maincpu");
	struct ArcMemory* const table = (struct ArcMemory*) arcMemory("sprlookuprom");
	bool const wantsTable = hw.machine->picture == SPINAL || hw.machine->shapes == SHAPES_91;
	uint32_t const base = (uint32_t) hw.machine->rate * TICKS_HERTZ;
	arcStatePart(&board, sizeof(board), stateLoaded);
	if (hw.machine->areas == wbbc97Areas) {
		arcStatePart(photo, sizeof(photo), NULL);
	} else if (hw.machine->tiles == KICK_ROMS) {
		linesCross();
	}
	if (!program || program->size < hw.machine->program || (wantsTable && (!table || table->size < 2)) || !allTiles() || !soundLoad(base)) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	hw.program = (uint16_t*) (void*) program->data;
	arcWordsToHost(program->data, program->size);
	if (wantsTable) {
		arcWordsToHost(table->data, table->size);
		hw.numbers = (const uint16_t*) (const void*) table->data, hw.numbersCount = (uint32_t) table->size / 2;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(portNames[i]);
	}
	for (unsigned i = 0; i < COLORS; i++) {
		numbers[i] = (uint16_t) i;
	}
	busSet();
	canvas.left = hw.machine->left, canvas.right = hw.machine->left + hw.machine->width;
	canvas.top = hw.machine->top, canvas.bottom = hw.machine->top + hw.machine->height;
	arcOutput.width = hw.machine->width, arcOutput.height = hw.machine->height;
	arcOutput.aspect = 4.0 / 3.0, arcOutput.frameRate = hw.machine->rate / 100.0;
	static const uint8_t watched[] = { WORK, BACK, FRONT, LOOKS, BODIES, ROWS, PALETTE };
	for (unsigned i = 0; i < sizeof(watched); i++) {      // (as much of each for every machine)
		arcWatched[i] = (struct ArcWork) { (uint8_t*) memories[watched[i]].words, memories[watched[i]].size, 0 };
		for (const struct Area* a = hw.machine->areas; a->what; a++) {
			if (a->what == watched[i]) {
				arcWatched[i].address = a->at;
				if (a->what == WORK) {
					arcWork = (struct ArcWork) { arcWatched[i].data, a->size, a->at };
				}
			}
		}
	}
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(photo, 0, sizeof(photo));
	board.late = arcMameLike;                 // (MAME's screens start at a blank that nobody is told of)
	clocksSet();
	if (hw.machine->copy) {
		vsCopyPower();
	} else {
		vsSoundPower();
	}
	arc68kPower(&board.cpu, &bus);
}

// From one blank's start to the next. (The two processors only meet at the latch, where one waits for the other.)
static void frame(void) {
	clocksSet();
	if (!board.late) {
		arc68kIrq(&board.cpu, hw.machine->level);  // (until it is taken)
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	draw();
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	if (hw.machine->copy) {
		vsCopyFrame(TICKS_FRAME);
	} else {
		vsSoundFrame(TICKS_FRAME);
	}
}

static void mode(void) {
}

const struct ArcBoard pspikesBoard = { "Video System's boards of 1990 to 1992", load, unload, power, frame, mode };
