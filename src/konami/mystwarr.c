/* Copyright (c) R. Belmont, Phil Stroffolino, Acho A. Tang, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/mystwarr.cpp and mystwarr_v.cpp (BSD-3-Clause). */

// Konami's boards for mystwarr, metamrph, viostorm, martchmp, mmaulers and gaiapols, of 1993: a 68000, the tiles of a 056832 and the sprites of a
// 055673, both with up to 5 bits a dot, the 055555, which says what is in front of what, and the 054338, which mixes it (gxmix.h). metamrph has the
// 053250's road besides, and the last two a turned map from ROMs.

#include "mystwarr.h"
#include "guards.h"
#include "gxmix.h"
#include "k055673.h"
#include "k156.h"

#include <string.h>

enum { WORK = 0x10000, MORE_RAM = 0x4000, MORE = 1, SPARES = 8, TILE_DOTS = 256, MAP_SIDE = 512 };
enum { MARK = 1, SAVE_BITS = 7 };
enum Place {
	SAVE_LOW = K156_BOARD, SAVE_HIGH,        // the ER5911's three lines, on either half of a word (the low one's place is the watchdog's too)
	SPRITES_ROM, SPRITES_SET,                // the 055673's window into its ROMs, and its registers
	GUARD_53990, GUARD_55550,
	SPARE,                                   // where another board has the 053250's registers this one has RAM
	MCHAMP_SAVE, MCHAMP_CONTROL,
	SECOND_PLAYER,                           // or, by its upper half, IN1
	MAP_ON, MAP_CLIP, MAP_NUMBERS, MAP_COLORS, MAP_TILES,  // the turned map's
	OKI_BANK_AT,
};
enum { CONTROL };                            // a register: the upper half of what martchmp's board got last at MCHAMP_SAVE
enum { CONTROL_INTERRUPTS = 0x40, CONTROL_ROMS = 0x04 };
enum { DOG_LINE = 0x0400, MCHAMP_DOG_LINE = 0x0100 };  // of the words at SAVE_LOW and MCHAMP_CONTROL
enum { INTERRUPTS = 3, INTERRUPTS_ON = 0x01 };  // which of the 056832's second registers mystwarr's board listens to
enum { MAP_SHOWN = 0x0100, MAP_BANK = 14, CLIPS = 0x0100 };

static struct {                              // a part of the state
	struct GxMix mix;
	uint16_t more[MORE_RAM / 2], spares[SPARES];
	uint16_t clip[2];                        // which part of the turned map is seen
	uint16_t map;                            // whether it is, and the part of its tiles that the program can read
	uint16_t dog;                            // the watchdog's line
} own;

struct Kind {                                // in what the boards differ, but for what is where
	int8_t right[K056832_LAYERS], firstDown;
	uint8_t far;                             // how many words lie between two sprites
	uint8_t bits;                            // of a sprite's dots
	uint8_t spriteColors;                    // how far the 055555's register for them is up in their colors' number
	void (*tile)(unsigned layer, struct K056832Cell* c);
	void (*sprite)(struct GxSprite* s);
	void (*map)(unsigned column, unsigned row, struct K053936Cell* c);
	int8_t mapRight;
	const struct ArcLayout* mapTiles;
	const char* road;
	bool flat, shareIsFront;
};
static struct {
	const struct Kind* kind;
	struct GxChips chips;
	struct K053936Wiring map;
	struct ArcTiles mapTiles;
	const uint8_t* mapRom;                   // which tile is where
	const uint8_t* mapTilesRom;
	uint32_t mapSize, mapTilesSize;
	uint16_t sprites[K053247_SPRITES * K053247_WORDS];  // those that the chip has in its own memory, for the comparison with MAME
} hw;

// --- The 68000's side ---

// It starts anew whenever its line changes. (MAME leaves it out on these boards.)
static void dogLine(bool on) {
	if (on != (own.dog != 0)) {
		k16Watchdog();
	}
	own.dog = on;
}

static uint16_t ownRead(unsigned n, unsigned at, uint16_t mask) {
	switch (n) {
	case SAVE_LOW: return 0;
	case SPRITES_ROM: return k055673Rom(&k16.packed, &k16Hw.packed, hw.kind->bits == 5, at);
	case GUARD_55550: return k156.words[at];
	case SPARE: return own.spares[at];
	case SECOND_PLAYER: return (uint16_t) (mask & 0xFF00 ? ((*k16Hw.port[K16_IN1] & ~3u) | k16Save()) << 8 : *k16Hw.port[K16_P2]);
	case MAP_NUMBERS: {
		uint32_t const from = hw.kind->bits == 5 ? 0 : 0x20000;  // (gaiapols has the colors in front of them)
		return (uint16_t) (hw.mapRom[(from + at) % hw.mapSize] << 8 | hw.mapRom[(from + 0x40000 + at) % hw.mapSize]);
	}
	case MAP_COLORS: return hw.mapRom[at / 2 % hw.mapSize];
	case MAP_TILES: {
		uint32_t const word = (uint32_t) (own.map >> MAP_BANK) * 0x100000 + at;
		return (uint16_t) (hw.mapTilesRom[(hw.kind->bits == 5 ? word : word / 2) % hw.mapTilesSize] << 8);
	}
	default: return k156Read(n, at, mask);
	}
}

static void ownWrite(unsigned n, unsigned at, uint16_t data, uint16_t mask) {
	bool const upper = mask & 0xFF00;
	switch (n) {
	case SAVE_LOW:
		if (mask & 0xFF) {
			k16SaveWrite(data & SAVE_BITS);
		}
		if (upper) {
			dogLine(data & DOG_LINE);
		}
		break;
	case SAVE_HIGH: case MCHAMP_SAVE:
		if (upper) {
			k16.registers[CONTROL] = data >> 8;
			k16SaveWrite(data >> 8 & SAVE_BITS);
		}
		break;
	case MCHAMP_CONTROL:
		if (upper) {
			k16.packed.romRead = (data >> 8 & CONTROL_ROMS) != 0;
			dogLine(data & MCHAMP_DOG_LINE);
		}
		break;
	case SPRITES_SET: k156Change(&k16.packed.options[at], data, mask); break;
	case GUARD_53990: k053990Write(k156.words, at, data, mask); break;
	case GUARD_55550: k055550Write(k156.words, at, data, mask); break;
	case SPARE: own.spares[at] = k16Mixed(own.spares[at], data, mask); break;
	case MAP_ON: k156Change(&own.map, data, upper ? 0xFFFF : 0); break;
	case MAP_CLIP: k156Change(&own.clip[at], data, mask); break;
	case OKI_BANK_AT:
		if (upper) {
			k16SoundTo();
			konamiSoundOkiBank(data >> 8 & 7);
		}
		break;
	default: k156Write(n, at, data, mask); break;
	}
}

static uint16_t port(unsigned n, uint16_t value) {
	return n == K16_IN1 ? (uint16_t) ((value & ~3u) | k16Save()) : value;
}

// --- Interrupts ---

static void listTake(void) {
	k156List(k156.ram, hw.kind->far, 1, 0xFFFF);
}

static void blank(void) {
	if (!arcMameLike && k053246Takes(&k16.packed)) {  // (MAME draws the sprites as they are in the board's memory when it makes the picture)
		listTake();
	}
}

static void mystwarrLine(unsigned line) {
	bool const wanted = k156.tiles.more[INTERRUPTS] & INTERRUPTS_ON;
	if (line == k16Hw.time.blank) {
		blank();
		if (wanted) {
			k16Ask(0, 2);
		}
	} else if (line == 0 && wanted) {
		k16Ask(0, 4);
	}
}

// The 6 is the 053252's first one, the blank's (the program resets that chip's there), and the 5 says that the list of sprites has been copied.
static void metamrphLine(unsigned line) {
	enum { MAME_SIXTH = 24, FIFTH = 248, MAME_ROAD = 900 };  // (microseconds)
	if (line == k16Hw.time.blank) {
		blank();
		if (arcMameLike) {
			k16EventIn(MAME_ROAD);
		}
	}
	if (line == (arcMameLike ? MAME_SIXTH : k16Hw.time.blank)) {
		k16Ask(0, 6);
	} else if (line == FIFTH && k053246Takes(&k16.packed)) {
		k16Ask(0, 5);
	}
	if (line == k16Hw.time.first && !arcMameLike) {
		k156FrameBegins();
	}
}

static void martchmpLine(unsigned line) {
	enum { SECOND = 23, SIXTH = 247 };         // the picture's beginning and its end
	bool const wanted = k16.registers[CONTROL] & CONTROL_INTERRUPTS;
	if (line == k16Hw.time.blank) {
		blank();
	}
	if (line == SECOND && wanted) {
		k16Ask(0, 2);
	} else if (line == SIXTH && wanted && k053246Takes(&k16.packed)) {
		k16Ask(0, 6);
	}
}

static void mapLine(unsigned line) {
	if (line == k16Hw.time.blank) {
		blank();
		k16Ask(0, 5);
	}
}

// --- The picture ---

enum { TILE_COLORS = 0x7F };                 // (of 16 each, whatever the bits of a dot)

static unsigned layerColors(unsigned layer, unsigned color) {
	return ((unsigned) k156.chooser.registers[K055555_COLORS_A + layer] << 4 | color) & TILE_COLORS;
}

static void mystwarrTile(unsigned layer, struct K056832Cell* c) {
	c->color = layerColors(layer, c->color >> 1 & 0x0F), c->kind = c->word >> 2 & 3;
}

static void viostormTile(unsigned layer, struct K056832Cell* c) {
	c->color = layerColors(layer, c->color >> 2 & 0x0F), c->kind = c->word & 3;
}

static void fivesTile(unsigned layer, struct K056832Cell* c) {
	c->color = layerColors(layer, c->color >> 1 & 0x1E), c->kind = 0;
}

static void foursTile(unsigned layer, struct K056832Cell* c) {
	c->color = layerColors(layer, c->color >> 2 & 0x0F), c->kind = 0;
}

static uint32_t spriteColors(uint32_t color) {
	return (uint32_t) k156.chooser.registers[K055555_COLORS_SPRITES] << hw.kind->spriteColors | color;
}

static void mystwarrSprite(struct GxSprite* s) {
	s->number = s->word & 0xE0, s->mix = s->word >> 8 & 3, s->color = spriteColors(s->word & 0x1F);
}

static void viostormSprite(struct GxSprite* s) {
	mystwarrSprite(s);
	s->number >>= 2, s->bare = (s->word >> 10 & 3) == 3;
}

static void gaiapolsSprite(struct GxSprite* s) {
	s->number = s->word & 0xE0, s->color = spriteColors((s->word >> 4 & 0x20) | (s->word & 0x1F));
}

static void martchmpSprite(struct GxSprite* s) {
	enum { SHADOW = 0x11F };                 // (whether the board or a chip sees to that isn't known)
	const uint8_t* const r = k156.chooser.registers;
	s->shadow = (s->word & 0x3FF) == SHADOW, s->color = spriteColors(s->word & 0x1F);
	s->number = r[K055555_NUMBER_INSIDE] & 0xF0 ? r[K055555_NUMBER_SPRITES] : s->word & 0xF0;
}

static void dadandrnMap(unsigned column, unsigned row, struct K053936Cell* c) {
	enum { TURN = 0x40, NUMBERS = 0x40000, COLORS = 7 };
	unsigned const n = row * MAP_SIDE + column, high = hw.mapRom[n];
	c->dots = hw.mapTiles.dots + (size_t) (((high & 0x1F) << 8 | hw.mapRom[NUMBERS + n]) % hw.mapTiles.count) * TILE_DOTS;
	c->color = (k156.chooser.registers[K055555_COLORS_1] & COLORS) * 256u, c->turnX = high & TURN ? 15 : 0;
}

static void gaiapolsMap(unsigned column, unsigned row, struct K053936Cell* c) {
	enum { MORE_COLORS = 0x80, HIGH = 0x20000, LOW = 0x60000 };
	unsigned const n = row * MAP_SIDE + column, high = hw.mapRom[HIGH + n], color = hw.mapRom[n / 2] >> (n & 1 ? 0 : 4) & 15;
	c->dots = hw.mapTiles.dots + (size_t) (((high & 0x3F) << 8 | hw.mapRom[LOW + n]) % hw.mapTiles.count) * TILE_DOTS;
	c->color = (((unsigned) k156.chooser.registers[K055555_COLORS_1] << 4 | (high & MORE_COLORS ? 0x10 : 0) | color) & TILE_COLORS) * 16, c->turnX = 0;
}

// The part of the turned map that is seen: 1, 2 or 4 times 128 dots each way
static void mapClip(void) {
	unsigned const word = own.clip[0], x = word & 0x3F, y = word >> 6 & 0x3F, wide = word >> 12 & 3, high = word >> 14;
	hw.map.clips = own.clip[1] & CLIPS;
	hw.map.fromX = (uint16_t) (x * 128), hw.map.toX = (uint16_t) ((x + (wide < 2 ? 4 : 4 - wide)) * 128 - 1);
	hw.map.fromY = (uint16_t) (y * 128), hw.map.toY = (uint16_t) ((y + (high < 2 ? 4 : 4 - high)) * 128 - 1);
}

static void show(struct KonamiPicture* p) {
	const struct Kind* const kind = hw.kind;
	if (arcMameLike) {
		listTake();
	}
	for (unsigned i = 0; i < K053247_SPRITES; i++) {
		memcpy(&hw.sprites[i * K053247_WORDS], &k156.ram[i * kind->far], K053247_WORDS * sizeof(uint16_t));
	}
	konamiPictureFill(p, 0);
	hw.chips.first = kind->road || (kind->map && (own.map & MAP_SHOWN));
	if (kind->road) {
		k053250Draw(&k156.road, &k156Hw.road, p, (unsigned) k156.chooser.registers[K055555_COLORS_1] << 4 & TILE_COLORS, MARK);
	} else if (hw.chips.first) {
		mapClip();
		k053936Draw(&k16.turned, &hw.map, p, false, MARK);
	}
}

static void mix(const struct KonamiPicture* p, const uint32_t* colors) {
	enum { SECOND_MAP = 1 << 1, WHICH = 13, NUMBERS = 0xEF };
	hw.chips.forced = hw.kind->shareIsFront && k156.chooser.registers[K055555_NUMBER_INSIDE] == NUMBERS && k156.mixer.registers[WHICH] ? SECOND_MAP : 0;
	gxMix(&own.mix, &hw.chips, p, colors);
}

// --- The machines ---

static const struct ArcLayout mapBytes = { .width = 16, .height = 16, .planes = 8, .step = 8 * TILE_DOTS, .plane = { 0, 1, 2, 3, 4, 5, 6, 7 },
	.x = { 0, 8, 16, 24, 32, 40, 48, 56, 64, 72, 80, 88, 96, 104, 112, 120 },
	.y = { 0, 128, 256, 384, 512, 640, 768, 896, 1024, 1152, 1280, 1408, 1536, 1664, 1792, 1920 } };
static const struct ArcLayout mapHalves = { .width = 16, .height = 16, .planes = 4, .step = 4 * TILE_DOTS, .plane = { 0, 1, 2, 3 },
	.x = { 0, 4, 8, 12, 16, 20, 24, 28, 32, 36, 40, 44, 48, 52, 56, 60 },
	.y = { 0, 64, 128, 192, 256, 320, 384, 448, 512, 576, 640, 704, 768, 832, 896, 960 } };

static bool mapLoad(const struct Kind* kind) {
	const struct ArcMemory* const tiles = arcMemory("gfx3");
	const struct ArcMemory* const numbers = arcMemory("gfx4");
	struct ArcLayout layout = *kind->mapTiles;
	if (!tiles || !numbers || numbers->size < (kind->map == gaiapolsMap ? 0xA0000 : 0x80000)) {
		return false;
	}
	layout.count = (uint32_t) (8 * tiles->size / layout.step);
	hw.mapRom = numbers->data, hw.mapSize = (uint32_t) numbers->size, hw.mapTilesRom = tiles->data, hw.mapTilesSize = (uint32_t) tiles->size;
	// (MAME draws each line of this map one line lower than its registers say, and has its place from side to side by eye: so is it done here.)
	hw.map = (struct K053936Wiring) { .columns = MAP_SIDE, .rows = MAP_SIDE, .right = kind->mapRight, .down = 1, .endless = true, .noWindow = arcMameLike,
		.cell = kind->map };
	return layout.count && arcTilesLoad(&hw.mapTiles, tiles, &layout);
}

static bool kindLoad(const struct Kind* kind) {
	memset(&hw, 0, sizeof(hw));
	hw.kind = kind;
	bool const good = k156Load("k056832", NULL, kind->road) && k055673Load(&k16Hw.packed, "k055673", kind->bits == 5) && (!kind->map || mapLoad(kind));
	for (unsigned i = 0; i < K056832_LAYERS; i++) {
		k156Hw.tiles.right[i] = kind->right[i];
	}
	k156Hw.tiles.cell = kind->tile, k156Hw.tiles.down[0] = kind->firstDown;
	k156Hw.road.right = -7, k16Hw.packed.early = true;
	k16Hw.memory[MORE] = (struct K16Memory) { own.more, sizeof(own.more) };
	hw.chips = (struct GxChips) { .maps = &k156.tiles, .mapsWiring = &k156Hw.tiles, .sprites = &k16.packed, .spritesWiring = &k16Hw.packed, .chooser = &k156.chooser,
		.mixer = &k156.mixer, .sprite = kind->sprite, .colors = k16Hw.machine->colors, .bits = kind->bits, .flat = kind->flat, .firstMixes = !kind->road,
		.shareIsFront = kind->shareIsFront };
	arcStatePart(&own, sizeof(own), NULL);
	return good;
}

static bool mystwarrLoad(void) {
	static const struct Kind kind = { .right = { -5, -3, -1, 0 }, .far = 0x80, .bits = 5, .spriteColors = 5, .tile = mystwarrTile, .sprite = mystwarrSprite };
	return kindLoad(&kind);
}

static bool viostormLoad(void) {
	static const struct Kind kind = { .right = { -1, 1, 3, 4 }, .far = 8, .bits = 4, .spriteColors = 4, .tile = viostormTile, .sprite = viostormSprite };
	return kindLoad(&kind);
}

static bool metamrphLoad(void) {
	static const struct Kind kind = { .right = { 2, 4, 6, 7 }, .far = 8, .bits = 4, .spriteColors = 4, .tile = viostormTile, .sprite = viostormSprite,
		.road = "k053250_1" };
	return kindLoad(&kind);
}

static bool martchmpLoad(void) {
	static const struct Kind kind = { .right = { -6, -4, -2, -1 }, .far = 0x20, .bits = 5, .spriteColors = 5, .tile = fivesTile, .sprite = martchmpSprite,
		.shareIsFront = true };
	return kindLoad(&kind);
}

static bool dadandrnLoad(void) {
	static const struct Kind kind = { .right = { 2, 4, 6, 7 }, .far = 0x80, .bits = 5, .spriteColors = 3, .tile = fivesTile, .sprite = mystwarrSprite,
		.map = dadandrnMap, .mapRight = -8, .mapTiles = &mapBytes, .flat = true };
	return kindLoad(&kind);
}

static bool gaiapolsLoad(void) {
	static const struct Kind kind = { .right = { -1, 2, 4, 5 }, .firstDown = -1, .far = 0x80, .bits = 4, .spriteColors = 4, .tile = foursTile,
		.sprite = gaiapolsSprite, .map = gaiapolsMap, .mapRight = -10, .mapTiles = &mapHalves };
	return kindLoad(&kind);
}

static void power(void) {
	k156Power();
	memset(&own, 0, sizeof(own));
	gxPower(&own.mix);
}

static void unload(void) {
	arcTilesFree(&hw.mapTiles);
	k156Unload();
}

// What the programs give the 053252. (Until they do, MAME's pictures have 256 lines in the same time.)
static const struct K16Time slow = { 6000000, 384, 264, 240, 16, 224 }, slowUp = { 6000000, 384, 264, 239, 15, 224 }, slowDown = { 6000000, 384, 264, 241, 17, 224 },
	fast = { 8000000, 512, 264, 240, 16, 224 }, fastDown = { 8000000, 512, 264, 247, 23, 224 };
static const struct K16Time mame = { 6000000, 396, 256, 240, 16, 224 }, mameUp = { 6000000, 396, 256, 239, 15, 224 }, mameDown = { 6000000, 396, 256, 241, 17, 224 },
	mameFast = { 8000000, 528, 256, 240, 16, 224 };

static const struct K16Spot mystwarrSpots[] = {
	{ 0x000000, 0x1FFFFF, .what = K16_ROM },
	{ 0x200000, 0x20FFFF, .what = K16_WORK },
	{ 0x400000, 0x40FFFF, .what = K16_MEMORY, .n = 0 },
	{ 0x480000, 0x4800FF, .what = K16_OWN, .n = K156_CHOOSER },
	{ 0x482000, 0x48200F, .what = K16_OWN, .n = SPRITES_ROM },
	{ 0x482010, 0x48201F, .what = K16_OWN, .n = SPRITES_SET },
	{ 0x484000, 0x484007, .what = K16_PACKED_SET, .half = K16_EACH },
	{ 0x48A000, 0x48A01F, .what = K16_OWN, .n = K156_MIXER },
	{ 0x48C000, 0x48C03F, .what = K16_OWN, .n = K156_SET },
	{ 0x490000, 0x490001, .what = K16_OWN, .n = SAVE_HIGH },
	{ 0x492000, 0x492001, .what = K16_DOG },
	{ 0x494000, 0x494001, .what = K16_PORT, .n = K16_P1_P2 },
	{ 0x494002, 0x494003, .what = K16_PORT, .n = K16_P3_P4 },
	{ 0x496000, 0x496001, .what = K16_PORT, .n = K16_IN0 },
	{ 0x496002, 0x496003, .what = K16_PORT, .n = K16_IN1 },
	{ 0x498000, 0x49801F, .what = K16_BOTH, .half = K16_LOW },
	{ 0x49A000, 0x49A001, .what = K16_ASK },
	{ 0x49C000, 0x49C01F, .what = K16_OWN, .n = K156_BEAM },
	{ 0x49E000, 0x49E007, .what = K16_OWN, .n = K156_MORE },
	{ 0x600000, 0x601FFF, .what = K16_OWN, .n = K156_TILES },
	{ 0x602000, 0x603FFF, .what = K16_OWN, .n = K156_TILES },
	{ 0x680000, 0x683FFF, .what = K16_OWN, .n = K156_ROM },
	{ 0x700000, 0x701FFF, .what = K16_SCREEN },
	{ .what = K16_END },
};

#define VIOSTORM_FIRST \
	{ 0x000000, 0x1FFFFF, .what = K16_ROM }, \
	{ 0x200000, 0x20FFFF, .what = K16_WORK }, \
	{ 0x210000, 0x21FFFF, .what = K16_MEMORY, .n = 0 }, \
	{ 0x240000, 0x240007, .what = K16_PACKED_SET, .half = K16_EACH }, \
	{ 0x244000, 0x24400F, .what = K16_OWN, .n = SPRITES_ROM }, \
	{ 0x244010, 0x24401F, .what = K16_OWN, .n = SPRITES_SET }
#define VIOSTORM_NEXT \
	{ 0x254000, 0x25401F, .what = K16_OWN, .n = K156_MIXER }, \
	{ 0x258000, 0x2580FF, .what = K16_OWN, .n = K156_CHOOSER }
#define VIOSTORM_SOUND \
	{ 0x260000, 0x26001F, .what = K16_OWN, .n = K156_BEAM }, \
	{ 0x264000, 0x264001, .what = K16_ASK }, \
	{ 0x268000, 0x26801F, .what = K16_BOTH, .half = K16_LOW }
#define VIOSTORM_LAST \
	{ 0x26C000, 0x26C007, .what = K16_OWN, .n = K156_MORE }, \
	{ 0x270000, 0x27003F, .what = K16_OWN, .n = K156_SET }, \
	{ 0x274000, 0x274001, .what = K16_PORT, .n = K16_P1_P3 }, \
	{ 0x274002, 0x274003, .what = K16_PORT, .n = K16_P2_P4 }, \
	{ 0x278000, 0x278001, .what = K16_PORT, .n = K16_IN0 }, \
	{ 0x278002, 0x278003, .what = K16_PORT, .n = K16_IN1 }, \
	{ 0x27C000, 0x27C001, .what = K16_OWN, .n = SAVE_LOW }, \
	{ 0x300000, 0x301FFF, .what = K16_OWN, .n = K156_TILES }, \
	{ 0x302000, 0x303FFF, .what = K16_OWN, .n = K156_TILES }
#define VIOSTORM_WINDOWS \
	{ 0x310000, 0x311FFF, .what = K16_OWN, .n = K156_ROM }, \
	{ 0x320000, 0x321FFF, .what = K16_OWN, .n = K156_ROAD_ROM }, \
	{ 0x330000, 0x331FFF, .what = K16_SCREEN }, \
	{ .what = K16_END }
#define VIOSTORM_NO_ROAD \
	{ 0x24C000, 0x24FFFF, .what = K16_MEMORY, .n = MORE }, \
	{ 0x250000, 0x25000F, .what = K16_OWN, .n = SPARE }
#define VIOSTORM_MIRRORS \
	{ 0x304000, 0x305FFF, .what = K16_OWN, .n = K156_TILES }, \
	{ 0x306000, 0x307FFF, .what = K16_OWN, .n = K156_TILES }, \
	{ 0x310000, 0x311FFF, .what = K16_OWN, .n = K156_ROM }, \
	{ 0x330000, 0x331FFF, .what = K16_SCREEN }, \
	{ .what = K16_END }
static const struct K16Spot metamrphSpots[] = {
	VIOSTORM_FIRST,
	{ 0x24C000, 0x24FFFF, .what = K16_OWN, .n = K156_ROAD },
	{ 0x250000, 0x25000F, .what = K16_OWN, .n = K156_ROAD_SET },
	VIOSTORM_NEXT,
	VIOSTORM_SOUND,
	VIOSTORM_LAST,
	VIOSTORM_WINDOWS,
};
static const struct K16Spot viostormSpots[] = {
	VIOSTORM_FIRST,
	VIOSTORM_NO_ROAD,
	VIOSTORM_NEXT,
	{ 0x25C000, 0x25C03F, .what = K16_OWN, .n = GUARD_55550 },
	VIOSTORM_SOUND,
	VIOSTORM_LAST,
	VIOSTORM_MIRRORS,
};
static const struct K16Spot copySpots[] = {
	VIOSTORM_FIRST,
	VIOSTORM_NO_ROAD,
	VIOSTORM_NEXT,
	{ 0x25C000, 0x25C03F, .what = K16_OWN, .n = GUARD_55550 },
	{ 0x260000, 0x26001F, .what = K16_OWN, .n = K156_BEAM },
	{ 0x264FFE, 0x264FFF, .what = K16_OWN, .n = OKI_BANK_AT },
	{ 0x268FFE, 0x268FFF, .what = K16_OKI, .half = K16_HIGH },
	VIOSTORM_LAST,
	VIOSTORM_MIRRORS,
};

static const struct K16Spot martchmpSpots[] = {
	{ 0x000000, 0x0FFFFF, .what = K16_ROM },
	{ 0x100000, 0x10FFFF, .what = K16_WORK },
	{ 0x300000, 0x3FFFFF, .what = K16_ROM, .from = 0x300000 },
	{ 0x400000, 0x4000FF, .what = K16_OWN, .n = K156_CHOOSER },
	{ 0x402000, 0x40200F, .what = K16_OWN, .n = SPRITES_ROM },
	{ 0x402010, 0x40201F, .what = K16_OWN, .n = SPRITES_SET },
	{ 0x404000, 0x404007, .what = K16_PACKED_SET, .half = K16_EACH },
	{ 0x40A000, 0x40A01F, .what = K16_OWN, .n = K156_MIXER },
	{ 0x40C000, 0x40C03F, .what = K16_OWN, .n = K156_SET },
	{ 0x40E000, 0x40E03F, .what = K16_OWN, .n = GUARD_53990 },
	{ 0x410000, 0x410001, .what = K16_OWN, .n = MCHAMP_SAVE },
	{ 0x412000, 0x412001, .what = K16_OWN, .n = MCHAMP_CONTROL },
	{ 0x414000, 0x414001, .what = K16_PORT, .n = K16_P1_P2 },
	{ 0x414002, 0x414003, .what = K16_PORT, .n = K16_P3_P4 },
	{ 0x416000, 0x416001, .what = K16_PORT, .n = K16_IN0 },
	{ 0x416002, 0x416003, .what = K16_PORT, .n = K16_IN1 },
	{ 0x418000, 0x41801F, .what = K16_BOTH, .half = K16_LOW },
	{ 0x41A000, 0x41A001, .what = K16_ASK },
	{ 0x41C000, 0x41C01F, .what = K16_OWN, .n = K156_BEAM },
	{ 0x41E000, 0x41E007, .what = K16_OWN, .n = K156_MORE },
	{ 0x480000, 0x483FFF, .what = K16_MEMORY, .n = 0 },
	{ 0x600000, 0x601FFF, .what = K16_SCREEN },
	{ 0x680000, 0x681FFF, .what = K16_OWN, .n = K156_TILES },
	{ 0x682000, 0x683FFF, .what = K16_OWN, .n = K156_TILES },
	{ 0x700000, 0x703FFF, .what = K16_OWN, .n = K156_ROM },
	{ .what = K16_END },
};

#define MAP_FIRST \
	{ 0x400000, 0x40FFFF, .what = K16_MEMORY, .n = 0 }, \
	{ 0x410000, 0x411FFF, .what = K16_OWN, .n = K156_TILES }, \
	{ 0x412000, 0x413FFF, .what = K16_OWN, .n = K156_TILES }, \
	{ 0x420000, 0x421FFF, .what = K16_SCREEN }, \
	{ 0x430000, 0x430007, .what = K16_PACKED_SET, .half = K16_EACH }
#define MAP_NEXT \
	{ 0x450000, 0x45000F, .what = K16_OWN, .n = SPRITES_ROM }, \
	{ 0x450010, 0x45001F, .what = K16_OWN, .n = SPRITES_SET }, \
	{ 0x460000, 0x46001F, .what = K16_TURNED }, \
	{ 0x470000, 0x470FFF, .what = K16_TURNED_LINES }, \
	{ 0x480000, 0x48003F, .what = K16_OWN, .n = K156_SET }, \
	{ 0x482000, 0x482007, .what = K16_OWN, .n = K156_MORE }, \
	{ 0x484000, 0x484003, .what = K16_OWN, .n = MAP_CLIP }, \
	{ 0x486000, 0x48601F, .what = K16_OWN, .n = K156_BEAM }, \
	{ 0x488000, 0x4880FF, .what = K16_OWN, .n = K156_CHOOSER }, \
	{ 0x48A000, 0x48A01F, .what = K16_BOTH, .half = K16_HIGH }, \
	{ 0x48C000, 0x48C01F, .what = K16_OWN, .n = K156_MIXER }, \
	{ 0x48E000, 0x48E001, .what = K16_PORT, .n = K16_IN0_P1 }, \
	{ 0x48E020, 0x48E021, .what = K16_OWN, .n = SECOND_PLAYER }, \
	{ 0x600000, 0x60FFFF, .what = K16_WORK }
#define MAP_LAST \
	{ 0x6A0000, 0x6A0001, .what = K16_OWN, .n = SAVE_LOW }, \
	{ 0x6C0000, 0x6C0001, .what = K16_OWN, .n = MAP_ON }, \
	{ 0x6E0000, 0x6E0001, .what = K16_ASK }, \
	{ 0x800000, 0x87FFFF, .what = K16_OWN, .n = MAP_NUMBERS }, \
	{ 0xA00000, 0xA7FFFF, .what = K16_OWN, .n = MAP_COLORS }, \
	{ 0xC00000, 0xDFFFFF, .what = K16_OWN, .n = MAP_TILES }, \
	{ 0xE00000, 0xE00001, .what = K16_DOG }, \
	{ .what = K16_END }
static const struct K16Spot dadandrnSpots[] = {
	{ 0x000000, 0x1FFFFF, .what = K16_ROM },
	MAP_FIRST,
	{ 0x440000, 0x443FFF, .what = K16_OWN, .n = K156_ROM },
	MAP_NEXT,
	{ 0x680000, 0x68003F, .what = K16_OWN, .n = GUARD_55550 },
	MAP_LAST,
};
static const struct K16Spot gaiapolsSpots[] = {
	{ 0x000000, 0x2FFFFF, .what = K16_ROM },
	MAP_FIRST,
	{ 0x440000, 0x441FFF, .what = K16_OWN, .n = K156_ROM },
	MAP_NEXT,
	{ 0x660000, 0x66003F, .what = K16_BOXES, .half = K16_LOW },
	MAP_LAST,
};

static void event(void) {
	k156FrameBegins();
}

#define COMMON .hertz = 16000000, .colors = 2048, .rgb = true, .wide = true, .ownList = true, .saves = true, .port = port, .read = ownRead, .write = ownWrite, \
	.power = power, .event = event, .show = show, .mix = mix, .workSize = WORK
#define TWO_CHIPS .roms = { .program = "soundcpu", .adpcm = { "k054539", "k054539" } }
static const struct K16Machine machines[] = {
	{ .name = "mystwarr", COMMON, TWO_CHIPS, .time = &slow, .mameTime = &mame, .mameShows = 600, .left = 24, .width = 288, .spritesRight = -48, .spritesUp = -24,
		.spots = mystwarrSpots, .load = mystwarrLoad, .line = mystwarrLine, .sound = &konamiSoundMystwarr, .workAt = 0x200000 },
	{ .name = "metamrph", COMMON, TWO_CHIPS, .time = &slowUp, .mameTime = &mameUp, .mameShows = 900, .left = 24, .width = 288, .spritesRight = -51, .spritesUp = -24,
		.spots = metamrphSpots, .load = metamrphLoad, .line = metamrphLine, .sound = &konamiSoundMetamrph, .workAt = 0x200000 },
	{ .name = "viostorm", COMMON, TWO_CHIPS, .time = &fast, .mameTime = &mameFast, .mameShows = 900, .left = 40, .width = 384, .spritesRight = -62, .spritesUp = -23,
		.spots = viostormSpots, .load = viostormLoad, .line = metamrphLine, .sound = &konamiSoundViostorm, .workAt = 0x200000 },
	{ .name = "viostormbl", COMMON, .roms = { .oki = "oki" }, .time = &fast, .mameTime = &mameFast, .mameShows = 900, .left = 40, .width = 384, .spritesRight = -62,
		.spritesUp = -23, .spots = copySpots, .load = viostormLoad, .line = metamrphLine, .sound = &konamiSoundViostormbl, .workAt = 0x200000 },
	{ .name = "martchmp", COMMON, .roms = { .program = "soundcpu", .adpcm = { "k054539" } }, .time = &fastDown, .mameTime = &mameFast, .behind = 7, .left = 32,
		.width = 384, .spritesRight = -58, .spritesUp = -23, .spots = martchmpSpots, .load = martchmpLoad, .line = martchmpLine, .sound = &konamiSoundMartchmp,
		.workAt = 0x100000 },
	{ .name = "dadandrn", COMMON, TWO_CHIPS, .time = &slowDown, .mameTime = &mameDown, .mameShows = 600, .left = 24, .width = 288,
		.spritesRight = -42, .spritesUp = -22, .spots = dadandrnSpots, .load = dadandrnLoad, .line = mapLine, .sound = &konamiSoundViostorm, .workAt = 0x600000 },
	{ .name = "gaiapols", COMMON, TWO_CHIPS, .time = &fast, .mameTime = &mameFast, .mameShows = 600, .left = 40, .width = 376, .spritesRight = -61, .spritesUp = -22,
		.spots = gaiapolsSpots, .load = gaiapolsLoad, .line = mapLine, .sound = &konamiSoundGaiapols, .workAt = 0x600000 },
};

static bool load(char* problem, size_t size) {
	if (!k16Load(machines, sizeof(machines) / sizeof(machines[0]), problem, size)) {
		return false;
	}
	arcWatched[0] = (struct ArcWork) { (uint8_t*) k16.ram, WORK, k16Hw.machine->workAt };
	arcWatched[1] = (struct ArcWork) { (uint8_t*) k16.colors, 0x2000, 0 };
	arcWatched[2] = (struct ArcWork) { (uint8_t*) k156.tiles.ram, 2 * K056832_PAGES * K056832_PAGE, 0 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) hw.sprites, sizeof(hw.sprites), 0 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) k156.road.ram, sizeof(k156.road.ram), 0 };
	arcWatched[5] = (struct ArcWork) { (uint8_t*) k16.turned.lines, sizeof(k16.turned.lines), 0 };
	arcWatched[6] = (struct ArcWork) { (uint8_t*) k16.turned.registers, sizeof(k16.turned.registers), 0 };
	return true;
}

const struct ArcBoard mystwarrBoard = { "Konami's mystwarr, metamrph, viostorm, martchmp, mmaulers and gaiapols", load, unload, k16Power, k16Frame, k16Mode };
