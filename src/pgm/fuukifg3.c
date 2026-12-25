/* Copyright (c) Paul Priest, David Haywood, Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's fuuki/fuukifg3.cpp (BSD-3-Clause). */

// Fuuki's FG-3: a 68EC020, the FG-2's picture chips (fuukivideo.c) with banks for the sprites' tiles, which it shows two frames late, and a Z80 with a
// YMF278B. The two processors talk through 16 bytes that both see.

#include "fuukifg3.h"
#include "fuukivideo.h"
#include "../ymf278b.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 20000000, Z80_HERTZ = 6000000, FM_HERTZ = 33868800, BASE = FUUKI_BASE, MIX_RATE = 48000, SAMPLES = MIX_RATE / FUUKI_FRAMES,
	RAM = 0x20000, MORE = 0x10000, SOUND_RAM = 0x1000, SHARED = 16, SHARED_AT = 0x7FF0, SOUND_BANK = 0x8000, SOUND_BANKS = 16, LATE = 2,
};

static struct {
	struct Arc68020 cpu;
	struct ArcZ80 z80;
	struct ArcClock clock, z80Clock, fmClock;
	struct Ymf278b opl;
	struct FuukiVideo video;
	uint16_t sprites[LATE][FUUKI_SPRITES];  // of the two frames before
	uint16_t banks[LATE + 1];               // of the sprites' tiles: now, and in those two frames
	uint16_t ram[RAM / 2], more[MORE / 2];
	uint8_t soundRam[SOUND_RAM], shared[SHARED];
	uint8_t bank;
	uint8_t late;
	uint8_t spare[8];
} board;
static struct {
	const uint8_t* sound;
	const uint32_t* ports[4];               // the system's, the players' and two sets of switches
	struct Ymf278bRom samples;
	struct FuukiWiring wiring;
} hw;
static struct Arc68020Bus bus;
static struct ArcZ80Bus soundBus;
static struct ArcStream notes;

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68020Now());
}

static uint64_t z80Now(void) {
	return arcTicks(&board.z80Clock, arcZ80Now());
}

static void asks(void) {
	board.cpu.irq = (int) fuukiLevel(&board.video);
}

static void acknowledge(int level) {
	board.video.asked &= (uint8_t) ~(1u << level);
	asks();
}

// --- Sound ---

static void oplTo(uint64_t ticks) {
	ymf278bTo(&board.opl, &hw.samples, arcCycles(&board.fmClock, ticks), &notes, true);
}

// What the YMF278B's timers ask for, and when they next may
static void oplPins(void) {
	int64_t next = ymf278bNext(&board.opl);
	board.z80.irq = ymf278bIrq(&board.opl);
	if (next != INT64_MAX) {
		uint64_t const ticks = arcTicks(&board.fmClock, next);
		next = arcCycles(&board.z80Clock, ticks);
		next += arcTicks(&board.z80Clock, next) < ticks;
	}
	board.z80.event = next;
}

static void event(int64_t at) {
	oplTo(z80Now());
	oplPins();
	board.z80.event = board.z80.event <= at ? at + 1 : board.z80.event;
}

static void banksMap(void) {
	arcZ80Map(&soundBus, 0x8000, 0xFFFF, hw.sound + (size_t) board.bank * SOUND_BANK, NULL);
}

static uint8_t soundIn(uint16_t port) {
	port &= 0xFF;
	if (port < 0x40 || port > 0x45) {
		return 0;
	}
	oplTo(z80Now());
	uint8_t const data = ymf278bRead(&board.opl, &hw.samples, port & 7, arcCycles(&board.fmClock, z80Now()));
	oplPins();
	return data;
}

static void soundOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	if (!port) {
		board.bank = data & (SOUND_BANKS - 1);
		banksMap();
	} else if (port >= 0x40 && port <= 0x45) {
		oplTo(z80Now());
		ymf278bWrite(&board.opl, &hw.samples, port & 7, data, arcCycles(&board.fmClock, z80Now()));
		oplPins();
	}
}

static uint8_t soundRead(uint16_t address) {
	return address >= SHARED_AT && address < SHARED_AT + SHARED ? board.shared[address - SHARED_AT] : 0;
}

static void soundWrite(uint16_t address, uint8_t data) {
	if (address >= SHARED_AT && address < SHARED_AT + SHARED) {
		board.shared[address - SHARED_AT] = data;
	}
}

static void z80To(uint64_t ticks) {
	arcZ80Run(&board.z80, &soundBus, arcCycles(&board.z80Clock, ticks));
}

// --- The 68EC020's bus, where it isn't memory ---

static uint32_t read(uint32_t at, uint32_t mask) {
	at &= 0xFFFFFC;
	if (at == 0x800000 || at == 0x810000 || at == 0x880000 || at == 0x890000) {  // (the same in both halves)
		uint32_t const port = *hw.ports[(at >> 18 & 2) | (at >> 16 & 1)] & 0xFFFF;
		return port << 16 | port;
	} else if (at >= 0x8C0000 && at < 0x8F0000) {
		return (uint32_t) fuukiRead(&board.video, at - 0x8C0000) << 16 | fuukiRead(&board.video, at - 0x8C0000 + 2);
	} else if (at >= 0x903FE0 && at < 0x904000) {
		unsigned const n = at >> 1 & (SHARED - 2);
		z80To(now());
		return (uint32_t) board.shared[n] << 16 | board.shared[n + 1];
	}
	(void) mask;
	return 0;
}

static void write(uint32_t at, uint32_t data, uint32_t mask) {
	at &= 0xFFFFFC;
	if (at >= 0x8C0000 && at < 0x8F0000) {
		bool const high = mask >> 16 && fuukiWrite(&board.video, &hw.wiring, at - 0x8C0000, (uint16_t) (data >> 16), (uint16_t) (mask >> 16), now());
		bool const low = mask & 0xFFFF && fuukiWrite(&board.video, &hw.wiring, at - 0x8C0000 + 2, (uint16_t) data, (uint16_t) mask, now());
		if (high || low) {
			arc68020Stop();
		}
	} else if (at >= 0x903FE0 && at < 0x904000) {
		unsigned const n = at >> 1 & (SHARED - 2);
		z80To(now());
		board.shared[n] = mask & 0xFF0000 ? (uint8_t) (data >> 16) : board.shared[n];
		board.shared[n + 1] = mask & 0xFF ? (uint8_t) data : board.shared[n + 1];
	} else if (at == 0xA00000) {
		board.banks[0] = (uint16_t) ((board.banks[0] & ~(mask >> 16)) | (data & mask) >> 16);
	}
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) HERTZ * arcCpuPercent / 100, BASE);
	arcClockRate(&board.z80Clock, Z80_HERTZ, BASE);
	arcClockRate(&board.fmClock, FM_HERTZ, BASE);
}

static void stateLoaded(void) {
	clocksSet();
	board.bank &= SOUND_BANKS - 1;
	board.late &= 1;
	banksMap();
	arc68020Loaded(&board.cpu);
	arcZ80Loaded(&board.z80);
	ymf278bLoaded(&board.opl);
	fuukiLoaded(&board.video);
	arcStreamLoaded(&notes);
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("soundcpu"), *const samples = arcMemory("ymf");
	memset(&hw, 0, sizeof(hw));
	hw.wiring = (struct FuukiWiring) { .turnedRight = 0x2C7, .deep = true };
	if (!program || program->size < 0x200000 || !sound || sound->size < SOUND_BANKS * SOUND_BANK || !samples || !samples->size || !fuukiLoad(&hw.wiring)) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.sound = sound->data;
	hw.samples = (struct Ymf278bRom) { samples->data, (uint32_t) samples->size, NULL };
	hw.ports[0] = arcPort("SYSTEM"), hw.ports[1] = arcPort("INPUTS"), hw.ports[2] = arcPort("DSW1"), hw.ports[3] = arcPort("DSW2");

	memset(&bus, 0, sizeof(bus));
	bus.readOther = read, bus.writeOther = write, bus.acknowledge = acknowledge;
	arcWordsToHost(program->data, program->size);
	arc68020Map(&bus, 0x000000, 0x1FFFFF, program->data, NULL);
	arc68020Map(&bus, 0x400000, 0x41FFFF, board.ram, board.ram);
	arc68020Map(&bus, 0x500000, 0x507FFF, board.video.map, board.video.map);
	arc68020Map(&bus, 0x508000, 0x517FFF, board.more, board.more);
	arc68020Map(&bus, 0x600000, 0x601FFF, board.video.sprites, board.video.sprites);
	arc68020Map(&bus, 0x700000, 0x703FFF, board.video.colors, board.video.colors);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.event = event;
	arcZ80Map(&soundBus, 0x0000, 0x5FFF, hw.sound, NULL);
	arcZ80Map(&soundBus, 0x6000, 0x6FFF, board.soundRam, board.soundRam);

	arcOutput.width = FUUKI_WIDTH, arcOutput.height = FUUKI_HEIGHT;
	arcOutput.frameRate = FUUKI_FRAMES;
	arcOutput.soundRate = MIX_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), 0x400000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.video.map, sizeof(board.video.map), 0x500000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.video.sprites, sizeof(board.video.sprites), 0x600000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.video.colors, sizeof(board.video.colors), 0x700000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&notes);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	banksMap();
	arc68020Power(&board.cpu, &bus);
	arcZ80Power(&board.z80);
	ymf278bPower(&board.opl);
	fuukiPower(&board.video, &hw.wiring);
	arcStreamSet(&notes, (double) FM_HERTZ / YMF278B_SAMPLE, MIX_RATE, 0.50);
	oplPins();
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * SAMPLES];
	bool within = false;
	clocksSet();
	board.video.asked |= (uint8_t) (!board.late << FUUKI_BLANK_LEVEL);
	board.late = 0;
	asks();
	for (int32_t at = 0; at < FUUKI_TICKS;) {
		int32_t next = within ? FUUKI_TICKS : FUUKI_WITHIN;
		next = board.video.line < next ? board.video.line : next;
		int64_t const cycles = arcCycles(&board.clock, (uint64_t) next);
		arc68020Run(&board.cpu, &bus, cycles);
		if (board.cpu.clock < cycles) {  // (the program moved the line's interrupt)
			continue;
		}
		at = next;
		z80To((uint64_t) at);
		if (!within && at == FUUKI_WITHIN) {
			board.video.asked |= 1u << FUUKI_WITHIN_LEVEL;
			within = true;
		}
		if (at >= board.video.line) {
			fuukiLine(&board.video, &hw.wiring);
		}
		asks();
	}
	fuukiShow(&board.video, &hw.wiring, board.sprites[LATE - 1], board.banks[LATE]);
	memcpy(board.sprites[1], board.sprites[0], sizeof(board.sprites[0]));
	memcpy(board.sprites[0], board.video.sprites, sizeof(board.sprites[0]));
	board.banks[2] = board.banks[1], board.banks[1] = board.banks[0];
	oplTo(FUUKI_TICKS);
	oplPins();
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&notes, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);
	ymf278bFrame(&board.opl, arcClockFrame(&board.fmClock, FUUKI_TICKS));
	arcZ80Frame(&board.z80, arcClockFrame(&board.z80Clock, FUUKI_TICKS));
	arc68020Frame(&board.cpu, arcClockFrame(&board.clock, FUUKI_TICKS));
}

static void mode(void) {
}

const struct ArcBoard fuukiFg3Board = { "Fuuki's FG-3", load, unload, power, frame, mode };
