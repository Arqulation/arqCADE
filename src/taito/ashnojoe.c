/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/ashnojoe.cpp (BSD-3-Clause). */

// Wave's board of 1990 for Taito: a 68000, and a picture made of six maps one over the other and nothing else. The rearmost has two pages,
// of which one is seen. A Z80 has the sound: a YM2203, and an MSM5205 whose every byte it is asked for by an NMI.

#include "ashnojoe.h"
#include "../msm5205.h"
#include "../tiles.h"
#include "../ym2203.h"

#include <stdio.h>
#include <string.h>

enum {
	BASE_HERTZ = 24000000, TICKS_FRAME = BASE_HERTZ / 60,  // (its authors' guess)
	CPU_HERTZ = 8000000, SOUND_HERTZ = 4000000, SOUND_RATE = SOUND_HERTZ / YM2203_PSG,
	VOICE_HERTZ = 384000, VOICE_RATE = VOICE_HERTZ / 48, VOICE = SOUND_HERTZ / VOICE_RATE,  // the sound Z80's cycles from one nibble to the next
	VOICE_FIRST = VOICE + SOUND_HERTZ / VOICE_HERTZ * 6,
	WIDTH = 288, HEIGHT = 208, LEFT = 112, TOP = 24,       // of the 512 by 512 dots that the maps are laid out in
	BANK = 0x8000, BANKS = 16, COLORS = 0x800,
};
// The maps, from the rear on. Those of 16 by 16 dots have two words to a tile.
enum Map { REAR, REAR_2, LOW, MID_LOW, MID_HIGH, HIGH, FRONT, MAPS };
enum { MAP_WORDS = 0x1000 };
enum Port { P1, P2, SWITCHES, PORTS };

static struct {
	struct Arc68k cpu;
	struct ArcZ80 sound;
	struct ArcClock clock, soundClock;
	struct Ym2203 opn;
	struct Msm5205 msm;
	int64_t voiceNext;                 // when the MSM5205 takes its next nibble
	uint16_t ram[0x2000];              // 04C000
	uint8_t soundRam[0x2000];
	uint16_t map[MAPS][MAP_WORDS];
	uint16_t colors[COLORS];
	uint16_t across[MAPS], down[MAPS];
	uint16_t control;
	uint8_t asks, late;
	uint8_t toSound, full;             // the latch, and whether it is still to be read
	uint8_t voice, second;             // the byte for the MSM5205, and which of its nibbles is next
	uint8_t silent, bank, pins;        // the MSM5205 is held in reset; the ROM's part; and what the YM2203's port A last put out
	uint8_t spare[5];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* soundProgram;
	struct ArcTiles tiles[MAPS];       // (the rear's second page and the higher middle map have those of the one before)
	uint16_t pens[2][0x100][16];       // each color's dots: all of them, and all but the last number's
} hw;
static struct Arc68kBus bus;
static struct ArcZ80Bus soundBus;
static struct ArcStream fm, psg, spoken;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

// --- The 68000's bus ---

static void interrupts(void) {
	arc68kIrq(&board.cpu, board.asks);
}

static void acknowledge(int level) {
	(void) level;
	board.asks = 0;
	interrupts();
}

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	switch (address & ~1u) {
	case 0x04A000: return (uint16_t) *hw.port[P1];
	case 0x04A002: return (uint16_t) *hw.port[P2];
	case 0x04A004: return (uint16_t) *hw.port[SWITCHES];
	case 0x04A00A:  // (The program keeps what it has for the sound for later while this is set. MAME, which wonders what it is, leaves it at 0.)
		soundTo(nowTicks());
		return board.full && !arcMameLike;
	default: return 0;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	static const uint8_t scrolled[5] = { HIGH, MID_HIGH, MID_LOW, LOW, REAR };
	uint32_t const at = address & ~1u;
	if (at == 0x04A006) {
		board.control = (uint16_t) ((board.control & ~mask) | (data & mask));
	} else if (at == 0x04A008 && mask & 0xFF) {
		soundTo(nowTicks());
		board.toSound = (uint8_t) data, board.full = 1;
	} else if (at >= 0x04A010 && at < 0x04A01A) {
		board.across[scrolled[(at - 0x04A010) / 2]] = data;
	} else if (at >= 0x04A020 && at < 0x04A02A) {
		board.down[scrolled[(at - 0x04A020) / 2]] = data;
	}
}

// --- The sound ---

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

static void bankSet(void) {
	arcZ80Map(&soundBus, 0x8000, 0xFFFF, hw.soundProgram + 0x10000 + (size_t) board.bank * BANK, NULL);
}

static void chipTo(int64_t clock) {
	ym2203To(&board.opn, clock, &fm, &psg);
}

static void chipPins(void) {
	int64_t const timer = ym2203Next(&board.opn);
	board.sound.irq = ym2203Irq(&board.opn);
	board.sound.event = timer < board.voiceNext ? timer : board.voiceNext;
}

static uint8_t soundIn(uint16_t port) {
	switch (port & 0xFF) {
	case 0: case 1: {
		chipTo(arcZ80Now());
		uint8_t const data = ym2203Read(&board.opn, port & 1, arcZ80Now());
		chipPins();
		return data;
	}
	case 4:
		board.full = 0;
		return board.toSound;
	case 6: return board.full;
	default: return 0;
	}
}

static void soundOut(uint16_t port, uint8_t data) {
	switch (port & 0xFF) {
	case 0: case 1: {
		const uint8_t* const regs = board.opn.psg.regs;
		chipTo(arcZ80Now());
		ym2203Write(&board.opn, port & 1, data, arcZ80Now());
		chipPins();
		uint8_t const pins = regs[7] & 0x40 ? regs[14] : 0xFF, bank = (regs[7] & 0x80 ? regs[15] : 0xFF) & (BANKS - 1);
		if (pins != board.pins) {
			board.pins = pins;
			board.silent = pins == 0xFF ? board.silent : !(pins & 1);  // (the port reads so while it is an input, which says nothing)
		}
		if (bank != board.bank) {
			board.bank = bank;
			bankSet();
		}
		break;
	}
	case 2:
		board.voice = data;
		break;
	default:
		break;
	}
}

static void soundEvent(int64_t now) {
	if (now >= board.voiceNext) {
		int32_t level = 0;
		if (board.silent) {
			msm5205Reset(&board.msm);
		} else {
			level = msm5205Next(&board.msm, board.second ? board.voice & 15 : board.voice >> 4);
		}
		arcStreamAdd(&spoken, level, level);
		board.sound.nmi |= board.second;   // (for the next byte)
		board.second ^= 1;
		board.voiceNext += VOICE;
	}
	chipTo(now);
	chipPins();
}

// --- The picture ---

static enum Map drawn;

static struct ArcCell smallCell(unsigned column, unsigned row) {
	static const uint8_t first[MAPS] = { [LOW] = 0x60, [HIGH] = 0x10, [FRONT] = 0 };
	unsigned const tile = board.map[drawn][row * 64 + column];
	return (struct ArcCell) { tile & 0xFFF, hw.pens[1][first[drawn] + (tile >> 12)], false, false };
}

static struct ArcCell largeCell(unsigned column, unsigned row) {
	static const uint8_t first[MAPS] = { [REAR] = 0x70, [REAR_2] = 0x70, [MID_LOW] = 0x40, [MID_HIGH] = 0x20 };
	const uint16_t* const t = board.map[drawn] + (row * 32 + column) * 2;
	bool const rear = drawn <= REAR_2;
	return (struct ArcCell) { t[0] & (rear ? 0x1FFF : 0x7FFF), hw.pens[!rear][first[drawn] + (t[1] >> 8 & 31)], false, false };
}

static uint32_t five(unsigned x) {
	return (x & 31) << 3 | (x >> 2 & 7);
}

static void show(void) {
	static uint16_t dots[WIDTH * HEIGHT];
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	uint32_t colors[COLORS];
	bool const turned = board.control & 1;
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = board.colors[i];
		colors[i] = five(c >> 10) << 16 | five(c >> 5) << 8 | five(c);
	}
	arcCanvasStart(&canvas, 0);
	for (unsigned m = REAR; m < MAPS; m++) {
		if (m == REAR_2) {
			continue;
		}
		bool const large = m == REAR || m == MID_LOW || m == MID_HIGH;
		drawn = m == REAR && board.control & 2 ? REAR_2 : (enum Map) m;
		arcMap(&canvas, &hw.tiles[drawn], large ? 32 : 64, m == FRONT || large ? 32 : 64, board.across[m] + LEFT, board.down[m] + TOP, turned, turned,
			large ? largeCell : smallCell);
	}
	arcCanvasShow(&canvas, 0, 0, colors);
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.soundClock.hertz = SOUND_HERTZ;
	board.clock.base = board.soundClock.base = BASE_HERTZ;
}

static void stateLoaded(void) {
	arc68kLoaded(&board.cpu);
	arcZ80Loaded(&board.sound);
	board.clock.rest %= BASE_HERTZ, board.soundClock.rest %= BASE_HERTZ;
	clocksSet();
	ym2203Loaded(&board.opn);
	msm5205Loaded(&board.msm);
	arcStreamLoaded(&fm);
	arcStreamLoaded(&psg);
	arcStreamLoaded(&spoken);
	board.voiceNext = board.voiceNext < 0 || board.voiceNext > VOICE_FIRST ? 0 : board.voiceNext;
	board.asks &= 1, board.late &= 1, board.full &= 1, board.second &= 1, board.silent &= 1, board.bank &= BANKS - 1;
	bankSet();
}

static void unload(void) {
	static const enum Map owners[] = { REAR, LOW, MID_LOW, HIGH, FRONT };
	for (unsigned i = 0; i < sizeof(owners) / sizeof(owners[0]); i++) {
		arcTilesFree(&hw.tiles[owners[i]]);
	}
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "DSW" };
	static const struct ArcLayout small = { 8, 8, 4, 4096, 256, { 0, 1, 2, 3 }, { 0, 4, 8, 12, 16, 20, 24, 28 }, { 0, 32, 64, 96, 128, 160, 192, 224 } };
	struct ArcLayout large = { .width = 16, .height = 16, .planes = 4, .step = 1024, .plane = { 0, 1, 2, 3 } };
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const sound = arcMemory("audiocpu"), *const gfx1 = arcMemory("gfx1"), *const gfx2 = arcMemory("gfx2"), *const gfx3 = arcMemory("gfx3");
	const struct ArcMemory *const gfx4 = arcMemory("gfx4"), *const gfx5 = arcMemory("gfx5");
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < 16; i++) {
		large.x[i] = i * 4, large.y[i] = i * 64;
	}
	bool good = program && program->size >= 0xC0000 && sound && sound->size >= 0x10000 + BANKS * BANK && gfx1 && gfx1->size >= 0x20000 && gfx2 && gfx2->size >= 0x20000
		&& gfx3 && gfx3->size >= 0x20000 && gfx4 && gfx4->size >= 0x100000 && gfx5 && gfx5->size >= 0x300000;
	if (good) {
		large.count = (uint32_t) gfx4->size / 128;
		good = arcTilesLoad(&hw.tiles[REAR], gfx4, &large) && arcTilesLoad(&hw.tiles[LOW], gfx2, &small) && arcTilesLoad(&hw.tiles[HIGH], gfx1, &small)
			&& arcTilesLoad(&hw.tiles[FRONT], gfx3, &small);
		large.count = (uint32_t) gfx5->size / 128;
		good = good && arcTilesLoad(&hw.tiles[MID_LOW], gfx5, &large);
	}
	if (!good) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	hw.tiles[REAR_2] = hw.tiles[REAR], hw.tiles[MID_HIGH] = hw.tiles[MID_LOW];
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < 0x1000; i++) {
		hw.pens[0][i >> 4][i & 15] = (uint16_t) (i & (COLORS - 1));
		hw.pens[1][i >> 4][i & 15] = (i & 15) == 15 ? ARC_CLEAR : (uint16_t) (i & (COLORS - 1));
	}
	hw.soundProgram = sound->data;

	arcWordsToHost(program->data, program->size);
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.acknowledge = acknowledge;
	static const struct { uint32_t first; enum Map map; uint32_t bytes; } places[] = {
		{ 0x040000, HIGH, 0x2000 }, { 0x042000, LOW, 0x2000 }, { 0x044000, MID_HIGH, 0x1000 }, { 0x045000, MID_LOW, 0x1000 }, { 0x046000, REAR, 0x1000 },
		{ 0x047000, REAR_2, 0x1000 }, { 0x048000, FRONT, 0x1000 } };
	arc68kMap(&bus, 0x000000, 0x01FFFF, program->data, NULL);
	for (unsigned i = 0; i < sizeof(places) / sizeof(places[0]); i++) {
		arc68kMap(&bus, places[i].first, places[i].first + places[i].bytes - 1, board.map[places[i].map], board.map[places[i].map]);
	}
	arc68kMap(&bus, 0x049000, 0x049FFF, board.colors, board.colors);
	arc68kMap(&bus, 0x04C000, 0x04FFFF, board.ram, board.ram);
	arc68kMap(&bus, 0x080000, 0x0BFFFF, program->data + 0x80000, NULL);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = nothing, soundBus.writeOther = nowhere, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.event = soundEvent;
	arcZ80Map(&soundBus, 0x0000, 0x5FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0x6000, 0x7FFF, board.soundRam, board.soundRam);
	bankSet();

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) BASE_HERTZ / TICKS_FRAME;
	arcOutput.soundRate = SOUND_RATE;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = arcWatched[0] = (struct ArcWork) { (uint8_t*) board.ram, sizeof(board.ram), 0x04C000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.map[HIGH], 0x2000, 0x040000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.map[LOW], 0x2000, 0x042000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.map[MID_HIGH], 0x1000, 0x044000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) board.map[MID_LOW], 0x1000, 0x045000 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) board.map[REAR], 0x1000, 0x046000 };
	arcWatched[6] = (struct ArcWork) { (uint8_t*) board.map[FRONT], 0x1000, 0x048000 };
	arcWatched[7] = (struct ArcWork) { (uint8_t*) board.colors, sizeof(board.colors), 0x049000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&fm);
	arcStreamPart(&psg);
	arcStreamPart(&spoken);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.sound);
	ym2203Power(&board.opn);
	msm5205Reset(&board.msm);
	arcStreamSet(&fm, (double) SOUND_HERTZ / YM2203_FM, SOUND_RATE, 0.1);
	arcStreamSet(&psg, SOUND_RATE, SOUND_RATE, 0.1);
	arcStreamSet(&spoken, VOICE_RATE, SOUND_RATE, 1.0 * 8);
	board.silent = 1, board.pins = 0xFF, board.voiceNext = VOICE_FIRST;
	bankSet();
	chipPins();
	arc68kPower(&board.cpu, &bus);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	if (!board.late) {
		board.asks = 1;
		interrupts();
	}
	board.late = 0;
	arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	soundTo(TICKS_FRAME);
	chipTo(arcCycles(&board.soundClock, TICKS_FRAME));
	show();

	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const n = psg.count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&fm, sums, n);
	arcStreamMix(&psg, sums, n);
	arcStreamMix(&spoken, sums, n);
	arcSoundFinish(sums, n);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	int64_t const passed = arcClockFrame(&board.soundClock, TICKS_FRAME);
	arcZ80Frame(&board.sound, passed);
	ym2203Frame(&board.opn, passed);
	board.voiceNext -= passed;
}

static void mode(void) {
}

const struct ArcBoard ashnojoeBoard = { "Wave's board of 1990 for Taito", load, unload, power, frame, mode };
