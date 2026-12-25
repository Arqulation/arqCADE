/* Copyright (c) Bryan McPhail, Manuel Abadia, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/thunderx.cpp, aliens.cpp, crimfght.cpp, ajax.cpp, 88games.cpp, blockhl.cpp, bottom9.cpp,
 * mainevt.cpp, chqflag.cpp and spy.cpp (BSD-3-Clause). */

#include "k88.h"
#include "k8.h"

#include <stdlib.h>
#include <string.h>

enum { BANK = 0x2000 };

static void noLines(uint8_t data) {
	(void) data;
}

// The 051960's sprites of two boards, whose PROM lets them go over the text but under one or both of the other maps
static uint32_t underOf(uint32_t color) {
	switch (color & 0x70) {
	case 0x10: return 0;
	case 0x00: return KONAMI_UNDER_4;
	case 0x40: return KONAMI_UNDER_4 | KONAMI_UNDER_2;
	case 0x50: return KONAMI_UNDER_2;
	case 0x30: case 0x70: return KONAMI_UNDER_2 | KONAMI_UNDER_1;
	default: return KONAMI_UNDER_4 | KONAMI_UNDER_2 | KONAMI_UNDER_1;
	}
}

// --- thunderx, scontra, gbusters ---

enum { THUNDERX_COLORS, THUNDERX_RAM, THUNDERX_PMC };  // what is at 5800
#define top k8.more[0]
#define front k8.video

static void thunderxTile(unsigned layer, unsigned bank, struct K052109Cell* c) {
	static const uint8_t first[3] = { 48, 0, 16 };
	c->code |= (c->color & 0x1F) << 8 | bank << 13;
	c->color = first[layer] + (c->color >> 5);
}

static void gbustersTile(unsigned layer, unsigned bank, struct K052109Cell* c) {
	static const uint8_t first[3] = { 48, 0, 16 };
	c->code |= (c->color & 0x0D) << 8 | (c->color & 0x10) << 5 | bank << 12;
	c->color = first[layer] + (c->color >> 5);
}

static void thunderxSprite(struct K051960Cell* c) {
	static const uint32_t under[4] = { 0, KONAMI_UNDER_2 | KONAMI_UNDER_1, KONAMI_UNDER_2, 0xFFFF };
	c->under = under[c->color >> 4 & 3];
	c->color = 32 + (c->color & 15);
}

static void thunderxShow(struct KonamiPicture* p) {
	konamiPictureFill(p, 0);
	k052109Draw(&k8.tiles, &k8Hw.tiles, p, 1, K052109_ALL, true, 0);
	k052109Draw(&k8.tiles, &k8Hw.tiles, p, front ? 2 : 1, K052109_ALL, false, 1);
	k052109Draw(&k8.tiles, &k8Hw.tiles, p, front ? 1 : 2, K052109_ALL, false, 2);
	k051960Draw(&k8.sprites, &k8Hw.sprites, p, K051960_ALL);
	k052109Draw(&k8.tiles, &k8Hw.tiles, p, 0, K052109_ALL, false, 0);
}

// Which of the two moving maps is in front is a line of the PROM too. scontra has one for shadows, the other two have none.
static const struct KonamiMixWiring thunderxMixer = { .from = { MIX_A, MIX_B, MIX_SPRITES, MIX_FIXED }, .dots = { 15, 15, 15, 15 }, .solid = { 0x01, 0x02, 0x04, 0x08 },
	.first = 4, .bits = { [2] = { 0x10, 0x20 } } };
static const struct KonamiMixWiring scontraMixer = { .from = { MIX_A, MIX_B, MIX_SPRITES, MIX_FIXED }, .dots = { 15, 15, 15, 15 }, .solid = { 0x01, 0x02, 0x04, 0x08 },
	.first = 4, .bits = { [2] = { 0x10, 0x20 } }, .shadow = 0x40 };

static void thunderxMixed(struct KonamiPicture* p) {
	k8Mix(p, front ? 0x40 : 0);
}

static void scontraMixed(struct KonamiPicture* p) {
	k8Mix(p, front ? 0x80 : 0);
}

static void thunderxMap(void) {
	unsigned const bank = k8.bank & 15;
	uint8_t* const upper = top == THUNDERX_COLORS ? k8.colors : top == THUNDERX_RAM ? k8.ram + 0x1800 : k8.test & 2 ? k8.shared : NULL;
	k8Map(0x4000, 0x57FF, k8.ram, k8.ram);
	k8Map(0x5800, 0x5FFF, upper, upper);
	k8Map(0x6000, 0x7FFF, k8Rom((bank < 8 ? bank & 3 : bank) * BANK, BANK), NULL);
	k8Map(0x8000, 0xFFFF, k8Rom(0x8000, 0x8000), NULL);
}

static void thunderxLines(uint8_t data) {
	k8.bank = data;
	thunderxMap();
}

// What the 052591 does with the one program that it is given: a square around each object of one list against those of another
static void thunderxCollide(void) {
	enum { SIZE = 0x800, FLAGS = 0, WIDTH, HEIGHT, X, Y, NEXT };
	uint8_t* const ram = k8.shared;
	bool const wide = ram[5] < 16;                 // thunderxa's first list has its place in two bytes, by a program of its own
	unsigned const end = ram[0] << 8 | ram[1], endOther = ram[2], mask = ram[3], maskOther = ram[4];
	unsigned const other = ram[wide ? 7 : 6], marked = wide ? 0x136 : 0xE6;
	for (unsigned at = wide ? (unsigned) (ram[5] << 8 | ram[6]) : ram[5]; at < end && at + NEXT <= SIZE; at += NEXT) {
		uint8_t* const a = ram + at;
		if (!(a[FLAGS] & mask)) {
			continue;
		}
		for (unsigned i = other; i < endOther; i += NEXT) {
			uint8_t* const b = ram + i;
			if ((b[FLAGS] & maskOther) && a[WIDTH] + b[WIDTH] >= abs(b[X] - a[X]) && a[HEIGHT] + b[HEIGHT] >= abs(b[Y] - a[Y])) {
				b[FLAGS] = (uint8_t) ((b[FLAGS] & 0x8F) | 0x10);
				if (at + Y >= marked) {
					a[FLAGS] = (uint8_t) ((a[FLAGS] & 0x9B) | (b[FLAGS] & 4) | 0x10);
				}
				break;
			}
		}
	}
	k8Due(100);  // (MAME's guess: nobody has measured the time it takes)
}

static void thunderxDone(void) {
	arc6809Ask(&k8.cpu, 0, K8_BY_BOARD);
}

static uint8_t thunderxRead(uint16_t address) {
	switch (address) {
	case 0x1F90: return k8Port(K8_SYSTEM);
	case 0x1F91: return k8Port(K8_P1);
	case 0x1F92: return k8Port(K8_P2);
	case 0x1F93: return k8Port(K8_DSW3);
	case 0x1F94: return k8Port(K8_DSW1);
	case 0x1F95: return k8Port(K8_DSW2);
	case 0x1F98: return k8.test;
	default: return address < 0x4000 ? k8ChipsRead(address) : 0;
	}
}

static void thunderxCommon(uint16_t address, uint8_t data) {
	switch (address) {
	case 0x1F84: k8Latch(data); break;
	case 0x1F88: k8SoundAsk(); break;
	case 0x1F8C: k8Watchdog(); break;
	case 0x1F98:
		k8.tiles.romRead = data & 1;
		k8.test = data;
		break;
	default:
		if (address < 0x4000) {
			k8ChipsWrite(address, data);
		}
		break;
	}
}

static void scontraWrite(uint16_t address, uint8_t data) {
	if (address == 0x1F80) {
		k8.bank = data & 15;
		top = data & 0x10 ? THUNDERX_RAM : THUNDERX_COLORS, front = data >> 7;
		thunderxMap();
	} else {
		thunderxCommon(address, data);
	}
}

static void thunderxWrite(uint16_t address, uint8_t data) {
	if (address == 0x1F80) {
		top = data & 0x10 ? THUNDERX_PMC : data & 1 ? THUNDERX_RAM : THUNDERX_COLORS, front = data >> 3 & 1;
		thunderxMap();
	} else {
		if (address == 0x1F98 && (data & 4) && !(k8.test & 4)) {
			thunderxCollide();
		}
		thunderxCommon(address, data);
		if (address == 0x1F98) {
			thunderxMap();
		}
	}
}

static void gbustersWrite(uint16_t address, uint8_t data) {
	if (address == 0x1F80) {
		top = data & 1 ? THUNDERX_RAM : THUNDERX_COLORS, front = data >> 3 & 1;
		thunderxMap();
	} else {
		thunderxCommon(address, data);
	}
}
#undef top
#undef front

// --- aliens, crimfght ---

static void aliensTile(unsigned layer, unsigned bank, struct K052109Cell* c) {
	c->code |= (c->color & 0x3F) << 8 | bank << 14;
	c->color = layer * 4 + (c->color >> 6);
}

static void aliensSprite(struct K051960Cell* c) {
	c->code |= (c->color & 0x80) << 6;
	c->under = underOf(c->color);
	c->color = 16 + (c->color & 15);
	c->shadow = false;
}

static void aliensShow(struct KonamiPicture* p) {
	konamiPictureFill(p, 0);
	k052109Draw(&k8.tiles, &k8Hw.tiles, p, 1, K052109_ALL, true, 0);
	k052109Draw(&k8.tiles, &k8Hw.tiles, p, 1, K052109_ALL, false, 1);
	k052109Draw(&k8.tiles, &k8Hw.tiles, p, 2, K052109_ALL, false, 2);
	k052109Draw(&k8.tiles, &k8Hw.tiles, p, 0, K052109_ALL, false, 4);
	k051960Draw(&k8.sprites, &k8Hw.sprites, p, K051960_ALL);
}

static const struct KonamiMixWiring aliensMixer = { .from = { MIX_A, MIX_B, MIX_SPRITES, MIX_FIXED }, .dots = { 15, 15, 15, 15 }, .solid = { 0x01, 0x02, 0x04, 0x08 },
	.first = 4, .bits = { [2] = { 0x40, 0x20, 0x10 } }, .shadow = 0x80 };

static void mixedAll(struct KonamiPicture* p) {
	k8Mix(p, 0);
}

static void lowMap(bool colors) {
	uint8_t* const first = colors ? k8.colors : k8.ram;
	k8Map(0x0000, 0x03FF, first, first);
	k8Map(0x0400, 0x1FFF, k8.ram + 0x400, k8.ram + 0x400);
}

static void aliensMap(void) {
	unsigned const bank = k8.bank & 31;
	lowMap(k8.video & 0x20);
	k8Map(0x2000, 0x3FFF, bank < 24 ? k8Rom(bank * BANK, BANK) : NULL, NULL);
	k8Map(0x8000, 0xFFFF, k8Rom(0x28000, 0x8000), NULL);
}

static void aliensLines(uint8_t data) {
	k8.bank = data;
	aliensMap();
}

static uint8_t aliensRead(uint16_t address) {
	switch (address) {
	case 0x5F80: return k8Port(K8_DSW3);
	case 0x5F81: return k8Port(K8_P1);
	case 0x5F82: return k8Port(K8_P2);
	case 0x5F83: return k8Port(K8_DSW2);
	case 0x5F84: return k8Port(K8_DSW1);
	case 0x5F88:
		k8Watchdog();
		return 0;
	default: return address >= 0x4000 && address < 0x8000 ? k8ChipsRead(address - 0x4000u) : 0;
	}
}

static void aliensWrite(uint16_t address, uint8_t data) {
	if (address == 0x5F88) {
		k8.video = data;
		k8.tiles.romRead = data >> 6 & 1;
		aliensMap();
	} else if (address == 0x5F8C) {
		k8Latch(data);
	} else if (address >= 0x4000 && address < 0x8000) {
		k8ChipsWrite(address - 0x4000u, data);
	}
}

static void crimfghtTile(unsigned layer, unsigned bank, struct K052109Cell* c) {
	c->turnX = c->color & 0x20;
	c->code |= (c->color & 0x1F) << 8 | bank << 13;
	c->color = layer * 4 + (c->color >> 6);
}

static void crimfghtSprite(struct K051960Cell* c) {
	c->under = underOf(c->color);
	c->color = 16 + (c->color & 15);
}

static void crimfghtMap(void) {
	lowMap(k8.bank & 0x20);
	k8Map(0x6000, 0x7FFF, k8Rom((k8.bank & 15u) * BANK, BANK), NULL);
	k8Map(0x8000, 0xFFFF, k8Rom(0x18000, 0x8000), NULL);
}

static void crimfghtLines(uint8_t data) {
	k8.bank = data;
	k8.tiles.romRead = data >> 6 & 1;
	crimfghtMap();
}

static uint8_t crimfghtRead(uint16_t address) {
	switch (address) {
	case 0x3F80: return (uint8_t) ((k8Port(K8_SYSTEM) & 0x0F) | 0x10 | (k8.bank & 0xE0));  // (three of the processor's pins can be read back)
	case 0x3F81: return k8Port(K8_P1);
	case 0x3F82: return k8Port(K8_P2);
	case 0x3F83: return k8Port(K8_DSW2);
	case 0x3F84: return k8Port(K8_DSW3);
	case 0x3F85: return k8Port(K8_P3);
	case 0x3F86: return k8Port(K8_P4);
	case 0x3F87: return k8Port(K8_DSW1);
	case 0x3F88: case 0x3F89: case 0x3F8A: case 0x3F8B:
		k8Watchdog();
		return 0;
	default: return address >= 0x2000 && address < 0x6000 ? k8ChipsRead(address - 0x2000u) : 0;
	}
}

static void crimfghtWrite(uint16_t address, uint8_t data) {
	if ((address & ~3) == 0x3F8C) {
		k8LatchAsk(data);
	} else if ((address & ~3) != 0x3F88 && address >= 0x2000 && address < 0x6000) {
		k8ChipsWrite(address - 0x2000u, data);
	}
}

// --- blockhl ---

static void blockhlTile(unsigned layer, unsigned bank, struct K052109Cell* c) {
	(void) bank;
	c->code |= (c->color & 0x0F) << 8;
	c->color = 16 * layer + (c->color >> 5);
}

static void blockhlSprite(struct K051960Cell* c) {
	c->under = c->color & 0x10 ? KONAMI_UNDER_1 : 0;
	c->color = 48 + (c->color & 15);
}

static void blockhlShow(struct KonamiPicture* p) {
	konamiPictureFill(p, 0);
	k052109Draw(&k8.tiles, &k8Hw.tiles, p, 2, K052109_ALL, true, 0);
	k052109Draw(&k8.tiles, &k8Hw.tiles, p, 1, K052109_ALL, false, 1);
	k051960Draw(&k8.sprites, &k8Hw.sprites, p, K051960_ALL);
	k052109Draw(&k8.tiles, &k8Hw.tiles, p, 0, K052109_ALL, false, 0);
}

static const struct KonamiMixWiring blockhlMixer = { .from = { MIX_FIXED, MIX_A, MIX_B, MIX_SPRITES }, .dots = { 15, 15, 15, 15 }, .solid = { 0x08, 0x01, 0x02, 0x04 },
	.first = 4, .bits = { [3] = { 0x10, 0x20, 0x40 } }, .shadow = 0x80 };

static void blockhlMap(void) {
	uint8_t* const upper = k8.bank & 0x20 ? k8.ram + 0x1800 : k8.colors;
	k8Map(0x4000, 0x57FF, k8.ram, k8.ram);
	k8Map(0x5800, 0x5FFF, upper, upper);
	k8Map(0x6000, 0x7FFF, k8Rom((k8.bank & 3u) * BANK, BANK), NULL);
	k8Map(0x8000, 0xFFFF, k8Rom(0x8000, 0x8000), NULL);
}

static void blockhlLines(uint8_t data) {
	k8.bank = data;
	k8.tiles.romRead = data >> 6 & 1;
	blockhlMap();
}

static uint8_t blockhlRead(uint16_t address) {
	switch (address) {
	case 0x1F94: return k8Port(K8_DSW3);
	case 0x1F95: return k8Port(K8_P1);
	case 0x1F96: return k8Port(K8_P2);
	case 0x1F97: return k8Port(K8_DSW1);
	case 0x1F98: return k8Port(K8_DSW2);
	default: return address < 0x4000 ? k8ChipsRead(address) : 0;
	}
}

static void blockhlWrite(uint16_t address, uint8_t data) {
	switch (address) {
	case 0x1F84: k8Latch(data); break;
	case 0x1F88: k8SoundAsk(); break;
	case 0x1F8C: k8Watchdog(); break;
	default:
		if (address < 0x4000) {
			k8ChipsWrite(address, data);
		}
		break;
	}
}

// --- ajax: a 6309 beside the first processor has the tiles and the map that turns ---

static void ajaxTile(unsigned layer, unsigned bank, struct K052109Cell* c) {
	static const uint8_t first[3] = { 64, 0, 32 };
	c->code |= (c->color & 0x0F) << 8 | bank << 12;
	c->color = first[layer] + (c->color >> 4);
}

static void ajaxSprite(struct K051960Cell* c) {
	c->under = (c->color & 0x10 ? KONAMI_UNDER_4 : 0u) | (c->color & 0x40 ? 0u : KONAMI_UNDER_2) | (c->color & 0x20 ? KONAMI_UNDER_1 : 0u);
	c->color = 16 + (c->color & 15);
}

static void ajaxZoom(struct K051316Cell* c) {
	c->code |= (c->color & 7) << 8;
	c->color = 6 + (c->color >> 3 & 1);
}

static void ajaxShow(struct KonamiPicture* p) {
	konamiPictureFill(p, 2047);
	k052109Draw(&k8.tiles, &k8Hw.tiles, p, 2, K052109_ALL, false, 1);
	for (unsigned turn = 0; turn < 2; turn++) {
		if (turn == !(k8.video & 8)) {
			k051316Draw(&k8.turned[0], &k8Hw.turned[0], p, K051316_SEEN, 4);
		} else {
			k052109Draw(&k8.tiles, &k8Hw.tiles, p, 1, K052109_ALL, false, 2);
		}
	}
	k051960Draw(&k8.sprites, &k8Hw.sprites, p, K051960_ALL);
	k052109Draw(&k8.tiles, &k8Hw.tiles, p, 0, K052109_ALL, false, 0);
}

static const struct KonamiMixWiring ajaxMixer = { .from = { MIX_TURNED, MIX_SPRITES, MIX_B, MIX_A }, .dots = { 127, 15, 15, 15 }, .solid = { 0x08, 0x04, 0x02, 0x01 },
	.first = 4, .bits = { [1] = { 0x40, 0x20, 0x10 } }, .shadow = 0x80, .turned = 0x50 };

static void ajaxMixed(struct KonamiPicture* p) {
	k8Mix(p, k8.video & 8 ? 0 : 0x100);
	k052109Draw(&k8.tiles, &k8Hw.tiles, p, 0, K052109_ALL, false, 0);  // (this one doesn't go through the PROM)
}

static void ajaxMap(void) {
	unsigned const bank = (k8.video & 0x80 ? 0u : 4u) + (k8.video & 7u), second = k8.secondBank & 15u;
	struct Arc6809Bus* const b = &k8Hw.secondBus;
	k8Map(0x1000, 0x1FFF, k8.colors, k8.colors);
	k8Map(0x2000, 0x3FFF, k8.shared, k8.shared);
	k8Map(0x4000, 0x5FFF, k8.ram, k8.ram);
	k8Map(0x6000, 0x7FFF, k8Rom((bank < 4 ? bank : bank + 4) * BANK, BANK), NULL);
	k8Map(0x8000, 0xFFFF, k8Rom(0x8000, 0x8000), NULL);
	arc6809Map(b, 0x0000, 0x07FF, k8.turned[0].ram, k8.turned[0].ram);
	arc6809Map(b, 0x2000, 0x3FFF, k8.shared, k8.shared);
	arc6809Map(b, 0x8000, 0x9FFF, second < 9 ? k8Hw.secondProgram + second * BANK : NULL, NULL);
	arc6809Map(b, 0xA000, 0xFFFF, k8Hw.secondProgram + 0x12000, NULL);
}

static bool ajaxLoad(void) {
	return k8Hw.secondProgram && k8Hw.secondSize >= 0x18000;
}

static uint8_t ajaxRead(uint16_t address) {
	if (address < 0x01C1) {
		switch (address >> 6) {
		case 4: return k8Port(K8_P2);
		case 6: return address & 2 ? k8Port(address & 1 ? K8_DSW2 : K8_DSW1) : k8Port(address & 1 ? K8_P1 : K8_SYSTEM);
		case 7: return k8Port(K8_DSW3);
		default: return 0;  // (0: nothing is there, but clearing a byte reads it first)
		}
	}
	if (address >= 0x0800 && address < 0x0808) {
		return k051937Read(&k8.sprites, &k8Hw.sprites, address & 7, (int64_t) k8Now() * 4);
	}
	return address >= 0x0C00 && address < 0x1000 ? k051960Read(&k8.sprites, &k8Hw.sprites, address & 0x3FF) : 0;
}

static void ajaxWrite(uint16_t address, uint8_t data) {
	if (address < 0x01C1) {
		switch (address >> 6) {
		case 0:
			if (address) {
				k8Watchdog();
			} else if (k8.secondBank & 0x10) {
				k8SecondTo(k8Now());
				arc6809Ask(&k8.second, 0, K8_BY_BOARD);
			}
			break;
		case 1: k8SoundAsk(); break;
		case 2: k8Latch(data); break;
		case 3:
			k8.video = data;
			ajaxMap();
			break;
		default: break;  // (5: lamps, and what shakes the lever and the panel)
		}
	} else if (address >= 0x0800 && address < 0x0808) {
		k051937Write(&k8.sprites, &k8Hw.sprites, address & 7, data);
	} else if (address >= 0x0C00 && address < 0x1000) {
		k051960Write(&k8.sprites, address & 0x3FF, data);
	}
}

static uint8_t ajaxSecondRead(uint16_t address) {
	if (address >= 0x1000 && address < 0x1800) {
		return k051316RomRead(&k8.turned[0], &k8Hw.turned[0], address & 0x7FF);
	}
	return address >= 0x4000 && address < 0x8000 ? k052109Read(&k8.tiles, &k8Hw.tiles, address - 0x4000u) : 0;
}

static void ajaxSecondWrite(uint16_t address, uint8_t data) {
	if (address >= 0x0800 && address < 0x0810) {
		k051316Write(&k8.turned[0], address & 15, data);
	} else if (address == 0x1800) {
		k8.secondBank = data;
		k8.tiles.romRead = data >> 6 & 1, k8.turned[0].endless = data >> 5 & 1;
		ajaxMap();
	} else if (address >= 0x4000 && address < 0x8000) {
		k052109Write(&k8.tiles, &k8Hw.tiles, address - 0x4000u, data);
	}
}

// --- 88games ---

static void gamesTile(unsigned layer, unsigned bank, struct K052109Cell* c) {
	static const uint8_t first[3] = { 64, 0, 16 };
	c->code |= (c->color & 0x0F) << 8 | bank << 12;
	c->color = first[layer] + (c->color >> 4);
}

static void gamesSprite(struct K051960Cell* c) {
	c->under = c->color >> 5 & 1;
	c->color = 32 + (c->color & 15);
}

static void gamesZoom(struct K051316Cell* c) {
	c->code |= (c->color & 7) << 8;
	c->color = 48 + (c->color >> 3 & 7) + (c->color >> 4 & 8);
}

static void gamesShow(struct KonamiPicture* p) {
	struct K8Hw* const h = &k8Hw;
	konamiPictureFill(p, 0);
	if (k8.bank & 0x80) {
		k052109Draw(&k8.tiles, &h->tiles, p, 0, K052109_ALL, true, 0);
		k051960Draw(&k8.sprites, &h->sprites, p, 1);
		k052109Draw(&k8.tiles, &h->tiles, p, 2, K052109_ALL, false, 0);
		k052109Draw(&k8.tiles, &h->tiles, p, 1, K052109_ALL, false, 0);
		k051960Draw(&k8.sprites, &h->sprites, p, 0);
		k051316Draw(&k8.turned[0], &h->turned[0], p, K051316_SEEN, 0);
	} else {
		k052109Draw(&k8.tiles, &h->tiles, p, 2, K052109_ALL, true, 0);
		k051316Draw(&k8.turned[0], &h->turned[0], p, K051316_SEEN, 0);
		k051960Draw(&k8.sprites, &h->sprites, p, 0);
		k052109Draw(&k8.tiles, &h->tiles, p, 1, K052109_ALL, false, 0);
		k051960Draw(&k8.sprites, &h->sprites, p, 1);
		k052109Draw(&k8.tiles, &h->tiles, p, 0, K052109_ALL, false, 0);
	}
}

static void gamesMap(void) {
	const uint8_t* const rom = k8Rom(0x10000 + (k8.bank & 7u) * BANK, BANK);
	bool const plain = k8.bank & 0x10;
	uint8_t* const map = k8.turned[0].ram;
	k8Map(0x0000, 0x0FFF, rom, NULL);
	k8Map(0x1000, 0x1FFF, k8.bank & 8 ? k8.colors : rom ? rom + 0x1000 : NULL, k8.colors);
	k8Map(0x2000, 0x37FF, k8.ram, k8.ram);
	k8Map(0x3800, 0x3FFF, plain ? k8.ram + 0x1800 : k8.video ? NULL : map, plain ? k8.ram + 0x1800 : map);
	k8Map(0x8000, 0xFFFF, k8Rom(0x8000, 0x8000), NULL);
}

static bool gamesLoad(void) {
	arcKept = (struct ArcKept) { k8.ram + 0x1000, 0x800 };
	memset(arcKept.data, 0, arcKept.size);
	return true;
}

static void gamesLines(uint8_t data) {
	k8.bank = data;
	k8.tiles.romRead = data >> 5 & 1;
	gamesMap();
}

static uint8_t gamesRead(uint16_t address) {
	switch (address) {
	case 0x5F94: return k8Port(K8_IN0);
	case 0x5F95: return k8Port(K8_IN1);
	case 0x5F96: return k8Port(K8_IN2);
	case 0x5F97: return k8Port(K8_DSW1);
	case 0x5F9B: return k8Port(K8_DSW2);
	default:
		if (address >= 0x3800 && address < 0x4000) {
			return k051316RomRead(&k8.turned[0], &k8Hw.turned[0], address & 0x7FF);
		}
		return address >= 0x4000 && address < 0x8000 ? k8ChipsRead(address - 0x4000u) : 0;
	}
}

static void gamesWrite(uint16_t address, uint8_t data) {
	switch (address) {
	case 0x5F84:
		k8.video = data >> 2 & 1;
		gamesMap();
		break;
	case 0x5F88: k8Watchdog(); break;
	case 0x5F8C: k8Latch(data); break;
	case 0x5F90: k8SoundAsk(); break;
	default:
		if (address >= 0x5FC0 && address < 0x5FD0) {
			k051316Write(&k8.turned[0], address & 15, data);
		} else if (address >= 0x4000 && address < 0x8000) {
			k8ChipsWrite(address - 0x4000u, data);
		}
		break;
	}
}

// --- bottom9 ---

#define control k8.more[0]

static void bottom9Tile(unsigned layer, unsigned bank, struct K052109Cell* c) {
	(void) bank;
	c->code |= (c->color & 0x3F) << 8;
	c->color = (layer == 2 ? 16 : 0) + (c->color >> 6);
}

static void bottom9Sprite(struct K051960Cell* c) {
	c->under = KONAMI_UNDER_4 | (c->color & 0x10 ? KONAMI_UNDER_1 : 0u) | (c->color & 0x20 ? 0u : KONAMI_UNDER_2);
	c->color = 32 + (c->color & 15);
}

static void bottom9Zoom(struct K051316Cell* c) {
	c->code |= (c->color & 3) << 8;
	c->color = 48 + (c->color >> 2 & 15);
}

static void bottom9Show(struct KonamiPicture* p) {
	konamiPictureFill(p, 0);
	if (!(control & 8)) {
		k051316Draw(&k8.turned[0], &k8Hw.turned[0], p, K051316_SEEN, 1);
		k052109Draw(&k8.tiles, &k8Hw.tiles, p, 2, K052109_ALL, false, 2 | KONAMI_ALONE);
		k052109Draw(&k8.tiles, &k8Hw.tiles, p, 1, K052109_ALL, false, 4 | KONAMI_ALONE);
		k051960Draw(&k8.sprites, &k8Hw.sprites, p, K051960_ALL);
	}
}

static const struct KonamiMixWiring bottom9Mixer = { .from = { MIX_A, MIX_B, MIX_SPRITES, MIX_TURNED }, .dots = { 15, 15, 15, 15 }, .solid = { 0x01, 0x02, 0x04, 0x08 },
	.first = 4, .bits = { [2] = { 0x10, 0x20 } }, .shadow = 0x40 };

static void bottom9Mixed(struct KonamiPicture* p) {
	if (control & 8) {
		konamiPictureFill(p, 0);
	} else {
		k8Mix(p, 0);
	}
}

static void bottom9Map(void) {
	unsigned const bank = k8.bank & 0x10 ? 8 + (k8.bank >> 1 & 3u) : k8.bank >> 1 & 7u;
	bool const other = control & 0x20;
	uint8_t* const map = other ? NULL : k8.turned[0].ram;
	k8Map(0x0000, 0x07FF, control & 0x10 ? NULL : map, map);
	k8Map(0x2000, 0x27FF, other ? NULL : k8.colors, other ? NULL : k8.colors);
	k8Map(0x4000, 0x5FFF, k8.ram, k8.ram);
	k8Map(0x6000, 0x7FFF, k8Rom(bank * BANK, BANK), NULL);
	k8Map(0x8000, 0xFFFF, k8Rom(0x18000, 0x8000), NULL);
}

static uint8_t bottom9Read(uint16_t address) {
	switch (address) {
	case 0x1FD0: return k8Port(K8_SYSTEM);
	case 0x1FD1: return k8Port(K8_P1);
	case 0x1FD2: return k8Port(K8_P2);
	case 0x1FD3: return k8Port(K8_DSW1);
	case 0x1FE0: return k8Port(K8_DSW2);
	default:
		if (address < 0x0800 && !(control & 0x20)) {
			return k051316RomRead(&k8.turned[0], &k8Hw.turned[0], address);
		}
		return address < 0x4000 ? k8ChipsRead(address) : 0;
	}
}

static void bottom9Write(uint16_t address, uint8_t data) {
	switch (address) {
	case 0x1F80:
		k8.bank = data;
		bottom9Map();
		break;
	case 0x1F90:
		control = data;
		k8.tiles.romRead = data >> 2 & 1;
		bottom9Map();
		break;
	case 0x1FA0: k8Watchdog(); break;
	case 0x1FB0: k8Latch(data); break;
	case 0x1FC0: k8SoundAsk(); break;
	default:
		if (address >= 0x1FF0 && address < 0x2000) {
			k051316Write(&k8.turned[0], address & 15, data);
		} else if (address < 0x4000) {
			k8ChipsWrite(address, data);
		}
		break;
	}
}

static void bottom9Line(unsigned line) {
	if ((line & 31) == 16 && (konamiSoundMasks() & 1)) {
		konamiSoundNmi();
	}
}
#undef control

// --- mainevt, devstors ---

static void mainevtTile(unsigned layer, unsigned bank, struct K052109Cell* c) {
	static const uint8_t first[3] = { 0, 8, 4 };
	(void) bank;
	c->turnX = c->color & 2;
	c->kind = layer == 2 ? c->color >> 5 & 1 : 0;  // in front of some sprites, or behind
	c->code |= (c->color & 0x01) << 8 | (c->color & 0x1C) << 7;
	c->color = first[layer] + (c->color >> 6) + (k8Mixing() ? c->kind * MIX_COLORS / 16u : 0u);
}

static void devstorsTile(unsigned layer, unsigned bank, struct K052109Cell* c) {
	(void) bank;
	c->code |= (c->color & 0x01) << 8 | (c->color & 0x3C) << 7;
	c->color = (layer == 2 ? 4 : 0) + (c->color >> 6);
}

static void mainevtSprite(struct K051960Cell* c) {
	c->under = c->color & 0x20 ? KONAMI_UNDER_8 : KONAMI_UNDER_8 | KONAMI_UNDER_4 | (c->color & 0x40 ? 0u : KONAMI_UNDER_2);
	c->color = 12 + (c->color & 3);
}

static void devstorsSprite(struct K051960Cell* c) {
	c->under = 0;
	c->color = 8 + (c->color & 7);
}

static void mainevtShow(struct KonamiPicture* p) {
	konamiPictureFill(p, 0);
	k052109Draw(&k8.tiles, &k8Hw.tiles, p, 1, K052109_ALL, true, 1);
	k052109Draw(&k8.tiles, &k8Hw.tiles, p, 2, 1, false, 2);
	k052109Draw(&k8.tiles, &k8Hw.tiles, p, 2, 0, false, 4);
	k052109Draw(&k8.tiles, &k8Hw.tiles, p, 0, K052109_ALL, false, 8);
	k051960Draw(&k8.sprites, &k8Hw.sprites, p, K051960_ALL);
}

static void devstorsShow(struct KonamiPicture* p) {
	konamiPictureFill(p, 0);
	k052109Draw(&k8.tiles, &k8Hw.tiles, p, 1, K052109_ALL, true, 0);
	k052109Draw(&k8.tiles, &k8Hw.tiles, p, 2, K052109_ALL, false, 0);
	k051960Draw(&k8.sprites, &k8Hw.sprites, p, 0);
	k052109Draw(&k8.tiles, &k8Hw.tiles, p, 0, K052109_ALL, false, 0);
}

// A tile of the second moving map has a bit for the PROM too, on mainevt
static const struct KonamiMixWiring mainevtMixer = { .from = { MIX_A, MIX_B, MIX_SPRITES, MIX_FIXED }, .dots = { 15, 15, 15, 15 }, .solid = { 0x01, 0x02, 0x04, 0x08 },
	.first = 5, .bits = { [1] = { 0x10 }, [2] = { 0x80, 0x20, 0x40 } } };
static const struct KonamiMixWiring devstorsMixer = { .from = { MIX_A, MIX_B, MIX_SPRITES, MIX_FIXED }, .dots = { 15, 15, 15, 15 }, .solid = { 0x01, 0x02, 0x04, 0x08 },
	.first = 5, .bits = { [2] = { 0x80, 0x20 } }, .shadow = 0x40 };

static void mainevtMap(void) {
	k8Map(0x4000, 0x5DFF, k8.ram, k8.ram);
	k8Map(0x5E00, 0x5FFF, k8.colors, k8.colors);
	k8Map(0x6000, 0x7FFF, k8Rom((k8.bank & 3u) * BANK, BANK), NULL);
	k8Map(0x8000, 0xFFFF, k8Rom(0x8000, 0x8000), NULL);
}

static uint8_t mainevtRead(uint16_t address) {
	switch (address) {
	case 0x1F8C:
		k8Watchdog();
		return 0;
	case 0x1F94: return k8Port(K8_SYSTEM);
	case 0x1F95: return k8Port(K8_P1);
	case 0x1F96: return k8Port(K8_P2);
	case 0x1F97: return k8Port(K8_DSW1);
	case 0x1F98: return k8Port(K8_DSW3);
	case 0x1F99: return k8Port(K8_P3);
	case 0x1F9A: return k8Port(K8_P4);
	case 0x1F9B: return k8Port(K8_DSW2);
	default: return address < 0x4000 ? k8ChipsRead(address) : 0;
	}
}

static void mainevtWrite(uint16_t address, uint8_t data) {
	switch (address) {
	case 0x1F80:
		k8.bank = data;
		k8.tiles.romRead = data >> 6 & 1;
		mainevtMap();
		break;
	case 0x1F84: k8Latch(data); break;
	case 0x1F88: k8SoundAsk(); break;
	case 0x1F8C: k8Watchdog(); break;
	case 0x1F90: break;  // (coin counters and lamps)
	default:
		if (address < 0x4000) {
			k8ChipsWrite(address, data);
		}
		break;
	}
}

static void mainevtLine(unsigned line) {
	if ((line & 31) == 16 && (konamiSoundMasks() & 4)) {
		konamiSoundNmi();
	}
}

static uint8_t devstorsRead(uint16_t address) {
	if (address == 0x1F99 || address == 0x1F9A) {
		return k8ChipsRead(address);
	}
	return address >= 0x1FA0 && address < 0x1FC0 ? k051733Read(&k8.maths, address & 31) : mainevtRead(address);
}

static void devstorsWrite(uint16_t address, uint8_t data) {
	if (address >= 0x1FA0 && address < 0x1FC0) {
		k051733Write(&k8.maths, address & 31, data);
	} else {
		mainevtWrite(address, data);
	}
}

static void devstorsLine(unsigned line) {
	if ((line & 63) == 32 && (konamiSoundMasks() & 4)) {
		konamiSoundAsk();
	}
	if (line == K052109_BLANK && k051733Pulse(&k8.maths)) {
		arc6809Nmi(&k8.cpu);
	}
}

// --- chqflag ---

#define lever k8.more[0]
#define dimmed k8.more[1]
enum { CONVERSION = 733 };  // dots: 74 clocks of what 10 kOhm and 150 pF make

static void chqflagSprite(struct K051960Cell* c) {
	c->under = c->color & 0x10 ? 0 : KONAMI_UNDER_1;
	c->color &= 15;
}

static void chqflagZoom0(struct K051316Cell* c) {
	c->code |= (c->color & 3) << 8;
	c->color = 16 + (c->color >> 2 & 15);
}

static void chqflagZoom1(struct K051316Cell* c) {
	c->code |= (c->color & 15) << 8;
	c->color = 2 + (c->color >> 4 & 1);
}

static void chqflagShow(struct KonamiPicture* p) {
	konamiPictureFill(p, 0);
	k051316Draw(&k8.turned[1], &k8Hw.turned[1], p, K051316_BACK, 0);
	k051316Draw(&k8.turned[1], &k8Hw.turned[1], p, K051316_FRONT, 1);
	k051960Draw(&k8.sprites, &k8Hw.sprites, p, K051960_ALL);
	k051316Draw(&k8.turned[0], &k8Hw.turned[0], p, K051316_SEEN, 0);
}

// How strong lights are and how dark the road becomes: MAME's guesses, from films of the board
static void chqflagShade(uint32_t* colors, uint32_t* dark, uint32_t* bright) {
	static const float lights[4] = { 1.1f, 1.15f, 1.25f, 1.45f };
	enum { ROAD = 512, COLORS = 1024 };
	unsigned const which = (k8.video >> 3 & 1u) | (k8.video >> 6 & 2u);
	float const road = which & 2 ? 0.75f : 1.0f, light = dimmed ? lights[which] : 1 / 0.6f, shadow = dimmed ? 0.75f : 0.6f;
	konamiShade(colors, ROAD, shadow, dark);
	konamiShade(colors, ROAD, light, bright);
	konamiShade(colors + ROAD, COLORS - ROAD, shadow * road, dark + ROAD);
	konamiShade(colors + ROAD, COLORS - ROAD, light * road, bright + ROAD);
	konamiShade(colors + ROAD, COLORS - ROAD, road, colors + ROAD);
}

static void chqflagMap(void) {
	unsigned const bank = k8.bank & 31u;
	bool const chips = k8.bank & 0x20, roms = k8.video & 0x10;
	k8Map(0x0000, 0x0FFF, k8.ram, k8.ram);
	k8Map(0x1000, 0x17FF, !chips ? k8.ram + 0x1000 : roms ? NULL : k8.turned[0].ram, chips ? k8.turned[0].ram : k8.ram + 0x1000);
	k8Map(0x1800, 0x1FFF, chips ? k8.colors : k8.ram + 0x1800, chips ? k8.colors : k8.ram + 0x1800);
	k8Map(0x2800, 0x2FFF, roms ? NULL : k8.turned[1].ram, k8.turned[1].ram);
	k8Map(0x4000, 0x7FFF, k8Rom(bank * 0x4000, 0x4000), NULL);
	k8Map(0x8000, 0xFFFF, k8Rom(0x48000, 0x8000), NULL);
}

static void chqflagReset(void) {
	k8.turned[1].endless = 1;
}

static void chqflagConvert(void) {
	adc0804To(&k8.converter, (int64_t) k8Now(), k8Port(lever & 1 ? K8_IN4 : K8_IN3));
}

static uint8_t chqflagRead(uint16_t address) {
	switch (address) {
	case 0x3100: return k8Port(K8_DSW1);
	case 0x3200: return k8Port(K8_IN1);
	case 0x3201: return k8Port(K8_IN0);
	case 0x3203: return k8Port(K8_DSW2);
	case 0x3701:
		chqflagConvert();
		return (uint8_t) ((k8Port(K8_IN2) & 0x7F) | (k8.converter.ready ? 0 : 0x80));
	case 0x3702:
		chqflagConvert();
		return adc0804Read(&k8.converter);
	default: break;
	}
	if (address < 0x2000) {
		return k051316RomRead(&k8.turned[0], &k8Hw.turned[0], address & 0x7FF);
	} else if (address < 0x2008) {
		return k051937Read(&k8.sprites, &k8Hw.sprites, address & 7, (int64_t) k8Now() * 4);
	} else if (address >= 0x2400 && address < 0x2800) {
		return k051960Read(&k8.sprites, &k8Hw.sprites, address & 0x3FF);
	} else if (address >= 0x2800 && address < 0x3000) {
		return k051316RomRead(&k8.turned[1], &k8Hw.turned[1], address & 0x7FF);
	}
	return address >= 0x3400 && address < 0x3420 ? k051733Read(&k8.maths, address & 31) : 0;
}

static void chqflagWrite(uint16_t address, uint8_t data) {
	switch (address) {
	case 0x3000: k8Latch(data); return;
	case 0x3001: k8LatchSecond(data); return;
	case 0x3002:
		k8.bank = data;
		chqflagMap();
		return;
	case 0x3003:
		dimmed |= (data ^ k8.video) & 0x88;
		k8.video = data;
		chqflagMap();
		return;
	case 0x3300: k8Watchdog(); return;
	case 0x3700:
		chqflagConvert();
		lever = data;
		return;
	case 0x3702:
		chqflagConvert();
		adc0804Start(&k8.converter, (int64_t) k8Now(), CONVERSION);
		return;
	default: break;
	}
	if (address >= 0x2000 && address < 0x2008) {
		k051937Write(&k8.sprites, &k8Hw.sprites, address & 7, data);
	} else if (address >= 0x2400 && address < 0x2800) {
		k051960Write(&k8.sprites, address & 0x3FF, data);
	} else if (address >= 0x3400 && address < 0x3420) {
		k051733Write(&k8.maths, address & 31, data);
	} else if ((address & 0xFFF0) == 0x3500 || (address & 0xFFF0) == 0x3600) {
		k051316Write(&k8.turned[address >> 9 & 1], address & 15, data);
	}
}
#undef lever
#undef dimmed

// --- spy ---

#define start k8.more[0]

static void spyTile(unsigned layer, unsigned bank, struct K052109Cell* c) {
	static const uint8_t first[3] = { 48, 0, 16 };
	c->turnX = c->color & 0x20;
	c->code |= (c->color & 0x03) << 8 | (c->color & 0x10) << 6 | (c->color & 0x0C) << 9 | bank << 13;
	c->color = first[layer] + (c->color >> 6);
}

static void spySprite(struct K051960Cell* c) {
	c->under = (c->color & 0x10 ? KONAMI_UNDER_1 : 0u) | (c->color & 0x20 ? 0u : KONAMI_UNDER_2);
	c->color = 32 + (c->color & 15);
}

static void spyShow(struct KonamiPicture* p) {
	konamiPictureFill(p, 768);
	if (!(k8.video & 8)) {
		k052109Draw(&k8.tiles, &k8Hw.tiles, p, 1, K052109_ALL, true, 1);
		k052109Draw(&k8.tiles, &k8Hw.tiles, p, 2, K052109_ALL, false, 2);
		k051960Draw(&k8.sprites, &k8Hw.sprites, p, K051960_ALL);
		k052109Draw(&k8.tiles, &k8Hw.tiles, p, 0, K052109_ALL, false, 0);
	}
}

static const struct KonamiMixWiring spyMixer = { .from = { MIX_A, MIX_B, MIX_SPRITES, MIX_FIXED }, .dots = { 15, 15, 15, 15 }, .solid = { 0x01, 0x02, 0x04, 0x08 },
	.first = 4, .bits = { [2] = { 0x10, 0x20 } }, .shadow = 0x40 };

static void spyMixed(struct KonamiPicture* p) {
	if (k8.video & 8) {
		konamiPictureFill(p, 768);
	} else {
		k8Mix(p, 0);
	}
}

static int16_t word(const uint8_t* at) {
	return (int16_t) (at[0] << 8 | at[1]);
}

static void wordPut(uint8_t* at, unsigned data) {
	at[0] = (uint8_t) (data >> 8), at[1] = (uint8_t) data;
}

// The first of the 052591's two programs: up to 64 words, each divided by the second, with 8 bits after the point
static void spyDivide(uint8_t* ram, unsigned size) {
	unsigned const wanted = (uint16_t) word(ram), by = (uint16_t) word(ram + 2), count = wanted < 64 ? wanted : 64;
	unsigned at = 4;
	for (; at < 4 + 2 * count; at += 2) {
		wordPut(ram + at, ((uint32_t) (uint16_t) word(ram + at) << 8) / (by ? by : 0x6400));  // (by 0: MAME's way out)
	}
	memset(ram + at, 0, size - at);
}

// The second: a box in three dimensions against each of a list
static void spyCollide(uint8_t* ram, unsigned size) {
	enum { BOX = 3, LIST = 16, BYTES = 14, AXES = 3, PLACE = 1, HALF = 3, MISSES = 13, HIT = 15 };
	unsigned const count = (uint16_t) word(ram);
	for (unsigned i = 0, at = LIST; i < count && at + BYTES <= size && ram[2]; i++, at += BYTES) {
		if (!ram[at]) {
			continue;
		}
		uint8_t misses = AXES;
		for (unsigned axis = 0; axis < AXES; axis++) {
			const uint8_t* const a = ram + BOX + 4 * axis, * const b = ram + at + PLACE + 4 * axis;
			int16_t const placeA = word(a), halfA = word(a + 2), placeB = word(b), halfB = word(b + 2);
			int16_t const lowA = (int16_t) (placeA - halfA), highA = (int16_t) (placeA + halfA);
			int16_t const lowB = (int16_t) (placeB - halfB), highB = (int16_t) (placeB + halfB);
			misses = (uint8_t) (misses - (lowB > lowA ? highA >= lowB : highB >= lowA));
		}
		if (!misses) {
			ram[HIT] = 0;
		}
		ram[at + MISSES] = misses;
	}
}

static void spyMap(void) {
	unsigned const bank = k8.bank & 0x10 ? 8 + (k8.bank >> 1 & 3u) : k8.bank >> 1 & 7u;
	uint8_t* const low = !(k8.video & 0x30) ? k8.ram : k8.video & 0x10 ? k8.colors : k8.video & 0x80 ? k8.shared : NULL;
	k8Map(0x0000, 0x07FF, low, low);
	k8Map(0x0800, 0x1AFF, k8.ram + 0x800, k8.ram + 0x800);
	k8Map(0x6000, 0x7FFF, k8Rom(0x10000 + bank * BANK, BANK), NULL);
	k8Map(0x8000, 0xFFFF, k8Rom(0x8000, 0x8000), NULL);
}

static void spyReset(void) {
	k8.video = 0x48;  // (no picture, and nothing to begin)
}

static uint8_t spyRead(uint16_t address) {
	switch (address) {
	case 0x3FD0: return k8Port(K8_SYSTEM);
	case 0x3FD1: return k8Port(K8_P1);
	case 0x3FD2: return k8Port(K8_P2);
	case 0x3FD3: return k8Port(K8_DSW1);
	case 0x3FE0: return k8Port(K8_DSW2);
	default: return address >= 0x2000 && address < 0x6000 ? k8ChipsRead(address - 0x2000u) : 0;
	}
}

static void spyWrite(uint16_t address, uint8_t data) {
	switch (address) {
	case 0x3F80:
		k8.bank = data;
		spyMap();
		break;
	case 0x3F90:
		k8.tiles.romRead = data >> 2 & 1;
		if ((data & 0x40) && !(k8.video & 0x40)) {
			if (start == 0) {
				spyDivide(k8.shared, 0x800);
			} else {
				spyCollide(k8.shared, 0x800);
			}
			arc6809Ask(&k8.cpu, 0, K8_BY_BOARD);  // (the time it takes isn't known)
		}
		k8.video = data;
		spyMap();
		break;
	case 0x3FA0: k8Watchdog(); break;
	case 0x3FB0: k8Latch(data); break;
	case 0x3FC0: k8SoundAsk(); break;
	default:
		if (address < 0x0800) {
			start = data & 0x3F;  // (its program is loaded this way too, which nothing reads)
		} else if (address >= 0x2000 && address < 0x6000) {
			k8ChipsWrite(address - 0x2000u, data);
		}
		break;
	}
}
#undef start

// --- The board ---

static const struct K8Machine machines[] = {
	{ .name = "scontra", .own = true, .wires = K8_TILES_IRQ, .left = 0, .width = 320, .colors = 1024, .dark = 0.875f,
		.tilesRom = "k052109", .tile = thunderxTile, .spritesRom = "k051960", .sprite = thunderxSprite,
		.map = thunderxMap, .read = thunderxRead, .write = scontraWrite, .lines = noLines, .show = thunderxShow, .ramAt = 0x4000,
		.mixer = &scontraMixer, .mixed = scontraMixed,
		.sound = &konamiSoundScontra, .roms = { .program = "audiocpu", .pcm = { "k007232" } } },
	{ .name = "thunderx", .own = true, .wires = K8_TILES_IRQ | K8_TILES_NMI, .left = 0, .width = 320, .colors = 1024, .dark = 0.875f,
		.tilesRom = "k052109", .tile = thunderxTile, .spritesRom = "k051960", .sprite = thunderxSprite,
		.map = thunderxMap, .read = thunderxRead, .write = thunderxWrite, .lines = thunderxLines, .show = thunderxShow, .done = thunderxDone, .ramAt = 0x4000,
		.mixer = &thunderxMixer, .mixed = thunderxMixed,
		.sound = &konamiSoundThunderx, .roms = { .program = "audiocpu" } },
	{ .name = "gbusters", .own = true, .wires = K8_TILES_IRQ, .left = 0, .width = 320, .colors = 1024, .dark = 0.875f,
		.tilesRom = "k052109", .tile = gbustersTile, .spritesRom = "k051960", .sprite = thunderxSprite,
		.map = thunderxMap, .read = thunderxRead, .write = gbustersWrite, .lines = thunderxLines, .show = thunderxShow, .ramAt = 0x4000,
		.mixer = &thunderxMixer, .mixed = thunderxMixed,
		.sound = &konamiSoundScontra, .roms = { .program = "audiocpu", .pcm = { "k007232" } } },
	{ .name = "aliens", .own = true, .wires = K8_SPRITES_IRQ, .left = 16, .width = 288, .colors = 512,
		.tilesRom = "k052109", .tile = aliensTile, .spritesRom = "k051960", .sprite = aliensSprite,
		.map = aliensMap, .read = aliensRead, .write = aliensWrite, .lines = aliensLines, .show = aliensShow, .ramAt = 0x0000,
		.mixer = &aliensMixer, .mixed = mixedAll,
		.sound = &konamiSoundAliens, .roms = { .program = "audiocpu", .pcm = { "k007232" } } },
	{ .name = "crimfght", .own = true, .wires = K8_SPRITES_IRQ, .left = 0, .width = 320, .colors = 512,
		.tilesRom = "k052109", .tile = crimfghtTile, .spritesRom = "k051960", .sprite = crimfghtSprite,
		.map = crimfghtMap, .read = crimfghtRead, .write = crimfghtWrite, .lines = crimfghtLines, .show = aliensShow, .ramAt = 0x0000,
		.mixer = &aliensMixer, .mixed = mixedAll,
		.sound = &konamiSoundCrimfght, .roms = { .program = "audiocpu", .pcm = { "k007232" } } },
	{ .name = "blockhl", .own = true, .wires = K8_TILES_IRQ, .left = 16, .width = 288, .colors = 1024,
		.tilesRom = "k052109", .tile = blockhlTile, .spritesRom = "k051960", .sprite = blockhlSprite,
		.map = blockhlMap, .read = blockhlRead, .write = blockhlWrite, .lines = blockhlLines, .show = blockhlShow, .ramAt = 0x4000,
		.mixer = &blockhlMixer, .mixed = mixedAll,
		.sound = &konamiSoundBlockhl, .roms = { .program = "audiocpu" } },
	{ .name = "ajax", .own = true, .wires = K8_SPRITES_IRQ | K8_TILES_IRQ_SECOND, .left = 8, .width = 312, .colors = 2048,
		.tilesRom = "k052109", .tile = ajaxTile, .spritesRom = "k051960", .sprite = ajaxSprite, .zoomRom = { "k051316" }, .zoomBits = { 7 }, .zoom = { ajaxZoom },
		.load = ajaxLoad, .map = ajaxMap, .read = ajaxRead, .write = ajaxWrite, .lines = noLines, .secondRead = ajaxSecondRead, .secondWrite = ajaxSecondWrite,
		.show = ajaxShow, .mixer = &ajaxMixer, .mixed = ajaxMixed, .ramAt = 0x4000,
		.sound = &konamiSoundAjax, .roms = { .program = "audiocpu", .pcm = { "k007232_1", "k007232_2" } } },
	{ .name = "_88games", .own = true, .wires = K8_TILES_IRQ, .left = 0, .width = 320, .colors = 2048,
		.tilesRom = "k052109", .tile = gamesTile, .spritesRom = "k051960", .sprite = gamesSprite, .zoomRom = { "k051316" }, .zoomBits = { 4 }, .zoom = { gamesZoom },
		.load = gamesLoad, .map = gamesMap, .read = gamesRead, .write = gamesWrite, .lines = gamesLines, .show = gamesShow, .ramAt = 0x2000,
		.sound = &konamiSound88games, .roms = { .program = "audiocpu", .speech = { "upd1", "upd2" } } },
	{ .name = "bottom9", .wires = K8_TILES_IRQ, .left = 16, .width = 288, .colors = 1024,
		.tilesRom = "k052109", .tile = bottom9Tile, .spritesRom = "k051960", .sprite = bottom9Sprite, .zoomRom = { "k051316" }, .zoomBits = { 4 },
		.zoom = { bottom9Zoom }, .map = bottom9Map, .read = bottom9Read, .write = bottom9Write, .line = bottom9Line, .show = bottom9Show, .ramAt = 0x4000,
		.mixer = &bottom9Mixer, .mixed = bottom9Mixed,
		.sound = &konamiSoundBottom9, .roms = { .program = "audiocpu", .pcm = { "k007232_1", "k007232_2" } } },
	{ .name = "mainevt", .wires = K8_TILES_IRQ, .left = 16, .width = 288, .colors = 256,
		.tilesRom = "k052109", .tile = mainevtTile, .spritesRom = "k051960", .sprite = mainevtSprite,
		.map = mainevtMap, .read = mainevtRead, .write = mainevtWrite, .line = mainevtLine, .show = mainevtShow, .ramAt = 0x4000,
		.mixer = &mainevtMixer, .mixed = mixedAll,
		.sound = &konamiSoundMainevt, .roms = { .program = "audiocpu", .pcm = { "k007232" }, .speech = { "upd" } } },
	{ .name = "devstors", .wires = K8_TILES_IRQ, .left = 24, .width = 288, .colors = 256,
		.tilesRom = "k052109", .tile = devstorsTile, .spritesRom = "k051960", .sprite = devstorsSprite,
		.map = mainevtMap, .read = devstorsRead, .write = devstorsWrite, .line = devstorsLine, .show = devstorsShow, .ramAt = 0x4000,
		.mixer = &devstorsMixer, .mixed = mixedAll,
		.sound = &konamiSoundDevstors, .roms = { .program = "audiocpu", .pcm = { "k007232" } } },
	{ .name = "chqflag", .own = true, .wires = K8_SPRITES_IRQ | K8_SPRITES_NMI, .left = 0, .width = 304, .colors = 1024, .shade = chqflagShade,
		.spritesRom = "k051960", .sprite = chqflagSprite, .far = true, .lights = true,
		.zoomRom = { "k051316_1", "k051316_2" }, .zoomBits = { 4, 8 }, .zoomHalves = { 0, 0xC0 }, .zoom = { chqflagZoom0, chqflagZoom1 }, .zoomRight = 7,
		.reset = chqflagReset, .map = chqflagMap, .read = chqflagRead, .write = chqflagWrite, .lines = noLines, .show = chqflagShow, .ramAt = 0x0000,
		.sound = &konamiSoundChqflag, .roms = { .program = "audiocpu", .pcm = { "k007232_1", "k007232_2" } } },
	{ .name = "spy", .wires = K8_TILES_IRQ, .left = 8, .width = 304, .colors = 1024,
		.tilesRom = "k052109", .tile = spyTile, .spritesRom = "k051960", .sprite = spySprite,
		.reset = spyReset, .map = spyMap, .read = spyRead, .write = spyWrite, .show = spyShow, .ramAt = 0x0000,
		.mixer = &spyMixer, .mixed = spyMixed,
		.sound = &konamiSoundSpy, .roms = { .program = "audiocpu", .pcm = { "k007232_1", "k007232_2" } } },
};

static bool load(char* problem, size_t size) {
	if (!k8Load(machines, sizeof(machines) / sizeof(machines[0]), problem, size)) {
		return false;
	}
	arcWatched[0] = (struct ArcWork) { k8.ram, 0x2000, k8Hw.machine->ramAt };
	arcWatched[1] = (struct ArcWork) { k8.colors, sizeof(k8.colors), 0 };
	arcWatched[2] = (struct ArcWork) { k8.tiles.ram, sizeof(k8.tiles.ram), 0 };
	arcWatched[3] = (struct ArcWork) { k8.sprites.ram, sizeof(k8.sprites.ram), 0 };
	arcWatched[4] = (struct ArcWork) { k8.turned[0].ram, sizeof(k8.turned[0].ram), 0 };
	arcWatched[5] = (struct ArcWork) { k8.shared, sizeof(k8.shared), 0 };
	return true;
}

const struct ArcBoard k88Board = { "Konami's 8-bit boards with the 051960", load, k8Unload, k8Power, k8Frame, k8Mode };
