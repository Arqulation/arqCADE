/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/tmnt2.cpp (BSD-3-Clause). */

// Konami's boards of 1990 to 1993 with a 68000, the 052109's three maps and a 053251, which decides by numbers that the program gives it what is
// in front: punkshot and thndrx2 with the 051960's sprites, lgtnfght, blswhstl, tmnt2, ssriders, glfgreat and prmrsocr with the 053245's. The
// last two have a 053936 for the ground, a map that is turned and leans away. Two boards have a chip that helps the program with its sprites and
// keeps it from running without it. And there is a copy of ssriders without that and with other sound.

#include "tmnt2.h"
#include "k16.h"

#include <math.h>
#include <string.h>

enum { MHZ_12 = 12000000, MHZ_16 = 16000000 };
enum Own { PUNKSHOT, LGTNFGHT, SAVES, BLSWHSTL, THNDRX2, SAVES_DIM, SCREEN, SMALL, PLACER, SORTER, BLANK_ON, GLFGREAT, PRMRSOCR, CONVERTER, BALL,
	GLFGREAT_ROMS, PRMRSOCR_ROMS, NOTHING, COPY };
enum { DIM_HOW, DIM, TILE_BANK, GROUND, BALL_SEEN, BLANK_TAKEN };                       // K16.registers
enum { HOW_LIGHTS_NOT = 0x10, HOW_ROMS = 0x20 };                                        // DIM_HOW's bits
enum { GROUND_READS = 0x10, GROUND_BANK = 0x20, SPRITES_BANK = 0x40, GROUND_DOTS = 0x80, GROUND_TEST_DOTS = 0x100 };  // GROUND's
enum { NO_DIM = 0x3E, DIM_MAP_ONLY = 0x10 };                                            // of the 053251's register 5
enum { WORK_AT = 0x104000, WORK_SIZE = 0x4000, LIST_AT = 0x180000, SMALL_AT = 0x4000 / 2, PLACER_AT = 0x4080 / 2 };  // (the last two in K16.ram's words)
enum { GROUND_COLORS = 0x400, GROUND_BEHIND = 0x30, GROUND_COLUMNS = 512, BALL_X = 165, MAMES_BALL_X = 261, BALL_Y = 128 };
// The copy of ssriders: the registers of its maps, from 604000 on, and what K16.registers has of them (how far both maps are down is one of these);
// some of the 052109's; and its list of sprites, in K16.ram's words
enum { COPY_MODE = 0x00A, COPY_DOWN = 0x022, COPY_ACROSS = 0x02A, COPY_BLANK = 0x200, COPY_BANKS_01 = 0x300, COPY_TURN = 0x500, COPY_BANKS_23 = 0x600 };
enum { MODE = TILE_BANK, DOWN = GROUND, ACROSS = BLANK_TAKEN + 1 };
enum { CHIP_ROWS = 0x1A00, CHIP_BANKS_01 = 0x1D80, CHIP_TURN = 0x1E80, CHIP_BANKS_23 = 0x1F00, CHIP_OTHER = 0x2000, CHIP_DOWN = 12 };
enum { COPY_LIST = (0x4000 + 0x4000) / 2, COPY_FAR = 0x80 / 2, COPY_SPRITES = 128, COPY_WORDS = 8 };
enum { CONVERSION = ADC0804_CLOCKS * 90 / 11 };  // dots, for the converter's 10 kilohms and 150 picofarads
#define SHADE 0.6f

static struct {
	struct ArcTiles ground;          // the 053936's tiles,
	const uint8_t* map;              // its map, a byte of each entry after the other,
	const uint8_t* dots;             // and the tiles as they are in the ROMs
	uint32_t dotsSize;
	const uint32_t* levers[4];
	double nearer[0x100];            // of the 053990
} hw;
static struct K053251Order order;    // made for each picture

// --- The colors ---

// Some of the blocks of 256 colors can be made darker, and the sprites' shadows are lights then: where one lies, the color is what it was.
static void dimmed(uint32_t* colors, uint32_t* dark, uint32_t* bright) {
	bool const lights = !(k16.registers[DIM_HOW] & HOW_LIGHTS_NOT);
	unsigned const which = k16.order.registers[5], level = k16.registers[DIM] | (lights ? 8 : 0);
	unsigned blocks = 0;
	if (which != NO_DIM) {
		blocks |= 1u << (order.colors[1] >> 4 & 7);
		if (!(which & DIM_MAP_ONLY)) {
			blocks |= 1u << (order.sprites >> 4 & 7) | 1u << ((order.sprites >> 4 | 1) & 7) | 1u << (order.colors[2] >> 4 & 7);
		}
	}
	for (unsigned i = 0; i < 8; i++) {
		float const left = blocks >> i & 1 ? (float) (1.0 - (1.0 - (double) SHADE) * level / 8) : 1.0f;
		uint32_t* const block = colors + 0x100 * i;
		konamiShade(block, 0x100, (lights ? 1 / SHADE : SHADE) * left, dark + 0x100 * i);
		konamiShade(block, 0x100, left, block);
	}
	(void) bright;
}

// --- The picture ---

static void tile(unsigned layer, unsigned bank, struct K052109Cell* c) {
	c->code |= (c->color & 0x03) << 8 | (c->color & 0x10) << 6 | (c->color & 0x0C) << 9 | bank << 13;
	c->color = order.colors[layer] + (c->color >> 5);
}

static void blswhstlTile(unsigned layer, unsigned bank, struct K052109Cell* c) {
	c->code |= (c->color & 0x01) << 8 | (c->color & 0x10) << 5 | (c->color & 0x0C) << 8 | bank << 12 | (uint32_t) k16.registers[TILE_BANK] << 14;
	c->color = order.colors[layer] + (c->color >> 5);
}

static uint32_t underOf(uint32_t color) {
	return k053251Under(&order, 0x20 | (color & 0x60) >> 2);
}

static void punkshotSprite(struct K051960Cell* c) {
	c->under = underOf(c->color);
	c->code |= (c->color & 0x10) << 9;
	c->color = order.sprites + (c->color & 0x0F);
}

static void thndrx2Sprite(struct K051960Cell* c) {
	c->under = underOf(c->color);
	c->color = order.sprites + (c->color & 0x0F);
}

static void zoomedSprite(struct K05324Cell* c) {
	c->under = underOf(c->color);
	c->color = order.sprites + (c->color & 0x1F);
}

static void prmrsocrSprite(struct K05324Cell* c) {
	zoomedSprite(c);
	c->code |= k16.registers[GROUND] & SPRITES_BANK ? 1u << 14 : 0;
}

static void mapShow(struct KonamiPicture* p, unsigned n, bool filled) {
	k052109Draw(&k16.tiles, &k16Hw.tiles, p, order.map[n], K052109_ALL, filled, (uint8_t) (1 << n));
}

static void mapsShow(struct KonamiPicture* p, bool filled) {
	static const uint8_t sources[K053251_MAPS] = { 2, 4, 3 };
	k053251Order(&order, &k16.order, sources);
	if (!filled) {
		konamiPictureFill(p, 16 * k053251Colors(&k16.order, 0));
	}
	for (unsigned i = 0; i < K053251_MAPS; i++) {
		mapShow(p, i, filled && i == 0);
	}
}

static void punkshotShow(struct KonamiPicture* p) {
	konamiPictureFill(p, 0);
	mapsShow(p, true);
	k051960Draw(&k16.sprites, &k16Hw.sprites, p, K051960_ALL);
}

static void thndrx2Show(struct KonamiPicture* p) {
	mapsShow(p, false);
	k051960Draw(&k16.sprites, &k16Hw.sprites, p, K051960_ALL);
}

static void lgtnfghtShow(struct KonamiPicture* p) {
	mapsShow(p, false);
	k053245Draw(&k16.zoomed, &k16Hw.zoomed, p);
}

// The ground is behind the first map whose number is below 30. The board keeps its color at one dot, for the program to know what the ball has come down on.
// The program lays the ground so that the ball is at that dot: within one of the place here when it comes to rest. (MAME looks 96 dots further right.)
static void groundShow(struct KonamiPicture* p, const struct K053936Wiring* ground) {
	static const uint8_t sources[K053251_MAPS] = { 2, 3, 4 };
	k053251Order(&order, &k16.order, sources);
	order.colors[1] += 8;                       // (MAME: "weird". Nobody knows where the 8 come from.)
	konamiPictureFill(p, 16 * k053251Colors(&k16.order, 0));
	for (unsigned i = 0; i < K053251_MAPS; i++) {
		mapShow(p, i, false);
		if (order.number[i] >= GROUND_BEHIND && (i == K053251_MAPS - 1 || order.number[i + 1] < GROUND_BEHIND)) {
			int const line = BALL_Y - p->top;
			k053936Draw(&k16.turned, ground, p, false, 1);
			if (line >= p->from && line < p->to) {
				k16.registers[BALL_SEEN] = p->dots[line * p->width + (arcMameLike ? MAMES_BALL_X : BALL_X) - p->left];
			}
		}
	}
	k053245Draw(&k16.zoomed, &k16Hw.zoomed, p);
}

static void glfgreatGround(unsigned column, unsigned row, struct K053936Cell* c) {
	unsigned const at = row * GROUND_COLUMNS + column + (k16.registers[GROUND] & GROUND_BANK ? 0x40000 : 0);
	unsigned const high = hw.map[0x100000 + at / 4] >> (2 * (at & 3)) & 3;
	c->dots = hw.ground.dots + (size_t) ((hw.map[0x80000 + at] | (hw.map[at] & 0x3F) << 8) % hw.ground.count) * 256;
	c->color = GROUND_COLORS + 16 * (high << 2 | hw.map[at] >> 6);
}

static void prmrsocrGround(unsigned column, unsigned row, struct K053936Cell* c) {
	unsigned const at = row * GROUND_COLUMNS + column;
	c->dots = hw.ground.dots + (size_t) ((hw.map[0x20000 + at] | (hw.map[at] & 0x1F) << 8) % hw.ground.count) * 256;
	c->color = GROUND_COLORS + 16 * (hw.map[at] >> 5);
}

static void glfgreatShow(struct KonamiPicture* p) {
	static const struct K053936Wiring ground = { .columns = GROUND_COLUMNS, .rows = 512, .right = -11, .endless = true, .cell = glfgreatGround };
	groundShow(p, &ground);
}

static void prmrsocrShow(struct KonamiPicture* p) {
	static const struct K053936Wiring ground = { .columns = GROUND_COLUMNS, .rows = 256, .right = -11, .down = 1, .cell = prmrsocrGround };
	groundShow(p, &ground);
}

// --- The chips that help with the sprites ---

// The 053990 sees the program's bus.
static uint16_t wordAt(uint32_t address) {
	return address < 0x80000 ? ((const uint16_t*) k16Hw.program)[address / 2] : address - WORK_AT < WORK_SIZE ? k16.ram[(address - WORK_AT) / 2]
		: address - LIST_AT < sizeof(k16.list) ? k16.list[(address - LIST_AT) / 2] : 0;
}

static void wordTo(uint32_t address, uint16_t data) {
	if (address - WORK_AT < WORK_SIZE) {
		k16.ram[(address - WORK_AT) / 2] = data;
	} else if (address - LIST_AT < sizeof(k16.list)) {
		k16ListWrite((address - LIST_AT) / 2, data, 0xFFFF);
	}
}

// How far a part of something large is from its middle, once the whole is made larger or smaller. (MAME's curve, from a few points measured on the
// real one, which is a table in the chip.)
static int apart(int place, unsigned zoom) {
	int size = (int) zoom - 0x4F00;
	if (size >= 0) {
		return place + (int) (hw.nearer[size >> 8] * place / 599.250121);
	}
	size = (size >> 3) + (size >> 4) + (size >> 5) + (size >> 6) + (int) zoom;
	return size > 0 ? place * size / 0x4F00 : 0;
}

// It takes one of the program's sprites, and from the work RAM where the whole that it is a part of is and how large, and writes an entry of the
// list. Its registers: the three addresses, then what to do.
static void spritePlace(void) {
	enum { FROM, TO = 2, WHOLE = 4, COMMAND = 8 };
	enum { KEEPS = 0x0014, LEFT = 0x4000, SHOWN = 0x8000 };
	const uint16_t* const r = &k16.ram[PLACER_AT];
	uint32_t const from = (r[FROM] | (uint32_t) (r[FROM + 1] & 0xFF) << 16) & ~1u, to = (r[TO] | (uint32_t) (r[TO + 1] & 0xFF) << 16) & ~1u;
	uint32_t const whole = (r[WHOLE] | (uint32_t) (r[WHOLE + 1] & 0xFF) << 16) & ~1u;
	bool const shadow = (r[COMMAND] & 0xFF) == 1;
	unsigned const shape = wordAt(from + 2), how = wordAt(whole), color = shape & 0x1F, other = wordAt(whole + 42) >> 8;
	unsigned const zoomX = wordAt(whole + 28), zoomY = (how & KEEPS) == KEEPS ? zoomX : wordAt(whole + 30);
	int x = (int16_t) wordAt(from + 4), y = (int16_t) wordAt(from + 6);
	unsigned size = (shape >> 2 & 0x3F00) | (how & SHOWN) | ((how & KEEPS) == KEEPS ? 0x4000 : 0);
	if (how & LEFT) {
		size ^= 0x1000, x = -x;
	}
	if ((how & 0x003B) != 0x0020) {
		x = apart(x, zoomX), y = apart(y, zoomY);
	}
	x += (int16_t) wordAt(whole + 12), y += (int16_t) wordAt(whole + 14) + (shadow ? 0 : (int16_t) wordAt(whole + 16));
	uint16_t const code = wordAt(from);
	wordTo(to, (uint16_t) size);
	wordTo(to + 4, code);
	wordTo(to + 8, (uint16_t) y);
	wordTo(to + 12, (uint16_t) x);
	wordTo(to + 24, (uint16_t) ((shape & 0x0380) | (how & 0x0060) | (color != 0x0F && other <= 0x1F && !shadow ? other : color)));
}

// What ssriders asks its chip for. (MAME has it from a copy of the game that does without.)
static uint16_t sorterRead(void) {
	uint16_t const word = wordAt(0x105A0A);
	switch (wordAt(0x1058FC)) {
	case 0x100B: return 0x0064;
	case 0x6003: return word & 0x000F;
	case 0x6004: return word & 0x001F;
	case 0x6000: return word & 0x0001;
	case 0x0000: case 0x6007: return word & 0x00FF;
	case 0x8ABC: {  // where in a table of what is solid
		int const row = (-(int) wordAt(0x105818) / 8 - 4) & 0x1F, column = ((wordAt(0x105CB0) + wordAt(0x1040C8) - 6) / 8 + 12) & 0x3F;
		return (uint16_t) (row * 0x40 + column);
	}
	default: return 0xFFFF;
	}
}

// It numbers the sprites, the eight classes that the program puts them in one after the other.
static void spritesSort(void) {
	uint8_t number = 1;
	for (unsigned class = 1; class < 0x100; class <<= 1) {
		for (unsigned i = 0; i < K053245_RAM / 16; i++) {
			if (k16.list[64 * i + 3] >> 8 == class) {
				k16.zoomed.ram[16 * i + 1] = number++;
			}
		}
	}
}

// --- The registers ---

static void converterTo(void) {
	adc0804To(&k16.converter, (int64_t) k16Now(), (uint8_t) *hw.levers[k16.registers[GROUND] >> 2 & 3]);
}

static uint16_t groundRom(unsigned n, unsigned at) {
	unsigned const how = k16.registers[GROUND];
	if (n == PRMRSOCR_ROMS) {
		return how & GROUND_DOTS ? hw.dots[at] : (uint16_t) (hw.map[at] << 8 | hw.map[0x20000 + at]);
	}
	if (how & GROUND_TEST_DOTS) {
		uint32_t const place = (how >> 6 & 3) * 0x80000 + at;
		return place < hw.dotsSize ? hw.dots[place] : 0;
	}
	unsigned const bank = how & GROUND_BANK ? 1 : 0;
	return at < 0x40000 ? (uint16_t) (hw.map[bank * 0x40000 + at] << 8 | hw.map[0x80000 + bank * 0x40000 + at])
		: hw.map[0x100000 + bank * 0x10000 + (at & 0x3FFFF) / 4];
}

static uint16_t ownRead(unsigned n, unsigned at, uint16_t mask) {
	switch (n) {
	case SMALL: return k16.ram[SMALL_AT + at];
	case SORTER: return at == 0 ? sorterRead() : 0;
	case CONVERTER:
		converterTo();
		return mask & 0xFF00 ? (uint16_t) (adc0804Read(&k16.converter) << 8) : 0;
	case BALL:
		if (!arcMameLike) {
			k16Change();
		}
		return k16.registers[BALL_SEEN] >> 8 == GROUND_COLORS >> 8 ? k16.registers[BALL_SEEN] & 0xFF : 0;
	case GLFGREAT_ROMS: case PRMRSOCR_ROMS: return groundRom(n, at);
	case COPY: return arcMameLike || 2 * at != COPY_MODE ? 0 : k16.registers[MODE];
	case NOTHING: return k16.cpu.bus;  // punkshot reads there, and hangs if it gets 0 (MAME: a random number)
	default: return 0;
	}
}

static void spriteRoms(void) {  // the bank that the 053245 reads for the program
	k16Hw.zoomed.bank = k16.registers[DIM_HOW] & HOW_ROMS ? 4 : 0;
}

static void prmrsocrSpriteRoms(void) {
	k16Hw.zoomed.bank = k16.registers[GROUND] & SPRITES_BANK ? 4 : 0;
}

static void registerTo(unsigned n, uint16_t data) {  // for those that change the picture
	if (!arcMameLike && k16.registers[n] != data) {
		k16Change();
	}
	k16.registers[n] = data;
}

static void lowWrite(unsigned n, uint8_t data) {
	switch (n) {
	case PUNKSHOT: case LGTNFGHT:
		k16SoundAskOn(data & 0x04, n == LGTNFGHT);
		k16TilesRead(data & 0x08);
		break;
	case SAVES: k16SaveWrite(data & 7); break;
	case BLSWHSTL:
		k16TilesRead(data & 0x08);
		registerTo(TILE_BANK, data >> 7);
		break;
	case THNDRX2:
		k16SaveWrite(data & 7);
		k16SoundAskOn(data & 0x20, true);
		k16TilesRead(data & 0x40);
		break;
	case SAVES_DIM:
		k16SaveWrite(data & 7);
		registerTo(DIM_HOW, data & (HOW_LIGHTS_NOT | HOW_ROMS));
		spriteRoms();
		break;
	case SCREEN:
		k16TilesRead(data & 0x08);
		registerTo(DIM, data >> 4 & 7);
		break;
	case BLANK_ON:
		k16.registers[BLANK_TAKEN] = data & 0x04;
		if (!(data & 0x04)) {
			k16Hold(0, 4, false);
		}
		break;
	default: break;
	}
}

// The copy of ssriders has maps made of parts of its own: they have the 052109's memory and banks, but most registers are elsewhere, one table of
// rows serves whichever of the two moving maps goes by rows, and a word there is all of a row's place. Its sprites come from a second list, which the
// program sorts, and lie where the original's program puts them; turned over they are together with the maps. (MAME knows nothing of all this: the
// maps stand still there and have the wrong banks, and no sprite is seen.)

static void copyWrite(unsigned at, uint16_t data, uint16_t mask) {
	bool const low = mask & 0xFF;
	if (at == COPY_BLANK && low) {
		lowWrite(BLANK_ON, (uint8_t) data);
	}
	if (arcMameLike) {
		return;
	}
	switch (at) {
	case COPY_MODE: k16.registers[MODE] = low ? data & 0xFF : k16.registers[MODE]; break;
	case COPY_DOWN: k16.registers[DOWN] = low ? (k16.registers[DOWN] & 0xFF00) | (data & 0xFF) : k16.registers[DOWN]; break;
	case COPY_DOWN + 2: k16.registers[DOWN] = low ? (uint16_t) (k16.registers[DOWN] & 0xFF) | (uint16_t) (data << 8) : k16.registers[DOWN]; break;
	case COPY_ACROSS: case COPY_ACROSS + 2: {
		uint16_t* const across = &k16.registers[ACROSS + (at - COPY_ACROSS) / 2];
		*across = k16Mixed(*across, data, mask);
		break;
	}
	case COPY_BANKS_01: case COPY_BANKS_23: case COPY_TURN:
		if (low) {
			k16Change();
			k052109Write(&k16.tiles, &k16Hw.tiles, at == COPY_TURN ? CHIP_TURN : at == COPY_BANKS_01 ? CHIP_BANKS_01 : CHIP_BANKS_23, (uint8_t) data);
		}
		break;
	default: break;
	}
}

// The picture begins: where the maps lie, and the sprites in their order.
static void copyShow(void) {
	static const uint8_t places[2][6] = { { 0x03, 0xA3, 0x02, 0xF9, 0xF4, 0 }, { 0x00, 0x5D, 0x03, 0xF9, 0xF4, 3 } };
	const uint8_t* const ram = k16.tiles.ram;
	k16.tiles.shownScroll = (uint8_t) k16.registers[MODE];
	for (unsigned i = 0; i < 2; i++) {
		bool const rows = k16.registers[MODE] >> 3 * i & 2;
		for (unsigned row = 0; row < 0x100; row++) {
			unsigned const at = CHIP_ROWS + 2 * row, x = rows ? (unsigned) ram[at] << 8 | ram[at + CHIP_OTHER] : k16.registers[ACROSS + i];
			k16.tiles.shownX[i][2 * row] = (uint8_t) x, k16.tiles.shownX[i][2 * row + 1] = (uint8_t) (x >> 8);
		}
		k16.tiles.shownY[i][CHIP_DOWN] = (uint8_t) (k16.registers[DOWN] >> 8 * i);
	}
	memcpy(k16.zoomed.registers, places[ram[CHIP_TURN] & 1], sizeof(places[0]));
	for (unsigned i = 0; i < COPY_SPRITES; i++) {
		uint8_t* const sprite = k16.zoomed.shown + 2 * COPY_WORDS * i;
		for (unsigned n = 0; n < COPY_WORDS; n++) {
			uint16_t const word = k16.ram[COPY_LIST + COPY_FAR * i + 2 * n];
			sprite[2 * n] = (uint8_t) (word >> 8), sprite[2 * n + 1] = (uint8_t) word;
		}
		sprite[1] = (uint8_t) i;                 // (its place in the list is its place in the order)
	}
}

static void ownWrite(unsigned n, unsigned at, uint16_t data, uint16_t mask) {
	switch (n) {
	case COPY: copyWrite(2 * at, data, mask); break;
	case SMALL: k16.ram[SMALL_AT + at] = k16Mixed(k16.ram[SMALL_AT + at], data, mask); break;
	case PLACER:
		k16.ram[PLACER_AT + at] = k16Mixed(k16.ram[PLACER_AT + at], data, mask);
		if (at == 12 && (mask & 0xFF00) && k16.ram[PLACER_AT + 8] >> 8 == 0x82) {
			spritePlace();
		}
		break;
	case SORTER:
		if (at == 1) {
			spritesSort();
		}
		break;
	case CONVERTER:
		if (mask & 0xFF00) {
			converterTo();
			adc0804Start(&k16.converter, (int64_t) k16Now(), CONVERSION);
		}
		break;
	case GLFGREAT:
		converterTo();  // (it is about to see another lever)
		registerTo(GROUND, k16Mixed(k16.registers[GROUND], data, mask));
		k16TilesRead(k16.registers[GROUND] & GROUND_READS);
		break;
	case PRMRSOCR:
		registerTo(GROUND, k16Mixed(k16.registers[GROUND], data, mask & 0xFF));
		k16TilesRead(k16.registers[GROUND] & GROUND_READS);
		prmrsocrSpriteRoms();
		if (mask & 0xFF00) {
			k16SaveWrite(data >> 8 & 7);
		}
		break;
	default:
		if (mask & 0xFF) {
			lowWrite(n, (uint8_t) data);
		}
		break;
	}
}

static uint16_t blswhstlPort(unsigned n, uint16_t value) {
	return n == K16_EEPROM ? (uint16_t) ((value & ~3u) | k16Save()) : value;
}

static uint16_t ssridersPort(unsigned n, uint16_t value) {
	return n == K16_EEPROM ? (uint16_t) ((value & ~11u) | k16Save() | (k16InBlank() ? 0 : 8)) : value;
}

static uint16_t highPort(unsigned n, uint16_t value) {  // thndrx2's and prmrsocr's
	return n == K16_P2_EEPROM ? (uint16_t) ((value & ~0x300u) | k16Save() << 8) : value;
}

static uint16_t glfgreatPort(unsigned n, uint16_t value) {
	if (n == K16_P1_P2) {
		converterTo();
		return (uint16_t) ((value & ~0x80u) | (k16.converter.ready ? 0 : 0x80));
	}
	return value;
}

static void sunsetblLine(unsigned line) {
	if (line == K16_BLANK && k16.registers[BLANK_TAKEN]) {
		k16Hold(0, 4, true);
	}
	if (line == K052109_SEEN && !arcMameLike) {
		copyShow();
	}
}

// --- Loading ---

static bool placerLoad(void) {
	for (unsigned i = 0; i < 0x100; i++) {
		hw.nearer[i] = pow(i, 1.891292);
	}
	return true;
}

static bool groundLoad(void) {
	static const struct ArcLayout layout = { .width = 16, .height = 16, .planes = 4, .step = 1024, .plane = { 0, 1, 2, 3 },
		.x = { 4, 0, 12, 8, 20, 16, 28, 24, 36, 32, 44, 40, 52, 48, 60, 56 },
		.y = { 0, 64, 128, 192, 256, 320, 384, 448, 512, 576, 640, 704, 768, 832, 896, 960 } };
	static const char* const tags[4] = { "CONTROLA", "CONTROLB", "CONTROLC", "CONTROLD" };
	const struct ArcMemory* const dots = arcMemory("zoom");
	const struct ArcMemory* const map = arcMemory("zoomtmap");
	struct ArcLayout all = layout;
	if (!dots || !map || dots->size < 0x80000 || map->size < (k16Hw.machine->saves ? 0x40000 : 0x120000)) {
		return false;
	}
	all.count = dots->size / 128;
	hw.map = map->data, hw.dots = dots->data, hw.dotsSize = dots->size;
	for (unsigned i = 0; i < 4; i++) {
		hw.levers[i] = arcPort(tags[i]);
	}
	return arcTilesLoad(&hw.ground, dots, &all);
}

// --- The machines ---

static const struct K16Spot punkshotSpots[] = {
	{ 0x000000, 0x03FFFF, .what = K16_ROM },
	{ 0x080000, 0x083FFF, .what = K16_WORK },
	{ 0x090000, 0x090FFF, .what = K16_SCREEN },
	{ 0x0A0000, 0x0A0001, .what = K16_PORT, .n = K16_DSW1_DSW2 },
	{ 0x0A0002, 0x0A0003, .what = K16_PORT, .n = K16_COINS_DSW3 },
	{ 0x0A0004, 0x0A0005, .what = K16_PORT, .n = K16_P3_P4 },
	{ 0x0A0006, 0x0A0007, .what = K16_PORT, .n = K16_P1_P2 },
	{ 0x0A0020, 0x0A0021, .what = K16_OWN, .n = PUNKSHOT },
	{ 0x0A0040, 0x0A0043, .what = K16_KDSC, .half = K16_LOW },
	{ 0x0A0060, 0x0A007F, .what = K16_ORDER, .half = K16_LOW },
	{ 0x0A0080, 0x0A0081, .what = K16_DOG },
	{ 0x100000, 0x107FFF, .what = K16_TILES_FAR },
	{ 0x110000, 0x110007, .what = K16_SPRITES_SET, .half = K16_EACH },
	{ 0x110400, 0x1107FF, .what = K16_SPRITES, .half = K16_EACH },
	{ 0xFFFFFC, 0xFFFFFF, .what = K16_OWN, .n = NOTHING },
	{ .what = K16_END },
};
static const struct K16Spot lgtnfghtSpots[] = {
	{ 0x000000, 0x03FFFF, .what = K16_ROM },
	{ 0x080000, 0x080FFF, .what = K16_SCREEN },
	{ 0x090000, 0x093FFF, .what = K16_WORK },
	{ 0x0A0000, 0x0A0001, .what = K16_PORT, .n = K16_COINS },
	{ 0x0A0002, 0x0A0003, .what = K16_PORT, .n = K16_P1 },
	{ 0x0A0004, 0x0A0005, .what = K16_PORT, .n = K16_P2 },
	{ 0x0A0006, 0x0A0007, .what = K16_PORT, .n = K16_DSW1 },
	{ 0x0A0008, 0x0A0009, .what = K16_PORT, .n = K16_DSW2 },
	{ 0x0A0010, 0x0A0011, .what = K16_PORT, .n = K16_DSW3 },
	{ 0x0A0018, 0x0A0019, .what = K16_OWN, .n = LGTNFGHT },
	{ 0x0A0020, 0x0A0023, .what = K16_KDSC, .half = K16_LOW },
	{ 0x0A0028, 0x0A0029, .what = K16_DOG },
	{ 0x0B0000, 0x0B3FFF, .what = K16_ZOOMED },
	{ 0x0C0000, 0x0C001F, .what = K16_ZOOMED_SET_FAR, .half = K16_EACH },
	{ 0x0E0000, 0x0E001F, .what = K16_ORDER, .half = K16_LOW },
	{ 0x100000, 0x107FFF, .what = K16_TILES_FAR },
	{ .what = K16_END },
};
static const struct K16Spot blswhstlSpots[] = {
	{ 0x000000, 0x07FFFF, .what = K16_ROM },
	{ 0x180000, 0x183FFF, .what = K16_TILES },
	{ 0x204000, 0x207FFF, .what = K16_WORK },
	{ 0x300000, 0x303FFF, .what = K16_ZOOMED },
	{ 0x400000, 0x400FFF, .what = K16_SCREEN },
	{ 0x500000, 0x50003F, .what = K16_BOXES, .half = K16_LOW },
	{ 0x680000, 0x68001F, .what = K16_ZOOMED_SET_FAR, .half = K16_EACH },
	{ 0x700000, 0x700001, .what = K16_PORT, .n = K16_P1 },
	{ 0x700002, 0x700003, .what = K16_PORT, .n = K16_P2 },
	{ 0x700004, 0x700005, .what = K16_PORT, .n = K16_COINS },
	{ 0x700006, 0x700007, .what = K16_PORT, .n = K16_EEPROM },
	{ 0x700200, 0x700201, .what = K16_OWN, .n = SAVES },
	{ 0x700300, 0x700301, .what = K16_OWN, .n = BLSWHSTL },
	{ 0x700400, 0x700401, .what = K16_DOG },
	{ 0x780600, 0x780603, .what = K16_KDSC, .half = K16_LOW },
	{ 0x780604, 0x780605, .what = K16_ASK },
	{ 0x780700, 0x78071F, .what = K16_ORDER, .half = K16_LOW },
	{ .what = K16_END },
};
static const struct K16Spot glfgreatSpots[] = {
	{ 0x000000, 0x03FFFF, .what = K16_ROM },
	{ 0x100000, 0x103FFF, .what = K16_WORK },
	{ 0x104000, 0x107FFF, .what = K16_ZOOMED },
	{ 0x108000, 0x108FFF, .what = K16_SCREEN },
	{ 0x10C000, 0x10CFFF, .what = K16_TURNED_LINES },
	{ 0x110000, 0x11001F, .what = K16_ZOOMED_SET_FAR, .half = K16_EACH },
	{ 0x114000, 0x11401F, .what = K16_ZOOMED_SET, .half = K16_LOW },
	{ 0x118000, 0x11801F, .what = K16_TURNED },
	{ 0x11C000, 0x11C01F, .what = K16_ORDER, .half = K16_HIGH },
	{ 0x120000, 0x120001, .what = K16_PORT, .n = K16_P1_P2 },
	{ 0x120002, 0x120003, .what = K16_PORT, .n = K16_P3_P4 },
	{ 0x120004, 0x120005, .what = K16_PORT, .n = K16_COINS_DSW3 },
	{ 0x120006, 0x120007, .what = K16_PORT, .n = K16_DSW1_DSW2 },
	{ 0x121000, 0x121001, .what = K16_OWN, .n = BALL },
	{ 0x122000, 0x122001, .what = K16_OWN, .n = GLFGREAT },
	{ 0x123000, 0x123001, .what = K16_OWN, .n = CONVERTER },
	{ 0x124000, 0x124001, .what = K16_DOG },
	{ 0x125000, 0x125003, .what = K16_KDSC, .half = K16_HIGH },
	{ 0x200000, 0x207FFF, .what = K16_TILES_FAR },
	{ 0x300000, 0x3FFFFF, .what = K16_OWN, .n = GLFGREAT_ROMS },
	{ .what = K16_END },
};
static const struct K16Spot prmrsocrSpots[] = {
	{ 0x000000, 0x07FFFF, .what = K16_ROM },
	{ 0x100000, 0x103FFF, .what = K16_WORK },
	{ 0x104000, 0x107FFF, .what = K16_ZOOMED },
	{ 0x108000, 0x108FFF, .what = K16_SCREEN },
	{ 0x10C000, 0x10CFFF, .what = K16_TURNED_LINES },
	{ 0x110000, 0x11001F, .what = K16_ZOOMED_SET_FAR, .half = K16_EACH },
	{ 0x114000, 0x11401F, .what = K16_ZOOMED_SET, .half = K16_LOW },
	{ 0x118000, 0x11801F, .what = K16_TURNED },
	{ 0x11C000, 0x11C01F, .what = K16_ORDER, .half = K16_HIGH },
	{ 0x120000, 0x120001, .what = K16_PORT, .n = K16_P1_COINS },
	{ 0x120002, 0x120003, .what = K16_PORT, .n = K16_P2_EEPROM },
	{ 0x121000, 0x12101F, .what = K16_BOTH, .half = K16_LOW },
	{ 0x122000, 0x122001, .what = K16_OWN, .n = PRMRSOCR },
	{ 0x123000, 0x123001, .what = K16_ASK },
	{ 0x200000, 0x207FFF, .what = K16_TILES_FAR },
	{ 0x280000, 0x280001, .what = K16_DOG },
	{ 0x300000, 0x33FFFF, .what = K16_OWN, .n = PRMRSOCR_ROMS },
	{ .what = K16_END },
};
#define SSRIDERS_SPOTS \
	{ 0x1C0000, 0x1C0001, .what = K16_PORT, .n = K16_P1 }, \
	{ 0x1C0002, 0x1C0003, .what = K16_PORT, .n = K16_P2 }, \
	{ 0x1C0004, 0x1C0005, .what = K16_PORT, .n = K16_P3 }, \
	{ 0x1C0006, 0x1C0007, .what = K16_PORT, .n = K16_P4 }, \
	{ 0x1C0100, 0x1C0101, .what = K16_PORT, .n = K16_COINS }, \
	{ 0x1C0102, 0x1C0103, .what = K16_PORT, .n = K16_EEPROM }, \
	{ 0x1C0200, 0x1C0201, .what = K16_OWN, .n = SAVES_DIM }, \
	{ 0x1C0300, 0x1C0301, .what = K16_OWN, .n = SCREEN }, \
	{ 0x1C0400, 0x1C0401, .what = K16_DOG }, \
	{ 0x1C0500, 0x1C057F, .what = K16_OWN, .n = SMALL }
#define SSRIDERS_LAST_SPOTS \
	{ 0x5A0000, 0x5A001F, .what = K16_ZOOMED_SET_FAR, .half = K16_EACH }, \
	{ 0x5C0600, 0x5C0603, .what = K16_KDSC, .half = K16_LOW }, \
	{ 0x5C0604, 0x5C0605, .what = K16_ASK }, \
	{ 0x5C0700, 0x5C071F, .what = K16_ORDER, .half = K16_LOW }, \
	{ 0x600000, 0x603FFF, .what = K16_TILES }, \
	{ .what = K16_END }
static const struct K16Spot tmnt2Spots[] = {
	{ 0x000000, 0x0FFFFF, .what = K16_ROM },
	{ 0x104000, 0x107FFF, .what = K16_WORK },
	{ 0x140000, 0x140FFF, .what = K16_SCREEN },
	{ 0x180000, 0x183FFF, .what = K16_LIST },
	SSRIDERS_SPOTS,
	{ 0x1C0800, 0x1C081F, .what = K16_OWN, .n = PLACER },
	SSRIDERS_LAST_SPOTS,
};
static const struct K16Spot ssridersSpots[] = {
	{ 0x000000, 0x0BFFFF, .what = K16_ROM },
	{ 0x104000, 0x107FFF, .what = K16_WORK },
	{ 0x140000, 0x140FFF, .what = K16_SCREEN },
	{ 0x180000, 0x183FFF, .what = K16_ZOOMED },
	SSRIDERS_SPOTS,
	{ 0x1C0800, 0x1C0803, .what = K16_OWN, .n = SORTER },
	SSRIDERS_LAST_SPOTS,
};
// The copy's four sprite ROMs have a column of four dots each (from the left: the third, the fourth, the first, the second), two bytes a line with
// the right one first, and the bits of a dot change places in pairs. So read they hold, to the dot, what the original's do (ssriders2's; three of
// ssridersb's were read badly).
#define COLUMN(rom) (rom) * 0x400000 + 8, (rom) * 0x400000 + 12, (rom) * 0x400000, (rom) * 0x400000 + 4
static const struct ArcLayout sunsetblSprites = { .width = 16, .height = 16, .planes = 4, .count = 16384, .step = 256, .plane = { 1, 0, 3, 2 },
	.x = { COLUMN(2), COLUMN(3), COLUMN(0), COLUMN(1) },
	.y = { 0, 16, 32, 48, 64, 80, 96, 112, 128, 144, 160, 176, 192, 208, 224, 240 } };

static const struct K16Spot sunsetblSpots[] = {
	{ 0x000000, 0x0BFFFF, .what = K16_ROM },
	{ 0x104000, 0x107FFF, .what = K16_WORK },
	{ 0x14C000, 0x14CFFF, .what = K16_SCREEN },
	{ 0x14E700, 0x14E71F, .what = K16_ORDER, .half = K16_LOW },
	{ 0x180000, 0x183FFF, .what = K16_ZOOMED },
	{ 0x184000, 0x18FFFF, .what = K16_WORK, .from = 0x4000 },
	{ 0x1C0300, 0x1C0301, .what = K16_OWN, .n = SCREEN },
	{ 0x5A0000, 0x5A001F, .what = K16_ZOOMED_SET_FAR, .half = K16_EACH },
	{ 0x600000, 0x603FFF, .what = K16_TILES },
	{ 0x604000, 0x6047FF, .what = K16_OWN, .n = COPY },
	{ 0xC00000, 0xC00001, .what = K16_PORT, .n = K16_P1 },
	{ 0xC00002, 0xC00003, .what = K16_PORT, .n = K16_P2 },
	{ 0xC00004, 0xC00005, .what = K16_PORT, .n = K16_P3 },
	{ 0xC00006, 0xC00007, .what = K16_PORT, .n = K16_P4 },
	{ 0xC00200, 0xC00201, .what = K16_OWN, .n = SAVES_DIM },
	{ 0xC00404, 0xC00405, .what = K16_PORT, .n = K16_COINS },
	{ 0xC00406, 0xC00407, .what = K16_PORT, .n = K16_EEPROM },
	{ 0xC00600, 0xC00601, .what = K16_OKI, .half = K16_LOW },
	{ .what = K16_END },
};
static const struct K16Spot thndrx2Spots[] = {
	{ 0x000000, 0x03FFFF, .what = K16_ROM },
	{ 0x100000, 0x103FFF, .what = K16_WORK },
	{ 0x200000, 0x200FFF, .what = K16_SCREEN },
	{ 0x300000, 0x30001F, .what = K16_ORDER, .half = K16_LOW },
	{ 0x400000, 0x400003, .what = K16_KDSC, .half = K16_LOW },
	{ 0x500000, 0x50003F, .what = K16_BOXES, .half = K16_LOW },
	{ 0x500100, 0x500101, .what = K16_OWN, .n = THNDRX2 },
	{ 0x500200, 0x500201, .what = K16_PORT, .n = K16_P1_COINS },
	{ 0x500202, 0x500203, .what = K16_PORT, .n = K16_P2_EEPROM },
	{ 0x600000, 0x607FFF, .what = K16_TILES_FAR },
	{ 0x700000, 0x700007, .what = K16_SPRITES_SET, .half = K16_EACH },
	{ 0x700400, 0x7007FF, .what = K16_SPRITES, .half = K16_EACH },
	{ .what = K16_END },
};

#define CHIPS .colors = 2048, .parts = true, .tilesRom = "k052109", .read = ownRead, .write = ownWrite, .workSize = WORK_SIZE
#define ZOOMED .zoomedRom = "k053245"
#define SOUND .roms = { .program = "audiocpu", .kdsc = "k053260" }
static const struct K16Machine machines[] = {
	{ .name = "punkshot", CHIPS, .hertz = MHZ_12, .left = 16, .width = 288, .tilesLevel = 4, .spritesRom = "k051960", .tile = tile, .sprite = punkshotSprite,
		.spots = punkshotSpots, .show = punkshotShow, .sound = &konamiSoundPunkshot, SOUND, .workAt = 0x080000 },
	{ .name = "lgtnfght", CHIPS, ZOOMED, .hertz = MHZ_12, .left = 0, .width = 320, .tilesLevel = 5, .tile = tile, .zoomed = zoomedSprite, .firstIgnored = true,
		.spots = lgtnfghtSpots, .show = lgtnfghtShow, .sound = &konamiSoundLgtnfght, SOUND, .workAt = 0x090000 },
	{ .name = "blswhstl", CHIPS, ZOOMED, .hertz = MHZ_16, .left = 0, .width = 320, .tilesLevel = 4, .tile = blswhstlTile, .zoomed = zoomedSprite, .saves = true,
		.spots = blswhstlSpots, .port = blswhstlPort, .show = lgtnfghtShow, .sound = &konamiSoundBlswhstl, SOUND, .workAt = 0x204000 },
	{ .name = "glfgreat", CHIPS, ZOOMED, .hertz = MHZ_16, .left = 16, .width = 288, .tilesLevel = 5, .tile = tile, .zoomed = zoomedSprite, .load = groundLoad,
		.spots = glfgreatSpots, .port = glfgreatPort, .show = glfgreatShow, .sound = &konamiSoundGlfgreat, SOUND, .workAt = 0x100000 },
	{ .name = "prmrsocr", CHIPS, ZOOMED, .hertz = MHZ_16, .left = 16, .width = 288, .tilesLevel = 5, .tile = tile, .zoomed = prmrsocrSprite, .load = groundLoad,
		.saves = true, .spots = prmrsocrSpots, .port = highPort, .show = prmrsocrShow, .reset = prmrsocrSpriteRoms, .loaded = prmrsocrSpriteRoms,
		.sound = &konamiSoundPrmrsocr, .roms = { .program = "audiocpu", .adpcm = { "k054539" } }, .workAt = 0x100000 },
	{ .name = "tmnt2", CHIPS, ZOOMED, .hertz = MHZ_16, .left = 8, .width = 304, .tilesLevel = 4, .tile = tile, .zoomed = zoomedSprite, .firstIgnored = true,
		.shade = dimmed, .saves = true, .load = placerLoad, .spots = tmnt2Spots, .port = ssridersPort, .show = lgtnfghtShow, .reset = spriteRoms,
		.loaded = spriteRoms, .sound = &konamiSoundTmnt2, SOUND, .workAt = WORK_AT },
	{ .name = "ssriders", CHIPS, ZOOMED, .hertz = MHZ_16, .left = 16, .width = 288, .tilesLevel = 4, .tile = tile, .zoomed = zoomedSprite, .firstIgnored = true,
		.shade = dimmed, .saves = true, .spots = ssridersSpots, .port = ssridersPort, .show = lgtnfghtShow, .reset = spriteRoms, .loaded = spriteRoms,
		.sound = &konamiSoundSsriders, SOUND, .workAt = WORK_AT },
	{ .name = "sunsetbl", CHIPS, ZOOMED, .zoomedLayout = &sunsetblSprites, .hertz = MHZ_16, .left = 16, .width = 288, .tile = tile,
		.zoomed = zoomedSprite, .firstIgnored = true, .shade = dimmed, .saves = true, .spots = sunsetblSpots, .port = blswhstlPort,
		.line = sunsetblLine, .show = lgtnfghtShow, .reset = spriteRoms, .loaded = spriteRoms, .sound = &konamiSoundSunsetbl, .roms = { .oki = "oki" },
		.workAt = WORK_AT },
	{ .name = "thndrx2", CHIPS, .hertz = MHZ_12, .left = 16, .width = 288, .tilesLevel = 4, .spritesRom = "k051960", .tile = tile, .sprite = thndrx2Sprite,
		.saves = true, .spots = thndrx2Spots, .port = highPort, .show = thndrx2Show, .sound = &konamiSoundThndrx2, SOUND, .workAt = 0x100000 },
};

static uint8_t programByte(uint32_t at) {
	return (uint8_t) (at & 1 ? k16Read(at) : k16Read(at) >> 8);
}

// The memory with the copy's settings was never dumped, and with an empty one the picture is turned over. So it starts with what the program itself
// writes there when it is told to go back to the maker's settings: these and its version's name, behind each the sum of it all, the first turned over.
static void copySettings(void) {
	enum { SETTINGS = 0x19D86, NAME = 0x1D9C, NAME_AT = 0x78, SUM = 0x7E, SUM_TURNED = 0x76, SUMS = 2 * 0xFF };
	uint8_t* const to = k16Eeprom.data;
	unsigned sum = SUMS;
	for (unsigned i = 0; i < SUM; i++) {
		if (i < SUM_TURNED || i >= NAME_AT) {
			to[i] = programByte(i < SUM_TURNED ? SETTINGS + i : NAME + i - NAME_AT);
			sum += to[i];
		}
	}
	to[SUM] = (uint8_t) (sum >> 8), to[SUM + 1] = (uint8_t) sum;
	to[SUM_TURNED] = (uint8_t) ~to[SUM], to[SUM_TURNED + 1] = (uint8_t) ~to[SUM + 1];
}

static bool load(char* problem, size_t size) {
	if (!k16Load(machines, sizeof(machines) / sizeof(machines[0]), problem, size)) {
		return false;
	}
	if (k16Hw.machine->line == sunsetblLine && !arcMameLike) {
		copySettings();
	}
	arcWatched[0] = (struct ArcWork) { (uint8_t*) k16.ram, WORK_SIZE, k16Hw.machine->workAt };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) k16.colors, 0x1000, 0 };
	arcWatched[2] = (struct ArcWork) { k16.tiles.ram, sizeof(k16.tiles.ram), 0 };
	arcWatched[3] = (struct ArcWork) { k16.sprites.ram, sizeof(k16.sprites.ram), 0 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) k16.list, sizeof(k16.list), 0 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) k16.turned.lines, sizeof(k16.turned.lines), 0 };
	return true;
}

static void unload(void) {
	arcTilesFree(&hw.ground);
	memset(&hw, 0, sizeof(hw));
	k16Unload();
}

const struct ArcBoard tmnt2Board = { "Konami's boards with a 68000, the 052109 and the 053251", load, unload, k16Power, k16Frame, k16Mode };
