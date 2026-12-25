/* Copyright (c) Jarek Burczynski, Tomasz Slanina
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * After MAME's taito/bigevglf.cpp (GPL-2.0-or-later). */

// Taito's golf board of 1986: four pages of 256x256 dots of 256 colors, of which one is shown, and up to 48 sprites of 16x64 dots, made of
// characters by lists. A Z80 draws; a second looks after the ball, the switches, the 68705 and the sound, which is that of tones.h.

#include "bigevglf.h"
#include "tones.h"
#include "../taitoguard.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
	BASE_HERTZ = 24000000, TICKS_FRAME = BASE_HERTZ / 60,  // (its authors' guess)
	CPU_HERTZ = 5000000, GUARD_HERTZ = 2000000 / 4,
	WIDTH = 256, TOP = 16, HEIGHT = 224,
	RAM = 0x1000, SECOND_RAM = 0x800, SHARED = 0x400, COLORS = 0x400, LISTS = 0x800, SPRITES = 0xC0, PAGE = 0x10000, BANK = 0x800, BANKS = 0x100,
	CHARACTERS = 0x1000,
};
enum Port { BUTTONS, COINS, SWITCH_1, SWITCH_2, ACROSS_1, ACROSS_2, DOWN_1, DOWN_2, PORTS };

static struct {
	struct ArcZ80 cpu, second;
	struct ArcClock clock, secondClock, guardClock;
	struct Tones sound;
	struct TaitoGuard guard;
	uint8_t ram[RAM], shared[SHARED], secondRam[SECOND_RAM];
	uint8_t colors[2 * COLORS], lists[LISTS], sprites[SPRITES];
	uint8_t pages[4][PAGE];
	uint8_t bank, row, control;   // control: bits 0 and 2 the page that is drawn in, 1 and 3 the one that is shown
	uint8_t asked, answered;      // two flags between the Z80s
	uint8_t player, blinks;       // whose ball is read; and a bit that turns each time that the coins are looked at
	uint8_t late;
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* program;
	uint8_t* dots;                // the characters', a byte each
} hw;
static struct ArcZ80Bus bus, secondBus;
static struct TaitoGuardWiring wiring;
static const struct TonesWiring tones = {
	.places = {
		{ 0xC800, 2, TONES_PSG, 0 }, { 0xCA00, 14, TONES_OKI, 0 },
		{ 0xD800, 1, TONES_LATCH, 0 }, { 0xDA00, 1, TONES_NMI_ON, 1 }, { 0xDC00, 1, TONES_NMI_OFF, 0 }, { 0xDE00, 1, TONES_DAC, 0 },
	},
	.programEnd = 0xBFFF, .ram = 0xC000, .psgs = 1, .yamaha = true, .psgLoud = 0.15, .dacLoud = 0.5, .every = 32768, .everyMame = 33333,
};

static uint8_t input(enum Port n) {
	return (uint8_t) *hw.port[n];
}

static void secondTo(uint64_t ticks) {
	arcZ80Run(&board.second, &secondBus, arcCycles(&board.secondClock, ticks));
}

static void guardTo(uint64_t ticks) {
	taitoGuardRun(arcCycles(&board.guardClock, ticks));
}

static void meet(void) {  // before the first Z80 reads or changes something that the second sees
	secondTo(arcTicks(&board.clock, arcZ80Now()));
}

// --- The first Z80 ---

static void bankSet(void) {
	arcZ80Map(&bus, 0xD000, 0xD7FF, hw.program + 0x10000 + board.bank * BANK, NULL);
}

static void rowSet(void) {
	uint8_t* const row = board.pages[(board.control & 4) >> 1 | (board.control & 1)] + (board.row << 8);
	arcZ80Map(&bus, 0xF000, 0xF0FF, row, row);
}

static uint8_t readOther(uint16_t at) {
	if (at >= 0xD800 && at < 0xD800 + SHARED) {
		meet();
		return board.shared[at & (SHARED - 1)];
	}
	return at >= 0xF840 && at < 0xF840 + SPRITES ? board.sprites[at - 0xF840] : 0;
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at >= 0xD800 && at < 0xD800 + SHARED) {
		meet();
		board.shared[at & (SHARED - 1)] = data;
	} else if (at >= 0xF840 && at < 0xF840 + SPRITES) {
		board.sprites[at - 0xF840] = data;
	}
}

static uint8_t portIn(uint16_t port) {
	if ((port & 0xFF) != 6) {
		return 0;
	}
	meet();
	return (uint8_t) (board.asked | board.answered << 1);
}

static void portOut(uint16_t port, uint8_t data) {
	switch (port & 0xFF) {
	case 1:
		board.control = data;
		rowSet();
		break;
	case 2:
		board.bank = data;
		bankSet();
		break;
	case 3:
		meet();
		board.asked = 1;
		break;
	case 4:
		meet();
		board.answered = 0;
		break;
	case 5:
		board.row = data;
		rowSet();
		break;
	default:
		break;
	}
}

static void acknowledge(void) {
	board.cpu.irq = 0;
}

// --- The second ---

static uint64_t secondTicks(void) {
	return arcTicks(&board.secondClock, arcZ80Now());
}

static uint8_t nothingRead(uint16_t at) {
	(void) at;
	return 0;
}

static void nothingWrite(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static uint8_t secondIn(uint16_t port) {
	switch (port & 0xFF) {
	case 0x00: return input(BUTTONS);
	case 0x02: return input(ACROSS_1 + board.player);
	case 0x03: return input(DOWN_1 + board.player);
	case 0x04:
		guardTo(secondTicks());
		board.blinks ^= 0x20;
		return (uint8_t) ((input(COINS) & 3) | (board.guard.toFull ? 0 : 8) | (board.guard.fromFull ? 0x10 : 0) | board.blinks);
	case 0x05: return input(SWITCH_1);
	case 0x06: return input(SWITCH_2);
	case 0x0B:
		guardTo(secondTicks());
		return taitoGuardRead();
	case 0x20:
		tonesTo(secondTicks());
		return tonesRead();
	case 0x21:
		tonesTo(secondTicks());
		return (uint8_t) ((board.sound.toFull ? 0 : 1) | (board.sound.fromFull ? 2 : 0));
	default: return 0;
	}
}

static void secondOut(uint16_t port, uint8_t data) {
	switch (port & 0xFF) {
	case 0x08:
		board.player = data >> 2 & 1;
		break;
	case 0x0C:
		guardTo(secondTicks());
		taitoGuardWrite(data);
		break;
	case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17:
		board.asked = 0;
		break;
	case 0x18: case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F:
		board.answered = 1;
		break;
	case 0x20:
		tonesTo(secondTicks());
		tonesWrite(data);
		break;
	default:
		break;
	}
}

static void secondAcknowledge(void) {
	board.second.irq = 0;
}

// --- The picture ---

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	uint32_t colors[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		uint8_t const low = board.colors[i], high = board.colors[COLORS + i];
		colors[i] = (low >> 4) * 0x110000u | (low & 15u) * 0x1100 | (high & 15u) * 0x11;
	}
	const uint8_t* from = board.pages[(board.control & 8) >> 2 | (board.control & 2) >> 1] + TOP * WIDTH;
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		arcPicture[i] = colors[from[i]];
	}
	for (int n = SPRITES - 4; n >= 0; n -= 4) {  // the first in the list is in front
		const uint8_t* const s = board.sprites + n;
		const uint32_t* const paints = colors + 0x200 + (s[2] & 15) * 16;
		for (int j = 0; j < 64; j++) {
			int const y = 200 - s[0] + j;
			if (y < TOP || y >= TOP + HEIGHT) {
				continue;
			}
			uint32_t* const to = arcPicture + (y - TOP) * WIDTH;
			for (int half = 0; half < 2; half++) {
				unsigned const at = (s[1] << 4 | (j >> 3) << 1 | half) & 0x3FF;
				const uint8_t* const dots = hw.dots + ((board.lists[at] | (board.lists[0x400 + at] & 15) << 8) * 8 + (j & 7)) * 8;
				for (int i = 0; i < 8; i++) {
					int const x = s[3] + half * 8 + i;
					if (dots[i] && x < WIDTH) {
						to[x] = paints[dots[i]];
					}
				}
			}
		}
	}
}

// --- The board ---

static void clocksSet(void) {
	arcClockSet(&board.clock, CPU_HERTZ, BASE_HERTZ);
	arcClockSet(&board.secondClock, CPU_HERTZ, BASE_HERTZ);
	arcClockSet(&board.guardClock, GUARD_HERTZ, BASE_HERTZ);
}

static void stateLoaded(void) {
	uint64_t const rests[3] = { board.clock.rest, board.secondClock.rest, board.guardClock.rest };
	clocksSet();
	board.clock.rest = rests[0] % BASE_HERTZ, board.secondClock.rest = rests[1] % BASE_HERTZ, board.guardClock.rest = rests[2] % BASE_HERTZ;
	arcZ80Loaded(&board.cpu);
	arcZ80Loaded(&board.second);
	tonesLoaded();
	taitoGuardLoaded();
	board.asked &= 1, board.answered &= 1, board.player &= 1, board.blinks &= 0x20, board.late &= 1;
	bankSet();
	rowSet();
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "PORT00", "PORT04", "DSW1", "DSW2", "P1X", "P2X", "P1Y", "P2Y" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const second = arcMemory("sub"), *const sound = arcMemory("audiocpu");
	const struct ArcMemory *const guard = arcMemory("bmcu:mcu"), *const characters = arcMemory("gfx");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x10000 + BANKS * BANK || !second || second->size < 0x4000 || !sound || sound->size < 0x10000
			|| !guard || guard->size < 0x800 || !characters || characters->size != CHARACTERS * 32) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.program = program->data;
	hw.dots = malloc(CHARACTERS * 64);
	if (!hw.dots) {
		snprintf(problem, size, "Out of memory");
		return false;
	}
	for (size_t i = 0; i < CHARACTERS * 64; i++) {
		unsigned dot = 0;
		for (unsigned p = 0; p < 4; p++) {
			dot = dot << 1 | (characters->data[p * CHARACTERS * 8 + (i >> 3)] >> (~i & 7) & 1);
		}
		hw.dots[i] = (uint8_t) dot;
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut, bus.acknowledge = acknowledge;
	arcZ80Map(&bus, 0x0000, 0xBFFF, program->data, NULL);
	arcZ80Map(&bus, 0xC000, 0xCFFF, board.ram, board.ram);
	arcZ80Map(&bus, 0xE000, 0xE7FF, NULL, board.colors);
	arcZ80Map(&bus, 0xE800, 0xEFFF, NULL, board.lists);
	memset(&secondBus, 0, sizeof(secondBus));
	secondBus.readOther = nothingRead, secondBus.writeOther = nothingWrite, secondBus.in = secondIn, secondBus.out = secondOut;
	secondBus.acknowledge = secondAcknowledge;
	arcZ80Map(&secondBus, 0x0000, 0x3FFF, second->data, NULL);
	arcZ80Map(&secondBus, 0x4000, 0x47FF, board.secondRam, board.secondRam);
	arcZ80Map(&secondBus, 0x8000, 0x83FF, board.shared, board.shared);
	wiring = (struct TaitoGuardWiring) { .program = guard->data };
	taitoGuardWire(&board.guard, &wiring);
	tonesWire(&board.sound, &tones, sound->data, BASE_HERTZ);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = TONES_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { board.ram, sizeof(board.ram), 0xC000 };
	arcWatched[1] = (struct ArcWork) { board.shared, sizeof(board.shared), 0xD800 };
	arcWatched[2] = (struct ArcWork) { board.colors, sizeof(board.colors), 0xE000 };
	arcWatched[3] = (struct ArcWork) { board.lists, sizeof(board.lists), 0xE800 };
	arcWatched[4] = (struct ArcWork) { board.sprites, sizeof(board.sprites), 0xF840 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void unload(void) {
	free(hw.dots);
	memset(&hw, 0, sizeof(hw));
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu);
	arcZ80Power(&board.second);
	tonesPower();
	taitoGuardPower();
	bankSet();
	rowSet();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	board.cpu.irq |= !board.late, board.second.irq |= !board.late;
	board.late = 0;
	board.cpu.vector = board.second.vector = 0xFF;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	secondTo(TICKS_FRAME);
	guardTo(TICKS_FRAME);
	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, tonesFrame(TICKS_FRAME, sums));
	show();
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.second, arcClockFrame(&board.secondClock, TICKS_FRAME));
	board.guard.cpu.clock -= arcClockFrame(&board.guardClock, TICKS_FRAME);
}

static void mode(void) {
}

const struct ArcBoard bigevglfBoard = { "Taito's golf board of 1986", load, unload, power, frame, mode };
