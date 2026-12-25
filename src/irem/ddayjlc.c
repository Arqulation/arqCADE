/* Copyright (c) Pierpaolo Prazzoli, Tomasz Slanina, Angelo Salese
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/dday.cpp (BSD-3-Clause). */

// Jaleco's DD-8416 and DD-8417 of 1984: a Z80 for the game with an 8257 that copies its list of sprites, a Z80 for the sound with two AY-3-8910s, a map
// behind that moves along the screen, some of whose tiles are behind the sprites too, and letters before everything, at two of the screen's edges solid.
//
// The part that the program asks things is a Mitsubishi M54828P, a counter that drives a display: what it answers to each of 16 numbers is what the
// program compares it with, which is what MAME has it answer. How the board turns its picture round isn't known. The program changes none of its places
// for it, so all of it is turned here; MAME leaves the sprites' lines as they are.

#include "ddayjlc.h"
#include "../i8257.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 3000000, RATE = 60, TICKS_FRAME = HERTZ / RATE,       // both Z80s' clock, a quarter of the crystal's
	SOUND_HERTZ = 1500000, STEPS = 4,
	WIDTH = 256, LINES = 256, TOP = 16, HEIGHT = 224, SIDE = 32,  // (SIDE: of the maps, in tiles)
	BANK = 0x4000, BANKS = 3,
	GROUND = 0x100, COLORS = 0x200,
};
enum Port { PLAYER1, PLAYER2, SYSTEM, SWITCHES, MORE_SWITCHES, PORTS };

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock, stepClock;
	struct I8257 dma;
	struct Psg psg[2];
	uint8_t work[0x1000], list[0x400], text[0x400], ground[0x800], soundWork[0x400];
	uint8_t upper, turned;             // upper: of the letters' tiles
	uint8_t bank, wanted;              // of the terrain's ROMs, and the three bits that say the next
	uint8_t asks, asked, soundAsks, soundAsked;  // whether the blank is an NMI, and whether that is still asked for
	uint8_t bell;                      // the last bit that was written for the sound's INT
	uint8_t command, moved, question;  // moved: the byte that the 8257 has on its way
	uint8_t spare[4];
} board;
static struct {
	const uint32_t* port[PORTS];
	const uint8_t *terrain, *edges;
	struct ArcTiles bodies, letters, ground;
	uint32_t colors[COLORS];
	uint16_t clear[COLORS], solid[COLORS];  // the pens, with and without dots of 0
} hw;
static struct ArcZ80Bus bus, soundBus;
static struct ArcStream noise[2];
static uint16_t dots[LINES * WIDTH];

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

// --- The picture ---

static void groundDraw(struct ArcCanvas* c, bool before) {
	for (unsigned row = 0; row < SIDE; row++) {
		for (unsigned column = 0; column < SIDE; column++) {
			unsigned const at = row * SIDE + column, look = board.ground[0x400 + at], color = (look & 7) | (look >> 3 & 8);
			int const x = (int) ((column * 8 - board.ground[0]) & 255);
			if (look >> 7 == before) {
				continue;
			}
			const uint16_t* const pens = (before ? hw.clear : hw.solid) + GROUND + color * 4;
			unsigned const tile = board.ground[at] | (look & 8) << 5;
			arcDraw(c, &hw.ground, tile, pens, false, false, x, (int) row * 8);
			if (x > WIDTH - 8) {
				arcDraw(c, &hw.ground, tile, pens, false, false, x - WIDTH, (int) row * 8);
			}
		}
	}
}

static void bodiesDraw(struct ArcCanvas* c) {
	for (unsigned n = 0; n < sizeof(board.list); n += 4) {
		const uint8_t* const s = board.list + n;
		unsigned const tile = (s[1] & 0x7Fu) | (s[2] & 0x30u) << 3;
		arcDraw(c, &hw.bodies, tile, hw.clear + (s[2] & 15) * 4, s[2] >> 7, s[1] >> 7, (uint8_t) (s[3] - 8), (uint8_t) (248 - s[0]));
	}
}

static void lettersDraw(struct ArcCanvas* c, int from, int to, bool solid) {
	struct ArcCanvas part = *c;
	part.left = from, part.right = to;
	for (int row = TOP / 8; row < (TOP + HEIGHT) / 8; row++) {
		for (int column = from / 8; column * 8 < to; column++) {
			unsigned const at = (unsigned) (row * SIDE + column), color = hw.edges[(row & 0x1C) << 3 | column] & 15;
			arcDraw(&part, &hw.letters, board.text[at] | board.upper << 8, (solid ? hw.solid : hw.clear) + color * 4, false, false, column * 8, row * 8);
		}
	}
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	int const edge = arcMameLike ? 17 : 16;              // (how many dots of the letters are solid on both sides: MAME counts one more)
	struct ArcCanvas c = { dots, WIDTH, LINES, 0, TOP, WIDTH, TOP + HEIGHT };
	arcCanvasStart(&c, GROUND);
	c.top = TOP, c.bottom = TOP + HEIGHT;
	groundDraw(&c, false), bodiesDraw(&c), groundDraw(&c, true);
	lettersDraw(&c, 0, WIDTH, false), lettersDraw(&c, 0, edge, true), lettersDraw(&c, WIDTH - edge, WIDTH, true);
	arcCanvasShow(&c, 0, TOP, hw.colors);
	for (unsigned i = 0; board.turned && i < WIDTH * HEIGHT / 2; i++) {
		uint32_t const was = arcPicture[i];
		arcPicture[i] = arcPicture[WIDTH * HEIGHT - 1 - i], arcPicture[WIDTH * HEIGHT - 1 - i] = was;
	}
}

// --- The first Z80's bus ---

static uint8_t answers(void) {
	static const uint8_t all[16] = { 2, 2, 2, 2, 2, 0, 2, 0, 2, 2, 2, 0, 3, 1, 0, 3 };
	return (uint8_t) (all[board.question] << 5);
}

static void bankSet(void) {
	arcZ80Map(&bus, 0xA000, 0xDFFF, hw.terrain + board.bank * BANK, NULL);
}

static uint8_t memoryRead(uint16_t at) {
	const uint8_t* const page = bus.read[at >> 8];
	return page ? page[at & 0xFF] : 0;
}

static void memoryWrite(uint16_t at, uint8_t data) {
	uint8_t* const page = bus.write[at >> 8];
	if (page) {
		page[at & 0xFF] = data;
	}
}

static uint8_t movedRead(unsigned channel) {
	(void) channel;
	return board.moved;
}

static void movedWrite(unsigned channel, uint8_t data) {
	(void) channel;
	board.moved = data;
}

static struct I8257Wiring const dmaWiring = { memoryRead, memoryWrite, movedRead, movedWrite, true };

static uint8_t readOther(uint16_t at) {
	if (at >= 0xE000 && at <= 0xE008) {
		return i8257Read(&board.dma, &dmaWiring, at & 15);
	}
	switch (at) {
	case 0xF000: return (uint8_t) *hw.port[PLAYER1];
	case 0xF080: return (uint8_t) *hw.port[PLAYER2];
	case 0xF100: return (uint8_t) ((*hw.port[SYSTEM] & 0x9F) | answers());
	case 0xF180: return (uint8_t) *hw.port[SWITCHES];
	case 0xF200: return (uint8_t) *hw.port[MORE_SWITCHES];
	default: return 0;
	}
}

static void writeOther(uint16_t at, uint8_t data) {
	bool const bit = data & 1;
	if (at >= 0xE000 && at <= 0xE008) {
		i8257Write(&board.dma, &dmaWiring, at & 15, data);
		return;
	}
	switch (at) {
	case 0xF000: soundTo(nowTicks()), board.command = data; break;
	case 0xF080: board.upper = bit; break;
	case 0xF081: board.turned = bit; break;
	case 0xF083:
		board.dma.asked = bit ? 3 : 0;
		arcZ80Wait(i8257Run(&board.dma, &dmaWiring));    // (its clock is the Z80's)
		break;
	case 0xF084: case 0xF085: case 0xF086:
		board.wanted = (uint8_t) ((board.wanted & ~(1u << (at - 0xF084))) | (unsigned) bit << (at - 0xF084));
		if (at == 0xF086) {                              // (only the last of the three brings them to the ROMs)
			board.bank = board.wanted = board.wanted < BANKS ? board.wanted : 0;
			bankSet();
		}
		break;
	case 0xF100:
		if (board.bell && !bit) {
			soundTo(nowTicks());
			board.sound.irq = 1;
		}
		board.bell = bit;
		break;
	case 0xF101: board.asks = bit, board.asked &= bit; break;
	case 0xF102: case 0xF103: case 0xF104: case 0xF105:
		board.question = (uint8_t) ((board.question & ~(1u << (at - 0xF102))) | (unsigned) bit << (at - 0xF102));
		break;
	default: break;
	}
}

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void nowhere(uint16_t at, uint8_t data) {
	(void) at, (void) data;
}

// --- The sound's ---

static uint8_t commandRead(unsigned port) {
	return port ? 0xFF : board.command;
}

static const struct PsgWiring wiring[2] = { { .steps = STEPS, .in = commandRead }, { .steps = STEPS } };

static uint8_t soundRead(uint16_t at) {
	return at == 0x3000 || at == 0x5000 ? psgRead(&board.psg[at >> 14], &wiring[at >> 14]) : 0;
}

static void soundWrite(uint16_t at, uint8_t data) {
	if (at == 0x3000 || at == 0x5000) {
		unsigned const n = at >> 14;
		psgTo(&board.psg[n], &wiring[n], arcCycles(&board.stepClock, arcTicks(&board.soundClock, arcZ80Now())), &noise[n]);
		psgWrite(&board.psg[n], &wiring[n], data);
	} else if (at == 0x4000 || at == 0x6000) {
		psgAddress(&board.psg[at == 0x6000], data);
	} else if (at == 0x7000) {
		board.soundAsks = data & 1, board.soundAsked &= data & 1;
	}
}

static void soundTaken(void) {
	board.sound.irq = 0;
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.soundClock.hertz = HERTZ, board.clock.base = board.soundClock.base = HERTZ;
	board.stepClock.hertz = SOUND_HERTZ, board.stepClock.base = (uint64_t) HERTZ * PSG_CLOCKS;
	board.clock.rest %= HERTZ, board.soundClock.rest %= HERTZ, board.stepClock.rest %= board.stepClock.base;
}

static void stateLoaded(void) {
	clocksSet();
	board.bank = board.bank < BANKS ? board.bank : 0;
	board.upper &= 1, board.question &= 15;
	bankSet();
	arcZ80Loaded(&board.cpu), arcZ80Loaded(&board.sound);
	i8257Loaded(&board.dma);
	for (unsigned i = 0; i < 2; i++) {
		psgLoaded(&board.psg[i]), arcStreamLoaded(&noise[i]);
	}
}

static void unload(void) {
	arcTilesFree(&hw.bodies), arcTilesFree(&hw.letters), arcTilesFree(&hw.ground);
	memset(&hw, 0, sizeof(hw));
}

static bool lettersLoad(struct ArcTiles* t, const struct ArcMemory* from) {
	uint32_t const half = (uint32_t) (from->size / 2);
	struct ArcLayout const l = { 8, 8, 2, half / 8, 64, { half * 8, 0 }, { 0, 1, 2, 3, 4, 5, 6, 7 }, { 0, 8, 16, 24, 32, 40, 48, 56 } };
	return arcTilesLoad(t, from, &l);
}

static bool bodiesLoad(const struct ArcMemory* from) {   // each of the four ROMs has a half of one of their two bits
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 2, .count = 0x200, .step = 128, .plane = { 0, 0x4000 * 8 } };
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = i < 8 ? 0x2000 * 8 + i : i - 8, l.y[i] = i * 8;
	}
	return arcTilesLoad(&hw.bodies, from, &l);
}

static void colorsLoad(const uint8_t* proms) {
	static const uint8_t levels[8] = { 0, 0x21, 0x47, 0x68, 0x97, 0xB8, 0xDE, 0xFF };
	for (unsigned i = 0; i < COLORS; i++) {
		unsigned const c = (proms[i] | proms[0x200 + i] << 4) & 0xFF;
		hw.colors[i] = (uint32_t) levels[c & 7] << 16 | (uint32_t) levels[c >> 3 & 7] << 8 | levels[c >> 5 & 6];
		hw.solid[i] = (uint16_t) i, hw.clear[i] = i & 3 ? (uint16_t) i : (uint16_t) ARC_CLEAR;
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "SYSTEM", "DSW1", "DSW2" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const terrain = arcMemory("terrain");
	const struct ArcMemory *const bodies = arcMemory("gfx1"), *const letters = arcMemory("gfx2"), *const ground = arcMemory("gfx3");
	const struct ArcMemory* const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	bool good = program && program->size >= 0x8000 && sound && sound->size >= 0x2000 && terrain && terrain->size >= BANKS * BANK && proms;
	good = good && proms->size >= 0x500 && bodies && bodies->size >= 0x8000 && letters && letters->size >= 0x2000 && ground && ground->size >= 0x2000;
	if (!good || !bodiesLoad(bodies) || !lettersLoad(&hw.letters, letters) || !lettersLoad(&hw.ground, ground)) {
		unload();
		snprintf(problem, size, "ROMs are missing");
		return false;
	}
	hw.terrain = terrain->data, hw.edges = proms->data + 0x400;
	colorsLoad(proms->data);
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	memset(&bus, 0, sizeof(bus)), memset(&soundBus, 0, sizeof(soundBus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.in = nothing, bus.out = nowhere;
	arcZ80Map(&bus, 0x0000, 0x7FFF, program->data, NULL), arcZ80Map(&bus, 0x8000, 0x8FFF, board.work, board.work);
	arcZ80Map(&bus, 0x9000, 0x93FF, board.list, board.list), arcZ80Map(&bus, 0x9400, 0x97FF, board.text, board.text);
	arcZ80Map(&bus, 0x9800, 0x9FFF, board.ground, board.ground);
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = nothing, soundBus.out = nowhere, soundBus.acknowledge = soundTaken;
	arcZ80Map(&soundBus, 0x0000, 0x1FFF, sound->data, NULL), arcZ80Map(&soundBus, 0x2000, 0x23FF, board.soundWork, board.soundWork);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.aspect = 4.0 / 3.0, arcOutput.frameRate = RATE;
	arcOutput.soundRate = (double) SOUND_HERTZ / PSG_CLOCKS / STEPS;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, sizeof(board.work), 0x8000 };
	arcWatched[1] = (struct ArcWork) { board.list, sizeof(board.list), 0x9000 };
	arcWatched[2] = (struct ArcWork) { board.text, sizeof(board.text), 0x9400 };
	arcWatched[3] = (struct ArcWork) { board.ground, sizeof(board.ground), 0x9800 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	arcStreamPart(&noise[0]), arcStreamPart(&noise[1]);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	bankSet();
	arcZ80Power(&board.cpu), arcZ80Power(&board.sound);
	board.cpu.event = board.sound.event = INT64_MAX;
	board.sound.vector = 0xFF;
	i8257Power(&board.dma);
	for (unsigned i = 0; i < 2; i++) {
		psgPower(&board.psg[i]);
		arcStreamSet(&noise[i], arcOutput.soundRate, arcOutput.soundRate, 0.5 * 0.5);
	}
}

static void frame(void) {                                // from one blank's start to the next
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	if (board.asks && !board.asked) {
		board.cpu.nmi |= 1, board.asked = 1;
	}
	if (board.soundAsks && !board.soundAsked) {
		board.sound.nmi |= 1, board.soundAsked = 1;
	}
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	soundTo(TICKS_FRAME);
	draw();

	int64_t const end = arcCycles(&board.stepClock, TICKS_FRAME);
	psgTo(&board.psg[0], &wiring[0], end, &noise[0]), psgTo(&board.psg[1], &wiring[1], end, &noise[1]);
	unsigned const n = noise[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	arcStreamMix(&noise[0], sums, n), arcStreamMix(&noise[1], sums, n);
	arcSoundFinish(sums, n);
	int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	psgFrame(&board.psg[0], steps), psgFrame(&board.psg[1], steps);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard ddayjlcBoard = { "Jaleco's board of ddayjlc", load, unload, power, frame, mode };
