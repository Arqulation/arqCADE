/* Copyright (c) Nicola Salmoria, Stephane Humbert, smf, Mike Balfour, David Widel
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's pacman/pacman.cpp, pacman_m.cpp, pacplus.cpp, jumpshot.cpp, pengo.cpp and jrpacman.cpp (BSD-3-Clause). */

#include "pacmanrom.h"
#include "../sega/segacrpt.h"
#include "../sets.h"

#include <string.h>

enum { WINDOW = 0x4000 };

static uint8_t* rom;
static uint32_t romSize;

// A byte with its bits in another order: which of the old ones each of the new ones is, the highest first
static uint8_t ordered(uint8_t v, const char* bits) {
	unsigned to = 0;
	for (unsigned i = 0; i < 8; i++) {
		to = to << 1 | (v >> (bits[i] - '0') & 1);
	}
	return (uint8_t) to;
}

static void all(uint32_t from, uint32_t to, const char* bits) {
	for (uint32_t i = from; i < to && i < romSize; i++) {
		rom[i] = ordered(rom[i], bits);
	}
}

static unsigned moved(unsigned address, const uint8_t* bits, unsigned count) {  // an address with its lines in another order, the highest first
	unsigned to = 0;
	for (unsigned i = 0; i < count; i++) {
		to = to << 1 | (address >> bits[i] & 1);
	}
	return to;
}

// --- The tiles ---

static void tilesUncross(struct ArcMemory* m) {  // address lines 0 and 2 crossed, and data lines 4 and 6
	for (uint32_t i = 0; i + 8 <= m->size; i += 8) {
		uint8_t was[8];
		memcpy(was, m->data + i, 8);
		for (unsigned j = 0; j < 8; j++) {
			m->data[i + j] = ordered(was[(j & 2) | (j & 1) << 2 | j >> 2], "74563210");
		}
	}
}

static void tilesTurn(struct ArcMemory* m) {  // the quarters of each tile one further round
	for (uint32_t i = 0; i + 0x20 <= m->size; i += 0x20) {
		uint8_t was[0x20];
		memcpy(was, m->data + i, sizeof(was));
		unsigned const round = i < m->size / 2 ? 0x10 : 0x20;
		for (unsigned j = 0; j < 0x20; j++) {
			m->data[i + j] = was[(j & ~(round - 1)) | ((j - 8) & (round - 1))];
		}
	}
}

static void dialClose(struct ArcMemory* m) {  // the three columns of each half of a clock face side by side
	for (uint32_t i = 0; i + 8 < m->size; i++) {
		if ((i & 0x3F) < 0x18) {
			m->data[i] = m->data[i + 8], m->data[i + 8] = 0;
		}
	}
}

static void tilesSpread(struct ArcMemory* to, const struct ArcMemory* from) {  // address lines 12 to 16 in another order
	for (uint32_t i = 0; i < 0x10000 && i < to->size; i++) {
		uint32_t const at = (i & 0xFFF) | (i >> 15 & 1) << 12 | (i >> 14 & 1) << 14 | (i >> 13 & 1) << 15 | (i >> 12 & 1) << 16;
		to->data[i] = at < from->size ? from->data[at] : 0;
	}
}

// --- A board on top of the first one's, which puts its own ROMs in the place of some of it ---

static const uint16_t patches[40][2] = {  // eight bytes each: from the new ROM, over the old one
	{ 0x0410, 0x8008 }, { 0x08E0, 0x81D8 }, { 0x0A30, 0x8118 }, { 0x0BD0, 0x80D8 }, { 0x0C20, 0x8120 }, { 0x0E58, 0x8168 }, { 0x0EA8, 0x8198 },
	{ 0x1000, 0x8020 }, { 0x1008, 0x8010 }, { 0x1288, 0x8098 }, { 0x1348, 0x8048 }, { 0x1688, 0x8088 }, { 0x16B0, 0x8188 }, { 0x16D8, 0x80C8 },
	{ 0x16F8, 0x81C8 }, { 0x19A8, 0x80A8 }, { 0x19B8, 0x81A8 },
	{ 0x2060, 0x8148 }, { 0x2108, 0x8018 }, { 0x21A0, 0x81A0 }, { 0x2298, 0x80A0 }, { 0x23E0, 0x80E8 }, { 0x2418, 0x8000 }, { 0x2448, 0x8058 },
	{ 0x2470, 0x8140 }, { 0x2488, 0x8080 }, { 0x24B0, 0x8180 }, { 0x24D8, 0x80C0 }, { 0x24F8, 0x81C0 }, { 0x2748, 0x8050 }, { 0x2780, 0x8090 },
	{ 0x27B8, 0x8190 }, { 0x2800, 0x8028 }, { 0x2B20, 0x8100 }, { 0x2B30, 0x8110 }, { 0x2BF0, 0x81D0 }, { 0x2CC0, 0x80D0 }, { 0x2CD8, 0x80E0 },
	{ 0x2CF0, 0x81E0 }, { 0x2D60, 0x8160 },
};

static void mspacman(uint8_t* own) {
	static const uint8_t u7[12] = { 11, 3, 7, 9, 10, 8, 6, 5, 4, 2, 1, 0 }, u5[11] = { 8, 7, 5, 9, 10, 6, 3, 4, 2, 1, 0 };
	static const uint8_t u6[11] = { 3, 7, 9, 10, 8, 6, 5, 4, 2, 1, 0 };
	static const char data[] = "04576321";
	memcpy(own, rom, 0x3000);
	for (unsigned i = 0; i < 0x1000; i++) {
		own[0x3000 + i] = ordered(rom[0xB000 + moved(i, u7, 12)], data);
	}
	for (unsigned i = 0; i < 0x800; i++) {
		own[0x8000 + i] = ordered(rom[0x8000 + moved(i, u5, 11)], data);
		own[0x8800 + i] = ordered(rom[0x9800 + moved(i, u6, 11)], data);
		own[0x9000 + i] = ordered(rom[0x9000 + moved(i, u6, 11)], data);
	}
	memcpy(own + 0x9800, rom + 0x1800, 0x800);
	memcpy(own + 0xA000, rom + 0x2000, 0x2000);
	for (unsigned i = 0; i < 40; i++) {
		memcpy(own + patches[i][0], own + patches[i][1], 8);
	}
	memcpy(rom + 0x8000, rom, WINDOW);
}

// --- Two that scramble by five address lines, and by a sixth ---

struct Way { char bits[9]; uint8_t over; };

static void byAddress(const struct Way ways[6], const uint8_t picks[32]) {
	for (unsigned i = 0; i < WINDOW; i++) {
		unsigned const pick = picks[(i & 1) | (i >> 1 & 2) | (i >> 3 & 4) | (i >> 4 & 8) | (i >> 5 & 16)] ^ (i >> 11 & 1);
		rom[i] = ordered(rom[i], ways[pick].bits) ^ ways[pick].over;
	}
}

static void pacplus(void) {
	static const struct Way ways[6] = {
		{ "76543210", 0x00 }, { "76543210", 0x28 }, { "61325704", 0x96 }, { "61523704", 0xBE }, { "03764215", 0xD5 }, { "03467215", 0xDD },
	};
	static const uint8_t picks[32] = { 0, 2, 4, 2, 4, 0, 4, 2, 2, 0, 2, 2, 4, 0, 4, 2, 2, 2, 4, 0, 4, 2, 4, 0, 0, 4, 0, 4, 4, 2, 4, 2 };
	byAddress(ways, picks);
}

static void jumpshot(void) {
	static const struct Way ways[6] = {
		{ "76543210", 0x00 }, { "76345210", 0x20 }, { "50437126", 0xA4 }, { "50437126", 0x8C }, { "23174605", 0x6E }, { "23471605", 0x4E },
	};
	static const uint8_t picks[32] = { 0, 2, 4, 4, 4, 2, 0, 2, 2, 0, 2, 4, 4, 2, 0, 2, 5, 3, 5, 1, 5, 3, 5, 3, 1, 5, 1, 5, 5, 3, 5, 3 };
	byAddress(ways, picks);
}

// --- Epos's boards: a counter picks one of four ways ---

static void epos(const struct Way ways[4], uint8_t* four) {
	for (unsigned n = 0; n < 4; n++) {
		for (unsigned i = 0; i < WINDOW; i++) {
			four[n * WINDOW + i] = ordered(rom[i] ^ ways[n].over, ways[n].bits);
		}
	}
}

// --- The others ---

static void mspactwin(uint8_t* opcodes) {
	for (unsigned i = 0; i < 0xC000; i++) {
		if (!(i & WINDOW)) {
			uint8_t const v = rom[i];
			opcodes[i] = i & 1 ? ordered(v ^ 0x9A, "64572031") : ordered(v, "45670123");
			rom[i] = i & 1 ? ordered(v ^ 0xA3, "24637051") : ordered(v, "01234567");
		}
	}
}

// A byte's bits 1, 3 and 5 pick what is turned over, the other way round where bit 7 is one.
static unsigned picked(uint8_t v) {
	return ((v >> 1 & 1) | (v >> 3 & 1) << 1 | (v >> 5 & 1) << 2) ^ (v & 0x80 ? 7 : 0);
}

static void sprglobp2(void) {
	static const uint8_t over[16][8] = {
		{ 0xA8, 0xA8, 0xA8, 0xA8, 0xA8, 0xA8, 0xA8, 0xA8 }, { 0xA0, 0xA0, 0x88, 0x88, 0x88, 0x88, 0xA0, 0xA0 },
		{ 0x00, 0x00, 0x88, 0x88, 0x00, 0x00, 0x88, 0x88 }, { 0xA0, 0xA0, 0x88, 0x88, 0x88, 0x88, 0xA0, 0xA0 },
		{ 0x88, 0x88, 0xA0, 0xA0, 0x28, 0x28, 0x00, 0x00 }, { 0xA0, 0xA0, 0x88, 0x88, 0x88, 0x88, 0xA0, 0xA0 },
		{ 0x20, 0x20, 0x20, 0x20, 0x80, 0x80, 0x80, 0x80 }, { 0xA0, 0xA0, 0x88, 0x88, 0x88, 0x88, 0xA0, 0xA0 },
		{ 0xA8, 0xA8, 0xA8, 0xA8, 0xA8, 0xA8, 0xA8, 0xA8 }, { 0x28, 0x28, 0xA0, 0xA0, 0x00, 0x00, 0x88, 0x88 },
		{ 0x00, 0x00, 0x88, 0x88, 0x00, 0x00, 0x88, 0x88 }, { 0x28, 0x28, 0xA0, 0xA0, 0x00, 0x00, 0x88, 0x88 },
		{ 0x88, 0x88, 0xA0, 0xA0, 0x28, 0x28, 0x00, 0x00 }, { 0x28, 0x28, 0xA0, 0xA0, 0x00, 0x00, 0x88, 0x88 },
		{ 0x20, 0x20, 0x20, 0x20, 0x80, 0x80, 0x80, 0x80 }, { 0x28, 0x28, 0xA0, 0xA0, 0x00, 0x00, 0x88, 0x88 },
	};
	for (unsigned i = 0; i < WINDOW; i++) {
		rom[i] ^= over[(i & 1) | (i >> 3 & 2) | (i >> 6 & 4) | (i >> 9 & 8)][picked(rom[i])];
	}
}

static void pengo6(uint8_t* opcodes) {  // Sega's 315-5007
	static const uint8_t data[2][8] = { { 0xA0, 0x82, 0x28, 0x0A, 0x82, 0xA0, 0x0A, 0x28 }, { 0x88, 0x0A, 0x82, 0x00, 0x88, 0x0A, 0x82, 0x00 } };
	static const uint8_t code[8][8] = {
		{ 0x02, 0x08, 0x2A, 0x20, 0x20, 0x2A, 0x08, 0x02 }, { 0x88, 0x88, 0x00, 0x00, 0x88, 0x88, 0x00, 0x00 },
		{ 0x88, 0x0A, 0x82, 0x00, 0xA0, 0x22, 0xAA, 0x28 }, { 0x88, 0x0A, 0x82, 0x00, 0xA0, 0x22, 0xAA, 0x28 },
		{ 0x2A, 0x08, 0x2A, 0x08, 0x8A, 0xA8, 0x8A, 0xA8 }, { 0x2A, 0x08, 0x2A, 0x08, 0x8A, 0xA8, 0x8A, 0xA8 },
		{ 0x88, 0x0A, 0x82, 0x00, 0xA0, 0x22, 0xAA, 0x28 }, { 0x88, 0x0A, 0x82, 0x00, 0xA0, 0x22, 0xAA, 0x28 },
	};
	for (unsigned i = 0; i < 0x8000; i++) {
		uint8_t const v = rom[i];
		opcodes[i] = v ^ code[(i >> 4 & 1) | (i >> 7 & 2) | (i >> 10 & 4)][picked(v)];
		rom[i] = v ^ data[i & 1][picked(v)];
	}
}

// Its PALs go from one state to another as the program is read. What they turn over at each address was worked out by David Caldwell: so many bytes,
// and the bits of those.
static void jrpacman(void) {
	static const struct { uint16_t count; uint8_t over; } runs[] = {
		{ 0x00C1, 0x00 }, { 0x0002, 0x80 }, { 0x0004, 0x00 }, { 0x0006, 0x80 }, { 0x0003, 0x00 }, { 0x0002, 0x80 }, { 0x0009, 0x00 }, { 0x0004, 0x80 },
		{ 0x9968, 0x00 }, { 0x0001, 0x80 }, { 0x0002, 0x00 }, { 0x0001, 0x80 }, { 0x0009, 0x00 }, { 0x0002, 0x80 }, { 0x0009, 0x00 }, { 0x0001, 0x80 },
		{ 0x00AF, 0x00 }, { 0x000E, 0x04 }, { 0x0002, 0x00 }, { 0x0004, 0x04 }, { 0x001E, 0x00 }, { 0x0001, 0x80 }, { 0x0002, 0x00 }, { 0x0001, 0x80 },
		{ 0x0002, 0x00 }, { 0x0002, 0x80 }, { 0x0009, 0x00 }, { 0x0002, 0x80 }, { 0x0009, 0x00 }, { 0x0002, 0x80 }, { 0x0083, 0x00 }, { 0x0001, 0x04 },
		{ 0x0001, 0x01 }, { 0x0001, 0x00 }, { 0x0002, 0x05 }, { 0x0001, 0x00 }, { 0x0003, 0x04 }, { 0x0003, 0x01 }, { 0x0002, 0x00 }, { 0x0001, 0x04 },
		{ 0x0003, 0x01 }, { 0x0003, 0x00 }, { 0x0003, 0x04 }, { 0x0001, 0x01 }, { 0x002E, 0x00 }, { 0x0078, 0x01 }, { 0x0001, 0x04 }, { 0x0001, 0x05 },
		{ 0x0001, 0x00 }, { 0x0001, 0x01 }, { 0x0001, 0x04 }, { 0x0002, 0x00 }, { 0x0001, 0x01 }, { 0x0001, 0x04 }, { 0x0002, 0x00 }, { 0x0001, 0x01 },
		{ 0x0001, 0x04 }, { 0x0002, 0x00 }, { 0x0001, 0x01 }, { 0x0001, 0x04 }, { 0x0001, 0x05 }, { 0x0001, 0x00 }, { 0x0001, 0x01 }, { 0x0001, 0x04 },
		{ 0x0002, 0x00 }, { 0x0001, 0x01 }, { 0x0001, 0x04 }, { 0x0002, 0x00 }, { 0x0001, 0x01 }, { 0x0001, 0x04 }, { 0x0001, 0x05 }, { 0x0001, 0x00 },
		{ 0x01B0, 0x01 }, { 0x0001, 0x00 }, { 0x0002, 0x01 }, { 0x00AD, 0x00 }, { 0x0031, 0x01 }, { 0x005C, 0x00 }, { 0x0005, 0x01 }, { 0x604E, 0x00 },
	};
	uint32_t at = 0;
	for (unsigned i = 0; i < sizeof(runs) / sizeof(runs[0]); i++) {
		for (unsigned n = 0; n < runs[i].count && at < romSize; n++) {
			rom[at++] ^= runs[i].over;
		}
	}
}

void pacmanRoms(const char* machine, const char* init, uint8_t* decoded) {
	static const struct Way theglobp[4] = { { "37064125", 0xFC }, { "17034625", 0xF6 }, { "30467125", 0x7D }, { "10437625", 0x77 } };
	static const struct Way acitya[4] = { { "16734025", 0xB5 }, { "76134025", 0xA7 }, { "10764325", 0xFC }, { "70164325", 0xEE } };
	static const struct Way eeekkp[4] = { { "76130425", 0xFD }, { "71430625", 0xBF }, { "76103425", 0x75 }, { "71403625", 0x37 } };
	struct ArcMemory *const program = arcMemory("maincpu"), *const tiles = arcMemory("gfx1"), *const others = arcMemory("gfx2"), *const user = arcMemory("user1");
	rom = program->data, romSize = program->size;
	bool const whole = romSize >= 0x10000;  // (as for all of these but two of the last)
	if (!strcmp(machine, "pengoe")) {
		segacrptDecrypt(5010, rom, decoded, 0x8000);
	} else if (!strcmp(machine, "theglobp") || !strcmp(machine, "acitya") || !strcmp(machine, "eeekkp")) {
		epos(*machine == 't' ? theglobp : *machine == 'a' ? acitya : eeekkp, decoded);
	} else if (!strcmp(init, "eyes")) {
		all(0, 0xC000, "76345210");
		tilesUncross(tiles);
	} else if (!strcmp(init, "woodpek")) {
		tilesUncross(tiles);
	} else if (!strcmp(init, "ponpoko")) {
		tilesTurn(tiles);
	} else if (!strcmp(init, "alibaba") && others) {
		dialClose(others);
	} else if (!strcmp(init, "superabc") && user) {
		tilesSpread(tiles, user);
	} else if (!strcmp(init, "mspacman") && whole) {
		mspacman(decoded);
	} else if (!strcmp(init, "pacplus")) {
		pacplus();
	} else if (!strcmp(init, "jumpshot")) {
		jumpshot();
	} else if (!strcmp(init, "8bpm")) {
		all(0, 0x8000, "70543216");
	} else if (!strcmp(init, "porky")) {
		all(0, 0x10000, "76503214");
	} else if (!strcmp(init, "clubpacma")) {
		all(0, 0xC000, "67543210");
	} else if (!strcmp(init, "mspackpls")) {
		all(0, 0xA000, "76534210");
	} else if (!strcmp(init, "mspactwin") && whole) {
		mspactwin(decoded);
	} else if (!strcmp(init, "sprglobp2")) {
		sprglobp2();
	} else if (!strcmp(init, "pengo6") && whole) {
		pengo6(decoded);
	} else if (!strcmp(init, "jrpacman")) {
		jrpacman();
	} else if (!strcmp(init, "mspacmbe") && whole) {  // address lines 0 and 1 crossed where line 3 is low
		for (unsigned i = 0x1000; i < 0x2000; i += 16) {
			for (unsigned k = i; k < i + 8; k += 4) {
				uint8_t const kept = rom[k + 1];
				rom[k + 1] = rom[k + 2], rom[k + 2] = kept;
			}
		}
	} else if (!strcmp(init, "pengomc1") && whole) {  // the lower eight address lines inverted
		for (unsigned i = 0; i < 0xC000; i += 0x100) {
			for (unsigned j = 0; j < 0x80; j++) {
				uint8_t const kept = rom[i | j];
				rom[i | j] = rom[i | (j ^ 0xFF)], rom[i | (j ^ 0xFF)] = kept;
			}
		}
	} else if (!strcmp(init, "rocktrv2") && whole) {  // two bytes of its second ROM were read out wrongly, by its program's own check
		rom[0x7FFE] = 0xA7, rom[0x7FEE] = 0x6D;
	}
}
