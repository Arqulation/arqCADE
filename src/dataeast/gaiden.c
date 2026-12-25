/* Copyright (c) Phil Stroffolino
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tecmo/gaiden.cpp (BSD-3-Clause). */

// Tecmo's boards of 1988 to 1991 with a 68000: two maps of tiles of 16 x 16 dots, one of small ones for text, chained sprites, a mixer that adds the
// light of two of them, and a Z80 with two YM2203s and an MSM6295. Some have a guard, an 8749 whose program nobody has read: it gives the addresses that
// the game jumps to. The copies have sprites of a kind of their own, no blending, and other sound: a YM2151, or two MSM5205s beside the YM2203s.

#include "gaiden.h"

#include <stdio.h>
#include <string.h>

#include "../msm5205.h"
#include "../tiles.h"
#include "crossed.h"
#include "decosound.h"
#include "tecmomix.h"
#include "tecmospr.h"

enum {
	CLOCK = 144000000, LINES = 256, WIDTH = 256, HEIGHT = 224, SIDE = 256,
	RAM = 0x4000, TEXT = 0x1000, MAP = 0x2000, OBJECTS = 0x2000, PALETTE = 0x2000, COLORS = PALETTE / 2, PENS = 16, GROUPS = 32, IRQ = 5,
	VOICE_TICKS = CLOCK / 400000 * 96,   // an MSM5205's half byte
	ABOVE = 0x8000,                      // in the copies' dots: of the front map or the text
};
enum Port { SYSTEM, PLAYERS, SWITCHES, PORTS };
enum Kind { PLAIN, GUARDED, GUARDED_LATER, BOWL, COPY };
enum Layer { REAR, FRONT, LETTERS, LAYERS };

struct Machine {
	const char* name;
	enum Kind kind;
	uint32_t hertz, soundHertz;
	uint32_t ticksFrame;        // MAME's rates of pictures, measured on the boards
	uint8_t top;                // the first line that is seen
};

static struct {
	struct Arc68k cpu;
	struct ArcClock clock;
	uint8_t ram[RAM];
	uint16_t palette[COLORS], text[TEXT / 2], maps[2][MAP / 2], objects[OBJECTS / 2], buffered[OBJECTS / 2];
	uint16_t across[LAYERS], down[LAYERS];       // how far each layer is moved, and from where on that counts
	uint16_t offsetAcross[LAYERS], offsetDown[LAYERS];
	uint8_t objectsDown, turned, late;
	uint8_t guard, guardCode, guardLater;        // what the guard says, what it was asked, and that its second table is the one now
	struct Msm5205 msm[2];                       // COPY's
	int64_t voiceAt;                             // when the MSM5205s' clock next rises
	uint8_t voice[2], voiceBank, voiceUpper;
} board;
static struct {
	const struct Machine* machine;
	const uint32_t* port[PORTS];
	const uint8_t* player;
	struct ArcTiles text, maps[2], sprites;
} hw;
static struct Arc68kBus bus;
static struct ArcStream voices[2];
static uint16_t layerDots[LAYERS][SIDE * SIDE], spriteDots[SIDE * SIDE];
static uint16_t pens[LAYERS][GROUPS][PENS];

static const struct Machine machines[] = {
	{ "shadoww", PLAIN, 9216000, 4000000, 2433666, 32 },
	{ "wildfang", GUARDED, 9216000, 4000000, 2433666, 32 },
	{ "raiga", GUARDED_LATER, 9216000, 4000000, 2433666, 32 },
	{ "drgnbowl", BOWL, 10000000, 6000000, 2400000, 16 },
	{ "mastninj", COPY, 10000000, 5000000, 2432843, 16 },
};
static bool isCopy(void) {
	return hw.machine->kind >= BOWL;
}

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68kNow());
}

// --- The picture ---

static struct ArcCell mapCell(unsigned column, unsigned row, enum Layer layer) {
	const uint16_t* const map = board.maps[layer];
	unsigned const at = row * 64 + column;
	uint16_t const look = map[at];
	unsigned const thin = layer == FRONT && !isCopy() && look & 8 ? GROUPS / 2 : 0;
	return (struct ArcCell) { .tile = map[MAP / 4 + at] & 0xFFF, .pens = pens[layer][(look >> 4 & 15) | thin] };
}
static struct ArcCell rearCell(unsigned column, unsigned row) {
	return mapCell(column, row, REAR);
}
static struct ArcCell frontCell(unsigned column, unsigned row) {
	return mapCell(column, row, FRONT);
}
static struct ArcCell textCell(unsigned column, unsigned row) {
	unsigned const at = row * 32 + column;
	return (struct ArcCell) { .tile = board.text[TEXT / 4 + at] & 0x7FF, .pens = pens[LETTERS][board.text[at] >> 4 & 15] };
}

// Where a layer begins, from what the program has written: another place if the picture is turned round
static void origins(int x[LAYERS], int y[LAYERS]) {
	for (unsigned i = 0; i < LAYERS; i++) {
		if (isCopy()) {
			x[i] = i == REAR ? -248 : i == FRONT ? -252 : 0, y[i] = 0;
		} else if (i == LETTERS) {
			int const down = board.offsetDown[i] & 0xFF;
			x[i] = (board.turned ? 0x4D : 0xB2) - (board.offsetAcross[i] & 0xFF), y[i] = board.turned ? 0xFF - down : down;
		} else {
			x[i] = (board.turned ? 0x14D : 0x3B2) - (board.offsetAcross[i] & 0x3FF), y[i] = (board.turned ? 0x2FF : 0x20) - (board.offsetDown[i] & 0x1FF);
		}
	}
}

static void mapsDraw(void) {                 // (the copies' all into one)
	static struct ArcCell (*const cells[LAYERS])(unsigned, unsigned) = { rearCell, frontCell, textCell };
	const struct ArcTiles* const tiles[LAYERS] = { &hw.maps[REAR], &hw.maps[FRONT], &hw.text };
	int x[LAYERS], y[LAYERS];
	origins(x, y);
	for (unsigned i = 0; i < LAYERS; i++) {
		struct ArcCanvas canvas = { .dots = layerDots[isCopy() ? REAR : i], .width = SIDE, .height = SIDE };
		if (!i || !isCopy()) {
			arcCanvasStart(&canvas, 0);
		}
		canvas.right = SIDE, canvas.top = hw.machine->top, canvas.bottom = hw.machine->top + HEIGHT;
		arcMap(&canvas, tiles[i], i == LETTERS ? 32 : 64, 32, (unsigned) (board.across[i] - x[i]), (unsigned) (board.down[i] - y[i]), false, false, cells[i]);
	}
}

static void spritesDraw(const uint16_t* s) {
	enum { SHOWN = 4, WORDS = 8, COUNT = 256 };
	struct ArcCanvas canvas = { .dots = spriteDots, .width = SIDE, .height = SIDE };
	unsigned const tallAt = hw.machine->kind == GUARDED_LATER ? 2 : 0;
	int const offset = (int8_t) board.objectsDown;
	arcCanvasStart(&canvas, 0);
	for (const uint16_t* const end = s + COUNT * WORDS; s < end; s += WORDS) {
		if (!(s[0] & SHOWN)) {
			continue;
		}
		unsigned const across = s[2] & 3, down = s[2] >> tallAt & 3;
		uint32_t const chain = ((1u << 2 * across) - 1) & 0x15, chainDown = ((1u << 2 * down) - 1) & 0x2A;
		int x = s[4] & 0x1FF, y = (s[3] + (board.turned ? -offset : offset)) & 0x1FF;
		x -= x >= 256 ? 512 : 0, y -= y >= 256 ? 512 : 0;
		uint16_t own[PENS] = { ARC_CLEAR };
		for (unsigned i = 1; i < PENS; i++) {
			own[i] = (uint16_t) ((s[0] & 0x3F0) << 4 | (s[2] & 0xF0) | i);
		}
		// (Turned round, the picture's middle is 32 lines lower than the sprites'.)
		tecmoSpriteDraw(&canvas, &hw.sprites, &(struct TecmoSprite) { .tile = s[1] & ~(chain | chainDown), .across = (uint8_t) (1u << across), .down = (uint8_t) (1u << down),
			.flipX = s[0] & 1, .flipY = s[0] & 2, .x = x, .y = y + (board.turned ? 32 : 0), .pens = own });
	}
}

// The copies' sprites, of one size: the first is above the others.
static void copySpritesDraw(uint16_t* dots) {
	enum { COUNT = 256, LOOKS = 0x400, BEHIND = 0x20, COVERED = 0x4000 };
	struct ArcCanvas canvas = { .dots = spriteDots, .width = SIDE, .height = SIDE };
	arcCanvasStart(&canvas, ARC_CLEAR);
	for (const uint16_t* s = board.objects + (COUNT - 1) * 4; s >= board.objects; s -= 4) {
		uint16_t const look = s[LOOKS], more = s[3];
		uint16_t own[PENS];
		for (unsigned i = 0; i < PENS; i++) {
			own[i] = i == PENS - 1 ? ARC_CLEAR : (uint16_t) ((more & BEHIND ? COVERED : 0) | 0x100 | (look & 15) << 4 | i);
		}
		uint32_t const tile = (s[0] & 0xFFu) | (more & 0x1Fu) << 8;
		int const y = 256 - (s[1] & 0xFF) - 12, x = (s[2] & 0xFF) + (look & 0x80 ? 0 : 256);
		arcDraw(&canvas, &hw.sprites, tile, own, more & 0x40, more & 0x80, x, y);
		arcDraw(&canvas, &hw.sprites, tile, own, more & 0x40, more & 0x80, x - 512, y);
	}
	for (unsigned i = 0; i < SIDE * SIDE; i++) {
		uint16_t const sprite = spriteDots[i];
		if (sprite != ARC_CLEAR && !(sprite & COVERED && dots[i] & ABOVE)) {
			dots[i] = sprite;
		}
	}
}

static const uint32_t* huesNow(void) {
	static uint32_t hues[COLORS];
	for (unsigned i = 0; i < COLORS; i++) {
		uint16_t const color = board.palette[i];
		hues[i] = ((color & 15u) << 16 | (color >> 4 & 15u) << 8 | (color >> 8 & 15u)) * 17;
	}
	return hues;
}

static void show(void) {
	if (arcPictureSkipped) {
		return;
	}
	static const struct TecmoMix mix = { .priorityAt = 10, .blendAt = 9, .colorAt = 4, .lowest = true, .rear = 0x300, .front = 0x200, .text = 0x100, .sprites = 0,
		.rearLit = 0x700, .frontLit = 0x600, .textLit = 0x500, .spritesLit = 0x400, .spritesThin = 0x800, .frontThin = 0xA00, .floor = 0x200, .floorLit = 0x600 };
	enum { MASK = 0x3FFF };
	const uint32_t* const hues = huesNow();
	unsigned const first = hw.machine->top * SIDE;
	mapsDraw();
	if (isCopy()) {
		copySpritesDraw(layerDots[REAR]);
	} else if (hw.machine->kind != GUARDED_LATER) {
		spritesDraw(board.objects);
	}
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++) {
		unsigned const at = first + (board.turned ? WIDTH * HEIGHT - 1 - i : i);
		arcPicture[i] = isCopy() ? hues[layerDots[REAR][at] & MASK] : tecmoMixDot(&mix, hues, layerDots[REAR][at], layerDots[FRONT][at], layerDots[LETTERS][at], spriteDots[at]);
	}
}

// --- The guard ---

struct Jump {
	uint8_t code;
	uint16_t to;
};
enum { SWITCH = 0xFFFE };  // from this one on it is the later table

static uint16_t jump(void) {
	static const uint16_t first[] = { 0x0C0C, 0x0CAC, 0x0D42, 0x0DA2, 0x0EEA, 0x112E, 0x1300, 0x13FA, 0x159A, 0x1630, 0x109A, 0x1700, 0x1750, 0x1806, 0x18D6, 0x1A44, 0x1B52 };
	static const struct Jump early[] = { { 0x0E, 0x4A46 }, { 0x11, 0x6704 }, { 0x12, SWITCH }, { 0x19, SWITCH }, { 0x28, SWITCH }, { 0x2D, 0x4E75 }, { 0x31, SWITCH },
		{ 0x33, 0x4E71 }, { 0x34, 0x60FC }, { 0x36, 0x7288 }, { 0x00, 0x6669 } };
	static const struct Jump later[] = { { 0x01, 0x494E }, { 0x02, 0x5F4B }, { 0x03, 0x4149 }, { 0x04, 0x5345 }, { 0x05, 0x525F }, { 0x06, 0x4D49 }, { 0x07, 0x5941 },
		{ 0x08, 0x5241 }, { 0x09, 0x5349 }, { 0x0A, 0x4D4F }, { 0x0B, 0x4A49 }, { 0x12, SWITCH }, { 0x13, 0x594F }, { 0x15, 0x4E75 }, { 0x19, SWITCH }, { 0x1C, 0x4E75 },
		{ 0x1E, 0x5349 }, { 0x23, 0x4E75 }, { 0x25, 0x4849 }, { 0x28, SWITCH }, { 0x2B, 0x524F }, { 0x31, SWITCH }, { 0x00, 0x5457 } };
	enum { CODES = 0x40, EARLY = sizeof(early) / sizeof(early[0]), LATER = sizeof(later) / sizeof(later[0]) };
	uint8_t const code = board.guardCode;
	if (hw.machine->kind == GUARDED) {
		return first[code < sizeof(first) / sizeof(first[0]) ? code : 0];
	}
	if (code >= CODES) {
		return 0;
	}
	const struct Jump* const table = board.guardLater ? later : early;
	unsigned const last = (board.guardLater ? LATER : EARLY) - 1;
	unsigned i = 0;
	while (i < last && table[i].code != code) {
		i++;
	}
	return table[i].to;        // (the last one, of code 0, for those that nobody has seen)
}

static void guardWrite(uint8_t data) {
	unsigned const step = data >> 4;
	switch (step) {
	case 0: board.guard = 0; break;
	case 1: board.guardCode = (uint8_t) (data << 4), board.guard = 0x10; break;
	case 2:
		board.guardCode |= data & 15, board.guard = 0x20;
		board.guardLater = board.guardLater || jump() == SWITCH;
		break;
	case 3: case 4: case 5: case 6:
		board.guard = (uint8_t) ((step + 1) << 4 | (jump() >> 4 * (6 - step) & 15));
		break;
	default: break;
	}
}

// --- The 68000's bus ---

static uint16_t readOther(uint32_t address, uint16_t mask) {
	(void) mask;
	switch (address & ~1u) {
	case 0x7A000: return (uint16_t) *hw.port[SYSTEM];
	case 0x7A002: return (uint16_t) *hw.port[PLAYERS];
	case 0x7A004: return (uint16_t) *hw.port[SWITCHES];
	case 0x7A006: return board.guard;
	default: return 0;
	}
}

static void scrollWrite(uint32_t address, uint16_t data) {  // 7A100 to 7A30D: the text's, the front map's and the rear one's
	enum { FROM_ACROSS = 0, DOWN = 4, FROM_DOWN = 8, ACROSS = 0xC };
	unsigned const n = (address >> 8 & 3) - 1, layer = LETTERS - n;
	bool const text = layer == LETTERS;
	switch (address & 0xFE) {
	case FROM_ACROSS: board.offsetAcross[layer] = data; break;
	case DOWN: board.down[layer] = data & 0x1FF; break;
	case FROM_DOWN: board.offsetDown[layer] = data; break;
	case ACROSS: board.across[layer] = data & (text ? 0xFF : 0x3FF); break;
	default: break;
	}
}

static void writeOther(uint32_t address, uint16_t data, uint16_t mask) {
	address &= ~1u;
	if (isCopy()) {
		switch (address) {
		case 0x7A00E: decoSoundLatch(nowTicks(), (uint8_t) (data >> 8)); break;
		case 0x7E000: arc68kIrq(&board.cpu, 0); break;
		case 0x7F000: board.down[REAR] = data & 0x1FF; break;
		case 0x7F002: board.across[REAR] = data & 0x3FF; break;
		case 0x7F004: board.down[FRONT] = data & 0x1FF; break;
		case 0x7F006: board.across[FRONT] = data & 0x3FF; break;
		default: break;
		}
		return;
	}
	if (address >= 0x7A100 && address < 0x7A400) {
		scrollWrite(address, data);
		return;
	}
	switch (address) {
	case 0x7A002: board.objectsDown = mask & 0xFF ? (uint8_t) data : board.objectsDown; break;
	case 0x7A802: decoSoundLatch(nowTicks(), (uint8_t) data); break;
	case 0x7A804:
		if (hw.machine->kind != PLAIN && mask & 0xFF00) {
			guardWrite((uint8_t) (data >> 8));
		}
		break;
	case 0x7A806: arc68kIrq(&board.cpu, 0); break;
	case 0x7A808: board.turned = mask & 0xFF ? data & 1 : board.turned; break;
	default: break;
	}
}

// --- The sound ---

static void playerWrite(uint32_t address, uint8_t data) {  // COPY's
	switch (address) {
	case 0xD000: board.voice[1] = data; break;
	case 0xD800: board.voice[0] = data; break;
	default:
		board.voiceBank = data;
		decoSoundMap(0x8000, 0xBFFF, hw.player + 0x4000 * (data & 7u));
		break;
	}
}

static const struct DecoPlace places[] = { { 0xF800, 0xF800, DECO_OKI }, { 0xF810, 0xF811, DECO_OPN }, { 0xF820, 0xF821, DECO_OPN_2 }, { 0xFC20, 0xFC20, DECO_LATCH } };
static const struct DecoPlace placesBowl[] = { { 0x10000, 0x10001, DECO_OPM }, { 0x10080, 0x10080, DECO_OKI }, { 0x100C0, 0x100C0, DECO_LATCH } };
static const struct DecoPlace placesCopy[] = { { 0xC400, 0xC401, DECO_OPN }, { 0xC800, 0xC801, DECO_OPN_2 }, { 0xCC00, 0xCC00, DECO_LATCH }, { 0xD000, 0xD000, DECO_BOARD },
	{ 0xD400, 0xD400, DECO_BOARD }, { 0xD800, 0xD800, DECO_BOARD } };

static void soundLoad(const struct ArcMemory* samples) {
	struct DecoSound s = { .cpu = DECO_Z80, .hertz = hw.machine->soundHertz, .program = hw.player, .fmGain = 0.60, .psgGain = 0.15, .samples = { samples }, .write = playerWrite };
	switch (hw.machine->kind) {
	case BOWL:
		s.programTo = 0xF7FF, s.ramFrom = 0xF800, s.ramSize = 0x800, s.places = placesBowl, s.count = sizeof(placesBowl) / sizeof(placesBowl[0]);
		s.opm = 4000000, s.opmGain = 0.40, s.oki[0] = 1000000, s.okiGain[0] = 0.50, s.portMask = 0xFF, s.latchIrq = true;
		break;
	case COPY:
		s.programTo = 0x7FFF, s.ramFrom = 0xF000, s.ramSize = 0x800, s.places = placesCopy, s.count = sizeof(placesCopy) / sizeof(placesCopy[0]);
		s.opn = 1250000, s.opnTwice = true, s.latchIrq = true;
		break;
	default:
		s.programTo = 0xEFFF, s.ramFrom = 0xF000, s.ramSize = 0x800, s.places = places, s.count = sizeof(places) / sizeof(places[0]);
		s.opn = 4000000, s.opnTwice = s.opnAsks = true, s.oki[0] = 1000000, s.okiGain[0] = 0.20, s.latchNmi = true;
		break;
	}
	decoSoundLoad(&s, CLOCK);
	if (hw.machine->kind == COPY) {
		arcStreamPart(&voices[0]);
		arcStreamPart(&voices[1]);
	}
}

// COPY's two MSM5205s run on one clock. With each of its rises they get the other half of the byte that the program gave each, the lower one first, and
// with every second one it is asked for the next.
static void voicesTo(uint64_t ticks) {
	enum { SILENT = 8 };
	for (; board.voiceAt <= (int64_t) ticks; board.voiceAt += VOICE_TICKS) {
		decoSoundTo((uint64_t) board.voiceAt);
		board.voiceUpper ^= 1;
		if (board.voiceUpper) {
			decoSoundNmi();
		}
		for (unsigned i = 0; i < 2; i++) {
			int level = 0;
			if (board.voiceBank & SILENT << i) {
				msm5205Reset(&board.msm[i]);
			} else {
				level = msm5205Next(&board.msm[i], board.voiceUpper ? board.voice[i] >> 4 : board.voice[i] & 15);
			}
			arcStreamAdd(&voices[i], level, level);
		}
	}
}

// --- Loading ---

static struct ArcLayout oblong(unsigned count, const uint32_t* planes) {  // 16 x 16 dots, a plane to a ROM, the right half after the left one
	struct ArcLayout l = { .width = 16, .height = 16, .planes = 4, .count = count, .step = 32 * 8 };
	memcpy(l.plane, planes, 4 * sizeof(planes[0]));
	for (unsigned i = 0; i < 16; i++) {
		l.x[i] = i % 8 + i / 8 * 128, l.y[i] = i * 8;
	}
	return l;
}

static bool tilesLoad(void) {
	const struct ArcMemory *const text = arcMemory("txtiles"), *const rear = arcMemory("bgtiles"), *const front = arcMemory("fgtiles"), *const sprites = arcMemory("sprites");
	enum Kind const kind = hw.machine->kind;
	if (!text || !rear || (!front && kind != BOWL) || !sprites) {
		return false;
	}
	struct ArcLayout small = { .width = 8, .height = 8, .planes = 4, .step = 32 * 8, .plane = { 0, 1, 2, 3 } }, large = small;
	large.width = large.height = 16, large.step = 128 * 8;
	for (unsigned i = 0; i < 16; i++) {
		small.x[i % 8] = i % 8 * 4, small.y[i % 8] = i % 8 * 32;
		large.x[i] = i % 8 * 4 + i / 8 * 256, large.y[i] = i % 8 * 32 + i / 8 * 512;
		if (kind == COPY) {
			large.x[i] = i % 8 + i / 8 * 256;
		}
	}
	if (kind == COPY) {
		large.plane[0] = 24, large.plane[1] = 16, large.plane[2] = 8, large.plane[3] = 0;
	}
	small.count = (uint32_t) (text->size / 32);
	bool good = arcTilesLoad(&hw.text, text, &small);
	if (kind == BOWL) {
		uint32_t const quarter = (uint32_t) (rear->size / 4), half = quarter / 2;
		for (unsigned i = 0; i < 2; i++) {
			uint32_t const from = i * half;
			uint32_t const planes[4] = { (3 * quarter + from) * 8, (2 * quarter + from) * 8, (quarter + from) * 8, from * 8 };
			struct ArcLayout const l = oblong(half / 32, planes);
			good = good && arcTilesLoad(&hw.maps[i], rear, &l);
		}
	} else {
		large.count = (uint32_t) (rear->size / 128);
		good = good && arcTilesLoad(&hw.maps[REAR], rear, &large);
		large.count = (uint32_t) (front->size / 128);
		good = good && arcTilesLoad(&hw.maps[FRONT], front, &large);
	}
	if (kind >= BOWL) {
		uint32_t const quarter = (uint32_t) (sprites->size / 4);
		uint32_t const planes[4] = { 0, quarter * 8, 2 * quarter * 8, 3 * quarter * 8 };
		struct ArcLayout const l = oblong(quarter / 32, planes);
		return good && arcTilesLoad(&hw.sprites, sprites, &l);
	}
	small.count = (uint32_t) (sprites->size / 32);
	return good && arcTilesLoad(&hw.sprites, sprites, &small);
}

// Some of the copies have address lines crossed.
static bool unscramble(const struct ArcMemory* m, const uint8_t* lines, unsigned count, size_t size) {
	return m && m->size >= size && romUncross(m->data, size, lines, count);
}

static bool romsMend(void) {
	static const uint8_t program[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 16, 15 };
	static const uint8_t bowl[] = { 0, 1, 2, 5, 6, 7, 8, 9, 10, 11, 12, 3, 4, 13, 14, 15, 17, 16 };
	static const uint8_t copy[] = { 0, 1, 2, 3, 4, 7, 8, 9, 10, 11, 12, 13, 14, 6, 5 };
	switch (hw.machine->kind) {
	case BOWL: {
		struct ArcMemory *const main = arcMemory("maincpu"), *const tiles = arcMemory("bgtiles");
		return (strcmp(arcGame.set->init, "drgnbowl") || unscramble(main, program, sizeof(program), main->size)) && tiles && unscramble(tiles, bowl, sizeof(bowl), tiles->size);
	}
	case COPY: return unscramble(arcMemory("bgtiles"), copy, sizeof(copy), 0x80000) && unscramble(arcMemory("fgtiles"), copy, sizeof(copy), 0x80000);
	default: return true;
	}
}

static void pensMake(void) {
	for (unsigned layer = 0; layer < LAYERS; layer++) {
		static const uint16_t copies[LAYERS] = { 0x300, ABOVE | 0x200, ABOVE };
		for (unsigned i = 0; i < GROUPS * PENS; i++) {
			unsigned const pen = i % PENS;
			bool const clear = isCopy() ? layer != REAR && pen == PENS - 1 : layer == LETTERS && !pen;
			pens[layer][i / PENS][pen] = clear ? ARC_CLEAR : (uint16_t) (isCopy() ? copies[layer] | (i & 0xFF) : i);
		}
	}
}

static void clocksSet(void) {
	board.clock.hertz = (uint64_t) hw.machine->hertz * arcCpuPercent / 100, board.clock.base = CLOCK;
}

static void stateLoaded(void) {
	arc68kLoaded(&board.cpu);
	clocksSet();
	board.clock.rest %= CLOCK;
	board.turned &= 1, board.voiceUpper &= 1;
	board.voiceAt = board.voiceAt < 0 || board.voiceAt > VOICE_TICKS ? 0 : board.voiceAt;
	if (hw.machine->kind == COPY) {
		msm5205Loaded(&board.msm[0]);
		msm5205Loaded(&board.msm[1]);
		arcStreamLoaded(&voices[0]);
		arcStreamLoaded(&voices[1]);
		decoSoundMap(0x8000, 0xBFFF, hw.player + 0x4000 * (board.voiceBank & 7u));
	}
}

static void unload(void) {
	arcTilesFree(&hw.text);
	arcTilesFree(&hw.maps[REAR]);
	arcTilesFree(&hw.maps[FRONT]);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static bool load(char* problem, size_t size) {
	enum { PROGRAM = 0x40000, PLAYER = 0x10000 };
	static const char* const tags[PORTS] = { "SYSTEM", "P1_P2", "DSW" };
	memset(&hw, 0, sizeof(hw));
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = strcmp(arcGame.set->machine, machines[i].name) ? hw.machine : &machines[i];
	}
	struct ArcMemory* const program = arcMemory("maincpu");
	const struct ArcMemory *const player = arcMemory("audiocpu"), *const samples = arcMemory("oki");
	if (!hw.machine || !program || program->size < PROGRAM || !player || player->size < (hw.machine->kind == COPY ? 2 * PLAYER : PLAYER)
		|| (!samples && hw.machine->kind != COPY) || !romsMend() || !tilesLoad()) {
		unload();
		snprintf(problem, size, "the set lacks a ROM");
		return false;
	}
	for (unsigned i = 0; i < PORTS; i++) {
		hw.port[i] = arcPort(tags[i]);
	}
	pensMake();
	arcWordsToHost(program->data, program->size);
	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther;
	arc68kMap(&bus, 0x00000, PROGRAM - 1, program->data, NULL);
	const struct {
		uint32_t at, size;
		void* data;
	} ram[] = { { 0x60000, RAM, board.ram }, { 0x70000, TEXT, board.text }, { 0x72000, MAP, board.maps[FRONT] }, { 0x74000, MAP, board.maps[REAR] },
		{ 0x76000, OBJECTS, board.objects }, { 0x78000, PALETTE, board.palette } };
	for (unsigned i = 0; i < sizeof(ram) / sizeof(ram[0]); i++) {
		arc68kMap(&bus, ram[i].at, ram[i].at + ram[i].size - 1, ram[i].data, ram[i].data);
		arcWatched[i] = (struct ArcWork) { ram[i].data, ram[i].size, ram[i].at };
	}
	arcWork = arcWatched[0];
	hw.player = player->data;
	soundLoad(samples);
	arcOutput.width = WIDTH, arcOutput.height = HEIGHT, arcOutput.aspect = 4.0 / 3.0;
	arcOutput.frameRate = (double) CLOCK / hw.machine->ticksFrame;
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

// --- Running ---

static void power(void) {
	memset(&board, 0, sizeof(board));
	clocksSet();
	arc68kPower(&board.cpu, &bus);
	decoSoundPower();
	if (hw.machine->kind == COPY) {
		for (unsigned i = 0; i < 2; i++) {
			msm5205Reset(&board.msm[i]);
			arcStreamSet(&voices[i], (double) CLOCK / VOICE_TICKS, arcOutput.soundRate, 8 * 0.20);
		}
		board.voiceAt = VOICE_TICKS / 2;
		decoSoundMap(0x8000, 0xBFFF, hw.player);
	}
	board.late = arcMameLike;  // (MAME starts with the blank, but asks at the start of the next one)
}

// From one blank's start to the next
static void frame(void) {
	uint32_t const whole = hw.machine->ticksFrame;
	bool const copy = hw.machine->kind == COPY;
	clocksSet();
	if (!board.late) {
		arc68kIrq(&board.cpu, IRQ);
	}
	board.late = 0;
	if (hw.machine->kind == GUARDED_LATER) {
		spritesDraw(board.buffered);
		memcpy(board.buffered, board.objects, sizeof(board.buffered));
	}
	for (unsigned i = 1; i <= LINES; i++) {
		uint64_t const to = (uint64_t) whole * i / LINES;
		arc68kRun(&board.cpu, &bus, arcCycles(&board.clock, to));
		if (copy) {
			voicesTo(to);
		}
		decoSoundTo(to);
	}
	show();
	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned const n = decoSoundFrame(whole, sums);
	if (copy) {
		arcStreamMix(&voices[0], sums, n);
		arcStreamMix(&voices[1], sums, n);
		board.voiceAt -= whole;
	}
	arcSoundFinish(sums, n);
	arc68kFrame(&board.cpu, arcClockFrame(&board.clock, whole));
}

static void mode(void) {
}

const struct ArcBoard gaidenBoard = { "Tecmo's boards of 1988 to 1991 with a 68000", load, unload, power, frame, mode };
