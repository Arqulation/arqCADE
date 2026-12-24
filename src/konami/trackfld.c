/* Copyright (c) Chris Hardy, Zsolt Vasvari
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/trackfld.cpp, trackfld_a.cpp, hyprolyb.cpp, hyperspt.cpp and sbasketb.cpp (BSD-3-Clause). */

#include "trackfld.h"
#include "layers.h"
#include "small.h"

#include <string.h>

// 18.432 MHz for the picture and the first processor, dots of 6.144 MHz, and 14.31818 MHz for the sound. small.ram has the memories where the
// program has them.
enum { MAIN_HERTZ = 1536000, SOUND_HERTZ = 3579545, SN_HERTZ = 1789772, VLM_HERTZ = 3579545 };
enum { DAC_HERTZ = 3200000 };                         // (how finely its changes are taken)
enum { FIRST = 16, BLANK = 240, ROWS = 32, PROMS = 0x220 };
enum { MAIN, SOUND, SPEECH };                         // processors
enum { SYSTEM, INPUTS_1, INPUTS_2, DSW1, DSW2, DSW3 };  // ports
enum { SN, DAC, TALKS };                              // chips
enum { LATCH, SN_LATCH, SPEECH_LATCH, SPEECH_WAITS, SPEECH_BUSY, BANK, SCROLL };  // small.registers
enum { TURNS, ASKS_SOUND, ASKS_NMI, COUNTS_1, COUNTS_2, ASKS = 7 };  // the switches
enum { RAM = 0x0000, SOUND_RAM = 0x4000, RAM_ALL = 0x5000 };  // small.ram

static struct {
	struct ArcTiles tiles, sprites;
	uint16_t tilePens[16][16], spritePens[256][16];
	const uint8_t* questions;
	uint8_t proms[PROMS];
	bool banked;                                      // of atlantol: more sprites than the list has numbers for
} hw;

static void unload(void) {
	arcTilesFree(&hw.tiles);
	arcTilesFree(&hw.sprites);
	memset(&hw, 0, sizeof(hw));
}

static uint8_t nothingRead(uint16_t at) {
	(void) at;
	return 0;
}

static void turned(void) {
	smallHw.turnX = smallHw.turnY = smallIsOn(TURNS);
}

static bool hasVlm(void) {
	return smallHw.machine->chips[TALKS].kind == SMALL_S_VLM;
}

static bool copied(void) {                            // a board whose speech comes from a 6802 and an MSM5205
	return smallHw.machine->cpus[SPEECH].kind == SMALL_6800;
}

// --- The sound side ---

static void soundLatch(uint8_t data) {
	smallTo(SOUND);
	small.registers[LATCH] = data;
}

static void soundAsk(void) {
	smallTo(SOUND);
	smallIrqOnce(SOUND);
}

static unsigned soundTimer(void) {                    // counts the Z80's clock
	return (unsigned) (smallCycles(SOUND) / 1024);
}

static void talkPins(bool start, bool reset) {        // of the VLM5030. They are lines of the address.
	smallSoundWrite(TALKS, 1, start);
	smallSoundWrite(TALKS, 2, reset);
}

static void copyTalk(uint8_t data) {
	smallTo(SPEECH);
	small.registers[SPEECH_LATCH] = data, small.registers[SPEECH_WAITS] = 0x80;
}

static uint8_t trackSoundRead(uint16_t at) {
	switch (at >> 13) {
	case 3: return small.registers[LATCH];
	case 4: return soundTimer() & 15;
	case 6:
		smallSoundWrite(SN, 0, small.registers[SN_LATCH]);
		return 0xFF;
	case 7:
		if ((at & 7) == 2 && copied()) {
			smallTo(SPEECH);
			return small.registers[SPEECH_BUSY] ? 0x10 : 0;
		}
		return (at & 7) == 2 ? (uint8_t) (smallSoundRead(TALKS, 0) << 4) : 0;
	default: return 0;
	}
}

static void trackSoundWrite(uint16_t at, uint8_t data) {
	switch (at >> 13) {
	case 5: small.registers[SN_LATCH] = data; break;
	case 6: smallSoundWrite(SN, 0, small.registers[SN_LATCH]); break;
	case 7:
		if ((at & 7) == 0) {
			smallSoundWrite(DAC, 0, data);
		} else if ((at & 7) == 3 && hasVlm()) {
			talkPins(at >> 8 & 1, at >> 9 & 1);
		} else if ((at & 7) == 4 && copied()) {
			copyTalk(data);
		} else if ((at & 7) == 4) {
			smallSoundWrite(TALKS, 0, data);
		}
		break;
	default: break;
	}
}

static uint8_t hyperSoundRead(uint16_t at) {
	switch (at) {
	case 0x6000: return small.registers[LATCH];
	case 0x8000: return (uint8_t) ((soundTimer() & 3) | (hasVlm() ? smallSoundRead(TALKS, 0) << 2 : 0));
	default: return 0;
	}
}

static void hyperSoundWrite(uint16_t at, uint8_t data) {
	if (at >> 13 == 6) {
		if (hasVlm()) {
			talkPins(at >> 4 & 1, at >> 5 & 1);
		} else if (copied()) {
			copyTalk(data);
		}
		return;
	}
	switch (at) {
	case 0xA000:
		if (hasVlm()) {
			smallSoundWrite(TALKS, 0, data);
		}
		break;
	case 0xE000: smallSoundWrite(DAC, 0, data); break;
	case 0xE001: small.registers[SN_LATCH] = data; break;
	case 0xE002: smallSoundWrite(SN, 0, small.registers[SN_LATCH]); break;
	default: break;
	}
}

static bool soundLoad(uint32_t romSize, unsigned ramSize) {
	const uint8_t* const rom = smallRom(SOUND, 0, romSize);
	uint8_t* const ram = small.ram + SOUND_RAM;
	smallMap(SOUND, 0, romSize - 1, rom, NULL);
	smallMap(SOUND, 0x4000, 0x4000 + ramSize - 1, ram, ram);
	return rom != NULL;
}

static bool trackSoundLoad(void) {
	for (unsigned at = 0x4400; at < 0x6000; at += 0x400) {
		smallMap(SOUND, at, at + 0x3FF, small.ram + SOUND_RAM, small.ram + SOUND_RAM);
	}
	return soundLoad(0x4000, 0x400);
}

// The 6802 of the copies gives the MSM5205 nibbles out of its own ROM.
static uint8_t copyRead(uint16_t at) {
	switch (at) {
	case 0x1000:
		small.registers[SPEECH_WAITS] = 0;
		return small.registers[SPEECH_LATCH];
	case 0x1001: return small.registers[SPEECH_WAITS];
	case 0x1003: return (uint8_t) (smallSoundRead(TALKS, 0) << 7);
	default: return 0;
	}
}

static void copyWrite(uint16_t at, uint8_t data) {
	if (at == 0x1002) {
		smallSoundWrite(TALKS, 0, data);
		small.registers[SPEECH_BUSY] = !(data & 0x80);
	}
}

static bool copyLoad(void) {
	const uint8_t* const rom = smallRom(SPEECH, 0x8000, 0x8000);
	smallMap(SPEECH, 0x8000, 0xFFFF, rom, NULL);
	return rom != NULL;
}

// --- What the first processors have in common ---

static bool romLoad(uint32_t from) {                  // up to the end
	const uint8_t* const rom = smallRom(MAIN, from, 0x10000 - from);
	smallMap(MAIN, from, 0xFFFF, rom, NULL);
	return rom != NULL;
}

static void ramMap(unsigned from, unsigned to) {
	smallMap(MAIN, from, to, small.ram + from, small.ram + from);
}

static void watch(unsigned first, unsigned second, unsigned third, unsigned others, unsigned more) {
	arcWatched[0] = (struct ArcWork) { small.ram + first, 0x800, 0 };
	arcWatched[1] = (struct ArcWork) { small.ram + second, 0x800, 0 };
	arcWatched[2] = (struct ArcWork) { small.ram + third, 0x800, 0 };
	arcWatched[3] = (struct ArcWork) { small.ram + others, 0x800, 0 };
	arcWatched[4] = (struct ArcWork) { small.ram + more, 0x800, 0 };
}

static bool colorsLoad(void) {
	const struct ArcMemory* const proms = arcMemory("proms");
	if (!proms || proms->size < PROMS) {
		return false;
	}
	memcpy(hw.proms, proms->data, PROMS);
	return true;
}

static void colorsSet(void) {
	smallColors332(hw.proms, 32, 1000);
	smallPens(hw.spritePens, hw.proms + 0x20, 16, 16, 0, SMALL_CLEAR_COLOR);
	smallPens(hw.tilePens, hw.proms + 0x120, 16, 16, 0x10, SMALL_CLEAR_NONE);
}

static void switched(unsigned n, uint8_t data) {
	bool const on = data & 1;
	if (!smallSwitch(n, data)) {
		return;
	}
	if (n == TURNS) {
		turned();
	} else if (n == ASKS_SOUND && on && smallHw.machine->cpus[SOUND].kind) {
		soundAsk();
	} else if (n == ASKS && !on) {
		smallIrq(MAIN, false);
	}
}

static void line(unsigned n) {
	if (n == BLANK && smallIsOn(ASKS)) {
		smallIrq(MAIN, true);
	}
}

// A sprite of trackfld or hyperspt. Turning the picture around changes neither its place from left to right nor which way it looks there, and it is a
// line lower than it should be either way.
static void sprite(struct KonamiPicture* p, uint32_t tile, uint8_t how, int x, uint8_t y) {
	bool const turn = smallHw.turnX;
	int const left = turn ? 240 - x : x, top = (turn ? 239 : 241) - y;
	const uint16_t* const pens = hw.spritePens[how & 15];
	smallSprite(p, &hw.sprites, tile, pens, !(how & 0x40) != turn, how & 0x80, left, top);
	smallSprite(p, &hw.sprites, tile, pens, !(how & 0x40) != turn, how & 0x80, turn ? left + 256 : left - 256, top);
}

static void mapDraw(struct KonamiPicture* p, struct ArcCell (*cell)(unsigned, unsigned), const uint8_t* low, const uint8_t* high, unsigned step) {
	const struct SmallLayer map = { &hw.tiles, 64, ROWS, cell };
	int16_t x[ROWS];
	for (unsigned row = 0; row < ROWS; row++) {
		int const right = low[row * step] | (high[row * step] & 1) << 8;
		x[row] = (int16_t) (smallHw.turnX ? -right : right);
	}
	smallLayerRows(p, NULL, &map, x, 0);
}

// --- trackfld ---

enum { SPRITES_1 = 0x1800, SCROLL_LOW = 0x1840, SPRITES_0 = 0x1C00, SCROLL_HIGH = 0x1C40, KEPT = 0x2800, NUMBERS = 0x3000, HOW = 0x3800 };  // small.ram
enum { SPRITE_BYTES = 0x40 };

static uint8_t trackRead(uint16_t at) {
	switch (at >> 7) {
	case 0x1200 >> 7: return smallPort(DSW2);
	case 0x1280 >> 7: {
		static const uint8_t ports[4] = { SYSTEM, INPUTS_1, INPUTS_2, DSW1 };
		return smallPort(ports[at & 3]);
	}
	default: return 0;
	}
}

static void trackWrite(uint16_t at, uint8_t data) {
	switch (at >> 7) {
	case 0x1000 >> 7: smallWatchdog(); break;
	case 0x1080 >> 7: switched(at & 7, data); break;
	case 0x1100 >> 7: soundLatch(data); break;
	default: break;
	}
}

static struct ArcCell trackCell(unsigned column, unsigned row) {
	unsigned const at = row * 64 + column;
	uint8_t const how = small.ram[HOW + at];
	return (struct ArcCell) { small.ram[NUMBERS + at] | (how & 0xC0u) << 2 | (small.registers[BANK] & 8u) << 7, hw.tilePens[how & 15], how & 0x10, how & 0x20 };
}

static void trackShow(struct KonamiPicture* p) {
	static const uint16_t banks[4] = { 0, 0x200, 0x100, 0x700 };  // of atlantol
	const uint8_t* const first = small.ram + SPRITES_0, * const second = small.ram + SPRITES_1;
	mapDraw(p, trackCell, small.ram + SCROLL_LOW, small.ram + SCROLL_HIGH, 1);
	for (int n = SPRITE_BYTES - 2; n >= 0; n -= 2) {
		uint32_t const tile = first[n + 1] + (hw.banked ? banks[small.registers[BANK] & 3] : (second[n] & 1u) << 8);
		sprite(p, tile, second[n], first[n] - 1, second[n + 1]);
	}
}

static bool trackCommon(void) {                       // what all of them have
	watch(SPRITES_1, NUMBERS, HOW, KEPT, 0x2000);
	arcWork = (struct ArcWork) { small.ram + SPRITES_1, 0x2800, SPRITES_1 };
	arcKept = (struct ArcKept) { small.ram + KEPT, 0x800 };
	ramMap(0x1800, 0x1FFF);
	ramMap(0x2800, 0x3FFF);
	bool const good = colorsLoad() && smallTiles8(&hw.tiles, "gfx2", 0, 0) && smallTilesFours(&hw.sprites, "gfx1", 0, 0, 16, true);
	colorsSet();
	return good;
}

static bool trackLoad(void) {
	return trackCommon() && romLoad(0x6000) && trackSoundLoad() && (!copied() || copyLoad());
}

static bool trackSwappedLoad(void) {                  // trackfldnz: two lines of the data between the ROMs and the processor are exchanged
	struct ArcMemory* const rom = arcMemory("maincpu");
	for (size_t i = 0x6000; !strcmp(arcGame.set->init, "trackfldnz") && i < rom->size; i++) {
		rom->data[i] = (uint8_t) ((rom->data[i] & 0x3F) | (rom->data[i] & 0x40) << 1 | (rom->data[i] & 0x80) >> 1);
	}
	smallDecode(MAIN);
	return trackLoad();
}

// atlantol has half of its program where nothing else is, and that isn't encrypted; and banks of tiles and sprites. It never resets the watchdog.
static uint8_t atlantolRead(uint16_t at) {
	return at >= 0x1380 && at < 0x1400 ? smallHw.rom[MAIN][at] : trackRead(at);
}

static void atlantolWrite(uint16_t at, uint8_t data) {
	if (at == 0x0800) {
		small.registers[BANK] = data;
	} else if (at != 0x1000) {
		trackWrite(at, data);
	}
}

static bool atlantolLoad(void) {
	const uint8_t* const rom = smallRom(MAIN, 0, 0x6000);
	if (!rom || !trackLoad()) {
		return false;
	}
	memcpy(smallHw.decoded[MAIN], rom, 0x6000);
	smallMap(MAIN, 0x0000, 0x11FF, rom, NULL);
	smallMap(MAIN, 0x1400, 0x17FF, rom + 0x1400, NULL);
	smallMap(MAIN, 0x2000, 0x27FF, rom + 0x2000, NULL);
	smallMap(MAIN, 0x4000, 0x5FFF, rom + 0x4000, NULL);
	hw.banked = true;
	return true;
}

// Boards that others made after it look at all lines of an address.
static uint8_t bareRead(uint16_t at) {
	return (at & 0x7F) < (at >> 7 == 0x1280 >> 7 ? 4 : 1) ? trackRead(at) : 0;
}

static void bareWrite(uint16_t at, uint8_t data) {
	if ((at & 0x7F) < (at >> 7 == 0x1080 >> 7 ? 8 : 1)) {
		trackWrite(at, data);
	}
}

static uint8_t mastkinRead(uint16_t at) {
	return at == 0x1282 ? 0 : bareRead(at);
}

static void mastkinWrite(uint16_t at, uint8_t data) {
	if (at >= 0x10B0 && at < 0x10B8) {
		switched(at & 7, data);
	} else if (at >> 7 != 0x1080 >> 7) {
		bareWrite(at, data);
	}
}

static bool mastkinLoad(void) {
	if (!trackLoad()) {
		return false;
	}
	for (unsigned i = 0; i < 32; i++) {               // nobody has read its PROMs: these colors are made up, by MAME
		hw.proms[i] = (uint8_t) (4 * i);
	}
	for (unsigned i = 0; i < 0x200; i++) {
		hw.proms[32 + i] = i & 15 ? (i + i / 16) & 15 : 0;
	}
	colorsSet();
	arcKept = (struct ArcKept) { small.ram + KEPT + 0x400, 0x400 };
	ramMap(0x2000, 0x27FF);
	return true;
}

// wizzquiz has a 6800, whose NMI is what the other boards have as IRQ, and 256 KB of questions in eight banks. The bits of a byte are the other way
// round in its ROMs. The RAM at 0 is what a 6802 has inside.
static uint8_t mirrored(uint8_t data) {
	uint8_t other = 0;
	for (unsigned i = 0; i < 8; i++) {
		other = (uint8_t) (other | (data >> i & 1) << (7 - i));
	}
	return other;
}

static uint8_t wizzquizRead(uint16_t at) {
	if (at == 0x1000) {
		smallWatchdog();
	}
	return bareRead(at);
}

static void wizzquizWrite(uint16_t at, uint8_t data) {
	if (at >= 0x1080 && at < 0x1088) {
		switched(at & 7, data);
		if (!smallIsOn(ASKS)) {
			smallNmi(MAIN, false);
		}
	} else if (at == 0xC000) {                        // the lowest line that is low says which
		for (unsigned i = 0; i < 8; i++) {
			if (!(data >> i & 1)) {
				small.registers[BANK] = (uint8_t) i;
				smallHw.machine->map();
				break;
			}
		}
	} else {
		bareWrite(at, data);
	}
}

static void wizzquizMap(void) {
	smallMap(MAIN, 0x6000, 0xDFFF, hw.questions + (small.registers[BANK] & 7) * 0x8000, NULL);
}

static bool wizzquizLoad(void) {
	struct ArcMemory* const rom = arcMemory("maincpu"), * const questions = arcMemory("user1");
	if (!rom || rom->size < 0x10000 || !questions || questions->size < 0x40000) {
		return false;
	}
	for (size_t i = 0xE000; i < 0x10000; i++) {
		rom->data[i] = mirrored(rom->data[i]);
	}
	for (size_t i = 0; i < questions->size; i++) {
		questions->data[i] = mirrored(questions->data[i]);
	}
	hw.questions = questions->data;
	bool const good = trackCommon() && romLoad(0xE000) && trackSoundLoad();
	arcKept = (struct ArcKept) { small.ram + KEPT + 0x400, 0x400 };
	return good;
}

static void wizzquizLine(unsigned n) {
	if (n == BLANK && smallIsOn(ASKS)) {
		smallNmi(MAIN, true);
	}
}

// reaktor has a Z80, for which everything is 8000 higher.
static uint8_t reaktorRead(uint16_t at) {
	return at & 0x8000 ? bareRead(at & 0x7FFF) : 0;
}

static void reaktorWrite(uint16_t at, uint8_t data) {
	if (at & 0x8000) {
		bareWrite(at & 0x7FFF, data);
	}
}

static bool reaktorLoad(void) {
	const uint8_t* const rom = smallRom(MAIN, 0, 0x8000);
	uint8_t* const ram = small.ram;
	bool const good = rom && trackCommon() && trackSoundLoad();
	smallMap(MAIN, 0x0000, 0x7FFF, rom, NULL);
	smallMap(MAIN, 0x9800, 0x9FFF, ram + 0x1800, ram + 0x1800);
	smallMap(MAIN, 0xA800, 0xBFFF, ram + 0x2800, ram + 0x2800);
	arcKept = (struct ArcKept) { ram + KEPT + 0x400, 0x400 };
	arcWork.address = 0x9800;
	return good;
}

// yieartf has the program of yiear, which has no Z80 to do its sound, and asks for an NMI every 32 lines too.
static void singleWrite(uint16_t at, uint8_t data) {
	switch (at) {
	case 0: small.registers[SN_LATCH] = data; break;
	case 1: smallSoundWrite(SN, 0, small.registers[SN_LATCH]); break;
	case 2: talkPins(data >> 1 & 1, data >> 2 & 1); break;
	case 3: smallSoundWrite(TALKS, 0, data); break;
	default:
		trackWrite(at, data);
		if (!smallIsOn(ASKS_NMI)) {
			smallNmi(MAIN, false);
		}
		break;
	}
}

static uint8_t singleRead(uint16_t at) {
	return at == 0 ? smallSoundRead(TALKS, 0) : at >> 7 == 0x1300 >> 7 ? smallPort(DSW3) : trackRead(at);
}

static bool singleLoad(void) {
	return trackCommon() && romLoad(0x6000);
}

static void singleLine(unsigned n) {
	line(n);
	if (n % 32 == 16 && smallIsOn(ASKS_NMI)) {
		smallNmi(MAIN, true);
	}
}

// --- hyperspt ---

enum { LIST = 0x1000, SCROLLS = 0x10C0, HYPER_NUMBERS = 0x2000, HYPER_HOW = 0x2800, HYPER_KEPT = 0x3800, HYPER_LIST_SIZE = 0xC0 };  // small.ram

static uint8_t hyperRead(uint16_t at) {
	switch (at) {
	case 0x1600: return smallPort(DSW2);
	case 0x1680: return smallPort(SYSTEM);
	case 0x1681: return smallPort(INPUTS_1);
	case 0x1682: return smallPort(INPUTS_2);
	case 0x1683: return smallPort(DSW1);
	default: return 0;
	}
}

static void hyperWrite(uint16_t at, uint8_t data) {
	if (at >= 0x1480 && at < 0x1488) {
		switched(at & 7, data);
	} else if (at == 0x1400) {
		smallWatchdog();
	} else if (at == 0x1500) {
		soundLatch(data);
	}
}

static bool hyperLoad(void) {
	watch(LIST, HYPER_NUMBERS, HYPER_HOW, 0x3000, HYPER_KEPT);
	arcWork = (struct ArcWork) { small.ram + LIST, 0x3000, LIST };
	arcKept = (struct ArcKept) { small.ram + HYPER_KEPT, 0x800 };
	ramMap(0x1000, 0x10FF);
	ramMap(0x2000, 0x3FFF);
	bool const good = colorsLoad() && romLoad(0x4000) && soundLoad(0x4000, 0x1000) && (!copied() || copyLoad())
			&& smallTilesFours(&hw.tiles, "tiles", 0, 0, 8, true) && smallTilesFours(&hw.sprites, "sprites", 0, 0, 16, true);
	colorsSet();
	return good;
}

static struct ArcCell hyperCell(unsigned column, unsigned row) {
	unsigned const at = row * 64 + column;
	uint8_t const how = small.ram[HYPER_HOW + at];
	return (struct ArcCell) { small.ram[HYPER_NUMBERS + at] | (how & 0x80u) << 1 | (how & 0x40u) << 3, hw.tilePens[how & 15], how & 0x10, how & 0x20 };
}

static struct ArcCell roadCell(unsigned column, unsigned row) {  // roadf has more tiles, and no use for turning them upside down
	unsigned const at = row * 64 + column;
	uint8_t const how = small.ram[HYPER_HOW + at];
	return (struct ArcCell) { small.ram[HYPER_NUMBERS + at] | (how & 0x80u) << 1 | (how & 0x60u) << 4, hw.tilePens[how & 15], how & 0x10, false };
}

static void hyperDraw(struct KonamiPicture* p, struct ArcCell (*cell)(unsigned, unsigned)) {
	mapDraw(p, cell, small.ram + SCROLLS, small.ram + SCROLLS + 1, 2);
	for (const uint8_t* s = small.ram + LIST + HYPER_LIST_SIZE - 4; s >= small.ram + LIST; s -= 4) {
		sprite(p, s[2] | (s[0] & 0x20u) << 3, s[0], s[3], s[1]);
	}
}

static void hyperShow(struct KonamiPicture* p) {
	hyperDraw(p, hyperCell);
}

static void roadShow(struct KonamiPicture* p) {
	hyperDraw(p, roadCell);
}

// --- sbasketb ---

enum { BASKET_HOW = 0x3000, BASKET_NUMBERS = 0x3400, BASKET_LIST = 0x3800, BASKET_LIST_SIZE = 0x100, UNUSED = 0x1000 };  // small.ram
enum { BASKET_ASKS = 1, SECOND_LIST = 5, STILL = 6, COLUMNS = 32 };  // the switches that are others, and how many of the columns don't move

static uint8_t basketRead(uint16_t at) {
	switch (at) {
	case 0x3E00: return smallPort(SYSTEM);
	case 0x3E01: return smallPort(INPUTS_1);
	case 0x3E02: return smallPort(INPUTS_2);
	case 0x3E80: return smallPort(DSW2);
	case 0x3F00: return smallPort(DSW1);
	default: return 0;
	}
}

static void basketWrite(uint16_t at, uint8_t data) {
	switch (at) {
	case 0x3C00: smallWatchdog(); break;
	case 0x3C20: small.registers[BANK] = data & 15; break;
	case 0x3D00: soundLatch(data); break;
	case 0x3D80: soundAsk(); break;
	case 0x3F80: small.registers[SCROLL] = data; break;
	default:
		if (at >= 0x3C80 && at < 0x3C88 && smallSwitch(at & 7, data)) {
			turned();
			if (!smallIsOn(BASKET_ASKS)) {
				smallIrq(MAIN, false);
			}
		}
		break;
	}
}

static bool basketLoad(void) {
	static const uint32_t ohms[4] = { 2000, 1000, 470, 220 };
	enum { TABLE_1 = 0x300, TABLE_2 = 0x400, ALL = 0x500 };
	const struct ArcMemory* const proms = arcMemory("proms");
	watch(BASKET_LIST, BASKET_HOW, UNUSED, 0x2000, 0x2800);
	arcWork = (struct ArcWork) { small.ram + 0x2000, 0x1C00, 0x2000 };
	ramMap(0x2000, 0x3BFF);
	if (!proms || proms->size < ALL || !romLoad(0x6000) || !soundLoad(0x2000, 0x400)) {
		return false;
	}
	smallColors444(proms->data, ohms, 1000);
	smallPens(hw.tilePens, proms->data + TABLE_1, 16, 16, 0xF0, SMALL_CLEAR_NONE);
	for (unsigned bank = 0; bank < 16; bank++) {
		smallPens(&hw.spritePens[16 * bank], proms->data + TABLE_2, 16, 16, bank << 4, SMALL_CLEAR_DOT);
	}
	return smallTiles8(&hw.tiles, "tiles", 0, 0) && smallTiles16Rows(&hw.sprites, "sprites", 0, 0);
}

static void basketLine(unsigned n) {
	if (n == BLANK && smallIsOn(BASKET_ASKS)) {
		smallIrqOnce(MAIN);
	}
}

static struct ArcCell basketCell(unsigned column, unsigned row) {
	unsigned const at = row * COLUMNS + column;
	uint8_t const how = small.ram[BASKET_HOW + at];
	return (struct ArcCell) { small.ram[BASKET_NUMBERS + at] | (how & 0x20u) << 3, hw.tilePens[how & 15], how & 0x40, how & 0x80 };
}

static void basketShow(struct KonamiPicture* p) {
	const struct SmallLayer map = { &hw.tiles, COLUMNS, ROWS, basketCell };
	const uint8_t* s = small.ram + BASKET_LIST + (smallIsOn(SECOND_LIST) ? BASKET_LIST_SIZE : 0);
	const uint8_t* const end = s + BASKET_LIST_SIZE;
	int16_t y[COLUMNS];
	for (unsigned column = 0; column < COLUMNS; column++) {
		y[column] = column < STILL ? 0 : small.registers[SCROLL];
	}
	smallLayerColumns(p, NULL, &map, 0, y);
	for (; s < end; s += 4) {
		if (s[2] || s[3]) {
			smallSprite(p, &hw.sprites, s[0] | (s[1] & 0x20u) << 3, hw.spritePens[16 * small.registers[BANK] + (s[1] & 15)], s[1] & 0x40, s[1] & 0x80, s[2], s[3]);
		}
	}
}

// --- The machines ---

#define SOUNDS { .kind = SMALL_S_SN, .hertz = SN_HERTZ, .gain = 1.0 }, { .kind = SMALL_S_DAC, .hertz = DAC_HERTZ, .gain = 0.4 }
#define VLM(hertz_, most_) { .kind = SMALL_S_VLM, .hertz = hertz_, .gain = 1.0, .rom = "vlm", .most = most_ }

static const struct SmallChip trackChips[] = { SOUNDS, VLM(VLM_HERTZ, 0x2000), { .kind = SMALL_S_END } };
static const struct SmallChip hyperChips[] = { SOUNDS, VLM(VLM_HERTZ, 0), { .kind = SMALL_S_END } };
static const struct SmallChip roadChips[] = { SOUNDS, { .kind = SMALL_S_END } };
static const struct SmallChip copyChips[] = { SOUNDS, { .kind = SMALL_S_ADPCM, .hertz = 384000, .gain = 0.5 }, { .kind = SMALL_S_END } };
static const struct SmallChip singleChips[] = {
	{ .kind = SMALL_S_SN, .hertz = MAIN_HERTZ, .gain = 1.0 }, { .kind = SMALL_S_DAC, .hertz = DAC_HERTZ, .gain = 0.4 }, VLM(VLM_HERTZ, 0x2000), { .kind = SMALL_S_END },
};

#define MACHINE .hertz = SMALL_HERTZ_18, .width = 256, .first = FIRST, .seen = BLANK - FIRST, .dogWaits = true, .ram = RAM_ALL, .unload = unload, \
	.reset = turned, .loaded = turned
#define TRACK MACHINE, .ports = { "SYSTEM", "IN0", "IN1", "DSW1", "DSW2", "DSW3" }, .show = trackShow
#define HYPER MACHINE, .mameHertz = SMALL_MAME_HERTZ, .mameLines = SMALL_MAME_LINES, .load = hyperLoad, .line = line
#define PLAYERS .ports = { "SYSTEM", "P1", "P2", "DSW1", "DSW2" }
#define PAIRS .ports = { "SYSTEM", "P1_P2", "P3_P4", "DSW1", "DSW2" }
#define FIRST_CPU(kind, hertz, name) { kind, hertz, "maincpu", name##Read, name##Write, NULL, NULL, false }
#define SOUND_CPU(name) { SMALL_Z80, SOUND_HERTZ, "audiocpu", name##SoundRead, name##SoundWrite, NULL, NULL, false }
#define SPEECH_CPU { SMALL_6800, 14318181 / 32, "adpcm", copyRead, copyWrite, NULL, NULL, false }

static const struct SmallMachine machines[] = {
	{ TRACK, .name = "trackfld", .cpus = { FIRST_CPU(SMALL_KONAMI1, MAIN_HERTZ, track), SOUND_CPU(track) }, .chips = trackChips,
		.load = trackSwappedLoad, .line = line },
	{ TRACK, .name = "trackfldu", .cpus = { FIRST_CPU(SMALL_6809, MAIN_HERTZ, track), SOUND_CPU(track) }, .chips = trackChips,
		.load = trackLoad, .line = line },
	{ TRACK, .name = "hyprolyb", .cpus = { FIRST_CPU(SMALL_KONAMI1, MAIN_HERTZ, track), SOUND_CPU(track), SPEECH_CPU }, .chips = copyChips,
		.load = trackLoad, .line = line },
	{ TRACK, .name = "atlantol", .cpus = { FIRST_CPU(SMALL_KONAMI1, MAIN_HERTZ, atlantol), SOUND_CPU(track), SPEECH_CPU }, .chips = copyChips,
		.load = atlantolLoad, .line = line },
	{ TRACK, .name = "mastkin", .cpus = { FIRST_CPU(SMALL_6809, MAIN_HERTZ, mastkin), SOUND_CPU(track) }, .chips = trackChips,
		.load = mastkinLoad, .line = line },
	{ TRACK, .name = "wizzquiz", .cpus = { FIRST_CPU(SMALL_6800, 2048000, wizzquiz), SOUND_CPU(track) }, .chips = trackChips,
		.load = wizzquizLoad, .map = wizzquizMap, .line = wizzquizLine },
	{ TRACK, .name = "reaktor", .cpus = { FIRST_CPU(SMALL_Z80, 2 * MAIN_HERTZ, reaktor), SOUND_CPU(track) }, .chips = trackChips,
		.load = reaktorLoad, .line = line },
	{ TRACK, .name = "yieartf", .cpus = { FIRST_CPU(SMALL_6809, MAIN_HERTZ, single) }, .chips = singleChips,
		.load = singleLoad, .line = singleLine },
	{ HYPER, .name = "hyperspt", PAIRS, .cpus = { FIRST_CPU(SMALL_KONAMI1, MAIN_HERTZ, hyper), SOUND_CPU(hyper) }, .chips = hyperChips, .show = hyperShow },
	{ HYPER, .name = "hypersptb", PAIRS, .cpus = { FIRST_CPU(SMALL_KONAMI1, MAIN_HERTZ, hyper), SOUND_CPU(hyper), SPEECH_CPU }, .chips = copyChips,
		.show = hyperShow },
	{ HYPER, .name = "roadf", PLAYERS, .cpus = { FIRST_CPU(SMALL_KONAMI1, MAIN_HERTZ, hyper), SOUND_CPU(hyper) }, .chips = roadChips, .show = roadShow },
	{ HYPER, .name = "roadfu", PLAYERS, .cpus = { FIRST_CPU(SMALL_6809, MAIN_HERTZ, hyper), SOUND_CPU(hyper) }, .chips = roadChips, .show = roadShow },
	{ MACHINE, .name = "sbasketb", PLAYERS, .mameHertz = SMALL_MAME_HERTZ, .mameLines = SMALL_MAME_LINES,
		.cpus = { FIRST_CPU(SMALL_KONAMI1, MAIN_HERTZ, basket), SOUND_CPU(hyper) }, .chips = hyperChips,
		.load = basketLoad, .line = basketLine, .show = basketShow },
	{ MACHINE, .name = "sbasketbu", PLAYERS, .mameHertz = SMALL_MAME_HERTZ, .mameLines = SMALL_MAME_LINES,
		.cpus = { FIRST_CPU(SMALL_6809, MAIN_HERTZ, basket), SOUND_CPU(hyper) }, .chips = hyperChips,
		.load = basketLoad, .line = basketLine, .show = basketShow },
};

static bool load(char* problem, size_t size) {
	return smallLoad(machines, sizeof(machines) / sizeof(machines[0]), problem, size);
}

const struct ArcBoard trackfldBoard = { "Konami trackfld", load, smallUnload, smallPower, smallFrame, smallMode };
