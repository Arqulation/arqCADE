/* Copyright (c) Nicola Salmoria, Chris Hardy, Couriersud, Allard van der Bas, Phil Stroffolino
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/circusc.cpp, mikie.cpp, yiear.cpp and shaolins.cpp (BSD-3-Clause). */

#include "circusc.h"
#include "layers.h"
#include "small.h"

#include <string.h>

// 18.432 MHz for the picture and the first processor, dots of 6.144 MHz, and 14.31818 MHz for a Z80 and its sound, where there is one
enum { MAIN_HERTZ = 1536000, SOUND_HERTZ = 3579545, SN_HERTZ = 1789772, VLM_HERTZ = 3579545, DAC_HERTZ = 3200000 };
enum { FIRST = 16, BLANK = 240, SIDE = 32, TURNED = 240 };  // (the last: where the opposite of a sprite's left or top is)
enum { MAIN, SOUND };                                 // processors
enum { SYSTEM, P1, P2, DSW1, DSW2, DSW3 };            // ports
enum { LATCH, SN_LATCH, SCROLL, BANK, CONTROL };      // small.registers
enum { SOUND_RAM = 0x4000, COPY = 0x4400, RAM_ALL = 0x4500 };  // small.ram, which has the first processor's where that has it, but on yiear
enum { BANKS = 8, SETS = 16 * BANKS };                // of colors

static struct {
	struct ArcTiles tiles, sprites, others;           // (the last: the second half of mikie's sprites)
	uint16_t tilePens[SETS][16], spritePens[SETS][16];
	bool front;                                       // which kind of tiles is being drawn
} hw;

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	arcTilesFree(&hw.others);
	memset(&hw, 0, sizeof(hw));
}

static void ramMap(unsigned from, unsigned to, unsigned at) {
	smallMap(MAIN, from, to, small.ram + at, small.ram + at);
}

static bool romLoad(uint32_t from) {                  // up to the end
	const uint8_t* const rom = smallRom(MAIN, from, 0x10000 - from);
	smallMap(MAIN, from, 0xFFFF, rom, NULL);
	return rom != NULL;
}

static bool soundLoad(void) {
	const uint8_t* const rom = smallRom(SOUND, 0, 0x4000);
	smallMap(SOUND, 0x0000, 0x3FFF, rom, NULL);
	smallMap(SOUND, 0x4000, 0x43FF, small.ram + SOUND_RAM, small.ram + SOUND_RAM);
	return rom != NULL;
}

static void watch(unsigned sprites, unsigned how, unsigned numbers, unsigned others) {
	arcWatched[0] = (struct ArcWork) { small.ram + sprites, 0x400, 0 };
	arcWatched[1] = (struct ArcWork) { small.ram + how, 0x400, 0 };
	arcWatched[2] = (struct ArcWork) { small.ram + numbers, 0x400, 0 };
	arcWatched[3] = (struct ArcWork) { small.ram + others, 0x1000, 0 };
}

static void soundLatch(uint8_t data) {
	smallTo(SOUND);
	small.registers[LATCH] = data;
}

static void soundAsk(void) {
	smallTo(SOUND);
	smallIrqOnce(SOUND);
}

static struct ArcCell mapCell(unsigned how, unsigned numbers, unsigned column, unsigned row, unsigned bank) {  // what they have in common
	unsigned const at = row * SIDE + column;
	uint8_t const data = small.ram[how + at];
	return (struct ArcCell) { small.ram[numbers + at] | (data & 0x20u) << 3, hw.tilePens[16 * bank + (data & 15)], data & 0x40, data & 0x80 };
}

static void columnsDraw(struct KonamiPicture* p, struct ArcCell (*cell)(unsigned, unsigned), unsigned still, uint8_t scroll) {
	const struct SmallLayer map = { &hw.tiles, SIDE, SIDE, cell };
	int16_t y[SIDE];
	for (unsigned column = 0; column < SIDE; column++) {
		y[column] = column < still ? 0 : scroll;
	}
	smallLayerColumns(p, NULL, &map, 0, y);
}

// --- circusc: two SN76489As and a DAC, each behind a filter that can be switched ---

enum { TURNS, ASKS, COUNTS_1 = 3, COUNTS_2, SECOND_LIST };  // the switches
enum { CIRCUS_HOW = 0x3000, CIRCUS_NUMBERS = 0x3400, CIRCUS_LIST = 0x3800, CIRCUS_LIST_SIZE = 0x100 };  // small.ram
enum { SN_1, SN_2, DAC };                             // chips
enum { CIRCUS_STILL = 10 };                           // columns that don't move

static void circusTurned(void) {
	smallHw.turnX = smallHw.turnY = smallIsOn(TURNS);
}

static uint8_t circusRead(uint16_t at) {
	switch (at >> 10) {
	case 0x1000 >> 10: return (at & 3) == 3 ? 0 : smallPort(SYSTEM + (at & 3));
	case 0x1400 >> 10: return smallPort(DSW1);
	case 0x1800 >> 10: return smallPort(DSW2);
	default: return 0;
	}
}

static void circusWrite(uint16_t at, uint8_t data) {
	switch (at >> 10) {
	case 0x0000 >> 10:
		if (smallSwitch(at & 7, data)) {
			circusTurned();
			if (!smallIsOn(ASKS)) {
				smallIrq(MAIN, false);
			}
		}
		break;
	case 0x0400 >> 10: smallWatchdog(); break;
	case 0x0800 >> 10: soundLatch(data); break;
	case 0x0C00 >> 10: soundAsk(); break;
	case 0x1C00 >> 10:
		smallChange();
		small.registers[SCROLL] = data;
		break;
	default: break;
	}
}

static uint8_t circusSoundRead(uint16_t at) {
	switch (at >> 13) {
	case 3: return small.registers[LATCH];
	case 4: return smallCycles(SOUND) >> 9 & 0x1E;
	default: return 0;
	}
}

static void circusSoundWrite(uint16_t at, uint8_t data) {
	if (at >> 13 != 5) {
		return;
	}
	switch (at & 7) {
	case 0: small.registers[SN_LATCH] = data; break;
	case 1: smallSoundWrite(SN_1, 0, small.registers[SN_LATCH]); break;
	case 2: smallSoundWrite(SN_2, 0, small.registers[SN_LATCH]); break;
	case 3: smallSoundWrite(DAC, 0, data); break;
	case 4:                                           // lines of the address switch the filters' capacitors
		smallSoundNode(NODE_05, at >> 5 & 1);
		smallSoundNode(NODE_06, at >> 3 & 3);
		smallSoundNode(NODE_07, at >> 6 & 1);
		break;
	default: break;
	}
}

static bool circusLoad(void) {
	const struct ArcMemory* const proms = arcMemory("proms");
	watch(CIRCUS_LIST, CIRCUS_HOW, CIRCUS_NUMBERS, 0x2000);
	arcWork = (struct ArcWork) { small.ram + 0x2000, 0x2000, 0x2000 };
	ramMap(0x2000, 0x3FFF, 0x2000);
	if (!proms || proms->size < 0x220 || !romLoad(0x6000) || !soundLoad()) {
		return false;
	}
	for (unsigned at = 0x4400; at < 0x6000; at += 0x400) {
		smallMap(SOUND, at, at + 0x3FF, small.ram + SOUND_RAM, small.ram + SOUND_RAM);
	}
	smallColors332(proms->data, 32, 0);
	smallPens(hw.tilePens, proms->data + 0x20, 16, 16, 0x10, SMALL_CLEAR_NONE);
	smallPens(hw.spritePens, proms->data + 0x120, 16, 16, 0, SMALL_CLEAR_COLOR);
	return smallTiles8(&hw.tiles, "tiles", 0, 0) && smallTiles16Rows(&hw.sprites, "sprites", 0, 0);
}

static void circusLine(unsigned n) {
	if (n != BLANK) {
		return;
	}
	if (smallIsOn(ASKS)) {
		smallIrq(MAIN, true);
	}
	memcpy(small.ram + COPY, small.ram + CIRCUS_LIST + (smallIsOn(SECOND_LIST) ? CIRCUS_LIST_SIZE : 0), CIRCUS_LIST_SIZE);
}

static struct ArcCell circusCell(unsigned column, unsigned row) {
	struct ArcCell cell = mapCell(CIRCUS_HOW, CIRCUS_NUMBERS, column, row, 0);
	bool const front = !(small.ram[CIRCUS_HOW + row * SIDE + column] & 0x10);
	cell.pens = front == hw.front ? cell.pens : smallNothing;
	return cell;
}

static void circusShow(struct KonamiPicture* p) {
	hw.front = false;
	columnsDraw(p, circusCell, CIRCUS_STILL, small.registers[SCROLL]);
	for (const uint8_t* s = small.ram + COPY; s < small.ram + COPY + CIRCUS_LIST_SIZE; s += 4) {
		smallSprite(p, &hw.sprites, s[0] | (s[1] & 0x20u) << 3, hw.spritePens[s[1] & 15], s[1] & 0x40, s[1] & 0x80, s[2], s[3]);
	}
	hw.front = true;
	columnsDraw(p, circusCell, CIRCUS_STILL, small.registers[SCROLL]);
}

static const discrete_mixer_desc circusc_mixer_desc = {
	DISC_MIXER_IS_RESISTOR, { RES_K(2.2), RES_K(2.2), RES_K(10) }, { 0, 0, 0 }, { 0, 0, 0 }, 0, RES_K(1), CAP_U(0.1), CAP_U(0.47), 0, 1
};
DISCRETE_SOUND_START(circusMixer)
	DISCRETE_INPUTX_STREAM(NODE_01, 0, 1.0, 0)
	DISCRETE_INPUTX_STREAM(NODE_02, 1, 1.0, 0)
	DISCRETE_INPUTX_STREAM(NODE_03, 2, 2.0, 0)

	DISCRETE_INPUT_DATA(NODE_05)
	DISCRETE_INPUT_DATA(NODE_06)
	DISCRETE_INPUT_DATA(NODE_07)

	DISCRETE_RCFILTER_SW(NODE_10, 1, NODE_01, NODE_05, 1000, CAP_U(0.47), 0, 0, 0)
	DISCRETE_RCFILTER_SW(NODE_11, 1, NODE_02, NODE_06, 1000, CAP_U(0.047), CAP_U(0.47), 0, 0)
	DISCRETE_RCFILTER_SW(NODE_12, 1, NODE_03, NODE_07, 1000, CAP_U(0.47), 0, 0, 0)

	DISCRETE_MIXER3(NODE_20, 1, NODE_10, NODE_11, NODE_12, &circusc_mixer_desc)

	DISCRETE_OUTPUT(NODE_20, 10.0)
DISCRETE_SOUND_END

static const struct SmallCircuit circusCircuit = { circusMixer, 1.0, false };
static const struct SmallChip circusChips[] = {
	{ .kind = SMALL_S_SN, .hertz = SN_HERTZ, .gain = 1.0, .stream = 1 }, { .kind = SMALL_S_SN, .hertz = SN_HERTZ, .gain = 1.0, .stream = 2 },
	{ .kind = SMALL_S_DAC, .hertz = DAC_HERTZ, .gain = 0.5, .stream = 3 }, { .kind = SMALL_S_END },
};

// --- mikie and shaolins have eight banks of colors, out of three PROMs of 256 ---

static bool banksLoad(enum SmallClear clear) {
	static const uint32_t ohms[4] = { 2200, 1000, 470, 220 };
	enum { TILE_TABLE = 0x300, SPRITE_TABLE = 0x400, ALL = 0x500, FOR_TILES = 0x10 };
	const struct ArcMemory* const proms = arcMemory("proms");
	if (!proms || proms->size < ALL) {
		return false;
	}
	smallColors444(proms->data, ohms, 470);
	for (unsigned bank = 0; bank < BANKS; bank++) {
		smallPens(&hw.tilePens[16 * bank], proms->data + TILE_TABLE, 16, 16, bank << 5 | FOR_TILES, SMALL_CLEAR_NONE);
		smallPens(&hw.spritePens[16 * bank], proms->data + SPRITE_TABLE, 16, 16, bank << 5, clear);
	}
	return true;
}

static void bankSet(uint8_t data) {
	smallChange();
	small.registers[BANK] = data & (BANKS - 1);
}

// --- mikie ---

enum { MIKIE_COUNTS_1, MIKIE_COUNTS_2, MIKIE_SOUND, MIKIE_TURNS = 6, MIKIE_ASKS };  // the switches
enum { MIKIE_LIST = 0x2800, MIKIE_LIST_SIZE = 0x90, HOW = 0x3800, NUMBERS = 0x3C00 };  // small.ram

static void mikieTurned(void) {
	smallHw.turnX = smallHw.turnY = smallIsOn(MIKIE_TURNS);
}

static uint8_t mikieRead(uint16_t at) {
	switch (at) {
	case 0x2400: return smallPort(SYSTEM);
	case 0x2401: return smallPort(P1);
	case 0x2402: return smallPort(P2);
	case 0x2403: return smallPort(DSW3);
	case 0x2500: return smallPort(DSW1);
	case 0x2501: return smallPort(DSW2);
	default: return 0;
	}
}

static void mikieWrite(uint16_t at, uint8_t data) {
	switch (at) {
	case 0x2100: smallWatchdog(); break;
	case 0x2200: bankSet(data); break;
	case 0x2400: soundLatch(data); break;
	default:
		if (at >= 0x2000 && at < 0x2008 && smallSwitch(at & 7, data)) {
			mikieTurned();
			if ((at & 7) == MIKIE_SOUND && (data & 1)) {
				soundAsk();
			} else if (!smallIsOn(MIKIE_ASKS)) {
				smallIrq(MAIN, false);
			}
		}
		break;
	}
}

static uint8_t mikieSoundRead(uint16_t at) {
	return at == 0x8003 ? small.registers[LATCH] : at == 0x8005 ? (uint8_t) (smallCycles(SOUND) / 512) : 0;
}

static void mikieSoundWrite(uint16_t at, uint8_t data) {
	if (at == 0x8002 || at == 0x8004) {
		smallSoundWrite(at == 0x8002 ? SN_1 : SN_2, 0, data);
	}
}

static bool mikieLoad(void) {
	const struct ArcMemory* const from = arcMemory("sprites");
	enum { BYTES = 128, HALF = 0x8000, COUNT = HALF / BYTES };
	struct ArcLayout sprite = { .width = 16, .height = 16, .planes = 4, .count = COUNT, .step = BYTES * 8, .plane = { 0, 4, HALF * 8, HALF * 8 + 4 } };
	for (unsigned i = 0; i < 16; i++) {
		static const uint16_t pieces[4] = { 256, 128, 0, 384 };
		sprite.x[i] = pieces[i / 4] + i % 4, sprite.y[i] = i % 8 * 16 + i / 8 * 512;
	}
	watch(MIKIE_LIST, HOW, NUMBERS, 0x2800);
	arcWork = (struct ArcWork) { small.ram, 0x4000, 0 };
	ramMap(0x0000, 0x00FF, 0x0000);
	ramMap(0x2800, 0x3FFF, 0x2800);
	if (!from || from->size < 2 * HALF || !banksLoad(SMALL_CLEAR_DOT) || !romLoad(0x4000) || !soundLoad()) {
		return false;
	}
	struct ArcMemory second = *from;
	second.data++, second.size--;                     // the bytes of two sprites take turns
	return smallTiles8(&hw.tiles, "tiles", 0, 0) && arcTilesLoad(&hw.sprites, from, &sprite) && arcTilesLoad(&hw.others, &second, &sprite);
}

static void mikieLine(unsigned n) {
	if (n == BLANK && smallIsOn(MIKIE_ASKS)) {
		smallIrq(MAIN, true);
	}
}

static struct ArcCell mikieCell(unsigned column, unsigned row) {
	struct ArcCell cell = mapCell(HOW, NUMBERS, column, row, small.registers[BANK]);
	bool const front = small.ram[HOW + row * SIDE + column] & 0x10;
	cell.pens = front == hw.front ? cell.pens : smallNothing;
	return cell;
}

static void mikieShow(struct KonamiPicture* p) {
	const struct SmallLayer map = { &hw.tiles, SIDE, SIDE, mikieCell };
	bool const turn = smallHw.turnX;                  // (of the map only: the program puts its sprites elsewhere from left to right by itself)
	hw.front = false;
	smallLayer(p, NULL, &map, 0, 0);
	for (const uint8_t* s = small.ram + MIKIE_LIST; s < small.ram + MIKIE_LIST + MIKIE_LIST_SIZE; s += 4) {
		unsigned const tile = (s[2] & 0x3F) | (s[2] & 0x80) >> 1 | (s[0] & 0x40) << 1;
		smallSprite(p, s[2] & 0x40 ? &hw.others : &hw.sprites, tile, hw.spritePens[16 * small.registers[BANK] + (s[0] & 15)],
			!(s[0] & 0x10) != turn, s[0] & 0x20, turn ? TURNED - s[3] : s[3], (turn ? 242 : 244) - s[1]);
	}
	hw.front = true;
	smallLayer(p, NULL, &map, 0, 0);
}

static const struct SmallChip mikieChips[] = {
	{ .kind = SMALL_S_SN, .hertz = SN_HERTZ, .gain = 0.60 }, { .kind = SMALL_S_SN, .hertz = SOUND_HERTZ, .gain = 0.60 }, { .kind = SMALL_S_END },
};

// --- shaolins: no second processor ---

enum { SHAOLIN_LIST = 0x2800, SHAOLIN_LIST_2 = 0x3000, LIST_LAST = 0x2E };  // small.ram
enum { CONTROL_TURNS = 1, CONTROL_NMI = 2, CONTROL_IRQ = 4 };  // CONTROL

static void controlTurned(void) {
	smallHw.turnX = smallHw.turnY = small.registers[CONTROL] & CONTROL_TURNS;
}

static uint8_t shaolinRead(uint16_t at) {
	switch (at) {
	case 0x0500: return smallPort(DSW2);
	case 0x0600: return smallPort(DSW3);
	case 0x0700: return smallPort(SYSTEM);
	case 0x0701: return smallPort(P1);
	case 0x0702: return smallPort(P2);
	case 0x0703: return smallPort(DSW1);
	default: return at >> 8 == 2 ? (uint8_t) smallLine() : 0;
	}
}

static void shaolinWrite(uint16_t at, uint8_t data) {
	switch (at) {
	case 0x0000:
		small.registers[CONTROL] = data;
		controlTurned();
		break;
	case 0x0100: smallWatchdog(); break;
	case 0x0300: smallSoundWrite(SN_1, 0, data); break;  // (it has a latch at 0800 before it, and the second one at 1000, but gets the same from here)
	case 0x0400: smallSoundWrite(SN_2, 0, data); break;
	case 0x1800: bankSet(data); break;
	case 0x2000:
		smallChange();
		small.registers[SCROLL] = data + 1;
		break;
	default: break;
	}
}

static bool shaolinLoad(void) {
	watch(SHAOLIN_LIST, HOW, NUMBERS, SHAOLIN_LIST_2);
	arcWork = (struct ArcWork) { small.ram + SHAOLIN_LIST, 0x1800, SHAOLIN_LIST };
	ramMap(0x2800, 0x2BFF, 0x2800);
	ramMap(0x3000, 0x33FF, 0x3000);
	ramMap(0x3800, 0x3FFF, 0x3800);
	return banksLoad(SMALL_CLEAR_COLOR) && romLoad(0x4000) && smallTilesFours(&hw.tiles, "tiles", 0, 0x4000, 8, true)
		&& smallTilesFours(&hw.sprites, "sprites", 0, 0, 16, true);
}

static void shaolinLine(unsigned n) {
	if (n == BLANK) {
		smallIrqOnce(MAIN);
	}
	if (n % 32 == 16 && (small.registers[CONTROL] & CONTROL_NMI)) {
		smallNmi(MAIN, true);
		smallNmi(MAIN, false);
	}
}

static struct ArcCell shaolinCell(unsigned column, unsigned row) {
	unsigned const at = row * SIDE + column;
	uint8_t const how = small.ram[HOW + at];
	return (struct ArcCell) { small.ram[NUMBERS + at] | (how & 0x40u) << 2, hw.tilePens[16 * small.registers[BANK] + (how & 15)], false, how & 0x20 };
}

static void shaolinShow(struct KonamiPicture* p) {
	enum { SHAOLIN_STILL = 4 };
	const uint8_t* const first = small.ram + SHAOLIN_LIST, * const second = small.ram + SHAOLIN_LIST_2;
	bool const turn = smallHw.turnX;                  // (of the map only)
	columnsDraw(p, shaolinCell, SHAOLIN_STILL, small.registers[SCROLL]);
	for (int n = LIST_LAST; n >= 0; n -= 2) {
		int const x = second[n], y = 241 - first[n + 1];
		smallSprite(p, &hw.sprites, second[n + 1], hw.spritePens[16 * small.registers[BANK] + (first[n] & 15)],
			!(first[n] & 0x40) != turn, (first[n] & 0x80) != (turn ? 0x80 : 0), turn ? TURNED - x : x, turn ? TURNED - (y - 1) : y);
	}
}

static const struct SmallChip shaolinChips[] = {
	{ .kind = SMALL_S_SN, .hertz = MAIN_HERTZ, .gain = 1.0 }, { .kind = SMALL_S_SN, .hertz = 2 * MAIN_HERTZ, .gain = 1.0 }, { .kind = SMALL_S_END },
};

// --- yiear: a VLM5030 ---

enum { YIEAR_AT = 0x2000, YIEAR_LIST = 0x3000, YIEAR_LIST_2 = 0x3400, YIEAR_MAP = 0x3800 };  // small.ram has the program's 5000 to 5FFF at 3000
enum { YIEAR_SN, YIEAR_VLM };                         // chips

static uint8_t yiearRead(uint16_t at) {
	switch (at) {
	case 0x0000: return smallSoundRead(YIEAR_VLM, 0);
	case 0x4C00: return smallPort(DSW2);
	case 0x4D00: return smallPort(DSW3);
	case 0x4E00: return smallPort(SYSTEM);
	case 0x4E01: return smallPort(P1);
	case 0x4E02: return smallPort(P2);
	case 0x4E03: return smallPort(DSW1);
	default: return 0;
	}
}

static void yiearWrite(uint16_t at, uint8_t data) {
	switch (at) {
	case 0x4000:
		small.registers[CONTROL] = data;
		controlTurned();
		if (!(data & CONTROL_NMI)) {
			smallNmi(MAIN, false);
		}
		if (!(data & CONTROL_IRQ)) {
			smallIrq(MAIN, false);
		}
		break;
	case 0x4800: small.registers[SN_LATCH] = data; break;
	case 0x4900: smallSoundWrite(YIEAR_SN, 0, small.registers[SN_LATCH]); break;
	case 0x4A00:
		smallSoundWrite(YIEAR_VLM, 1, data >> 1 & 1);
		smallSoundWrite(YIEAR_VLM, 2, data >> 2 & 1);
		break;
	case 0x4B00: smallSoundWrite(YIEAR_VLM, 0, data); break;
	case 0x4F00: smallWatchdog(); break;
	default: break;
	}
}

// Here the lower two bits of a dot are those of the ROM's second half.
static void yiearPens(uint16_t* pens, unsigned first, bool clear) {
	for (unsigned i = 0; i < 16; i++) {
		pens[i] = i || !clear ? (uint16_t) (first + ((i & 3) << 2 | i >> 2)) : ARC_CLEAR;
	}
}

static bool yiearLoad(void) {
	const struct ArcMemory* const proms = arcMemory("proms");
	watch(YIEAR_LIST, YIEAR_MAP, YIEAR_MAP + 0x400, YIEAR_LIST);
	arcWork = (struct ArcWork) { small.ram + YIEAR_LIST, 0x1000, YIEAR_LIST + YIEAR_AT };
	ramMap(0x5000, 0x5FFF, YIEAR_LIST);
	if (!proms || proms->size < 0x20) {
		return false;
	}
	smallColorsRound(proms->data, 32, false);
	yiearPens(hw.tilePens[0], 0x10, false);
	yiearPens(hw.spritePens[0], 0x00, true);
	return romLoad(0x8000) && smallTilesFours(&hw.tiles, "tiles", 0, 0, 8, true) && smallTilesFours(&hw.sprites, "sprites", 0, 0, 16, true);
}

static void yiearLine(unsigned n) {
	if (n == BLANK && (small.registers[CONTROL] & CONTROL_IRQ)) {
		smallIrq(MAIN, true);
	}
	if (n % 32 == 16 && (small.registers[CONTROL] & CONTROL_NMI)) {
		smallNmi(MAIN, true);
	}
}

static struct ArcCell yiearCell(unsigned column, unsigned row) {
	const uint8_t* const at = small.ram + YIEAR_MAP + 2 * (row * SIDE + column);
	return (struct ArcCell) { at[1] | (at[0] & 0x10u) << 4, hw.tilePens[0], at[0] & 0x80, at[0] & 0x40 };
}

static void yiearShow(struct KonamiPicture* p) {
	enum { LOWER = 0x26 };                            // sprites before this one are a line lower than the others
	const struct SmallLayer map = { &hw.tiles, SIDE, SIDE, yiearCell };
	const uint8_t* const first = small.ram + YIEAR_LIST, * const second = small.ram + YIEAR_LIST_2;
	bool const turn = smallHw.turnX;                  // (of the map only, and of the sprites from top to bottom)
	smallLayer(p, NULL, &map, 0, 0);
	for (int n = LIST_LAST; n >= 0; n -= 2) {
		int const x = second[n], down = n < LOWER;
		smallSprite(p, &hw.sprites, second[n + 1] | (first[n] & 1u) << 8, hw.spritePens[0], !(first[n] & 0x40) != turn, first[n] & 0x80,
			turn ? TURNED - x : x, 240 - first[n + 1] + (turn ? -down : down));
	}
}

static const struct SmallChip yiearChips[] = {
	{ .kind = SMALL_S_SN, .hertz = MAIN_HERTZ, .gain = 1.0 },
	{ .kind = SMALL_S_VLM, .hertz = VLM_HERTZ, .gain = 1.0, .rom = "vlm", .most = 0x2000 }, { .kind = SMALL_S_END },
};

// --- The machines ---

enum { MIKIE_MAME_HERTZ = 5956239 };                  // 60.59 pictures a second of 256 lines
#define MACHINE .hertz = SMALL_HERTZ_18, .width = 256, .first = FIRST, .seen = BLANK - FIRST, .ram = RAM_ALL, .unload = unload
#define PORTS .ports = { "SYSTEM", "P1", "P2", "DSW1", "DSW2", "DSW3" }

static const struct SmallMachine machines[] = {
	{ MACHINE, .name = "circusc", PORTS, .dogBlanks = 8, .chips = circusChips, .circuit = &circusCircuit,
		.cpus = { { SMALL_KONAMI1, MAIN_HERTZ, "maincpu", circusRead, circusWrite, NULL, NULL, false },
			{ SMALL_Z80, SOUND_HERTZ, "audiocpu", circusSoundRead, circusSoundWrite, NULL, NULL, false } },
		.load = circusLoad, .reset = circusTurned, .loaded = circusTurned, .line = circusLine, .show = circusShow },
	{ MACHINE, .name = "mikie", PORTS, .mameHertz = MIKIE_MAME_HERTZ, .mameLines = SMALL_MAME_LINES, .dogWaits = true, .chips = mikieChips,
		.cpus = { { SMALL_6809, MAIN_HERTZ, "maincpu", mikieRead, mikieWrite, NULL, NULL, false },
			{ SMALL_Z80, SOUND_HERTZ, "audiocpu", mikieSoundRead, mikieSoundWrite, NULL, NULL, false } },
		.load = mikieLoad, .reset = mikieTurned, .loaded = mikieTurned, .line = mikieLine, .show = mikieShow },
	{ MACHINE, .name = "shaolins", PORTS, .dogWaits = true, .chips = shaolinChips,
		.cpus = { { SMALL_6809, MAIN_HERTZ, "maincpu", shaolinRead, shaolinWrite, NULL, NULL, false } },
		.load = shaolinLoad, .reset = controlTurned, .loaded = controlTurned, .line = shaolinLine, .show = shaolinShow },
	{ MACHINE, .name = "yiear", PORTS, .dogWaits = true, .chips = yiearChips,
		.cpus = { { SMALL_6809, MAIN_HERTZ, "maincpu", yiearRead, yiearWrite, NULL, NULL, false } },
		.load = yiearLoad, .reset = controlTurned, .loaded = controlTurned, .line = yiearLine, .show = yiearShow },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard circuscBoard = { "Konami circusc", load, smallUnload, smallPower, smallFrame, smallMode };
