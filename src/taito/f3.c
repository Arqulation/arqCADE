/* Copyright (c) Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/taito_f3.cpp (BSD-3-Clause). */

// Taito's F3, 1992 to 1998, most of whose games are cartridges for one board: a 68EC020, the TC0630FDP for its picture
// (tc0630fdp.h), and the sound side with a 68000 and Ensoniq's chips (en.h). A copy of one game has an MSM6295 in place of that.

#include "f3.h"

#include "../eeprom.h"
#include "en.h"
#include "tc0630fdp.h"

#include "msm6295.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { BASE_HERTZ = 26686000 / 4, LINE_TICKS = 432, LINES_ALL = 262, TICKS_FRAME = LINE_TICKS * LINES_ALL };
enum { MAIN_HERTZ = 30476180 / 2, MAIN_HERTZ_MAME = 16000000 };  // (measured on a board; MAME has the other crystal's)
enum { THIRD_ASK = 4170 };  // from the blank's start until interrupt 3, 1/1600 of a second
enum { COPY_TICKS = 113133 };  // the copy's frame, as MAME has it
enum { RAM = 0x20000, SHARED = 0x800, DOG_FRAMES = 177 };

static const struct Machine {
	const char* name;
	uint16_t top, bottom;    // the lines that are seen
	bool copy;
} machines[] = {
	{ "f3", 24, 256, false }, { "f3_224a", 31, 255, false }, { "f3_224b", 32, 256, false }, { "f3_224c", 24, 248, false }, { "bubsympb", 31, 255, true },
};
// How many frames behind the backgrounds a game's sprites are seen, where it isn't one
static const struct { const char* name; uint8_t late; } lates[] = {
	{ "ringrage", 2 }, { "arabianm", 2 }, { "gunlock", 2 }, { "lightbr", 2 }, { "kaiserkn", 2 }, { "dariusg", 2 }, { "elvactr", 2 },
	{ "trstaroj", 0 }, { "ktiger2", 0 },
};

static struct {
	const struct Machine* machine;
	uint32_t frame;          // how long one is
	const uint32_t* in[6];
	const uint32_t* dial[2];
	const uint32_t* coins;   // the switches that are read with the EEPROM's output
	struct Tc0630Rom rom;
	bool banked;             // the sound program is larger than what is seen of it at once
} hw;

static struct {
	struct Arc68020 cpu;
	struct ArcClock clock;
	uint16_t ram[RAM / 2];
	uint16_t color[2 * TC0630_COLORS];
	uint16_t coin[2];        // what was last written about each two coin slots
	uint8_t asks;            // the interrupts, a bit for each level
	uint8_t late;            // it was switched on between two blanks
	uint8_t dog;             // frames since the program last said that it is well, 0xFF before it ever has
	uint8_t spare;
} board;
static struct Tc0630 chip;
static struct Eeprom eeprom;
static struct Arc68020Bus bus;

// --- The copy's sound ---

enum { OKI_HERTZ = 1000000, OKI_RATE = 48000, OKI_WINDOW = 0x30000, OKI_BANK = 0x10000 };
struct Samples {
	const uint8_t* rom;
	uint32_t size, bank;
};
static inline uint8_t okiByte(const struct Samples* m, uint32_t at) {
	at += at >= OKI_WINDOW ? m->bank * OKI_BANK : 0;
	return at < m->size ? m->rom[at] : 0;
}
#define MSM6295_NAME(x) f3Oki##x
#define MSM6295_BUS const struct Samples
#define MSM6295_ROM(m, s, a) okiByte((m), (a))
#include "msm6295.inc"

static struct Samples samples;
static struct {
	struct Msm6295 oki;
	uint64_t at, rest;       // how far it has run, in ticks, and what is over, in parts of its clock
	uint64_t frameRest;
	uint8_t shared[SHARED];
	uint8_t bank;
	uint8_t spare[7];
} copy;
static struct ArcStream stream;

static void okiTo(uint64_t ticks) {
	uint64_t const each = (uint64_t) f3OkiDivider(&copy.oki) * BASE_HERTZ;
	copy.rest += ticks > copy.at ? (ticks - copy.at) * OKI_HERTZ : 0;
	copy.at = ticks > copy.at ? ticks : copy.at;
	for (; copy.rest >= each; copy.rest -= each) {
		int32_t out[1];
		if (!f3OkiRun(&samples, &copy.oki, out, 1)) {
			out[0] = 0;
		}
		arcStreamAdd(&stream, out[0], out[0]);
	}
}

// --- The main processor's bus ---

static uint64_t nowTicks(void) {
	return arcTicks(&board.clock, arc68020Now());
}

static int32_t microseconds(uint64_t ticks) {
	return (int32_t) (ticks * 1000000 / BASE_HERTZ);
}

static void interrupts(void) {
	board.cpu.irq = board.asks & 8 ? 3 : board.asks & 4 ? 2 : 0;
}

static void acknowledge(int level) {
	board.asks &= (uint8_t) ~(1 << level);
	interrupts();
}

static uint32_t input(unsigned n) {
	switch (n) {
	case 0: {
		uint32_t const coins = (*hw.coins & 0xFE) | eepromOut(&eeprom, microseconds(nowTicks()));
		return coins << 24 | coins << 16 | (*hw.in[0] & 0xFFFF);
	}
	case 1:
		return (uint32_t) board.coin[0] << 16 | (*hw.in[1] & 0xFFFF);
	case 2: case 3: {
		uint32_t const dial = *hw.dial[n - 2];
		return 0xFFFF0000 | (dial & 15) << 12 | (dial >> 4 & 0xFF);
	}
	case 4:
		return *hw.in[4];
	case 5:
		return (uint32_t) board.coin[1] << 16 | (*hw.in[5] & 0xFFFF);
	default:
		return 0xFFFFFFFF;
	}
}

static uint32_t readOther(uint32_t address, uint32_t mask) {
	(void) mask;
	if (address >> 5 == 0x4A0000 >> 5) {
		unsigned const n = address >> 2 & 7;
		if (n == 7 && hw.machine->copy) {
			okiTo(nowTicks());
			return f3OkiRead(&copy.oki);
		}
		return input(n);
	} else if (address >= 0xC00000 && address < 0xC00000 + SHARED) {
		uint32_t data = 0;
		if (!hw.machine->copy) {
			enTo(nowTicks());
		}
		for (unsigned i = 0; i < 4; i++) {
			unsigned const at = (address & (SHARED - 1)) + i;
			data = data << 8 | (hw.machine->copy ? copy.shared[at] : enSharedRead(at));
		}
		return data;
	}
	return 0;
}

static void coinSlots(unsigned n, uint32_t data) {
	arcCoinLocks(3u << (2 * n), (~data >> 24 & 3) << (2 * n));
	board.coin[n] = (uint16_t) (data >> 16);
}

// The inputs, and the watchdog
static bool still(uint32_t address, bool isWrite) {
	unsigned const n = address >> 2 & 7;
	return address >> 5 == 0x4A0000 >> 5 && (isWrite ? n == 0 : n == 0 ? microseconds(nowTicks()) >= eeprom.busy : n < 6);
}

static void writeOther(uint32_t address, uint32_t data, uint32_t mask) {
	if (address >> 5 == 0x4A0000 >> 5) {
		switch (address >> 2 & 7) {
		case 0:
			board.dog = 0;
			break;
		case 1:
			if (mask & 0xFF000000) {
				coinSlots(0, data);
			}
			break;
		case 4:
			if (mask & 0xFF) {
				eepromSet(&eeprom, data >> 4 & 1, data >> 3 & 1, data >> 2 & 1, microseconds(nowTicks()));
			}
			break;
		case 5:
			if (mask & 0xFF000000) {
				coinSlots(1, data);
			}
			break;
		case 7:
			if (hw.machine->copy) {
				okiTo(nowTicks());
				if (mask & 0xFF0000 && (data >> 16 & 0xFF) < 5) {
					samples.bank = copy.bank = data >> 16 & 7;
				}
				if (mask & 0xFF) {
					f3OkiWrite(&samples, &copy.oki, (uint8_t) data);
				}
			}
			break;
		default:
			break;
		}
	} else if (address >> 5 == 0x660000 >> 5) {
		uint16_t* const two = chip.control + (address >> 1 & 14);
		two[0] = (uint16_t) ((two[0] & ~(mask >> 16)) | (data & mask) >> 16);
		two[1] = (uint16_t) ((two[1] & ~mask) | (data & mask));
	} else if (address >= 0xC00000 && address < 0xC00000 + SHARED) {
		if (!hw.machine->copy) {
			enTo(nowTicks());
		}
		for (unsigned i = 0; i < 4; i++) {
			unsigned const at = (address & (SHARED - 1)) + i, shift = 24 - 8 * i;
			if (!(mask >> shift & 0xFF)) {
				continue;
			} else if (hw.machine->copy) {
				copy.shared[at] = (uint8_t) (data >> shift);
			} else {
				enSharedWrite(at, (uint8_t) (data >> shift));
			}
		}
	} else if ((address == 0xC80000 || address == 0xC80100) && !hw.machine->copy) {
		enTo(nowTicks());
		enHold(address & 0x100);
	} else if (address >> 7 == 0x300000 >> 7 && hw.banked) {
		unsigned const n = (address >> 1 & 0x1E) + (mask & 0xFFFF ? 1 : 0);
		enTo(nowTicks());
		enBank(n >= 8 ? n - 8 : n);
	}
}

// --- Loading ---

static void stateLoaded(void) {
	arc68020Loaded(&board.cpu);
	board.cpu.held = 0;
	board.clock.hertz = arcMameLike ? MAIN_HERTZ_MAME : MAIN_HERTZ, board.clock.base = BASE_HERTZ, board.clock.rest %= BASE_HERTZ;
	board.asks &= 12, board.late &= 1;
	interrupts();
	eepromLoaded(&eeprom);
	tc0630Loaded(&chip);
	if (hw.machine->copy) {
		f3OkiLoaded(&copy.oki);
		copy.at = 0, copy.rest %= (uint64_t) 165 * BASE_HERTZ, copy.frameRest %= BASE_HERTZ;
		samples.bank = copy.bank = copy.bank > 4 ? 0 : copy.bank;
		arcStreamLoaded(&stream);
	} else {
		enLoaded();
	}
}

// The copy's sprites have a sixth of their ROMs for each bit of a dot, the highest first, and in a word the first dot the lowest.
static uint8_t* copySprites(const uint8_t* rom, size_t size) {
	size_t const words = size / 12;
	uint8_t* const to = calloc(words ? words : 1, 16);
	for (size_t w = 0; to && w < words; w++) {
		for (unsigned plane = 0; plane < 6; plane++) {
			const uint8_t* const two = rom + plane * (size / 6) + 2 * w;
			unsigned const bits = (unsigned) two[0] << 8 | two[1];
			for (unsigned x = 0; x < 16; x++) {
				to[16 * w + x] |= (uint8_t) ((bits >> x & 1) << (5 - plane));
			}
		}
	}
	return to;
}

static bool pictures(char* problem, size_t size) {
	struct ArcMemory* const tiles = arcMemory("tilemap");
	struct ArcMemory* const pieces = arcMemory("sprites");
	const struct ArcMemory* const tilesHigh = arcMemory("tilemap_hi");
	const struct ArcMemory* const piecesHigh = arcMemory("sprites_hi");
	if (!tiles || tiles->size < 128 || !pieces || pieces->size < 256) {
		snprintf(problem, size, "This set has no picture ROMs that arqCADE knows");
		return false;
	}
	uint8_t* a;
	uint8_t* const b = hw.machine->copy ? copySprites(pieces->data, pieces->size)
		: tc0630Decode(TC0630_PIECES, pieces->data, pieces->size, piecesHigh ? piecesHigh->data : NULL, piecesHigh ? piecesHigh->size : 0);
	if (hw.machine->copy && tilesHigh) {  // (half as much, for five bits a dot)
		uint8_t* const two = calloc(tilesHigh->size, 2);
		for (size_t i = 0; two && i < tilesHigh->size; i++) {
			two[2 * i] = tilesHigh->data[i];
		}
		a = two ? tc0630Decode(TC0630_TILES, tiles->data, tiles->size, two, tilesHigh->size * 2) : NULL;
		free(two);
	} else {
		a = tc0630Decode(TC0630_TILES, tiles->data, tiles->size, tilesHigh ? tilesHigh->data : NULL, tilesHigh ? tilesHigh->size : 0);
	}
	if (!a || !b) {
		free(a), free(b);
		snprintf(problem, size, "There isn't enough memory for this set");
		return false;
	}
	hw.rom.tileCount = (uint32_t) (tiles->size / 128), hw.rom.pieceCount = (uint32_t) (hw.machine->copy ? pieces->size / 192 : pieces->size / 128);
	free(tiles->data), free(pieces->data);  // (these take their place)
	hw.rom.tiles = tiles->data = a, hw.rom.pieces = pieces->data = b;
	tiles->size = hw.rom.tileCount * 256, pieces->size = hw.rom.pieceCount * 256;
	return true;
}

static bool sounds(char* problem, size_t size) {
	if (!hw.machine->copy) {
		const struct ArcMemory* const code = arcMemory("taito_en:audiocpu");
		hw.banked = code && code->size > 0x180000;
		arcOutput.soundRate = enRate();
		return enLoad(BASE_HERTZ, problem, size);
	}
	const struct ArcMemory* const oki = arcMemory("oki");
	if (!oki) {
		snprintf(problem, size, "This set has no sound ROMs that arqCADE knows");
		return false;
	}
	samples = (struct Samples) { oki->data, (uint32_t) oki->size, 0 };
	arcOutput.soundRate = OKI_RATE;
	arcStatePart(&copy, sizeof(copy), NULL);
	arcStreamPart(&stream);
	return true;
}

static bool load(char* problem, size_t size) {
	const struct ArcSet* const set = arcGame.set;
	struct ArcMemory* const program = arcMemory("maincpu");
	memset(&hw, 0, sizeof(hw));
	for (size_t i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	if (!hw.machine || !program || program->size < 0x200000) {
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", set->machine);
		return false;
	}
	hw.rom.top = hw.machine->top, hw.rom.bottom = hw.machine->bottom, hw.rom.late = 1;
	for (size_t i = 0; i < sizeof(lates) / sizeof(lates[0]); i++) {
		hw.rom.late = !strcmp(set->init, lates[i].name) ? lates[i].late : hw.rom.late;
	}
	hw.frame = hw.machine->copy ? COPY_TICKS : TICKS_FRAME;
	static const char* const tags[6] = { "IN.0", "IN.1", "IN.2", "IN.3", "IN.4", "IN.5" };
	for (unsigned i = 0; i < 6; i++) {
		hw.in[i] = arcPort(tags[i]);
	}
	hw.dial[0] = arcPort("DIAL.0"), hw.dial[1] = arcPort("DIAL.1"), hw.coins = arcPort("EEPROMIN");
	if (!strcmp(set->init, "landmkrp")) {  // (two bytes at the end of its ROMs are in each other's place)
		static const uint8_t end[8] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x03 };
		memcpy(program->data + 0x1FFFF8, end, sizeof(end));
	}
	if (!strcmp(set->init, "pbobbl2p") && program->data[0x40092] == 0x67) {
		// Its program compares three places of its ROMs with what it knows is there, and starts over when they are the same: a BEQ,
		// where only a BNE makes sense. That is one bit more, as in an EPROM that has lost some of its charge.
		program->data[0x40092] = 0x66;
	}
	arcWordsToHost(program->data, program->size);
	if (!sounds(problem, size) || !pictures(problem, size)) {
		return false;
	}

	memset(&bus, 0, sizeof(bus));
	bus.readOther = readOther, bus.writeOther = writeOther, bus.still = still, bus.acknowledge = acknowledge;
	arc68020Map(&bus, 0x000000, 0x1FFFFF, program->data, NULL);
	arc68020Map(&bus, 0x400000, 0x400000 + RAM - 1, board.ram, board.ram);
	arc68020Map(&bus, 0x420000, 0x420000 + RAM - 1, board.ram, board.ram);
	arc68020Map(&bus, 0x440000, 0x447FFF, board.color, board.color);
	arc68020Map(&bus, 0x600000, 0x60FFFF, chip.sprites, chip.sprites);
	arc68020Map(&bus, 0x610000, 0x61BFFF, chip.fields, chip.fields);
	arc68020Map(&bus, 0x61C000, 0x61DFFF, chip.text, chip.text);
	arc68020Map(&bus, 0x61E000, 0x61FFFF, chip.characters, chip.characters);
	arc68020Map(&bus, 0x620000, 0x62FFFF, chip.lines, chip.lines);
	arc68020Map(&bus, 0x630000, 0x63FFFF, chip.dots, chip.dots);

	arcOutput.width = TC0630_WIDTH, arcOutput.height = hw.machine->bottom - hw.machine->top;
	arcOutput.frameRate = (double) BASE_HERTZ / hw.frame;
	arcOutput.aspect = 4.0 / 3.0;
	arcWork = (struct ArcWork) { ARC_BIG(board.ram), RAM, 0x400000 };
	arcWatched[0] = arcWork;
	arcWatched[1] = (struct ArcWork) { (uint8_t*) chip.fields, 0x10000, 0x610000 };  // (and the text and its characters, after it)
	arcWatched[2] = (struct ArcWork) { (uint8_t*) board.color, sizeof(board.color), 0x440000 };
	arcWatched[3] = (struct ArcWork) { (uint8_t*) chip.sprites, sizeof(chip.sprites), 0x600000 };
	arcWatched[4] = (struct ArcWork) { (uint8_t*) chip.lines, sizeof(chip.lines) + sizeof(chip.dots), 0x620000 };

	const struct ArcMemory* const first = arcMemory("eeprom");
	memset(eeprom.data, 0xFF, sizeof(eeprom.data));
	if (first && first->size == sizeof(eeprom.data)) {
		memcpy(eeprom.data, first->data, sizeof(eeprom.data));
	}
	arcKept = (struct ArcKept) { eeprom.data, sizeof(eeprom.data) };
	arcStatePart(&eeprom, offsetof(struct Eeprom, data), NULL);
	arcStatePart(&board, sizeof(board), NULL);
	arcStatePart(&chip, sizeof(chip), stateLoaded);
	return true;
}

static void unload(void) {
	memset(&hw, 0, sizeof(hw));
}

static void clockSet(void) {
	board.clock.hertz = (uint64_t) (arcMameLike ? MAIN_HERTZ_MAME : MAIN_HERTZ) * arcCpuPercent / 100, board.clock.base = BASE_HERTZ;
}

static void soundPower(void) {
	if (hw.machine->copy) {
		memset(&copy, 0, sizeof(copy));
		f3OkiPower(&copy.oki, true);
		samples.bank = 0;
		arcStreamSet(&stream, (double) OKI_HERTZ / f3OkiDivider(&copy.oki), OKI_RATE, 16);
	} else {
		enPower();
	}
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	memset(&chip, 0, sizeof(chip));
	clockSet();
	eepromPower(&eeprom, true);
	soundPower();
	board.dog = 0xFF;
	arc68020Power(&board.cpu, &bus);
	board.late = arcMameLike;  // (MAME's screens start at a blank that nobody is told of)
}

// --- A frame, from one blank's start to the next's ---

static void frame(void) {
	uint64_t const length = hw.frame;
	clockSet();
	if (board.dog != 0xFF && ++board.dog > DOG_FRAMES) {  // the program is lost: it all starts again, with its RAM as it is
		board.dog = 0xFF, board.asks = 0;
		arc68020Reset(&board.cpu, &bus);
		if (!hw.machine->copy) {
			enHold(true);
		}
	}
	if (!board.late) {
		board.asks |= 4;
		interrupts();
		arc68020Run(&board.cpu, &bus, arcCycles(&board.clock, THIRD_ASK));
		board.asks |= 8;
		interrupts();
	}
	board.late = 0;
	arc68020Run(&board.cpu, &bus, arcCycles(&board.clock, length));
	tc0630Show(&chip, &hw.rom, board.color, arcPicture, TC0630_WIDTH);

	static int32_t sums[2 * ARC_SOUND_MAX];
	unsigned n;
	if (hw.machine->copy) {
		okiTo(length);
		uint64_t const due = length * OKI_RATE + copy.frameRest;
		n = (unsigned) (due / BASE_HERTZ), copy.frameRest = due % BASE_HERTZ;
		memset(sums, 0, 2 * n * sizeof(sums[0]));
		arcStreamMix(&stream, sums, n);
		copy.at -= length;
	} else {
		n = enFrame(length, sums);
	}
	arcSoundFinish(sums, n);
	eepromFrame(&eeprom, microseconds(length));
	arc68020Frame(&board.cpu, arcClockFrame(&board.clock, length));
}

static void mode(void) {
}

const struct ArcBoard f3Board = { "Taito F3", load, unload, power, frame, mode };
