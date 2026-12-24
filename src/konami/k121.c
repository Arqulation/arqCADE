/* Copyright (c) Carlos A. Lozano, Phil Stroffolino, Manuel Abadia, Nicola Salmoria, Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/contra.cpp, combatsc.cpp, combatsc_v.cpp, flkatck.cpp, fastlane.cpp, labyrunr.cpp and hcastle.cpp (BSD-3-Clause). */

#include "k121.h"
#include "k007121.h"
#include "k007452.h"
#include "k051733.h"
#include "small.h"

#include <string.h>

// Everything on the picture's side comes from 24 MHz: a 6309 of 3 MHz, whose own instructions no program here uses, and dots of 6 MHz.
enum { MAIN_HERTZ = 3000000, SOUND_HERTZ = 3579545, SPEECH_HERTZ = 640000, COLOR_BANKS = 0x30, SET = 0x10 };
enum { MAIN, SOUND };                         // processors
enum { BANK, LATCH, SELECT, TILE_BANKS };     // small.registers
enum { WORK = 0x0000, COLORS = 0x2000, SOUND_RAM = 0x2800, RAM_ALL = 0x3000, SOUND_RAM_SIZE = 0x800 };  // small.ram
enum { WIDE = 280, NARROW = 256 };

static struct {
	struct K007121 chip[2];
	struct K007452 maths;
	struct K051733 collisions;
	uint8_t place[4], sign[4];  // combatsc's trackballs
} board;
static struct K007121Wiring wiring[2];

// --- What they share ---

static void lines(enum K007121Line which, bool on) {
	if (which == K007121_IRQ) {
		smallIrq(MAIN, on);
	} else if (which == K007121_FIRQ) {
		smallFirq(MAIN, on);
	}
}

static void linesNmi(enum K007121Line which, bool on) {
	if (which == K007121_NMI) {
		smallNmi(MAIN, on);
	} else {
		lines(which, on);
	}
}

static void reset(void) {
	for (unsigned i = 0; i < 2; i++) {
		k007121Reset(&board.chip[i], &wiring[i]);
	}
	memset(&board.maths, 0, sizeof(board.maths));
	k051733Power(&board.collisions);
	small.registers[TILE_BANKS] = 0xFF;
	memset(board.place, 0, sizeof(board.place));
	memset(board.sign, 0, sizeof(board.sign));
}

static void power(void) {
	memset(&board, 0, sizeof(board));
}

static void line(unsigned n) {
	k007121Beam(&board.chip[0], &wiring[0], n);
	k007121Beam(&board.chip[1], &wiring[1], n);
}

static bool chipLoad(unsigned n, const char* tag, void (*lines_)(enum K007121Line, bool),
		void (*cell)(const struct K007121* k, unsigned at, uint8_t colors, uint8_t number, struct K007121Cell* c)) {
	wiring[n].line = lines_, wiring[n].cell = cell;
	arcStatePart(&board, sizeof(board), NULL);
	return k007121Load(&wiring[n], tag);
}

static void unload(void) {
	k007121Free(&wiring[0]);
	k007121Free(&wiring[1]);
	memset(wiring, 0, sizeof(wiring));
}

static void colors5(const uint8_t* words, unsigned count, bool little, uint32_t* colors) {
	static uint8_t turned[2 * SMALL_COLORS];
	for (unsigned i = 0; i < 2 * count; i++) {
		turned[i] = words[little ? i ^ 1 : i];
	}
	konamiColors(turned, count, colors);
}

static struct KonamiClip sideClip(const struct KonamiPicture* p) {
	struct KonamiClip c = konamiClip(p);
	c.right = K007121_SIDE;
	return c;
}

static struct KonamiClip mainClip(const struct KonamiPicture* p) {
	struct KonamiClip c = konamiClip(p);
	c.left = K007121_SIDE;
	return c;
}

static unsigned colorBank(const struct K007121* k) {  // the first set of the tiles' that it chooses, 32 sets apart
	return (k->registers[6] & COLOR_BANKS) * 2u;
}

static bool programsMap(uint32_t rest, uint32_t soundSize) {  // where the part that is always there begins
	smallMap(MAIN, 0x8000, 0xFFFF, smallRom(MAIN, rest, 0x8000), NULL);
	if (soundSize) {
		smallMap(SOUND, 0x10000 - soundSize, 0xFFFF, smallRom(SOUND, 0, soundSize), NULL);
	}
	return smallRom(MAIN, rest, 0x8000) && (!soundSize || smallRom(SOUND, 0, soundSize));
}

static void watch(unsigned workAt) {
	arcWatched[0] = (struct ArcWork) { small.ram + WORK, 0x2000, workAt };
	arcWatched[1] = (struct ArcWork) { small.ram + COLORS, 0x800, 0 };
	for (unsigned i = 0; i < 2; i++) {
		arcWatched[2 + 2 * i] = (struct ArcWork) { board.chip[i].ram, K007121_LISTS, 0 };
		arcWatched[3 + 2 * i] = (struct ArcWork) { board.chip[i].ram + K007121_LISTS, K007121_RAM - K007121_LISTS, 0 };
		arcWatched[6 + i] = (struct ArcWork) { board.chip[i].registers, K007121_REGISTERS, 0 };
	}
}

// The latch's byte comes at the time of its writing.
static void latch(uint8_t data) {
	smallTo(SOUND);
	small.registers[LATCH] = data;
}

static uint8_t mathsRead(uint16_t at) {
	return k007452Read(&board.maths, at);
}

static void chipWrite(unsigned n, uint16_t at, uint8_t data) {
	k007121Write(&board.chip[n], &wiring[n], at, data);
	smallHw.turnX = smallHw.turnY = k007121Turned(&board.chip[0]);
}

static void loaded(void) {
	smallHw.turnX = smallHw.turnY = k007121Turned(&board.chip[0]);
}

// --- contra: two 007121s, a 6809 with a YM2151 ---

enum { CONTRA_P1, CONTRA_P2, CONTRA_SYSTEM, CONTRA_DSW1, CONTRA_DSW2, CONTRA_DSW3 };
enum { WINDOW_8 = 0x2000, WINDOW_16 = 0x4000, CONTRA_DOG = 1860000 };  // 310 ms, as measured

static void contraCell(const struct K007121* k, unsigned at, uint8_t colors, uint8_t number, struct K007121Cell* c) {
	c->tile = k007121Tile(k, colors, number, at >= K007121_TEXT);
	c->pens = wiring[k == &board.chip[1]].tilePens[colorBank(k) + SET + (colors & 7)];
}

static uint8_t contraRead(uint16_t at) {
	if (at >= 0x20 && at < 0xC0) {
		return at < 0x60 ? board.chip[0].scrolls[at - 0x20] : at >= 0x80 ? board.chip[1].scrolls[at - 0x80] : 0xFF;
	}
	if ((at & 0xFFF8) == 0x0008) {
		return mathsRead(at);
	}
	switch (at) {
	case 0x0010: return smallPort(CONTRA_SYSTEM);
	case 0x0011: return smallPort(CONTRA_P1);
	case 0x0012: return smallPort(CONTRA_P2);
	case 0x0014: return smallPort(CONTRA_DSW1);
	case 0x0015: return smallPort(CONTRA_DSW2);
	case 0x0016: return smallPort(CONTRA_DSW3);
	case 0x001E:
		smallWatchdog();
		return 0xFF;
	default: return 0xFF;
	}
}

static void contraMap(void) {
	smallMap(MAIN, 0x6000, 0x7FFF, smallRom(MAIN, small.registers[BANK] * (uint32_t) WINDOW_8, WINDOW_8), NULL);
}

static void contraWrite(uint16_t at, uint8_t data) {
	if (at < 0x08) {
		chipWrite(0, at, data);
	} else if (at < 0x10) {
		k007452Write(&board.maths, at, data);
	} else if (at >= 0x20 && at < 0x60) {
		board.chip[0].scrolls[at - 0x20] = data;
	} else if (at >= 0x60 && at < 0x68) {
		chipWrite(1, at, data);
	} else if (at >= 0x80 && at < 0xC0) {
		board.chip[1].scrolls[at - 0x80] = data;
	} else if (at == 0x001A) {
		smallTo(SOUND);
		smallIrq(SOUND, true);
	} else if (at == 0x001C) {
		latch(data);
	} else if (at == 0x001E) {
		smallWatchdog();
	} else if (at == 0x7000) {
		small.registers[BANK] = data & 15;
		contraMap();
	}
}

static uint8_t contraSoundRead(uint16_t at) {
	return at == 0x0000 ? small.registers[LATCH] : (at & 0xFFFE) == 0x2000 ? smallSoundRead(0, at) : 0xFF;
}

static void contraSoundWrite(uint16_t at, uint8_t data) {
	if ((at & 0xFFFE) == 0x2000) {
		smallSoundWrite(0, at, data);
	} else if (at == 0x4000) {
		smallIrq(SOUND, false);
	}
}

// Four PROMs: for the sprites and the tiles of the first chip, then of the second. A sprite's dot that is 0 behind one isn't drawn.
static void pensLoad(unsigned n, const uint8_t* sprites, const uint8_t* tiles) {
	for (unsigned set = 0; set < 8 * SET; set++) {
		unsigned const bank = set & 0x70;
		for (unsigned dot = 0; dot < 16; dot++) {
			unsigned const at = (set & 15) * 16 + dot, sprite = sprites[at], tile = tiles ? tiles[at] & 15 : dot;
			wiring[n].spritePens[set][dot] = sprite ? (uint16_t) (bank | (sprite & 15)) : ARC_CLEAR;
			wiring[n].tilePens[set][dot] = (uint16_t) (bank | tile);
		}
	}
}

static bool contraLoad(void) {
	const struct ArcMemory* const proms = arcMemory("proms");
	if (!proms || proms->size < 0x400 || !chipLoad(0, "k007121_1", lines, contraCell) || !chipLoad(1, "k007121_2", NULL, contraCell)) {
		return false;
	}
	pensLoad(0, proms->data, proms->data + 0x100);
	pensLoad(1, proms->data + 0x200, proms->data + 0x300);
	smallMap(MAIN, 0x0C00, 0x0CFF, small.ram + COLORS, small.ram + COLORS);
	smallMap(MAIN, 0x1000, 0x1FFF, small.ram + WORK, small.ram + WORK);
	smallMap(MAIN, 0x2000, 0x3FFF, board.chip[0].ram, board.chip[0].ram);
	smallMap(MAIN, 0x4000, 0x5FFF, board.chip[1].ram, board.chip[1].ram);
	smallMap(SOUND, 0x6000, 0x67FF, small.ram + SOUND_RAM, small.ram + SOUND_RAM);
	watch(0x1000);
	return programsMap(0x18000, 0x8000);
}

static void contraColors(uint32_t* colors) {
	colors5(small.ram + COLORS, 0x80, true, colors);
}

static struct K007121Map scrolled(const struct K007121* k, int left) {
	return (struct K007121Map) { .x = k->registers[0] - left, .y = k->registers[2], .front = true, .back = true };
}
static const struct K007121Map sideText = { .at = K007121_TEXT, .front = true, .back = true };

static void contraShow(struct KonamiPicture* p) {
	const struct K007121* const k = board.chip;
	struct KonamiClip const main = mainClip(p), side = sideClip(p);
	struct K007121Map front = scrolled(&k[0], K007121_SIDE), back = scrolled(&k[1], K007121_SIDE);
	back.opaque = true;
	konamiPictureFill(p, wiring[1].tilePens[colorBank(&k[1]) + SET][0]);
	k007121MapDraw(&k[1], &wiring[1], p, &main, &back);
	k007121MapDraw(&k[0], &wiring[0], p, &main, &front);
	for (unsigned n = 0; n < 2; n++) {
		k007121SpritesDraw(&k[n], &wiring[n], p, &main, &(struct K007121Sprites) { .right = K007121_SIDE, .colors = colorBank(&k[n]), .plain = true });
	}
	k007121MapDraw(&k[0], &wiring[0], p, &side, &sideText);
}

static const struct SmallChip contraChips[] = {
	{ .kind = SMALL_S_OPM, .hertz = SOUND_HERTZ, .sides = true, .gain = 0.60 }, { .kind = SMALL_S_END },
};

// --- combatsc: two 007121s, of which a bit chooses the one that is seen, a Z80 with a YM2203 and a µPD7759 ---

enum { COMBATSC_IN0, COMBATSC_IN1, COMBATSC_DSW1, COMBATSC_DSW2, COMBATSC_DSW3, COMBATSC_TRACKS };
enum { SELECT_CHIP = 0x40, SELECT_FRONT = 0x20, CHOPS = 0x40, CHOPPED = 8, ROW_OPAQUE = 8 };

static unsigned chosen(void) {
	return small.registers[SELECT] & SELECT_CHIP ? 1 : 0;
}

// The trackballs' counters: seven bits of how far an axis has gone, and in bit 7 which way it went last. The program makes sixteen directions out of a
// ball's two axes, and a ball that goes exactly along one of them would be on the edge between two: the axis that stands still gets the sign that makes
// it straight. The second player's ball sits a quarter turn further: its first counter goes up to the right, its second one downwards. (MAME hasn't got
// that; the program's table for it, behind the first player's, shows it.)
static uint8_t trackballRead(unsigned n) {
	uint8_t* const sign = board.sign;
	if (*smallHw.port[COMBATSC_IN1] != 0xFFFFFFFF) {  // (a board with levers)
		return n ? 0 : smallPort(COMBATSC_IN1);
	}
	for (unsigned i = 0; !n && i < 4; i += 2) {
		uint8_t now[2] = { smallPort(COMBATSC_TRACKS + i), smallPort(COMBATSC_TRACKS + i + 1) }, change[2];
		if (i && !arcMameLike) {
			uint8_t const up = now[0];
			now[0] = now[1], now[1] = (uint8_t) -up;
		}
		for (unsigned axis = 0; axis < 2; axis++) {
			change[axis] = (uint8_t) (now[axis] - board.place[i + axis]);
			sign[i + axis] = change[axis] & 0x80, board.place[i + axis] = now[axis];
		}
		if (!change[0] && change[1]) {
			sign[i] = sign[i + 1] ^ 0x80;
		} else if (change[0] && !change[1]) {
			sign[i + 1] = sign[i];
		}
	}
	return sign[n] | (board.place[n] & 0x7F);
}

static uint8_t combatscRead(uint16_t at) {
	uint16_t const low = at & 0xFE7F;
	if (low >= 0x20 && low < 0x60) {
		return board.chip[chosen()].scrolls[low - 0x20];
	}
	if ((at & 0xFFF8) == 0x0200) {
		return mathsRead(at);
	}
	switch (at) {
	case 0x0400: return smallPort(COMBATSC_IN0);
	case 0x0401: return smallPort(COMBATSC_DSW3);
	case 0x0402: return smallPort(COMBATSC_DSW1);
	case 0x0403: return smallPort(COMBATSC_DSW2);
	case 0x0404: case 0x0405: case 0x0406: case 0x0407: return trackballRead(at & 3);
	default: return low == 0x001F ? 0xFF : 0;  // (a register of the chip's that nobody knows, or nothing at all)
	}
}

static void combatscMap(void) {
	uint8_t const select = small.registers[SELECT];
	uint8_t* const ram = board.chip[chosen()].ram;
	unsigned const bank = select & 0x10 ? select >> 1 & 7 : 8 + (select & 1u);
	smallMap(MAIN, 0x2000, 0x3FFF, ram, ram);
	smallMap(MAIN, 0x4000, 0x7FFF, smallRom(MAIN, bank * WINDOW_16, WINDOW_16), NULL);
}

static void combatscWrite(uint16_t at, uint8_t data) {
	uint16_t const low = at & 0xFE7F;
	if (low < 0x08) {
		chipWrite(chosen(), low, data);
	} else if (low >= 0x20 && low < 0x60) {
		board.chip[chosen()].scrolls[low - 0x20] = data;
	} else if ((at & 0xFFF8) == 0x0200) {
		k007452Write(&board.maths, at, data);
	} else if (at == 0x040C) {
		small.registers[TILE_BANKS] = data;
	} else if (at == 0x0410) {
		small.registers[SELECT] = data;
		combatscMap();
	} else if (at == 0x0414) {
		latch(data);
	} else if (at == 0x0418) {
		smallTo(SOUND);
		smallIrqOnce(SOUND);
	} else if (at == 0x041C) {
		smallWatchdog();
	}
}

static uint8_t combatscSoundRead(uint16_t at) {
	switch (at) {
	case 0xB000: return !smallSoundRead(1, 0);  // its line /BUSY
	case 0xD000: return small.registers[LATCH];
	case 0xE000: case 0xE001: return smallSoundRead(0, at);
	default: return 0;
	}
}

static void combatscSoundWrite(uint16_t at, uint8_t data) {
	switch (at) {
	case 0x9000:
		smallSoundWrite(1, 1, !(data & 2));
		break;
	case 0xA000:
		smallSoundWrite(1, 0, data);
		break;
	case 0xC000:
		smallSoundWrite(1, 2, data & 1);
		break;
	case 0xE000: case 0xE001:
		smallSoundWrite(0, at, data);
		break;
	default: break;
	}
}

// The upper bits of a tile's number don't come from the chip: a register of the board's gives each chip its bank.
static void combatscCell(const struct K007121* k, unsigned at, uint8_t colors, uint8_t number, struct K007121Cell* c) {
	unsigned const chip = k == &board.chip[1], first = small.registers[TILE_BANKS] >> (chip ? 4 : 0) & 15;
	if (at >= K007121_TEXT) {
		c->tile = number, c->pens = wiring[0].tilePens[SET + (colors & 15)];
		return;
	}
	unsigned const bank = (first && (colors & 0xB0) ? (first - 1) * 4 : 0) + (colors >> 7) + (colors >> 3 & 6);
	c->tile = number | bank << 8;
	c->pens = wiring[chip].tilePens[(k->registers[6] & 0x10) * 2u + SET + (colors & 15)];
	c->front = colors & 0x40;
}

// The first chip has the lower sets of colors and the second the upper ones.
static void combatscPens(const uint8_t* proms) {
	for (unsigned n = 0; n < 2; n++) {
		for (unsigned set = 0; set < 4 * SET; set++) {
			unsigned const upper = (4 * n * SET) | (set & 0x30);
			for (unsigned dot = 0; dot < 16; dot++) {
				unsigned const at = (set & 15) * 16 + dot;
				// (MAME's choice: by what the wrong colors of some targets look like, the first chip's sprites use the PROM of its tiles.)
				unsigned const sprite = proms[(n ? 0x200 : 0x100) + at], tile = proms[(n ? 0x300 : 0x100) + at];
				wiring[n].spritePens[set][dot] = sprite ? (uint16_t) (upper | (sprite & 15)) : ARC_CLEAR;
				wiring[n].tilePens[set][dot] = (uint16_t) (upper | (tile & 15));
			}
		}
	}
}

static bool combatscLoad(void) {
	const struct ArcMemory* const proms = arcMemory("proms");
	if (!proms || proms->size < 0x400 || !chipLoad(0, "gfx1", lines, combatscCell) || !chipLoad(1, "gfx2", NULL, combatscCell)) {
		return false;
	}
	combatscPens(proms->data);
	smallMap(MAIN, 0x0600, 0x06FF, small.ram + COLORS, small.ram + COLORS);
	smallMap(MAIN, 0x0700, 0x07FF, small.ram + COLORS, small.ram + COLORS);
	smallMap(MAIN, 0x0800, 0x1FFF, small.ram + WORK, small.ram + WORK);
	smallMap(SOUND, 0x0000, 0x7FFF, smallRom(SOUND, 0, 0x8000), NULL);
	smallMap(SOUND, 0x8000, 0x87FF, small.ram + SOUND_RAM, small.ram + SOUND_RAM);
	watch(0x0800);
	return programsMap(0x28000, 0) && smallRom(SOUND, 0, 0x8000);
}

static struct K007121Map combatscScrolled(unsigned n) {
	const struct K007121* const k = &board.chip[n];
	bool const rows = k->registers[1] & 2;
	return (struct K007121Map) { .x = rows ? 0 : k->registers[0], .y = k->registers[2], .rows = rows, .front = true, .back = true, .mark = { n ? 4 : 1, n ? 8 : 2 } };
}

static void combatscShow(struct KonamiPicture* p) {
	const struct K007121* const k = board.chip;
	struct KonamiClip const all = konamiClip(p);
	unsigned const back = small.registers[SELECT] & SELECT_FRONT ? 0 : 1;  // the chip whose map is behind
	struct K007121Map maps[2] = { combatscScrolled(0), combatscScrolled(1) };
	maps[back].opaque = true;
	konamiPictureFill(p, 0);
	k007121MapDraw(&k[back], &wiring[back], p, &all, &maps[back]);
	if (back) {
		k007121MapDraw(&k[0], &wiring[0], p, &all, &maps[0]);
	}
	for (unsigned n = 2; n-- > 0;) {  // the second chip's sprites are in front
		// Those of either go beneath the tiles in front of its own map.
		k007121SpritesDraw(&k[n], &wiring[n], p, &all, &(struct K007121Sprites) { .colors = (k[n].registers[6] & 0x10) * 2u,
			.under = n ? KONAMI_UNDER_8 & ~KONAMI_UNDER_4 : KONAMI_UNDER_2 & ~KONAMI_UNDER_1 });
	}
	if (!back) {
		k007121MapDraw(&k[1], &wiring[1], p, &all, &maps[1]);
	}
	// The text, of which each row can be off
	struct K007121Map text = sideText;
	text.opaque = k[0].registers[1] & ROW_OPAQUE;
	for (int row = 0; row < 32; row++) {
		struct KonamiClip c = all;
		c.top = c.top > row * 8 ? c.top : row * 8, c.bottom = c.bottom < row * 8 + 8 ? c.bottom : row * 8 + 8;
		if ((k[0].scrolls[0x20 + row] & 1) && c.top < c.bottom) {
			k007121MapDraw(&k[0], &wiring[0], p, &c, &text);
		}
	}
	for (int y = p->from; y < p->to && (k[0].registers[3] & CHOPS); y++) {
		uint16_t* const dots = p->dots + y * p->width;
		for (int x = 0; x < CHOPPED; x++) {
			dots[x] = dots[p->width - 1 - x] = 0;
		}
	}
}

static const struct SmallChip combatscChips[] = {
	{ .kind = SMALL_S_OPN, .hertz = MAIN_HERTZ, .gain = 0.20, .music = 0.20 },
	{ .kind = SMALL_S_SPEECH, .hertz = SPEECH_HERTZ, .gain = 0.70, .rom = "upd" }, { .kind = SMALL_S_END },
};

// --- flkatck: one 007121, whose dots are colors without a PROM, a Z80 with a YM2151 and a 007232 ---

enum { FLKATCK_P1, FLKATCK_P2, FLKATCK_COIN, FLKATCK_DSW1, FLKATCK_DSW2, FLKATCK_DSW3 };
enum { FLKATCK_COLORS = 0x200 };

static uint8_t flkatckRead(uint16_t at) {
	if (at >= 0x20 && at < 0x60) {
		return board.chip[0].scrolls[at - 0x20];
	}
	switch (at) {
	case 0x0400: return smallPort(FLKATCK_P1);
	case 0x0401: return smallPort(FLKATCK_P2);
	case 0x0402: return smallPort(FLKATCK_DSW3);
	case 0x0403: return smallPort(FLKATCK_COIN);
	case 0x0406: return smallPort(FLKATCK_DSW2);
	case 0x0407: return smallPort(FLKATCK_DSW1);
	default: return 0;
	}
}

static void flkatckMap(void) {
	smallMap(MAIN, 0x4000, 0x5FFF, smallRom(MAIN, small.registers[BANK] * (uint32_t) WINDOW_8, WINDOW_8), NULL);
}

static void flkatckWrite(uint16_t at, uint8_t data) {
	if (at < 0x08) {
		chipWrite(0, at, data);
	} else if (at >= 0x20 && at < 0x60) {
		board.chip[0].scrolls[at - 0x20] = data;
	}
	switch (at & 0xFFFC) {
	case 0x0410:
		small.registers[BANK] = (data & 3) < 3 ? data & 3 : small.registers[BANK];  // (there is no fourth)
		flkatckMap();
		break;
	case 0x0414:
		latch(data);
		break;
	case 0x0418:
		smallTo(SOUND);
		smallIrqOnce(SOUND);
		break;
	case 0x041C:
		smallWatchdog();
		break;
	default: break;
	}
}

static uint8_t flkatckSoundRead(uint16_t at) {
	return (at & 0xFFF8) == 0x9000 ? mathsRead(at) : at == 0xA000 ? small.registers[LATCH] : at >= 0xB000 && at < 0xB00E ? smallSoundRead(1, at & 15)
		: (at & 0xFFFE) == 0xC000 ? smallSoundRead(0, at) : 0;
}

static void flkatckSoundWrite(uint16_t at, uint8_t data) {
	if ((at & 0xFFF8) == 0x9000) {
		k007452Write(&board.maths, at, data);
	} else if (at >= 0xB000 && at < 0xB00E) {
		smallSoundWrite(1, at & 15, data);
	} else if ((at & 0xFFFE) == 0xC000) {
		smallSoundWrite(0, at, data);
	}
}

static void flkatckReset(void) {
	reset();
	smallSoundBanks(1, 0, 1);
}

// A 007232's pins set how loud it is: four bits for each voice, which has an output of its own.
static void volumes(unsigned chip, uint8_t data) {
	smallSoundVolume(chip, 0, (uint8_t) ((data >> 4) * 0x11), 0);
	smallSoundVolume(chip, 1, 0, (uint8_t) ((data & 15) * 0x11));
}

static void volumesSecond(unsigned port, uint8_t data) {
	(void) port;
	volumes(1, data);
}

static void flkatckCell(const struct K007121* k, unsigned at, uint8_t colors, uint8_t number, struct K007121Cell* c) {
	c->pens = wiring[0].tilePens[SET + (colors & 15)];
	if (at >= K007121_TEXT) {
		c->tile = number;
		return;
	}
	// (Where nothing scrolls, the program prints with these colors, whatever the bank is: MAME's way to have the letters there)
	bool const text = colors == 0x0D && !k->registers[0] && !k->registers[2];
	c->tile = text ? number : k007121Tile(k, colors, number, false);
	c->flipY = colors & 0x20;
}

static void pensPlain(unsigned sets) {  // the color of a dot is its number behind the set's
	for (unsigned set = 0; set < sets; set++) {
		for (unsigned dot = 0; dot < 16; dot++) {
			wiring[0].tilePens[set][dot] = (uint16_t) (set * 16 + dot);
			wiring[0].spritePens[set][dot] = dot ? (uint16_t) (set * 16 + dot) : ARC_CLEAR;
		}
	}
}

static bool flkatckLoad(void) {
	if (!chipLoad(0, "gfx", lines, flkatckCell)) {
		return false;
	}
	pensPlain(2 * SET);
	smallMap(MAIN, 0x0800, 0x0BFF, small.ram + COLORS, small.ram + COLORS);
	smallMap(MAIN, 0x1000, 0x1FFF, board.chip[0].ram + K007121_LISTS, board.chip[0].ram + K007121_LISTS);
	smallMap(MAIN, 0x2000, 0x2FFF, board.chip[0].ram, board.chip[0].ram);
	smallMap(MAIN, 0x3000, 0x3FFF, small.ram + WORK, small.ram + WORK);
	smallMap(MAIN, 0x6000, 0xFFFF, smallRom(MAIN, 0x6000, 0xA000), NULL);
	smallMap(SOUND, 0x0000, 0x7FFF, smallRom(SOUND, 0, 0x8000), NULL);
	smallMap(SOUND, 0x8000, 0x87FF, small.ram + SOUND_RAM, small.ram + SOUND_RAM);
	watch(0x3000);
	return smallRom(MAIN, 0x6000, 0xA000) && smallRom(SOUND, 0, 0x8000);
}

static void flkatckColors(uint32_t* colors) {
	colors5(small.ram + COLORS, FLKATCK_COLORS, true, colors);
}

// One map with sprites over it, and the text at the side
static void sideShow(struct KonamiPicture* p, unsigned back) {
	const struct K007121* const k = board.chip;
	struct KonamiClip const main = mainClip(p), side = sideClip(p);
	struct K007121Map map = scrolled(k, K007121_SIDE);
	map.opaque = true;
	konamiPictureFill(p, back);
	k007121MapDraw(k, wiring, p, &main, &map);
	k007121SpritesDraw(k, wiring, p, &main, &(struct K007121Sprites) { .right = K007121_SIDE, .plain = true });
	k007121MapDraw(k, wiring, p, &side, &sideText);
}

static void flkatckShow(struct KonamiPicture* p) {
	sideShow(p, SET * 16);
}

static const struct SmallChip flkatckChips[] = {
	{ .kind = SMALL_S_OPM, .hertz = SOUND_HERTZ, .sides = true, .gain = 0.60 },
	{ .kind = SMALL_S_PCM, .hertz = SOUND_HERTZ, .gain = 0.30, .rom = "k007232", .out = volumesSecond }, { .kind = SMALL_S_END },
};

// --- fastlane: one 007121, and two 007232s that the 6309 works by itself ---

enum { FASTLANE_P1, FASTLANE_P2, FASTLANE_SYSTEM, FASTLANE_DSW1, FASTLANE_DSW2, FASTLANE_DSW3 };

static uint8_t fastlaneRead(uint16_t at) {
	if (at >= 0x20 && at < 0x60) {
		return board.chip[0].scrolls[at - 0x20];
	}
	if (at >= 0x0D00 && at < 0x0F00 && (at & 0xFF) < 14) {
		return smallSoundRead(at >> 9 & 1, (at & 15) ^ 1);
	}
	if (at >= 0x0F00 && at < 0x0F20) {
		return k051733Read(&board.collisions, at & 31);
	}
	switch (at) {
	case 0x0800: return smallPort(FASTLANE_DSW3);
	case 0x0801: return smallPort(FASTLANE_P2);
	case 0x0802: return smallPort(FASTLANE_P1);
	case 0x0803: return smallPort(FASTLANE_SYSTEM);
	case 0x0900: return smallPort(FASTLANE_DSW1);
	case 0x0901: return smallPort(FASTLANE_DSW2);
	default: return 0;
	}
}

static void fastlaneMap(void) {
	smallMap(MAIN, 0x4000, 0x7FFF, smallRom(MAIN, 0x8000 + (small.registers[BANK] >> 2 & 3) * WINDOW_16, WINDOW_16), NULL);
}

static void fastlaneWrite(uint16_t at, uint8_t data) {
	if (at < 0x08) {
		chipWrite(0, at, data);
	} else if (at >= 0x20 && at < 0x60) {
		board.chip[0].scrolls[at - 0x20] = data;
	} else if (at == 0x0B00) {
		smallWatchdog();
	} else if (at == 0x0C00) {
		small.registers[BANK] = data;
		smallSoundBanks(1, data >> 4 & 1, 2 + (data >> 4 & 1u));
		fastlaneMap();
	} else if (at >= 0x0D00 && at < 0x0F00 && (at & 0xFF) < 14) {
		smallSoundWrite(at >> 9 & 1, (at & 15) ^ 1, data);
	} else if (at >= 0x0F00 && at < 0x0F20) {
		k051733Write(&board.collisions, at & 31, data);
	}
}

static void volumesFirst(unsigned port, uint8_t data) {
	(void) port;
	volumes(0, data);
}

static void fastlaneCell(const struct K007121* k, unsigned at, uint8_t colors, uint8_t number, struct K007121Cell* c) {
	(void) at;
	c->tile = k007121Tile(k, colors, number, false);
	c->pens = wiring[0].tilePens[colors & 15];
}

static bool fastlaneLoad(void) {
	const struct ArcMemory* const prom = arcMemory("proms");
	if (!prom || prom->size < 0x100 || !chipLoad(0, "gfx", linesNmi, fastlaneCell)) {
		return false;
	}
	for (unsigned set = 0; set < SET; set++) {
		for (unsigned dot = 0; dot < 16; dot++) {
			unsigned const sprite = set * 16 + (prom->data[dot] & 15);
			wiring[0].tilePens[set][dot] = (uint16_t) (16 + (prom->data[set * 16 + dot] & 15));
			wiring[0].spritePens[set][dot] = sprite ? (uint16_t) sprite : ARC_CLEAR;
		}
	}
	smallMap(MAIN, 0x1000, 0x17FF, small.ram + COLORS, small.ram + COLORS);
	smallMap(MAIN, 0x1800, 0x1FFF, small.ram + WORK, small.ram + WORK);
	smallMap(MAIN, 0x2000, 0x3FFF, board.chip[0].ram, board.chip[0].ram);
	watch(0x1800);
	return programsMap(0, 0) && smallRom(MAIN, 0, 0x18000);
}

static void fastlaneColors(uint32_t* colors) {
	colors5(small.ram + COLORS, 0x400, false, colors);
}

static void fastlaneShow(struct KonamiPicture* p) {
	sideShow(p, wiring[0].tilePens[0][0]);
}

static const struct SmallChip fastlaneChips[] = {
	{ .kind = SMALL_S_PCM, .hertz = SOUND_HERTZ, .gain = 0.50, .rom = "k007232_1", .out = volumesFirst },
	{ .kind = SMALL_S_PCM, .hertz = SOUND_HERTZ, .gain = 0.50, .rom = "k007232_2", .out = volumesSecond }, { .kind = SMALL_S_END },
};

// --- labyrunr: one 007121 that changes between two layouts, and two YM2203s that the 6309 works by itself ---

enum { LABYRUNR_P1, LABYRUNR_P2, LABYRUNR_SYSTEM, LABYRUNR_DSW1, LABYRUNR_DSW2, LABYRUNR_DSW3 };

static uint8_t labyrunrRead(uint16_t at) {
	if (at >= 0x20 && at < 0x60) {
		return board.chip[0].scrolls[at - 0x20];
	}
	if (at >= 0x0D00 && at < 0x0D20) {
		return k051733Read(&board.collisions, at & 31);
	}
	switch (at) {
	case 0x0800: case 0x0801: return smallSoundRead(0, ~at & 1);
	case 0x0900: case 0x0901: return smallSoundRead(1, ~at & 1);
	case 0x0A00: return smallPort(LABYRUNR_P2);
	case 0x0A01: return smallPort(LABYRUNR_P1);
	case 0x0B00: return smallPort(LABYRUNR_SYSTEM);
	default: return 0;
	}
}

static void labyrunrMap(void) {
	smallMap(MAIN, 0x4000, 0x7FFF, smallRom(MAIN, small.registers[BANK] * (uint32_t) WINDOW_16, WINDOW_16), NULL);
}

static void labyrunrWrite(uint16_t at, uint8_t data) {
	if (at < 0x08) {
		chipWrite(0, at, data);
	} else if (at >= 0x20 && at < 0x60) {
		board.chip[0].scrolls[at - 0x20] = data;
	} else if (at >= 0x0D00 && at < 0x0D20) {
		k051733Write(&board.collisions, at & 31, data);
	} else if (at == 0x0800 || at == 0x0801) {
		smallSoundWrite(0, ~at & 1, data);
	} else if (at == 0x0900 || at == 0x0901) {
		smallSoundWrite(1, ~at & 1, data);
	} else if (at == 0x0C00) {
		small.registers[BANK] = data & 7;
		labyrunrMap();
	} else if (at == 0x0E00) {
		smallWatchdog();
	}
}

static uint8_t switchesFirst(unsigned port) {
	return smallPort(port ? LABYRUNR_DSW2 : LABYRUNR_DSW1);
}

static uint8_t switchesSecond(unsigned port) {
	return port ? smallPort(LABYRUNR_DSW3) : 0;
}

static void labyrunrCell(const struct K007121* k, unsigned at, uint8_t colors, uint8_t number, struct K007121Cell* c) {
	c->tile = k007121Tile(k, colors, number, false);
	c->pens = wiring[0].tilePens[colorBank(k) + SET + (colors & 7)];
	c->front = at < K007121_TEXT && (colors & 0x40);
}

static bool labyrunrLoad(void) {
	const struct ArcMemory* const prom = arcMemory("proms");
	if (!prom || prom->size < 0x100 || !chipLoad(0, "gfx", linesNmi, labyrunrCell)) {
		return false;
	}
	pensLoad(0, prom->data, NULL);
	uint8_t* const ram = board.chip[0].ram;
	smallMap(MAIN, 0x1000, 0x10FF, small.ram + COLORS, small.ram + COLORS);
	smallMap(MAIN, 0x1800, 0x1FFF, small.ram + WORK, small.ram + WORK);
	smallMap(MAIN, 0x2000, 0x2FFF, ram + K007121_LISTS, ram + K007121_LISTS);
	smallMap(MAIN, 0x3000, 0x3FFF, ram, ram);
	watch(0x1800);
	return programsMap(0x18000, 0);
}

static void labyrunrColors(uint32_t* colors) {
	colors5(small.ram + COLORS, 0x80, false, colors);
}

static struct KonamiClip between(struct KonamiClip c, int left, int right) {
	c.left = c.left > left ? c.left : left, c.right = c.right < right ? c.right : right;
	return c;
}

static void labyrunrShow(struct KonamiPicture* p) {
	const struct K007121* const k = board.chip;
	const uint8_t* const r = k->registers;
	bool const sided = k007121Sided(k);
	int const place = 16;                        // of the picture, where it hasn't the text at its side
	struct KonamiClip clips[2] = { mainClip(p), sideClip(p) }, sprites = clips[0];
	struct K007121Map map = scrolled(k, sided ? K007121_SIDE : place), text = sideText;
	map.columns = sided && (r[1] & 2), map.shift = 2;
	if (!sided) {
		// The two maps are one of 64 columns, of which 32 are seen, or 30.
		int const next = place + 256 - r[0], chopped = r[3] & CHOPS ? CHOPPED : 0;
		sprites = between(konamiClip(p), place + chopped, place + 256 - chopped);
		clips[r[1] & 1] = between(sprites, 0, next), clips[~r[1] & 1] = between(sprites, next - arcMameLike, WIDE);  // (there they share a column)
		text.x = map.x, text.y = map.y;
	}
	map.opaque = !(r[3] & 0x20);
	konamiPictureFill(p, wiring[0].tilePens[colorBank(k) + SET][0]);
	map.front = false;
	k007121MapDraw(k, wiring, p, &clips[0], &map);
	k007121SpritesDraw(k, wiring, p, &sprites, &(struct K007121Sprites) { .right = sided ? K007121_SIDE : place, .colors = colorBank(k) });
	map.front = true, map.back = false;
	k007121MapDraw(k, wiring, p, &clips[0], &map);
	k007121MapDraw(k, wiring, p, &clips[1], &text);
}

static const struct SmallChip labyrunrChips[] = {
	{ .kind = SMALL_S_OPN, .hertz = MAIN_HERTZ, .gain = 0.40, .music = 0.80, .in = switchesFirst },
	{ .kind = SMALL_S_OPN, .hertz = MAIN_HERTZ, .gain = 0.40, .music = 0.80, .in = switchesSecond }, { .kind = SMALL_S_END },
};

// --- hcastle: two 007121s whose two maps each are one of 64 columns, a 052001, and a Z80 with a YM3812, a 007232 and a 051649 ---

enum { HCASTLE_P1, HCASTLE_P2, HCASTLE_SYSTEM, HCASTLE_DSW1, HCASTLE_DSW2, HCASTLE_DSW3 };
enum { HCASTLE_BANKED = RAM_ALL, HCASTLE_RAM = RAM_ALL + 0x1000, BANKED_SIZE = 0x800 };
enum { SELECT_SPRITES = 1, SELECT_TILES = 2, SELECT_OVER = 4 };  // the upper halves of the first chip's ROM and of the second's, and the sprites over both maps

static uint8_t hcastleRead(uint16_t at) {
	uint16_t const low = at & 0xFDFF;
	if (low >= 0x20 && low < 0x60) {
		return board.chip[at >> 9 & 1].scrolls[low - 0x20];
	}
	switch (at) {
	case 0x0410: return smallPort(HCASTLE_SYSTEM);
	case 0x0411: return smallPort(HCASTLE_P1);
	case 0x0412: return smallPort(HCASTLE_P2);
	case 0x0413: return smallPort(HCASTLE_DSW3);
	case 0x0414: return smallPort(HCASTLE_DSW1);
	case 0x0415: return smallPort(HCASTLE_DSW2);
	case 0x0418: return small.registers[SELECT];
	default: return 0;
	}
}

static void hcastleMap(void) {
	uint8_t const bank = small.registers[BANK];
	uint8_t* const ram = small.ram + HCASTLE_BANKED + (bank >> 5 & 1) * BANKED_SIZE;
	smallMap(MAIN, 0x0800, 0x0FFF, ram, ram);
	smallMap(MAIN, 0x6000, 0x7FFF, smallRom(MAIN, 0x10000 + (bank & 15) * (uint32_t) WINDOW_8, WINDOW_8), NULL);
}

static void hcastleWrite(uint16_t at, uint8_t data) {
	uint16_t const low = at & 0xFDFF;
	if (low < 0x08) {
		chipWrite(at >> 9 & 1, low, data);
	} else if (low >= 0x20 && low < 0x60) {
		board.chip[at >> 9 & 1].scrolls[low - 0x20] = data;
	} else if (at == 0x0400) {
		small.registers[BANK] = data;
		hcastleMap();
	} else if (at == 0x0404) {
		latch(data);
	} else if (at == 0x0408) {
		smallTo(SOUND);
		smallIrqOnce(SOUND);
	} else if (at == 0x040C) {
		smallWatchdog();
	} else if (at == 0x0418) {
		small.registers[SELECT] = data;
	}
}

enum { HCASTLE_FM, HCASTLE_PCM, HCASTLE_WAVES };

static uint8_t hcastleSoundRead(uint16_t at) {
	return at >> 8 == 0x98 ? smallSoundRead(HCASTLE_WAVES, at & 0xFF) : (at & 0xFFFE) == 0xA000 ? smallSoundRead(HCASTLE_FM, at & 1)
		: at >= 0xB000 && at < 0xB00E ? smallSoundRead(HCASTLE_PCM, at & 15) : at == 0xD000 ? small.registers[LATCH] : 0;
}

static void hcastleSoundWrite(uint16_t at, uint8_t data) {
	if (at >> 8 == 0x98) {
		smallSoundWrite(HCASTLE_WAVES, at & 0xFF, data);
	} else if ((at & 0xFFFE) == 0xA000) {
		smallSoundWrite(HCASTLE_FM, at & 1, data);  // (its timers' line is the Z80's NMI, for which the program has nothing but the way back)
	} else if (at >= 0xB000 && at < 0xB00E) {
		smallSoundWrite(HCASTLE_PCM, at & 15, data);
	} else if (at == 0xC000) {
		smallSoundBanks(HCASTLE_PCM, data & 3, data >> 2 & 3);
	}
}

static void hcastleVolumes(unsigned port, uint8_t data) {
	enum { FIRST = 15, SECOND = 17 };             // (their resistors aren't the same: 0.44 and 0.50 in MAME)
	(void) port;
	smallSoundVolume(HCASTLE_PCM, 0, (uint8_t) ((data >> 4) * FIRST), 0);
	smallSoundVolume(HCASTLE_PCM, 1, 0, (uint8_t) ((data & 15) * SECOND));
}

static void hcastleCell(const struct K007121* k, unsigned at, uint8_t colors, uint8_t number, struct K007121Cell* c) {
	bool const second = k == &board.chip[1];
	(void) at;
	c->tile = k007121Tile(k, colors, number, true) | (k->registers[3] & 1u) << 13 | (second && (small.registers[SELECT] & SELECT_TILES) ? 0x4000 : 0);
	c->pens = wiring[second].tilePens[colorBank(k) + SET + (colors & 7)];
}

static bool hcastleLoad(void) {
	const struct ArcMemory* const proms = arcMemory("proms");
	if (!proms || proms->size < 0x400 || !chipLoad(0, "k007121_1", lines, hcastleCell) || !chipLoad(1, "k007121_2", NULL, hcastleCell)) {
		return false;
	}
	pensLoad(0, proms->data, proms->data + 0x100);
	pensLoad(1, proms->data + 0x200, proms->data + 0x300);
	smallMap(MAIN, 0x0600, 0x06FF, small.ram + COLORS, small.ram + COLORS);
	smallMap(MAIN, 0x1000, 0x1FFF, small.ram + WORK, small.ram + WORK);
	smallMap(MAIN, 0x2000, 0x3FFF, board.chip[0].ram, board.chip[0].ram);
	smallMap(MAIN, 0x4000, 0x5FFF, board.chip[1].ram, board.chip[1].ram);
	smallMap(SOUND, 0x0000, 0x7FFF, smallRom(SOUND, 0, 0x8000), NULL);
	smallMap(SOUND, 0x8000, 0x87FF, small.ram + SOUND_RAM, small.ram + SOUND_RAM);
	watch(0x1000);
	return programsMap(0x8000, 0) && smallRom(MAIN, 0, 0x30000) && smallRom(SOUND, 0, 0x8000);
}

static void hcastleMapDraw(unsigned n, struct KonamiPicture* p, bool opaque) {
	const struct K007121* const k = &board.chip[n];
	struct KonamiClip const all = konamiClip(p);
	int const next = 256 - k->registers[0];
	for (unsigned half = 0; half < 2; half++) {   // to the left and the right of where one ends and the other begins
		struct KonamiClip const c = half ? between(all, next, WIDE) : between(all, 0, next);
		struct K007121Map map = scrolled(k, 0);
		map.at = (k->registers[1] + half) & 1 ? K007121_TEXT : 0, map.opaque = opaque;
		k007121MapDraw(k, &wiring[n], p, &c, &map);
	}
}

static void hcastleShow(struct KonamiPicture* p) {
	struct KonamiClip const all = konamiClip(p);
	uint8_t const select = small.registers[SELECT];
	hcastleMapDraw(1, p, true);
	if (select & SELECT_OVER) {
		hcastleMapDraw(0, p, false);
	}
	for (unsigned n = 0; n < 2; n++) {
		k007121SpritesDraw(&board.chip[n], &wiring[n], p, &all, &(struct K007121Sprites) { .colors = colorBank(&board.chip[n]),
			.first = !n && (select & SELECT_SPRITES) ? 0x4000 : 0, .plain = true });
	}
	if (!(select & SELECT_OVER)) {
		hcastleMapDraw(0, p, false);
	}
}

static const struct SmallChip hcastleChips[] = {
	{ .kind = SMALL_S_OPL, .hertz = SOUND_HERTZ, .gain = 0.70 },
	{ .kind = SMALL_S_PCM, .hertz = SOUND_HERTZ, .gain = 0.50, .rom = "k007232", .out = hcastleVolumes },
	{ .kind = SMALL_S_SCC, .hertz = SOUND_HERTZ, .gain = 0.45 }, { .kind = SMALL_S_END },
};

// --- The machines ---

#define MACHINE .first = 16, .seen = 224, .unload = unload, .power = power, .line = line, .loaded = loaded

static const struct SmallMachine machines[] = {
	{ MACHINE, .name = "contra", .width = WIDE, .ram = RAM_ALL, .dog = CONTRA_DOG, .ramAt = 0x1000,
		.cpus = { { SMALL_6809, MAIN_HERTZ, "maincpu", contraRead, contraWrite, NULL, NULL, false },
			{ SMALL_6809, SOUND_HERTZ / 2, "audiocpu", contraSoundRead, contraSoundWrite, NULL, NULL, false } },
		.ports = { "P1", "P2", "SYSTEM", "DSW1", "DSW2", "DSW3" }, .chips = contraChips,
		.load = contraLoad, .reset = reset, .map = contraMap, .colors = contraColors, .show = contraShow },
	{ MACHINE, .name = "combatsc", .width = NARROW, .ram = RAM_ALL, .ramAt = 0x0800,
		.cpus = { { SMALL_6809, MAIN_HERTZ, "maincpu", combatscRead, combatscWrite, NULL, NULL, false },
			{ SMALL_Z80, MAIN_HERTZ / 2, "audiocpu", combatscSoundRead, combatscSoundWrite, NULL, NULL, false } },
		.ports = { "IN0", "IN1", "DSW1", "DSW2", "DSW3", "TRACK0_Y", "TRACK0_X", "TRACK1_Y", "TRACK1_X" }, .chips = combatscChips,
		.load = combatscLoad, .reset = reset, .map = combatscMap, .colors = contraColors, .show = combatscShow },
	{ MACHINE, .name = "flkatck", .width = WIDE, .ram = RAM_ALL, .ramAt = 0x3000,
		.cpus = { { SMALL_6809, MAIN_HERTZ, "maincpu", flkatckRead, flkatckWrite, NULL, NULL, false },
			{ SMALL_Z80, SOUND_HERTZ, "audiocpu", flkatckSoundRead, flkatckSoundWrite, NULL, NULL, false } },
		.ports = { "P1", "P2", "COIN", "DSW1", "DSW2", "DSW3" }, .chips = flkatckChips,
		.load = flkatckLoad, .reset = flkatckReset, .map = flkatckMap, .colors = flkatckColors, .show = flkatckShow },
	{ MACHINE, .name = "fastlane", .width = WIDE, .ram = RAM_ALL, .ramAt = 0x1800,
		.cpus = { { SMALL_6809, MAIN_HERTZ, "maincpu", fastlaneRead, fastlaneWrite, NULL, NULL, false } },
		.ports = { "P1", "P2", "SYSTEM", "DSW1", "DSW2", "DSW3" }, .chips = fastlaneChips,
		.load = fastlaneLoad, .reset = reset, .map = fastlaneMap, .colors = fastlaneColors, .show = fastlaneShow },
	{ MACHINE, .name = "labyrunr", .width = WIDE, .ram = RAM_ALL, .ramAt = 0x1800,
		.cpus = { { SMALL_6809, MAIN_HERTZ, "maincpu", labyrunrRead, labyrunrWrite, NULL, NULL, false } },
		.ports = { "P1", "P2", "SYSTEM", "DSW1", "DSW2", "DSW3" }, .chips = labyrunrChips,
		.load = labyrunrLoad, .reset = reset, .map = labyrunrMap, .colors = labyrunrColors, .show = labyrunrShow },
	{ MACHINE, .name = "hcastle", .width = NARROW, .ram = HCASTLE_RAM, .dogWaits = true, .ramAt = 0x1000,
		.cpus = { { SMALL_052001, MAIN_HERTZ, "maincpu", hcastleRead, hcastleWrite, NULL, NULL, false },
			{ SMALL_Z80, SOUND_HERTZ, "audiocpu", hcastleSoundRead, hcastleSoundWrite, NULL, NULL, false } },
		.ports = { "P1", "P2", "SYSTEM", "DSW1", "DSW2", "DSW3" }, .chips = hcastleChips,
		.load = hcastleLoad, .reset = reset, .map = hcastleMap, .colors = labyrunrColors, .show = hcastleShow },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard k121Board = { "Konami 007121", load, smallUnload, smallPower, smallFrame, smallMode };
