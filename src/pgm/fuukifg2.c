/* Copyright (c) Luca Elia, Paul Priest
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's fuuki/fuukifg2.cpp (BSD-3-Clause). */

// Fuuki's FG-2: a 68000, the picture chips FI-002K and FI-003K (fuukivideo.c), and a Z80 with a YM2203, a YM3812 and an MSM6295. The 68000 sends the Z80
// commands and hears nothing back.

#include "fuukifg2.h"
#include "fuukivideo.h"
#include "../oki6295.h"
#include "../ym2203.h"
#include "../ym3812.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 16000000, Z80_HERTZ = 6000000, FM_HERTZ = 3580000, OKI_HERTZ = 1000000, BASE = FUUKI_BASE, MIX_RATE = 48000, SAMPLES = MIX_RATE / FUUKI_FRAMES,
	RAM = 0x10000, SOUND_RAM = 0x2000, SOUND_BANK = 0x8000, SOUND_BANKS = 3, OKI_BANK = 0x40000,
};

static struct {
	struct Arc68k cpu;
	struct ArcZ80 z80;
	struct ArcClock clock, z80Clock, fmClock, okiClock;
	struct Ym2203 opn;
	struct Ym3812 opl;
	struct Oki6295 oki;
	struct FuukiVideo video;
	uint16_t ram[RAM / 2];
	uint8_t soundRam[SOUND_RAM];
	uint8_t command, bank;
	uint8_t late;
	uint8_t spare[5];
} board;
static struct {
	const uint8_t* sound;
	const uint32_t *system, *players, *dips;
	struct Oki6295Rom samples;
	struct FuukiWiring wiring;
} hw;
static struct Arc68kBus bus;
static struct ArcZ80Bus soundBus;
static struct ArcStream fm, tones, notes, voices;

static uint64_t now(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static uint64_t z80Now(void) {
	return arcTicks(&board.z80Clock, arcZ80Now());
}

static void asks(void) {
	arc68kIrq(&board.cpu, (int) fuukiLevel(&board.video));
}

static void acknowledge(int level) {
	board.video.asked &= (uint8_t) ~(1u << level);
	asks();
}

// --- Sound ---

static void opnTo(uint64_t ticks) {
	ym2203To(&board.opn, arcCycles(&board.fmClock, ticks), &fm, &tones);
}

static void oplTo(uint64_t ticks) {
	ym3812To(&board.opl, arcCycles(&board.fmClock, ticks), &notes);
}

static void okiTo(uint64_t ticks) {
	oki6295To(&board.oki, &hw.samples, arcCycles(&board.okiClock, ticks), &voices);
}

// What the YM3812's timers ask for, and when they next may
static void oplPins(void) {
	int64_t next = ym3812Next(&board.opl);
	board.z80.irq = ym3812Irq(&board.opl);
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
	arcZ80Map(&soundBus, 0x8000, 0xFFFF, hw.sound + SOUND_BANK * (1u + board.bank), NULL);
}

static uint8_t soundIn(uint16_t port) {
	switch (port & 0xFF) {
	case 0x11: return board.command;
	case 0x50: case 0x51:
		oplTo(z80Now());
		return ym3812Read(&board.opl, port & 1);
	case 0x60:
		okiTo(z80Now());
		return oki6295Read(&board.oki);
	default: return 0;
	}
}

static void soundOut(uint16_t port, uint8_t data) {
	switch (port & 0xFF) {
	case 0x00:
		if (data < SOUND_BANKS) {
			board.bank = data;
			banksMap();
		}
		break;
	case 0x20:
		okiTo(z80Now());
		board.oki.bank = (data >> 1 & 3u) * OKI_BANK;
		break;
	case 0x40: case 0x41:
		opnTo(z80Now());
		ym2203Write(&board.opn, port & 1, data, arcCycles(&board.fmClock, z80Now()));
		break;
	case 0x50: case 0x51:
		oplTo(z80Now());
		ym3812Write(&board.opl, port & 1, data);
		oplPins();
		break;
	case 0x61:
		okiTo(z80Now());
		oki6295Write(&board.oki, &hw.samples, data);
		break;
	default: break;
	}
}

static uint8_t soundRead(uint16_t address) {
	(void) address;
	return 0;
}

static void soundWrite(uint16_t address, uint8_t data) {
	(void) address, (void) data;
}

static void z80To(uint64_t ticks) {
	arcZ80Run(&board.z80, &soundBus, arcCycles(&board.z80Clock, ticks));
}

// --- The 68000's bus, where it isn't memory ---

static uint16_t read(uint32_t address, uint16_t mask) {
	(void) mask;
	switch (address & ~1u) {
	case 0x800000: return (uint16_t) *hw.system;
	case 0x810000: return (uint16_t) *hw.players;
	case 0x880000: return (uint16_t) *hw.dips;
	default: return address >= 0x8C0000 && address < 0x8F0000 ? fuukiRead(&board.video, address - 0x8C0000) : 0;
	}
}

static void write(uint32_t address, uint16_t data, uint16_t mask) {
	if (address >= 0x8C0000 && address < 0x8F0000) {
		if (fuukiWrite(&board.video, &hw.wiring, address - 0x8C0000, data, mask, now())) {
			arc68kStop();
		}
	} else if ((address & ~1u) == 0x8A0000 && mask & 0xFF) {
		z80To(now());
		board.command = (uint8_t) data;
		board.z80.nmi = 1;
	}
}

// --- Loading ---

static void clocksSet(void) {
	arcClockRate(&board.clock, (uint64_t) HERTZ * arcCpuPercent / 100, BASE);
	arcClockRate(&board.z80Clock, Z80_HERTZ, BASE);
	arcClockRate(&board.fmClock, FM_HERTZ, BASE);
	arcClockRate(&board.okiClock, OKI_HERTZ, (uint64_t) BASE * oki6295Clocks(true));
}

static void stateLoaded(void) {
	clocksSet();
	board.bank = board.bank < SOUND_BANKS ? board.bank : 0;
	board.late &= 1;
	banksMap();
	arc68kLoaded(&board.cpu);
	arcZ80Loaded(&board.z80);
	ym2203Loaded(&board.opn);
	ym3812Loaded(&board.opl);
	oki6295Loaded(&board.oki);
	fuukiLoaded(&board.video);
	arcStreamLoaded(&fm);
	arcStreamLoaded(&tones);
	arcStreamLoaded(&notes);
	arcStreamLoaded(&voices);
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const samples = arcMemory("oki");
	memset(&hw, 0, sizeof(hw));
	hw.wiring = (struct FuukiWiring) { .turnedRight = 0x2A7, .textRight = 0x10, .narrow = true };
	if (!program || program->size < 0x100000 || !sound || sound->size < (1 + SOUND_BANKS) * SOUND_BANK || !samples || !samples->size ||
			samples->size & (samples->size - 1) || !fuukiLoad(&hw.wiring)) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.sound = sound->data;
	hw.samples = (struct Oki6295Rom) { samples->data, (uint32_t) samples->size, 0 };
	hw.system = arcPort("SYSTEM"), hw.players = arcPort("P1_P2"), hw.dips = arcPort("DSW");

	memset(&bus, 0, sizeof(bus));
	bus.readOther = read, bus.writeOther = write, bus.acknowledge = acknowledge;
	arcWordsToHost(program->data, program->size);
	arc68kMap(&bus, 0x000000, 0x0FFFFF, program->data, NULL);
	arc68kMap(&bus, 0x400000, 0x40FFFF, board.ram, board.ram);
	arc68kMap(&bus, 0x500000, 0x507FFF, board.video.map, board.video.map);
	arc68kMap(&bus, 0x600000, 0x601FFF, board.video.sprites, board.video.sprites);
	arc68kMap(&bus, 0x608000, 0x609FFF, board.video.sprites, board.video.sprites);
	arc68kMap(&bus, 0x700000, 0x703FFF, board.video.colors, board.video.colors);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.event = event;
	arcZ80Map(&soundBus, 0x0000, 0x5FFF, hw.sound, NULL);
	arcZ80Map(&soundBus, 0x6000, 0x7FFF, board.soundRam, board.soundRam);

	arcOutput.width = FUUKI_WIDTH, arcOutput.height = FUUKI_HEIGHT;
	arcOutput.frameRate = FUUKI_FRAMES;
	arcOutput.soundRate = MIX_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), 0x400000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.video.map, sizeof(board.video.map), 0x500000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.video.sprites, sizeof(board.video.sprites), 0x600000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.video.colors, sizeof(board.video.colors), 0x700000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&fm);
	arcStreamPart(&tones);
	arcStreamPart(&notes);
	arcStreamPart(&voices);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	banksMap();
	arc68kPower(&board.cpu, &bus);
	arcZ80Power(&board.z80);
	ym2203Power(&board.opn);
	ym3812Power(&board.opl);
	oki6295Power(&board.oki, true);
	fuukiPower(&board.video, &hw.wiring);
	arcStreamSet(&fm, (double) FM_HERTZ / YM2203_FM, MIX_RATE, 0.15);
	arcStreamSet(&tones, (double) FM_HERTZ / YM2203_PSG, MIX_RATE, 0.15);
	arcStreamSet(&notes, (double) FM_HERTZ / YM3812_SAMPLE, MIX_RATE, 0.30);
	arcStreamSet(&voices, (double) OKI_HERTZ / oki6295Clocks(true), MIX_RATE, 0.85 * 16);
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
		arc68kRun(&board.cpu, &bus, cycles);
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
	fuukiShow(&board.video, &hw.wiring, board.video.sprites, 0x3210);
	opnTo(FUUKI_TICKS);
	oplTo(FUUKI_TICKS);
	okiTo(FUUKI_TICKS);
	oplPins();
	memset(sums, 0, sizeof(sums));
	arcStreamMix(&fm, sums, SAMPLES);
	arcStreamMix(&tones, sums, SAMPLES);
	arcStreamMix(&notes, sums, SAMPLES);
	arcStreamMix(&voices, sums, SAMPLES);
	arcSoundFinish(sums, SAMPLES);
	int64_t const fmCycles = arcClockFrame(&board.fmClock, FUUKI_TICKS);
	ym2203Frame(&board.opn, fmCycles);
	ym3812Frame(&board.opl, fmCycles);
	oki6295Frame(&board.oki, arcClockFrame(&board.okiClock, FUUKI_TICKS));
	arcZ80Frame(&board.z80, arcClockFrame(&board.z80Clock, FUUKI_TICKS));
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, FUUKI_TICKS));
}

static void mode(void) {
}

const struct ArcBoard fuukiFg2Board = { "Fuuki's FG-2", load, unload, power, frame, mode };
