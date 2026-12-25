/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's irem/m72.cpp, m72_v.cpp and m72_a.cpp (BSD-3-Clause). */

// Irem's 16-bit boards of 1987 to 1991: the M72, and the M81, M82, M84 and M85 after it. A V30, or on some M84s a V35, has two maps of 64
// by 64 tiles and a list of sprites to draw with; a line of the picture that it chooses interrupts it, so that it can scroll what is below
// by itself. A Z80 has a YM2151, and a DAC for samples, for whose every byte an NMI asks it. On the M72 it runs from RAM that the V30 fills.
// There most games have an 8751 as well, which shares 4 KiB of RAM with the V30, puts a piece of the program there and does the samples.

#include "m72.h"
#include "../cpu8051.h"
#include "../cpunec.h"
#include "../pic8259.h"
#include "../upd4701.h"
#include "iremcpu.h"
#include "m72copy.h"
#include "planes.h"
#include "z80sound.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 8000000,           // a tick: a dot, which is the V30's cycle too
	LINE = 512, LINES = 284, BLANK = 256, TICKS_FRAME = LINE * LINES,
	LEFT = 64, WIDTH = 384, HEIGHT = 256,
	V35_HERTZ = 2 * BASE_HERTZ, MCU_HERTZ = 8000000,
	SAMPLE = 2 * LINE,              // from one NMI to the next
	WORK = 0x4000, MAP = 0x4000, LARGE_MAP = 0x10000, SPRITES = 0x400, COLORS = 0xC00, ROWS = 0x400, SHARED = 0x1000,
	SHARED_AT = 0xB0000, SOUND_RAM_AT = 0xE0000, SOUND_RAM = 0x10000,
};
enum Port { IN0, IN1, SWITCHES, JUMPER, BALL0_X, BALL0_Y, BALL1_X, BALL1_Y, PORTS };
enum Cpu { V30, V35, V35_LOCKED };
enum Picture { M72, M81, M84, M82 };  // (the M72's and the M81's maps have other bits than the M84's and M82's)
enum Sound {
	SOUND_PLAIN,                    // no samples: the YM2151 alone, or an 8751 that the V30 asks for them itself
	SOUND_M72,                      // the Z80 reads the samples and writes to the DAC
	SOUND_MCU,                      // it hands on what the V30 tells it to the 8751
	SOUND_M84, SOUND_M85,           // as the M72's, with the address of a sample from the Z80
};
enum Samples { BY_NONE, BY_NMI, BY_HAND };  // who sends them to the DAC: the Z80's NMI handler, or the board without it
enum Layer { FRONT, REAR, LAYERS };
struct Machine {
	const char* name;
	uint8_t cpu, picture, sound, samples, mcu;
	uint32_t work, sprites, colors[2], map[LAYERS];
	uint32_t line, copy;            // where the line that interrupts and the sprites' copy are asked for; 0 for ports 6 and 4
	uint8_t late[LAYERS];           // by how many dots each map comes later than the M72's, in MAME
};

#define M72_MAP(work) work, 0xC0000, { 0xC8000, 0xCC000 }, { 0xD0000, 0xD8000 }, 0, 0
#define M84_MAP(colors0, colors1, front, rear) 0xE0000, 0xC0000, { colors0, colors1 }, { front, rear }, 0xB0000, 0xBC000
static const struct Machine machines[] = {
	{ "rtype", V30, M72, SOUND_PLAIN, BY_NONE, 0, M72_MAP(0x40000), { 0, 0 } },
	{ "m72", V30, M72, SOUND_M72, BY_HAND, 0, M72_MAP(0xA0000), { 0, 0 } },
	{ "m72_8751", V30, M72, SOUND_MCU, BY_NONE, 1, M72_MAP(0xA0000), { 0, 0 } },
	{ "imgfightjb", V30, M72, SOUND_MCU, BY_NONE, 1, M72_MAP(0xA0000), { 0, 0 } },
	{ "m72_airduel", V30, M72, SOUND_PLAIN, BY_NONE, 1, M72_MAP(0xA0000), { 0, 0 } },
	{ "m72_xmultipl", V30, M72, SOUND_MCU, BY_NONE, 1, M72_MAP(0x80000), { 0, 0 } },
	{ "m72_dbreed", V30, M72, SOUND_MCU, BY_NONE, 1, M72_MAP(0x90000), { 0, 0 } },
	{ "m72_dbreedw", V30, M72, SOUND_M72, BY_NMI, 0, M72_MAP(0x90000), { 0, 0 } },
	{ "m81_hharry", V30, M81, SOUND_M84, BY_NMI, 0, M72_MAP(0xA0000), { 4, 6 } },
	{ "m81_xmultipl", V30, M81, SOUND_M84, BY_NMI, 0, M72_MAP(0x9C000), { 4, 6 } },
	{ "m81_dbreed", V30, M81, SOUND_M84, BY_NMI, 0, M72_MAP(0x88000), { 4, 6 } },
	{ "rtype2", V30, M84, SOUND_M84, BY_NMI, 0, M84_MAP(0xC8000, 0xD8000, 0xD0000, 0xD4000), { 4, 4 } },
	{ "hharryu", V30, M84, SOUND_M84, BY_NMI, 0, M84_MAP(0xA0000, 0xA8000, 0xD0000, 0xD4000), { 4, 6 } },
	{ "cosmccop", V35, M84, SOUND_M84, BY_NMI, 0, M84_MAP(0xA0000, 0xA8000, 0x80000, 0x84000), { 4, 6 } },
	{ "kengo", V35_LOCKED, M84, SOUND_M84, BY_NMI, 0, M84_MAP(0xA0000, 0xA8000, 0x80000, 0x84000), { 4, 6 } },
	{ "poundfor", V30, M84, SOUND_M85, BY_HAND, 0, M84_MAP(0xC8000, 0xD8000, 0xD0000, 0xD4000), { 6, 6 } },
	{ "m82", V30, M82, SOUND_M84, BY_NMI, 0, 0xD0000, 0xC0000, { 0xCC000, 0xA4000 }, { 0xAC000, 0xB0000 }, 0xE0000, 0xEC000, { 4, 6 } },
};
enum { ROWS_AT = 0xA0000, SPRITES2_AT = 0xC8000 };  // the M82's own
// MAME gives the V30s' boards turns of 12 ticks between their processors for the first 25 seconds, the V35s' none. A repeated instruction that
// the end of a turn cuts short takes two clocks more each time it goes on.
enum { TURN = 12, TURNS = 25 * 55 };

static struct {
	struct ArcNec cpu;
	struct Arc8051 mcu;
	struct ArcClock clock, mcuClock;
	struct Pic8259 pic;
	struct Upd4701 balls[2];
	int32_t across[LAYERS], down[LAYERS];
	int32_t raster;                    // the line that interrupts
	uint32_t sample;                   // where the 8751's sample is
	uint8_t work[WORK], sprites[SPRITES], copied[SPRITES], colors[2][COLORS];
	uint8_t toMcu;                     // the byte that waits for it
	uint8_t sampleAsked, sampleWaits;  // the V30's second latch, on boards with an 8751
	uint8_t dark, turned, late;
	uint8_t rowsScroll, wide;          // the M82's rear map has a place across for every line; and is 128 tiles wide
	uint8_t ballsHeld;                 // the trackballs' counters are held in reset
	uint8_t spare;
	uint16_t turns;                    // MAME-like: the frames that are still made in turns
} board;
// Those that only some of the boards have
static uint8_t maps[LAYERS][LARGE_MAP], soundRam[SOUND_RAM], shared[SHARED], rows[ROWS], sprites2[SPRITES];
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	struct ArcTiles tiles[LAYERS], bodies[2];  // of the maps; of the sprites, and the M82's others
	const uint16_t* starts;            // where the board's samples are, for want of its 8751's program, in units of 32 bytes
	unsigned startCount;
	uint32_t entry;                    // and where that would send the V30
	const uint8_t* sums;               // and what its test wants to read
	uint16_t pens[LAYERS][4][16][16];  // by a tile's group and color: a dot's color number and what it lies above
	uint16_t bodyPens[16][16];
} hw;
static struct ArcNecBus bus;
static struct Arc8051Bus mcuBus;
static const struct ArcBoard* other;       // the board of a copy that has its own circuits, while that is loaded

static inline unsigned word(const uint8_t* at) {
	return at[0] | (unsigned) at[1] << 8;
}

static void wordSet(uint8_t* at, uint16_t data, uint16_t mask) {
	at[0] = mask & 0x00FF ? (uint8_t) data : at[0];
	at[1] = mask & 0xFF00 ? (uint8_t) (data >> 8) : at[1];
}

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcNecNow());
}

static void mcuTo(uint64_t ticks) {
	if (hw.machine->mcu) {
		arc8051Run(&board.mcu, &mcuBus, arcCycles(&board.mcuClock, ticks));
	}
}

// --- The picture ---

enum { BLACK = M72_NUMBER + 1 };           // a color number of the picture's own, for while it is off
static uint16_t bodies[HEIGHT][WIDTH], dots[HEIGHT][WIDTH];
static int drawn;                          // the lines that are, since the last blank

static void bodyDraw(struct ArcCanvas* c, const uint8_t* list, const struct ArcTiles* tiles, bool single) {
	for (unsigned at = 0, step = 8; at < SPRITES; at += step) {
		unsigned const look = word(list + at + 4), code = word(list + at + 2);
		int const w = single ? 1 : 1 << (look >> 14), h = 1 << (look >> 12 & 3);
		int const place = (int) (word(list + at + 6) & 0x3FF) - 256, top = 384 - (int) (word(list + at) & 0x1FF) - 16 * h;
		bool const flipX = (look & 0x800 ? 1 : 0) != board.turned, flipY = (look & 0x400 ? 1 : 0) != board.turned;
		int const left = (board.turned ? 512 - 16 * w - place : place) - LEFT, from = board.turned ? HEIGHT - 16 * h - top : top;
		step = 8u << (look >> 14);         // (the wider ones take more of the list)
		step = single ? 8 : step;
		if (from >= c->bottom || from + 16 * h <= c->top) {
			continue;
		}
		for (int x = 0; x < w; x++) {
			for (int y = 0; y < h; y++) {
				unsigned const tile = code + 8u * (unsigned) (flipX ? w - 1 - x : x) + (unsigned) (flipY ? h - 1 - y : y);
				arcDraw(c, tiles, tile, hw.bodyPens[look & 15], flipX, flipY, left + 16 * x, from + 16 * y);
			}
		}
	}
}

// The M72 has tiles for each map. On the M81 a jumper says whether the rear one has its own, and the others have one kind for both.
static bool own(void) {
	return hw.machine->picture == M72 || (hw.machine->picture == M81 && hw.tiles[REAR].count && *hw.port[JUMPER] & 1);
}

// One line of a map: 64 tiles across, or as many of 256 as its board shows
static void mapLine(uint16_t* to, enum Layer layer, unsigned across, unsigned line, bool later) {
	const struct ArcTiles* const tiles = &hw.tiles[layer == REAR && own() ? REAR : FRONT];
	bool const large = layer == REAR && board.wide;
	const uint8_t* const row = maps[layer] + (line >> 3 & 63) * (large ? 1024 : 256);
	unsigned const last = large ? 127 : 63;
	int const step = board.turned ? -1 : 1;
	for (int x = 0; x < WIDTH;) {
		const uint8_t* const cell = row + (across >> 3 & last) * 4;
		unsigned const code = word(cell), look = word(cell + 2);
		bool const flipX = later ? look & 0x20 : code & 0x4000, flipY = later ? look & 0x40 : code & 0x8000;
		const uint16_t* const pens = hw.pens[layer][later ? look >> 7 & 3 : look >> 6 & 3][look & 15];
		const uint8_t* const from = tiles->dots + (size_t) ((later ? code : code & 0x3FFF) % tiles->count) * 64 + (flipY ? ~line & 7 : line & 7) * 8;
		int n = board.turned ? (int) (across & 7) + 1 : 8 - (int) (across & 7), at = flipX ? (int) (~across & 7) : (int) (across & 7);
		int const move = flipX ? -step : step;
		n = n < WIDTH - x ? n : WIDTH - x;
		for (int i = 0; i < n; i++, at += move) {
			to[x + i] = pens[from[at]];
		}
		x += n, across += (unsigned) (n * step);
	}
}

// The visible lines are 128 to 383 for the board, and the dots 64 to 447. To turn the picture it counts both from 511 down, and so the line
// that interrupts is met from the other side too: rtype's program writes one more then, and sets the two scroll places the other way round.
// (MAME's interrupt stays where it was.)
static int interrupting(void) {
	return board.turned ? HEIGHT - 1 - board.raster : board.raster;
}

// By how many dots a map comes later than the M72's. On all the later boards it is 4 and 6, by what the programs of rtype2, hharry, majtitle
// and poundfor make up for, and 3 and 1 when the picture is turned (planes.h). MAME has 4 and 4 for the first, 6 and 6 for the last, and 4 for
// the M82's large map.
static unsigned lateBy(unsigned layer, bool large) {
	if (hw.machine->picture == M72) {
		return 0;
	}
	unsigned const late = arcMameLike ? large ? 4 : hw.machine->late[layer] : layer == FRONT ? 4 : 6;
	return board.turned ? 7 - late : late;
}

static void lineDraw(int y) {
	uint16_t line[LAYERS][WIDTH];
	bool const later = hw.machine->picture >= M84;
	unsigned const counted = board.turned ? 383u - (unsigned) y : 128u + (unsigned) y;
	for (unsigned l = FRONT; l < LAYERS; l++) {
		bool const large = l == REAR && board.wide;
		unsigned const down = counted + (unsigned) board.down[l];
		unsigned across = (unsigned) board.across[l];
		if (l == REAR && hw.machine->picture == M82) {
			across = (board.rowsScroll ? word(rows + counted * 2) : across) + (large ? 256 : 0);
		}
		across += (board.turned ? 447u : 64u) - lateBy(l, large);
		mapLine(line[l], (enum Layer) l, across, down, later);
	}
	for (int x = 0; x < WIDTH; x++) {
		uint16_t const front = line[FRONT][x], rear = line[REAR][x], body = bodies[y][x];
		uint16_t const dot = (front & M72_CLEAR) || (front & M72_ABOVE) < (rear & M72_ABOVE) ? rear : front;
		dots[y][x] = body && !((front | rear) & M72_HIDES) ? body : dot & M72_NUMBER;
	}
}

static void paint(int from, int to) {
	if (arcPictureSkipped) {
		return;
	}
	uint32_t colors[BLACK + 1] = { 0 };
	for (unsigned i = 0; i <= M72_NUMBER; i++) {
		const uint8_t* const c = board.colors[i >> 8] + (i & 0xFF) * 2;
		uint32_t rgb = 0;
		for (unsigned n = 0; n < 3; n++) {
			unsigned const level = c[n * 0x400] & 31;
			rgb = rgb << 8 | level << 3 | level >> 2;
		}
		colors[i] = rgb;
	}
	for (int y = from; y < to; y++) {
		uint32_t* const line = arcPicture + y * WIDTH;
		for (int x = 0; x < WIDTH; x++) {
			line[x] = colors[dots[y][x]];
		}
	}
}

static void drawTo(int end) {
	int const from = drawn;
	end = end < HEIGHT ? end : HEIGHT;
	if (end <= from) {
		return;
	}
	drawn = end;
	if (board.dark) {
		for (int y = from; y < end; y++) {
			for (int x = 0; x < WIDTH; x++) {
				dots[y][x] = BLACK;
			}
		}
	} else {
		struct ArcCanvas canvas = { .dots = bodies[0], .width = WIDTH, .height = HEIGHT, .left = 0, .top = from, .right = WIDTH, .bottom = end };
		memset(bodies[from], 0, sizeof(bodies[0]) * (size_t) (end - from));
		if (hw.machine->picture == M82) {
			bodyDraw(&canvas, sprites2, &hw.bodies[1], true);
		}
		bodyDraw(&canvas, board.copied, &hw.bodies[0], false);
		for (int y = from; y < end; y++) {
			lineDraw(y);
		}
	}
	if (!arcMameLike) {
		paint(from, end);
	}
}

// Before something changes that the picture is made of: what the screen has shown is drawn. (MAME draws at the lines that interrupt, and
// has one set of colors for the whole of a picture.)
static void changes(void) {
	if (!arcMameLike) {
		uint64_t const now = nowTicks();
		drawTo((int) (now / LINE) - (LINES - BLANK) + (now % LINE >= LEFT));
	}
}

// --- The main processor's bus ---

static void interrupts(void) {
	board.cpu.irq = pic8259Irq(&board.pic);
}

static void lineAsks(bool asks) {
	if (hw.machine->cpu == V30) {
		pic8259Line(&board.pic, 2, asks);
		interrupts();
	} else {
		arcNecPin(&board.cpu, 2, asks);
	}
}

static void blankAsks(bool asks) {
	if (hw.machine->cpu == V30) {
		pic8259Line(&board.pic, 0, asks);
		interrupts();
	} else {
		arcNecPin(&board.cpu, 0, asks);
	}
}

static uint8_t vector(void) {
	uint8_t const number = pic8259Acknowledge(&board.pic);
	interrupts();
	return number;
}

static void lineSet(uint16_t data) {
	board.raster = (data & 0x1FF) - 128;
	lineAsks(false);
}

static void copy(void) {
	changes();
	memcpy(board.copied, board.sprites, SPRITES);
}

static uint8_t* color(uint32_t address) {  // (address line 9 goes nowhere)
	for (unsigned i = 0; i < 2; i++) {
		if (address - hw.machine->colors[i] < COLORS) {
			return board.colors[i] + ((address - hw.machine->colors[i]) & ~0x200u);
		}
	}
	return NULL;
}

// Without its 8751 a board has what MAME made up for it: every byte that the V30 writes to their RAM comes back inverted, then there is a
// jump to where the program goes on, and in the service mode the sums of its ROMs.
static uint16_t standInRead(uint32_t at, uint16_t mask) {
	if (at == 0xFFA && mask & 0xFF00) {
		const uint8_t jump[] = { 0xEA, (uint8_t) hw.entry, (uint8_t) (hw.entry >> 8), (uint8_t) (hw.entry >> 16), (uint8_t) (hw.entry >> 24) };
		memset(shared, 0, 96);
		memcpy(shared, jump, sizeof(jump));
	}
	return (uint16_t) word(shared + at);
}

static void standInWrite(uint32_t at, uint16_t data, uint16_t mask) {
	wordSet(shared + at, data ^ 0xFFFF, mask);
	if (at == 0xFFE && mask & 0xFF00 && !(data >> 8) && !arcMameLike) {  // (MAME puts them beyond the RAM's end)
		memcpy(shared + 0xFE0, hw.sums, 14);
	}
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	const uint8_t* const entry = color(address);
	if (entry) {
		return (uint16_t) (word(entry) | 0xFFE0);
	}
	if (address - SHARED_AT < SHARED) {
		if (hw.entry) {
			return standInRead(address - SHARED_AT, mask);
		}
		if (hw.machine->mcu) {
			mcuTo(nowTicks());
			return (uint16_t) word(shared + (address - SHARED_AT));
		}
	}
	if (hw.machine->picture == M72 && address - SOUND_RAM_AT < SOUND_RAM) {
		z80SoundTo(nowTicks());
		return (uint16_t) word(soundRam + (address - SOUND_RAM_AT));
	}
	return 0;
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	uint8_t* const entry = color(address);
	if (entry) {
		changes();
		wordSet(entry, data, mask);
	} else if (hw.machine->line && address == hw.machine->line) {
		lineSet(data);
	} else if (hw.machine->copy && address == hw.machine->copy) {
		if (mask & 0x00FF) {
			copy();
		}
	} else if (hw.machine->picture == M72 && address - SOUND_RAM_AT < SOUND_RAM) {
		z80SoundTo(nowTicks());
		wordSet(soundRam + (address - SOUND_RAM_AT), data, mask);
	} else if (address - SHARED_AT < SHARED) {
		if (hw.entry) {
			standInWrite(address - SHARED_AT, data, mask);
		} else if (hw.machine->mcu) {
			mcuTo(nowTicks());
			wordSet(shared + (address - SHARED_AT), data, mask);
			board.mcu.int0 |= address - SHARED_AT == SHARED - 2;  // (its last word is a letter box, which the 8751 empties)
		}
	}
}

static void toMcu(uint8_t data) {
	board.toMcu = data;
	board.mcu.int1 = 1;
}

// Brings a trackball's counters up to now. While they are held in reset, they stay at 0.
static void ballMove(unsigned n) {
	upd4701Move(&board.balls[n], 0, *hw.port[n ? BALL1_X : BALL0_X]), upd4701Move(&board.balls[n], 1, *hw.port[n ? BALL1_Y : BALL0_Y]);
	if (board.ballsHeld) {
		upd4701Reset(&board.balls[n], 0), upd4701Reset(&board.balls[n], 1);
	}
}

static void control(uint8_t data) {
	changes();
	board.turned = (data >> 2 & 1) != (~*hw.port[SWITCHES] >> 8 & 1);
	board.dark = data >> 3 & 1;
	if (hw.machine->picture == M72) {
		z80SoundHold(nowTicks(), !(data & 0x10));
	}
	if (hw.machine->sound == SOUND_M85) {
		ballMove(0), ballMove(1);
		board.ballsHeld = data >> 6 & 1;
		ballMove(0), ballMove(1);
	}
}

static uint8_t ballRead(unsigned n, unsigned at) {
	unsigned const buttons = ~*hw.port[IN0] >> (n ? 8 : 0);
	ballMove(n);
	return upd4701Read(&board.balls[n], at, (uint8_t) ((buttons >> 6 & 1) << 2 | (buttons >> 5 & 1) << 1));  // (the left one and the right)
}

static uint16_t portIn(uint16_t port, uint16_t mask) {
	switch (port) {
	case 0x00: return hw.machine->sound == SOUND_M85 ? 0 : (uint16_t) *hw.port[IN0];
	case 0x02: return (uint16_t) *hw.port[IN1];
	case 0x04: return (uint16_t) *hw.port[SWITCHES];
	case 0x08: case 0x0A: case 0x0C: case 0x0E:
		return hw.machine->sound == SOUND_M85 ? (uint16_t) (ballRead(0, (port - 8u) / 2) | ballRead(1, (port - 8u) / 2) << 8) : 0;
	case 0x40: case 0x42:
		if (hw.machine->cpu == V30 && mask & 0x00FF) {
			uint8_t const data = pic8259Read(&board.pic, port >> 1 & 1);
			interrupts();
			return data;
		}
		return 0;
	default: return 0;
	}
}

static void portOut(uint16_t port, uint16_t data, uint16_t mask) {
	bool const low = mask & 0x00FF;
	switch (port) {
	case 0x00:
		if (low) {
			z80SoundSend(nowTicks(), (uint8_t) data);
		}
		break;
	case 0x02:
		if (low) {
			control((uint8_t) data);
		}
		break;
	case 0x04:
		if (low && !hw.machine->copy) {
			copy();
		}
		break;
	case 0x06:
		if (!hw.machine->line) {
			lineSet(data);
		}
		break;
	case 0x40: case 0x42:
		if (low && hw.machine->cpu == V30) {
			pic8259Write(&board.pic, port >> 1 & 1, (uint8_t) data);
			interrupts();
		}
		break;
	case 0x80: case 0x82: case 0x84: case 0x86: {
		int32_t* const place = (port & 2 ? board.across : board.down) + (port >> 2 & 1);
		changes();
		*place = (*place & ~mask) | (data & mask);
		break;
	}
	case 0x8C:
		changes();
		board.wide = low && hw.machine->picture == M82 ? data >> 6 & 1 : board.wide;
		break;
	case 0x8E:
		changes();
		board.rowsScroll = mask & 0xFF00 && hw.machine->picture == M82 ? data >> 8 != 0 : board.rowsScroll;
		break;
	case 0xC0:
		if (!low) {
			break;
		}
		if (hw.starts) {
			if ((uint8_t) data < hw.startCount) {
				z80SoundPlace(nowTicks(), hw.starts[(uint8_t) data] * 32u);
			}
		} else if (hw.machine->sound == SOUND_MCU) {
			z80SoundTo(nowTicks());
			board.sampleAsked = (uint8_t) data;
			if (!board.sampleWaits) {          // (an edge only if the last one was read)
				z80SoundNmi(nowTicks());
			}
			board.sampleWaits = 1;
		} else if (hw.machine->mcu) {
			mcuTo(nowTicks());
			toMcu((uint8_t) data);
		}
		break;
	default:
		break;
	}
}

// --- The 8751 ---

static uint8_t mcuRead(uint16_t address) {
	if (address >= 0xC000 && address < 0xC000 + SHARED) {
		board.mcu.int0 &= address < 0xC000 + SHARED - 2;
		return shared[address - 0xC000];
	}
	switch (address) {
	case 0: return z80SoundSample(board.sample++);
	case 2: return board.toMcu;
	default: return 0;
	}
}

static void mcuWrite(uint16_t address, uint8_t data) {
	if (address >= 0xC000 && address < 0xC000 + SHARED) {
		shared[address - 0xC000] = data;
	} else if (address == 0) {
		board.sample = (board.sample & 0xFFE000) | (uint32_t) data << 5;
	} else if (address == 1) {
		board.sample = (board.sample & 0x001FFF) | (uint32_t) data << 13;
	} else if (address == 2) {
		board.mcu.int1 = 0;
	}
}

static void mcuOut(unsigned port, uint8_t data) {
	if (port == 1) {
		z80SoundSpeak(arcTicks(&board.mcuClock, board.mcu.clock), data);
	}
}

// The Z80's ports on boards where the 8751 has the samples
static uint8_t askedIn(uint16_t port) {
	board.sampleWaits &= port != 0x84;
	return port == 0x84 ? board.sampleAsked : 0;
}

static void askedOut(uint16_t port, uint8_t data) {
	if (port == 0x82) {
		mcuTo(z80SoundNow());
		toMcu(data);
	}
}

static const struct Z80SoundWires wires[] = {
	[SOUND_PLAIN] = { .chip = 0x00, .latch = 0x02, .heard = 0x06, .place = Z80SOUND_NONE, .sample = Z80SOUND_NONE, .dac = Z80SOUND_NONE },
	[SOUND_M72] = { .chip = 0x00, .latch = 0x02, .heard = 0x06, .place = Z80SOUND_NONE, .sample = 0x84, .dac = 0x82 },
	[SOUND_MCU] = { .chip = 0x00, .latch = 0x02, .heard = 0x06, .place = Z80SOUND_NONE, .sample = Z80SOUND_NONE, .dac = Z80SOUND_NONE, .in = askedIn, .out = askedOut },
	[SOUND_M84] = { .chip = 0x00, .latch = 0x80, .heard = 0x83, .place = 0x80, .shift = 5, .sample = 0x84, .dac = 0x82 },
	[SOUND_M85] = { .chip = 0x40, .latch = 0x42, .heard = 0x42, .place = 0x10, .shift = 4, .sample = Z80SOUND_NONE, .dac = Z80SOUND_NONE },  // (12 and 13 have its end)
};

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) (hw.machine->cpu == V30 ? BASE_HERTZ : V35_HERTZ) * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
	board.mcuClock.hertz = MCU_HERTZ, board.mcuClock.base = (uint64_t) BASE_HERTZ * ARC_8051_DIVIDER;
}

static void stateLoaded(void) {
	board.clock.rest %= BASE_HERTZ, board.mcuClock.rest %= (uint64_t) BASE_HERTZ * ARC_8051_DIVIDER;
	clocksSet();
	arcNecLoaded(&board.cpu, &bus);
	arc8051Loaded(&board.mcu);
	pic8259Loaded(&board.pic);
	board.dark &= 1, board.turned &= 1, board.late &= 1, board.rowsScroll &= 1, board.wide &= 1, board.sampleWaits &= 1, board.ballsHeld &= 1;
	board.wide = hw.machine->picture == M82 && board.wide, board.rowsScroll = hw.machine->picture == M82 && board.rowsScroll;
}

static void unload(void) {
	if (other) {
		other->unload();
		other = NULL;
		return;
	}
	for (unsigned i = 0; i < 2; i++) {
		arcTilesFree(&hw.tiles[i]);
		arcTilesFree(&hw.bodies[i]);
	}
	memset(&hw, 0, sizeof(hw));
}

// What lies above what, by the group that a tile is in: the front map's colors above the rear's where both are low or both are high,
// and sprites between the two
void m72Pens(uint16_t pens[2][4][16][16], uint16_t bodyPens[16][16], bool m82) {
	for (unsigned group = 0; group < 4; group++) {
		for (unsigned i = 0; i < 256; i++) {
			unsigned const dot = i & 15, number = 256 + i;
			bool const high = group == 0 ? false : group == 1 ? dot >= 8 : dot != 0;
			pens[FRONT][group][i >> 4][dot] = (uint16_t) (dot ? number | (high ? M72_ABOVE | M72_HIDES : 0) : M72_CLEAR);
			// (The rear's third group hides sprites but not the front map, on all but the M82.)
			pens[REAR][group][i >> 4][dot] = (uint16_t) (number | (high ? M72_HIDES : 0) | (high && (group != 2 || m82) ? M72_ABOVE : 0));
			bodyPens[i >> 4][dot] = (uint16_t) (dot ? i : ARC_CLEAR);
		}
	}
}

static bool standIn(void) {
	// Where the samples start, and what the ROMs' sums are: MAME's m72.cpp
	static const uint16_t dbreed[] = { 0x0000, 0x0001, 0x0162, 0x040B, 0x0646, 0x07FF, 0x0980, 0x0AC1, 0x0AFA };
	static const uint16_t dkgensan[] = { 0x0000, 0x0001, 0x00C0, 0x016D, 0x01DF, 0x02D7, 0x0308, 0x036F, 0x0393, 0x03D3, 0x0439, 0x052E, 0x061E, 0x063D, 0x070A, 0x07D8,
		0x087D, 0x087E, 0x087F, 0x08FA, 0x0959, 0x0985, 0x09E3, 0x0A3A, 0x0A9E, 0x0CBF, 0x0D7A, 0x0E04 };
	static const uint8_t dbreedSums[14] = { 0xA4, 0x96, 0x5F, 0xC0, 0xAB, 0x49, 0x9F, 0x19, 0x84, 0xE6, 0xD6, 0xCA };
	static const uint8_t dkgensanSums[14] = { 0xC8, 0xB4, 0xDC, 0xF8, 0xD3, 0xBA, 0x48, 0xED, 0x79, 0x08, 0x1C, 0xB3 };
	const char* const init = arcGame.set->init;
	if (!strcmp(init, "dbreedm72")) {
		hw.starts = dbreed, hw.startCount = sizeof(dbreed) / sizeof(dbreed[0]), hw.sums = dbreedSums, hw.entry = 0x0000006C;
	} else if (!strcmp(init, "dkgenm72")) {
		hw.starts = dkgensan, hw.startCount = sizeof(dkgensan) / sizeof(dkgensan[0]), hw.sums = dkgensanSums, hw.entry = 0x1000003D;
	}
	return hw.starts || !*init;
}

static void busSet(uint8_t* program) {
	const struct Machine* const m = hw.machine;
	bool const large = m->picture == M82;
	memset(&bus, 0, sizeof(bus));
	bus.kind = m->cpu == V30 ? ARC_V30 : ARC_V35;
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut, bus.vector = vector;
	bus.opcodes = m->cpu == V35_LOCKED ? iremOpcodes[IREM_011] : NULL;
	arcNecMap(&bus, 0x00000, !strcmp(m->name, "rtype") ? 0x3FFFF : 0x7FFFF, program, NULL);
	arcNecMap(&bus, 0xFFC00, 0xFFFFF, program + 0xFFC00, NULL);
	arcNecMap(&bus, m->map[FRONT], m->map[FRONT] + MAP - 1, maps[FRONT], maps[FRONT]);
	arcNecMap(&bus, m->map[REAR], m->map[REAR] + (large ? LARGE_MAP : MAP) - 1, maps[REAR], maps[REAR]);
	arcNecMap(&bus, m->sprites, m->sprites + SPRITES - 1, board.sprites, board.sprites);
	arcNecMap(&bus, m->work, m->work + WORK - 1, board.work, board.work);
	if (large) {
		arcNecMap(&bus, ROWS_AT, ROWS_AT + ROWS - 1, rows, rows);
		arcNecMap(&bus, SPRITES2_AT, SPRITES2_AT + SPRITES - 1, sprites2, sprites2);
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "IN0", "IN1", "DSW", "JumperJ3", "TRACK0_X", "TRACK0_Y", "TRACK1_X", "TRACK1_Y" };
	other = m72CopyIs() ? &m72CopyBoard : NULL;
	if (other) {
		return other->load(problem, size);
	}
	struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("soundcpu"), *const mcu = arcMemory("mcu"), *const samples = arcMemory("samples");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(machines[i].name, arcGame.set->machine) ? &machines[i] : hw.machine;
	}
	const struct Machine* const m = hw.machine;
	bool good = m && program && program->size >= 0x100000 && (m->picture == M72 || (sound && sound->size >= 0xF000)) && standIn();
	good = good && (!m->mcu || (mcu && mcu->size >= 0x1000 && !(mcu->size & (mcu->size - 1)))) && (samples || (!m->mcu && !m->samples));
	good = good && iremPlanes(&hw.bodies[0], "sprites", IREM_BODIES) && iremPlanes(&hw.tiles[FRONT], "tiles0", IREM_TILES);
	good = good && (m->picture != M82 || iremPlanes(&hw.bodies[1], "sprites2", IREM_BODIES));
	good = good && (m->picture > M81 || iremPlanes(&hw.tiles[REAR], "tiles1", IREM_TILES) || m->picture == M81);
	if (!good) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	m72Pens(hw.pens, hw.bodyPens, m->picture == M82);
	busSet(program->data);
	memset(&mcuBus, 0, sizeof(mcuBus));
	if (m->mcu) {
		mcuBus.rom = mcu->data, mcuBus.mask = mcu->size - 1, mcuBus.read = mcuRead, mcuBus.write = mcuWrite, mcuBus.out = mcuOut;
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, m->work };
	arcWatched[1] = (struct ArcWork) { maps[FRONT], MAP, m->map[FRONT] };
	arcWatched[2] = (struct ArcWork) { maps[REAR], LARGE_MAP, m->map[REAR] };
	arcWatched[3] = (struct ArcWork) { board.sprites, SPRITES, m->sprites };
	arcWatched[4] = (struct ArcWork) { board.colors[0], COLORS, m->colors[0] };
	arcWatched[5] = (struct ArcWork) { board.colors[1], COLORS, m->colors[1] };
	arcWatched[6] = (struct ArcWork) { (uint8_t*) board.across, sizeof(board.across), 0 };
	arcWatched[7] = (struct ArcWork) { (uint8_t*) board.down, sizeof(board.down), 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStatePart(maps[FRONT], MAP, NULL);
	arcStatePart(maps[REAR], m->picture == M82 ? LARGE_MAP : MAP, NULL);
	arcStatePart(soundRam, m->picture == M72 ? SOUND_RAM : 0x1000, NULL);
	if (m->mcu || hw.entry) {
		arcStatePart(shared, SHARED, NULL);
	}
	if (m->picture == M82) {
		arcStatePart(rows, ROWS, NULL);
		arcStatePart(sprites2, SPRITES, NULL);
	}

	struct Z80SoundWires w = wires[m->sound];
	w.one = true, w.byHand = m->samples == BY_HAND, w.fm = w.voice = 0.33, w.hertz = Z80SOUND_HERTZ;
	z80SoundLoad(&w, samples, BASE_HERTZ, m->samples ? SAMPLE : 0);
	if (m->picture == M72) {
		arcZ80Map(&z80SoundBus, 0x0000, 0xFFFF, soundRam, soundRam);
	} else {
		arcZ80Map(&z80SoundBus, 0x0000, 0xEFFF, sound->data, NULL);
		arcZ80Map(&z80SoundBus, 0xF000, 0xFFFF, soundRam, soundRam);
	}
	return true;
}

// --- Running ---

static void power(void) {
	if (other) {
		other->power();
		return;
	}
	memset(&board, 0, sizeof(board));
	memset(maps, 0, sizeof(maps)), memset(soundRam, 0, sizeof(soundRam)), memset(shared, 0, sizeof(shared));
	memset(rows, 0, sizeof(rows)), memset(sprites2, 0, sizeof(sprites2));
	clocksSet();
	z80SoundPower(SAMPLE);
	z80SoundHold(0, hw.machine->picture == M72);
	arc8051Reset(&board.mcu);
	pic8259Reset(&board.pic);
	board.raster = -1;
	board.turns = hw.machine->cpu == V30 ? TURNS : 0;
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of, and these boards' lines count from the top on)
	arcNecPower(&board.cpu, &bus);
}

// From one blank's start to the next
static void frame(void) {
	if (other) {
		other->frame();
		return;
	}
	clocksSet();
	drawn = 0;
	for (int n = 0; n < LINES; n++) {
		int const line = (BLANK + n) % LINES;
		if (!board.late || line < BLANK) {
			if (line == interrupting() && line < HEIGHT && arcMameLike) {
				drawTo(line + 1);
			}
			lineAsks(line == interrupting());
			blankAsks(line == BLANK);
		}
		for (unsigned at = TURN; at < LINE && arcMameLike && board.turns; at += TURN) {
			arcNecRun(&board.cpu, &bus, arcCycles(&board.clock, (uint64_t) n * LINE + at));
		}
		arcNecRun(&board.cpu, &bus, arcCycles(&board.clock, (uint64_t) (n + 1) * LINE));
	}
	board.late = 0;
	board.turns -= board.turns != 0;
	z80SoundTo(TICKS_FRAME);
	mcuTo(TICKS_FRAME);
	drawTo(HEIGHT);
	if (arcMameLike) {
		paint(0, HEIGHT);
	}
	z80SoundFrame(TICKS_FRAME);
	arcNecFrame(&board.cpu, &bus, arcClockFrame(&board.clock, TICKS_FRAME));
	int64_t const passed = arcClockFrame(&board.mcuClock, TICKS_FRAME);
	board.mcu.clock -= hw.machine->mcu ? passed : 0;
}

static void mode(void) {
}

const struct ArcBoard m72Board = { "Irem's M72, M81, M82, M84 and M85", load, unload, power, frame, mode };
