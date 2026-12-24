/* Copyright (c) Nicola Salmoria, Couriersud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/gyruss.cpp (BSD-3-Clause). */

#include "gyruss.h"
#include "layers.h"
#include "small.h"

#include <string.h>

// 18.432 MHz for the picture and its processors, 14.31818 MHz for the sound. A map of 32 x 32 tiles and 48 sprites of 8 x 16 dots, whose list the
// KONAMI-1 changes while the picture is drawn.
enum { MAIN_HERTZ = 3072000, SPRITE_HERTZ = 1536000, SOUND_HERTZ = 3579545, SPEECH_HERTZ = 8000000 };
enum { DOTS = 396, LINES = 256, FIRST = 16, BLANK = 240, TURN_X = 248, TURN_Y = 240 };
enum { MAIN, SPRITE, SOUND, SPEECH };                 // processors
enum { SYSTEM, P1, P2, DSW1, DSW2, DSW3 };            // ports
enum { ASKS, TURNS = 5 };                             // the main program's switches
enum { SPRITES_ASK, LATCH, LATCH_2 };                 // small.registers
enum { HOW = 0x0000, NUMBERS = 0x0400, OTHERS = 0x0800, SHARED = 0x1800, SPRITE_RAM = 0x2000, LIST = 0x2040, SOUND_RAM = 0x2800, RAM_ALL = 0x2C00 };
enum { LIST_SIZE = 0xC0, PSGS = 5 };

static struct {
	struct ArcTiles tiles, sprites[2];                // the two halves of a square of 16 x 16
	uint16_t tilePens[16][16], spritePens[16][16];
} hw;

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites[0]);
	arcTilesFree(&hw.sprites[1]);
	memset(&hw, 0, sizeof(hw));
}

static void turned(void) {
	smallHw.turnX = smallHw.turnY = smallIsOn(TURNS);
}

// --- The game's Z80 ---

static uint8_t mainRead(uint16_t at) {
	switch (at) {
	case 0xC000: return smallPort(DSW2);
	case 0xC080: return smallPort(SYSTEM);
	case 0xC0A0: return smallPort(P1);
	case 0xC0C0: return smallPort(P2);
	case 0xC0E0: return smallPort(DSW1);
	case 0xC100: return smallPort(DSW3);
	default: return 0;
	}
}

static void mainWrite(uint16_t at, uint8_t data) {
	if (at == 0xC080) {
		smallTo(SOUND);
		smallIrqOnce(SOUND);
	} else if (at == 0xC100) {
		smallTo(SOUND);
		small.registers[LATCH] = data;
	} else if (at >= 0xC180 && at < 0xC188 && smallSwitch(at & 7, data)) {
		if ((at & 7) == ASKS && !(data & 1)) {
			smallNmi(MAIN, false);
		}
		turned();
	}
}

// --- The sprites' KONAMI-1 ---

static uint8_t spriteRead(uint16_t at) {
	return at == 0x0000 ? (uint8_t) smallLine() : 0;
}

static void spriteWrite(uint16_t at, uint8_t data) {
	if (at >> 8 == 0x40) {
		if (at >= 0x4040) {
			smallDraw();
		}
		small.ram[SPRITE_RAM + (at & 0xFF)] = data;
	} else if (at == 0x2000) {
		small.registers[SPRITES_ASK] = data & 1;
		if (!(data & 1)) {
			smallIrq(SPRITE, false);
		}
	}
}

// --- The sound ---

static uint8_t soundRead(uint16_t at) {
	return at == 0x8000 ? small.registers[LATCH] : 0;
}

static uint8_t soundIn(uint16_t port) {
	unsigned const n = port & 0xFF;
	return n < 4 * PSGS && (n & 3) == 1 ? smallSoundRead(n >> 2, 1) : 0;
}

static void soundOut(uint16_t port, uint8_t data) {
	unsigned const n = port & 0xFF;
	if (n < 4 * PSGS) {
		if (!(n & 1)) {
			smallSoundWrite(n >> 2, n >> 1 & 1, data);
		}
	} else if (n == 0x14) {
		smallTo(SPEECH);
		smallIrq(SPEECH, true);
	} else if (n == 0x18) {
		smallTo(SPEECH);
		small.registers[LATCH_2] = data;
	}
}

static uint8_t timerIn(unsigned port) {
	// The clock divided by 1024, then by ten in a counter whose bits come out in another order
	static const uint8_t counter[10] = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x09, 0x0A, 0x0B, 0x0A, 0x0D };
	return port ? 0xFF : counter[smallCycles(SOUND) / 1024 % 10];
}

static void filters(unsigned first, uint8_t data) {   // two switches for each of a PSG's outputs
	for (int i = 0; i < 3; i++) {
		smallSoundNode(NODE((int) first + i), data >> 2 * i & 3);
	}
}

static void firstOut(unsigned port, uint8_t data) {
	if (port) {
		filters(21, data);
	}
}

static void secondOut(unsigned port, uint8_t data) {
	if (port) {
		filters(24, data);
	}
}

static uint8_t speechRead(uint16_t at) {
	(void) at;
	return small.registers[LATCH_2];
}

static void speechOut(uint16_t port, uint8_t data) {
	if (port == SMALL_P1) {
		smallSoundNode(NODE_16, data);
	} else if (port == SMALL_P2) {
		smallIrq(SPEECH, false);
	}
}

// The first PSG, the third and the fourth are heard on the right; the second, the fifth and the 8039's converter on the left
static const discrete_mixer_desc konami_right_mixer_desc =
	{DISC_MIXER_IS_RESISTOR,
	{RES_K(2.2), RES_K(2.2), RES_K(2.2), RES_K(3.3)/3, RES_K(3.3)/3 },
	{0,0,0,0,0,0},  // no variable resistors
	{0,0,0,0,0,0},  // no node capacitors
	0, 200,
	CAP_U(0.1),
	CAP_U(1),       // DC - Removal, not in schematics
	0, 1};
static const discrete_mixer_desc konami_left_mixer_desc =
	{DISC_MIXER_IS_RESISTOR,
	{RES_K(2.2), RES_K(2.2), RES_K(2.2), RES_K(3.3)/3, RES_K(4.7) },
	{0,0,0,0,0,0},  // no variable resistors
	{0,0,0,0,0,0},  // no node capacitors
	0, 200,
	CAP_U(0.1),
	CAP_U(1),       // DC - Removal, not in schematics
	0, 1};
enum { INSIDE = 356 };  // an AY-3-8910's own resistance, in ohms
DISCRETE_SOUND_START(mixer)
	// Chip 1 right
	DISCRETE_INPUTX_STREAM(NODE_01, 0, 1.0, 0)
	DISCRETE_INPUTX_STREAM(NODE_02, 1, 1.0, 0)
	DISCRETE_INPUTX_STREAM(NODE_03, 2, 1.0, 0)
	// Chip 2 left
	DISCRETE_INPUTX_STREAM(NODE_04, 3, 1.0, 0)
	DISCRETE_INPUTX_STREAM(NODE_05, 4, 1.0, 0)
	DISCRETE_INPUTX_STREAM(NODE_06, 5, 1.0, 0)
	// Chip 3 right: its outputs are tied together behind 3.3 k each, A/R + B/R + C/R = (A + B + C) / 3 * (1/(R/3))
	DISCRETE_INPUTX_STREAM(NODE_07, 6, 0.33, 0)
	DISCRETE_INPUTX_STREAM(NODE_08, 7, 0.33, 0)
	DISCRETE_INPUTX_STREAM(NODE_09, 8, 0.33, 0)
	// Chip 4 right
	DISCRETE_INPUTX_STREAM(NODE_10, 9, 0.33, 0)
	DISCRETE_INPUTX_STREAM(NODE_11, 10, 0.33, 0)
	DISCRETE_INPUTX_STREAM(NODE_12, 11, 0.33, 0)
	// Chip 5 left
	DISCRETE_INPUTX_STREAM(NODE_13, 12, 0.33, 0)
	DISCRETE_INPUTX_STREAM(NODE_14, 13, 0.33, 0)
	DISCRETE_INPUTX_STREAM(NODE_15, 14, 0.33, 0)
	// DAC left: 4 volts at its highest
	DISCRETE_INPUTX_DATA(NODE_16, 256.0 * 4.0 / 5.0, 0.0, 0.0)
	// Chip 1 filter switches
	DISCRETE_INPUT_DATA(NODE_21)
	DISCRETE_INPUT_DATA(NODE_22)
	DISCRETE_INPUT_DATA(NODE_23)
	// Chip 2 filter switches
	DISCRETE_INPUT_DATA(NODE_24)
	DISCRETE_INPUT_DATA(NODE_25)
	DISCRETE_INPUT_DATA(NODE_26)

	DISCRETE_RCFILTER_SW(NODE_31, 1, NODE_01, NODE_21, INSIDE+1000, CAP_U(0.047), CAP_U(0.22), 0, 0)
	DISCRETE_RCFILTER_SW(NODE_32, 1, NODE_02, NODE_22, INSIDE+1000, CAP_U(0.047), CAP_U(0.22), 0, 0)
	DISCRETE_RCFILTER_SW(NODE_33, 1, NODE_03, NODE_23, INSIDE+1000, CAP_U(0.047), CAP_U(0.22), 0, 0)

	DISCRETE_RCFILTER_SW(NODE_34, 1, NODE_04, NODE_24, INSIDE+1000, CAP_U(0.047), CAP_U(0.22), 0, 0)
	DISCRETE_RCFILTER_SW(NODE_35, 1, NODE_05, NODE_25, INSIDE+1000, CAP_U(0.047), CAP_U(0.22), 0, 0)
	DISCRETE_RCFILTER_SW(NODE_36, 1, NODE_06, NODE_26, INSIDE+1000, CAP_U(0.047), CAP_U(0.22), 0, 0)

	DISCRETE_ADDER3(NODE_40, 1, NODE_07, NODE_08, NODE_09)
	DISCRETE_ADDER3(NODE_41, 1, NODE_10, NODE_11, NODE_12)
	DISCRETE_ADDER3(NODE_42, 1, NODE_13, NODE_14, NODE_15)

	// right channel
	DISCRETE_MIXER5(NODE_50, 1, NODE_31, NODE_32, NODE_33, NODE_40, NODE_41, &konami_right_mixer_desc)
	// left channel
	DISCRETE_MIXER5(NODE_51, 1, NODE_34, NODE_35, NODE_36, NODE_42, NODE_16, &konami_left_mixer_desc)

	DISCRETE_OUTPUT(NODE_50, 11.0)
	DISCRETE_OUTPUT(NODE_51, 11.0)
DISCRETE_SOUND_END

static const struct SmallCircuit circuit = { mixer, 1.0, true };
#define PSG .kind = SMALL_S_PSG, .hertz = SOUND_HERTZ / 2, .gain = 1.0, .load = 3300
static const struct SmallChip chips[] = {
	{ PSG, .stream = 1, .out = firstOut }, { PSG, .stream = 4, .out = secondOut }, { PSG, .stream = 7, .in = timerIn }, { PSG, .stream = 10 },
	{ PSG, .stream = 13 }, { .kind = SMALL_S_END },
};

// --- The picture ---

static struct ArcCell cellAt(unsigned column, unsigned row, bool all) {
	const uint8_t* const map = small.ram + row * 32 + column;
	uint8_t const how = map[HOW];
	return (struct ArcCell) { map[NUMBERS] | (how & 0x20u) << 3, all || (how & 0x10) ? hw.tilePens[how & 15] : smallNothing, how & 0x40, how & 0x80 };
}

static struct ArcCell every(unsigned column, unsigned row) {
	return cellAt(column, row, true);
}

static struct ArcCell above(unsigned column, unsigned row) {  // what goes before the sprites
	return cellAt(column, row, false);
}

static void show(struct KonamiPicture* p) {
	const struct SmallLayer back = { &hw.tiles, 32, 32, every }, front = { &hw.tiles, 32, 32, above };
	bool const turn = smallHw.turnX;                  // (of the map only: the program puts its sprites elsewhere by itself)
	smallLayer(p, NULL, &back, 0, 0);
	for (const uint8_t* s = small.ram + LIST + LIST_SIZE - 4; s >= small.ram + LIST; s -= 4) {
		uint8_t const how = s[2];
		int const x = s[0], y = 241 - s[3];
		smallSprite(p, &hw.sprites[s[1] & 1], (how & 0x20u) << 2 | s[1] >> 1, hw.spritePens[how & 15], !(how & 0x40) != turn, (how & 0x80) != (turn ? 0x80 : 0),
			turn ? TURN_X - x : x, turn ? TURN_Y - y : y);
	}
	smallLayer(p, NULL, &front, 0, 0);
}

static void line(unsigned n) {
	if (n == BLANK) {
		if (smallIsOn(ASKS)) {
			smallNmi(MAIN, true);
		}
		if (small.registers[SPRITES_ASK]) {
			smallIrq(SPRITE, true);
		}
	}
}

// --- Loading ---

static bool boardLoad(void) {
	const struct ArcMemory* const proms = arcMemory("proms");
	const struct ArcMemory* const sprites = arcMemory("sprites");
	const uint8_t* const rom = smallRom(MAIN, 0, 0x8000);
	const uint8_t* const spriteRom = smallRom(SPRITE, 0xE000, 0x2000);
	const uint8_t* const sound = smallRom(SOUND, 0, 0x6000);
	uint8_t* const ram = small.ram;
	struct ArcLayout half = { .width = 8, .height = 16, .planes = 4, .count = 256, .step = 512, .plane = { 0x20004, 0x20000, 4, 0 } };
	for (unsigned i = 0; i < 16; i++) {
		half.y[i] = i % 8 * 8 + i / 8 * 256;
		if (i < 8) {
			half.x[i] = i % 4 + i / 4 * 64;
		}
	}
	if (!rom || !spriteRom || !sound || !proms || proms->size < 0x160 || !sprites || !arcTilesLoad(&hw.sprites[0], sprites, &half)
			|| !smallTilesFours(&hw.tiles, "tiles", 0, 0, 8, false)) {
		return false;
	}
	for (unsigned i = 0; i < 4; i++) {
		half.plane[i] += 0x80;
	}
	if (!arcTilesLoad(&hw.sprites[1], sprites, &half)) {
		return false;
	}
	smallColors332(proms->data, 32, 470);
	smallPens(hw.spritePens, proms->data + 0x20, 16, 16, 0, SMALL_CLEAR_DOT);
	smallPens(hw.tilePens, proms->data + 0x120, 16, 4, 0x10, SMALL_CLEAR_NONE);
	arcWatched[0] = (struct ArcWork) { ram + HOW, 0x400, 0 };
	arcWatched[1] = (struct ArcWork) { ram + NUMBERS, 0x400, 0 };
	arcWatched[2] = (struct ArcWork) { ram + LIST, LIST_SIZE, 0 };
	arcWatched[3] = (struct ArcWork) { ram + SHARED, 0x800, 0 };
	smallMap(MAIN, 0x0000, 0x7FFF, rom, NULL);
	smallMap(MAIN, 0x8000, 0x87FF, ram, ram);
	smallMap(MAIN, 0x9000, 0x9FFF, ram + OTHERS, ram + OTHERS);
	smallMap(MAIN, 0xA000, 0xA7FF, ram + SHARED, ram + SHARED);
	smallMap(SPRITE, 0x4000, 0x40FF, ram + SPRITE_RAM, NULL);
	smallMap(SPRITE, 0x4100, 0x47FF, ram + SPRITE_RAM + 0x100, ram + SPRITE_RAM + 0x100);
	smallMap(SPRITE, 0x6000, 0x67FF, ram + SHARED, ram + SHARED);
	smallMap(SPRITE, 0xE000, 0xFFFF, spriteRom, NULL);
	smallMap(SOUND, 0x0000, 0x5FFF, sound, NULL);
	smallMap(SOUND, 0x6000, 0x63FF, ram + SOUND_RAM, ram + SOUND_RAM);
	return true;
}

static const struct SmallMachine machines[] = {
	{ .name = "gyruss", .cpus = { { SMALL_Z80, MAIN_HERTZ, "maincpu", mainRead, mainWrite, NULL, NULL, false },
			{ SMALL_KONAMI1, SPRITE_HERTZ, "sub", spriteRead, spriteWrite, NULL, NULL, false },
			{ SMALL_Z80, SOUND_HERTZ, "audiocpu", soundRead, NULL, soundIn, soundOut, false },
			{ SMALL_8039, SPEECH_HERTZ, "audio2", speechRead, NULL, NULL, speechOut, false } },
		.hertz = SMALL_HERTZ_18, .dots = DOTS, .lines = LINES, .width = 256, .first = FIRST, .seen = BLANK - FIRST, .ram = RAM_ALL, .ramAt = 0x8000,
		.ports = { "SYSTEM", "P1", "P2", "DSW1", "DSW2", "DSW3" }, .chips = chips, .circuit = &circuit, .load = boardLoad, .unload = unload,
		.reset = turned, .loaded = turned, .line = line, .show = show },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard gyrussBoard = { "Konami gyruss", load, smallUnload, smallPower, smallFrame, smallMode };
