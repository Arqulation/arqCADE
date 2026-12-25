/* Copyright (c) David Graves, Angelo Salese, David Haywood, Tomasz Slanina, Carlos A. Lozano, Bryan McPhail, Pierpaolo Prazzoli
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND LGPL-2.1-or-later AND GPL-2.0-or-later
 *
 * After MAME's seibu/legionna.cpp, legionna_v.cpp and sei021x_sei0220_spr.cpp (BSD-3-Clause), and seibu/seibu_crtc.cpp (LGPL-2.1+). */

// Seibu's, TAD's and Banpresto's boards of 1992 to 1994 with a 68000: the coprocessor of raiden2's board (seibucop) in an earlier form, three maps of
// 32 by 32 tiles of 16 dots and one of 64 by 32 of 8 dots, which it copies out of the 68000's RAM as it does the colors, sprites of up to eight by
// eight tiles, and the common sound side with a YM3812 (legionna, heatbrl) or a YM2151.

#include "legionna.h"
#include "../tiles.h"
#include "seibucop.h"
#include "seibusound.h"

#include <stdio.h>
#include <string.h>

enum {
	MAIN_HERTZ = 10000000, SOUND_HERTZ = 14318180 / 4, OKI_HERTZ = 1000000, SOUND_BANK = 0x4007,
	RAM_AT = 0x100000, RAM = 0x20000, REGS = 0x100400, REGS_END = 0x100800, CRTC = 0x50, COLORS = 0x800, CELLS = 0x1400, BODIES = 0x800,
	OFF = 0x1C, TURN = 0x1A, SCROLL = 0x20, TEXT_BASE = 0x3A, CLEAR = 15, BANK = 0x1000, LEVEL = 4,
};
enum Kind { LEGIONNA, HEATBRL, GODZILLA, DENJINMK, GRAINBOW };
enum Layer { BACK, FORE, MID, TEXT, LAYERS };    // as the transfer has them
enum Port { DSW1, PLAYERS12, PLAYERS34, SYSTEM, DSW2, PORTS };
static const struct Machine {
	const char* name;
	uint32_t base, frame;                    // the board's ticks in a second and in a frame
	int left, top, width, height;
	uint32_t program, crtc, sound, bodies, maps, colors;  // where they are; the last three in the RAM
	uint8_t order[LAYERS];                   // from the rearmost on
	uint8_t over[4];                         // how many of them a sprite of each priority lies over
	uint8_t letterClear;
	uint16_t behind;                         // the color where nothing is, or COLORS for black
	bool fm;                                 // a YM3812
	bool own;                                // the map in the middle has ROMs of its own
} machines[] = {
	[LEGIONNA] = {
		"legionna", 60000000, 1000000, 0, 16, 256, 224, 0x80000, 0x100600, 0x100700, 0x105000, 0x101000, 0x104000,
		{ MID, BACK, FORE, TEXT }, { 4, 3, 2, 1 }, CLEAR, COLORS, true, false,
	},
	[HEATBRL] = {
		"heatbrl", 60000000, 1000000, 0, 0, 256, 256, 0x80000, 0x100640, 0x1007C0, 0x103000, 0x100800, 0x104000,
		{ FORE, MID, BACK, TEXT }, { 3, 2, 1, 0 }, CLEAR, COLORS, true, true,
	},
	[GODZILLA] = {
		"godzilla", 14318180 / 2, 455 * 258, 0, 0, 320, 224, 0x80000, 0x100600, 0x100700, 0x105000, 0x101000, 0x104000,
		{ BACK, MID, FORE, TEXT }, { 3, 2, 1, 0 }, CLEAR, 0xFF, false, false,
	},
	[DENJINMK] = {
		"denjinmk", 56000000, 1000000, 0, 0, 320, 256, 0x100000, 0x100600, 0x100700, 0x105000, 0x101000, 0x104000,
		{ BACK, MID, FORE, TEXT }, { 3, 2, 1, 4 }, 7, 0xFF, false, true,
	},
	[GRAINBOW] = {
		"grainbow", 60000000, 1000000, 16, 16, 320, 224, 0x100000, 0x100600, 0x100700, 0x107000, 0x100800, 0x103000,
		{ BACK, MID, FORE, TEXT }, { 3, 2, 1, 4 }, CLEAR, COLORS, false, false,
	},
};

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	struct SeibuCop cop;
	uint64_t cycles;                         // the 68000's, up to this frame
	uint16_t ram[RAM / 2];
	uint16_t cells[CELLS], colors[COLORS];   // as the coprocessor copied them
	uint16_t crtc[CRTC / 2];
	uint16_t banks;                          // of the maps' tiles
	uint8_t late, spare[5];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	uint16_t* program;
	struct ArcTiles letters, back, fore, mid, bodies;
	uint16_t pens[COLORS], letterPens[0x100];
} hw;
static struct Arc68kBus bus;

static bool is(enum Kind kind) {
	return hw.machine == &machines[kind];
}

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

// Whoever it is that writes: denjinmk's board has a line of the color RAM's address the other way round then
static void ramWrite(uint32_t at, uint16_t data, uint16_t mask) {
	at ^= is(DENJINMK) && at - hw.machine->colors < 0x1000 ? 2 : 0;
	put(&board.ram[(at - RAM_AT) / 2], data, mask);
}

// --- What the coprocessor sees ---

static uint16_t copRead(uint32_t at) {
	at &= 0xFFFFFE;
	return at - RAM_AT < RAM ? board.ram[(at - RAM_AT) / 2] : at < hw.machine->program ? hw.program[at / 2] : 0;
}

static void copWrite(uint32_t at, uint16_t data, uint16_t mask) {
	at &= 0xFFFFFE;
	if (at - RAM_AT < RAM && (at < REGS || at >= REGS_END)) {
		ramWrite(at, data, mask);
	}
}

static void tileWrite(unsigned at, uint16_t data) {
	board.cells[at % CELLS] = data;
}

static void colorWrite(unsigned at, uint16_t data) {
	board.colors[at % COLORS] = data;
}

static uint64_t cyclesNow(void) {
	return board.cycles + (uint64_t) arc68kNow();
}

static const struct SeibuCopBus copBus = { copRead, copWrite, tileWrite, colorWrite, cyclesNow, true };

// --- The picture ---

static enum Layer layer;                         // the one whose cells are asked for
static struct ArcCell cellOf(unsigned column, unsigned row) {
	static const uint16_t places[LAYERS] = { 0, 0x400, 0x800, 0xC00 };
	uint16_t const cell = board.cells[places[layer] + row * (layer == TEXT ? 64 : 32) + column];
	unsigned const color = cell >> 12;
	uint32_t tile = cell & 0xFFF;
	switch (layer) {
	case BACK:
		tile |= board.banks & (is(DENJINMK) ? 0x2000 : is(HEATBRL) || is(GODZILLA) ? 0x4000 : 0) ? BANK : 0;
		return (struct ArcCell) { tile, hw.pens + color * 16, false, false };
	case FORE:
		tile |= is(DENJINMK) && board.banks & 0x8000 ? BANK : 0;
		return (struct ArcCell) { tile, hw.pens + 0x200 + color * 16, false, false };
	case MID:
		tile |= !hw.machine->own || (is(DENJINMK) && board.banks & 0x4000) ? BANK : 0;
		return (struct ArcCell) { tile, hw.pens + 0x100 + color * 16, false, false };
	default:
		return (struct ArcCell) { tile, hw.letterPens + color * 16, false, false };
	}
}

enum { DOTS = 320 * 256 };
static uint16_t dots[DOTS], more[DOTS];
static uint8_t depth[DOTS];                      // how many maps' places the topmost dot lies up; and the sprites' own dots, which hide those after them
enum { TAKEN = 0x80 };

static void mapDraw(struct ArcCanvas* c, enum Layer which, unsigned level) {
	static const uint8_t scrolls[LAYERS] = { 0, 2, 1, 0 };
	const struct ArcTiles* const tiles = which == TEXT ? &hw.letters : which == FORE ? &hw.fore : which == MID && hw.machine->own ? &hw.mid : &hw.back;
	const uint16_t* const scroll = &board.crtc[SCROLL / 2 + 2 * scrolls[which]];
	unsigned const x = which == TEXT ? 0 : scroll[0], y = which != TEXT ? scroll[1] : is(GODZILLA) ? board.crtc[TEXT_BASE / 2] - 0x1EFu : 0;
	size_t const count = (size_t) c->width * (size_t) c->height;
	layer = which;
	arcCanvasStart(c, ARC_CLEAR);
	arcMap(c, tiles, which == TEXT ? 64 : 32, 32, x + (unsigned) hw.machine->left, y + (unsigned) hw.machine->top, false, false, cellOf);
	for (size_t i = 0; i < count; i++) {
		if (more[i] != ARC_CLEAR) {
			dots[i] = more[i], depth[i] = (uint8_t) level;
		}
	}
}

static int coordinate(uint16_t word) {
	int const at = word & 0x1FF;
	return at >= 0x180 ? at - 0x200 : at;
}

static void tileDraw(uint32_t tile, const uint16_t* pens, bool flipX, bool flipY, int x, int y, unsigned over) {
	const uint8_t* const from = hw.bodies.dots + tile % hw.bodies.count * 256;
	int const width = arcOutput.width, height = arcOutput.height;
	for (int row = 0; row < 16; row++) {
		int const down = y + row;
		for (int column = 0; column < 16 && down >= 0 && down < height; column++) {
			unsigned const dot = from[(flipY ? 15 - row : row) * 16 + (flipX ? 15 - column : column)];
			int const across = x + column;
			if (dot == CLEAR || across < 0 || across >= width) {
				continue;
			}
			int const at = down * width + across;
			// (MAME never shows those that lie behind all maps; here they can be seen where the maps have nothing)
			if (!(depth[at] & TAKEN) && depth[at] <= over && (over || !arcMameLike)) {
				dots[at] = pens[dot];
			}
			depth[at] |= TAKEN;
		}
	}
}

static void bodiesDraw(void) {
	const uint16_t* const list = &board.ram[(hw.machine->bodies - RAM_AT) / 2];
	int const offset = is(GRAINBOW) ? 16 : 0;
	for (unsigned i = 0; i < BODIES; i += 4) {   // the first one lies on top
		const uint16_t* const s = &list[i];
		if (!(s[0] & 0x8000)) {
			continue;
		}
		bool const flipX = s[0] & 0x4000, flipY = s[0] & 0x2000, extra = s[0] & 0x40;
		unsigned const wide = (s[0] >> 10 & 7) + 1, high = (s[0] >> 7 & 7) + 1, color = s[0] & 0x3F, priority = s[1] >> 14;
		int const x = coordinate(s[2]) + offset - hw.machine->left, y = coordinate(s[3]) + offset - hw.machine->top;
		uint32_t tile = s[1] & 0x3FFF;
		if (is(GODZILLA) || is(DENJINMK)) {
			tile |= (extra ? 0x4000u : 0) | (s[3] & 0x8000u);
		}
		unsigned const over = hw.machine->over[is(GRAINBOW) ? (priority & 2) | extra : priority];
		for (unsigned column = 0; column < wide; column++) {
			for (unsigned row = 0; row < high; row++, tile++) {
				tileDraw(tile, hw.pens + 0x400 + color * 16, flipX, flipY, x + 16 * (int) (flipX ? wide - 1 - column : column),
					y + 16 * (int) (flipY ? high - 1 - row : row), over);
			}
		}
	}
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint32_t colors[COLORS + 1];
	struct ArcCanvas canvas = { .dots = more, .width = arcOutput.width, .height = arcOutput.height };
	size_t const count = (size_t) canvas.width * (size_t) canvas.height;
	unsigned const off = board.crtc[OFF / 2];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const red = board.colors[i] & 31, green = board.colors[i] >> 5 & 31, blue = board.colors[i] >> 10 & 31;
		colors[i] = (red << 3 | red >> 2) << 16 | (green << 3 | green >> 2) << 8 | (blue << 3 | blue >> 2);
	}
	for (size_t i = 0; i < count; i++) {
		dots[i] = hw.machine->behind;
	}
	memset(depth, 0, sizeof(depth));
	for (unsigned i = 0; i < LAYERS; i++) {
		static const uint8_t bits[LAYERS] = { 0, 2, 1, 3 };
		enum Layer const which = hw.machine->order[i];
		// (legionna's first two switches are the other way round)
		unsigned const bit = is(LEGIONNA) && which != TEXT && which != FORE ? bits[which] ^ 1u : bits[which];
		if (!(off >> bit & 1)) {
			mapDraw(&canvas, which, i + 1);
		}
	}
	if (!(off & 16)) {
		bodiesDraw();
	}
	for (size_t i = 0; i < count; i++) {
		arcPicture[i] = colors[dots[i]];
	}
}

// --- The 68000's bus ---

static uint16_t readOther(uint32_t at, uint16_t mask) {
	const struct Machine* const m = hw.machine;
	uint16_t data = 0;
	(void) mask;
	if (at - RAM_AT >= RAM) {
		return 0;
	}
	if (at < REGS || at >= REGS_END) {
		return board.ram[(at - RAM_AT) / 2];
	}
	if (at - m->sound < 0x20) {
		return is(DENJINMK) && at - m->sound == 0x14 ? 1 : seibuSoundRead(nowTicks(), (at - m->sound) >> 2);  // (its program waits for that one)
	}
	if (at - m->crtc < CRTC) {
		return board.crtc[(at - m->crtc) / 2];
	}
	switch (at) {
	case 0x100740: return (uint16_t) *hw.port[DSW1];
	case 0x100744: return (uint16_t) *hw.port[PLAYERS12];
	case 0x100748: return (uint16_t) *hw.port[PLAYERS34];
	case 0x10074C: return (uint16_t) *hw.port[SYSTEM];
	case 0x10075C: return (uint16_t) *hw.port[DSW2];
	default: return seibuCopRead(&board.cop, &copBus, at & 0x7FE, &data) ? data : 0;
	}
}

static void writeOther(uint32_t at, uint16_t data, uint16_t mask) {
	const struct Machine* const m = hw.machine;
	if (at - RAM_AT >= RAM) {
		return;
	}
	if (at < REGS || at >= REGS_END) {
		ramWrite(at, data, mask);
		return;
	}
	if (at - m->sound < 0x20) {
		if (mask & 0xFF) {
			seibuSoundWrite(nowTicks(), (at - m->sound) >> 2, (uint8_t) data);
		}
	} else if (at - m->crtc < CRTC) {
		put(&board.crtc[(at - m->crtc) / 2], data, mask);
	} else if (at == 0x100470) {
		board.banks = data;
	} else {
		seibuCopWrite(&board.cop, &copBus, at & 0x7FE, data, mask);
	}
}

static void taken(int level) {
	(void) level;
	arc68kIrq(&board.cpu, 0);
}

// --- The board's side ---

static void clockSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.clock.base = hw.machine->base;
}

static void stateLoaded(void) {
	clockSet();
	board.clock.rest %= board.clock.base;
	seibuCopLoaded(&board.cop);
	arc68kLoaded(&board.cpu);
}

static void unload(void) {
	arcTilesFree(&hw.letters), arcTilesFree(&hw.back), arcTilesFree(&hw.fore), arcTilesFree(&hw.mid), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(struct ArcTiles* to, const char* tag, unsigned side) {
	const struct ArcMemory* const m = arcMemory(tag);
	struct ArcLayout l = { .width = (uint8_t) side, .height = (uint8_t) side, .planes = 4, .step = side * side * LEVEL, .plane = { 0, 4, 8, 12 } };
	for (unsigned i = 0; i < side; i++) {
		l.x[i] = (i & 4) * 4 + (3 - (i & 3)) + (i & 8) * 64, l.y[i] = i * 32;
	}
	l.count = m ? m->size * 8 / l.step : 0;
	return l.count && arcTilesLoad(to, m, &l);
}

// legionna's ROM of the map in front has eleven of its address lines in other places
static bool linesSort(void) {
	enum { SIZE = 0x10000 };
	static uint8_t kept[SIZE];
	struct ArcMemory* const m = (struct ArcMemory*) arcMemory("fore");
	if (!m || m->size < SIZE) {
		return false;
	}
	memcpy(kept, m->data, SIZE);
	for (unsigned at = 0; at < SIZE; at++) {
		m->data[at] = kept[(at & 0x1F) | (at >> 2 & 0x3FE0) | (at << 9 & 0xC000)];
	}
	return true;
}

// Two of godzilla's calls that ask whether objects touch name three axes, but come with the bounds of two. How its coprocessor tells isn't known: the
// program is changed to say two, as MAME does it, and its sum with it.
static void axesSet(void) {
	static const uint32_t firsts[] = { 0xBE18, 0xBB14 };
	for (unsigned i = 0; i < 2; i++) {
		hw.program[firsts[i] / 2] = 0xB000, hw.program[(firsts[i] + 0x10) / 2] = 0xB800;
	}
	hw.program[0x3FFFE / 2] = 0x61BA;
}

static bool load(char* problem, size_t size) {
	static const char* const portNames[PORTS] = { "DSW1", "PLAYERS12", "PLAYERS34", "SYSTEM", "DSW2" };
	const char* const name = arcGame.set->machine;
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(name, machines[i].name) ? &machines[i] : hw.machine;
	}
	if (!hw.machine) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", name);
		return false;
	}
	const struct Machine* const m = hw.machine;
	struct ArcMemory* const program = (struct ArcMemory*) arcMemory("maincpu");
	if (!program || program->size < m->program || (is(LEGIONNA) && !linesSort()) || !tilesLoad(&hw.letters, "char", 8) || !tilesLoad(&hw.back, "back", 16)
		|| !tilesLoad(&hw.fore, "fore", 16) || (m->own && !tilesLoad(&hw.mid, "mid", 16)) || !tilesLoad(&hw.bodies, "sprite", 16)) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	arcWordsToHost(program->data, program->size);
	hw.program = (uint16_t*) (void*) program->data;
	if (is(GODZILLA)) {
		axesSet();
	}
	for (unsigned i = 0; i < COLORS; i++) {
		hw.pens[i] = i % 16 == CLEAR ? ARC_CLEAR : (uint16_t) i;
	}
	for (unsigned i = 0; i < 0x100; i++) {
		hw.letterPens[i] = i % 16 == m->letterClear ? ARC_CLEAR : (uint16_t) (0x300 + i);
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(portNames[i]);
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	arc68kMap(&bus, 0, m->program - 1, hw.program, NULL);
	arc68kMap(&bus, RAM_AT + 0x1000, RAM_AT + RAM - 1, board.ram + 0x800, board.ram + 0x800);
	if (is(DENJINMK)) {
		arc68kMap(&bus, m->colors, m->colors + 0xFFF, board.ram + (m->colors - RAM_AT) / 2, NULL);
	}

	arcOutput.width = m->width, arcOutput.height = m->height;
	arcOutput.aspect = 4.0 / 3.0, arcOutput.frameRate = (double) m->base / m->frame;
	arcWork = (struct ArcWork) { ARC_BIG(board.ram), sizeof(board.ram), RAM_AT };
	arcWatched[0] = (struct ArcWork) { (uint8_t*) (board.ram + 0x4000), 0x18000, 0x108000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) (board.ram + (m->bodies - RAM_AT) / 2), 0x1000, m->bodies };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) (board.ram + (m->maps - RAM_AT) / 2), 0x2000, m->maps };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) (board.ram + (m->colors - RAM_AT) / 2), 0x1000, m->colors };
	arcStatePart(&board, sizeof(board), stateLoaded);
	struct SeibuWires const wires = {
		.chip = m->fm ? SEIBU_YM3812 : SEIBU_YM2151, .hertz = SOUND_HERTZ, .okiHertz = OKI_HERTZ, .voices = 1, .bank = SOUND_BANK, .banks = is(GODZILLA),
		.fm = m->fm ? 1.0 : 0.50, .spoken = 0.40,
	};
	if (!seibuSoundLoad(&wires, m->base)) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.late = arcMameLike;                        // (MAME's screens start at a blank that nobody is told of)
	clockSet();
	seibuCopPower(&board.cop);
	seibuSoundPower();
	arc68kPower(&board.cpu, &bus);
}

// From one blank's start to the next
static void frame(void) {
	uint32_t const length = hw.machine->frame;
	clockSet();
	if (!board.late) {
		arc68kIrq(&board.cpu, 4);                    // (until it is taken)
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, length));
	draw();
	seibuSoundFrame(length);
	int64_t const passed = arcClockFrame(&board.clock, length);
	board.cycles += (uint64_t) passed;
	arc68kFrame(&board.cpu, passed);
}

static void mode(void) {
}

const struct ArcBoard legionnaBoard = { "Seibu's coprocessor beside a 68000", load, unload, power, frame, mode };
