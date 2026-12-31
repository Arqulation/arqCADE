/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's suna/suna8.cpp, suna8_v.cpp and suna8_a.cpp (BSD-3-Clause). */

// SunA's Z80 boards of 1988 to 1992 (sranger, hardhead, sparkman, starfigh, hardhea2, brickzn). The picture has nothing but sprites, each of which shows a rectangle
// of a map of tiles that lies in the same memory as their list. The main Z80 is in a block of its own that deciphers its program. A second Z80 has a YM3812
// and an AY-3-8910, or two YM2203s, whose two ports play samples out of a ROM; hardhea2 and brickzn have a third Z80 for these.

#include "suna8.h"
#include "blank.h"
#include "pcmz80.h"
#include "plain.h"

#include <stdio.h>
#include <string.h>

enum {
	WIDTH = 256, HEIGHT = 224, TOP = 16, ROWS = 256,       // (how many dots a line has is MAME's guess; 59.1 frames a second were measured)
	RAM = 0x1800, LIST = 0x2000, LISTS = 4, SPRITES_AT = 0x1D00, TEXT_AT = 0x1980, TEXT_NEXT = 0x40, TEXTS = 0x80, COLORS = 256, CLEAR = 15, BACK = 0xFF,
	BANKED = 0x10000, BANK = 0x4000, FIXED = 0x8000, CROSSED = 0x50000,
	VOICE_RATE = 8000, VOICE = 0x1000,                     // the samples: 4 bits each, and how many a sound has
	CRYSTAL = 24000000,
};
enum Kind { HARDHEAD, RRANGER, HARDHEA2, HARDHEA2B, STARFIGH, SPARKMAN, BRICKZN, BRICKZN11 };

static const struct Machine {
	const char* name;
	enum Kind kind;
	uint32_t soundHertz;
	double psgGain;
} machines[] = {
	{ "hardhead", HARDHEAD, CRYSTAL / 8, 0.3 }, { "rranger", RRANGER, CRYSTAL / 8, 0.9 }, { "sparkman", SPARKMAN, CRYSTAL / 4, 0.3 },
	{ "starfigh", STARFIGH, CRYSTAL / 4, 0.5 }, { "hardhea2", HARDHEA2, CRYSTAL / 4, 0.33 }, { "hardhea2b", HARDHEA2B, CRYSTAL / 4, 0.33 },
	{ "brickzn", BRICKZN, CRYSTAL / 4, 0.33 }, { "brickzn11", BRICKZN11, CRYSTAL / 4, 0.33 },
};

static struct {
	const struct Machine* machine;
	const uint8_t *rom, *sound, *voice;
	uint32_t romSize, voiceSize;
	struct ArcTiles tiles[2];
	const uint32_t *ports[4], *spinners[2], *cheats;
	struct BlankPort more;              // the newer boards' third: buttons, a cheat, the blank
	uint16_t ramAt, colorsAt;
	bool words;                                            // the older boards, whose list has rows of text too
} hw;
static uint8_t opcodes[FIXED];                                 // what the block makes of the program's bytes when it fetches them as such
static uint8_t bankedOpcodes[16 * BANK];                       // and of those that are banked: brickzn's
static struct {
	uint8_t ram[2][RAM], colors[2][2 * COLORS], list[LISTS][LIST];
	uint16_t shades[2 * COLORS];                           // brickzn's colors, as they were deciphered when they were written: 4 bits each
	uint8_t bank, bankNext;
	uint8_t list0, listNext;                               // which list the main Z80 sees
	uint8_t ramBank, locked;                               // which work RAM, and whether it can't be written
	uint8_t tileBank, turned, nmi, chosen, guard;
	uint8_t voiceNumber, voicePort;
	uint8_t frames;
	uint8_t colorBank, colorsOff;                          // brickzn's: which half of the colors, and whether they can't be written
	uint8_t select, key, keyWas;                           // what it wrote to the block last
	uint8_t dataOther, opcodesOff, crossedSound, flips;    // the block deciphers in another way, or not at all; the sound's commands have two bits crossed
	uint8_t spare[3];
	uint32_t voiceAt, voiceLeft;                           // the samples that are being played
	struct ArcClock voiceClock;
	int64_t voiceNow;
} board;
static struct ArcStream voice;

static bool isBrick(void) {
	return hw.machine->kind == BRICKZN || hw.machine->kind == BRICKZN11;
}

static bool hasPcm(void) {
	return hw.machine->kind == HARDHEA2 || hw.machine->kind == HARDHEA2B || isBrick();
}

// --- The program's cipher ---

struct Cipher {
	enum Kind kind;
	uint32_t low;                                          // which 4 KiB of the ROM have two of their address lines crossed, from 0 on,
	uint16_t high;                                         // and from 40000 on
	uint8_t line;                                          // the lower one of the two
	uint8_t key, dataKinds;                                // the data's, and which 4 KiB of the program have it
	uint32_t swapped;                                      // the opcodes with bits 5 and 7 crossed, by the kind of their address, and their keys
	uint8_t keys[32];
	uint16_t changed[6];                                   // (MAME takes out the program's questions to the block that nobody knows the answers to)
	uint8_t to[6];
};
static const struct Cipher ciphers[] = {
	{ HARDHEA2, 0x300300CF, 0x3303, 6, 0x41, 0x6B, 0x2FFBFBFF,
		{ 0x45, 0x45, 0x41, 0x45, 0x41, 0x45, 0x41, 0x41, 0x45, 0x04, 0x41, 0x45, 0x41, 0x45, 0x41, 0x41,
		  0x45, 0x04, 0x41, 0x45, 0x41, 0x45, 0x41, 0x41, 0x45, 0x45, 0x41, 0x45, 0x41, 0x45, 0x41, 0x41 }, { 0 }, { 0 } },
	{ STARFIGH, 0x0000003F, 0x0300, 6, 0x45, 0x6B, 0xFFFDFDFF,
		{ 0x45, 0x45, 0x45, 0x45, 0x45, 0x45, 0x45, 0x45, 0x44, 0x40, 0x04, 0x44, 0x45, 0x45, 0x45, 0x45,
		  0x44, 0x40, 0x04, 0x44, 0x45, 0x45, 0x45, 0x45, 0x45, 0x45, 0x45, 0x45, 0x45, 0x45, 0x45, 0x45 },
		{ 0x07C0, 0x2696, 0x4E9A }, { 0xC9, 0xC9, 0x00 } },
	{ SPARKMAN, 0x000000CF, 0x0300, 7, 0x44, 0xB7, 0xFDFF4FFF,
		{ 0x44, 0x44, 0x44, 0x44, 0x44, 0x44, 0x44, 0x44, 0x44, 0x44, 0x44, 0x44, 0x40, 0x40, 0x44, 0x40,
		  0x44, 0x44, 0x44, 0x44, 0x44, 0x44, 0x44, 0x44, 0x44, 0x40, 0x04, 0x44, 0x44, 0x44, 0x44, 0x44 },
		{ 0x0EE0, 0x0EE1, 0x0EE2, 0x1AC3, 0x1AC4, 0x1AC5 }, { 0 } },
};

static uint32_t crossed(uint32_t x, unsigned a, unsigned b) {
	uint32_t const differs = (x >> a ^ x >> b) & 1;
	return x ^ (differs << a | differs << b);
}

static bool decipher(struct ArcMemory* rom) {
	uint8_t* const to = rom->data;
	for (unsigned c = 0; c < sizeof(ciphers) / sizeof(ciphers[0]); c++) {
		const struct Cipher* const k = &ciphers[c];
		if (k->kind != hw.machine->kind) {
			continue;
		}
		if (rom->size < CROSSED) {
			return false;
		}
		for (uint32_t i = 0; i < CROSSED; i++) {
			uint32_t const from = crossed(i, k->line, k->line + 1u), block = i >> 12;
			if (from > i && (block < 32 ? k->low >> block & 1 : block >= 64 && k->high >> (block - 64) & 1)) {
				uint8_t const first = to[i];
				to[i] = to[from], to[from] = first;
			}
		}
		for (uint32_t i = 0; i < FIXED; i++) {
			unsigned const kind = k->kind == HARDHEA2 ? (i & 1) | (i >> 9 & 2) | (i >> 10 & 0x1C) : i >> 10;
			uint8_t const x = (uint8_t) crossed(to[i], 3, 4);
			opcodes[i] = (uint8_t) ((k->swapped >> kind & 1 ? crossed(x, 5, 7) : x) ^ k->keys[kind]);
		}
		for (uint32_t i = 0; i < FIXED; i++) {
			to[i] = k->dataKinds >> (i >> 12) & 1 ? (uint8_t) (crossed(to[i], 5, 7) ^ k->key) : to[i];
		}
		for (unsigned i = 0; i < 6 && k->changed[i]; i++) {
			opcodes[k->changed[i]] = k->to[i];
		}
	}
	return true;
}

// brickzn's. In its upper banks are the data as the block can also make them.
static bool decipherBrick(struct ArcMemory* rom) {
	enum { SIZE = BANKED + 16 * BANK, OPCODES = 0x67, DATA = 0xFDE7 };
	static const struct {
		const char* init;
		uint16_t bank, asks, halts[3];                 // (MAME takes these out: a write to the banks, a question to the block, and waits for an NMI)
	} taken[] = {
		{ "brickzn", 0x11CC, 0x335B, { 0x1442, 0x24C6, 0x25A4 } }, { "brickznv5", 0x11BB, 0x3349, { 0x1431, 0x24B5, 0x2593 } },
		{ "brickznv4", 0x1190, 0x3337, { 0x1406, 0x2487, 0x256C } },
	};
	enum { NOP = 0x00, RET = 0xC9 };
	uint8_t* const to = rom->data;
	if (rom->size < SIZE + 16 * BANK) {
		return false;
	}
	for (uint32_t i = 0; i < SIZE; i++) {
		bool const opcode = OPCODES >> ((i >> 2 & 3) | (i >> 4 & 4)) & 1, data = i < FIXED && DATA >> ((i & 3) | (i >> 1 & 4) | (i >> 7 & 8)) & 1;
		uint8_t const x = (uint8_t) (data ? crossed(to[i], 0, 1) : to[i]), y = opcode ? x ^ 0x80 : x;
		uint8_t const op = opcode || data ? (uint8_t) (crossed(crossed(y, 2, 6), 3, 5) ^ 0x10) : y;
		to[i] = data ? (uint8_t) (crossed(crossed(x, 2, 6), 3, 5) ^ 0x10) : x;
		if (i < FIXED) {
			opcodes[i] = op;
		} else if (i >= BANKED) {
			bankedOpcodes[i - BANKED] = op;
			to[i + 16 * BANK] = to[i] ^ 0x44;
		}
	}
	for (unsigned i = 0; i < sizeof(taken) / sizeof(taken[0]); i++) {
		if (!strcmp(arcGame.set->init, taken[i].init)) {
			memset(opcodes + taken[i].bank, NOP, 3);
			opcodes[taken[i].asks] = opcodes[taken[i].halts[0]] = RET;
			opcodes[taken[i].halts[1]] = opcodes[taken[i].halts[2]] = NOP;
		}
	}
	return true;
}

// hardhead's changes the program for good
static void decipherOld(uint8_t* rom) {
	for (uint32_t i = 0; i < FIXED; i++) {
		unsigned const kind = (i >> 10 & 3) | (i >> 12 & 4);
		if (0x7B >> kind & 1) {
			rom[i] = (uint8_t) (crossed(rom[i], 3, 4) ^ 0x58);
		}
	}
}

// --- The main Z80 ---

static void banksSet(void) {
	uint8_t *const ram = board.ram[board.ramBank], *const list = board.list[board.list0];
	uint32_t const at = BANKED + ((board.bank & 15u) + (board.dataOther ? 16 : 0)) * BANK;
	arcZ80Map(&plainBus, 0x8000, 0xBFFF, hw.rom + (at + BANK <= hw.romSize ? at : BANKED), NULL);
	arcZ80Map(&plainBus, hw.ramAt, (uint16_t) (hw.ramAt + RAM - 1), ram, board.locked ? NULL : ram);
	arcZ80Map(&plainBus, 0xE000, 0xFFFF, list, list);
	if (isBrick()) {
		arcZ80Map(&plainBus, 0xC600, 0xC7FF, board.colors[board.colorBank], NULL);
	}
	if (hw.machine->kind == BRICKZN) {
		for (unsigned page = 0; page < 0xC0; page++) {
			plainBus.fetch[page] = page >= 0x80 ? bankedOpcodes + (board.bank & 15) * BANK + (page - 0x80) * 256 : (board.opcodesOff ? hw.rom : opcodes) + page * 256;
		}
	}
}

static void bankWrite(uint8_t data) {
	board.bank = data & 15;
	banksSet();
}

static void listWrite(uint8_t data) {
	board.list0 = data;
	banksSet();
}

static void locksWrite(uint8_t both) {
	arcCoinLocks(3, both & 3);
}

static uint8_t guardRead(uint16_t address) {
	uint8_t const g = board.guard, line = address & 0x20 ? 0 : 0x20;
	return g & 0x80 ? line | (g & 4 ? 0x80 : 0) | (g & 1 ? 4 : 0) : line | ((address ^ g) & 1 ? 0x84 : 0);
}

static uint8_t oldRead(uint16_t address) {
	switch (address) {
	case 0xDA00: return board.chosen < 4 ? (uint8_t) *hw.ports[board.chosen] : 0xFF;
	case 0xDA80: return sideAnswered(plainNow());
	default: return address >= 0xDD80 && address < 0xDE00 ? guardRead(address) : 0;
	}
}

static void oldWrite(uint16_t address, uint8_t data) {
	switch (address) {
	case 0xDA00: board.chosen = data; break;
	case 0xDA80: bankWrite(data); break;
	case 0xDB00: sideCommand(plainNow(), data); break;
	case 0xDB80: board.turned = data >> 2 & 1; locksWrite(data >> 3); break;
	default:
		if (address >= 0xDD80 && address < 0xDE00) {
			board.guard = data & 0x80 ? data : address & 1;
		}
		break;
	}
}

static uint8_t rrangerRead(uint16_t address) {
	switch (address) {
	case 0xC000: plainHeard(); return 0;
	case 0xC002: return (uint8_t) *hw.ports[0];
	case 0xC003: return (uint8_t) *hw.ports[1];
	case 0xC004: return 0x02;                              // (whether the second Z80 has taken the command, perhaps)
	case 0xC280: return (uint8_t) *hw.ports[2];
	case 0xC2C0: return (uint8_t) *hw.ports[3];
	default: return 0;
	}
}

static void rrangerWrite(uint16_t address, uint8_t data) {
	switch (address) {
	case 0xC000: sideCommand(plainNow(), data); break;
	case 0xC002:
		board.turned = data >> 5 & 1;
		locksWrite(data >> 6);
		bankWrite((uint8_t) ((data & 7) + (data & 4 && !(data & 0x10) ? 4 : 0)));
		break;
	case 0xC200: board.ram[0][0xCD99 - 0xC800] = 0xFF; break;  // (sranger waits for that; MAME's guess)
	default: break;
	}
}

static uint8_t newRead(uint16_t address) {
	switch (address) {
	case 0xC000: case 0xC001: case 0xC002: case 0xC003: return (uint8_t) *hw.ports[address & 3];
	case 0xC080: return (uint8_t) blankRead(&hw.more, plainBlank());
	case 0xC081: return hw.machine->kind == SPARKMAN ? (uint8_t) *arcPort("BUTTONS") : 0;
	case 0xC0A3: {                                         // (how long the program shows who made it; MAME's guess)
		unsigned const shown = plainNow() >= (uint64_t) (264 - HEIGHT) * 384;
		return hw.machine->kind == SPARKMAN && (board.frames + shown) & 1 ? 0x80 : 0;
	}
	default: return 0;
	}
}

static void hardhea2Write(uint16_t address, uint8_t data) {
	switch (address) {
	case 0xC200: listWrite(data >> 1 & 1); break;
	case 0xC280: case 0xC28C: bankWrite(data); break;
	case 0xC300: board.turned = data & 1; break;
	case 0xC380: board.nmi = data & 1; break;
	case 0xC500: sideCommand(plainNow(), data); break;
	case 0xC508: listWrite(0); break;
	case 0xC50F: listWrite(1); break;
	case 0xC507: case 0xC556: case 0xC560: board.ramBank = 1; banksSet(); break;
	case 0xC522: case 0xC528: case 0xC533: board.ramBank = 0; banksSet(); break;
	default: break;
	}
}

// Both have latches whose contents count from a write elsewhere on
static void latchedWrite(uint16_t address, uint8_t data) {
	bool const spark = hw.machine->kind == SPARKMAN;
	switch (address >> 7) {
	case 0xC200 >> 7:
		if (spark) {
			listWrite((uint8_t) (((data >> 1 & 1) | (data << 1 & 2)) ^ (board.listNext & 2 ? 3 : 0)));
		} else if (address == 0xC200) {
			listWrite(board.listNext);
		}
		break;
	case 0xC280 >> 7: board.bankNext = data; break;
	case 0xC300 >> 7:
		if (spark) {
			board.turned = data & 1, board.listNext = data >> 4 & 3;
		} else if (address == 0xC300) {
			board.turned = data & 1;
		}
		break;
	case 0xC380 >> 7:
		board.nmi = data >> 5 & 1;
		if (spark) {
			board.locked = data & 1;
			banksSet();
		} else {
			board.listNext = data >> 2 & 1;
		}
		break;
	case 0xC400 >> 7:
		board.tileBank = data & 8 && !spark ? 4 : 0;
		bankWrite(board.bankNext);
		break;
	case 0xC500 >> 7:
		if ((spark || address == 0xC500) && !(board.bankNext & 0x20)) {
			sideCommand(plainNow(), data);
		}
		break;
	default: break;
	}
}

static uint8_t brickRead(uint16_t address) {
	switch (address) {
	case 0xC100: case 0xC101: case 0xC102: case 0xC103: return (uint8_t) *hw.ports[address & 3];
	case 0xC108: return (uint8_t) *hw.spinners[0];
	case 0xC10C: return (uint8_t) *hw.spinners[1];
	case 0xC140: board.flips ^= 1; return (uint8_t) ((*hw.cheats & ~4u) | board.flips << 2);  // (the program wants to see it change)
	default: return 0;
	}
}

// What the block makes of a color goes by what the program wrote to it last.
static void colorWrite(unsigned at, uint8_t data) {
	if (board.colorsOff) {
		return;
	}
	uint8_t* const two = board.colors[board.colorBank] + (at & ~1u);
	two[at & 1] = data;
	unsigned x = two[0] << 8 | two[1];
	if (board.keyWas == 0x3C && board.key == 0x80) {
		x ^= 0x4444;
	} else if (board.keyWas == 0xA8 && board.key == 0x00) {
		x = crossed(crossed(x, 11, 13), 3, 5);
	}
	board.shades[board.colorBank * COLORS + at / 2] = (uint16_t) (x >> 4);
}

static void spritesWrite(uint8_t data) {
	board.select = data, board.turned = data & 1;
	listWrite(data >> 1 & 1);
}

static void colorBankWrite(uint8_t data) {
	board.colorBank = data & 1;
	banksSet();
}

static void brick11Write(uint16_t address, uint8_t data) {
	switch (address) {
	case 0xC000: sideCommand(plainNow(), data); break;
	case 0xC040: spritesWrite(data); break;
	case 0xC060: bankWrite(data); break;
	case 0xC0A0: colorBankWrite(data); break;
	default:
		if (address >= 0xC600 && address < 0xC800) {
			colorWrite(address - 0xC600u, data);
		}
		break;
	}
}

static void brickWrite(uint16_t address, uint8_t data) {
	switch (address) {
	case 0xC040: bankWrite(data); break;
	case 0xC060: spritesWrite(data); break;
	case 0xC0A0:
		if ((board.select & 0xF8) == 0x88) {
			colorBankWrite(data);
		} else if ((board.select & 0xFC) == 0x90) {
			sideCommand(plainNow(), board.crossedSound ? (uint8_t) crossed(data, 3, 5) : data);
		}
		if ((board.select & 0x1F) == 0x1C) {
			board.opcodesOff ^= 1;
			banksSet();
		}
		break;
	case 0xC0C0:                                           // two of these follow each other
		board.locked = (board.key ^ data) == 0x24, board.crossedSound = (board.key ^ data) == 0xF8, board.dataOther = board.key == (data | 0xDC);
		board.keyWas = board.key, board.key = data;
		banksSet();
		break;
	default:
		if (address >= 0xC600 && address < 0xC800) {
			colorWrite(address - 0xC600u, data);
		}
		break;
	}
}

static void brickOut(uint16_t port, uint8_t data) {
	(void) data;
	if (port == 0x0000 || port == 0x00A1) {
		board.colorsOff = !port;
	}
}

static bool wants(unsigned level) {
	return level != PLAIN_NMI || board.nmi;
}

// --- The sound ---

static void voiceTo(uint64_t ticks) {
	int64_t const clock = arcCycles(&board.voiceClock, ticks);
	for (; board.voiceNow < clock; board.voiceNow++) {
		int32_t level = 0;
		if (board.voiceLeft) {
			uint8_t const two = hw.voice[board.voiceAt / 2];
			level = ((board.voiceAt & 1 ? two >> 4 : two & 15) - 8) * 4096;
			board.voiceAt++, board.voiceLeft--;
		}
		arcStreamAdd(&voice, level, level);
	}
}

static void voiceStart(unsigned number) {
	voiceTo(sideNow());
	if ((number + 1) * (VOICE / 2) <= hw.voiceSize) {
		board.voiceAt = number * VOICE, board.voiceLeft = VOICE;
	}
}

// The first PSG's ports: which sample, and when. sparkman has two ROMs of them, each with a line and a number of its own.
static void voicePorts(unsigned port, uint8_t data) {
	uint8_t const was = board.voicePort, number = board.voiceNumber;
	if (port) {
		board.voiceNumber = data;
		return;
	}
	board.voicePort = data;
	if (hw.machine->kind == RRANGER ? was == 0x60 && data == 0x70 : was == 0xE9 && data == 0xF9) {
		voiceStart(number & 15);
	} else if (hw.machine->kind != RRANGER && was == 0xB9 && data == 0xF9) {
		voiceStart((number >> 4) + 16u);
	}
}

static void pinned(unsigned n, unsigned port, uint8_t data) {
	if (!n) {
		voicePorts(port, data);
	}
}

static void voiceMix(uint32_t ticks, int32_t* sums, unsigned n) {
	voiceTo(ticks);
	arcStreamMix(&voice, sums, n);
	board.voiceNow -= arcClockFrame(&board.voiceClock, ticks);
}

static uint8_t soundRead(uint16_t address) {
	switch (address) {
	case 0xA000: case 0xA001: return hw.machine->kind == RRANGER ? 0 : sideChipRead(sideNow(), 0, address & 1);
	case 0xC800: return hw.machine->kind == RRANGER ? 0 : sideChipRead(sideNow(), 0, 0);
	case 0xD800: return sideTake();
	default: return 0;
	}
}

static void soundWrite(uint16_t address, uint8_t data) {
	switch (address) {
	case 0xA000: case 0xA001: sideChipWrite(sideNow(), 0, address & 1, data); break;
	case 0xA002: case 0xA003:
		if (hw.machine->kind == RRANGER) {
			sideChipWrite(sideNow(), 1, address & 1, data);
		} else {
			sidePsgWrite(sideNow(), 0, !(address & 1), data);
		}
		break;
	case 0xD000: sideAnswer(data); break;
	default: break;
	}
}

static uint8_t newSoundRead(uint16_t address) {
	return address == 0xF800 ? sideTake() : 0;
}

static void newSoundWrite(uint16_t address, uint8_t data) {
	switch (address) {
	case 0xC000: case 0xC001: sideChipWrite(sideNow(), 0, address & 1, data); break;
	case 0xC002: case 0xC003: sidePsgWrite(sideNow(), 0, !(address & 1), data); break;
	case 0xF000: pcmCommand(sideNow(), 0, data); break;
	default: break;
	}
}

// --- The picture ---

static uint16_t pens[16][16];
struct Part {                                                  // of a map
	unsigned page, column, row, across, down;
	bool turnX, turnY;
	uint32_t tiles;                                        // from which one on
	unsigned colors;                                       // what theirs is changed by
};

// It isn't seen where `behind` has a row that text stands in
static void tileDraw(struct ArcCanvas* c, const struct ArcTiles* t, uint32_t tile, const uint16_t* p, bool flipX, bool flipY, int x, int y, const bool* behind) {
	bool hidden = false;
	for (int row = y < 0 ? 0 : y; behind && row < y + 8 && row < ROWS; row++) {
		hidden |= behind[row];
	}
	if (!hidden) {
		arcDraw(c, t, tile, p, flipX, flipY, x, y);
		return;
	}
	for (int row = y < 0 ? 0 : y; row < y + 8 && row < ROWS; row++) {
		if (!behind[row]) {
			c->top = row, c->bottom = row + 1;
			arcDraw(c, t, tile, p, flipX, flipY, x, y);
		}
	}
	c->top = 0, c->bottom = ROWS;
}

static void partDraw(struct ArcCanvas* c, const uint8_t* map, const struct ArcTiles* tiles, const struct Part* p, int x, int y, const bool* behind) {
	int const right = arcMameLike ? 376 : 248, bottom = arcMameLike ? 256 : 248;  // (MAME turns it around the middle of the blank too)
	for (unsigned down = 0; down < p->down; down++) {
		for (unsigned across = 0; across < p->across; across++) {
			unsigned const column = (p->column + (p->turnX ? p->across - 1 - across : across)) & 31;
			unsigned const row = (p->row + (p->turnY ? p->down - 1 - down : down)) & 31;
			const uint8_t* const cell = map + (p->page * 0x400 + column * 32 + row) * 2;
			int const toX = x + 8 * (int) across, toY = (y + 8 * (int) down) & 0xFF;
			bool const flipX = (cell[1] >> 6 & 1) != p->turnX, flipY = (cell[1] >> 7 & 1) != p->turnY;
			tileDraw(c, tiles, (cell[0] | (cell[1] & 3u) << 8) + p->tiles, pens[(cell[1] >> 2 & 15) ^ p->colors], flipX != board.turned, flipY != board.turned,
				board.turned ? right - toX : toX, board.turned ? bottom - toY : toY, behind);
		}
	}
}

// A row of text: a list of its own, whose pieces have two tiles each way
static void textDraw(struct ArcCanvas* c, const uint8_t* map, const struct ArcTiles* tiles, unsigned at, uint8_t down) {
	bool more = true;
	for (unsigned const end = at + TEXTS; more && at < end; at += 4) {
		const uint8_t* const s = map + at;
		if (!(s[1] & 0x80)) {
			continue;
		}
		more = s[3] & 0x80;
		int const row = ((s[0] & 0xF8) - (down & 0xF8)) / 8 - 2;
		struct Part const p = { s[1] >> 4 & 3, (s[1] & 15u) * 2, (unsigned) row, 2, 2, false, false, (s[3] & 63u) * 0x400, 0 };
		partDraw(c, map, tiles, &p, s[2] - (s[3] & 0x40 ? 256 : 0), 0xF0 - down, NULL);
	}
}

static struct Part oldPart(uint8_t code, uint8_t bank) {
	unsigned const column = (code & 15u) * 2, tiles = (bank & 63u) * 0x400;
	return code & 0x80 ? (struct Part) { code >> 4 & 3, column, 0, 2, 32, false, false, tiles, 0 } :
		(struct Part) { code >> 4 & 1, column, (code >> 5 & 3u) * 8 + 6, 2, 2, false, false, tiles, 0 };
}

static struct Part newPart(uint8_t code, uint8_t bank) {
	unsigned const page = code >> 4 & 3, row = (bank >> 4 & 8) + (bank & 4);
	unsigned const few = bank & 3, tiles = (few == 3 ? few + board.tileBank : few) * 0x400, more = hasPcm() ? 0x1000 : 0;  // (the last quarter of starfigh's is one of two)
	switch (code >> 6) {
	case 3: return (struct Part) { page, (code & 14u) * 2, 0, 4, 32, code & 1, false, (bank & 31u) * 0x400, 0 };
	case 2: return (struct Part) { page, (code & 15u) * 2, 0, 2, 32, false, false, (bank & 31u) * 0x400, 0 };
	case 1: return (struct Part) { page + 4, (code & 14u) * 2, (row + (~bank >> 4 & 2)) * 2, 4, 4, code & 1, bank >> 4 & 1, tiles + more, bank >> 3 & 1 };
	default: return (struct Part) { page, (code & 15u) * 2, (row + (~bank >> 4 & 3)) * 2, 2, 2, false, false, tiles, 0 };
	}
}

static void spritesDraw(struct ArcCanvas* c, const uint8_t* map, const struct ArcTiles* tiles) {
	bool behind[ROWS] = { false };
	int last = 0;                                          // where the one before is: some stand to its right
	for (unsigned at = SPRITES_AT; at < LIST; at += 4) {
		const uint8_t* const s = map + at;
		uint8_t const code = s[1], bank = s[3];
		if (hw.words && (bank & 0xC0) == 0xC0) {
			unsigned const list = at >> 5 & 1;
			textDraw(c, map, tiles, TEXT_AT + list * TEXT_NEXT, s[0]);
			for (int row = 0; row < 16 && !list; row++) {  // (nothing that comes later is seen in the first one's rows; MAME isn't sure of that)
				int const y = (0xF0 - s[0]) & 0xFF, to = board.turned ? (arcMameLike ? 248 : 240) - y + row : y + row;
				if (to >= 0 && to < ROWS) {
					behind[to] = true;
				}
			}
			continue;
		}
		struct Part const p = hw.words ? oldPart(code, bank) : newPart(code, bank);
		bool const follows = code & 0x80 && (hw.words ? code & 0x40 : bank & 0x80);
		last = follows ? last + 8 * (int) p.across : s[2] - (bank & 0x40 ? 256 : 0);
		partDraw(c, map, tiles, &p, last, 256 - s[0] - 8 * (int) p.down, hw.words ? behind : NULL);
	}
}

static void draw(void) {
	static uint16_t dots[WIDTH * ROWS];
	uint32_t colors[2 * COLORS];
	bool const brick = isBrick();
	struct ArcCanvas canvas = { .dots = dots, .width = WIDTH, .height = ROWS };
	for (unsigned i = 0; i < (brick ? 2 : 1) * COLORS; i++) {
		const uint8_t* const two = board.colors[0] + 2 * i;
		unsigned const x = brick ? board.shades[i] : (unsigned) (two[0] << 4 | two[1] >> 4);
		colors[i] = (x >> 8 & 15) * 0x110000u | (x >> 4 & 15) * 0x1100u | (x & 15) * 0x11u;
	}
	for (unsigned i = 0; i < COLORS; i++) {
		pens[i >> 4][i & 15] = (i & 15) == CLEAR ? ARC_CLEAR : (uint16_t) (board.colorBank * COLORS + i);
	}
	arcCanvasStart(&canvas, BACK);
	spritesDraw(&canvas, board.list[0], &hw.tiles[0]);
	if (hw.tiles[1].dots) {
		spritesDraw(&canvas, board.list[2], &hw.tiles[1]);
	}
	arcCanvasShow(&canvas, 0, TOP, colors);
	board.frames++;
}

// --- Loading ---

static bool tilesLoad(struct ArcTiles* to, const char* tag) {
	static const uint8_t order[8] = { 3, 2, 1, 0, 11, 10, 9, 8 };
	const struct ArcMemory* const from = arcMemory(tag);
	uint32_t const half = from ? (uint32_t) from->size * 4 : 0;
	struct ArcLayout l = { .width = 8, .height = 8, .planes = 4, .count = half / 128, .step = 128, .plane = { half, half + 4, 0, 4 } };
	for (unsigned i = 0; i < 8; i++) {
		l.x[i] = order[i], l.y[i] = i * 16;
	}
	return from && arcTilesLoad(to, from, &l);
}

static void stateLoaded(void) {
	plainLoaded();
	if (hasPcm()) {
		pcmLoaded();
	}
	arcStreamLoaded(&voice);
	board.list0 &= LISTS - 1, board.listNext &= 3, board.ramBank &= 1, board.locked &= 1, board.turned &= 1, board.tileBank &= 4;
	board.colorBank &= 1, board.flips &= 1;
	board.voiceClock.hertz = VOICE_RATE, board.voiceClock.base = CRYSTAL / 4, board.voiceClock.rest %= CRYSTAL / 4;
	board.voiceNow = board.voiceNow < 0 || board.voiceNow > VOICE_RATE ? 0 : board.voiceNow;
	if (board.voiceLeft > VOICE || (board.voiceAt + (uint64_t) board.voiceLeft) > 2 * (uint64_t) hw.voiceSize) {
		board.voiceLeft = 0;
	}
	banksSet();
}

static void unload(void) {
	arcTilesFree(&hw.tiles[0]);
	arcTilesFree(&hw.tiles[1]);
	memset(&hw, 0, sizeof(hw));
}

static bool programLoad(struct ArcMemory* rom) {
	hw.rom = rom->data, hw.romSize = (uint32_t) rom->size;
	if (hw.machine->kind == HARDHEA2B) {                   // (a copy without the block: the data follow the opcodes)
		memcpy(opcodes, rom->data, FIXED);
		memcpy(rom->data, rom->data + FIXED, FIXED);
	} else if (!strcmp(arcGame.set->init, "hardhedb") && rom->size >= 0x50000) {
		memcpy(opcodes, rom->data + 0x48000, FIXED);
	} else if (hw.machine->kind == HARDHEAD) {
		decipherOld(rom->data);
		memcpy(opcodes, rom->data, FIXED);
	} else if (hw.machine->kind == RRANGER || hw.machine->kind == BRICKZN11) {
		memcpy(opcodes, rom->data, FIXED);
	} else if (hw.machine->kind == BRICKZN) {
		return decipherBrick(rom);
	}
	return decipher(rom);
}

static bool partsLoad(void) {
	static const char* const tags[4] = { "P1", "P2", "DSW1", "DSW2" };
	static const struct PsgWiring psg = { .steps = 4, .out = voicePorts }, quiet = { .steps = 4 };
	struct ArcMemory* const rom = arcMemory("maincpu");
	const struct ArcMemory *const sound = arcMemory("audiocpu"), *const samples = arcMemory("samples");
	for (unsigned i = 0; i < sizeof(machines) / sizeof(machines[0]); i++) {
		hw.machine = !strcmp(arcGame.set->machine, machines[i].name) ? &machines[i] : hw.machine;
	}
	if (!hw.machine || !rom || rom->size < BANKED + BANK || !sound || sound->size < 0xC000) {
		return false;
	}
	enum Kind const kind = hw.machine->kind;
	bool const pcm = hasPcm(), brick = isBrick(), latched = kind == STARFIGH || kind == SPARKMAN;
	struct Plain with = {
		.z80 = true, .hertz = CRYSTAL / 4, .ticks = CRYSTAL / 4, .line = 384, .lines = 264, .bottom = 240, .width = WIDTH, .height = HEIGHT, .rom = BANKED,
		.asks = { { 240, PLAIN_INT }, { (pcm && !brick) || latched ? 112 : 0, (pcm && !brick) || latched ? PLAIN_NMI : 0 } }, .wants = wants,
		.side = { .hertz = hw.machine->soundHertz, .chip = SIDE_3812, .chips = 1, .asks = pcm, .beats = pcm ? 0 : 240, .chipHertz = CRYSTAL / 8, .gain = 1.0,
			.psgs = 1, .psgHertz = CRYSTAL / 16, .psg = pcm ? &quiet : &psg, .psgGain = hw.machine->psgGain * 0.5 },
		.draw = draw, .mix = pcm ? pcmMix : voiceMix,
	};
	if (kind == RRANGER) {
		with.side = (struct Side) { .hertz = hw.machine->soundHertz, .chip = SIDE_2203, .chips = 2, .beats = 240, .chipHertz = CRYSTAL / 16,
			.gain = hw.machine->psgGain, .psgGain = hw.machine->psgGain, .pinned = pinned };
	}
	static const struct PcmZ80 player = { .tag = "pcm", .hertz = CRYSTAL / 4, .bits = 4, .dacs = 4, .mono = true, .gain = 0.17 };
	if (!programLoad(rom) || !tilesLoad(&hw.tiles[0], "gfx1") || (kind == SPARKMAN && !tilesLoad(&hw.tiles[1], "gfx2")) || (!pcm && !samples)) {
		return false;
	}
	if (!plainLoad(&with) || (pcm && !pcmLoad(&player, 1, CRYSTAL / 4))) {
		return false;
	}
	for (unsigned i = 0; i < 4; i++) {
		hw.ports[i] = arcPort(tags[i]);
	}
	hw.more = blankPort(kind == STARFIGH ? "CHEATS" : "BUTTONS");
	hw.spinners[0] = arcPort("SPIN1"), hw.spinners[1] = arcPort("SPIN2"), hw.cheats = arcPort("CHEATS");
	hw.words = kind == HARDHEAD || kind == RRANGER;
	hw.sound = sound->data, hw.voice = samples ? samples->data : NULL, hw.voiceSize = samples ? (uint32_t) samples->size : 0;
	hw.ramAt = kind == HARDHEAD ? 0xC000 : 0xC800, hw.colorsAt = kind == HARDHEAD ? 0xD800 : 0xC600;

	arcZ80Map(&plainBus, 0x0000, FIXED - 1, hw.rom, NULL);
	for (unsigned page = 0; page < FIXED >> 8; page++) {
		plainBus.fetch[page] = opcodes + page * 256;
	}
	arcZ80Map(&plainBus, hw.colorsAt, hw.colorsAt + 0x1FF, board.colors[0], brick ? NULL : board.colors[0]);
	plainBus.readOther = kind == HARDHEAD ? oldRead : kind == RRANGER ? rrangerRead : newRead;
	if (brick) {
		plainBus.readOther = brickRead, plainBus.out = kind == BRICKZN ? brickOut : plainBus.out;
	}
	plainBus.writeOther = brick ? (kind == BRICKZN ? brickWrite : brick11Write) : kind == HARDHEAD ? oldWrite : kind == RRANGER ? rrangerWrite : pcm ? hardhea2Write : latchedWrite;
	arcZ80Map(&sideBus, 0x0000, pcm ? 0xBFFF : 0x7FFF, hw.sound, NULL);
	arcZ80Map(&sideBus, pcm ? 0xE000 : 0xC000, pcm ? 0xE7FF : 0xC7FF, sideRam, sideRam);
	sideBus.readOther = pcm ? newSoundRead : soundRead, sideBus.writeOther = pcm ? newSoundWrite : soundWrite;
	return true;
}

static bool load(char* problem, size_t size) {
	memset(&hw, 0, sizeof(hw));
	if (!partsLoad()) {
		unload();
		snprintf(problem, size, "arqCADE has no board for this set (%s) yet", arcGame.set->machine);
		return false;
	}
	arcWork = (struct ArcWork) { board.ram[0], sizeof(board.ram[0]), hw.ramAt };
	arcWatched[0] = (struct ArcWork) { board.ram[0], sizeof(board.ram), hw.ramAt };
	arcWatched[1] = (struct ArcWork) { board.colors[0], sizeof(board.colors[0]), 0 };
	arcWatched[2] = (struct ArcWork) { board.list[0], sizeof(board.list), 0 };
	if (hw.voice) {
		arcStreamPart(&voice);
	}
	arcStatePart(&board, sizeof(board), stateLoaded);
	return true;
}

static void power(void) {
	memset(&board, 0, sizeof(board));
	plainPower();
	board.voiceClock.hertz = VOICE_RATE, board.voiceClock.base = CRYSTAL / 4;
	arcStreamSet(&voice, VOICE_RATE, arcOutput.soundRate, 0.5);
	if (hasPcm()) {
		pcmPower();
	}
	if (isBrick()) {
		board.select = board.key = board.keyWas = 0xFF;
	}
	banksSet();
}

static void mode(void) {
}

const struct ArcBoard suna8Board = { "SunA's Z80 boards", load, unload, power, plainFrame, mode };
