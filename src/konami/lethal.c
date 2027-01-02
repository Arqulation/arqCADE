/* Copyright (c) R. Belmont, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/lethal.cpp (BSD-3-Clause). */

// Konami's board for lethalen, of 1992: a 6309, whose own instructions its program doesn't use, with chips made for a 68000: the four maps of a
// 054156 with 8 bits a dot, the sprites of a 053245 with 6, and a 054539 for the sound. There are two light guns, and the screen is seen in a mirror.
//
// How the program reads the picture's ROMs was found out from its test, which adds up all that it reads: the sums agree with those that it
// compares them with.

#include "lethal.h"
#include "k056832.h"
#include "k8.h"
#include "../eeprom.h"

#include <stddef.h>
#include <string.h>

enum { BANK = 0x2000, WINDOW = 0x4000, COLORS = 0x4000, COLORS_FROM = 0x400 };  // (the registers lie over the first of the colors)
enum { SAVE_IN = 0x01, SAVE_SELECT = 0x02, SAVE_CLOCK = 0x04, COLORS_SEEN = 0x10 };  // k8.video
enum { ROMS_SEEN = 0x10, ROMS_SECOND = 0x20 };                                       // k8.test
enum { MAPS_AB, MAPS_CD, OTHERS };         // k8.more: which of eight parts the colors of each are in
enum { TURN_X = 0x10, TURN_Y = 0x20 };     // the maps' first register
enum { HALF = 0x200000, SPRITE_BANKS = 4 };
enum Lethal { DSW, INPUTS, GUN_0_X, GUN_0_Y, GUN_1_X, GUN_1_Y, PORTS };

static struct K056832 maps;
static struct Eeprom eeprom;
static uint16_t watched[K053245_RAM / 2];  // the sprites' memory, for the comparison
static struct {
	struct K056832Wiring maps;
	const uint32_t* port[PORTS];
	bool mirrorX;                          // the mirror changes left and right, not top and bottom
} hw;

static int32_t microseconds(void) {
	return (int32_t) (k8Now() * 1000000 / K8_DOT_HERTZ);
}

// --- The guns ---

static unsigned gunX(unsigned player) {
	return *hw.port[GUN_0_X + 2 * player] * 287 / 255 + 16;
}

static uint8_t gunY(unsigned player) {     // 0 where it doesn't see the picture
	unsigned const at = *hw.port[GUN_0_Y + 2 * player] * 223 / 255 + 10;
	return (uint8_t) (at <= 11 || at >= 232 ? 0 : 232 - at);
}

// --- The registers ---

static uint8_t registerRead(unsigned n) {
	switch (n) {
	case 0x80:                             // (MAME has no watchdog there)
		if (!arcMameLike) {
			k8Watchdog();
		}
		return 0;
	case 0x90:
		k8SoundAsk();
		return 0;
	case 0xD4: case 0xD6: return (uint8_t) (gunX((n - 0xD4) / 2) >> 1);
	case 0xD5: case 0xD7: return gunY((n - 0xD4) / 2);
	case 0xD8: return (uint8_t) ((*hw.port[DSW] & 0xFC) | eepromOut(&eeprom, microseconds()) | (unsigned) eepromReady(&eeprom, microseconds()) << 1);
	case 0xD9: return (uint8_t) *hw.port[INPUTS];
	case 0xDB: return (uint8_t) ((gunX(0) & 1) << 7 | (gunX(1) & 1) << 6);
	default: return 0;
	}
}

static void registerWrite(unsigned n, uint8_t data) {
	if (n < 0x40) {
		k056832Write(&maps, n / 2, n & 1 ? data : (uint16_t) (data << 8), n & 1 ? 0xFF : 0xFF00);
		return;
	}
	if (n < 0x50) {
		k056832WriteMore(&maps, n / 2, n & 1 ? data : (uint16_t) (data << 8), n & 1 ? 0xFF : 0xFF00);
		return;
	}
	switch (n) {
	case 0x80:
		if (!arcMameLike) {
			k8Watchdog();
		}
		break;
	case 0x90: k8SoundAsk(); break;
	case 0xC0:                             // (MAME leaves this one out, and its ROM test finds nothing)
		k8.test = arcMameLike ? 0 : data;
		k8Hw.machine->map();
		break;
	case 0xC4:
		eepromSet(&eeprom, data & SAVE_SELECT, data & SAVE_CLOCK, data & SAVE_IN, microseconds());
		k8.video = data;
		k8Hw.machine->map();
		break;
	case 0xC8: k8.more[MAPS_AB] = data; break;
	case 0xCC: k8.more[MAPS_CD] = data; break;
	case 0xD0: k8.more[OTHERS] = data; break;
	case 0xDC:
		k8.bank = data;
		k8Hw.machine->map();
		break;
	default: break;
	}
}

// --- The window ---

// The maps' words a byte at a time: the lower bytes of the tiles' numbers, the upper ones, and the same of their other words
static uint8_t* tileByte(unsigned n) {
	uint16_t* const word = k056832Word(&maps, 2 * (n & 0x7FF) + (n < 0x1000 ? 1 : 0));
	return (uint8_t*) word + (n >> 11 & 1);  // (the host's words have their lower byte first)
}

static uint8_t tileRomRead(unsigned n) {
	uint32_t const at = maps.registers[0x1A] * BANK + n;
	return hw.maps.rom[((k8.test & ROMS_SECOND ? HALF : 0) + at % HALF) % hw.maps.size];
}

static uint8_t boardRead(uint16_t address) {
	unsigned const n = (unsigned) address - WINDOW;
	if (n < 0x100) {
		return registerRead(n);
	}
	if (n < WINDOW && n >= 0x2000 && (k8.test & ROMS_SEEN)) {
		return tileRomRead(n - 0x2000);
	}
	if (n < COLORS_FROM || n >= WINDOW || (k8.video & COLORS_SEEN)) {
		return 0;
	}
	if (n >= 0x2000) {
		return *tileByte(n - 0x2000);
	}
	switch (n & ~15u) {
	case 0x840:
		k8Hw.zoomed.bank = k8.test & ROMS_SECOND ? SPRITE_BANKS : 0;
		return k053244Read(&k8.zoomed, &k8Hw.zoomed, n);
	case 0x880: case 0x890: return k054000Read(&k8.boxes, n);
	case 0x8C0:
		konamiSoundTo(k8Now());
		return konamiSoundBothRead(n & 15);
	default: return 0;
	}
}

static void boardWrite(uint16_t address, uint8_t data) {
	unsigned const n = (unsigned) address - WINDOW;
	if (n < 0x100) {
		registerWrite(n, data);
		return;
	}
	if (n < COLORS_FROM || n >= WINDOW || (k8.video & COLORS_SEEN) || (k8.test & ROMS_SEEN)) {
		return;
	}
	if (n >= 0x2000) {
		*tileByte(n - 0x2000) = data;
		return;
	}
	switch (n & ~15u) {
	case 0x840: k053244Write(&k8.zoomed, n, data); break;
	case 0x880: case 0x890: k054000Write(&k8.boxes, n, data); break;
	case 0x8C0:
		konamiSoundTo(k8Now());
		konamiSoundBothWrite(n & 15, data);
		break;
	default: break;
	}
}

static void map(void) {
	bool const colors = k8.video & COLORS_SEEN;
	uint8_t* const sprites = k8.zoomed.ram;
	k8Map(0x0000, 0x1FFF, k8Rom((k8.bank & 0x1Fu) * BANK, BANK), NULL);
	k8Map(0x2000, 0x3FFF, k8.shared, k8.shared);
	k8Map(0x4000, 0x7FFF, NULL, NULL);
	if (colors) {
		k8Map(WINDOW + COLORS_FROM, k8.test & ROMS_SEEN ? 0x5FFF : 0x7FFF, k8.ram + COLORS_FROM, k8.ram + COLORS_FROM);
	} else {
		k8Map(0x5000, 0x57FF, sprites, sprites);
	}
	k8Map(0x8000, 0xFFFF, k8Rom(0x38000, 0x8000), NULL);
}

static void line(unsigned line) {
	if (line == k8Hw.blank && k056832Asks(&maps, 0)) {
		arc6809Ask(&k8.cpu, K8_BY_BOARD, 0);
	}
}

// --- The picture ---

static void tile(unsigned layer, struct K056832Cell* c) {
	unsigned const part = k8.more[layer / 2] >> (layer & 1 ? 4 : 0) & 7;
	c->color = (0x40 * part + ((c->color & 0x3C) << 2)) & 0x1FF;
}

static void sprite(struct K05324Cell* c) {
	static const uint32_t under[4] = { 0, KONAMI_UNDER_4, KONAMI_UNDER_4 | KONAMI_UNDER_2, KONAMI_UNDER_4 | KONAMI_UNDER_2 | KONAMI_UNDER_1 };
	c->under = under[c->color >> 4 & 3];
	c->color = 4 * (0x10 * (k8.more[OTHERS] & 7u) + (c->color & 15));
	c->code &= 0x3FFF;
}

static void show(struct KonamiPicture* p) {
	unsigned const turns = maps.registers[0];
	for (int i = 0; i < K056832_LAYERS; i++) {
		hw.maps.right[i] = 2 * i - (turns & TURN_X ? 4 + 167 : 4);
	}
	k8Hw.zoomed.up = turns & TURN_Y ? 1 : -1;
	p->turnX = !arcMameLike && hw.mirrorX, p->turnY = !arcMameLike && !hw.mirrorX;  // (MAME leaves the mirror to what shows its picture)
	konamiPictureFill(p, (k8.more[OTHERS] >> 4 & 7u) * 0x400 + 0x3FF);
	for (unsigned i = 3; i > 0; i--) {
		k056832Draw(&maps, &hw.maps, p, i, K056832_ALL, (uint8_t) (8 >> i));
	}
	k053245Draw(&k8.zoomed, &k8Hw.zoomed, p);
	k056832Draw(&maps, &hw.maps, p, 0, K056832_ALL, 0);
}

// --- The machine ---

static bool chipsLoad(void) {
	static const struct ArcLayout layout = { .width = 8, .height = 8, .planes = 8, .count = HALF / 32, .step = 256,
		.plane = { 8 * HALF, 8 * HALF + 1, 8 * HALF + 2, 8 * HALF + 3, 0, 1, 2, 3 }, .x = { 8, 12, 0, 4, 24, 28, 16, 20 }, .y = { 0, 32, 64, 96, 128, 160, 192, 224 } };
	static const char* const tags[PORTS] = { "DSW", "INPUTS", "LIGHT0_X", "LIGHT0_Y", "LIGHT1_X", "LIGHT1_Y" };
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	hw.maps.cell = tile, hw.maps.scrollsApart = hw.maps.mirrored = true;
	hw.mirrorX = !strcmp(arcGame.wiredAs->name, "lethalenj");
	const struct ArcMemory* const rom = arcMemory("k056832");
	return rom && rom->size == 2 * HALF && k056832Load(&hw.maps, "k056832", &layout);
}

// 6 bits a dot, two of them in ROMs of their own
static const struct ArcLayout spritesLayout = { .width = 16, .height = 16, .planes = 6, .count = HALF / 128, .step = 1024,
	.plane = { 8 * HALF + 8, 8 * HALF, 24, 16, 8, 0 }, .x = { 0, 1, 2, 3, 4, 5, 6, 7, 256, 257, 258, 259, 260, 261, 262, 263 },
	.y = { 0, 32, 64, 96, 128, 160, 192, 224, 512, 544, 576, 608, 640, 672, 704, 736 } };
static const struct K8Machine machines[] = {
	{ .name = "lethalen", .left = 24, .width = 288, .total = 262, .colors = 0x2000, .words = k8.ram, .shade = k8ShadeRed, .far = true,
		.zoomedRom = "k053244", .zoomedLayout = &spritesLayout, .zoomed = sprite, .load = chipsLoad, .map = map, .read = boardRead, .write = boardWrite, .line = line,
		.show = show, .sound = &konamiSoundLethal, .roms = { .program = "soundcpu", .adpcm = { "k054539" } }, .ramAt = 0x2000 },
};

static void saveLoaded(void) {
	eepromLoaded(&eeprom);
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	if (!k8Load(machines, sizeof(machines) / sizeof(machines[0]), problem, size)) {
		return false;
	}
	const struct ArcMemory* const first = arcMemory("eeprom");
	memset(eeprom.data, 0xFF, sizeof(eeprom.data));
	if (first && first->size == sizeof(eeprom.data)) {
		memcpy(eeprom.data, first->data, sizeof(eeprom.data));
	}
	arcKept = (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };
	arcStatePart(&maps, sizeof(maps), NULL);
	arcStatePart(&eeprom, offsetof(struct Eeprom, data), saveLoaded);
	arcWork = (struct ArcWork) { k8.shared, sizeof(k8.shared), 0x2000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { k8.ram, COLORS, 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) watched, sizeof(watched), 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) maps.ram, 2 * K056832_PAGES * K056832_PAGE, 0 };
	return true;
}

static void unload(void) {
	k056832Free(&hw.maps);
	k8Unload();
}

static void power(void) {
	eepromPower(&eeprom, EEPROM_ER5911);
	k056832Power(&maps);
	k8Power();
}

static void frame(void) {
	k8Frame();
	eepromFrame(&eeprom, (int32_t) ((int64_t) K8_LINE * k8Hw.lines * 1000000 / K8_DOT_HERTZ));
	if (arcMameLike) {
		k053245Words(&k8.zoomed, watched);
	}
}

const struct ArcBoard lethalBoard = { "Konami's lethalen", load, unload, power, frame, k8Mode };
