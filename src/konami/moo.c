/* Copyright (c) R. Belmont, Acho A. Tang
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/moo.cpp (BSD-3-Clause). */

// Konami's boards for moomesa and bucky, of 1992: a 68000, the tiles of the 054156 and 054157, the sprites of the 053246 and 053247, and the 054338,
// which lets what is behind the frontmost map shine through it.

#include "moo.h"
#include "k156.h"

#include <string.h>

enum { LIST_LEVEL = 4, BLANK_LEVEL = 5, LIST_TIME = 100 };  // microseconds from the blank until the sprites' list is copied. (MAME's: not measured)
enum Own { CONTROL_AT = K156_BOARD, GUARD, OKI_BANK_AT, COPY_TAKES };
enum { CONTROL };                                           // a register
enum { CONTROL_SAVE = 0x07, CONTROL_BLANK = 0x20, CONTROL_ROMS = 0x100, CONTROL_LIST = 0x800 };
enum { WORK = 0x10000, LIST_ENTRY = 0x80, COPY_LIST = 0x10, STATUS_COLORS = 0x70, MORE = 1, MORE_TILES = 2 };

static struct K053251Order order;                           // made for each picture
static unsigned colors[K056832_LAYERS];
static struct {
	uint16_t ram[WORK / 2], tiles[0x4000 / 2];
} more;                                                     // bucky's further RAM, a part of its state

static bool isBucky(void) {
	return k16Hw.memory[MORE].data != NULL;
}

// The protection chip adds two blocks of words up, one of them twice.
static void guardWrite(unsigned at, uint16_t data, uint16_t mask) {
	enum { START = 12, COUNT = 15 };
	uint16_t* const w = k156.words;
	w[at] = k16Mixed(w[at], data, mask);
	if (at == START) {
		uint32_t from[3];
		for (unsigned i = 0; i < 3; i++) {
			from[i] = (w[2 * i + 1] & 0xFFu) << 16 | w[2 * i];
		}
		for (uint32_t i = 0; i < w[COUNT]; i++) {
			uint16_t const sum = (uint16_t) (k16Read((from[0] + 2 * i) & 0xFFFFFF) + 2 * k16Read((from[1] + 2 * i) & 0xFFFFFF));
			k16Write((from[2] + 2 * i) & 0xFFFFFF, sum);
		}
	}
}

// moomesabl is a copy with chips of its own. That of its sprites takes the list when the program reads C2F00: an entry every 256 bytes from 190020 on,
// which ends with a word of zeros. (MAME doesn't know what that word is for, and none of the copy's sprites is seen there.)
static void copyTakes(void) {
	const uint16_t* from = k156.ram + COPY_LIST;
	memset(k16.shown, 0, sizeof(k16.shown));
	for (unsigned i = 0; i < K053247_SPRITES && *from; i++, from += LIST_ENTRY) {
		memcpy(k16.shown + K053247_WORDS * i, from, 2 * K053247_WORDS);
	}
}

static uint16_t ownRead(unsigned n, unsigned at, uint16_t mask) {
	if (n == COPY_TAKES) {
		if (!arcMameLike) {
			copyTakes();
		}
		return 0;
	}
	return n == CONTROL_AT ? k16.registers[CONTROL] : k156Read(n, at, mask);
}

static void ownWrite(unsigned n, unsigned at, uint16_t data, uint16_t mask) {
	switch (n) {
	case CONTROL_AT:
		k16.registers[CONTROL] = k16Mixed(k16.registers[CONTROL], data, mask);
		k16SaveWrite(k16.registers[CONTROL] & CONTROL_SAVE);
		k16.packed.romRead = (k16.registers[CONTROL] & CONTROL_ROMS) != 0;
		break;
	case GUARD: guardWrite(at, data, mask); break;
	case OKI_BANK_AT:
		k16SoundTo();
		konamiSoundOkiBank(4 * (data & 15u) + 3);  // (only the last quarter of what it plays from is another)
		break;
	default: k156Write(n, at, data, mask); break;
	}
}

static uint16_t port(unsigned n, uint16_t value) {
	return n == K16_IN1 ? (uint16_t) ((value & ~3u) | k16Save()) : value;
}

static void blank(bool takes, bool asks) {
	if (takes) {
		k156List(k156.ram, LIST_ENTRY, 1, isBucky() ? 0x00FF : 0xFFFF);
		k16EventIn(LIST_TIME);
	}
	if (asks) {
		k16Ask(0, BLANK_LEVEL);
	}
}

static void line(unsigned line) {
	if (line == k16Hw.time.blank) {
		blank(k053246Takes(&k16.packed), k16.registers[CONTROL] & CONTROL_BLANK);
	}
}

// The copy's program copies its list in the interrupt of level 4 if the picture's work has been done since the last, and then waits for that of level 5
// to say that it may go on: so 4 comes first there. (With MAME's order it never copies the list. How long after it the other comes isn't known.)
static void copyLine(unsigned line) {
	if (line != k16Hw.time.blank) {
		return;
	}
	if (arcMameLike) {
		blank(true, true);
	} else {
		if (k16.registers[CONTROL] & CONTROL_LIST) {
			k16Ask(0, LIST_LEVEL);
		}
		k16EventIn(LIST_TIME);
	}
}

static void event(void) {
	bool const turned = k16Hw.machine->line == copyLine && !arcMameLike;
	if (k16.registers[CONTROL] & (turned ? CONTROL_BLANK : CONTROL_LIST)) {
		k16Ask(0, turned ? BLANK_LEVEL : LIST_LEVEL);
	}
}

// --- The picture ---

static void tile(unsigned layer, struct K056832Cell* c) {
	c->color = (c->color >> 2 & 0x0F) | colors[layer];
}

static void sprite(struct K053247Cell* c) {
	c->is.under = k053251Under(&order, (c->is.color & 0x3E0) >> 4);
	c->is.color = order.sprites | (c->is.color & 0x1F);
}

static void show(struct KonamiPicture* p) {
	static const uint8_t sources[K056832_LAYERS] = { 1, 2, 3, 4 };
	struct K054338Mix const mix = k054338Mix(&k156.mixer, 1);
	bool const mixes = k156.mixer.registers[K054338_CONTROL] & K054338_MIXES;
	order.maps = K053251_MAPS, order.sprites = k053251Colors(&k16.order, 0), colors[0] = STATUS_COLORS;
	for (unsigned i = 0; i < K053251_MAPS; i++) {
		order.map[i] = (uint8_t) (i + 1), order.number[i] = k053251Priority(&k16.order, sources[i + 1]);
		colors[i + 1] = k053251Colors(&k16.order, sources[i + 1]);
	}
	k053251Sort(&order);
	konamiPictureFill(p, K156_BEHIND);
	if (order.number[0] < k053251Priority(&k16.order, 1)) {  // (bucky hides its last map so)
		k056832Draw(&k156.tiles, &k156Hw.tiles, p, order.map[0], K056832_ALL, 1);
	}
	k056832Draw(&k156.tiles, &k156Hw.tiles, p, order.map[1], K056832_ALL, 2);
	if (!mixes) {
		k056832Draw(&k156.tiles, &k156Hw.tiles, p, order.map[2], K056832_ALL, 4);
	} else if (mix.share) {
		k056832DrawMixed(&k156.tiles, &k156Hw.tiles, p, order.map[2], K056832_ALL, 4);
	}
	k053247Draw(&k16.packed, &k16Hw.packed, p);
	k056832Draw(&k156.tiles, &k156Hw.tiles, p, 0, K056832_ALL, 0);
}

// --- The machines ---

static bool chipsLoad(const int8_t right[K056832_LAYERS]) {
	bool const good = k156Load("k056832", &k056832Fours, NULL) && konamiPictureMixes(&k16Hw.picture);
	k156Hw.tiles.cell = tile, k16Hw.packed.three = true;
	for (unsigned i = 0; i < K056832_LAYERS; i++) {
		k156Hw.tiles.right[i] = right[i];
	}
	return good;
}

static bool mooLoad(void) {
	return chipsLoad((const int8_t[]) { -1, 3, 5, 7 });
}

// The copy's program takes 2 off the first map's place, and 12 off the others', against the original's.
static bool copyLoad(void) {
	return arcMameLike ? mooLoad() : chipsLoad((const int8_t[]) { -3, -9, -7, -5 });
}

// The copy's sprites have the place that the original's program gives the 053246.
static void copyReset(void) {
	static const uint8_t place[] = { 0x00, 0xE0, 0x01, 0xE2 };
	if (!arcMameLike) {
		memcpy(k16.packed.registers, place, sizeof(place));
	}
}

static bool buckyLoad(void) {
	bool const good = chipsLoad((const int8_t[]) { -2, 2, 4, 6 });
	k156Hw.tiles.shares = true;
	k16Hw.memory[MORE] = (struct K16Memory) { more.ram, sizeof(more.ram) }, k16Hw.memory[MORE_TILES] = (struct K16Memory) { more.tiles, sizeof(more.tiles) };
	arcStatePart(&more, sizeof(more), NULL);
	return good;
}

static void power(void) {
	k156Power();
	memset(&more, 0, sizeof(more));
}

// The numbers that both programs give the 053252. (Until they do, MAME has 60 Hz.)
static const struct K16Time mooTime = { 8000000, 512, 264, K16_BLANK, K16_FIRST, K16_SEEN }, mameTime = { 48000000, 3125, 256, K16_BLANK, K16_FIRST, K16_SEEN };

#define PICTURE_SPOTS \
	{ 0x0C0000, 0x0C003F, .what = K16_OWN, .n = K156_SET }, \
	{ 0x0C2000, 0x0C2007, .what = K16_PACKED_SET, .half = K16_EACH }
#define MIXING_SPOTS \
	{ 0x0C4000, 0x0C4001, .what = K16_PACKED_ROM, .half = K16_EACH }, \
	{ 0x0CA000, 0x0CA01F, .what = K16_OWN, .n = K156_MIXER }, \
	{ 0x0CC000, 0x0CC01F, .what = K16_ORDER, .half = K16_LOW }
#define CHIPS_SPOTS PICTURE_SPOTS, MIXING_SPOTS
#define BOARD_SPOTS \
	{ 0x0D4000, 0x0D4001, .what = K16_ASK }, \
	{ 0x0D6000, 0x0D601F, .what = K16_BOTH, .half = K16_LOW }
#define PORT_SPOTS \
	{ 0x0D8000, 0x0D8007, .what = K16_OWN, .n = K156_MORE }, \
	{ 0x0DA000, 0x0DA001, .what = K16_PORT, .n = K16_P1_P3 }, \
	{ 0x0DA002, 0x0DA003, .what = K16_PORT, .n = K16_P2_P4 }, \
	{ 0x0DC000, 0x0DC001, .what = K16_PORT, .n = K16_IN0 }, \
	{ 0x0DC002, 0x0DC003, .what = K16_PORT, .n = K16_IN1 }, \
	{ 0x0DE000, 0x0DE001, .what = K16_OWN, .n = CONTROL_AT }
#define MOO_SPOTS \
	{ 0x100000, 0x17FFFF, .what = K16_ROM, .from = 0x100000 }, \
	{ 0x180000, 0x18FFFF, .what = K16_WORK }, \
	{ 0x190000, 0x19FFFF, .what = K16_MEMORY, .n = 0 }, \
	{ 0x1A0000, 0x1A3FFF, .what = K16_OWN, .n = K156_TILES }, \
	{ 0x1B0000, 0x1B1FFF, .what = K16_OWN, .n = K156_ROM }, \
	{ 0x1C0000, 0x1C1FFF, .what = K16_SCREEN }, \
	{ .what = K16_END }
static const struct K16Spot mooSpots[] = {
	{ 0x000000, 0x07FFFF, .what = K16_ROM },
	CHIPS_SPOTS,
	{ 0x0CE000, 0x0CE01F, .what = K16_OWN, .n = GUARD },
	{ 0x0D0000, 0x0D001F, .what = K16_OWN, .n = K156_BEAM },
	BOARD_SPOTS,
	PORT_SPOTS,
	MOO_SPOTS,
};
static const struct K16Spot copySpots[] = {
	{ 0x000000, 0x07FFFF, .what = K16_ROM },
	PICTURE_SPOTS,
	{ 0x0C2F00, 0x0C2F01, .what = K16_OWN, .n = COPY_TAKES },
	MIXING_SPOTS,
	{ 0x0D6FFC, 0x0D6FFD, .what = K16_OWN, .n = OKI_BANK_AT },
	{ 0x0D6FFE, 0x0D6FFF, .what = K16_OKI, .half = K16_LOW },
	PORT_SPOTS,
	MOO_SPOTS,
};
static const struct K16Spot buckySpots[] = {
	{ 0x000000, 0x07FFFF, .what = K16_ROM },
	{ 0x080000, 0x08FFFF, .what = K16_WORK },
	{ 0x090000, 0x09FFFF, .what = K16_MEMORY, .n = 0 },
	{ 0x0A0000, 0x0AFFFF, .what = K16_MEMORY, .n = MORE },
	CHIPS_SPOTS,
	{ 0x0CE000, 0x0CE01F, .what = K16_OWN, .n = GUARD },
	{ 0x0D0000, 0x0D001F, .what = K16_OWN, .n = K156_BEAM },
	{ 0x0D2000, 0x0D203F, .what = K16_BOXES, .half = K16_LOW },
	BOARD_SPOTS,
	PORT_SPOTS,
	{ 0x180000, 0x183FFF, .what = K16_OWN, .n = K156_TILES },
	{ 0x184000, 0x187FFF, .what = K16_MEMORY, .n = MORE_TILES },
	{ 0x190000, 0x191FFF, .what = K16_OWN, .n = K156_ROM },
	{ 0x1B0000, 0x1B3FFF, .what = K16_SCREEN },
	{ 0x200000, 0x23FFFF, .what = K16_ROM, .from = 0x200000 },
	{ .what = K16_END },
};

#define COMMON .hertz = 16000000, .time = &mooTime, .mameTime = &mameTime, .mameShows = 1200, .left = 40, .width = 384, .rgb = true, .wide = true, .ownList = true, \
	.saves = true, .packedRom = "k053246", .packed = sprite, .spritesUp = 23, .port = port, .read = ownRead, .write = ownWrite, .event = event, .show = show, \
	.mix = k156Mix, .workSize = WORK
#define SOUND .sound = &konamiSoundMoo, .roms = { .program = "soundcpu", .adpcm = { "k054539" } }
static const struct K16Machine machines[] = {
	{ .name = "moo", COMMON, SOUND, .colors = 2048, .spritesRight = -47, .spots = mooSpots, .load = mooLoad, .power = k156Power, .line = line, .workAt = 0x180000 },
	{ .name = "moobl", COMMON, .colors = 2048, .spritesRight = -47, .spots = copySpots, .load = copyLoad, .power = k156Power, .reset = copyReset, .line = copyLine,
		.sound = &konamiSoundSunsetbl, .roms = { .oki = "oki" }, .workAt = 0x180000 },
	{ .name = "bucky", COMMON, SOUND, .colors = 4096, .spritesRight = -48, .spots = buckySpots, .load = buckyLoad, .power = power, .line = line, .workAt = 0x080000 },
};

static bool load(char* problem, size_t size) {
	if (!k16Load(machines, sizeof(machines) / sizeof(machines[0]), problem, size)) {
		return false;
	}
	arcWatched[0] = (struct ArcWork) { (uint8_t*) k16.ram, WORK, k16Hw.machine->workAt };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) k16.colors, 0x4000, 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) k156.tiles.ram, 2 * K056832_PAGES * K056832_PAGE, 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) k16.shown, sizeof(k16.shown), 0 };
	return true;
}

const struct ArcBoard mooBoard = { "Konami's moomesa and bucky", load, k156Unload, k16Power, k16Frame, k16Mode };
