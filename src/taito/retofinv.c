/* Copyright (c) Jarek Parchanski, Andrea Mazzoleni
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/retofinv.cpp (BSD-3-Clause). */

// A board that Taito sold in 1985, after one of Namco's: three Z80s, of which two share all of the RAM, a map of 36 characters by 28
// behind 64 objects and another, of one color a character, in front of them. A 68705 guards it, and two SN76489As are its sound.

#include "retofinv.h"
#include "../sn.h"
#include "../taitoguard.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 18432000, LINE = 384 * 3, TICKS_FRAME = LINE * 264,  // (60.6 frames a second; 60.58 were measured)
	CPU_HERTZ = BASE_HERTZ / 6, GUARD_HERTZ = CPU_HERTZ / 4, SLICE = 2 * LINE,
	STEPS = 4, STEP_HERTZ = CPU_HERTZ / SN_CLOCKS,                    // (of the sound chips: 48,000 samples a second)
	COLUMNS = 36, ROWS = 28, WIDTH = COLUMNS * 8, HEIGHT = ROWS * 8,
	MAP = 0x800, SHARED = 0x1800, SOUND_RAM = 0x800,
	CODES = 0x780, PLACES = 0xF80, SHAPES = 0x1780, OBJECTS = 0x80,   // where the objects are in the RAM they share
	SETS = 64, COLORS = 256, WATCHDOG = 180,                          // blanks
};
enum { MAIN, SUB, SOUND, CPUS };
enum Port { P1, P2, SYSTEM, DSW1, DSW2, DSW3, PORTS };
enum Switch { MAIN_ASKS = 1, COINS = 2, SOUND_ON = 4, GUARD_ON = 8, SUB_ASKS = 16, SUB_ON = 32 };  // (C800-C807, a bit each)

static struct {
	struct ArcZ80 cpu[CPUS];
	struct ArcClock clock[CPUS], guardClock, stepClock;
	struct TaitoGuard guard;
	struct Sn chip[2];
	uint8_t front[MAP], shared[SHARED], back[MAP], ram[SOUND_RAM];
	uint32_t over;                            // on MAME, what its frames leave
	uint8_t switches, banks[2], turned;       // banks: of the front's characters and the back's
	uint8_t toSound, fromSound;
	uint8_t quiet, watched, late;             // blanks since the program last said that it runs, once it has
	uint8_t spare[3];
} board;
static struct {
	const uint32_t* port[PORTS];
	bool guarded;
	struct ArcTiles front, objects, back;
	uint16_t frontPens[256][2], objectPens[SETS][16], backPens[SETS][16];
	uint32_t colors[COLORS];
} hw;
static struct ArcZ80Bus bus[CPUS];
static struct TaitoGuardWiring wiring;
static struct ArcStream noises[2];

static uint64_t ticksOf(unsigned n) {
	return arcTicks(&board.clock[n], arcZ80Now());
}

static void upTo(unsigned n, uint64_t ticks) {
	arcZ80Run(&board.cpu[n], &bus[n], arcCycles(&board.clock[n], ticks));
}

static void guardTo(uint64_t ticks) {
	if (hw.guarded) {
		taitoGuardRun(arcCycles(&board.guardClock, ticks));
	}
}

// --- The switches ---

static void hold(unsigned n, bool on) {
	if (on && board.cpu[n].held) {
		arcZ80Reset(&board.cpu[n]);
	}
	board.cpu[n].held = !on;
}

static void switchesSet(uint8_t to) {
	uint8_t const changed = board.switches ^ to;
	board.switches = to;
	board.cpu[MAIN].irq &= to & MAIN_ASKS ? 1 : 0;
	board.cpu[SUB].irq &= to & SUB_ASKS ? 1 : 0;
	arcCoinLocks(1, to & COINS ? 0 : 1);
	hold(SOUND, to & SOUND_ON);
	hold(SUB, to & SUB_ON);
	if (hw.guarded && changed & GUARD_ON) {
		taitoGuardHold(!(to & GUARD_ON));
	}
}

static void switchWrite(unsigned by, unsigned n, bool on) {
	uint8_t const to = (uint8_t) ((board.switches & ~(1u << n)) | (unsigned) on << n), changed = board.switches ^ to;
	uint64_t const now = ticksOf(by);
	if (changed & SOUND_ON) {
		upTo(SOUND, now);
	}
	if (changed & SUB_ON && by != SUB) {
		upTo(SUB, now);
	}
	if (changed & GUARD_ON) {
		guardTo(now);
	}
	switchesSet(to);
}

// --- The buses ---

static uint8_t mainRead(uint16_t at) {
	switch (at) {
	case 0xC000: return (uint8_t) *hw.port[P1];
	case 0xC001: return (uint8_t) *hw.port[P2];
	case 0xC003:
		if (!hw.guarded) {
			return 0;
		}
		guardTo(ticksOf(MAIN));
		return (uint8_t) ((board.guard.toFull ? 0 : 0x10) | (board.guard.fromFull ? 0x20 : 0));
	case 0xC004: return (uint8_t) *hw.port[SYSTEM];
	case 0xC005: return (uint8_t) *hw.port[DSW1];
	case 0xC006: return (uint8_t) *hw.port[DSW2];
	case 0xC007: return (uint8_t) *hw.port[DSW3];
	case 0xE000:
		if (!hw.guarded) {
			return 0;
		}
		guardTo(ticksOf(MAIN));
		return taitoGuardRead();
	case 0xF800:
		upTo(SOUND, ticksOf(MAIN));
		return board.fromSound;
	default: return 0;
	}
}

static void mainWrite(uint16_t at, uint8_t data) {
	if (at >= 0xC800 && at < 0xC808) {
		switchWrite(MAIN, at & 7, data & 1);
		return;
	}
	switch (at) {
	case 0xB800:
		board.turned = data & 1;
		break;
	case 0xB801: case 0xB802:
		board.banks[at & 1 ? 0 : 1] = data & 1;
		break;
	case 0xD000:
		board.quiet = 0, board.watched = 1;
		break;
	case 0xD800:
		upTo(SOUND, ticksOf(MAIN));
		board.toSound = data, board.cpu[SOUND].irq = 1;
		break;
	case 0xE800:
		if (hw.guarded) {
			guardTo(ticksOf(MAIN));
			taitoGuardWrite(data);
		}
		break;
	default:
		break;
	}
}

static uint8_t subRead(uint16_t at) {
	(void) at;
	return 0;
}

static void subWrite(uint16_t at, uint8_t data) {
	if (at >= 0xC800 && at < 0xC808) {
		switchWrite(SUB, at & 7, data & 1);
	}
}

static uint8_t soundRead(uint16_t at) {
	if (at != 0x4000) {
		return 0;
	}
	board.cpu[SOUND].irq = 0;
	return board.toSound;
}

static void chipTo(unsigned n, uint64_t ticks) {
	snTo(&board.chip[n], STEPS, arcCycles(&board.stepClock, ticks), &noises[n]);
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at == 0x6000) {
		board.fromSound = data;
	} else if (at == 0x8000 || at == 0xA000) {
		unsigned const n = at == 0xA000;
		chipTo(n, ticksOf(SOUND));
		snWrite(&board.chip[n], data);
	}
}

static uint32_t ticksFrame(void) {  // (MAME has as many as were measured)
	return arcMameLike ? (uint32_t) ((UINT64_C(100) * BASE_HERTZ + board.over) / 6058) : TICKS_FRAME;
}

// Twice a frame, at even distances: the tempo. (MAME has 120 a second, and says that it is wrong.)
static void soundTicks(int64_t now) {
	(void) now;
	board.cpu[SOUND].nmi = !board.cpu[SOUND].held;
	board.cpu[SOUND].event += arcMameLike ? CPU_HERTZ / 120 : (int64_t) TICKS_FRAME / 2 / 6;
}

// --- The picture ---

static void map(struct ArcCanvas* c, const struct ArcTiles* t, const uint8_t* ram, unsigned bank, bool front) {
	for (unsigned y = 0; y < ROWS; y++) {
		for (unsigned x = 0; x < COLUMNS; x++) {
			unsigned const row = y + 2, column = x - 2;  // (the two columns at each side are elsewhere, on their sides)
			unsigned const at = column & 0x20 ? (column & 0x1F) << 5 | row : row << 5 | column;
			uint8_t const color = ram[0x400 + at];
			arcDraw(c, t, ram[at] | bank << 8, front ? hw.frontPens[color] : hw.backPens[color & (SETS - 1)], board.turned, board.turned,
				(int) (board.turned ? COLUMNS - 1 - x : x) * 8, (int) (board.turned ? ROWS - 1 - y : y) * 8);
		}
	}
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	arcCanvasStart(&canvas, 0);
	map(&canvas, &hw.back, board.back, board.banks[1], false);
	canvas.left = 16, canvas.right = WIDTH - 16;
	for (unsigned at = 0; at < OBJECTS; at += 2) {
		const uint8_t *const o = board.shared + CODES + at, *const place = board.shared + PLACES + at, *const shape = board.shared + SHAPES + at;
		bool const flipX = (shape[0] & 1) != board.turned, flipY = (shape[0] >> 1 & 1) != board.turned;
		unsigned const tall = shape[0] >> 2 & 1, wide = shape[0] >> 3 & 1, tile = o[0] & ~(tall << 1 | wide);
		int const x = (place[1] << 1 | shape[1] >> 7) - 39, y = ((257 - (place[0] << 1 | shape[0] >> 7) - (int) tall * 16) & 0xFF) - 32;
		for (unsigned j = 0; j <= tall; j++) {
			for (unsigned i = 0; i <= wide; i++) {
				arcDraw(&canvas, &hw.objects, tile + (j ^ (flipY ? tall : 0)) * 2 + (i ^ (flipX ? wide : 0)), hw.objectPens[o[1] & (SETS - 1)],
					flipX, flipY, x + (int) i * 16, y + (int) j * 16);
			}
		}
	}
	canvas.left = 0, canvas.right = WIDTH;
	map(&canvas, &hw.front, board.front, board.banks[0], true);
	arcCanvasShow(&canvas, 0, 0, hw.colors);
}

// --- Loading ---

static void clocksSet(void) {
	for (unsigned n = 0; n < CPUS; n++) {
		board.clock[n].hertz = n == SOUND ? CPU_HERTZ : (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock[n].base = BASE_HERTZ;
	}
	board.guardClock.hertz = GUARD_HERTZ, board.stepClock.hertz = STEP_HERTZ, board.guardClock.base = board.stepClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	for (unsigned n = 0; n < CPUS; n++) {
		arcZ80Loaded(&board.cpu[n]);
		board.clock[n].rest %= BASE_HERTZ;
	}
	board.guardClock.rest %= BASE_HERTZ, board.stepClock.rest %= BASE_HERTZ;
	clocksSet();
	if (hw.guarded) {
		taitoGuardLoaded();
	}
	for (unsigned n = 0; n < 2; n++) {
		snLoaded(&board.chip[n]);
		arcStreamLoaded(&noises[n]);
		board.banks[n] &= 1;
	}
	board.switches &= 0x3F;
	board.cpu[MAIN].held = 0, board.cpu[SUB].held = !(board.switches & SUB_ON), board.cpu[SOUND].held = !(board.switches & SOUND_ON);
	struct ArcZ80* const sound = &board.cpu[SOUND];
	sound->event = sound->event < -ARC_Z80_LATE || sound->event > CPU_HERTZ / 60 ? CPU_HERTZ / 120 : sound->event;
	board.over %= 6058, board.turned &= 1, board.watched &= 1, board.late &= 1;
}

static bool pensSet(const struct ArcMemory* colors, const struct ArcMemory* pens, bool copy) {
	if (!colors || colors->size < 3 * COLORS || !pens || pens->size < 0x800) {
		return false;
	}
	for (unsigned i = 0; i < COLORS; i++) {
		hw.colors[i] = (colors->data[i] & 15u) * 0x110000 | (colors->data[COLORS + i] & 15u) * 0x1100 | (colors->data[2 * COLORS + i] & 15u) * 0x11;
		hw.frontPens[i][0] = ARC_CLEAR, hw.frontPens[i][1] = i ? (uint16_t) i : ARC_CLEAR;
	}
	for (unsigned i = 0; i < 0x800; i++) {
		// (On the board two of the lines to these PROMs are crossed. The copies have others, with their upper halves the other way round.)
		uint8_t const crossed = pens->data[(i & ~5u) | (i & 1) << 2 | (i >> 2 & 1)], own = pens->data[i];
		uint8_t const pen = !copy ? crossed : (uint8_t) ((own & 0x0F) | (own & 0x10) << 3 | (own & 0x20) << 1 | (own & 0x40) >> 1 | (own & 0x80) >> 3);
		if (i < 0x400) {
			hw.objectPens[i >> 4][i & 15] = pen == 0xFF ? ARC_CLEAR : pen;
		} else {
			hw.backPens[i >> 4 & (SETS - 1)][i & 15] = pen;
		}
	}
	return true;
}

static bool tilesSet(const struct ArcMemory* front, const struct ArcMemory* objects, const struct ArcMemory* back) {
	if (!front || front->size < 0x1000 || !objects || objects->size < 0x8000 || !back || back->size < 0x4000) {
		return false;
	}
	uint32_t const objectsHalf = (uint32_t) objects->size * 4, backHalf = (uint32_t) back->size * 4;
	struct ArcLayout const fronts = { 8, 8, 1, (uint32_t) front->size / 2 / 8, 64, { 0 }, { 7, 6, 5, 4, 3, 2, 1, 0 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	struct ArcLayout const backs = { 8, 8, 4, backHalf / 128, 128, { 0, backHalf + 4, backHalf, 4 }, { 0, 1, 2, 3, 64, 65, 66, 67 },
		{ 0, 8, 16, 24, 32, 40, 48, 56 } };
	struct ArcLayout const larger = { 16, 16, 4, objectsHalf / 512, 512, { 0, objectsHalf + 4, objectsHalf, 4 },
		{ 0, 1, 2, 3, 64, 65, 66, 67, 128, 129, 130, 131, 192, 193, 194, 195 },
		{ 0, 8, 16, 24, 32, 40, 48, 56, 256, 264, 272, 280, 288, 296, 304, 312 } };
	return arcTilesLoad(&hw.front, front, &fronts) && arcTilesLoad(&hw.objects, objects, &larger) && arcTilesLoad(&hw.back, back, &backs);
}

static void unload(void) {
	arcTilesFree(&hw.front);
	arcTilesFree(&hw.objects);
	arcTilesFree(&hw.back);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "SYSTEM", "DSW1", "DSW2", "DSW3" };
	const struct ArcMemory *const programs[CPUS] = { arcMemory("maincpu"), arcMemory("sub"), arcMemory("audiocpu") }, *const guard = arcMemory("68705:mcu");
	const char* const machine = arcGame.set->machine;
	memset(&hw, 0, sizeof(hw));
	hw.guarded = !strcmp(machine, "retofinv") || !strcmp(machine, "retofinvb1");
	bool good = !hw.guarded || (guard && guard->size >= 0x800);
	for (unsigned n = 0; n < CPUS; n++) {
		good = good && programs[n] && programs[n]->size >= 0x10000;
	}
	if (!good || !pensSet(arcMemory("palette"), arcMemory("clut"), !strncmp(machine, "retofinvb1", 10))
			|| !tilesSet(arcMemory("fgtiles"), arcMemory("sprites"), arcMemory("bgtiles"))) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}

	memset(bus, 0, sizeof(bus));
	bus[MAIN].readOther = mainRead, bus[MAIN].writeOther = mainWrite;
	bus[SUB].readOther = subRead, bus[SUB].writeOther = subWrite;
	bus[SOUND].readOther = soundRead, bus[SOUND].writeOther = soundWrite, bus[SOUND].event = soundTicks;
	for (unsigned n = MAIN; n <= SUB; n++) {
		arcZ80Map(&bus[n], 0x0000, 0x7FFF, programs[n]->data, NULL);
		arcZ80Map(&bus[n], 0x8000, 0x87FF, board.front, board.front);
		arcZ80Map(&bus[n], 0x8800, 0x9FFF, board.shared, board.shared);
		arcZ80Map(&bus[n], 0xA000, 0xA7FF, board.back, board.back);
	}
	arcZ80Map(&bus[SOUND], 0x0000, 0x1FFF, programs[SOUND]->data, NULL);
	arcZ80Map(&bus[SOUND], 0x2000, 0x27FF, board.ram, board.ram);
	arcZ80Map(&bus[SOUND], 0xE000, 0xFFFF, programs[SOUND]->data + 0xE000, NULL);
	if (hw.guarded) {
		wiring = (struct TaitoGuardWiring) { .program = guard->data };
		taitoGuardWire(&board.guard, &wiring);
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = (double) STEP_HERTZ / STEPS;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.shared, sizeof(board.shared), 0x8800 };
	arcWatched[1] = (struct ArcWork) { board.front, sizeof(board.front), 0x8000 };
	arcWatched[2] = (struct ArcWork) { board.back, sizeof(board.back), 0xA000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&noises[0]);
	arcStreamPart(&noises[1]);
	return true;
}

// --- Running ---

static void reset(void) {
	for (unsigned n = 0; n < CPUS; n++) {
		arcZ80Reset(&board.cpu[n]);
		board.cpu[n].irq = 0;
	}
	board.quiet = board.watched = 0;
	switchesSet(0);
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	for (unsigned n = 0; n < CPUS; n++) {
		arcZ80Power(&board.cpu[n]);
	}
	if (hw.guarded) {
		taitoGuardPower();
	}
	for (unsigned n = 0; n < 2; n++) {
		snPower(&board.chip[n]);
		arcStreamSet(&noises[n], arcOutput.soundRate, arcOutput.soundRate, 0.80);
	}
	board.switches = 0x3F;
	reset();
	board.cpu[SOUND].event = arcMameLike ? CPU_HERTZ / 120 : TICKS_FRAME / 4 / 6;
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	uint32_t const ticks = ticksFrame();
	board.over = arcMameLike ? (uint32_t) ((UINT64_C(100) * BASE_HERTZ + board.over) % 6058) : 0;
	clocksSet();
	if (!board.late) {
		if (board.watched && ++board.quiet >= WATCHDOG) {
			reset();
		}
		board.cpu[MAIN].irq |= board.switches & MAIN_ASKS ? 1 : 0;
		board.cpu[SUB].irq |= board.switches & SUB_ASKS && !board.cpu[SUB].held ? 1 : 0;
	}
	board.late = 0;
	for (uint32_t at = SLICE; at < ticks + SLICE; at += SLICE) {  // (two share RAM: neither gets further ahead of the other than this)
		uint32_t const until = at < ticks ? at : ticks;
		upTo(MAIN, until);
		upTo(SUB, until);
	}
	upTo(SOUND, ticks);
	guardTo(ticks);
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	chipTo(0, ticks);
	chipTo(1, ticks);
	unsigned const n = noises[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&noises[0], sums, n);
	arcStreamMix(&noises[1], sums, n);
	arcSoundFinish(sums, n);
	for (unsigned i = 0; i < CPUS; i++) {
		int64_t const passed = arcClockFrame(&board.clock[i], ticks);
		arcZ80Frame(&board.cpu[i], passed);
	}
	if (hw.guarded) {
		board.guard.cpu.clock -= arcClockFrame(&board.guardClock, ticks);
	}
	int64_t const steps = arcClockFrame(&board.stepClock, ticks);
	snFrame(&board.chip[0], steps);
	snFrame(&board.chip[1], steps);
}

static void mode(void) {
}

const struct ArcBoard retofinvBoard = { "Taito's board of 1985 with three Z80s, after Namco's", load, unload, power, frame, mode };
