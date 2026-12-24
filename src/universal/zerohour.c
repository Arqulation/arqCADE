/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's universal/zerohour.cpp (BSD-3-Clause). */

#include "zerohour.h"
#include "universal.h"

#include <stdlib.h>
#include <string.h>

// A Z80, a map, sprites of four sizes, shots, and stars. The sounds come from circuits that nobody has measured: recordings stand for zerohour's.
enum { HERTZ = 4000000, SOUND_HERTZ = 48000 };
enum { MAIN };                                        // the processor
enum { IN0, IN1, DSW1, DSW2, COINS };                 // ports
enum { IN_BLANK = 0x80, IN_PICTURE = 0x40 };          // bits of IN1's
enum { TRIGGERS, CONTROLS, ROCK, BACKGROUND, PITCH, COINS_WERE };  // small.registers
enum { SPEED_0, BANK, SOUND_ON, SQUARE, COIN_IN, SPEED_1, SPEED_2, TURNED };  // the controls' bits. (zerohour has its motor's sound on BANK.)
enum { RAM = 0, RAM_SIZE = 0x800, SPRITES = 0x800, SPRITES_SIZE = 0x400, MAP = 0xC00, MAP_SIZE = 0x400, RAM_ALL = 0x1000 };  // small.ram
enum { SIDE = 32, GROUP = 0x20, PANEL = 28 };
enum { BLACK = 2 * UNIVERSAL_COLORS, WHITE };         // colors behind the others
enum { RECORDED, DAC };                               // sound chips
enum { SHOT, ROCK_1, ROCK_2, WARNING = 7, MOTOR, COIN, SOUNDS };  // recorded sounds; the first eight are on the channels of the triggers
enum { BEEPS = NODE_01, BEEP_PITCH = NODE_02, BEEP_ON = NODE_03 }; // inputs of redclash's circuit

static struct UniversalStars stars;
static struct {
	struct ArcTiles tiles, small, middle, large, ship[2];
	bool red;                                         // redclash's board
} hw;

// --- What the processor sees ---

static bool is(unsigned bit) {
	return small.registers[CONTROLS] >> bit & 1;
}

static void turnSet(void) {
	smallHw.turnX = smallHw.turnY = is(TURNED);
}

static void sound(unsigned channel, bool on) {
	unsigned which = channel;
	if (channel == ROCK_1 && on) {                    // (two of them by turns)
		which += small.registers[ROCK];
		small.registers[ROCK] ^= 1;
	} else if (channel == ROCK_2) {                   // (it changes the other one's noise, which the recordings don't have)
		return;
	}
	if (on && is(SOUND_ON)) {
		smallSoundWrite(RECORDED, channel, (uint8_t) which);
	} else if (channel == MOTOR) {
		smallSoundWrite(RECORDED, channel, SMALL_SILENT);
	}
}

static void triggerSet(unsigned n, bool on) {
	if (!hw.red) {
		sound(n, on);
	} else if (n == SHOT) {
		if (on && is(SOUND_ON)) {
			smallSoundWrite(RECORDED, SHOT, SHOT);
		}
	} else if (n == 4) {
		if (on) {
			smallSoundNode(BEEP_ON, small.registers[PITCH] != 0xFF);
			smallSoundNode(BEEP_PITCH, small.registers[PITCH]);
		}
		smallSoundNode(BEEPS, on);
	}
}

static void controlSet(unsigned n, bool on) {
	switch (n) {
	case SPEED_0: stars.speed = (uint8_t) ((stars.speed & 6) | on); break;
	case SPEED_1: stars.speed = (uint8_t) ((stars.speed & 5) | on << 1); break;
	case SPEED_2: stars.speed = (uint8_t) ((stars.speed & 3) | on << 2); break;
	case SOUND_ON:
		for (unsigned i = 0; i < SOUNDS && !on; i++) {
			smallSoundWrite(RECORDED, i, SMALL_SILENT);
		}
		break;
	case TURNED: turnSet(); break;
	case BANK: case COIN_IN:
		if (!hw.red) {
			sound(n == BANK ? MOTOR : COIN, on);
		}
		break;
	case SQUARE:
		if (!hw.red) {
			smallSoundWrite(DAC, 0, on ? 0xFF : 0);
		}
		break;
	default: break;
	}
}

static void switchSet(unsigned which, unsigned n, uint8_t data) {  // one of two LS259s
	uint8_t const was = small.registers[which], now = (uint8_t) ((was & ~(1u << n)) | (data & 1u) << n);
	if (now != was) {
		small.registers[which] = now;
		if (which == TRIGGERS) {
			triggerSet(n, data & 1);
		} else {
			controlSet(n, data & 1);
		}
	}
}

static uint8_t mainRead(uint16_t at) {
	switch (at) {
	case 0x4800: return smallPort(IN0);
	case 0x4801: return (uint8_t) ((smallPort(IN1) & ~(IN_BLANK | IN_PICTURE)) | (universalBlank() ? IN_BLANK : IN_PICTURE));
	case 0x4802: return smallPort(DSW1);
	case 0x4803: return smallPort(DSW2);
	default: return 0;
	}
}

static void mainWrite(uint16_t at, uint8_t data) {
	switch (at) {
	case 0x3000: small.registers[BACKGROUND] = data; break;  // (redclash's alone: zerohour has memory there)
	case 0x3800: small.registers[PITCH] = data; break;
	case 0x7000: universalStarsOn(&stars, true); break;
	case 0x7800: smallIrq(MAIN, false); break;
	default:
		if (at >= 0x5000 && at < 0x5008) {
			switchSet(TRIGGERS, at & 7, data);
		} else if (at >= 0x5800 && at < 0x5808) {
			switchSet(CONTROLS, at & 7, data);
		}
		break;
	}
}

// --- The picture ---

static void line(unsigned n) {
	if (n == UNIVERSAL_BLANK) {
		uint8_t const now = smallPort(COINS) & 3, new = now & ~small.registers[COINS_WERE];
		small.registers[COINS_WERE] = now;
		if (new & 1) {
			smallIrq(MAIN, true);
		}
		if (new & 2) {
			smallNmi(MAIN, true);
			smallNmi(MAIN, false);
		}
	} else if (n == UNIVERSAL_FIRST) {
		universalStarsNext(&stars);
	}
}

// (The last four columns, where the score stands, have colors by their place.)
static struct ArcCell cell(unsigned column, unsigned row) {
	uint8_t const code = small.ram[MAP + row * SIDE + column];
	unsigned const color = column >= PANEL ? ((row + 12) & 31) >> 3 ^ 7 : code >> 4 & 7u;
	return (struct ArcCell) { code % hw.tiles.count, universalPens[color], false, false };
}

static void shots(struct KonamiPicture* p) {
	struct KonamiClip const c = konamiClip(p);
	for (int i = 0; i < SIDE; i++) {
		uint8_t const how = small.ram[MAP + i], place = small.ram[MAP + SIDE + i];
		uint16_t const color = universalPens[how & 0x80 ? 5 : 1][1];
		int const width = 8 - (how >> 5 & 6), fine = how >> 3 & 7;
		int const left = (smallHw.turnX ? 256 - 8 * i : 8 * i + 8) - fine;
		for (int y = 0xFE - place; y < 0x100 - place; y++) {
			for (int x = left; x < left + width; x++) {
				int const atX = smallHw.turnX ? UNIVERSAL_RIGHT - x : x, atY = smallHw.turnY ? UNIVERSAL_BOTTOM - y : y;
				if (atX >= c.left && atX < c.right && atY >= c.top && atY < c.bottom) {
					p->dots[(atY - p->top) * p->width + atX - p->left] = color;
				}
			}
		}
	}
}

// The sprites are in groups for each 8 lines, and a group ends at the first that is 0.
static void sprite(struct KonamiPicture* p, const uint8_t* s, unsigned group) {
	unsigned const bank = hw.red && is(BANK), color = (s[2] & 0x20u) >> 2 | (s[2] & 7u);
	int x = s[3], y = (int) (group * 8 + (s[0] & 7)) - 16;
	const struct ArcTiles* tiles;
	unsigned code;
	switch (s[0] >> 3 & 3) {
	case 1: tiles = &hw.small, code = s[1] | bank << 8; break;
	case 2:
		if (s[0] & 0x20) {
			tiles = &hw.ship[s[1] >> 1 & 1], code = s[1] >> 3 | bank << 5;
		} else {
			tiles = &hw.middle, code = s[1] >> 4 | bank << 4;
		}
		break;
	case 3: tiles = &hw.large, code = s[1] >> 4 | bank << 4; break;
	default: return;
	}
	int const side = tiles->width;
	bool const turned = smallHw.turnX;
	for (unsigned i = 0; i < 2; i++, x -= 256) {      // (it goes on at the other side)
		smallSprite(p, tiles, code % tiles->count, universalSpritePens[color], turned, turned, turned ? UNIVERSAL_RIGHT + 1 - side - x : x,
			turned ? UNIVERSAL_BOTTOM + 1 - side - y : y);
	}
}

static void sprites(struct KonamiPicture* p) {
	for (unsigned group = SPRITES_SIZE / GROUP; group-- > 0;) {
		const uint8_t* const list = small.ram + SPRITES + group * GROUP;
		unsigned count = 0;
		while (count < GROUP && list[count]) {
			count += 4;
		}
		while (count) {
			count -= 4;
			if (list[count] & 0x80) {
				sprite(p, list + count, group);
			}
		}
	}
}

static void show(struct KonamiPicture* p) {
	static const struct SmallLayer map = { &hw.tiles, SIDE, SIDE, cell };
	konamiPictureFill(p, BLACK);
	universalStarsShow(&stars, p, !hw.red, UNIVERSAL_RIGHT);
	if (hw.red && (small.registers[BACKGROUND] & 15)) {  // (other values are for colors that nobody has seen on the board)
		konamiPictureFill(p, WHITE);
	}
	shots(p);
	sprites(p);
	smallLayer(p, NULL, &map, 0, 0);
}

// --- Loading ---

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.small);
	arcTilesFree(&hw.middle);
	arcTilesFree(&hw.large);
	arcTilesFree(&hw.ship[0]);
	arcTilesFree(&hw.ship[1]);
	memset(&hw, 0, sizeof(hw));
}

#define EIGHT(from, step) (from), (from) + (step), (from) + 2 * (step), (from) + 3 * (step), (from) + 4 * (step), (from) + 5 * (step), \
	(from) + 6 * (step), (from) + 7 * (step)
#define PLANES { 1, 0 }

// The small sprites are parts of the others' ROMs, four side by side in each eight lines.
static bool smallSprites(const struct ArcMemory* from) {
	static const struct ArcLayout layout = { 8, 8, 2, 0, 128, PLANES, { EIGHT(0, 2) }, { EIGHT(7 * 16, -16) } };
	struct ArcLayout l = layout;
	struct ArcMemory other = *from;
	other.data = malloc(from->size);
	if (!other.data) {
		return false;
	}
	for (uint32_t i = 0; i < from->size; i++) {
		other.data[i] = from->data[(i & ~0x3Eu) | (i & 0x0E) << 2 | (i & 0x30) >> 3];
	}
	l.count = (uint32_t) from->size / 16;
	bool const good = arcTilesLoad(&hw.small, &other, &l);
	free(other.data);
	return good;
}

static bool shipLoad(struct ArcTiles* t, const struct ArcMemory* from, uint32_t at) {  // 16 x 16 dots of 32 x 16
	struct ArcMemory const part = { .data = from->data + at, .size = from->size - at };
	struct ArcLayout const layout = { 16, 16, 2, (uint32_t) from->size / 128, 1024, PLANES, { EIGHT(0, 2), EIGHT(16, 2) }, { EIGHT(15 * 64, -64),
		EIGHT(7 * 64, -64) } };
	return arcTilesLoad(t, &part, &layout);
}

static bool tilesLoad(void) {
	const struct ArcMemory* const letters = arcMemory("gfx1"), * const shapes = arcMemory("gfx2");
	if (!letters || !shapes || shapes->size < 0x1000 || (shapes->size & 0xFFF)) {
		return false;
	}
	uint32_t const large = (uint32_t) shapes->size / 256;
	struct ArcLayout const map = { 8, 8, 2, (uint32_t) letters->size / 16, 128, { 64, 0 }, { EIGHT(7, -1) }, { EIGHT(0, 8) } };
	struct ArcLayout const middle16 = { 16, 16, 2, large, 2048, PLANES, { EIGHT(48, 2), EIGHT(8 * 64 + 48, 2) }, { EIGHT(23 * 64, -64), EIGHT(7 * 64, -64) } };
	struct ArcLayout const large24 = { 24, 24, 2, large, 2048, PLANES, { EIGHT(0, 2), EIGHT(16, 2), EIGHT(32, 2) }, { EIGHT(23 * 64, -64),
		EIGHT(15 * 64, -64), EIGHT(7 * 64, -64) } };
	return arcTilesLoad(&hw.tiles, letters, &map) && smallSprites(shapes) && arcTilesLoad(&hw.middle, shapes, &middle16)
		&& arcTilesLoad(&hw.large, shapes, &large24) && shipLoad(&hw.ship[0], shapes, 0) && shipLoad(&hw.ship[1], shapes, 4);
}

static bool boardLoad(void) {
	static const struct UniversalColors colors = { { { 0, 5 }, { 2, 6 }, { 4, 7 } }, false, true };
	const uint8_t* const rom = smallRom(MAIN, 0, 0x3000);
	hw.red = !strcmp(smallHw.machine->name, "redclash");
	arcWatched[0] = (struct ArcWork) { small.ram + RAM, RAM_SIZE, 0 };
	arcWatched[1] = (struct ArcWork) { small.ram + SPRITES, SPRITES_SIZE, 0 };
	arcWatched[2] = (struct ArcWork) { small.ram + MAP, MAP_SIZE, 0 };
	if (!rom || !universalColors(&colors) || !tilesLoad()) {
		return false;
	}
	universalStarsLoad();
	smallHw.colors[BLACK] = 0, smallHw.colors[WHITE] = 0xFFFFFF;
	uint16_t const ram = hw.red ? 0x6000 : 0x3000;
	smallMap(MAIN, 0x0000, 0x2FFF, rom, NULL);
	smallMap(MAIN, ram, ram + 0x7FFu, small.ram + RAM, small.ram + RAM);
	smallMap(MAIN, ram + 0x800u, ram + 0xBFFu, small.ram + SPRITES, small.ram + SPRITES);
	smallMap(MAIN, 0x4000, 0x43FF, small.ram + MAP, small.ram + MAP);
	arcWork = (struct ArcWork) { small.ram + RAM, RAM_SIZE, ram };
	arcStatePart(&stars, sizeof(stars), NULL);
	return true;
}

static void power(void) {
	memset(&stars, 0, sizeof(stars));
}

// (Names of files of MAME's pack, and the checksums of those that another one has)
static const char* const names[] = { "shoot#e13bacf9", "asteroid_hit_1#c4c68ef1", "asteroid_hit_2#8366f421", "enemy_descend#d31cf9ca", "shield_hit#29be8838",
	"player_dies#99f7b919", "enemy_fire#6f90b017", "bonus_warn#501c53c3", "thrust#f8bc52e1", "coin#11ba8e2a", NULL };
static const char* const redNames[] = { "shoot", NULL };
static const struct SmallChip chips[] = {
	[RECORDED] = { .kind = SMALL_S_RECORDED, .hertz = SOUND_HERTZ, .gain = 0.5, .rom = "zerohour", .names = names },
	[DAC] = { .kind = SMALL_S_DAC, .hertz = 32 * SOUND_HERTZ, .gain = 0.25 }, { .kind = SMALL_S_END },
};
static const struct SmallChip redChips[] = {
	{ .kind = SMALL_S_RECORDED, .hertz = SOUND_HERTZ, .gain = 0.5, .rom = "redclash", .names = redNames }, { .kind = SMALL_S_END },
};

// redclash's beep, whose pitch, length (a tenth of a second) and shape are MAME's guesses
DISCRETE_SOUND_START(beeper)
	DISCRETE_INPUT_LOGIC(BEEPS)
	DISCRETE_INPUTX_DATA(BEEP_PITCH, 8, 32, 0)
	DISCRETE_INPUT_LOGIC(BEEP_ON)
	DISCRETE_ONESHOT(NODE_10, BEEPS, 1, 0.1, DISC_ONESHOT_REDGE | DISC_ONESHOT_RETRIG | DISC_OUT_ACTIVE_HIGH)
	DISCRETE_LOGIC_AND(NODE_11, NODE_10, BEEP_ON)
	DISCRETE_SQUAREWAVE(NODE_12, NODE_11, BEEP_PITCH, 1, 20, 0.5, 0)
	DISCRETE_OUTPUT(NODE_12, 32767)
DISCRETE_SOUND_END
static const struct SmallCircuit redCircuit = { beeper, 0.2, false };

#define MACHINE(set) .name = set, UNIVERSAL_PICTURE, .ram = RAM_ALL, .load = boardLoad, .unload = unload, .power = power, .map = turnSet, .line = line, \
	.show = show, .soundRate = SOUND_HERTZ, .ports = { "IN0", "IN1", "DSW1", "DSW2", "FAKE" }, \
	.cpus = { { SMALL_Z80, HERTZ, "maincpu", mainRead, mainWrite, NULL, NULL, false } }
static const struct SmallMachine machines[] = {
	{ MACHINE("zerohour"), .chips = chips },
	{ MACHINE("redclash"), .chips = redChips, .circuit = &redCircuit },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard zerohourBoard = { "Universal zerohour", load, smallUnload, smallPower, smallFrame, smallMode };
