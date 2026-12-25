/* Copyright (c) Carlos A. Lozano, Bryan McPhail, David Graves, Angelo Salese, David Haywood, Tomasz Slanina, Pierpaolo Prazzoli
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND LGPL-2.1-or-later AND GPL-2.0-or-later
 *
 * After MAME's seibu/bloodbro.cpp, seibu/dcon.cpp and seibu/sei021x_sei0220_spr.cpp (BSD-3-Clause), and seibu/seibu_crtc.cpp (LGPL-2.1+). */

// Boards of 1990 to 1992 with a 68000 and Seibu's chips: TAD's of bloodbro, whose two maps have 32 by 16 tiles of 16 dots, and those of sdgndmps and
// dcon with three maps of 32 by 32. All have a map of text, sprites of up to 8 by 8 tiles that lie before, between or behind the maps, and Seibu's
// sound side with one MSM6295 and a YM3812 or a YM2151. weststry is a copy of bloodbro with simpler pictures.

#include "bloodbro.h"
#include "../tiles.h"
#include "seibusound.h"

#include <stdio.h>
#include <string.h>

enum {
	MAIN_HERTZ = 10000000, TICKS_FRAME = 1000000, SOUND_BANK = 0x4007,
	WIDTH_MOST = 320, HEIGHT = 224, PROGRAM = 0x80000, RAM_AT = 0x80000, RAM = 0x10000, COPY_AT = 0x122000, COPY = 0x3000, COPY_COLORS_AT = 0x128000,
	COLORS = 2048, CLEAR = 15, CRTC_AT = 0xC0000, CRTC = 0x50, OFF = 0x1C / 2, SCROLL = 0x20 / 2, SOUND_AT = 0xA0000, SOUND_PLACES = 7,
	BANK_AT = 0x9D000, BANK_PLACES = 0x800, NO_LAYER = 8,
};
enum Port { DSW, PLAYERS, SYSTEM, PORTS };
enum Kind { BLOODBRO, SKYSMASH, WESTSTRY, DCON, SDGNDMPS };
enum Layer { REAR, MIDDLE, FRONT, TEXT, LAYERS };
static const struct Machine {
	char name[12];
	uint32_t rate;                     // frames in 100 seconds
	uint8_t level;                     // of the blank's interrupt
	uint16_t width, top, shift;        // of the picture; and how many dots further on its maps are seen
	uint16_t rows;
	uint32_t maps[LAYERS], bodies, bodyCount, palette;  // in the RAM, in bytes; 0 for a map that isn't there
	uint16_t colors[LAYERS];
	uint8_t off[LAYERS], scrolls[LAYERS];  // a map's bit in the CRTC that switches it off, and where its place is
	uint8_t over[4];                   // which maps a sprite lies before, by its two bits: up to this one
	struct SeibuWires wires;
} machines[] = {
	{ "bloodbro", 5939, 4, 256, 16, 0, 16, { 0xC000, 0xD000, 0, 0xD800 }, 0xB000, 512, 0xE800, { 0x400, 0x500, 0, 0x700 }, { 0, 1, NO_LAYER, 3 },
		{ 0, 2, 0, 0 }, { FRONT, REAR, FRONT, REAR }, { .chip = SEIBU_YM3812, .hertz = 7159090 / 2, .okiHertz = 1000000, .voices = 1, .bank = SOUND_BANK,
		.fm = 1.0, .spoken = 1.0 } },
	{ "skysmash", 5939, 2, 256, 16, 0, 16, { 0xC000, 0xD000, 0, 0xD800 }, 0xB000, 512, 0xE800, { 0x400, 0x500, 0, 0x700 }, { 0, 1, NO_LAYER, 3 },
		{ 0, 2, 0, 0 }, { FRONT, REAR, FRONT, REAR }, { .chip = SEIBU_YM3812, .hertz = 7159090 / 2, .okiHertz = 1000000, .voices = 1, .bank = SOUND_BANK,
		.fm = 1.0, .spoken = 1.0 } },
	{ "weststry", 5900, 6, 256, 16, 0, 16, { 0x1000, 0x0C00, 0, 0x1800 }, 0x2006, 255, 0, { 0x300, 0x200, 0, 0x100 }, { 0 }, { 0 },
		{ FRONT, REAR, FRONT, REAR }, { .chip = SEIBU_YM3812, .hertz = 5000000, .okiHertz = 1250000, .voices = 1, .bank = SOUND_BANK, .copied = true,
		.fm = 1.0, .spoken = 1.0 } },
	{ "dcon", 6000, 4, 320, 0, 0, 32, { 0xC000, 0xD000, 0xC800, 0xD800 }, 0xF800, 256, 0xE800, { 0x400, 0x500, 0x600, 0x700 }, { 0, 1, 2, 3 },
		{ 0, 2, 4, 0 }, { FRONT, MIDDLE, REAR, TEXT }, { .chip = SEIBU_YM3812, .hertz = 4000000, .okiHertz = 1320000, .voices = 1, .bank = SOUND_BANK,
		.low = true, .fm = 1.0, .spoken = 0.40 } },
	{ "sdgndmps", 6000, 4, 320, 16, 128, 32, { 0xC000, 0xD000, 0xC800, 0xD800 }, 0xF800, 256, 0xE800, { 0x400, 0x500, 0x600, 0x700 }, { 0, 1, 2, 3 },
		{ 0, 2, 4, 0 }, { FRONT, MIDDLE, REAR, TEXT }, { .chip = SEIBU_YM2151, .hertz = 14318181 / 4, .okiHertz = 1250000, .voices = 1, .bank = SOUND_BANK,
		.low = true, .fm = 0.50, .spoken = 0.40 } },
};

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	uint16_t ram[RAM / 2], copy[COPY / 2], copyColors[0x800];  // (the last two are the copy's)
	uint16_t crtc[CRTC / 2];                 // or the copy's scroll registers
	uint8_t bank, late, spare[6];            // of the map in the middle
} board;
static struct {
	const struct Machine* machine;
	enum Kind kind;
	const uint32_t* port[PORTS];
	uint16_t* program;
	const uint16_t *maps, *palette;          // what the machine's places count from
	struct ArcTiles tiles[LAYERS], bodies;
	uint16_t pens[COLORS], all[COLORS];
} hw;
static struct Arc68kBus bus;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The picture ---

enum { DOTS = WIDTH_MOST * HEIGHT, TAKEN = 0x80 };
static uint16_t dots[DOTS], more[DOTS];
static uint8_t depth[DOTS];                  // the highest map that a dot is of, and whether a sprite has been there
static enum Layer drawing;

static struct ArcCell cellOf(unsigned column, unsigned row) {
	const struct Machine* const m = hw.machine;
	unsigned const cell = hw.maps[m->maps[drawing] / 2 + row * (drawing == TEXT && hw.kind >= DCON ? 64 : 32) + column];
	unsigned const upper = drawing != MIDDLE ? 0 : hw.kind < DCON ? 0x1000 : board.bank * 0x1000u;
	return (struct ArcCell) { (cell & 0xFFF) | upper, (drawing == REAR ? hw.all : hw.pens) + m->colors[drawing] + (cell >> 12) * 16, false, false };
}

static void mapDraw(enum Layer which) {
	const struct Machine* const m = hw.machine;
	struct ArcCanvas canvas = { .dots = more, .width = m->width, .height = HEIGHT };
	const uint16_t* const at = &board.crtc[SCROLL + m->scrolls[which]];
	unsigned x = at[0] + m->shift, y = at[1];
	if (which == TEXT || (hw.kind == WESTSTRY && which == REAR)) {
		x = m->shift, y = 0;
	} else if (hw.kind == WESTSTRY) {
		x = (unsigned) ((int8_t) board.crtc[1] - 13), y = (unsigned) ((int8_t) board.crtc[0] + 1);
	}
	drawing = which;
	arcCanvasStart(&canvas, ARC_CLEAR);
	arcMap(&canvas, &hw.tiles[which], which == TEXT && hw.kind >= DCON ? 64 : 32, which == TEXT ? 32 : m->rows, x, y + m->top, false, false, cellOf);
	for (unsigned i = 0; i < m->width * (unsigned) HEIGHT; i++) {
		if (more[i] != ARC_CLEAR) {
			dots[i] = more[i], depth[i] = (uint8_t) which;
		}
	}
}

static void tileDraw(uint32_t tile, const uint16_t* pens, bool flipX, bool flipY, int x, int y, unsigned over) {
	const uint8_t* const from = hw.bodies.dots + tile % hw.bodies.count * 256;
	int const width = hw.machine->width;
	for (int row = y < 0 ? -y : 0; row < 16 && y + row < HEIGHT; row++) {
		for (int column = x < 0 ? -x : 0; column < 16 && x + column < width; column++) {
			unsigned const dot = from[(flipY ? 15 - row : row) * 16 + (flipX ? 15 - column : column)];
			int const at = (y + row) * width + x + column;
			if (dot != CLEAR && !(depth[at] & TAKEN)) {  // (the first one stays, even where a map hides it)
				dots[at] = depth[at] <= over ? pens[dot] : dots[at];
				depth[at] |= TAKEN;
			}
		}
	}
}

static int coordinate(unsigned place) {
	place &= 0x1FF;
	return place >= 0x180 ? (int) place - 0x200 : (int) place;
}

static void bodiesDraw(void) {
	const struct Machine* const m = hw.machine;
	bool const tad = hw.kind < DCON;             // its sprites' first word has another order, and it says when one is off
	for (unsigned i = 0; i < m->bodyCount; i++) {
		const uint16_t* const s = &hw.maps[m->bodies / 2 + i * 4];
		if (!(s[0] & 0x8000) != tad) {
			continue;
		}
		bool const flipX = s[0] & (tad ? 0x2000 : 0x4000), flipY = s[0] & (tad ? 0x4000 : 0x2000);
		unsigned const wide = (s[0] >> (tad ? 7 : 10) & 7) + 1, high = (s[0] >> (tad ? 4 : 7) & 7) + 1, color = s[0] & (tad ? 0x0F : 0x3F);
		unsigned const over = m->over[tad ? s[0] >> 11 & 1u : s[1] >> 14];
		int const x = coordinate(s[2]), y = coordinate(s[3]) - m->top;
		uint32_t tile = s[1] & (tad ? 0x1FFF : 0x3FFF);
		for (unsigned column = 0; column < wide; column++) {
			for (unsigned row = 0; row < high; row++, tile++) {
				tileDraw(tile, hw.pens + color * 16, flipX, flipY, x + 16 * (int) (flipX ? wide - 1 - column : column),
					y + 16 * (int) (flipY ? high - 1 - row : row), over);
			}
		}
	}
}

static void copysBodiesDraw(void) {
	const struct Machine* const m = hw.machine;
	for (unsigned i = m->bodyCount; i-- > 0;) {  // the last one lies on top
		const uint16_t* const s = &hw.maps[m->bodies / 2 + i * 4];
		unsigned const x = s[3] & 0x1FF, code = s[1];
		if (!(s[0] & 0x8000)) {                  // (two of its ROMs' address lines are crossed)
			tileDraw((code & 0x7FF) | (code & 0x800) << 1 | (code & 0x1000) >> 1, hw.pens + (s[2] >> 12) * 16, s[2] & 0x200, s[2] & 0x400,
				x >= 256 ? (int) x - 512 : (int) x, 0xF0 - (s[0] & 0xFF) - m->top, m->over[s[2] >> 7 & 1]);
		}
	}
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint32_t colors[COLORS + 1];
	const struct Machine* const m = hw.machine;
	unsigned const count = m->width * (unsigned) HEIGHT, off = hw.kind == WESTSTRY ? 0 : board.crtc[OFF];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = hw.palette[i];
		unsigned const red = c & 31, green = c >> 5 & 31, blue = c >> 10 & 31;
		colors[i] = hw.kind >= DCON ? (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2)
			: (c & 15) * 0x11u << 16 | (c >> 4 & 15) * 0x11u << 8 | (c >> 8 & 15) * 0x11u;
	}
	for (unsigned i = 0; i < count; i++) {
		dots[i] = arcMameLike && hw.kind >= DCON ? CLEAR : COLORS;  // black (MAME has a color of the sprites there)
	}
	memset(depth, 0, sizeof(depth));
	for (enum Layer i = REAR; i < LAYERS; i++) {
		if (m->maps[i] && !(off >> m->off[i] & 1)) {
			mapDraw(i);
		}
	}
	if (hw.kind == WESTSTRY) {
		copysBodiesDraw();
	} else if (!(off & 16)) {
		bodiesDraw();
	}
	for (unsigned i = 0; i < count; i++) {
		arcPicture[i] = colors[dots[i]];
	}
}

// --- The 68000's bus ---

static unsigned crtcPlace(uint32_t at) {
	unsigned const place = (at - CRTC_AT) / 2;
	return hw.kind == SKYSMASH ? (place & ~0x18u) | (place & 8) << 1 | (place & 16) >> 1 : place;  // (two address lines are crossed there)
}

static uint16_t readOther(uint32_t at, uint16_t mask) {
	uint32_t const ports = hw.kind == WESTSTRY ? 0xC1000 : 0xE0000;
	(void) mask;
	if (at - ports < 2 * PORTS) {
		return (uint16_t) *hw.port[(at - ports) / 2];
	}
	if (hw.kind != WESTSTRY && at - SOUND_AT < 2 * SOUND_PLACES) {
		unsigned const place = (at - SOUND_AT) / 2;
		return hw.kind == SDGNDMPS && place == 5 ? 1 : seibuSoundRead(nowTicks(), place);  // (its program sends nothing while that is 0)
	}
	if (hw.kind != WESTSTRY && at - CRTC_AT < CRTC && crtcPlace(at) < CRTC / 2) {
		return board.crtc[crtcPlace(at)];
	}
	return 0;
}

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

static void copyWrite(uint32_t at, uint16_t data, uint16_t mask) {
	if (at - 0xC1000 < 4) {
		if (mask & 0xFF00) {
			seibuSoundWrite(nowTicks(), (at - 0xC1000) / 2, (uint8_t) (data >> 8));
		}
	} else if (at - 0xC1004 < 8) {
		put(&board.crtc[(at - 0xC1004) / 2], data, mask);
	}
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	if (hw.kind == WESTSTRY) {
		copyWrite(at, data, mask);
	} else if (at - SOUND_AT < 2 * SOUND_PLACES) {
		if (mask & 0xFF) {
			seibuSoundWrite(nowTicks(), (at - SOUND_AT) / 2, (uint8_t) data);
		}
	} else if (at - CRTC_AT < CRTC && crtcPlace(at) < CRTC / 2) {
		put(&board.crtc[crtcPlace(at)], data, mask);
	} else if (hw.kind >= DCON && at - BANK_AT < BANK_PLACES) {
		board.bank = data & 1;
	}
}

static void taken(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

// --- The board's side ---

static uint32_t base(void) {                     // ticks in a second
	return TICKS_FRAME / 100 * hw.machine->rate;
}

static void clockSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.clock.base = base();
}

static void stateLoaded(void) {
	clockSet();
	board.clock.rest %= base();
	board.bank &= 1, board.late &= 1;
	arc68kLoaded(&board.cpu);
}

static void unload(void) {
	for (unsigned i = 0; i < LAYERS; i++) {
		arcTilesFree(&hw.tiles[i]);
	}
	arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(struct ArcTiles* to, const char* tag) {
	const struct ArcMemory* const m = arcMemory(tag);
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 4, .step = 1024, .plane = { 8, 12, 0, 4 } };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = 3 - (i & 3) + (i & 4) * 4 + (i & 8) * 64, l.y[i] = i * 32;
	}
	l.count = m ? m->size / 128 : 0;
	return l.count && arcTilesLoad(to, m, &l);
}

static bool lettersLoad(void) {
	const struct ArcMemory* const m = arcMemory("txtiles");
	uint32_t const half = m ? m->size / 2 * 8 : 0;
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 4, .count = half / 128, .step = 128, .plane = { 0, 4, half, half + 4 } };
	for (unsigned i = 0; i < 8; i++) {
		l.x[i] = 3 - (i & 3) + (i & 4) * 2, l.y[i] = i * 16;
	}
	return l.count && arcTilesLoad(&hw.tiles[TEXT], m, &l);
}

static bool copysLoad(struct ArcTiles* to, const char* tag, unsigned side) {  // a bit of each dot's number in each quarter of the ROMs
	const struct ArcMemory* const m = arcMemory(tag);
	uint32_t const quarter = m ? m->size / 4 * 8 : 0;
	struct ArcLayout l = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = 4, .count = quarter / (side * side), .step = side * side,
		.plane = { 0, quarter, 2 * quarter, 3 * quarter } };
	for (unsigned i = 0; i < side; i++) {
		l.x[i] = i / 8 * 128 + i % 8, l.y[i] = i * 8;
	}
	return l.count && arcTilesLoad(to, m, &l);
}

static bool copyLoad(void) {
	struct ArcMemory *const sound = (struct ArcMemory*) arcMemory("audiocpu"), *const bodies = (struct ArcMemory*) arcMemory("sprites");
	if (!sound || sound->size < 0x2000 || !bodies || bodies->size < 0x40000) {
		return false;
	}
	sound->data[0x160E] = sound->data[0x1610] = 0;  // (a jump out of the program, if a check fails that nobody knows more about: MAME takes it out too)
	for (uint32_t i = 0; i < 0x40000; i++) {
		unsigned const d = bodies->data[i];
		bodies->data[i] = (uint8_t) ((d & 0xCF) | (d & 0x20) >> 1 | (d & 0x10) << 1);
	}
	return copysLoad(&hw.tiles[TEXT], "txtiles", 8) && copysLoad(&hw.tiles[REAR], "bgtiles", 16) && copysLoad(&hw.tiles[MIDDLE], "bgtiles", 16)
		&& copysLoad(&hw.bodies, "sprites", 16);
}

static bool picturesLoad(void) {
	if (hw.kind == WESTSTRY) {
		return copyLoad();
	}
	return lettersLoad() && tilesLoad(&hw.bodies, "sprites") && tilesLoad(&hw.tiles[REAR], "bgtiles")
		&& tilesLoad(&hw.tiles[MIDDLE], hw.kind < DCON ? "bgtiles" : "mgtiles") && (hw.kind < DCON || tilesLoad(&hw.tiles[FRONT], "fgtiles"));
}

static bool load(char* problem, size_t size) {
	const char* const name = arcGame.set->machine;
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		if (!strcmp(name, machines[i].name)) {
			hw.machine = &machines[i], hw.kind = i;
		}
	}
	if (!hw.machine) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", name);
		return false;
	}
	struct ArcMemory* const program = (struct ArcMemory*) arcMemory("maincpu");
	if (!program || program->size < PROGRAM || !picturesLoad() || !seibuSoundLoad(&hw.machine->wires, base())) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	arcWordsToHost(program->data, program->size);
	hw.program = (uint16_t*) (void*) program->data;
	bool const copy = hw.kind == WESTSTRY;
	hw.maps = copy ? board.copy : board.ram, hw.palette = copy ? board.copyColors : &board.ram[hw.machine->palette / 2];
	for (unsigned i = 0; i < COLORS; i++) {
		hw.all[i] = (uint16_t) i, hw.pens[i] = i % 16 == CLEAR ? ARC_CLEAR : (uint16_t) i;
	}
	hw.port[DSW] = arcPort("DSW");
	hw.port[PLAYERS] = arcPort(hw.kind < DCON ? "IN0" : "P1_P2"), hw.port[SYSTEM] = arcPort(hw.kind < DCON ? "IN1" : "SYSTEM");
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	arc68kMap(&bus, 0, PROGRAM - 1, hw.program, NULL);
	arc68kMap(&bus, RAM_AT, RAM_AT + RAM - 1, board.ram, board.ram);
	if (copy) {
		arc68kMap(&bus, COPY_AT, COPY_AT + COPY - 1, board.copy, board.copy);
		arc68kMap(&bus, COPY_COLORS_AT, COPY_COLORS_AT + 0xFFF, board.copyColors, board.copyColors);
	}

	arcOutput.width = hw.machine->width, arcOutput.height = HEIGHT;
	arcOutput.aspect = 4.0 / 3.0, arcOutput.frameRate = hw.machine->rate / 100.0;
	arcWork = (struct ArcWork) { ARC_BIG(board.ram), 0xB000, RAM_AT };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.ram + 0xB000, 0x3800, RAM_AT + 0xB000 };  // sprites or RAM, and the maps
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.ram + 0xE800, 0x1800, RAM_AT + 0xE800 };  // the colors, and RAM or sprites
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.late = arcMameLike;                    // (MAME's screens start at a blank that nobody is told of)
	clockSet();
	seibuSoundPower();
	arc68kPower(&board.cpu, &bus);
}

// From one blank's start to the next
static void frame(void) {
	clockSet();
	if (!board.late) {
		arc68kIrq(&board.cpu, hw.machine->level);  // (until it is taken)
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	draw();
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	seibuSoundFrame(TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard bloodbroBoard = { "The boards of bloodbro, sdgndmps and dcon", load, unload, power, frame, mode };
