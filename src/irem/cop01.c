/* Copyright (c) Carlos A. Lozano
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nichibutsu/cop01.cpp (BSD-3-Clause). */

// Nichibutsu's CS and MG boards of 1985 and 1986: a Z80, a map of 8x8 tiles that moves and one of letters that doesn't, and 64 sprites, which some of the
// map's colors cover. A second Z80 has three AY-3-8910s, or on the later board a YM3526 and a 1412M2 that plays samples out of its own ROM.

#include "cop01.h"
#include "../dac.h"
#include "../psg.h"
#include "../ym3526.h"
#include "nb1412.h"
#include "ncbcolors.h"

#include <stdio.h>
#include <string.h>

enum {
	LINE = 1000, LINES = 256, HERTZ = 60 * LINES * LINE,  // (60 Hz and 256 lines are MAME's guess)
	TICKS_FRAME = LINE * LINES, BLANK = 240, TOP = 16, WIDTH = 256, HEIGHT = 224,
	MAIN_HERTZ = 6000000, SOUND_HERTZ = 2500000, PSG_HERTZ = 1250000 / PSG_CLOCKS, CHIP_HERTZ = 4000000,
	PSGS = 3, PSG_STEPS = 3, DAC_STEPS = 64,
	WORK = 0x1000, MAP = 0x1000, LIST = 0x100, TEXT = 0x400, SOUND_RAM = 0x800,
	PENS_MAP = 0xC0, PENS_BODY = 0x80,
};
#define PSG_RATE ((double) PSG_HERTZ / PSG_STEPS)
#define DAC_RATE ((double) CHIP_HERTZ / DAC_STEPS)
enum Port { PLAYER1, PLAYER2, SYSTEM, SWITCHES1, SWITCHES2, AREA, PORTS };
enum View { TURNED = 4, BODY_BANK = 0x30 };  // bits of the first of the picture's registers

static struct {
	struct ArcZ80 cpu, sound;
	struct ArcClock clock, soundClock, psgClock, chipClock;
	struct Psg psg[PSGS];
	struct Ym3526 opl;
	struct Nb1412 chip;
	struct ArcDac dac;
	uint8_t view[4];
	uint8_t latch, flop, clear;              // what the main Z80 said; a flip-flop that the picture's lines set, and what an AY's port holds it at
	uint8_t late;
	uint8_t work[WORK], map[MAP], list[LIST], text[TEXT], soundRam[SOUND_RAM];
} board;
static struct {
	const uint32_t* port[PORTS];
	const struct ArcMemory* samples;         // the 1412M2's ROM: only on the later board
	struct ArcTiles letters, tiles, bodies;
	uint32_t colors[NCB_COLORS];
	uint16_t letterPens[16], pens[8][16], above[8][16], bodyPens[16][16];
} hw;
static struct ArcZ80Bus bus, soundBus;
static uint16_t dots[HEIGHT * WIDTH];
static struct ArcStream noises[PSGS], fm, voice;

// --- Drawing ---

static bool front;                           // the tiles' colors that cover the sprites are being drawn

static struct ArcCell mapCell(unsigned column, unsigned row) {
	static const uint16_t none[16] = { [0 ... 15] = ARC_CLEAR };
	unsigned const at = row * 64 + column, how = board.map[at + 0x800], color = how >> 2 & 7;
	bool const covers = (how & 0x90) == 0x80;  // (bit 4 picks colors that never do)
	return (struct ArcCell) { board.map[at] | (how & 3) << 8, !front ? hw.pens[color] : covers ? hw.above[color] : none, false, false };
}

static struct ArcCell textCell(unsigned column, unsigned row) {
	return (struct ArcCell) { board.text[row * 32 + column], hw.letterPens, false, false };
}

static void bodiesDraw(struct ArcCanvas* c) {
	bool const turned = board.view[0] & TURNED;
	for (const uint8_t* s = board.list; s < board.list + LIST; s += 4) {
		unsigned const tile = s[1] + (s[1] & 0x80 ? (board.view[0] & BODY_BANK) << 3 : 0);
		bool const flipX = s[2] & 4, flipY = s[2] & 8;
		int const x = s[3] - 0x80 + (s[2] & 1 ? 256 : 0), y = 240 - s[0];
		arcDraw(c, &hw.bodies, tile, hw.bodyPens[s[2] >> 4], flipX != turned, flipY != turned, turned ? 240 - x : x, (turned ? 240 - y : y) - TOP);
	}
}

static void draw(void) {
	struct ArcCanvas c = { .dots = dots, .width = WIDTH, .height = HEIGHT };
	bool const turned = board.view[0] & TURNED;
	unsigned const x = board.view[1] | (board.view[2] & 1) << 8;
	arcCanvasStart(&c, 0);
	front = false, arcMap(&c, &hw.tiles, 64, 32, x, board.view[3] + TOP, turned, turned, mapCell);
	bodiesDraw(&c);
	front = true, arcMap(&c, &hw.tiles, 64, 32, x, board.view[3] + TOP, turned, turned, mapCell);
	arcMap(&c, &hw.letters, 32, 32, 0, TOP, turned, turned, textCell);
	arcCanvasShow(&c, 0, 0, hw.colors);
}

// --- Sound ---

static uint64_t soundNow(void) {
	return arcTicks(&board.soundClock, arcZ80Now());
}

static uint8_t nothing(uint16_t at) {
	(void) at;
	return 0;
}

static void psgPins(unsigned port, uint8_t data) {
	if (port) {
		board.clear = data & 1, board.flop &= board.clear;
	}
}

static const struct PsgWiring wirings[PSGS] = { { .steps = PSG_STEPS, .out = psgPins }, { .steps = PSG_STEPS }, { .steps = PSG_STEPS } };

static void samplesNext(void) {
	int64_t const next = nb1412Next(&board.chip);
	board.sound.event = next == INT64_MAX ? next : arcCycles(&board.soundClock, arcTicks(&board.chipClock, next)) + 1;
}

static void samplesDue(int64_t now) {
	int64_t const until = arcCycles(&board.chipClock, arcTicks(&board.soundClock, now));
	for (int64_t next = nb1412Next(&board.chip); next <= until; next = nb1412Next(&board.chip)) {
		uint8_t level;
		if (nb1412Due(&board.chip, hw.samples, next, &level)) {
			arcDacTo(&board.dac, DAC_STEPS, next, &voice);
			arcDacWrite(&board.dac, level);
		}
	}
	samplesNext();
}

static uint8_t soundRead(uint16_t address) {
	if (address == 0x8000) {
		board.sound.irq = 0;
	}
	return 0;
}

static void soundWrite(uint16_t address, uint8_t data) {
	(void) data;
	if (address == 0x8000) {
		board.sound.irq = 0;
	}
}

static uint8_t soundIn(uint16_t port) {
	unsigned const at = port & 0xFF;
	if (at == 6) {
		return (uint8_t) (board.latch << 1 | (hw.samples ? 0 : board.flop));
	}
	return at == 3 && hw.samples ? nb1412Read(&board.chip, hw.samples) : 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	unsigned const at = port & 0xFF, n = at >> 1;
	uint64_t const now = soundNow();
	if (!hw.samples) {
		if (n < PSGS && at & 1) {
			psgTo(&board.psg[n], &wirings[n], arcCycles(&board.psgClock, now), &noises[n]);
			psgWrite(&board.psg[n], &wirings[n], data);
		} else if (n < PSGS) {
			psgAddress(&board.psg[n], data);
		}
		return;
	}
	int64_t const clock = arcCycles(&board.chipClock, now);
	switch (at) {
	case 0: case 1:
		ym3526To(&board.opl, clock, &fm);
		ym3526Write(&board.opl, at, data);
		break;
	case 2: nb1412Select(&board.chip, data); break;
	case 3:
		nb1412Write(&board.chip, data, clock);
		samplesNext();
		break;
	default: break;
	}
}

static void soundTo(uint64_t ticks) {
	arcZ80Run(&board.sound, &soundBus, arcCycles(&board.soundClock, ticks));
}

// --- The main Z80's bus ---

static void writeOther(uint16_t address, uint8_t data) {
	if (address >= 0xE000 && address < 0xE100) {
		board.list[address & 0xFF] = data;
	} else if (address >= 0xF000 && address < 0xF400) {
		board.text[address & 0x3FF] = data;
	}
}

static uint8_t portIn(uint16_t port) {
	unsigned const at = port & 0xFF, area = *hw.port[AREA];
	unsigned const data = at < AREA ? *hw.port[at] : 0;
	if (hw.samples && at == SWITCHES1) {      // (mightguy's three switches for the area to begin in are part of two others)
		return (uint8_t) ((data & 0x7F) | (area & 4) << 5);
	}
	return (uint8_t) (hw.samples && at == SWITCHES2 ? (data & 0x3F) | (area & 3) << 6 : data);
}

static void portOut(uint16_t port, uint8_t data) {
	unsigned const at = port & 0xFF;
	if (at >= 0x40 && at < 0x44) {
		board.view[at & 3] = data;
	} else if (at == 0x44) {
		soundTo(arcTicks(&board.clock, arcZ80Now()));
		board.latch = data, board.sound.irq = 1;
	} else if (at == 0x45) {
		board.cpu.irq = 0;
	}
}

// --- Loading ---

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) MAIN_HERTZ * arcCpuPercent / 100, board.soundClock.hertz = SOUND_HERTZ;
	board.psgClock.hertz = PSG_HERTZ, board.chipClock.hertz = CHIP_HERTZ;
	board.clock.base = board.soundClock.base = board.psgClock.base = board.chipClock.base = HERTZ;
}

static void stateLoaded(void) {
	clocksSet();
	board.clock.rest %= HERTZ, board.soundClock.rest %= HERTZ, board.psgClock.rest %= HERTZ, board.chipClock.rest %= HERTZ;
	arcZ80Loaded(&board.cpu), arcZ80Loaded(&board.sound);
	for (unsigned i = 0; i < PSGS && !hw.samples; i++) {
		psgLoaded(&board.psg[i]);
		arcStreamLoaded(&noises[i]);
	}
	if (hw.samples) {
		ym3526Loaded(&board.opl);
		nb1412Loaded(&board.chip);
		arcDacLoaded(&board.dac, DAC_STEPS);
		arcStreamLoaded(&fm), arcStreamLoaded(&voice);
	}
	board.flop &= 1, board.clear &= 1, board.late &= 1;
}

static void unload(void) {
	arcTilesFree(&hw.letters), arcTilesFree(&hw.tiles), arcTilesFree(&hw.bodies);
	memset(&hw, 0, sizeof(hw));
}

static void pensLoad(const uint8_t* lookup) {
	for (unsigned i = 0; i < 16; i++) {
		hw.letterPens[i] = i == 15 ? ARC_CLEAR : (uint16_t) i;
	}
	for (unsigned i = 0; i < 128; i++) {
		unsigned const dot = i & 15, pen = PENS_MAP | (i & 0x30) | (lookup[(i & 0x40) >> 2 | dot] & 15);
		hw.pens[i >> 4][dot] = (uint16_t) pen, hw.above[i >> 4][dot] = dot < 12 ? ARC_CLEAR : (uint16_t) pen;
	}
	for (unsigned i = 0; i < 256; i++) {
		unsigned const color = lookup[0x100 + i] & 15;
		hw.bodyPens[i >> 4][i & 15] = color == 15 ? ARC_CLEAR : (uint16_t) (PENS_BODY | color);
	}
}

static bool load(char* problem, size_t size) {
	static const char* const tags[PORTS] = { "P1", "P2", "SYSTEM", "DSW1", "DSW2", "FAKE" };
	static const uint8_t order[4] = { 3, 2, 1, 0 };
	const char* const machine = arcGame.set->machine;
	const struct ArcMemory *const program = arcMemory("maincpu"), *const sound = arcMemory("audiocpu"), *const proms = arcMemory("proms");
	bool const later = !strcmp(machine, "mightguy");
	memset(&hw, 0, sizeof(hw));
	hw.samples = later ? arcMemory("prot_chip") : NULL;
	if ((!later && strcmp(machine, "cop01")) || !program || program->size < 0xC000 || !sound || sound->size < 0x8000 || !proms || proms->size < 0x500
			|| (later && (!hw.samples || !hw.samples->size || hw.samples->size & (hw.samples->size - 1)))
			|| !ncbTiles(&hw.letters, "chars", 8) || !ncbTiles(&hw.tiles, "tiles", 8) || !ncbBodies(&hw.bodies, "sprites", order)) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", machine);
		return false;
	}
	ncbColors(proms->data, hw.colors);
	pensLoad(proms->data + NCB_LOOKUP);
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = nothing, bus.writeOther = writeOther, bus.in = portIn, bus.out = portOut;
	arcZ80Map(&bus, 0x0000, 0xBFFF, program->data, NULL);
	arcZ80Map(&bus, 0xC000, 0xCFFF, board.work, board.work);
	arcZ80Map(&bus, 0xD000, 0xDFFF, board.map, board.map);
	memset(&soundBus, 0, sizeof(soundBus));
	soundBus.readOther = soundRead, soundBus.writeOther = soundWrite, soundBus.in = soundIn, soundBus.out = soundOut, soundBus.event = samplesDue;
	arcZ80Map(&soundBus, 0x0000, 0x7FFF, sound->data, NULL);
	arcZ80Map(&soundBus, 0xC000, 0xC7FF, board.soundRam, board.soundRam);

	arcOutput.width = WIDTH, arcOutput.height = HEIGHT;
	arcOutput.frameRate = (double) HERTZ / TICKS_FRAME, arcOutput.aspect = 4.0 / 3.0, arcOutput.soundRate = later ? DAC_RATE : PSG_RATE;
	arcWork = arcWatched[0] = (struct ArcWork) { board.work, WORK, 0xC000 };
	arcWatched[1] = (struct ArcWork) { board.map, MAP, 0xD000 };
	arcWatched[2] = (struct ArcWork) { board.list, LIST, 0xE000 };
	arcWatched[3] = (struct ArcWork) { board.text, TEXT, 0xF000 };
	arcStatePart(&board, sizeof(board), stateLoaded);
	for (unsigned i = 0; i < PSGS && !later; i++) {
		arcStreamPart(&noises[i]);
	}
	if (later) {
		arcStreamPart(&fm), arcStreamPart(&voice);
	}
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arcZ80Power(&board.cpu), arcZ80Power(&board.sound);
	board.cpu.vector = board.sound.vector = 0xFF, board.cpu.event = board.sound.event = INT64_MAX;
	for (unsigned i = 0; i < PSGS; i++) {
		psgPower(&board.psg[i]);
		arcStreamSet(&noises[i], PSG_RATE, PSG_RATE, 0.125);
	}
	ym3526Power(&board.opl);
	nb1412Power(&board.chip);
	arcDacPower(&board.dac);
	arcStreamSet(&fm, (double) CHIP_HERTZ / YM3526_SAMPLE, DAC_RATE, 1.0);
	arcStreamSet(&voice, DAC_RATE, DAC_RATE, 0.5);
	board.late = arcMameLike;                // (MAME's screens start at a blank that nobody is told of)
}

static void mix(void) {
	static int32_t sums[2 * ARC_SOUND_MAX];
	for (unsigned i = 0; i < PSGS && !hw.samples; i++) {
		psgTo(&board.psg[i], &wirings[i], arcCycles(&board.psgClock, TICKS_FRAME), &noises[i]);
	}
	if (hw.samples) {
		int64_t const end = arcCycles(&board.chipClock, TICKS_FRAME);
		ym3526To(&board.opl, end, &fm);
		arcDacTo(&board.dac, DAC_STEPS, end, &voice);
	}
	unsigned const n = (hw.samples ? voice.count : noises[0].count) - 1;
	memset(sums, 0, 2 * n * sizeof(sums[0]));
	if (hw.samples) {
		arcStreamMix(&fm, sums, n), arcStreamMix(&voice, sums, n);
	}
	for (unsigned i = 0; i < PSGS && !hw.samples; i++) {
		arcStreamMix(&noises[i], sums, n);
	}
	arcSoundFinish(sums, n);
}

// From one blank's start to the next
static void frame(void) {
	static const uint16_t sets[2] = { LINES - BLANK + 64, LINES - BLANK + 192 };  // the lines at which the flip-flop is set, from the blank on
	clocksSet();
	board.cpu.irq |= !board.late;
	board.late = 0;
	for (unsigned i = 0; i < 2; i++) {
		arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, sets[i] * LINE));
		soundTo(sets[i] * LINE);
		board.flop = board.clear;
	}
	arcZ80Run(&board.cpu, &bus, arcCycles(&board.clock, TICKS_FRAME));
	soundTo(TICKS_FRAME);
	draw();
	mix();
	int64_t const steps = arcClockFrame(&board.psgClock, TICKS_FRAME), clocks = arcClockFrame(&board.chipClock, TICKS_FRAME);
	arcZ80Frame(&board.cpu, arcClockFrame(&board.clock, TICKS_FRAME));
	arcZ80Frame(&board.sound, arcClockFrame(&board.soundClock, TICKS_FRAME));
	for (unsigned i = 0; i < PSGS && !hw.samples; i++) {
		psgFrame(&board.psg[i], steps);
	}
	if (hw.samples) {
		ym3526Frame(&board.opl, clocks), nb1412Frame(&board.chip, clocks), arcDacFrame(&board.dac, clocks);
		samplesNext();
	}
}

static void mode(void) {
}

const struct ArcBoard cop01Board = { "Nichibutsu's CS and MG", load, unload, power, frame, mode };
