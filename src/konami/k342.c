/* Copyright (c) Manuel Abadia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/battlnts.cpp, bladestl.cpp and rockrage.cpp (BSD-3-Clause). */

#include "k342.h"
#include "k007342.h"
#include "k051733.h"
#include "small.h"

#include <string.h>

enum { MAIN_HERTZ = 3000000, SOUND_HERTZ = 3579545, SPEECH_HERTZ = 640000, BLANK = 240 };
enum { MAIN, SOUND };                                 // processors
enum { BANK, LATCH, SPRITES };                        // small.registers
enum { WORK = 0x0000, COLORS = 0x2000, SOUND_RAM = 0x2800, RAM_ALL = 0x3000, WORK_SIZE = 0x2000, SOUND_RAM_SIZE = 0x800 };  // small.ram
enum { TILE_SETS = 32, SPRITE_SETS = 16, SPRITE_COLORS = 0x20 };

static struct {
	struct K007342 chip;
	struct K051733 collisions;
	uint8_t place[4];                                 // where the trackballs were when they were last read
	uint8_t spare[4];
} board;
static struct {
	struct K007342Wiring wiring;
	uint16_t tilePens[TILE_SETS][16], spritePens[SPRITE_SETS][16];
} hw;

// --- What they share ---

static void power(void) {
	memset(&board, 0, sizeof(board));
}

static void turned(void) {
	smallHw.turnX = smallHw.turnY = k007342Turned(&board.chip);
}

static void reset(void) {
	memset(board.chip.registers, 0, sizeof(board.chip.registers));
	memset(board.place, 0, sizeof(board.place));
	k051733Power(&board.collisions);
	turned();
}

static void unload(void) {
	k007342Free(&hw.wiring);
	memset(&hw, 0, sizeof(hw));
}

static uint8_t pictureRead(uint16_t at) {  // what the picture's chips have in the first processor's memory
	return at < 0x2200 ? 0 : at < 0x2400 ? board.chip.scrolls[at - 0x2200] : 0;
}

static bool pictureWrite(uint16_t at, uint8_t data) {
	if (at >= 0x2200 && at < 0x2400) {
		board.chip.scrolls[at - 0x2200] = data;
	} else if (at >= 0x2600 && at < 0x2608) {
		board.chip.registers[at & 7] = data;
		turned();
	} else {
		return false;
	}
	return true;
}

static bool commonLoad(void (*tile)(const struct K007342*, unsigned, uint8_t, uint8_t, struct K007342Cell*),
		void (*sprite)(uint8_t, uint8_t, struct K007342Cell*)) {
	struct K007342* const k = &board.chip;
	hw.wiring.tile = tile, hw.wiring.sprite = sprite;
	arcStatePart(&board, sizeof(board), NULL);
	smallMap(MAIN, 0x0000, 0x1FFF, k->ram, k->ram);
	smallMap(MAIN, 0x2000, 0x21FF, k->sprites, k->sprites);
	smallMap(MAIN, 0x2400, 0x24FF, small.ram + COLORS, small.ram + COLORS);
	smallMap(MAIN, 0x8000, 0xFFFF, smallRom(MAIN, 0x8000, 0x8000), NULL);
	arcWatched[0] = (struct ArcWork) { small.ram + WORK, WORK_SIZE, 0x4000 };
	arcWatched[1] = (struct ArcWork) { small.ram + COLORS, 0x100, 0x2400 };
	arcWatched[2] = (struct ArcWork) { k->ram, K007342_RAM, 0x0000 };
	arcWatched[3] = (struct ArcWork) { k->sprites, K007420_RAM, 0x2000 };
	arcWatched[4] = (struct ArcWork) { k->scrolls, K007342_SCROLLS, 0x2200 };
	arcWatched[5] = (struct ArcWork) { k->registers, K007342_REGISTERS, 0x2600 };
	return smallRom(MAIN, 0x8000, 0x8000) && k007342Load(&hw.wiring, "tiles", "sprites");
}

static void colorsBig(uint32_t* colors) {
	konamiColors(small.ram + COLORS, 0x80, colors);
}

static void colorsLittle(uint32_t* colors) {
	uint8_t turnedWords[0x80];
	for (unsigned i = 0; i < sizeof(turnedWords); i++) {
		turnedWords[i] = small.ram[COLORS + (i ^ 1)];
	}
	konamiColors(turnedWords, sizeof(turnedWords) / 2, colors);
}

static uint32_t tileNumber(uint8_t colors, uint8_t number) {
	return number | (colors & 0x0Fu) << 9 | (colors & 0x40u) << 2;
}

// A sprite's blocks are numbered by eights of dots, and two bits of its colors' byte say with which of four it begins.
static uint32_t spriteNumber(uint8_t colors, uint32_t number) {
	return number << 2 | (colors >> 4 & 3);
}

// --- battlnts: the 6309's memory is what the second map would have, and two YM3812s ---

enum { BATTLNTS_P1, BATTLNTS_P2, BATTLNTS_DSW1, BATTLNTS_DSW2, BATTLNTS_DSW3 };
enum { BATTLNTS_SPRITES = 0x40, WINDOW_16 = 0x4000, WINDOW_8 = 0x2000, WINDOWS = 0x10000 };

static uint8_t battlntsRead(uint16_t at) {
	switch (at) {
	case 0x2E00: return smallPort(BATTLNTS_DSW1);
	case 0x2E01: return smallPort(BATTLNTS_P2);
	case 0x2E02: return smallPort(BATTLNTS_P1);
	case 0x2E03: return smallPort(BATTLNTS_DSW3);
	case 0x2E04: return smallPort(BATTLNTS_DSW2);
	default: return pictureRead(at);
	}
}

static void battlntsMap(void) {
	smallMap(MAIN, 0x4000, 0x7FFF, smallRom(MAIN, WINDOWS + small.registers[BANK] * (uint32_t) WINDOW_16, WINDOW_16), NULL);
}

static void battlntsWrite(uint16_t at, uint8_t data) {
	if (pictureWrite(at, data)) {
		return;
	}
	switch (at) {
	case 0x2E08:
		small.registers[BANK] = data >> 6;
		battlntsMap();
		break;
	case 0x2E0C:
		small.registers[SPRITES] = data & 1;
		break;
	case 0x2E10:
		smallWatchdog();
		break;
	case 0x2E14:
		smallTo(SOUND);
		small.registers[LATCH] = data;
		break;
	case 0x2E18:
		smallTo(SOUND);
		smallIrqOnce(SOUND);
		break;
	default: break;
	}
}

static uint8_t battlntsSoundRead(uint16_t at) {
	switch (at) {
	case 0xA000: case 0xA001: return smallSoundRead(0, at & 1);
	case 0xC000: case 0xC001: return smallSoundRead(1, at & 1);
	case 0xE000: return small.registers[LATCH];
	default: return 0;
	}
}

static void battlntsSoundWrite(uint16_t at, uint8_t data) {
	if ((at & 0xFFFE) == 0xA000 || (at & 0xFFFE) == 0xC000) {
		smallSoundWrite(at >> 14 & 1, at & 1, data);
	}
}

static void battlntsTile(const struct K007342* k, unsigned map, uint8_t colors, uint8_t number, struct K007342Cell* c) {
	(void) k, (void) map;
	*c = (struct K007342Cell) { tileNumber(colors, number), hw.tilePens[0] };
}

static void battlntsSprite(uint8_t colors, uint8_t number, struct K007342Cell* c) {
	*c = (struct K007342Cell) { spriteNumber(colors, number | (colors & 0xC0u) << 2 | small.registers[SPRITES] * 0x400u), hw.spritePens[0] };
}

static bool battlntsLoad(void) {
	for (unsigned dot = 0; dot < 16; dot++) {
		hw.tilePens[0][dot] = (uint16_t) dot, hw.spritePens[0][dot] = (uint16_t) (BATTLNTS_SPRITES + dot);
	}
	smallMap(SOUND, 0x0000, 0x7FFF, smallRom(SOUND, 0, 0x8000), NULL);
	smallMap(SOUND, 0x8000, 0x87FF, small.ram + SOUND_RAM, small.ram + SOUND_RAM);
	bool const good = commonLoad(battlntsTile, battlntsSprite) && smallRom(MAIN, WINDOWS, 0x10000) && smallRom(SOUND, 0, 0x8000);
	arcWork = (struct ArcWork) { board.chip.ram, K007342_RAM, 0x0000 };
	return good;
}

static void battlntsLine(unsigned n) {
	if (n == BLANK && k007342Asks(&board.chip)) {
		smallIrqOnce(MAIN);
	}
}

static void battlntsShow(struct KonamiPicture* p) {
	const struct K007342Wiring* const w = &hw.wiring;
	konamiPictureFill(p, 0);
	k007342MapDraw(&board.chip, w, p, 0, K007342_BACK, true);
	k007420Draw(&board.chip, w, p);
	k007342MapDraw(&board.chip, w, p, 0, K007342_FRONT, true);
}

static const struct SmallChip battlntsChips[] = {
	{ .kind = SMALL_S_OPL, .hertz = MAIN_HERTZ, .gain = 1.0 }, { .kind = SMALL_S_OPL, .hertz = MAIN_HERTZ, .gain = 1.0 }, { .kind = SMALL_S_END },
};

// --- bladestl: trackballs on some sets, a 051733, and a 6809 with a YM2203, whose ports work the filters behind its PSG and a µPD7759 ---

enum { BLADESTL_P1, BLADESTL_P2, BLADESTL_COINS, BLADESTL_DSW1, BLADESTL_DSW2, BLADESTL_BALLS };
enum { BLADESTL_OPN, BLADESTL_SPEECH };

static uint8_t trackballRead(unsigned n) {
	uint8_t const now = smallPort(BLADESTL_BALLS + n), way = (uint8_t) (now - board.place[n]);
	board.place[n] = now;
	return (way & 0x80) | now >> 1;
}

static uint8_t bladestlRead(uint16_t at) {
	if (at >= 0x2F80 && at < 0x2FA0) {
		return k051733Read(&board.collisions, at & 31);
	}
	switch (at) {
	case 0x2E00: return smallPort(BLADESTL_COINS);
	case 0x2E01: return smallPort(BLADESTL_P1);
	case 0x2E02: return smallPort(BLADESTL_P2);
	case 0x2E03: return smallPort(BLADESTL_DSW2);
	case 0x2E40: return smallPort(BLADESTL_DSW1);
	case 0x2F00: case 0x2F01: case 0x2F02: case 0x2F03: return trackballRead(at & 3);
	default: return pictureRead(at);
	}
}

static void bladestlMap(void) {
	smallMap(MAIN, 0x6000, 0x7FFF, smallRom(MAIN, small.registers[BANK] * (uint32_t) WINDOW_8, WINDOW_8), NULL);
}

static void latchAsks(uint8_t data) {  // the sound's processor is interrupted until it has read it, or says so
	smallTo(SOUND);
	small.registers[LATCH] = data;
	smallIrq(SOUND, true);
}

static void bladestlWrite(uint16_t at, uint8_t data) {
	if (pictureWrite(at, data)) {
		return;
	}
	if (at >= 0x2F80 && at < 0x2FA0) {
		k051733Write(&board.collisions, at & 31, data);
	} else if (at == 0x2E80) {
		latchAsks(data);
	} else if (at == 0x2EC0) {
		smallWatchdog();
	} else if (at == 0x2F40) {
		small.registers[BANK] = data >> 5 & 3, small.registers[SPRITES] = data >> 7;
		bladestlMap();
	}
}

static uint8_t bladestlSoundRead(uint16_t at) {
	switch (at) {
	case 0x1000: case 0x1001: return smallSoundRead(BLADESTL_OPN, at & 1);
	case 0x4000: return !smallSoundRead(BLADESTL_SPEECH, 0);  // its line /BUSY
	case 0x6000: return small.registers[LATCH];
	default: return 0;
	}
}

static void bladestlSoundWrite(uint16_t at, uint8_t data) {
	switch (at) {
	case 0x1000: case 0x1001:
		smallSoundWrite(BLADESTL_OPN, at & 1, data);
		break;
	case 0x3000:
		smallSoundWrite(BLADESTL_SPEECH, 2, data & 1);
		smallSoundWrite(BLADESTL_SPEECH, 1, data >> 1 & 1);
		break;
	case 0x5000:
		smallIrq(SOUND, false);
		break;
	default: break;
	}
}

static void bladestlPorts(unsigned port, uint8_t data) {
	if (!port) {
		smallSoundWrite(BLADESTL_SPEECH, 0, data);
		return;
	}
	smallSoundWrite(BLADESTL_SPEECH, 3, data >> 3 & 7);
	for (unsigned i = 0; i < 3; i++) {
		// (MAME gives the third filter the first one's bit too, after its own, and the first none.)
		smallSoundFilter(BLADESTL_OPN, i, arcMameLike ? i == 1 ? data >> 1 & 1 : i == 2 ? data & 1 : 0 : data >> i & 1);
	}
}

static void bladestlTile(const struct K007342* k, unsigned map, uint8_t colors, uint8_t number, struct K007342Cell* c) {
	(void) k;
	*c = (struct K007342Cell) { number | (colors & 0x0Fu) << 8 | (colors & 0x40u) << 6, hw.tilePens[map] };
}

static void bladestlSprite(uint8_t colors, uint8_t number, struct K007342Cell* c) {
	*c = (struct K007342Cell) { spriteNumber(colors, number | (colors & 0xC0u) << 2 | small.registers[SPRITES] * 0x400u), hw.spritePens[colors & 15] };
}

static bool promsPens(unsigned at) {  // a PROM gives the sprites' dots their colors
	const struct ArcMemory* const prom = arcMemory("proms");
	for (unsigned i = 0; prom && i < SPRITE_SETS * 16; i++) {
		hw.spritePens[i / 16][i % 16] = (uint16_t) (SPRITE_COLORS | (prom->data[(at + i) % prom->size] & 15));
	}
	return prom && prom->size >= at + SPRITE_SETS * 16;
}

static bool bladestlLoad(void) {
	for (unsigned i = 0; i < 2 * 16; i++) {
		hw.tilePens[i / 16][i % 16] = (uint16_t) i;
	}
	smallMap(MAIN, 0x4000, 0x5FFF, small.ram + WORK, small.ram + WORK);
	smallMap(SOUND, 0x0000, 0x07FF, small.ram + SOUND_RAM, small.ram + SOUND_RAM);
	smallMap(SOUND, 0x8000, 0xFFFF, smallRom(SOUND, 0x8000, 0x8000), NULL);
	return commonLoad(bladestlTile, bladestlSprite) && promsPens(0) && smallRom(SOUND, 0x8000, 0x8000);
}

static void bladestlLine(unsigned n) {
	if (n == BLANK && k007342Asks(&board.chip)) {
		smallFirqOnce(MAIN);
	}
	if (n == BLANK && k051733Pulse(&board.collisions)) {
		smallNmi(MAIN, true);
		smallNmi(MAIN, false);
	}
}

static void bladestlShow(struct KonamiPicture* p) {
	const struct K007342Wiring* const w = &hw.wiring;
	konamiPictureFill(p, 0);
	k007342MapDraw(&board.chip, w, p, 1, K007342_BACK, true);
	k007420Draw(&board.chip, w, p);
	k007342MapDraw(&board.chip, w, p, 1, K007342_FRONT, true);
	k007342MapDraw(&board.chip, w, p, 0, K007342_ALL, false);
}

static const struct SmallChip bladestlChips[] = {
	{ .kind = SMALL_S_OPN, .hertz = MAIN_HERTZ, .gain = 0.45, .music = 0.45, .out = bladestlPorts, .ohms = 1000.0 * 3200 / 4200, .farads = { 150e-9 } },
	{ .kind = SMALL_S_SPEECH, .hertz = SPEECH_HERTZ, .gain = 0.60, .rom = "upd" }, { .kind = SMALL_S_END },
};

// --- rockrage: a 6809 with a YM2151 and a VLM5030, and PROMs for all colors ---

enum { ROCKRAGE_P1, ROCKRAGE_P2, ROCKRAGE_SYSTEM, ROCKRAGE_DSW1, ROCKRAGE_DSW2 };
enum { ROCKRAGE_OPM, ROCKRAGE_VLM };

static uint8_t rockrageRead(uint16_t at) {
	switch (at) {
	case 0x2E00: return smallPort(ROCKRAGE_SYSTEM);
	case 0x2E01: return smallPort(ROCKRAGE_P1);
	case 0x2E02: return smallPort(ROCKRAGE_P2);
	case 0x2E03: return smallPort(ROCKRAGE_DSW2);
	case 0x2E40: return smallPort(ROCKRAGE_DSW1);
	default: return pictureRead(at);
	}
}

static void rockrageMap(void) {
	smallMap(MAIN, 0x6000, 0x7FFF, smallRom(MAIN, WINDOWS + small.registers[BANK] * (uint32_t) WINDOW_8, WINDOW_8), NULL);
}

static void rockrageWrite(uint16_t at, uint8_t data) {
	if (pictureWrite(at, data)) {
		return;
	}
	switch (at) {
	case 0x2E80:
		latchAsks(data);
		break;
	case 0x2EC0:
		smallWatchdog();
		break;
	case 0x2F00:
		small.registers[SPRITES] = data;
		break;
	case 0x2F40:
		small.registers[BANK] = data >> 4 & 7;
		rockrageMap();
		break;
	default: break;
	}
}

static uint8_t rockrageSoundRead(uint16_t at) {
	switch (at) {
	case 0x3000: return smallSoundRead(ROCKRAGE_VLM, 0);
	case 0x5000:
		smallIrq(SOUND, false);
		return small.registers[LATCH];
	case 0x6000: case 0x6001: return smallSoundRead(ROCKRAGE_OPM, at & 1);
	default: return 0;
	}
}

static void rockrageSoundWrite(uint16_t at, uint8_t data) {
	switch (at) {
	case 0x2000:
		smallSoundWrite(ROCKRAGE_VLM, 0, data);
		break;
	case 0x4000:
		smallSoundWrite(ROCKRAGE_VLM, 2, data >> 1 & 1);
		smallSoundWrite(ROCKRAGE_VLM, 1, data & 1);
		break;
	case 0x6000: case 0x6001:
		smallSoundWrite(ROCKRAGE_OPM, at & 1, data);
		break;
	default: break;
	}
}

static void rockrageTile(const struct K007342* k, unsigned map, uint8_t colors, uint8_t number, struct K007342Cell* c) {
	unsigned const bank = small.registers[SPRITES];
	uint32_t const own = map ? 0 : (k->registers[1] & 3u) << 10 | (bank & 8u) << 9;
	*c = (struct K007342Cell) { number | (colors & 0x40u) << 2 | (bank & 4u) << 7 | own, hw.tilePens[map * 16 + (colors & 15)] };
}

static void rockrageSprite(uint8_t colors, uint8_t number, struct K007342Cell* c) {
	uint32_t const bank = ((colors & 0x80u) << 1) * ((small.registers[SPRITES] & 3u) << 1);
	*c = (struct K007342Cell) { spriteNumber(colors, number | (colors & 0x40u) << 2 | bank), hw.spritePens[colors & 15] };
}

static bool rockrageLoad(void) {
	const struct ArcMemory* const prom = arcMemory("proms");
	if (!prom || prom->size < 0x300) {
		return false;
	}
	for (unsigned i = 0; i < TILE_SETS * 16; i++) {
		hw.tilePens[i / 16][i % 16] = (uint16_t) (i / 256 * 16 + (prom->data[i] & 15));
	}
	smallMap(MAIN, 0x4000, 0x5FFF, small.ram + WORK, small.ram + WORK);
	smallMap(SOUND, 0x7000, 0x77FF, small.ram + SOUND_RAM, small.ram + SOUND_RAM);
	smallMap(SOUND, 0x8000, 0xFFFF, smallRom(SOUND, 0x8000, 0x8000), NULL);
	return commonLoad(rockrageTile, rockrageSprite) && promsPens(0x200) && smallRom(MAIN, WINDOWS, 0x10000) && smallRom(SOUND, 0x8000, 0x8000);
}

static void rockrageShow(struct KonamiPicture* p) {
	const struct K007342Wiring* const w = &hw.wiring;
	konamiPictureFill(p, hw.tilePens[0][0]);
	k007342MapDraw(&board.chip, w, p, 0, K007342_BACK, true);
	k007342MapDraw(&board.chip, w, p, 1, K007342_BACK, false);
	k007420Draw(&board.chip, w, p);
	k007342MapDraw(&board.chip, w, p, 0, K007342_FRONT, false);
	k007342MapDraw(&board.chip, w, p, 1, K007342_FRONT, false);
}

static const struct SmallChip rockrageChips[] = {
	{ .kind = SMALL_S_OPM, .hertz = SOUND_HERTZ, .sides = true, .gain = 0.30 },
	{ .kind = SMALL_S_VLM, .hertz = SOUND_HERTZ, .gain = 0.60, .rom = "vlm" }, { .kind = SMALL_S_END },
};

// --- The machines ---

#define MACHINE .width = 256, .first = 16, .seen = 224, .ram = RAM_ALL, .ramAt = 0x4000, .unload = unload, .power = power, .reset = reset, .loaded = turned

static const struct SmallMachine machines[] = {
	{ MACHINE, .name = "battlnts",
		.cpus = { { SMALL_6809, MAIN_HERTZ, "maincpu", battlntsRead, battlntsWrite, NULL, NULL, false },
			{ SMALL_Z80, 4000000, "audiocpu", battlntsSoundRead, battlntsSoundWrite, NULL, NULL, false } },
		.ports = { "P1", "P2", "DSW1", "DSW2", "DSW3" }, .chips = battlntsChips,
		.load = battlntsLoad, .map = battlntsMap, .line = battlntsLine, .colors = colorsBig, .show = battlntsShow },
	{ MACHINE, .name = "bladestl", .turns = 2,
		.cpus = { { SMALL_6809, MAIN_HERTZ, "maincpu", bladestlRead, bladestlWrite, NULL, NULL, false },
			{ SMALL_6809, MAIN_HERTZ / 2, "audiocpu", bladestlSoundRead, bladestlSoundWrite, NULL, NULL, false } },
		.ports = { "P1", "P2", "COINSW", "DSW1", "DSW2", "TRACKBALL.0", "TRACKBALL.1", "TRACKBALL.2", "TRACKBALL.3" }, .chips = bladestlChips,
		.load = bladestlLoad, .map = bladestlMap, .line = bladestlLine, .colors = colorsBig, .show = bladestlShow },
	{ MACHINE, .name = "rockrage",
		.cpus = { { SMALL_6809, MAIN_HERTZ, "maincpu", rockrageRead, rockrageWrite, NULL, NULL, false },
			{ SMALL_6809, MAIN_HERTZ / 2, "audiocpu", rockrageSoundRead, rockrageSoundWrite, NULL, NULL, false } },
		.ports = { "P1", "P2", "SYSTEM", "DSW1", "DSW2" }, .chips = rockrageChips,
		.load = rockrageLoad, .map = rockrageMap, .line = battlntsLine, .colors = colorsLittle, .show = rockrageShow },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard k342Board = { "Konami 007342", load, smallUnload, smallPower, smallFrame, smallMode };
