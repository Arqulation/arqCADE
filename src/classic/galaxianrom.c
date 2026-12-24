/* Copyright (c) Aaron Giles, Couriersud, Stephane Humbert, Robbbert, Nicola Salmoria, Norbert Kehrer
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's galaxian/galaxian.cpp, galaxold_m.cpp and scramble_m.cpp (BSD-3-Clause), and dambustr.cpp (GPL-2.0-or-later). */

#include "galaxianrom.h"
#include "../sets.h"

#include <stdbool.h>
#include <string.h>

static uint8_t *rom, *sound, *tiles, *opcodes;  // rom: the main processor's
static uint32_t romSize, soundSize, tilesSize;
static uint8_t copy[0x20000];

static unsigned bit(uint32_t data, unsigned n) {
	return data >> n & 1;
}

// Its bits from the highest on are these of the data
static uint8_t bits(uint8_t data, unsigned h, unsigned g, unsigned f, unsigned e, unsigned d, unsigned c, unsigned b, unsigned a) {
	return (uint8_t) (bit(data, h) << 7 | bit(data, g) << 6 | bit(data, f) << 5 | bit(data, e) << 4 | bit(data, d) << 3 | bit(data, c) << 2 | bit(data, b) << 1
		| bit(data, a));
}

// Each byte comes from another place
static void placed(uint8_t* data, uint32_t size, uint32_t (*from)(uint32_t)) {
	if (size > sizeof(copy)) {
		return;
	}
	memcpy(copy, data, size);
	for (uint32_t i = 0; i < size; i++) {
		uint32_t const at = from(i);
		data[i] = at < size ? copy[at] : 0;
	}
}

static uint32_t least(uint32_t a, uint32_t b) {
	return a < b ? a : b;
}

// --- Address lines ---

static uint32_t backwards(uint32_t at) { return at ^ 0xFF; }
static void backwardsAll(void) { placed(rom, romSize & ~0xFFu, backwards); }
static void guttangts3(void) { placed(rom, least(romSize, 0x4800), backwards); }

static uint32_t devilfshgPlace(uint32_t at) {
	return (at & ~0x1Fu) | bit(at, 1) << 4 | bit(at, 0) << 3 | bit(at, 3) << 2 | bit(at, 4) << 1 | bit(at, 2);
}
static void devilfshg(void) { placed(rom, romSize, devilfshgPlace); }

static uint32_t devilfshPlace(uint32_t at) {
	return (at & ~0xFu) | bit(at, 2) << 3 | bit(at, 0) << 2 | bit(at, 3) << 1 | bit(at, 1);
}
static void devilfsh(void) { placed(rom, least(romSize, 0x10000), devilfshPlace); }

static uint32_t tazmanietPlace(uint32_t at) { return at & 0x1000 ? at : at ^ 0x3FF; }
static void tazmaniet(void) { placed(rom, least(romSize, 0x6000), tazmanietPlace); }

static uint32_t fantastcPlace(uint32_t at) {
	static const uint8_t from[32] = { 0, 2, 4, 6, 7, 3, 5, 1, 6, 0, 2, 4, 1, 5, 3, 0, 2, 4, 6, 3, 5, 6, 0, 2, 4, 1, 1, 5, 3, 7, 7, 7 };
	return from[at >> 10 & 31] * 0x1000u + (at & 0xFFF);
}
static void fantastc(void) { placed(rom, least(romSize, 0x8000), fantastcPlace); }

static uint32_t anteaterPlace(uint32_t at) {
	return (at & 0x9BF) | (bit(at, 4) ^ bit(at, 9) ^ (bit(at, 2) & bit(at, 10))) << 6 | (bit(at, 2) ^ bit(at, 10)) << 9 | (bit(at, 0) ^ bit(at, 6) ^ 1) << 10;
}
static void anteater(void) { placed(tiles, tilesSize, anteaterPlace); }

static uint32_t losttombPlace(uint32_t at) {
	bool const other = at & 2;
	return (at & 0xA7F) | bit(at, other ? 8 : 10) << 7 | bit(at, other ? 10 : 7) << 8 | bit(at, other ? 7 : 8) << 10;
}
static void losttomb(void) { placed(tiles, tilesSize, losttombPlace); }

static uint32_t rescuePlace(uint32_t at) {
	return (at & 0xA7F) | (bit(at, 3) ^ bit(at, 10)) << 7 | (bit(at, 1) ^ bit(at, 7)) << 8 | (bit(at, 0) ^ bit(at, 8)) << 10;
}
static void rescue(void) { placed(tiles, tilesSize, rescuePlace); }

static uint32_t minefldPlace(uint32_t at) {
	unsigned const both = bit(at, 3) & bit(at, 7);
	return (at & 0xD5F) | (bit(at, 3) ^ bit(at, 7)) << 5
		| (bit(at, 2) ^ bit(at, 9) ^ (bit(at, 0) & bit(at, 5)) ^ (both & (bit(at, 0) ^ bit(at, 5)))) << 7 | (bit(at, 0) ^ bit(at, 5) ^ both) << 9;
}
static void minefld(void) { placed(tiles, tilesSize, minefldPlace); }

// --- Data lines ---

static void highroll(void) {
	for (uint32_t i = 0; i < 0x4000 && i < romSize; i++) {
		uint8_t const x = rom[i];
		switch (i & 3) {
		case 0: opcodes[i] = bits(x, 1, 6, 7, 4, 5, 2, 3, 0); break;
		case 1: opcodes[i] = bits(x, 5, 6, 3, 4, 1, 2, 7, 0); break;
		case 2: opcodes[i] = bits(x, 3, 6, 1, 4, 7, 2, 5, 0); break;
		default: opcodes[i] = bits(x, 1, 6, 3, 4, 5, 2, 7, 0); break;
		}
		rom[i] = i & 1 ? bits(x, 1, 6, 7, 4, 3, 2, 5, 0) : bits(x, 3, 6, 1, 4, 5, 2, 7, 0);
	}
}

static void victoryc(void) {
	for (uint32_t i = 0; i < romSize; i++) {
		uint8_t const x = rom[i] ^ (uint8_t) (bit(i, 7) << 7 | bit(i, 5) << 2 | bit(i, 2) << 6 | bit(i, 0) << 3);
		rom[i] = bits(x, 6, 3, 5, 4, 2, 7, 1, 0);
	}
}

static void mooncrstTo(uint8_t* to) {
	for (uint32_t i = 0; i < 0x4000 && i < romSize; i++) {
		uint8_t const x = rom[i], y = x ^ (uint8_t) (bit(x, 1) << 6 | bit(x, 5) << 2);
		to[i] = i & 1 ? y : bits(y, 7, 2, 5, 4, 3, 6, 1, 0);
	}
}
static void mooncrst(void) { mooncrstTo(rom); }
static void moonqsr(void) { mooncrstTo(opcodes); }

static void checkman(void) {
	static const uint8_t lines[8][4] = {
		{ 6, 0, 6, 0 }, { 5, 1, 5, 1 }, { 4, 2, 6, 1 }, { 2, 4, 5, 0 }, { 4, 6, 1, 5 }, { 0, 6, 2, 5 }, { 0, 2, 0, 2 }, { 1, 4, 1, 4 },
	};
	for (uint32_t i = 0; i < romSize; i++) {
		const uint8_t* const l = lines[i & 7];
		rom[i] ^= (uint8_t) (bit(rom[i], l[0]) << l[1] | bit(rom[i], l[2]) << l[3]);
	}
}

static void dingoe(void) {
	for (uint32_t i = 0; i < romSize; i++) {
		uint8_t x = rom[i];
		x ^= (uint8_t) (bit(x, 2) << 4);
		x ^= (uint8_t) (bit(x, 5) | 2);
		rom[i] = i & 2 ? bits(x, 7, 6, 5, 0, 3, 2, 1, 4) : x;
	}
}

// Four of an opcode's bits come out of a table by the other four and one of its address
static void shuttle(const uint8_t table[8][16]) {
	for (uint32_t i = 0; i < 0x8000 && i < romSize; i++) {
		uint8_t const x = rom[i];
		opcodes[i] = (x & 0xAA) | table[(i & 1) | (x & 2) | (x & 0x80) >> 5][bit(x, 0) | bit(x, 2) << 1 | bit(x, 4) << 2 | bit(x, 6) << 3];
	}
}
static void mshuttle(void) {
	static const uint8_t table[8][16] = {
		{ 0x40, 0x41, 0x44, 0x15, 0x05, 0x51, 0x54, 0x55, 0x50, 0x00, 0x01, 0x04, 0xFF, 0x10, 0x11, 0x14 },
		{ 0x45, 0x51, 0x55, 0x44, 0x40, 0x11, 0x05, 0x41, 0x10, 0x14, 0x54, 0x50, 0x15, 0x04, 0x00, 0x01 },
		{ 0x11, 0x14, 0x10, 0x00, 0x44, 0x05, 0xFF, 0x04, 0x45, 0x15, 0x55, 0x50, 0xFF, 0x01, 0x54, 0x51 },
		{ 0x14, 0x01, 0x11, 0x10, 0x50, 0x15, 0x00, 0x40, 0x04, 0x51, 0x45, 0x05, 0x55, 0x54, 0xFF, 0x44 },
		{ 0x04, 0x10, 0xFF, 0x40, 0x15, 0x41, 0x50, 0x50, 0x11, 0xFF, 0x14, 0x00, 0x51, 0x45, 0x55, 0x01 },
		{ 0x44, 0x45, 0x00, 0x51, 0xFF, 0xFF, 0x15, 0x11, 0x01, 0x10, 0x04, 0x55, 0x05, 0x40, 0x50, 0x41 },
		{ 0x51, 0x00, 0x01, 0x05, 0x04, 0x55, 0x54, 0x50, 0x41, 0xFF, 0x11, 0x15, 0x14, 0x10, 0x44, 0x40 },
		{ 0x05, 0x04, 0x51, 0x01, 0xFF, 0xFF, 0x55, 0xFF, 0x00, 0x50, 0x15, 0x14, 0x44, 0x41, 0x40, 0x54 },
	};
	shuttle(table);
}
static void mshuttlj(void) {
	static const uint8_t table[8][16] = {
		{ 0x41, 0x54, 0x51, 0x14, 0x05, 0x10, 0x01, 0x55, 0x44, 0x11, 0x00, 0x50, 0x15, 0x40, 0x04, 0x45 },
		{ 0x50, 0x11, 0x40, 0x55, 0x51, 0x14, 0x45, 0x04, 0x54, 0x15, 0x10, 0x05, 0x44, 0x01, 0x00, 0x41 },
		{ 0x44, 0x11, 0x00, 0x50, 0x41, 0x54, 0x04, 0x14, 0x15, 0x40, 0x51, 0x55, 0x05, 0x10, 0x01, 0x45 },
		{ 0x10, 0x50, 0x54, 0x55, 0x01, 0x44, 0x40, 0x04, 0x14, 0x11, 0x00, 0x41, 0x45, 0x15, 0x51, 0x05 },
		{ 0x14, 0x41, 0x01, 0x44, 0x04, 0x50, 0x51, 0x45, 0x11, 0x40, 0x54, 0x15, 0x10, 0x00, 0x55, 0x05 },
		{ 0x01, 0x05, 0x41, 0x45, 0x54, 0x50, 0x55, 0x10, 0x11, 0x15, 0x51, 0x14, 0x44, 0x40, 0x04, 0x00 },
		{ 0x05, 0x55, 0x00, 0x50, 0x11, 0x40, 0x54, 0x14, 0x45, 0x51, 0x10, 0x04, 0x44, 0x01, 0x41, 0x15 },
		{ 0x55, 0x50, 0x15, 0x10, 0x01, 0x04, 0x41, 0x44, 0x45, 0x40, 0x05, 0x00, 0x11, 0x14, 0x51, 0x54 },
	};
	shuttle(table);
}

static void scobrae(void) {
	static const uint8_t change[7] = { 0x49, 0x21, 0x18, 0x12, 0x84, 0x24, 0x40 };
	for (uint32_t i = 0; i < 0x6000 && i < romSize; i++) {
		uint32_t const by = (i & 0x7F) ^ (i & 0x80 ? 0x7F : 0);
		uint8_t x = rom[i] ^ 0xFF;
		for (unsigned n = 0; n < 7; n++) {
			x ^= bit(by, n) ? change[n] : 0;
		}
		rom[i] = x;
	}
}

static void superbon(void) {
	static const uint8_t change[4] = { 0x92, 0x82, 0x12, 0x10 };
	for (uint32_t i = 0; i < 0x1000 && i < romSize; i++) {
		rom[i] ^= change[bit(i, 9) << 1 | bit(i, 7)];
	}
}

static void crazym(void) {
	static const uint8_t change[8][2] = {
		{ 0x20, 0x30 }, { 0x08, 0x30 }, { 0x28, 0x30 }, { 0x08, 0x18 }, { 0x10, 0x30 }, { 0x20, 0x30 }, { 0x18, 0x18 }, { 0x20, 0x30 },
	};
	for (uint32_t i = 0; i < 0x4000 && i < romSize; i++) {
		rom[i] ^= change[rom[i] >> 3 & 7][i & 1];
	}
}

static void mimonkey(void) {
	static const uint8_t change[8][16] = {
		{ 0x03, 0x03, 0x05, 0x07, 0x85, 0x00, 0x85, 0x85, 0x80, 0x80, 0x06, 0x03, 0x03, 0x00, 0x00, 0x81 },
		{ 0x83, 0x87, 0x03, 0x87, 0x06, 0x00, 0x06, 0x04, 0x02, 0x00, 0x84, 0x84, 0x04, 0x00, 0x01, 0x83 },
		{ 0x82, 0x82, 0x84, 0x02, 0x04, 0x00, 0x00, 0x03, 0x82, 0x00, 0x06, 0x80, 0x03, 0x00, 0x81, 0x07 },
		{ 0x06, 0x06, 0x82, 0x81, 0x85, 0x00, 0x04, 0x07, 0x81, 0x05, 0x04, 0x00, 0x03, 0x00, 0x82, 0x84 },
		{ 0x07, 0x07, 0x80, 0x07, 0x07, 0x00, 0x85, 0x86, 0x00, 0x07, 0x06, 0x04, 0x85, 0x00, 0x86, 0x85 },
		{ 0x81, 0x83, 0x02, 0x02, 0x87, 0x00, 0x86, 0x03, 0x04, 0x06, 0x80, 0x05, 0x87, 0x00, 0x81, 0x81 },
		{ 0x01, 0x01, 0x00, 0x07, 0x07, 0x00, 0x01, 0x01, 0x07, 0x07, 0x06, 0x00, 0x06, 0x00, 0x07, 0x07 },
		{ 0x80, 0x87, 0x81, 0x87, 0x83, 0x00, 0x84, 0x01, 0x01, 0x86, 0x86, 0x80, 0x86, 0x00, 0x86, 0x86 },
	};
	for (uint32_t i = 0; i < 0x4000 && i < romSize; i++) {
		rom[i] ^= change[i & 7][(rom[i] & 0x80) >> 4 | (rom[i] & 7)];
	}
}

static void crossed(uint8_t* data, uint32_t from, uint32_t to) {  // data lines 0 and 1 are exchanged
	for (uint32_t i = from; i < to; i++) {
		data[i] = bits(data[i], 7, 6, 5, 4, 3, 2, 0, 1);
	}
}
static void froggerSound(void) { crossed(sound, 0, least(soundSize, 0x800)); }
static void froggermc(void) { crossed(sound, 0, least(soundSize, 0x1000)); }
static void frogger(void) {
	froggerSound();
	crossed(tiles, 0x800, least(tilesSize, 0x1000));
}

static void hustler(void) {
	static const uint8_t pairs[8][2] = { { 0, 1 }, { 3, 6 }, { 4, 5 }, { 0, 2 }, { 2, 3 }, { 1, 5 }, { 0, 7 }, { 4, 6 } };
	for (uint32_t i = 0; i < 0x4000 && i < romSize; i++) {
		uint8_t x = rom[i] ^ 0xFF;
		for (unsigned n = 0; n < 8; n++) {
			x ^= (uint8_t) ((bit(i, pairs[n][0]) ^ bit(i, pairs[n][1])) << n);
		}
		rom[i] = x;
	}
	froggerSound();
}

static void billiard(void) {
	for (uint32_t i = 0; i < 0x4000 && i < romSize; i++) {
		unsigned const b0 = bit(i, 0), b1 = bit(i, 1), b2 = bit(i, 2), b3 = bit(i, 3), b4 = bit(i, 4), b5 = bit(i, 5), b6 = bit(i, 6), b7 = bit(i, 7);
		unsigned const by = (b2 ^ (b3 & b6)) | (b4 ^ (b5 & b7)) << 1 | (b0 ^ (b7 & (b3 ^ 1))) << 2 | (b3 ^ ((b0 ^ 1) & b2)) << 3 | (b5 ^ ((b4 ^ 1) & b1)) << 4
			| (b6 ^ ((b2 | b5) ^ 1)) << 5 | (b1 ^ ((b4 | b6) ^ 1)) << 6 | (b7 ^ ((b1 ^ 1) & b0)) << 7;
		rom[i] = bits(rom[i] ^ 0x55 ^ (uint8_t) by, 6, 1, 2, 5, 4, 3, 0, 7);
	}
	froggerSound();
}

static void ad2083(void) {
	for (uint32_t i = 0; i < romSize; i++) {
		rom[i] = bits(rom[i] ^ 0x35, 6, 2, 5, 1, 7, 3, 4, 0);
	}
}

static void harem(void) {
	enum { SIZE = 0x2000 };
	for (uint32_t i = 0; i < SIZE && 0x8000 + i < romSize; i++) {
		uint8_t const x = rom[0x8000 + i];
		opcodes[i] = bits(x, 7, 6, 5, 0, 3, 4, 1, 2), opcodes[SIZE + i] = bits(x, 7, 4, 5, 0, 3, 6, 1, 2), opcodes[2 * SIZE + i] = bits(x, 7, 2, 5, 4, 3, 0, 1, 6);
		opcodes[3 * SIZE + i] = bits(x, 7, 0, 5, 2, 3, 4, 1, 6), opcodes[4 * SIZE + i] = bits(x, 7, 0, 5, 6, 3, 2, 1, 4);
		opcodes[5 * SIZE + i] = bits(x, 7, 2, 5, 6, 3, 0, 1, 4);
	}
}

static void fourInOne(void) {
	for (uint32_t i = 0; i < romSize; i++) {
		rom[i] ^= (uint8_t) i;
	}
}

static void hotshock(void) {
	if (romSize > 0x2EF9) {
		rom[0x2EF9] = 0xC9;    // (a check that no board is known to pass)
	}
}

static void bullsdrtg(void) {  // (dots of tiles that the program takes to be empty)
	if (tilesSize >= 0x1200) {
		memset(tiles, 0, 8);
		memset(tiles + 0x1000, 0, 27 * 8);
		memset(tiles + 0x1000 + 48 * 8, 0, 10 * 8);
	}
}

// Its pages of 256 bytes lie elsewhere: most of them four further on within their 4 KB
static uint32_t ckonggxPlace(uint32_t at) {
	uint32_t const page = at >> 8, low = at & 0xFF;
	if (page < 0x10) {
		return (page < 4 ? page ? (page + 0xC) << 8 : 0x5000 : page == 4 ? 0xC00 : (page - 4) << 8) | low;
	}
	return (page < 0x50 ? (page & 0x70) | ((page + 4) & 0xF) : page & 3 ? 0x50 | (page & 3) : 0) << 8 | low;
}
static void ckonggx(void) { placed(rom, least(romSize, 0x5800), ckonggxPlace); }

static uint32_t dambustrPlace(uint32_t at) {
	return (at & ~0xFF8u) | bit(at, 4) << 11 | (at >> 5 & 0x3F) << 5 | bit(at, 3) << 4 | bit(at, 11) << 3;
}
static uint32_t dambustrDots(uint32_t at) {
	return (at & ~0xFu) | (at & 7) << 1 | bit(at, 3);
}
static void dambustr(void) {
	const struct ArcMemory* const from = arcMemory("user1");
	if (!from || from->size < 0x4000 || romSize < 0x7000) {
		return;
	}
	for (uint32_t i = 0; i < 0x4000; i++) {
		rom[i] = from->data[dambustrPlace(i)];
	}
	memcpy(copy, rom, 0x7000);
	memcpy(rom + 0x5000, copy + 0x6000, 0x1000);
	memcpy(rom + 0x6000, copy + 0x1000, 0x1000);
	memcpy(rom + 0x1000, copy + 0x5000, 0x1000);
	for (uint32_t i = 0x1000; i < 0x6000; i++) {
		rom[i] = i < 0x2000 || i >= 0x4000 ? bits(rom[i], 7, 6, 5, 1, 3, 2, 4, 0) : rom[i];
	}
	placed(tiles, least(tilesSize, 0x4000), dambustrDots);
}

void galaxianRoms(const char* way, uint8_t decoded[2 * GALAXIAN_DECODED]) {
	static const struct { const char* name; void (*put)(void); } ways[] = {
		{ "highroll", highroll }, { "warofbugg", backwardsAll }, { "ladybugg2", backwardsAll }, { "victoryc", victoryc }, { "bigkonggx", backwardsAll },
		{ "guttangts3", guttangts3 }, { "mooncrst", mooncrst }, { "moonqsr", moonqsr }, { "devilfshg", devilfshg }, { "jumpbugbc", backwardsAll },
		{ "checkman", checkman }, { "dingoe", dingoe }, { "mshuttle", mshuttle }, { "mshuttlj", mshuttlj }, { "fantastc", fantastc }, { "scobrae", scobrae },
		{ "losttomb", losttomb }, { "frogger", frogger }, { "froggermc", froggermc }, { "froggers", froggerSound }, { "froggrs", frogger }, { "anteater", anteater },
		{ "superbon", superbon }, { "crazym", crazym }, { "jungsub", mooncrst }, { "mimonkey", mimonkey }, { "tazmaniet", tazmaniet }, { "devilfsh", devilfsh },
		{ "mars", devilfsh }, { "mrkougar", devilfsh }, { "newsin7a", devilfsh }, { "hotshock", hotshock }, { "rescue", rescue }, { "minefld", minefld },
		{ "hustler", hustler }, { "hustlerd", froggerSound }, { "billiard", billiard }, { "ad2083", ad2083 }, { "harem", harem }, { "4in1", fourInOne },
		{ "bullsdrtg", bullsdrtg }, { "dambustr", dambustr }, { "ckonggx", ckonggx },
	};
	const struct ArcMemory *const a = arcMemory("maincpu"), *const b = arcMemory("audiocpu"), *const c = arcMemory("gfx1");
	rom = a ? a->data : NULL, romSize = a ? a->size : 0;
	sound = b ? b->data : NULL, soundSize = b ? b->size : 0;
	tiles = c ? c->data : NULL, tilesSize = c ? c->size : 0;
	opcodes = decoded;
	for (unsigned i = 0; i < sizeof(ways) / sizeof(ways[0]); i++) {
		if (!strcmp(way, ways[i].name)) {
			ways[i].put();
		}
	}
}
