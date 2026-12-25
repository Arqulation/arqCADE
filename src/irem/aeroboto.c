/* Copyright (c) Carlos A. Lozano, Uki
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/aeroboto.cpp (BSD-3-Clause). */

// Jaleco's board of 1984: a 6809 at 1.25 MHz, a second one at half of that with two AY-3-8910s, a map of 32 by 64 tiles whose rows move by themselves below the
// first 40 lines, 64 sprites of 8 by 16 dots, and a ROM with 256 by 256 stars behind it all.

#include "aeroboto.h"
#include "../cpu6809.h"
#include "../psg.h"
#include "../tiles.h"
#include "promhue.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 30000000, TICKS_FRAME = HERTZ / 60, MAIN_HERTZ = 1250000, SOUND_HERTZ = 625000,  // (60 frames a second is MAME's guess)
	STEPS = 1250000 / PSG_CLOCKS,      // the steps in a second of the first AY-3-8910; the second has half as many
	WIDTH = 248, HEIGHT = 224, TOP = 16, WHOLE = 256, STILL = 40,
	STAR_COLOR = 0xD0, SOLID = 0x33,                       // tiles with colors below this one have no clear dots
};
enum Port { P1, P2, DSW1, DSW2, PORTS };

static struct {
	struct Arc6809 cpu, sound;
	struct ArcClock clock, soundClock;
	struct Psg psg[2];
	uint64_t psgRest[2];
	uint32_t asked;                  // how often a register that answers questions was read
	uint8_t skip;                    // blanks that bring no interrupt
	uint8_t control, down, starX, starY, starFrom, starWas, sky;  // the switch of ports, tiles and stars; how far the map and the stars are
	uint8_t latch[2], late;
	uint8_t spare[1];
	uint8_t work[0x1000], video[0x800], across[0x100], looks[0x100], sprites[0x100], soundRam[0x1000];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t* stars;
	struct ArcTiles tiles, bodies;
	uint32_t colors[256];
	uint16_t body[8][8], tile[64][4], solid[64][4];
} hw;
static struct Arc6809Bus bus, soundBus;
static struct ArcStream streams[2];
static uint16_t dots[WHOLE * WHOLE];

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, board.cpu.clock);
}

// --- The picture ---

static void starsDraw(void) {
	unsigned const color = (board.sky < STAR_COLOR >> 2 ? STAR_COLOR : board.sky << 2 & 0xFF) + 2;
	for (unsigned y = 0; y < WHOLE; y++) {
		unsigned const fromY = (y + board.starFrom) & 0xFF;
		for (unsigned x = 0; x < WHOLE; x++) {
			unsigned const fromX = (x + board.starX) & 0xFF;
			if (!(hw.stars[fromY >> 3 << 8 | (fromX & 0xF8) | (fromY & 7)] >> (fromX & 7) & 1)) {
				dots[y * WHOLE + x] = (uint16_t) (color + ((x + 8) >> 4 & 1));
			}
		}
	}
}

static void mapDraw(unsigned from, unsigned to, unsigned down) {
	for (unsigned y = from; y < to; y++) {
		unsigned const fromY = (y + down) & 0x1FF;
		for (unsigned x = 0; x < WHOLE; x++) {
			unsigned const fromX = (x + board.across[fromY >> 3]) & 0xFF, tile = board.video[(fromY >> 3) * 32 + (fromX >> 3)];
			unsigned const all = tile | (board.control & 2u) << 7, dot = hw.tiles.dots[all * 64 + (fromY & 7) * 8 + (fromX & 7)];
			uint8_t const look = board.looks[tile];
			uint16_t const pen = (look >= SOLID ? hw.tile : hw.solid)[look & 63][dot];
			dots[y * WHOLE + x] = pen == ARC_CLEAR ? dots[y * WHOLE + x] : pen;
		}
	}
}

static void draw(void) {
	struct ArcCanvas c = { .dots = dots, .width = WHOLE, .height = WHOLE };
	bool const stars = !(board.control & 4);
	arcCanvasStart(&c, (uint16_t) (stars && board.sky < STAR_COLOR >> 2 ? 0 : board.sky << 2 & 0xFF));
	if (stars) {
		board.starFrom = board.down == 0xFF ? board.starFrom : (uint8_t) (board.starFrom + board.starY - board.starWas);
		starsDraw();
	} else {
		board.starFrom = board.starY;
	}
	board.starWas = board.starY;
	mapDraw(STILL, WHOLE, board.down);
	for (unsigned at = 0; at < sizeof(board.sprites); at += 4) {
		const uint8_t* const o = board.sprites + at;
		arcDraw(&c, &hw.bodies, o[1], hw.body[o[2] & 7], false, false, (int) ((o[3] + 8u) & 0xFF) - 8, 240 - o[0]);
	}
	mapDraw(0, STILL, 0);
	if (board.control & 1) {                     // the other way round
		for (unsigned i = 0; i < WHOLE * WHOLE / 2; i++) {
			uint16_t const kept = dots[i];
			dots[i] = dots[WHOLE * WHOLE - 1 - i], dots[WHOLE * WHOLE - 1 - i] = kept;
		}
	}
	arcCanvasShow(&c, 0, TOP, hw.colors);
}

// --- Sound ---

static uint8_t latches(unsigned port) {          // at the first one's ports
	return board.latch[port];
}
static const struct PsgWiring wirings[2] = { { .steps = 4, .in = latches }, { .steps = 2 } };

static int64_t steps(unsigned which, uint64_t ticks) {
	return (int64_t) ((ticks * (unsigned) (STEPS >> which) + board.psgRest[which]) / HERTZ);
}

static void psgsTo(uint64_t ticks) {
	for (unsigned i = 0; i < 2; i++) {
		psgTo(&board.psg[i], &wirings[i], steps(i, ticks), &streams[i]);
	}
}

static uint64_t soundTicks(void) {
	return arcTicks(&board.soundClock, board.sound.clock);
}

static uint8_t soundRead(uint16_t at) {
	if (at >= 0xFF00) {
		board.sound.irq = at == 0xFFF8 ? 0 : board.sound.irq;  // (its interrupt is held until the 6809 takes it)
		return arcMemory("audiocpu")->data[at];
	}
	unsigned const which = at >> 12 == 10;
	if ((at >> 12 == 9 || which) && (at & 0xFFF) == 2) {
		psgsTo(soundTicks());
		return psgRead(&board.psg[which], &wirings[which]);
	}
	return 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	unsigned const which = at >> 12 == 10, reg = at & 0xFFF;
	if ((at >> 12 != 9 && !which) || reg > 1) {
		return;
	} else if (reg) {
		psgsTo(soundTicks());
		psgWrite(&board.psg[which], &wirings[which], data);
	} else {
		psgAddress(&board.psg[which], data);
	}
}

static void soundTo(uint64_t ticks) {
	arc6809Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

// --- The first 6809's bus ---

static uint8_t readOther(uint16_t at) {
	static const uint8_t answers[4] = { 0xFF, 0x9F, 0x1B, 0x03 };  // to a question that is asked with a button held during the start
	switch (at) {
	case 0x2973: board.work[0x2BE] = 0; return 0xFF;
	case 0x3000: return (uint8_t) *hw.port[board.control & 1 ? P2 : P1];
	case 0x3001: return (uint8_t) *hw.port[DSW1];
	case 0x3002: return (uint8_t) *hw.port[DSW2];
	case 0x3004: return answers[board.asked++ & 3];
	case 0x3800: board.cpu.irq = 0; return 0xFF;
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	if (at < 0x1000) {
		board.work[at] = data;
		board.skip = at == 0x01A2 && data ? 1 : board.skip;  // (a small chip watches this place)
		return;
	}
	switch (at) {
	case 0x3000: board.control = data; break;
	case 0x3001: case 0x3002: soundTo(nowTicks()), board.latch[at - 0x3001] = data; break;
	case 0x3003: board.down = data; break;
	case 0x3004: board.starX = data; break;
	case 0x3005: board.starY = data; break;
	case 0x3006: board.sky = data; break;
	default: break;
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.soundClock.hertz = SOUND_HERTZ;
	board.clock.base = board.soundClock.base = HERTZ;
	board.clock.rest %= HERTZ, board.soundClock.rest %= HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	arc6809Loaded(&board.cpu), arc6809Loaded(&board.sound);
	for (unsigned i = 0; i < 2; i++) {
		psgLoaded(&board.psg[i]), arcStreamLoaded(&streams[i]);
		board.psgRest[i] %= HERTZ;
	}
	board.late &= 1, board.skip &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static bool tilesLoad(void) {
	const struct ArcMemory *const tiles = arcMemory("tiles"), *const bodies = arcMemory("sprites");
	struct ArcLayout t = { .width = 8, .height = 8, .planes = 2, .count = 0x200, .step = 64, .plane = { 4, 0 } };
	struct ArcLayout b = { .width = 8, .height = 16, .planes = 3, .count = 0x100, .step = 128, .plane = { 0x2000 * 8, 0x1000 * 8, 0 } };
	for (unsigned i = 0; i < 16; i++) {
		t.y[i] = b.y[i] = i * 8;
		t.x[i] = (i & 3) + (i >> 2 & 1) * 0x1000 * 8, b.x[i] = i;
	}
	return tiles && tiles->size >= 0x2000 && bodies && bodies->size >= 0x3000 && arcTilesLoad(&hw.tiles, tiles, &t) && arcTilesLoad(&hw.bodies, bodies, &b);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "DSW1", "DSW2" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const stars = arcMemory("starfield_data"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	if (!program || program->size < 0x10000 || !sound || sound->size < 0x10000 || !stars || stars->size < 0x2000 || !proms || proms->size < 0x300 || !tilesLoad()) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	hw.stars = stars->data;
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	for (unsigned i = 0; i < 256; i++) {
		hw.colors[i] = promHue(proms->data, 0x100, i);
		hw.solid[i >> 2][i & 3] = (uint16_t) i, hw.tile[i >> 2][i & 3] = i & 3 ? (uint16_t) i : ARC_CLEAR;
		hw.body[i >> 3 & 7][i & 7] = i & 7 ? i & 63 : ARC_CLEAR;
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arc6809Map(&bus, 0x0000, 0x0FFF, board.work, board.work);
	arc6809Map(&bus, 0x0100, 0x01FF, board.work + 0x100, NULL);
	arc6809Map(&bus, 0x1000, 0x17FF, board.video, board.video);
	arc6809Map(&bus, 0x1800, 0x18FF, board.across, board.across);
	arc6809Map(&bus, 0x2000, 0x20FF, board.looks, board.looks);
	arc6809Map(&bus, 0x2800, 0x28FF, board.sprites, board.sprites);
	arc6809Map(&bus, 0x4000, 0xFFFF, program->data + 0x4000, NULL);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite;
	arc6809Map(&soundBus, 0x0000, 0x0FFF, board.soundRam, board.soundRam);
	arc6809Map(&soundBus, 0xF000, 0xFEFF, sound->data + 0xF000, NULL);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.soundRate = 1250000.0 / 32;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, 0x800, 0x0000 };
	arcWatched[1] = (struct ArcWork) { board.video, sizeof(board.video), 0x1000 };
	arcWatched[2] = (struct ArcWork) { board.sprites, sizeof(board.sprites), 0x2800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&streams[0]), arcStreamPart(&streams[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc6809Power(&board.cpu, &bus), arc6809Power(&board.sound, &soundBus);
	board.cpu.clock = board.sound.clock = 4;    // (a 6809's cycles for the fetch of its reset vector)
	for (unsigned i = 0; i < 2; i++) {
		psgPower(&board.psg[i]);
		arcStreamSet(&streams[i], arcOutput.soundRate, arcOutput.soundRate, 0.25 * 0.5);
	}
	board.late = arcMameLike;                    // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (!board.late) {
		board.cpu.irq |= !board.skip, board.skip = 0;
		board.sound.irq = 1;
	}
	board.late = 0;
	arc6809Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	draw();
	soundTo(TICKS_FRAME);
	psgsTo(TICKS_FRAME);
	unsigned const have = streams[0].count < streams[1].count ? streams[0].count : streams[1].count, n = have - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&streams[0], sums, n), arcStreamMix(&streams[1], sums, n);
	arcSoundFinish(sums, n);
	board.cpu.clock -= arcClockFrame(&board.clock, TICKS_FRAME), board.sound.clock -= arcClockFrame(&board.soundClock, TICKS_FRAME);
	for (unsigned i = 0; i < 2; i++) {
		int64_t const passed = steps(i, TICKS_FRAME);
		board.psgRest[i] = (TICKS_FRAME * (uint64_t) (STEPS >> i) + board.psgRest[i]) % HERTZ;
		psgFrame(&board.psg[i], passed);
	}
}

static void mode(void) {
}

const struct ArcBoard aerobotoBoard = { "Jaleco's board of 1984", load, unload, power, frame, mode };
