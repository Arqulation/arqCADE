/* Copyright (c) Darren Olafson, Quench, Stephane Humbert
 * Copyright (c) Darren Olafson, Quench
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's toaplan/toaplan1.cpp, rallybik.cpp and fireshrk.cpp, and toaplan_bcu.cpp, toaplan_fcu.cpp and toaplan_video_controller.cpp (BSD-3-Clause). */

// Toaplan's boards of 1988 to 1991 (TP-O12 to TP-O19): a 68000 at 10 MHz; four maps of tiles, each tile with one of 16 priorities (the custom chip
// BCU); 256 sprites of up to 15 x 15 tiles, with priorities too (FCU), or on the first of these boards the 512 small ones of the boards before; 2,048
// colors; and a YM3812 with a Z80, which reads the panel and the switches as well, or on two of them with an HD647180X and its program inside.

#include "toaplan1.h"
#include "dsp.h"
#include "scu.h"
#include "../tiles.h"
#include "../ym3812.h"
#include "../z180.h"

#include <stdio.h>
#include <string.h>

enum {
	DOT_HERTZ = 7000000, DOTS = 450, WIDTH = 320, HEIGHT = 240, MAIN_HERTZ = 10000000, Z80_HERTZ = 3500000, FM_HERTZ = 3500000,
	HD_HERTZ = 10000000 / 2,
	LAYERS = 4, CELLS = 64 * 64, SPRITE_WORDS = 256 * 4, SIZES = 64, COLORS = 0x400, SHARED = 0x800,
};
enum Kind { RAM, COLORS_AND_BLANK, SHARED_RAM, TILES, SPRITES, PLACING, SPRITE_RAM, SOUND_RESET, SUMS, PANEL };
enum { P1, P2, SYSTEM, DSWA, DSWB, TJUMP, PORTS, NONE = 0xFF };
enum Sound { Z80, SHARING, LATCHED };  // the last two with an HD647180X
struct Place {
	uint32_t first, last;
	enum Kind kind;
};
static const struct Machine {
	const char* name;
	struct Place places[10];
	uint8_t ports[PORTS], coins, chip[2];  // the sound processor's ports: the chip's address and status, and its data
	uint16_t lines;       // of a frame
	uint8_t top;          // the maps' line that the picture's first is
	bool split;           // the program is in two parts
	bool scu;             // the sprites of the boards before
	bool resets;          // the 68000's RESET instruction resets the sound, instead of a register
	uint16_t placing[4];  // where the maps are seen from: across, down, and the same turned
	enum Sound sound;
} machines[] = {
	{ "truxton",
		{ { 0x080000, 0x083FFF, RAM }, { 0x0C0000, 0x0C0007, SPRITES }, { 0x100000, 0x10001F, TILES }, { 0x140000, 0x147FFF, COLORS_AND_BLANK },
			{ 0x180000, 0x180FFF, SHARED_RAM }, { 0x1C0000, 0x1C0007, PLACING }, { 0x1D0000, 0x1D0001, SOUND_RESET } },
		{ 0x00, 0x10, 0x20, 0x40, 0x50, 0x70 }, 0x30, { 0x60, 0x61 }, 270, 0, false, false, false, { 0x1EF, 0x101, 0x11, 0xFF }, Z80 },
	{ "hellfire",
		{ { 0x040000, 0x047FFF, RAM }, { 0x080000, 0x087FFF, COLORS_AND_BLANK }, { 0x0C0000, 0x0C0FFF, SHARED_RAM }, { 0x100000, 0x10001F, TILES },
			{ 0x140000, 0x140007, SPRITES }, { 0x180000, 0x180007, PLACING }, { 0x180008, 0x180009, SOUND_RESET } },
		{ 0x40, 0x50, 0x60, 0x00, 0x10, 0x20 }, 0x30, { 0x70, 0x71 }, 270, 16, false, false, false, { 0x1EF, 0x101, 0x11, 0xFF }, Z80 },
	{ "zerowing",
		{ { 0x080000, 0x087FFF, RAM }, { 0x0C0000, 0x0C0007, PLACING }, { 0x400000, 0x407FFF, COLORS_AND_BLANK }, { 0x440000, 0x440FFF, SHARED_RAM },
			{ 0x480000, 0x48001F, TILES }, { 0x4C0000, 0x4C0007, SPRITES } },
		{ 0x00, 0x08, 0x80, 0x20, 0x28, 0x88 }, 0xA0, { 0xA8, 0xA9 }, 270, 16, true, false, true, { 0x1EF, 0x101, 0x11, 0xFF }, Z80 },
	{ "demonwld",
		{ { 0xC00000, 0xC03FFF, RAM }, { 0x400000, 0x407FFF, COLORS_AND_BLANK }, { 0x600000, 0x600FFF, SHARED_RAM }, { 0x800000, 0x80001F, TILES },
			{ 0xA00000, 0xA00007, SPRITES }, { 0xE00000, 0xE00007, PLACING }, { 0xE00008, 0xE00009, SOUND_RESET }, { 0xE0000A, 0xE0000B, SUMS } },
		{ 0x80, 0xC0, 0x60, 0xE0, 0xA0, 0x20 }, 0x40, { 0x00, 0x01 }, 282, 16, false, false, false, { 0x1EF, 0x101, 0x11, 0xFF }, Z80 },
	{ "outzone",
		{ { 0x240000, 0x243FFF, RAM }, { 0x100000, 0x100007, SPRITES }, { 0x140000, 0x140FFF, SHARED_RAM }, { 0x200000, 0x20001F, TILES },
			{ 0x300000, 0x307FFF, COLORS_AND_BLANK }, { 0x340000, 0x340007, PLACING } },
		{ 0x14, 0x18, 0x10, 0x08, 0x0C, 0x1C }, 0x04, { 0x00, 0x01 }, 282, 0, false, false, true, { 0x1EF, 0x101, 0x11, 0xFF }, Z80 },
	{ "outzonecv",
		{ { 0x080000, 0x087FFF, RAM }, { 0x0C0000, 0x0C0007, PLACING }, { 0x400000, 0x407FFF, COLORS_AND_BLANK }, { 0x440000, 0x440FFF, SHARED_RAM },
			{ 0x480000, 0x48001F, TILES }, { 0x4C0000, 0x4C0007, SPRITES } },
		{ 0x00, 0x08, 0x80, 0x20, 0x28, 0x88 }, 0xA0, { 0xA8, 0xA9 }, 282, 0, false, false, true, { 0x1EF, 0x101, 0x11, 0xFF }, Z80 },
	{ "rallybik",
		{ { 0x080000, 0x083FFF, RAM }, { 0x0C0000, 0x0C0FFF, SPRITE_RAM }, { 0x100000, 0x10001F, TILES }, { 0x140000, 0x147FFF, COLORS_AND_BLANK },
			{ 0x180000, 0x180FFF, SHARED_RAM }, { 0x1C0000, 0x1C0007, PLACING }, { 0x1C8000, 0x1C8001, SOUND_RESET } },
		{ 0x00, 0x10, 0x20, 0x40, 0x50, NONE }, 0x30, { 0x60, 0x61 }, 282, 0, true, true, false, { 0x00D, 0x111, 0x80, (uint16_t) -8 }, Z80 },
	{ "vimana",
		{ { 0x480000, 0x487FFF, RAM }, { 0x080000, 0x080007, PLACING }, { 0x0C0000, 0x0C0007, SPRITES }, { 0x400000, 0x407FFF, COLORS_AND_BLANK },
			{ 0x440000, 0x4407FF, SHARED_RAM }, { 0x4C0000, 0x4C001F, TILES } },
		{ 0x80, 0x81, 0x83, 0x82, NONE, NONE }, 0x84, { 0x87, 0x8F }, 270, 0, false, false, true, { 0x1EF, 0x101, 0x11, 0xFF }, SHARING },
	{ "fireshrk",
		{ { 0x0C0000, 0x0C3FFF, RAM }, { 0x080000, 0x080007, PLACING }, { 0x100000, 0x107FFF, COLORS_AND_BLANK }, { 0x140000, 0x14000F, PANEL },
			{ 0x180000, 0x18001F, TILES }, { 0x1C0000, 0x1C0007, SPRITES } },
		{ NONE, NONE, NONE, NONE, NONE, NONE }, NONE, { 0x80, 0x81 }, 270, 0, true, false, true, { 0x1EF, 0x101, 0x11, 0xFF }, LATCHED },
};
static const struct ScuBoard scu = { 31, 15, { 0, 5, 9, 13 } };

static struct {
	const struct Machine* machine;
	const uint32_t *ports[PORTS], *blank;
	uint32_t ticksFrame, ticksBlank;
	uint32_t ramSize;
	struct ArcTiles tiles, sprites;
	struct ToaplanDspBus dsp;
} hw;
static struct {
	struct Arc68k m68;
	struct ArcZ80 z80;
	struct ArcZ180 hd;
	struct ToaplanDsp dsp;
	struct ArcClock clock, soundClock, fmClock;
	uint16_t ram[0x4000];
	uint16_t sprite[SCU_WORDS], taken[SCU_WORDS];
	uint16_t size[SIZES], takenSize[SIZES];
	uint16_t color[2][COLORS];                    // the maps', the sprites'
	uint16_t tile[LAYERS][CELLS][2];
	uint16_t scroll[LAYERS][2], offset[2];
	uint16_t tileAt, spriteAt;                    // where the maps and the sprites are read and written
	uint8_t turned, spritesTurned;
	uint8_t interrupts;                           // enabled
	uint8_t late;
	uint8_t coins;                                // the first board's latch for them
	uint8_t asks[2];                              // for an interrupt: 4, and 2
	uint8_t command, waiting;                     // from the 68000 to the HD647180X; it hasn't taken it yet
	uint8_t shared[SHARED];
	uint8_t spare[7];
} board;
static struct Ym3812 opl;
static struct ArcStream notes;
static struct Arc68kBus bus;
static struct ArcZ80Bus zbus;
static struct ArcZ180Bus hbus;

// --- The picture ---

static uint16_t objects[HEIGHT][WIDTH];  // the sprites' pens, and their priority above that
static int drawn;                        // how many of the frame's rows there are

static void objectsDraw(void) {
	if (hw.machine->scu) {
		scuDraw(objects, board.taken, &hw.sprites, &scu);
		return;
	}
	memset(objects, 0, sizeof(objects));
	for (const uint16_t* s = board.taken; s < board.taken + SPRITE_WORDS; s += 4) {
		if (s[0] & 0x8000) {
			continue;
		}
		unsigned const size = board.takenSize[s[1] >> 6 & 63];
		int const wide = size & 15, high = size >> 4 & 15;
		int const x = (((s[2] >> 7) + 0x80) & 0x1FF) - 0x80, y = (((s[3] >> 7) + 0x80) & 0x1FF) - 0x80 - hw.machine->top;
		uint16_t const pens = (uint16_t) ((s[1] & 0xF000) | (s[1] & 63) << 4);
		uint32_t tile = s[0];
		for (int row = 0; row < high; row++) {
			for (int column = 0; column < wide; column++, tile++) {
				int const left = x + 8 * column, up = y + 8 * row;
				if (left <= -8 || left >= WIDTH || up <= -8 || up >= HEIGHT) {
					continue;
				}
				const uint8_t* const dots = hw.sprites.dots + (size_t) (tile % hw.sprites.count) * 64;
				for (int i = up < 0 ? -up : 0; i < 8 && up + i < HEIGHT; i++) {
					for (int k = left < 0 ? -left : 0; k < 8 && left + k < WIDTH; k++) {
						if (dots[i * 8 + k]) {
							objects[up + i][left + k] = pens | dots[i * 8 + k];
						}
					}
				}
			}
		}
	}
}

// A row of a map over what is there, wherever its tiles' priorities are as high
static void layerLine(unsigned layer, unsigned y, bool all, uint16_t to[WIDTH], uint8_t depth[WIDTH]) {
	bool const turned = board.turned;
	unsigned const further = 6 - 2 * layer;
	unsigned across = (board.scroll[layer][0] >> 7) - board.offset[0] + (turned ? hw.machine->placing[2] - further : hw.machine->placing[0] + further);
	unsigned const down = (board.scroll[layer][1] >> 7) - board.offset[1] + hw.machine->placing[turned ? 3 : 1] + hw.machine->top + y;
	const uint16_t(*const cells)[2] = board.tile[layer] + (down >> 3 & 63) * 64;
	for (int i = -(int) (across & 7); i < WIDTH; i += 8, across += 8) {
		const uint16_t* const cell = cells[across >> 3 & 63];
		uint8_t const priority = (uint8_t) (cell[0] >> 12);
		if (!all && (!priority || cell[1] & 0x8000)) {
			continue;
		}
		const uint8_t* const dots = hw.tiles.dots + (size_t) ((cell[1] & 0x7FFFu) % hw.tiles.count) * 64 + (down & 7) * 8;
		uint16_t const pens = (uint16_t) ((cell[0] & 63) << 4);
		for (int k = i < 0 ? -i : 0; k < 8 && i + k < WIDTH; k++) {
			if (all) {
				to[i + k] = pens | dots[k], depth[i + k] = 0;
			} else if (dots[k] && priority >= depth[i + k]) {
				to[i + k] = pens | dots[k], depth[i + k] = priority;
			}
		}
	}
}

static uint32_t shown(uint16_t c) {
	static const uint8_t shifts[3] = { 0, 5, 10 };
	uint32_t rgb = 0;
	for (unsigned i = 0; i < 3; i++) {
		unsigned const x = c >> shifts[i] & 31;
		rgb = rgb << 8 | x << 3 | x >> 2;
	}
	return rgb;
}

// The rows as far as `end`, as the registers are now
static void drawTo(int end) {
	uint32_t colors[2][COLORS];
	if (drawn >= end) {
		return;
	}
	for (unsigned i = 0; i < COLORS; i++) {
		colors[0][i] = shown(board.color[0][i]), colors[1][i] = shown(board.color[1][i]);
	}
	for (; drawn < end; drawn++) {
		uint32_t* const to = arcPicture + (size_t) drawn * WIDTH;
		uint16_t line[WIDTH];
		uint8_t depth[WIDTH];
		unsigned const y = (unsigned) (board.turned ? HEIGHT - 1 - drawn : drawn);
		layerLine(0, y, true, line, depth);
		for (unsigned layer = LAYERS; layer--;) {
			layerLine(layer, y, false, line, depth);
		}
		const uint16_t* const object = objects[board.spritesTurned ? HEIGHT - 1 - drawn : drawn];
		for (int x = 0; x < WIDTH; x++) {
			unsigned const from = (unsigned) (board.turned ? WIDTH - 1 - x : x), dot = object[board.spritesTurned ? WIDTH - 1 - x : x];
			to[x] = dot >> 12 > depth[from] ? colors[1][dot & (COLORS - 1)] : colors[0][line[from]];
		}
	}
}

// Before a register changes that the picture is made from
static void drawToNow(uint64_t ticks) {
	if (!arcMameLike && ticks > hw.ticksBlank) {
		int const row = (int) ((ticks - hw.ticksBlank) / DOTS);
		drawTo(row < HEIGHT ? row : HEIGHT);
	}
}

// --- The sound, and the panel ---

static int64_t soundNow(void) {
	return hw.machine->sound == Z80 ? arcZ80Now() : arcZ180Now();
}

static void chipTo(int64_t now) {  // (in the processor's cycles)
	ym3812To(&opl, arcCycles(&board.fmClock, arcTicks(&board.soundClock, now)), &notes);
}

static void timersSet(void) {
	int64_t const next = arcCycles(&board.soundClock, arcTicks(&board.fmClock, ym3812Next(&opl)));
	board.z80.event = next, board.hd.event = next + 1;
	board.z80.irq = board.hd.irq[0] = ym3812Irq(&opl);
}

static void event(int64_t now) {
	chipTo(now);
	timersSet();
}

static void coinsWrite(uint8_t data) {
	if (hw.machine->scu) {
		uint8_t const bit = (uint8_t) (1u << (data >> 1 & 7));
		board.coins = data & 1 ? board.coins | bit : board.coins & (uint8_t) ~bit;
		arcCoinLocks(3, (unsigned) ~board.coins >> 6 & 3);
	} else {
		arcCoinLocks(3, (unsigned) ~data >> 2 & 3);  // (bits 0 and 1 are the counters')
	}
}

static uint8_t zReadOther(uint16_t address) {
	(void) address;
	return 0;
}

static void zWriteOther(uint16_t address, uint8_t data) {
	(void) address, (void) data;
}

static uint8_t soundIn(uint16_t port) {
	uint8_t const at = (uint8_t) port;
	if (at == hw.machine->chip[0] || (at == hw.machine->chip[1] && hw.machine->sound != SHARING)) {
		chipTo(soundNow());
		uint8_t const data = ym3812Read(&opl, at != hw.machine->chip[0]);
		timersSet();
		return data;
	} else if (hw.machine->sound == LATCHED) {
		return at == 0xA0 ? board.command : 0xFF;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		if (at == hw.machine->ports[i] && at != NONE) {
			return (uint8_t) *hw.ports[i];
		}
	}
	return 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	uint8_t const at = (uint8_t) port;
	if (at == hw.machine->chip[0] || at == hw.machine->chip[1]) {
		chipTo(soundNow());
		ym3812Write(&opl, at != hw.machine->chip[0], data);
		timersSet();
	} else if (hw.machine->sound == LATCHED) {
		board.waiting &= at != 0xB0;
	} else if (at == hw.machine->coins) {
		coinsWrite(data);
	}
}

static uint8_t hdReadOther(uint32_t address) {
	return address >= 0x8000 && address < 0x8800 && hw.machine->sound == SHARING ? board.shared[address - 0x8000] : 0;
}

static void hdWriteOther(uint32_t address, uint8_t data) {
	if (address >= 0x8000 && address < 0x8800 && hw.machine->sound == SHARING) {
		board.shared[address - 0x8000] = data;
	}
}

static uint8_t hdPins(unsigned port) {
	if (hw.machine->sound == LATCHED) {
		return port == 3 ? board.waiting : 0xFF;
	}
	return (uint8_t) (port == 0 ? ~*hw.ports[DSWB] : port == 6 ? ~*hw.ports[TJUMP] | 0xC0 : 0xFF);  // (these come in the other way round)
}

static void soundTo(uint64_t ticks) {
	int64_t const until = arcCycles(&board.soundClock, ticks);
	if (hw.machine->sound == Z80) {
		arcZ80Run(&board.z80, &zbus, until);
	} else {
		arcZ180Run(&board.hd, &hbus, until);
	}
}

static void soundReset(uint64_t ticks) {
	soundTo(ticks);
	chipTo(hw.machine->sound == Z80 ? board.z80.clock : board.hd.clock);
	int64_t const at = opl.at;
	ym3812Power(&opl);
	opl.at = at;
	if (hw.machine->sound == Z80) {
		arcZ80Reset(&board.z80);
	} else {
		arcZ180Reset(&board.hd);
	}
	board.waiting = 0;
	timersSet();
}

// --- The 68000's bus ---

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static bool blank(void) {
	return nowTicks() < hw.ticksBlank;
}

static void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

static const struct Place* placeOf(uint32_t address) {
	for (const struct Place* p = hw.machine->places; p->last; p++) {
		if (address >= p->first && address <= p->last) {
			return p;
		}
	}
	return NULL;
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	const struct Place* const p = placeOf(address);
	unsigned const at = p ? (address - p->first) >> 1 : 0;
	(void) mask;
	switch (p ? p->kind : RAM) {
	case COLORS_AND_BLANK:
		return at >= 0x2000 ? board.color[at >> 12 & 1][at & (COLORS - 1)] : !at ? (uint16_t) (*hw.blank ^ blank()) : 0;
	case SHARED_RAM:
		soundTo(nowTicks());
		return board.shared[at];
	case TILES:
		if (at == 1) {
			return board.tileAt;
		} else if ((at == 2 || at == 3) && board.tileAt < LAYERS * CELLS) {
			uint16_t const data = board.tile[board.tileAt >> 12][board.tileAt & (CELLS - 1)][at & 1];
			// (On the first board some lines of the attributes go to others that aren't there.)
			return hw.machine->scu && at == 2 ? (uint16_t) (data | (data & 0xF000) >> 4 | (data & 0x30) << 2) : data;
		}
		return at >= 8 ? board.scroll[at >> 1 & 3][at & 1] : 0;
	case SPRITES:
		return at == 0 ? blank() : at == 1 ? board.spriteAt : at == 2 ? board.sprite[board.spriteAt & (SPRITE_WORDS - 1)] :
			board.size[board.spriteAt & (SIZES - 1)];
	case PANEL: {
		static const uint8_t order[5] = { P1, P2, DSWA, DSWB, SYSTEM };
		if (at < 5) {
			return (uint16_t) *hw.ports[order[at]];
		}
		soundTo(nowTicks());
		return at == 5 ? (uint16_t) ((*hw.ports[TJUMP] & 0xFF) | (board.waiting ? 0 : 0x80)) : 0;
	}
	default:
		return 0;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	const struct Place* const p = placeOf(address);
	unsigned const at = p ? (address - p->first) >> 1 : 0;
	switch (p ? p->kind : RAM) {
	case COLORS_AND_BLANK:
		if (at >= 0x2000) {
			put(&board.color[at >> 12 & 1][at & (COLORS - 1)], data, mask);
		} else if (at == 1 && mask & 0xFF) {
			board.interrupts = (uint8_t) data;
		}
		break;
	case SHARED_RAM:
		if (mask & 0xFF) {
			soundTo(nowTicks());
			board.shared[at] = (uint8_t) data;
		}
		break;
	case TILES:
		if (at == 0 && mask & 0xFF) {
			drawToNow(nowTicks());
			board.turned = data & 1;
		} else if (at == 1) {
			put(&board.tileAt, data, mask);
		} else if ((at == 2 || at == 3) && board.tileAt < LAYERS * CELLS) {
			put(&board.tile[board.tileAt >> 12][board.tileAt & (CELLS - 1)][at & 1], data, mask);
		} else if (at >= 8) {
			drawToNow(nowTicks());
			put(&board.scroll[at >> 1 & 3][at & 1], data, mask);
		}
		break;
	case SPRITES:
		if (at == 1) {
			put(&board.spriteAt, data, mask);
		} else if (at) {
			unsigned const length = at == 2 ? SPRITE_WORDS : SIZES;
			put(&(at == 2 ? board.sprite : board.size)[board.spriteAt & (length - 1)], data, mask);
			board.spriteAt = (uint16_t) (board.spriteAt + (board.spriteAt < length));
		}
		break;
	case PLACING:
		if (at < 2) {
			drawToNow(nowTicks());
			put(&board.offset[at], data, mask);
		} else if (at == 3 && mask & 0xFF00 && !hw.machine->scu) {
			drawToNow(nowTicks());
			board.spritesTurned = data >> 15;
		}
		break;
	case SOUND_RESET:
		if (mask & 0xFF && !(data & 0xFF)) {
			soundReset(nowTicks());
		}
		break;
	case SUMS:
		if (mask & 0xFF && !(data & 0xFE)) {
			arc68kWait((unsigned) toaplanDspLine(data & 1, arc68kNow()));
			arc68kStop();  // (mainTo sees when it wants the bus)
		}
		break;
	case PANEL:
		if (at == 6 && mask & 0xFF) {
			coinsWrite((uint8_t) data);
		} else if (at == 7 && mask & 0xFF) {
			soundTo(nowTicks());
			board.command = (uint8_t) data, board.waiting = 1;
		}
		break;
	default:
		break;
	}
}

static void interrupts(void) {
	arc68kIrq(&board.m68, board.asks[0] ? 4 : board.asks[1] ? 2 : 0);
}

static void acknowledge(int level) {
	board.asks[level != 4] = 0;
	interrupts();
}

static void resets(void) {
	if (hw.machine->resets) {
		soundReset(nowTicks());
	}
}

// The TMS320C10 has nothing but the RAM
static uint16_t dspRead(uint16_t address) {
	return address >> 13 == 3 ? board.ram[address & 0x1FFF] : 0;
}

static bool dspWrite(uint16_t address, uint16_t data) {
	if (address >> 13 == 3) {
		board.ram[address & 0x1FFF] = data;
	}
	return address >> 13 == 3 && (address & 0x1FFF) < 2 && !data;
}

static void mainTo(uint64_t until) {
	int64_t const end = arcCycles(&board.clock, until);
	while (board.m68.clock < end) {
		arc68kRun(&board.m68, &bus, board.dsp.wants < end ? board.dsp.wants : end);
		if (board.m68.clock >= board.dsp.wants) {
			board.m68.clock += toaplanDspGiven(board.m68.clock);
		}
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.fmClock.hertz = FM_HERTZ;
	board.soundClock.hertz = hw.machine->sound == Z80 ? Z80_HERTZ : HD_HERTZ;
	board.clock.base = board.soundClock.base = board.fmClock.base = DOT_HERTZ;
}

static void stateLoaded(void) {
	arc68kLoaded(&board.m68);
	if (hw.machine->sound == Z80) {
		arcZ80Loaded(&board.z80);
	} else {
		arcZ180Loaded(&board.hd);
	}
	board.m68.held = board.z80.held = board.hd.held = 0;
	board.clock.rest %= DOT_HERTZ, board.soundClock.rest %= DOT_HERTZ, board.fmClock.rest %= DOT_HERTZ, board.dsp.clock.rest %= DOT_HERTZ;
	board.dsp.clock.base = DOT_HERTZ;
	clocksSet();
	toaplanDspSet(&board.dsp, &hw.dsp);
	board.late &= 1, board.turned &= 1, board.spritesTurned &= 1, board.waiting &= 1;
	ym3812Loaded(&opl);
	arcStreamLoaded(&notes);
}

static bool tilesLoad(struct ArcTiles* to, const char* tag) {
	const struct ArcMemory* const from = arcMemory(tag);
	if (!from || from->size < 32) {
		return false;
	}
	uint32_t const half = (uint32_t) (from->size / 2 * 8);
	struct ArcLayout layout = { .width = 8, .height = 8, .planes = 4, .count = (uint32_t) (from->size / 32), .step = 128 };
	layout.plane[0] = half + 8, layout.plane[1] = half, layout.plane[2] = 8, layout.plane[3] = 0;
	for (unsigned i = 0; i < 8; i++) {
		layout.x[i] = i, layout.y[i] = 16 * i;
	}
	return arcTilesLoad(to, from, &layout);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "SYSTEM", "DSWA", "DSWB", "TJUMP" };
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu");
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	if (!m || !program || program->size < (m->split ? 0x80000 : 0x40000) || !sound || sound->size < 0x8000 || !tilesLoad(&hw.tiles, "tiles") ||
		!(m->scu ? scuLoad(&hw.sprites) : tilesLoad(&hw.sprites, "sprites")) || (!strcmp(m->name, "demonwld") && !toaplanDspLoad(&hw.dsp))) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	hw.dsp.read = dspRead, hw.dsp.write = dspWrite, hw.dsp.main = &board.clock, hw.dsp.falls = true;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.ports[i] = arcPort(tags[i]);
	}
	hw.blank = arcPort("VBLANK");
	hw.ticksFrame = (uint32_t) m->lines * DOTS, hw.ticksBlank = (uint32_t) (m->lines - HEIGHT) * DOTS;

	arcWordsToHost(program->data, program->size);
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge, bus.resets = resets;
	if (m->split) {
		arc68kMap(&bus, 0x000000, 0x00FFFF, program->data, NULL);
		arc68kMap(&bus, 0x040000, 0x07FFFF, program->data + 0x40000, NULL);
	} else {
		arc68kMap(&bus, 0x000000, 0x03FFFF, program->data, NULL);
	}
	for (const struct Place* p = m->places; p->last; p++) {
		if (p->kind == RAM) {
			arc68kMap(&bus, p->first, p->last, board.ram, board.ram);
			arcWork = (struct ArcWork) { (uint8_t*) board.ram, p->last + 1 - p->first, p->first };
		} else if (p->kind == SPRITE_RAM) {
			arc68kMap(&bus, p->first, p->last, board.sprite, board.sprite);
		}
	}
	memset(&hbus, 0, sizeof(hbus));
	hbus.readOther = hdReadOther, hbus.writeOther = hdWriteOther, hbus.in = soundIn, hbus.out = soundOut, hbus.event = event;
	hbus.rom = sound->data, hbus.pins = hdPins;
	memset(&zbus, 0, sizeof(zbus));
	zbus.readOther = zReadOther, zbus.writeOther = zWriteOther, zbus.in = soundIn, zbus.out = soundOut, zbus.event = event;
	arcZ80Map(&zbus, 0x0000, 0x7FFF, sound->data, NULL);
	arcZ80Map(&zbus, 0x8000, 0x87FF, board.shared, board.shared);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) DOT_HERTZ / hw.ticksFrame;
	arcOutput.soundRate = (double) FM_HERTZ / YM3812_SAMPLE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), arcWork.address };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.sprite, sizeof(board.sprite), 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.size, sizeof(board.size), 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.tile, sizeof(board.tile), 0 };
	arcWatched[5] = (struct ArcWork) { board.shared, sizeof(board.shared), 0 };
	arcStatePart(&opl, sizeof(opl), NULL);
	arcStreamPart(&notes);
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	toaplanDspPower(&board.dsp, &hw.dsp, DOT_HERTZ);
	ym3812Power(&opl);
	arcStreamSet(&notes, arcOutput.soundRate, arcOutput.soundRate, 1.0);
	arcZ80Power(&board.z80);
	arcZ180Power(&board.hd);
	timersSet();
	arc68kPower(&board.m68, &bus);
	board.late = arcMameLike;  // (its screens start at a blank that nobody is told of)
}

// From one blank to the next. The sprites are copied at each, and that copy is in the picture that follows.
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late) {
		memcpy(board.taken, board.sprite, sizeof(board.taken));
		memcpy(board.takenSize, board.size, sizeof(board.takenSize));
		board.asks[0] |= board.interrupts != 0, board.asks[1] |= hw.machine->sound == LATCHED;
		interrupts();
	}
	board.late = 0;
	objectsDraw();
	drawn = 0;
	mainTo(hw.ticksFrame);
	soundTo(hw.ticksFrame);
	drawTo(HEIGHT);

	// (the TMS320C10 first: it reckons with the main processor's clock)
	toaplanDspFrame(hw.ticksFrame, arcCycles(&board.clock, hw.ticksFrame));
	int64_t const sound = arcClockFrame(&board.soundClock, hw.ticksFrame), fm = arcClockFrame(&board.fmClock, hw.ticksFrame);
	ym3812To(&opl, fm, &notes);
	unsigned const n = notes.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&notes, sums, n);
	arcSoundFinish(sums, n);
	ym3812Frame(&opl, fm);
	if (hw.machine->sound == Z80) {
		arcZ80Frame(&board.z80, sound);
	} else {
		arcZ180Frame(&board.hd, sound);
	}
	arc68kFrame(&board.m68, arcClockFrame(&board.clock, hw.ticksFrame));
}

static void mode(void) {
}

const struct ArcBoard toaplan1Board = { "Toaplan's boards of 1988 to 1991", load, unload, power, frame, mode };
