/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/tmnt.cpp (BSD-3-Clause). */

// Konami's first boards with a 68000, the 052109's three maps and the 051960's sprites, all of 1989: cuebrick, mia, tmnt. What is in front is
// fixed, but for a register of tmnt's that puts the sprites behind the second map or before it.

#include "tmnt.h"
#include "k16.h"
#include "mixprom.h"

#include <stdlib.h>
#include <string.h>

enum { BLANK_LEVEL = 5, OPM_LEVEL = 6, MIDDLE = 32, BACK = 40, SPRITES = 16 };  // interrupts, and the first colors of the maps and the sprites in 16s
enum Own { CONTROL, PRIORITY, KEPT, KEPT_BANK };
enum { CONTROL_ASK = 0x08, CONTROL_BLANK = 0x20, CONTROL_ROMS = 0x80, PRIORITY_UNDER = 0x04 };
enum { KEPT_BANKS = 32, KEPT_WORDS = 0x200 };

static uint16_t battery[KEPT_BANKS * KEPT_WORDS];  // cuebrick's, a part of its state
static struct KonamiMixer mixer;                   // mia's and tmnt's PROM, if the set has it

// --- The registers ---

static uint16_t ownRead(unsigned n, unsigned at, uint16_t mask) {
	(void) mask;
	return n == KEPT ? battery[(k16.registers[KEPT_BANK] % KEPT_BANKS) * KEPT_WORDS + at] : 0;
}

static void ownWrite(unsigned n, unsigned at, uint16_t data, uint16_t mask) {
	if (n == KEPT) {
		uint16_t* const word = &battery[(k16.registers[KEPT_BANK] % KEPT_BANKS) * KEPT_WORDS + at];
		*word = k16Mixed(*word, data, mask);
	} else if (n == KEPT_BANK) {
		k16.registers[KEPT_BANK] = mask & 0xFF00 ? data >> 8 : k16.registers[KEPT_BANK];
	} else if (mask & 0xFF) {
		if (n == PRIORITY && !arcMameLike && k16.registers[PRIORITY] != (data & 0xFF)) {
			k16Change();
		}
		k16.registers[n] = data & 0xFF;
		if (n == CONTROL) {
			k16SoundAskOn(data & CONTROL_ASK, false);
			k16TilesRead(data & CONTROL_ROMS);
			if (!(data & CONTROL_BLANK)) {
				k16Hold(0, BLANK_LEVEL, false);
			}
		}
	}
}

static void line(unsigned line) {
	if (line == K16_BLANK && (k16.registers[CONTROL] & CONTROL_BLANK)) {
		k16Hold(0, BLANK_LEVEL, true);
	}
}

// --- The picture ---

static uint32_t mapColors(unsigned layer) {
	return layer == 0 ? 0 : layer == 1 ? MIDDLE : BACK;
}

static void cuebrickTile(unsigned layer, unsigned bank, struct K052109Cell* c) {
	(void) bank;
	if (layer == 0 && !k16.tiles.romRead) {
		c->code |= (c->color & 0x01) << 8;
		c->color = (c->color & 0x0E) >> 1;
	} else {
		c->code |= (c->color & 0x0F) << 8;
		c->color = mapColors(layer) + (c->color >> 5);
	}
}

static void miaTile(unsigned layer, unsigned bank, struct K052109Cell* c) {
	c->turnX = c->color & 0x04;
	c->code |= (c->color & 0x01) << 8;
	if (layer == 0) {
		c->color = (c->color & 0x80) >> 5 | (c->color & 0x10) >> 1;
	} else {
		c->code |= (c->color & 0x18) << 6 | bank << 11;
		c->color = mapColors(layer) + (c->color >> 5);
	}
}

static void tmntTile(unsigned layer, unsigned bank, struct K052109Cell* c) {
	c->code |= (c->color & 0x03) << 8 | (c->color & 0x10) << 6 | (c->color & 0x0C) << 9 | bank << 13;
	c->color = mapColors(layer) + (c->color >> 5);
}

static void miaSprite(struct K051960Cell* c) {
	c->color = SPRITES + (c->color & 15);
}

static void tmntSprite(struct K051960Cell* c) {
	c->code |= (c->color & 0x10) << 9;
	c->color = SPRITES + (c->color & 15);
}

// What the PROM says is MAME's order. Where nothing has a dot it takes the second map's color 0, not the third's, and lets no shadow fall there.
enum { MIX_UNDER = 0x40, MIX_PROM = 0x100 };
#define MIXES .from = { MIX_A, MIX_B, MIX_SPRITES, MIX_FIXED }, .dots = { 15, 15, 15, 15 }, .solid = { 0x01, 0x02, 0x04, 0x08 }, .shadow = 0x10
static const struct KonamiMixWiring miaMixer = { MIXES }, tmntMixer = { MIXES, .at = MIX_PROM };

static void mixerLoad(const struct KonamiMixWiring* w) {
	konamiMixerFree(&mixer);
	if (!konamiMixerLoad(&mixer, w, &k16Hw.picture)) {
		konamiMixerFree(&mixer);
	}
}

static void mixed(struct KonamiPicture* p, bool under) {
	struct K051960Wiring sprites = k16Hw.sprites;
	sprites.far = true;
	for (unsigned i = 0; i < MIX_PARTS; i++) {
		struct KonamiPicture* const part = &mixer.part[i];
		part->from = p->from, part->to = p->to;
		konamiPictureFill(part, 0);
		if (tmntMixer.from[i] == MIX_SPRITES) {
			k051960Draw(&k16.sprites, &sprites, part, K051960_ALL);
		} else {
			k052109Draw(&k16.tiles, &k16Hw.tiles, part, tmntMixer.from[i], K052109_ALL, true, 0);
		}
	}
	konamiMix(p, &mixer, under ? MIX_UNDER : 0);
}

static void show(struct KonamiPicture* p) {
	bool const under = k16.registers[PRIORITY] & PRIORITY_UNDER;
	if (mixer.rom && !arcMameLike) {
		mixed(p, under);
		return;
	}
	k052109Draw(&k16.tiles, &k16Hw.tiles, p, 2, K052109_ALL, true, 0);
	if (under) {
		k051960Draw(&k16.sprites, &k16Hw.sprites, p, 0);
	}
	k052109Draw(&k16.tiles, &k16Hw.tiles, p, 1, K052109_ALL, false, 0);
	if (!under) {
		k051960Draw(&k16.sprites, &k16Hw.sprites, p, 0);
	}
	k052109Draw(&k16.tiles, &k16Hw.tiles, p, 0, K052109_ALL, false, 0);
}

// --- The ROMs ---

// Those of mia and tmnt have a dot's four bits side by side, where the other boards have a byte for each of the four.
static void planesApart(const struct ArcMemory* m) {
	for (uint32_t i = 0; m && i + 4 <= m->size; i += 4) {
		uint8_t planes[4] = { 0 };
		for (unsigned dot = 0; dot < 8; dot++) {
			unsigned const bits = m->data[i + dot / 2] >> (dot & 1 ? 4 : 0);
			for (unsigned plane = 0; plane < 4; plane++) {
				planes[plane] |= (uint8_t) ((bits >> plane & 1) << dot);
			}
		}
		memcpy(m->data + i, planes, sizeof(planes));
	}
}

// Their address lines are mixed too, so that a sprite's lines lie side by side: `from` says where in them what the chip asks for is.
static bool linesInOrder(const struct ArcMemory* m, uint32_t (*from)(uint32_t line)) {
	uint8_t* const old = m ? malloc(m->size) : NULL;
	if (!old) {
		return false;
	}
	memcpy(old, m->data, m->size);
	for (uint32_t i = 0; i < m->size / 4; i++) {
		uint32_t const at = from(i) * 4;
		if (at + 4 <= m->size) {
			memcpy(m->data + 4 * i, old + at, 4);
		}
	}
	free(old);
	return true;
}

static uint32_t picked(uint32_t line, const uint8_t* bits, unsigned count) {  // bits: which of the line's bits is the result's bit 0, 1, ...
	uint32_t sum = line >> count << count;
	for (unsigned i = 0; i < count; i++) {
		sum |= (line >> bits[i] & 1) << i;
	}
	return sum;
}

static uint32_t miaFrom(uint32_t line) {
	static const uint8_t small[8] = { 3, 5, 0, 1, 2, 4, 6, 7 }, large[8] = { 3, 5, 7, 0, 1, 2, 4, 6 };
	return picked(line, (line & 0x3C000) == 0x3C000 ? small : large, 8);
}

// On tmnt a PROM knows for each 8 KB of the ROMs what size their sprites have.
static const struct ArcMemory* sizes;
static uint32_t tmntFrom(uint32_t line) {
	static const uint8_t bits[8][10] = {  // sprites of 1 x 1 blocks, 2 x 1, 1 x 2, 2 x 2, 4 x 2, 2 x 4, 4 x 4 and 8 x 8
		{ 3, 0, 1, 2, 4, 5, 6, 7, 8, 9 }, { 3, 0, 1, 2, 4, 6, 5, 7, 8, 9 }, { 3, 5, 0, 1, 2, 4, 6, 7, 8, 9 }, { 3, 5, 0, 1, 2, 4, 6, 7, 8, 9 },
		{ 3, 5, 0, 1, 2, 4, 6, 8, 7, 9 }, { 3, 5, 7, 0, 1, 2, 4, 6, 8, 9 }, { 3, 5, 7, 0, 1, 2, 4, 6, 8, 9 }, { 3, 5, 7, 9, 0, 1, 2, 4, 6, 8 },
	};
	return picked(line, bits[sizes->data[line >> 11 & 0xFF] & 7], 10);
}

static bool miaLoad(void) {
	planesApart(arcMemory("k052109"));
	planesApart(arcMemory("k051960"));
	mixerLoad(&miaMixer);
	return linesInOrder(arcMemory("k051960"), miaFrom);
}

static bool tmntLoad(void) {
	sizes = arcMemory("proms");
	if (!sizes || sizes->size < 0x100) {
		return false;
	}
	planesApart(arcMemory("k052109"));
	planesApart(arcMemory("k051960"));
	mixerLoad(&tmntMixer);
	return linesInOrder(arcMemory("k051960"), tmntFrom);
}

static bool cuebrickLoad(void) {
	arcKept = (struct ArcKept) { (uint8_t*) battery, sizeof(battery) };
	arcStatePart(battery, sizeof(battery), NULL);
	return true;
}

static void cuebrickPower(void) {
	memset(battery, 0, sizeof(battery));
}

// --- The machines ---

static const struct K16Spot cuebrickSpots[] = {
	{ 0x000000, 0x01FFFF, .what = K16_ROM },
	{ 0x040000, 0x043FFF, .what = K16_WORK, .from = 0x4000 },
	{ 0x060000, 0x063FFF, .what = K16_WORK },
	{ 0x080000, 0x080FFF, .what = K16_SCREEN_BYTES, .half = K16_LOW },
	{ 0x0A0000, 0x0A0001, .what = K16_PORT, .n = K16_COINS },
	{ 0x0A0000, 0x0A0001, .what = K16_OWN, .n = CONTROL },
	{ 0x0A0002, 0x0A0003, .what = K16_PORT, .n = K16_P1 },
	{ 0x0A0004, 0x0A0005, .what = K16_PORT, .n = K16_P2 },
	{ 0x0A0010, 0x0A0011, .what = K16_PORT, .n = K16_DSW2 },
	{ 0x0A0010, 0x0A0011, .what = K16_DOG },
	{ 0x0A0012, 0x0A0013, .what = K16_PORT, .n = K16_DSW1 },
	{ 0x0A0018, 0x0A0019, .what = K16_PORT, .n = K16_DSW3 },
	{ 0x0B0000, 0x0B03FF, .what = K16_OWN, .n = KEPT },
	{ 0x0B0400, 0x0B0401, .what = K16_OWN, .n = KEPT_BANK },
	{ 0x0C0000, 0x0C0003, .what = K16_OPM, .half = K16_HIGH },
	{ 0x100000, 0x107FFF, .what = K16_TILES_FAR },
	{ 0x140000, 0x140007, .what = K16_SPRITES_SET, .half = K16_EACH },
	{ 0x140400, 0x1407FF, .what = K16_SPRITES, .half = K16_EACH },
	{ .what = K16_END },
};
static const struct K16Spot miaSpots[] = {
	{ 0x000000, 0x03FFFF, .what = K16_ROM },
	{ 0x040000, 0x043FFF, .what = K16_WORK, .from = 0x4000 },
	{ 0x060000, 0x063FFF, .what = K16_WORK },
	{ 0x080000, 0x080FFF, .what = K16_SCREEN_BYTES, .half = K16_LOW },
	{ 0x0A0000, 0x0A0001, .what = K16_PORT, .n = K16_COINS },
	{ 0x0A0000, 0x0A0001, .what = K16_OWN, .n = CONTROL },
	{ 0x0A0002, 0x0A0003, .what = K16_PORT, .n = K16_P1 },
	{ 0x0A0004, 0x0A0005, .what = K16_PORT, .n = K16_P2 },
	{ 0x0A0008, 0x0A0009, .what = K16_LATCH, .half = K16_LOW },
	{ 0x0A0010, 0x0A0011, .what = K16_PORT, .n = K16_DSW1 },
	{ 0x0A0010, 0x0A0011, .what = K16_DOG },
	{ 0x0A0012, 0x0A0013, .what = K16_PORT, .n = K16_DSW2 },
	{ 0x0A0018, 0x0A0019, .what = K16_PORT, .n = K16_DSW3 },
	{ 0x100000, 0x107FFF, .what = K16_TILES_FAR },
	{ 0x140000, 0x140007, .what = K16_SPRITES_SET, .half = K16_EACH },
	{ 0x140400, 0x1407FF, .what = K16_SPRITES, .half = K16_EACH },
	{ .what = K16_END },
};
static const struct K16Spot tmntSpots[] = {
	{ 0x000000, 0x05FFFF, .what = K16_ROM },
	{ 0x060000, 0x063FFF, .what = K16_WORK },
	{ 0x080000, 0x080FFF, .what = K16_SCREEN_BYTES, .half = K16_LOW },
	{ 0x0A0000, 0x0A0001, .what = K16_PORT, .n = K16_COINS },
	{ 0x0A0000, 0x0A0001, .what = K16_OWN, .n = CONTROL },
	{ 0x0A0002, 0x0A0003, .what = K16_PORT, .n = K16_P1 },
	{ 0x0A0004, 0x0A0005, .what = K16_PORT, .n = K16_P2 },
	{ 0x0A0006, 0x0A0007, .what = K16_PORT, .n = K16_P3 },
	{ 0x0A0008, 0x0A0009, .what = K16_LATCH, .half = K16_LOW },
	{ 0x0A0010, 0x0A0011, .what = K16_PORT, .n = K16_DSW1 },
	{ 0x0A0010, 0x0A0011, .what = K16_DOG },
	{ 0x0A0012, 0x0A0013, .what = K16_PORT, .n = K16_DSW2 },
	{ 0x0A0014, 0x0A0015, .what = K16_PORT, .n = K16_P4 },
	{ 0x0A0018, 0x0A0019, .what = K16_PORT, .n = K16_DSW3 },
	{ 0x0C0000, 0x0C0001, .what = K16_OWN, .n = PRIORITY },
	{ 0x100000, 0x107FFF, .what = K16_TILES_FAR },
	{ 0x140000, 0x140007, .what = K16_SPRITES_SET, .half = K16_EACH },
	{ 0x140400, 0x1407FF, .what = K16_SPRITES, .half = K16_EACH },
	{ .what = K16_END },
};

#define CHIPS .hertz = 8000000, .colors = 1024, .planes = K051960_PLANES_BACK, .tilesRom = "k052109", .spritesRom = "k051960", .read = ownRead, .write = ownWrite, \
	.line = line, .show = show, .workAt = 0x060000, .workSize = 0x4000
static const struct K16Machine machines[] = {
	{ .name = "cuebrick", CHIPS, .left = 8, .width = 304, .soundLevel = OPM_LEVEL, .tile = cuebrickTile, .sprite = miaSprite, .spots = cuebrickSpots,
		.load = cuebrickLoad, .power = cuebrickPower, .sound = &konamiSoundCuebrick },
	{ .name = "mia", CHIPS, .left = 8, .width = 304, .tile = miaTile, .sprite = miaSprite, .spots = miaSpots, .load = miaLoad,
		.sound = &konamiSoundMia, .roms = { .program = "audiocpu", .pcm = { "k007232" } } },
	{ .name = "tmnt", CHIPS, .left = 0, .width = 320, .dark = 0.75f, .tile = tmntTile, .sprite = tmntSprite, .spots = tmntSpots, .load = tmntLoad,
		.sound = &konamiSoundTmnt, .roms = { .program = "audiocpu", .pcm = { "k007232" }, .speech = { "upd" }, .title = "title" } },
	{ .name = "tmntucbl", CHIPS, .left = 0, .width = 320, .dark = 0.75f, .tile = tmntTile, .sprite = tmntSprite, .spots = tmntSpots, .load = tmntLoad,
		.sound = &konamiSoundTmntucbl, .roms = { .program = "audiocpu", .speech = { "upd" }, .title = "title" } },
};

static bool load(char* problem, size_t size) {
	if (!k16Load(machines, sizeof(machines) / sizeof(machines[0]), problem, size)) {
		return false;
	}
	arcWatched[0] = (struct ArcWork) { (uint8_t*) k16.ram, 0x4000, 0x060000 };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) k16.ram + 0x4000, 0x4000, 0x040000 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) k16.colors, 0x800, 0 };
	arcWatched[3] = (struct ArcWork) { k16.tiles.ram, sizeof(k16.tiles.ram), 0 };
	arcWatched[4] = (struct ArcWork) { k16.sprites.ram, sizeof(k16.sprites.ram), 0 };
	return true;
}

static void unload(void) {
	konamiMixerFree(&mixer);
	k16Unload();
}

const struct ArcBoard tmntBoard = { "Konami's first boards with a 68000 and the 052109", load, unload, k16Power, k16Frame, k16Mode };
