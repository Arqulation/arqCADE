/* Copyright (c) Tomasz Slanina, Pierpaolo Prazzoli
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/pitnrun.cpp (BSD-3-Clause). */

// Taito's racing board of 1984: a map of characters that is four pictures wide, 64 objects over it and another map, that stays, in front of
// all. The first two can be dark but where a lamp shines, whose shape is in a ROM. The guard is that of busguard.h; one game goes without.

#include "pitnrun.h"
#include "busguard.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 18432000, TICKS_FRAME = 384 * 264 * 3,
	CPU_HERTZ = BASE_HERTZ / 6, SOUND_HERTZ = 5000000 / 2, GUARD_HERTZ = BASE_HERTZ / 6 / 4,
	STEP_HERTZ = BASE_HERTZ / 12 / PSG_CLOCKS, STEPS = 4,  // (of the sound chips: 48,000 samples a second)
	WIDTH = 256, LINES_ALL = 256, TOP = 16, HEIGHT = 224, LAMP = 128,
	RAM = 0x800, FRONT = 0x800, BACK = 0x1000, OBJECTS = 0x100, SOUND_RAM = 0x400,
	COLORS = 96, OBJECT_PENS = 0, BACK_PENS = 32, FRONT_PENS = 64, WATCHDOG = 16,  // blanks
};
enum Port { SYSTEM, INPUTS, COCKTAIL, SWITCHES, PORTS };
enum Switch { NMI_ON = 1, DARKER = 2, BANK = 0x20, TURN_X = 0x40, TURN_Y = 0x80 };  // (B000-B007, a bit each)
enum Dark { LAMP_SHAPE = 3, DARK = 4, LAMP_RIGHT = 8, LAMP_DOWN = 16 };

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock, guardClock, stepClock;
	struct BusGuard guard;
	struct Psg psg[2];
	uint8_t ram[RAM], front[FRONT], back[BACK], objects[OBJECTS], soundRam[SOUND_RAM];
	uint8_t switches, toSound;
	uint8_t scroll[3];                        // across, in two bytes, and down
	uint8_t lamp[2], dark;                    // where the lamp shines, and whether all else is dark
	uint8_t told;                             // of the blank: the NMI line
	uint8_t quiet, late;                      // blanks since the program last said that it runs
	uint8_t spare[6];
} board;
static struct {
	const uint32_t* port[PORTS];
	bool guarded;
	const uint8_t* lamps;
	struct ArcTiles front, back, objects;
	uint16_t pens[COLORS];                    // each the number of its color; the first of each eight objects' and of each sixteen front's isn't drawn
	uint32_t colors[COLORS];
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct PsgWiring chips;
static struct ArcStream noises[2];

static uint8_t input(enum Port n) {
	return (uint8_t) *hw.port[n];
}

static uint64_t nowTicks(void) {
	return hw.guarded ? busGuardNow() : arcTicks(&board.clock, arcZ80Now());
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

// --- The buses ---

static uint8_t readOther(uint16_t at) {
	switch (at) {
	case 0xA800: return input(SYSTEM);
	case 0xB000: return input(SWITCHES);
	case 0xB800:
		board.quiet = hw.guarded ? board.quiet : 0;
		return (uint8_t) ~input(board.switches & TURN_X ? COCKTAIL : INPUTS);
	case 0xD000: return hw.guarded ? busGuardRead() : 0;
	case 0xD800: {
		bool waits = false, had = false;
		if (!hw.guarded) {
			return 0;
		}
		busGuardFlags(&waits, &had);
		return (uint8_t) ~(waits << 1 | had);
	}
	case 0xF000:
		board.quiet = hw.guarded ? 0 : board.quiet;
		return 0;
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0xB000 && at < 0xB008) {
		board.switches = (uint8_t) ((board.switches & ~(1u << (at & 7))) | (data & 1u) << (at & 7));
		board.told &= board.switches & NMI_ON;
		return;
	}
	switch (at) {
	case 0xB800:
		soundTo(nowTicks());
		board.toSound = data;
		break;
	case 0xC800: case 0xC801: case 0xC802:
		board.scroll[at & 3] = data;
		break;
	case 0xC804:
		if (hw.guarded) {
			busGuardWrite(data);
		}
		break;
	case 0xC805: case 0xC806:
		board.lamp[at == 0xC806] = data;
		break;
	case 0xC807:
		board.dark = data;
		break;
	default:  // (A800-A807 make noises, which nobody has measured)
		break;
	}
}

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint8_t latch(unsigned port) {
	(void) port;
	return board.toSound;
}

static void chipTo(unsigned n, uint64_t ticks) {
	psgTo(&board.psg[n], &chips, arcCycles(&board.stepClock, ticks), &noises[n]);
}

static uint8_t soundIn(uint16_t port) {
	if ((port & 0xFF) != 0x8F) {
		return 0;
	}
	chipTo(0, arcTicks(&board.soundClock, arcZ80Now()));
	return psgRead(&board.psg[0], &chips);
}

static void soundOut(uint16_t port, uint8_t data) {
	uint8_t const at = (uint8_t) port;
	if (at == 0) {
		board.toSound = 0;
	} else if (at >= 0x8C && at < 0x90) {
		unsigned const n = at < 0x8E;
		if (at & 1) {
			chipTo(n, arcTicks(&board.soundClock, arcZ80Now()));
			psgWrite(&board.psg[n], &chips, data);
		} else {
			psgAddress(&board.psg[n], data);
		}
	}
}

static void soundTaken(void) {
	board.sound.irq = 0;
}

// --- The picture ---

static struct ArcCell backCell(unsigned column, unsigned row) {
	return (struct ArcCell) { board.back[row * 128 + column] | (board.switches & BANK ? 0x100u : 0), hw.pens + BACK_PENS + (board.switches & DARKER ? 16 : 0), false, false };
}

static struct ArcCell frontCell(unsigned column, unsigned row) {
	return (struct ArcCell) { board.front[row * 32 + column], hw.pens + FRONT_PENS, false, false };
}

static void show(void) {
	static uint16_t dots[WIDTH * LINES_ALL];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = LINES_ALL };
	bool const turnX = board.switches & TURN_X, turnY = board.switches & TURN_Y;
	int left = 0, top = 0;
	arcCanvasStart(&canvas, 0);
	if (board.dark & DARK) {
		left = 131 - board.lamp[0] + (board.dark & LAMP_RIGHT ? 256 : 0), top = 128 - board.lamp[1] + (board.dark & LAMP_DOWN ? 256 : 0);
		left = turnX ? 144 - left : left, top = turnY ? 128 - top : top;
		canvas.left = left > 0 ? left : 0, canvas.top = top > 0 ? top : 0;
		canvas.right = left + LAMP < WIDTH ? left + LAMP : WIDTH, canvas.bottom = top + LAMP < LINES_ALL ? top + LAMP : LINES_ALL;
	}
	arcMap(&canvas, &hw.back, 128, 32, board.scroll[0] | board.scroll[1] << 8, board.scroll[2], turnX, turnY, backCell);
	for (unsigned at = 0; at < OBJECTS; at += 4) {
		const uint8_t* const o = board.objects + at;
		int const x = turnX ? 241 - o[3] : o[3] + 1, y = turnY ? o[0] : 240 - o[0];
		arcDraw(&canvas, &hw.objects, (o[1] & 0x3Fu) | (o[2] & 0x80u) >> 1 | (o[2] & 0x40u) << 1, hw.pens + OBJECT_PENS + (o[2] & 3) * 8,
			(o[1] >> 6 & 1) != turnX, (o[1] >> 7) != turnY, x, y);
	}
	if (board.dark & DARK) {
		const uint8_t* const lamp = hw.lamps + (board.dark & LAMP_SHAPE) * (LAMP * LAMP / 8);
		for (int y = canvas.top; y < canvas.bottom; y++) {
			for (int x = canvas.left; x < canvas.right; x++) {
				unsigned const i = (unsigned) (turnX ? LAMP - 1 - (x - left) : x - left), j = (unsigned) (turnY ? LAMP - 1 - (y - top) : y - top);
				if (!(lamp[j * (LAMP / 8) + i / 8] >> (~i & 7) & 1)) {
					dots[y * WIDTH + x] = 0;
				}
			}
		}
		canvas.left = canvas.top = 0, canvas.right = WIDTH, canvas.bottom = LINES_ALL;
	}
	arcMap(&canvas, &hw.front, 32, 32, 0, 0, turnX, turnY, frontCell);
	arcCanvasShow(&canvas, 0, TOP, hw.colors);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.soundClock.hertz = SOUND_HERTZ, board.guardClock.hertz = GUARD_HERTZ;
	board.stepClock.hertz = STEP_HERTZ;
	board.clock.base = board.soundClock.base = board.guardClock.base = board.stepClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	board.clock.rest %= BASE_HERTZ, board.soundClock.rest %= BASE_HERTZ, board.guardClock.rest %= BASE_HERTZ, board.stepClock.rest %= BASE_HERTZ;
	clocksSet();
	if (hw.guarded) {
		busGuardLoaded();
	}
	psgLoaded(&board.psg[0]);
	psgLoaded(&board.psg[1]);
	arcStreamLoaded(&noises[0]);
	arcStreamLoaded(&noises[1]);
	board.told &= 1, board.late &= 1;
}

static void colorsSet(const uint8_t* prom) {
	for (unsigned i = 0; i < COLORS; i++) {
		// (The back's second colors are its first, as a circuit darkens them: how much is a guess of MAME's authors.)
		bool const darker = i >= BACK_PENS + 16 && i < FRONT_PENS;
		uint8_t const data = prom[darker ? i - 16 : i];
		uint32_t const by = darker ? 3 : 1;
		uint32_t const red = (data & 1u) * 0x21 + (data >> 1 & 1u) * 0x47 + (data >> 2 & 1u) * 0x97;
		uint32_t const green = (data >> 3 & 1u) * 0x21 + (data >> 4 & 1u) * 0x47 + (data >> 5 & 1u) * 0x97;
		uint32_t const blue = (data >> 6 & 1u) * 0x47 + (data >> 7) * 0x97u;
		hw.colors[i] = red / by << 16 | green / by << 8 | blue / by;
		hw.pens[i] = (i < BACK_PENS && !(i & 7)) || (i >= FRONT_PENS && !(i & 15)) ? ARC_CLEAR : (uint16_t) i;
	}
}

static void unload(void) {
	arcTilesFree(&hw.front);
	arcTilesFree(&hw.back);
	arcTilesFree(&hw.objects);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "SYSTEM", "INPUTS", "COCKTAIL", "DSW" };
	static const struct ArcLayout fronts = { 8, 8, 4, 256, 128, { 0x8000, 0x8004, 0, 4 }, { 0, 1, 2, 3, 8, 9, 10, 11 }, { 0, 16, 32, 48, 64, 80, 96, 112 } };
	static const struct ArcLayout backs = { 8, 8, 4, 512, 128, { 0x10000, 0x10004, 0, 4 }, { 0, 1, 2, 3, 8, 9, 10, 11 }, { 0, 16, 32, 48, 64, 80, 96, 112 } };
	static const struct ArcLayout objects = { 16, 16, 3, 256, 256, { 0, 0x10000, 0x20000 }, { 0, 1, 2, 3, 4, 5, 6, 7, 64, 65, 66, 67, 68, 69, 70, 71 },
		{ 0, 8, 16, 24, 32, 40, 48, 56, 128, 136, 144, 152, 160, 168, 176, 184 } };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const guard = arcMemory("mcu");
	const struct ArcMemory *const front = arcMemory("fgtiles"), *const back = arcMemory("bgtiles"), *const pieces = arcMemory("sprites");
	const struct ArcMemory *const lamps = arcMemory("spot"), *const colors = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	hw.guarded = !strcmp(arcGame.set->machine, "pitnrun_mcu");
	if (!program || program->size < 0x8000 || !sound || sound->size < 0x2000 || (hw.guarded && (!guard || guard->size < 0x800)) || !front || front->size < 0x2000
			|| !back || back->size < 0x4000 || !pieces || pieces->size < 0x6000 || !lamps || lamps->size < 0x2000 || !colors || colors->size < COLORS
			|| !arcTilesLoad(&hw.front, front, &fronts) || !arcTilesLoad(&hw.back, back, &backs) || !arcTilesLoad(&hw.objects, pieces, &objects)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.lamps = lamps->data;
	colorsSet(colors->data);

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothing, bus.out = nowhere;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL);
	arcZ80Map(&bus, 0x8000, 0x87FF, board.ram, board.ram);
	arcZ80Map(&bus, 0x8800, 0x8FFF, board.front, board.front);
	arcZ80Map(&bus, 0x9000, 0x9FFF, board.back, board.back);
	arcZ80Map(&bus, 0xA000, 0xA0FF, board.objects, board.objects);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = nothing, soundBus.writeOther = nowhere, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.acknowledge = soundTaken;
	arcZ80Map(&soundBus, 0x0000, 0x1FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x3800, 0x3BFF, board.soundRam, board.soundRam);
	chips = (struct PsgWiring) { .steps = STEPS, .in = latch };
	if (hw.guarded) {
		busGuardWire(&board.guard, &(struct BusGuardWiring) { .program = guard->data, .cpu = &board.cpu, .bus = &bus, .clock = &board.clock, .own = &board.guardClock,
			.shares = arcMameLike });
	}

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = (double) STEP_HERTZ / STEPS;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0x8000 };
	arcWatched[1] = (struct ArcWork) { board.front, sizeof(board.front), 0x8800 };
	arcWatched[2] = (struct ArcWork) { board.back, sizeof(board.back), 0x9000 };
	arcWatched[3] = (struct ArcWork) { board.objects, sizeof(board.objects), 0xA000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&noises[0]);
	arcStreamPart(&noises[1]);
	return true;
}

// --- Running ---

static void reset(void) {
	arcZ80Reset(&board.cpu);
	arcZ80Reset(&board.sound);
	board.sound.irq = 0;
	if (hw.guarded) {
		busGuardReset();
	}
	for (unsigned n = 0; n < 2; n++) {
		int64_t const at = board.psg[n].at, rest = board.psg[n].rest;
		psgPower(&board.psg[n]);
		board.psg[n].at = at, board.psg[n].rest = rest;
	}
	board.switches = board.told = board.quiet = 0;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.sound);
	if (hw.guarded) {
		busGuardPower();
	}
	for (unsigned n = 0; n < 2; n++) {
		psgPower(&board.psg[n]);
		arcStreamSet(&noises[n], arcOutput.soundRate, arcOutput.soundRate, 0.50 * 0.5);
	}
	reset();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	if (!board.late) {
		if (++board.quiet >= WATCHDOG) {
			reset();
		}
		if (board.switches & NMI_ON && !board.told) {
			board.told = board.cpu.nmi = 1;
		}
		board.sound.irq = 1;
	}
	board.late = 0;
	if (hw.guarded) {
		busGuardRun(TICKS_FRAME);
	} else {
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	}
	soundTo(TICKS_FRAME);
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	chipTo(0, TICKS_FRAME);
	chipTo(1, TICKS_FRAME);
	unsigned const n = noises[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&noises[0], sums, n);
	arcStreamMix(&noises[1], sums, n);
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
	int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	psgFrame(&board.psg[0], steps);
	psgFrame(&board.psg[1], steps);
	if (hw.guarded) {
		board.guard.cpu.clock -= arcClockFrame(&board.guardClock, TICKS_FRAME);
	}
}

static void mode(void) {
}

const struct ArcBoard pitnrunBoard = { "Taito's racing board of 1984", load, unload, power, frame, mode };
