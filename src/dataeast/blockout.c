/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's technos/blockout.cpp (BSD-3-Clause). */

// A 68000 board of Technos that has no tiles: two pictures of a byte a dot, one in front of the other, and one of a bit a dot in front of both. A Z80
// with a YM2151 and an MSM6295 plays the sound.

#include "blockout.h"

#include <stdio.h>
#include <string.h>

#include "../slices.h"
#include "decosound.h"

enum {
	CRYSTAL = 28000000, HERTZ = 10000000, YM_HERTZ = 3579545, OKI_HERTZ = 1056000,
	LINES = 272, TICKS_LINE = 448 * 4, TICKS_FRAME = LINES * TICKS_LINE,
	TOP = 10, WIDTH = 320, HEIGHT = 240, BOTTOM = TOP + HEIGHT, STRIDE = 512,
	PICTURES = 0x40000, WORK = 0xC000, WORK_AT = 0x1D4000, OTHER_WORK_AT = 0x1F4000, OVERLAY = 0x8000, SPARE = 0x18000,
	COLORS = 0x200, COLORS_AT = 0x280200,
	BLANK = 1, START = 2,          // what asks for an interrupt
};
enum Port { P1, P2, SYSTEM, DSW1, DSW2, PORTS };

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	uint16_t pictures[PICTURES / 2], ram[WORK / 2], otherRam[WORK / 2], overlay[(OVERLAY + SPARE) / 2], colors[COLORS];
	uint16_t front;                // the color of the picture of bits
	uint8_t asks, late;
	uint8_t spare[4];
} board;
static struct {
	const uint32_t* port[PORTS];
} hw;
static struct Arc68kBus bus;

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

static void ask(void) {
	arc68kIrq(&board.cpu, board.asks & BLANK ? 6 : board.asks & START ? 5 : 0);
}

static uint16_t readOther(uint32_t a, uint16_t mask) {
	(void) mask;
	unsigned const n = (a - 0x100000) >> 1, color = (a - COLORS_AT) >> 1;
	return n < PORTS ? (uint16_t) *hw.port[n] : color < COLORS ? board.colors[color] : 0;
}

static void writeOther(uint32_t a, uint16_t data, uint16_t mask) {
	unsigned const color = (a - COLORS_AT) >> 1;
	if (color < COLORS) {
		board.colors[color] = (uint16_t) ((board.colors[color] & ~mask) | (data & mask));
		return;
	}
	switch (a & ~1u) {
	case 0x100010: board.asks &= (uint8_t) ~BLANK; ask(); break;
	case 0x100012: board.asks &= (uint8_t) ~START; ask(); break;
	case 0x100014:
		if (mask & 0xFF) {
			decoSoundLatch(nowTicks(), (uint8_t) data);
		}
		break;
	case 0x280002: board.front = (uint16_t) ((board.front & ~mask) | (data & mask)); break;
	default: break;
	}
}

static uint32_t hue(uint32_t c) {
	static const uint8_t part[16] = { 0x00, 0x0E, 0x1F, 0x2D, 0x43, 0x51, 0x62, 0x70, 0x8F, 0x9D, 0xAE, 0xBC, 0xD2, 0xE0, 0xF1, 0xFF };
	return (uint32_t) part[c & 15] << 16 | (uint32_t) part[c >> 4 & 15] << 8 | part[c >> 8 & 15];
}

static void draw(void) {
	if (arcPictureSkipped) {
		return;
	}
	uint32_t hues[COLORS];
	uint32_t const front = hue(board.front);
	for (unsigned i = 0; i < COLORS; i++) {
		hues[i] = hue(board.colors[i]);
	}
	for (unsigned y = 0; y < HEIGHT; y++) {
		unsigned const line = y + TOP;
		uint32_t* const out = arcPicture + y * WIDTH;
		const uint16_t *const near = board.pictures + line * STRIDE / 2, *const far = near + PICTURES / 4, *const bits = board.overlay + line * STRIDE / 8;
		for (unsigned x = 0; x < WIDTH; x++) {
			unsigned const shift = x & 1 ? 0 : 8;
			uint8_t const one = (uint8_t) (near[x >> 1] >> shift), other = (uint8_t) (far[x >> 1] >> shift);
			out[x] = bits[x >> 3] >> (7 - x % 8) & 1 ? front : hues[one ? one : 0x100u | other];
		}
	}
}

static const struct DecoPlace places[] = { { 0x8800, 0x8801, DECO_OPM }, { 0x9800, 0x9800, DECO_OKI }, { 0xA000, 0xA000, DECO_LATCH } };
static const struct DecoSound sounds = { .cpu = DECO_Z80, .hertz = YM_HERTZ, .opm = YM_HERTZ, .oki = { OKI_HERTZ }, .latchNmi = true, .opmAsks = true, .stereo = true,
	.ramFrom = 0x8000, .ramSize = 0x800, .places = places, .count = sizeof(places) / sizeof(places[0]), .opmGain = 0.60, .okiGain = { 0.50 } };

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) HERTZ * arcCpuPercent / 100, board.clock.base = CRYSTAL;
}

static void stateLoaded(void) {
	arc68kLoaded(&board.cpu);
	clocksSet();
	board.clock.rest %= board.clock.base;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "SYSTEM", "DSW1", "DSW2" };
	const struct ArcMemory *const program = arcMemory("maincpu"), *const player = arcMemory("audiocpu"), *const samples = arcMemory("oki");
	if (!program || program->size < 0x40000 || !player || player->size < 0x8000 || !samples) {
		snprintf(problem, size, "the set lacks a ROM");
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	arcWordsToHost(program->data, program->size);
	if (!strncmp(arcGame.wiredAs->name, "agress", 6)) {
		// Its first instruction sets the trace bit too, which leads into its routine for errors; what keeps the board from that isn't known.
		uint16_t* const status = (uint16_t*) (void*) (program->data + 0x82);
		*status &= 0x7FFF;
	}
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arc68kMap(&bus, 0x000000, 0x03FFFF, program->data, NULL);
	arc68kMap(&bus, 0x180000, 0x180000 + PICTURES - 1, board.pictures, board.pictures);
	arc68kMap(&bus, WORK_AT, WORK_AT + WORK - 1, board.ram, board.ram);
	arc68kMap(&bus, OTHER_WORK_AT, OTHER_WORK_AT + WORK - 1, board.otherRam, board.otherRam);
	arc68kMap(&bus, 0x200000, 0x200000 + OVERLAY + SPARE - 1, board.overlay, board.overlay);

	struct DecoSound sound = sounds;
	sound.program = player->data, sound.samples[0] = samples;
	decoSoundLoad(&sound, CRYSTAL);
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = (double) CRYSTAL / TICKS_FRAME;
	arcWork = arcWatched[0] = (struct ArcWork) { ARC_BIG(board.ram), WORK, WORK_AT };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) board.otherRam, WORK, OTHER_WORK_AT };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.pictures, PICTURES, 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) board.overlay, OVERLAY, 0 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc68kPower(&board.cpu, &bus);
	decoSoundPower();
	board.late = arcMameLike;  // (MAME's counter of lines starts with the first picture, after the blank that it begins in)
}

// From one blank's start to the next
static void frame(void) {
	clocksSet();
	for (unsigned i = 0; i < LINES; i++) {
		unsigned const line = (i + BOTTOM) % LINES;
		if (line == 0 || (line == BOTTOM && !board.late)) {
			board.asks |= line ? BLANK : START;
			ask();
		}
		uint64_t const to = (uint64_t) (i + 1) * TICKS_LINE;
		arc68kRun(&board.cpu, &bus, cyclesBefore(&board.clock, to, CRYSTAL / 4));
		decoSoundTo(to);
	}
	board.late = 0;
	draw();
	static int32_t sums[2 * ARC_SOUND_MAX];
	arcSoundFinish(sums, decoSoundFrame(TICKS_FRAME, sums));
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
}

static void mode(void) {
}

const struct ArcBoard blockoutBoard = { "Technos' board of pictures in RAM", load, unload, power, frame, mode };
