/* Copyright (c) Pierpaolo Prazzoli
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nichibutsu/dacholer.cpp (BSD-3-Clause). */

// Nichibutsu's board of 1983: two Z80s, a map that scrolls both ways, 64 sprites, letters over them, three AY-3-8910s, and (but for itaten) an MSM5205
// that asks the second Z80 for every byte.

#include "dacholer.h"
#include "../dac.h"
#include "../msm5205.h"
#include "../psg.h"
#include "../tiles.h"

#include <stdio.h>
#include <string.h>

enum {
	HERTZ = 19968000 / 4, CPU_HERTZ = 4000000, SOUND_HERTZ = 19968000 / 8, CHIP_HERTZ = 19968000 / 16,  // the board's ticks; the two Z80s and the chips
	LINE = 325, LINES = 256, BLANKED = 32, TICKS_FRAME = LINE * LINES,  // (60 Hz and as many lines are a guess of MAME's; the first ones are the blank)
	TICKS_NIBBLE = HERTZ / 4000,                      // (384 kHz by 96)
	STEPS = 3, CHIPS = 3,
	WIDTH = 256, HEIGHT = 224, TOP = 16, SIZE = 256,
	WORK = 0x1000, WORK2 = 0x1800, MAP = 0x400, LIST = 0x100,
	MUSIC = 0x30, VOICE = 0x38,                       // the second Z80's two interrupts, by the number that each puts on the bus
};
enum Port { PLAYER1, PLAYER2, SYSTEM, SWITCHES1, SWITCHES2, PORTS };

static struct {
	struct ArcZ80 cpu, second;
	struct ArcClock clock, secondClock, stepClock;
	struct Psg psg[CHIPS];
	struct ArcDac dac;
	struct Msm5205 voice;
	int32_t tick;                      // when that takes its next nibble
	uint8_t work[WORK], work2[WORK2], secondWork[WORK2];
	uint8_t back[MAP], letters[MAP], list[LIST];
	uint8_t across, down;
	uint8_t bank;                      // the map's tiles, and whether the picture is turned
	uint8_t latch, sent;               // what the main processor said, and that it hasn't been read
	uint8_t byte, half, pins;          // the MSM5205's, that its lower half is next, and what is at its pins
	uint8_t speaks, plays;             // which of its interrupts the second Z80 wants
	uint8_t answer;
	uint8_t late;
	uint8_t spare[4];
} board;
static struct {
	const uint32_t* port[PORTS];
	struct ArcTiles letters, tiles, bodies;
	uint32_t colors[32];
	uint16_t backPens[16], letterPens[16], bodyPens[16];
	bool voiced;
} hw;
static struct ArcZ80Bus bus, secondBus;
static struct ArcStream noises[CHIPS], spoken;
static uint16_t dots[SIZE][WIDTH];
static int drawn;                      // the lines that are, since the last blank: of those shown

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arcZ80Now());
}

// --- Drawing ---

static struct ArcCell backCell(unsigned column, unsigned row) {
	return (struct ArcCell) { board.back[row * 32 + column] | (board.bank & 3u) << 8, hw.backPens, false, false };
}

static struct ArcCell letterCell(unsigned column, unsigned row) {
	return (struct ArcCell) { board.letters[row * 32 + column], hw.letterPens, false, false };
}

static void bodiesDraw(struct ArcCanvas* c, bool turned) {
	for (const uint8_t* s = board.list; s < board.list + LIST; s += 4) {
		int const x = s[3] - 128 + (s[2] & 1) * 256, y = 255 - s[0];
		arcDraw(c, &hw.bodies, s[1], hw.bodyPens, !(s[2] & 0x10) == turned, !(s[2] & 0x20) == turned, turned ? 240 - x : x, turned ? 240 - y : y);
	}
}

static void drawTo(int end) {
	if (arcPictureSkipped) {
		return;
	}
	end = end < HEIGHT ? end : HEIGHT;
	if (end <= drawn) {
		return;
	}
	bool const turned = board.bank & 0x0C;
	struct ArcCanvas c = { .dots = dots[0], .width = WIDTH, .height = SIZE, .left = 0, .top = TOP + drawn, .right = WIDTH, .bottom = TOP + end };
	unsigned const x = turned ? 0u - board.across : board.across, y = turned ? 0u - board.down : board.down;  // (in a turned picture it scrolls the other way)
	arcMap(&c, &hw.tiles, 32, 32, x, y, turned, turned, backCell);
	bodiesDraw(&c, turned);
	arcMap(&c, &hw.letters, 32, 32, 0, 0, turned, turned, letterCell);
	for (int line = drawn; line < end; line++) {
		for (int i = 0; i < WIDTH; i++) {
			arcPicture[line * WIDTH + i] = hw.colors[dots[TOP + line][i]];
		}
	}
	drawn = end;
}

// Before something changes that the picture is made of: what the screen has shown is drawn.
static void changes(void) {
	if (!arcMameLike) {
		drawTo((int) (nowTicks() / LINE) - BLANKED);
	}
}

// --- Sound ---

// The MSM5205 has made a sample: its next nibble comes, and with the second one of a byte the wish for another
static void nibble(void) {
	if (board.speaks == 1 || (!board.speaks && board.half)) {
		board.pins = board.half ? board.byte & 15 : board.byte >> 4;
		board.half ^= 1;
		if (!board.half) {
			board.second.irq = 1, board.second.vector = VOICE;
		}
	}
	int const level = msm5205Next(&board.voice, board.pins);
	arcDacTo(&board.dac, STEPS, arcCycles(&board.stepClock, (uint64_t) board.tick), &spoken);
	arcDacLevels(&board.dac, (int16_t) level, (int16_t) level);
}

static void soundTo(uint64_t ticks) {
	for (; hw.voiced && board.tick <= (int64_t) ticks; board.tick += TICKS_NIBBLE) {
		arcZ80Run(&board.second, &secondBus, arcCycles(&board.secondClock, (uint64_t) board.tick));
		nibble();
	}
	arcZ80Run(&board.second, &secondBus, arcCycles(&board.secondClock, ticks));
}

static uint8_t portsNone(unsigned port) {
	(void) port;
	return 0xFF;
}

static const struct PsgWiring wiring = { .steps = STEPS, .in = portsNone };

static uint8_t secondIn(uint16_t port) {
	if (port & 0xFF) {
		return 0;
	}
	board.sent = 0;
	return board.latch;
}

static void secondOut(uint16_t port, uint8_t data) {
	port &= 0xFF;
	unsigned const chip = (port - 0x86u) >> 2;
	if (chip < CHIPS && (port & 2)) {
		if (port & 1) {
			psgAddress(&board.psg[chip], data);
		} else {
			psgTo(&board.psg[chip], &wiring, arcCycles(&board.stepClock, arcTicks(&board.secondClock, arcZ80Now())), &noises[chip]);
			psgWrite(&board.psg[chip], &wiring, data);
		}
	} else if (!port) {
		board.sent = 0;
	} else if (hw.voiced) {
		board.plays = port == 0x04 ? data : board.plays;
		board.speaks = port == 0x08 ? data : board.speaks;
		board.answer = port == 0x0C ? data : board.answer;
		if (port == 0x80) {
			board.byte = data, board.half = 0;
		}
	}
}

// --- The main Z80's bus ---

static uint8_t nothing(uint16_t address) {
	(void) address;
	return 0;
}

static void nowhere(uint16_t address, uint8_t data) {
	(void) address, (void) data;
}

static void writeOther(uint16_t at, uint8_t data) {
	uint8_t* to = NULL;
	switch (at >> 8 & 0xF8) {
	case 0xC0: to = &board.back[at & (MAP - 1)]; break;
	case 0xD0: to = at < 0xD400 ? &board.letters[at & (MAP - 1)] : NULL; break;
	case 0xE0: to = at < 0xE100 ? &board.list[at & (LIST - 1)] : NULL; break;
	default: break;
	}
	if (to && *to != data) {
		changes();
		*to = data;
	}
}

static uint8_t portIn(uint16_t port) {
	port &= 0xFF;
	if (port == SWITCHES1 && hw.voiced) {  // (that a bit of the switches is the second Z80's answer is a guess of MAME's)
		soundTo(nowTicks());
		return (uint8_t) ((*hw.port[SWITCHES1] & ~0x10u) | (board.answer & 1) << 4);
	}
	return port < PORTS ? (uint8_t) *hw.port[port] : 0;
}

static void portOut(uint16_t port, uint8_t data) {
	switch (port & 0xFF) {
	case 0x21: changes(), board.bank = data; break;
	case 0x22: changes(), board.across = data; break;
	case 0x23: changes(), board.down = data; break;
	case 0x24: board.cpu.irq = 0; break;
	case 0x27:
		soundTo(nowTicks());
		board.latch = data;
		board.second.nmi |= !board.sent;
		board.sent = 1;
		break;
	default: break;
	}
}

static void secondTaken(void) {
	board.second.irq = 0;
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) CPU_HERTZ * arcCpuPercent / 100, board.clock.base = HERTZ;
	board.secondClock.hertz = SOUND_HERTZ, board.secondClock.base = HERTZ;
	board.stepClock.hertz = CHIP_HERTZ, board.stepClock.base = (uint64_t) HERTZ * PSG_CLOCKS;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= HERTZ, board.secondClock.rest %= HERTZ, board.stepClock.rest %= board.stepClock.base;
	arcZ80Loaded(&board.cpu), arcZ80Loaded(&board.second);
	for (unsigned i = 0; i < CHIPS; i++) {
		psgLoaded(&board.psg[i]), arcStreamLoaded(&noises[i]);
	}
	if (hw.voiced) {
		arcDacLoaded(&board.dac, STEPS), msm5205Loaded(&board.voice), arcStreamLoaded(&spoken);
		board.tick = board.tick > 0 && board.tick <= TICKS_NIBBLE ? board.tick : TICKS_NIBBLE;
	}
	board.sent &= 1, board.half &= 1, board.pins &= 15, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.letters), arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

// Tiles of four bits a dot, a byte's lower half first
static bool tilesLoad(struct ArcTiles* tiles, const char* tag, unsigned size) {
	const struct ArcMemory* const from = arcMemory(tag);
	if (!from) {
		return false;
	}
	struct ArcLayout l = { .width = (uint8_t) size, .height = (uint8_t) size, .planes = 4, .count = from->size / (size * size / 2), .step = size * size * 4 };
	for (unsigned i = 0; i < 4; i++) {
		l.plane[i] = i;
	}
	for (unsigned i = 0; i < size; i++) {
		l.x[i] = (i ^ 1) * 4, l.y[i] = i * size * 4;
	}
	return arcTilesLoad(tiles, from, &l);
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "SYSTEM", "DSWA", "DSWB" };
	static const uint8_t three[8] = { 0x00, 0x21, 0x47, 0x68, 0x97, 0xB8, 0xDE, 0xFF }, two[4] = { 0x00, 0x51, 0xAE, 0xFF };  // (1 K, 470 and 220 ohms: a guess)
	const struct ArcMemory *const program = arcMemory("maincpu"), *const second = arcMemory("audiocpu"), *const proms = arcMemory("proms");
	memset(&hw, 0, sizeof(hw));
	hw.voiced = !strcmp(arcGame.set->machine, "dacholer");
	bool const other = !strcmp(arcGame.set->machine, "itaten");
	bool const good = (hw.voiced || other) && program && program->size >= (other ? 0xA000u : 0x8000u) && second && second->size >= (other ? 0x3000u : 0x6000u) && proms
		&& proms->size >= 32;
	if (!good || !tilesLoad(&hw.letters, "gfx1", 8) || !tilesLoad(&hw.tiles, "gfx2", 8) || !tilesLoad(&hw.bodies, "gfx3", 16)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	for (unsigned i = 0; i < 32; i++) {
		unsigned const c = proms->data[i];
		hw.colors[i] = (uint32_t) three[c & 7] << 16 | (uint32_t) three[c >> 3 & 7] << 8 | two[c >> 6];
	}
	for (unsigned i = 0; i < 16; i++) {
		hw.letterPens[i] = i ? (uint16_t) i : (uint16_t) ARC_CLEAR, hw.bodyPens[i] = i ? (uint16_t) (i | 16) : (uint16_t) ARC_CLEAR;
		hw.backPens[i] = (uint16_t) (other ? i : i | 16);
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	memset(&bus, 0, sizeof(bus)), memset(&secondBus, 0, sizeof(secondBus));
	bus.readOther = nothing, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut;
	arcZ80Map(&bus, 0x0000, other ? 0x9FFF : 0x7FFF, program->data, NULL);
	if (other) {
		arcZ80Map(&bus, 0xA000, 0xB7FF, board.work2, board.work2);
	} else {
		arcZ80Map(&bus, 0x8800, 0x97FF, board.work, board.work);
	}
	arcZ80Map(&bus, 0xC000, 0xC3FF, board.back, NULL), arcZ80Map(&bus, 0xC400, 0xC7FF, board.back, NULL);
	arcZ80Map(&bus, 0xD000, 0xD3FF, board.letters, NULL);
	arcZ80Map(&bus, 0xE000, 0xE0FF, board.list, NULL);
	secondBus.readOther = nothing, secondBus.writeOther = nowhere, secondBus.in = secondIn, secondBus.out = secondOut, secondBus.acknowledge = secondTaken;
	arcZ80Map(&secondBus, 0x0000, other ? 0x2FFF : 0x5FFF, second->data, NULL);
	arcZ80Map(&secondBus, other ? 0xE000 : 0xD000, 0xE7FF, board.secondWork + (other ? 0x1000 : 0), board.secondWork + (other ? 0x1000 : 0));

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.soundRate = (double) CHIP_HERTZ / PSG_CLOCKS / STEPS;
	arcWatched[0] = (struct ArcWork) { board.work, WORK, 0x8800 };
	arcWatched[1] = (struct ArcWork) { board.work2, WORK2, 0xA000 };
	arcWatched[2] = (struct ArcWork) { board.back, MAP, 0xC000 };
	arcWatched[3] = (struct ArcWork) { board.letters, MAP, 0xD000 };
	arcWatched[4] = (struct ArcWork) { board.list, LIST, 0xE000 };
	arcWork = arcWatched[other];
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned i = 0; i < CHIPS; i++) {
		arcStreamPart(&noises[i]);
	}
	if (hw.voiced) {
		arcStreamPart(&spoken);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu), arcZ80Power(&board.second);
	board.cpu.event = board.second.event = INT64_MAX, board.cpu.vector = board.second.vector = 0xFF;
	for (unsigned i = 0; i < CHIPS; i++) {
		psgPower(&board.psg[i]);
		arcStreamSet(&noises[i], arcOutput.soundRate, arcOutput.soundRate, 0.15 * 0.5);
	}
	arcDacPower(&board.dac), msm5205Reset(&board.voice);
	arcStreamSet(&spoken, arcOutput.soundRate, arcOutput.soundRate, 0.30 * 8);
	board.tick = TICKS_NIBBLE;
	board.late = arcMameLike;        // (MAME's screens start at a blank that nobody is told of)
}

// From one blank's start to the next
static void frame(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	clocksSet();
	drawn = 0;
	board.cpu.irq |= !board.late;
	if (board.plays == 1 && !board.late) {
		board.second.irq = 1, board.second.vector = MUSIC;
	}
	board.late = 0;
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	soundTo(TICKS_FRAME);
	drawTo(HEIGHT);

	int64_t const end = arcCycles(&board.stepClock, TICKS_FRAME);
	for (unsigned i = 0; i < CHIPS; i++) {
		psgTo(&board.psg[i], &wiring, end, &noises[i]);
	}
	unsigned const n = noises[0].count - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	int64_t const steps = arcClockFrame(&board.stepClock, TICKS_FRAME);
	for (unsigned i = 0; i < CHIPS; i++) {
		arcStreamMix(&noises[i], sums, n);
		psgFrame(&board.psg[i], steps);
	}
	if (hw.voiced) {
		arcDacTo(&board.dac, STEPS, end, &spoken);
		arcStreamMix(&spoken, sums, n);
		arcDacFrame(&board.dac, steps);
		board.tick -= TICKS_FRAME;
	}
	arcSoundFinish(sums, n);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.second, arcClockFrame(&board.secondClock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard dacholerBoard = { "Nichibutsu's dacholer and itaten", load, unload, power, frame, mode };
