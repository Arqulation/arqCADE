/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sunelectronics/shangha3.cpp (BSD-3-Clause). */

// Sun Electronics' boards of 1993 and 1994 with the GA9201: a chip that draws tiles of 16 by 16 dots into a picture of its own when the 68000 tells it
// to. What it draws is a list in its RAM, up to the RAM's end: one tile or a row of them, larger or smaller, or a rectangle of a map that lies in the same
// RAM. The picture is never cleared. shangha3 has an MSM6295 and a YM2149 beside the 68000; heberpop and blocken have a Z80 with a YM3438 and the MSM6295.

#include "shangha3.h"
#include "../psg.h"
#include "../tiles.h"
#include "msm6295.h"
#include "opn.h"

#include <stdio.h>
#include <string.h>

#define OPN_NAME(x) shangha3Opn##x
#define OPN_YM3438 1
#include "opn.inc"

enum {
	BASE_HERTZ = 8000000, TICKS_LINE = 512, LINES = 263, TICKS_FRAME = TICKS_LINE * LINES,  // a tick is a dot, after MAME's guess
	WIDTH = 384, HEIGHT = 224, TOP = 16, TICKS_BLANK = (LINES - HEIGHT) * TICKS_LINE,
	MAIN_HERTZ = 16000000, Z80_HERTZ = 6000000, OPN_HERTZ = 8000000, OPN_STEP = 144, OPN_BUSY = 192,
	OKI_HERTZ = 1056000, OKI_CLOCKS = 132, PSG_HERTZ = 1500000, PSG_STEPS = 8, RATE = 48000,
	WORK = 0x8000, COLORS = 0x800, CLEAR = 15, SHADOW = 14, DARK = 0x800,
};
enum Port { INPUTS, SYSTEM, DSW, DSW1, DSW2, PORTS };
static const struct Machine {
	const char* name;
	uint32_t program, palette, ports;
	bool z80, shadows;               // dots of number 14 darken what is under them
	uint32_t bank;                   // of the samples: how large
} machines[] = {
	{ "shangha3", 0x80000, 0x100000, 0x200000, false, true, 0 }, { "heberpop", 0x100000, 0x100000, 0x200000, true, false, 0x40000 },
	{ "blocken", 0x100000, 0x200000, 0x100000, true, false, 0x20000 },
};

static struct {
	struct Arc68k cpu;
	struct ArcZ80 z80;
	struct ArcClock clock, soundClock;
	struct Opn opn;
	struct Psg psg;
	struct Msm6295 oki;
	int64_t opnAt, opnRest, busy;    // how far the YM3438 has run in its own clocks, what the last frames left over of one, and until when it is busy
	uint64_t okiAt, okiRest, mixRest, psgRest;
	uint16_t work[WORK], palette[COLORS];
	uint16_t dots[HEIGHT][WIDTH];    // the chip's picture, as much as is seen; bit 11: a shadow lies on it
	uint16_t list;                   // where the chip's begins, in eights of words
	uint8_t guard;                   // how many answers a small chip has given
	uint8_t turned, latch, waits, bank, asked, late;
	uint8_t soundRam[0x800];
	uint8_t spare[7];
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	uint16_t *program, *tiles;
	const struct ArcMemory* samples;
	struct ArcTiles shapes;
} hw;
static struct Arc68kBus bus;
static struct ArcZ80Bus soundBus;
static struct ArcStream music, tones, spoken;

static inline void put(uint16_t* to, uint16_t data, uint16_t mask) {
	*to = (uint16_t) ((*to & ~mask) | (data & mask));
}

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The chip that draws ---

struct Window { int left, top, right, bottom; };     // where it may draw, the last dot and line included

struct Shape {
	uint32_t tile;
	unsigned color;
	bool flipX, flipY;
	uint32_t wide, high;                             // in dots, once it is drawn
	bool shadows;
};

static void shapeDraw(const struct Window* w, const struct Shape* s, int x, int y) {
	const uint8_t* const tile = hw.shapes.dots + (size_t) (s->tile % hw.shapes.count) * 256;
	if (!s->wide || !s->high) {
		return;
	}
	uint32_t const stepX = (16u << 16) / s->wide, stepY = (16u << 16) / s->high;
	int const top = y > w->top ? y : w->top, left = x > w->left ? x : w->left;
	int const bottom = y + (int) s->high - 1 < w->bottom ? y + (int) s->high - 1 : w->bottom;
	int const right = x + (int) s->wide - 1 < w->right ? x + (int) s->wide - 1 : w->right;
	for (int line = top; line <= bottom; line++) {
		uint32_t const down = (uint32_t) (line - y), row = (s->flipY ? s->high - 1 - down : down) * stepY >> 16;
		uint16_t* const to = board.dots[line - TOP];
		for (int column = left; column <= right; column++) {
			uint32_t const along = (uint32_t) (column - x), at = (s->flipX ? s->wide - 1 - along : along) * stepX >> 16;
			uint8_t const dot = tile[row * 16 + at];
			if (dot == SHADOW && s->shadows) {       // the lowest 128 colors have dark ones of their own; the others are made darker
				to[column] = (uint16_t) (to[column] < 128 ? to[column] + 128 : to[column] | DARK);
			} else if (dot != CLEAR) {
				to[column] = (uint16_t) ((s->color * 16 + dot) & (COLORS - 1));
			}
		}
	}
}

static void mapDraw(const uint16_t* o, const struct Window* w, int x, int y, int wide, int high, bool flipX, bool flipY) {
	bool const small = o[4] & 4;                     // its tiles lie as close as if they had 8 by 8 dots
	int const size = small ? 8 : 16, pieces = small ? 2 : 1;
	int const fromX = o[8] / 16, fromY = o[9] / 16, inX = fromX & 15, inY = fromY & 15;
	int const columns = ((wide + 15) / 16 + 1) * pieces, rows = ((high + 15) / 16 + 1) * pieces;
	int const firstX = fromX / size, firstY = fromY / size;
	for (int j = 0; j < rows; j++) {
		int const row = j + firstY, down = size * j * (0x200 - o[13]) / 0x100 - inY;
		for (int i = 0; i < columns; i++) {
			int const column = (i + firstX) & 0xFF, along = size * i * (0x200 - o[10]) / 0x100 - inX;
			unsigned const word = board.work[small ? (row & 0x1F) | column << 5 : (row & 0x0F) | column << 4 | (row & 0x10) << 8];
			struct Shape const s = { .tile = (word & 0x0FFF) | (o[1] & 0xF000), .color = word >> 12 | (o[5] & 0x70), .flipX = flipX, .flipY = flipY,
				.wide = 16, .high = 16 };
			shapeDraw(w, &s, flipX ? x + wide - 15 - along : x + along, flipY ? y + high - 15 - down : y + down);
		}
	}
}

static uint32_t larger(unsigned zoom) {              // 16 dots come to
	return ((0x200 - zoom) * 0x100 * 16 + 0x8000) >> 16;
}

static void listDraw(void) {
	for (uint32_t at = (uint32_t) board.list << 3; at + 16 <= WORK; at += 16) {
		const uint16_t* const o = board.work + at;
		int const wide = o[6], high = o[7];          // less one
		int x = o[2] >> 4 & 0x1FF, y = o[3] >> 4 & 0x1FF;
		bool flipX = o[4] & 1, flipY = o[4] & 2;
		x -= x >= 0x180 ? 0x200 : 0, y -= y >= 0x100 ? 0x200 : 0;
		if (!(wide || high) || wide >= 512 || high >= 256 || o[10] >= 0x1F0 || o[13] >= 0x1F0) {
			continue;
		}
		if (board.turned) {
			x = 383 - x - wide, y = 255 - y - high;
			flipX = !flipX, flipY = !flipY;
		}
		struct Window const w = { x > 0 ? x : 0, y > TOP ? y : TOP, x + wide < WIDTH - 1 ? x + wide : WIDTH - 1,
			y + high < TOP + HEIGHT - 1 ? y + high : TOP + HEIGHT - 1 };
		if (o[4] & 8) {
			mapDraw(o, &w, x, y, wide, high, flipX, flipY);
			continue;
		}
		struct Shape s = { .tile = o[1], .color = o[5] & 0x7F, .flipX = flipX, .flipY = flipY, .shadows = hw.machine->shadows };
		if (o[10] <= 1 && o[13] <= 1) {              // so large that one dot fills it all
			s.wide = s.high = 4096;
			shapeDraw(&w, &s, x, y);
			continue;
		}
		s.wide = larger(o[10]), s.high = larger(o[13]);
		for (int i = 0; i < (wide + 15) / 16; i++) {
			shapeDraw(&w, &s, x + 16 * i, y);
			s.tile = (s.tile & 15) == 15 ? (s.tile + 0x100) & 0xFFF0 : s.tile + 1;
		}
	}
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	static uint32_t hues[2 * COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.palette[i];
		unsigned const red = c >> 11 & 31, green = c >> 6 & 31, blue = c >> 1 & 31;
		unsigned const r = red << 3 | red >> 2, g = green << 3 | green >> 2, b = blue << 3 | blue >> 2;
		hues[i] = r << 16 | g << 8 | b;
		hues[i + DARK] = r * 3 / 5 << 16 | g * 3 / 5 << 8 | b * 3 / 5;
	}
	for (unsigned y = 0; y < HEIGHT; y++) {
		for (unsigned x = 0; x < WIDTH; x++) {
			arcPicture[y * WIDTH + x] = hues[board.dots[y][x] & (2 * COLORS - 1)];
		}
	}
}

// --- Sound ---

static inline uint8_t okiByte(const struct ArcMemory* m, uint32_t at) {
	uint32_t const bank = hw.machine->bank;
	at += bank == 0x40000 ? board.bank * bank : bank && at >= bank ? board.bank * bank - bank : 0;
	return at < m->size ? m->data[at] : 0;
}
#define MSM6295_NAME(x) shangha3Oki##x
#define MSM6295_BUS const struct ArcMemory
#define MSM6295_ROM(m, s, a) okiByte((m), (a))
#include "msm6295.inc"

static void okiTo(uint64_t ticks) {
	uint64_t const each = (uint64_t) OKI_CLOCKS * BASE_HERTZ;
	board.okiRest += ticks > board.okiAt ? (ticks - board.okiAt) * OKI_HERTZ : 0;
	board.okiAt = ticks > board.okiAt ? ticks : board.okiAt;
	for (; board.okiRest >= each; board.okiRest -= each) {
		int32_t level;
		if (!shangha3OkiRun(hw.samples, &board.oki, &level, 1)) {
			level = 0;
		}
		arcStreamAdd(&spoken, level, level);
	}
}

static uint8_t switches(unsigned port) {
	return (uint8_t) *hw.port[port ? DSW2 : DSW1];
}
static const struct PsgWiring psgWiring = { .yamaha = true, .steps = PSG_STEPS, .in = switches };

static void psgCatch(uint64_t ticks) {
	psgTo(&board.psg, &psgWiring, (int64_t) ((ticks * (PSG_HERTZ / PSG_CLOCKS) + board.psgRest) / BASE_HERTZ), &tones);
}

static int64_t opnClock(int64_t z80) {               // four of its clocks to three of the Z80's
	return (z80 * (OPN_HERTZ / 2000000) + board.opnRest) / (Z80_HERTZ / 2000000);
}

static void opnAsks(void) {                          // its interrupt is the Z80's NMI
	bool const asks = shangha3OpnReadStatus(&board.opn) & 3;
	board.z80.nmi |= asks && !board.asked;
	board.asked = asks;
}

static void opnTo(int64_t clock) {
	while (board.opnAt + OPN_STEP <= clock) {
		int16_t a[2];
		shangha3OpnClock(&board.opn, a);
		arcStreamAdd(&music, a[0] + a[1], a[0] + a[1]);
		board.opnAt += OPN_STEP;
	}
	opnAsks();
}

static void soundPlan(void) {                        // the first of its samples after which a timer may ask, or an earlier one
	const struct Opn* const y = &board.opn;
	int64_t samples = INT64_MAX;
	if (y->timerA.enable && y->timerA.irq && !y->timerA.line) {
		samples = y->timerA.enable == y->timerA.enableLatch ? 0x400 - (y->timerA.counter & 0x3FF) : 1;
	}
	if (y->timerB.enable && y->timerB.irq && !y->timerB.line) {
		int64_t const b = y->timerB.enable == y->timerB.enableLatch ? (0x100 - y->timerB.counter) * 16 - (y->timerB.divider & 15) : 1;
		samples = b < samples ? b : samples;
	}
	board.z80.event = samples == INT64_MAX ? INT64_MAX : ((board.opnAt + samples * OPN_STEP) * 3 - board.opnRest + 3) / 4;
}

static void soundEvent(int64_t now) {
	opnTo(opnClock(now));
	soundPlan();
	board.z80.event = board.z80.event <= now ? now + 1 : board.z80.event;
}

static uint8_t soundRead(uint16_t at) {
	(void) at;
	return 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint64_t soundTicks(void) {
	return arcTicks(&board.soundClock, arcZ80Now());
}

static uint8_t soundIn(uint16_t port) {
	port &= 0xFF;
	if (port < 4) {
		int64_t const clock = opnClock(arcZ80Now());
		opnTo(clock);
		soundPlan();
		return (uint8_t) ((shangha3OpnReadStatus(&board.opn) & 3) | (clock < board.busy ? 0x80 : 0));
	} else if (port == 0x80) {
		okiTo(soundTicks());
		return shangha3OkiRead(&board.oki);
	} else if (port == 0xC0) {
		board.waits = 0, board.z80.irq = 0;
		return board.latch;
	}
	return 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (port < 4) {
		int64_t const clock = opnClock(arcZ80Now());
		opnTo(clock);
		shangha3OpnWrite(&board.opn, port, data);
		board.busy = port & 1 ? clock + OPN_BUSY : board.busy;
		opnAsks();
		soundPlan();
	} else if (port == 0x80) {
		okiTo(soundTicks());
		shangha3OkiWrite(hw.samples, &board.oki, data);
	}
}

static void soundTo(uint64_t ticks) {
	if (hw.machine->z80) {
		arcZ80Run(&board.z80, &soundBus, arcCycles(&board.soundClock, ticks));
	}
}

// --- The 68000's bus ---

static void taken(int level) {
	(void) level;                                    // (the program lets go of the line itself)
}

static uint16_t input(enum Port port, unsigned lines) {     // (these bits are low during the blank)
	return (uint16_t) ((*hw.port[port] & ~lines) | (nowTicks() < TICKS_BLANK ? 0 : lines));
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	static const uint8_t answers[9] = { 0x0, 0x1, 0x3, 0x7, 0xF, 0xE, 0xC, 0x8, 0x0 };
	bool const low = mask & 0x00FF;
	if (address - hw.machine->ports >= 0x100) {
		return 0;
	}
	switch (address - hw.machine->ports) {
	case 0x00: return input(INPUTS, hw.machine->z80 ? 0x8080 : 0);
	case 0x02: return input(SYSTEM, hw.machine->z80 ? 0 : 0x0080);
	case 0x04: return hw.machine->z80 ? (uint16_t) *hw.port[DSW] : 0;
	case 0x1E:
		if (low && !hw.machine->z80) {
			psgCatch(nowTicks());
			return psgRead(&board.psg, &psgWiring);
		}
		return 0;
	case 0x4E:
		if (!hw.machine->z80) {
			uint8_t const data = answers[board.guard];
			board.guard = (uint8_t) ((board.guard + 1) % 9);
			return data;
		}
		return 0;
	case 0x6E:
		if (low && !hw.machine->z80) {
			okiTo(nowTicks());
			return shangha3OkiRead(&board.oki);
		}
		return 0;
	default: return 0;
	}
}

static void bankSet(uint8_t data) {                  // (with the coin counters' port)
	uint8_t const bank = hw.machine->bank == 0x40000 ? data >> 3 & 1 : hw.machine->bank ? data >> 4 & 3 : 0;
	if (bank != board.bank) {
		okiTo(nowTicks());
		board.bank = bank;
	}
	arcCoinLocks(3, data & 4 ? 0 : 3);
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	bool const low = mask & 0x00FF, z80 = hw.machine->z80;
	if (address == 0x340000) {
		board.turned = low ? data >> 7 & 1 : board.turned;
		return;
	} else if (address == 0x360000) {
		put(&board.list, data, mask);
		return;
	} else if (address - hw.machine->ports >= 0x100) {
		return;
	}
	switch (address - hw.machine->ports) {
	case 0x08: listDraw(); break;
	case 0x0A: arc68kIrq(&board.cpu, 0); break;
	case 0x0C:
		if (z80 ? low : (mask & 0xFF00) != 0) {
			bankSet((uint8_t) (z80 ? data : data >> 8));
		}
		break;
	case 0x0E:
		if (z80 && low) {
			soundTo(nowTicks());
			board.latch = (uint8_t) data, board.waits = 1, board.z80.irq = 1;
		}
		break;
	case 0x2E:
		if (!z80 && low) {
			psgCatch(nowTicks());
			psgWrite(&board.psg, &psgWiring, (uint8_t) data);
		}
		break;
	case 0x3E:
		if (!z80 && low) {
			psgAddress(&board.psg, (uint8_t) data);
		}
		break;
	case 0x6E:
		if (!z80 && low) {
			okiTo(nowTicks());
			shangha3OkiWrite(hw.samples, &board.oki, (uint8_t) data);
		}
		break;
	default: break;
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
	board.soundClock.hertz = Z80_HERTZ, board.soundClock.base = BASE_HERTZ;
	board.clock.rest %= BASE_HERTZ, board.soundClock.rest %= BASE_HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	board.late &= 1, board.turned &= 1, board.waits &= 1, board.asked &= 1, board.bank &= 3, board.guard %= 9;
	board.okiAt = 0, board.okiRest %= (uint64_t) OKI_CLOCKS * BASE_HERTZ, board.mixRest %= BASE_HERTZ, board.psgRest %= BASE_HERTZ;
	board.opnRest = board.opnRest < 0 || board.opnRest > 2 ? 0 : board.opnRest;
	board.opnAt = board.opnAt < -1000 || board.opnAt > 1000 ? 0 : board.opnAt;
	board.busy = board.busy > 1000 ? 0 : board.busy;
	arc68kLoaded(&board.cpu);
	arcZ80Loaded(&board.z80);
	shangha3OpnLoaded(&board.opn);
	shangha3OkiLoaded(&board.oki);
	psgLoaded(&board.psg);
	arcStreamLoaded(&music), arcStreamLoaded(&tones), arcStreamLoaded(&spoken);
}

static void unload(void) {
	arcTilesFree(&hw.shapes);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const portNames[PORTS] = { "INPUTS", "SYSTEM", "DSW", "DSW1", "DSW2" };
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
	struct ArcMemory* const shapes = (struct ArcMemory*) arcMemory("blitter");
	const struct ArcMemory* const talker = arcMemory("audiocpu");
	hw.samples = arcMemory("oki");
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 4, .step = 1024, .plane = { 0, 1, 2, 3 } };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = (i ^ 1) * 4, l.y[i] = i * 64;
	}
	l.count = shapes ? (uint32_t) shapes->size / 128 : 0;
	if (!program || program->size < hw.machine->program || !l.count || !hw.samples || (hw.machine->z80 && (!talker || talker->size < 0x10000))
		|| !arcTilesLoad(&hw.shapes, shapes, &l)) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	arcWordsToHost(program->data, program->size);
	arcWordsToHost(shapes->data, shapes->size);      // (the programs of the later two can read them)
	hw.program = (uint16_t*) (void*) program->data, hw.tiles = (uint16_t*) (void*) shapes->data;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(portNames[i]);
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = taken;
	arc68kMap(&bus, 0, hw.machine->program - 1, hw.program, NULL);
	arc68kMap(&bus, hw.machine->palette, hw.machine->palette + 0xFFF, board.palette, board.palette);
	arc68kMap(&bus, 0x300000, 0x30FFFF, board.work, board.work);
	if (hw.machine->z80) {
		arc68kMap(&bus, 0x800000, 0x800000 + (uint32_t) (shapes->size < 0x380000 ? shapes->size : 0x380000) - 1, hw.tiles, NULL);
		memset(&soundBus, 0, sizeof(soundBus));
		soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.event = soundEvent;
		arcZ80Map(&soundBus, 0x0000, 0xF7FF, talker->data, NULL);
		arcZ80Map(&soundBus, 0xF800, 0xFFFF, board.soundRam, board.soundRam);
	}
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.aspect = 4.0 / 3.0, arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = RATE;
	arcWork = (struct ArcWork) { ARC_BIG(board.work), sizeof(board.work), 0x300000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.palette, sizeof(board.palette), hw.machine->palette };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&music), arcStreamPart(&tones), arcStreamPart(&spoken);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	board.late = arcMameLike;                        // (MAME's screens start at a blank that nobody is told of)
	clocksSet();
	shangha3OpnPower(&board.opn);
	psgPower(&board.psg);
	shangha3OkiPower(&board.oki, true);
	arcStreamSet(&music, (double) OPN_HERTZ / OPN_STEP, RATE, 0.40 * 2 / 3);  // (as MAME has the YM3438)
	arcStreamSet(&tones, (double) PSG_HERTZ / PSG_CLOCKS / PSG_STEPS, RATE, 0.30 * 0.5);
	arcStreamSet(&spoken, (double) OKI_HERTZ / OKI_CLOCKS, RATE, 16);
	arcZ80Power(&board.z80);
	board.z80.vector = 0xFF, board.z80.event = INT64_MAX;
	arc68kPower(&board.cpu, &bus);
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late) {
		arc68kIrq(&board.cpu, 4);
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	soundTo(TICKS_FRAME);
	show();
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));

	uint64_t const due = (uint64_t) TICKS_FRAME * RATE + board.mixRest;
	unsigned const n = (unsigned) (due / BASE_HERTZ);
	board.mixRest = due % BASE_HERTZ;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	okiTo(TICKS_FRAME);
	board.okiAt = 0;
	arcStreamMix(&spoken, sums, n);
	if (hw.machine->z80) {
		int64_t const passed = arcClockFrame(&board.soundClock, TICKS_FRAME), theirs = opnClock(passed);
		opnTo(theirs);
		board.opnRest = (passed * 4 + board.opnRest) % 3;
		board.opnAt -= theirs, board.busy = board.busy > theirs ? board.busy - theirs : 0;
		arcStreamMix(&music, sums, n);
		arcZ80Frame(&board.z80, passed);
		soundPlan();
	} else {
		psgCatch(TICKS_FRAME);
		uint64_t const steps = (uint64_t) TICKS_FRAME * (PSG_HERTZ / PSG_CLOCKS) + board.psgRest;
		board.psgRest = steps % BASE_HERTZ;
		psgFrame(&board.psg, (int64_t) (steps / BASE_HERTZ));
		arcStreamMix(&tones, sums, n);
	}
	arcSoundFinish(sums, n);
}

static void mode(void) {
}

const struct ArcBoard shangha3Board = { "Sun Electronics' boards with the GA9201", load, unload, power, frame, mode };
