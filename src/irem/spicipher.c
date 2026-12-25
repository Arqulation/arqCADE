/* Copyright (c) Ville Linde, hap, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's seibu/seibuspi_m.cpp, seibu/seibuspi_v.cpp and seibu/seibu_helper.cpp (BSD-3-Clause). */

#include "spicipher.h"

#include <string.h>

// The SEI252's main key, as the program writes it: for each 256 words of the ROMs which of 16 orders some of the bits have (bits 0 to 3), and what is
// added to them (bits 4 to 14)
static const uint16_t keys[256] = {
	0x3AD7, 0x54B1, 0x2D41, 0x8CA0, 0xA69B, 0x9018, 0x9DB9, 0x6559, 0xE9A7, 0xB087, 0x8A5E, 0x821C, 0xAAFC, 0x2AE7, 0x557B, 0xCD80,
	0xCFEE, 0x653E, 0x9B31, 0x7AB5, 0x8B2A, 0xBDA8, 0x707A, 0x3C83, 0xCBB7, 0x7157, 0x8226, 0x5C4A, 0x8BF2, 0x6397, 0x13E2, 0x3102,
	0x8093, 0x44CD, 0x5F2D, 0x7639, 0xA7A4, 0x9974, 0x5263, 0x8318, 0xB78C, 0xA120, 0xAFB4, 0x615F, 0x6E0B, 0x1D7D, 0x8C29, 0x4466,
	0x3F35, 0x794E, 0xAEA6, 0x601C, 0xE478, 0xCF6E, 0x4EE3, 0xA009, 0x4B99, 0x51D3, 0x3474, 0x3E4D, 0xE5B7, 0x9088, 0xB5C0, 0xBA9F,
	0x5646, 0xA0AF, 0x970B, 0xB14F, 0x8216, 0x2386, 0x496D, 0x9245, 0x7E4C, 0xAD5F, 0x89D9, 0xB801, 0xDF64, 0x8CA8, 0xE019, 0xDE9B,
	0x6836, 0x70E2, 0x7DCD, 0x7AC1, 0x98EF, 0x71AA, 0x7D6F, 0x70BD, 0x9E14, 0x75B6, 0x8153, 0xAB6C, 0x1F85, 0x79CD, 0xB2A1, 0x934A,
	0x6F74, 0x37D7, 0xA05A, 0x6563, 0x1972, 0x2DCD, 0x7E59, 0x6A60, 0x5163, 0x84C4, 0xC451, 0x8D80, 0x4287, 0x57E8, 0xACC9, 0x539D,
	0xBE71, 0xDB7C, 0x9424, 0xB224, 0xCC0F, 0xE3DD, 0xB79C, 0x461E, 0x96A9, 0x4C7C, 0x5443, 0x6B2B, 0x3CDC, 0xBEE8, 0x2602, 0x3282,
	0x7F9C, 0x59C3, 0xC69A, 0x39F4, 0x5138, 0xB7CA, 0x6CA7, 0x62E7, 0xC455, 0x56CF, 0x8A9A, 0x695C, 0x5AF2, 0xDEBF, 0x4DBB, 0xDAEC,
	0xB564, 0xC89C, 0x7D2D, 0x6DC3, 0xA15A, 0x6584, 0xB8EA, 0xB7AC, 0x88D8, 0xC5AA, 0x98C5, 0xC506, 0xC13C, 0x7F59, 0xAB65, 0x8FC8,
	0x3A3C, 0xD5F6, 0x554D, 0x5682, 0x8CE7, 0x40FC, 0x8FD7, 0x535C, 0x6AA0, 0x52FE, 0x8834, 0x5316, 0x6C27, 0x80A9, 0x9E6F, 0x2C08,
	0x4092, 0xC7C1, 0xC468, 0x9520, 0xBC4D, 0xB621, 0x3CDB, 0xDCE8, 0x481F, 0xD0BD, 0x3A57, 0x807E, 0x3025, 0x5AA0, 0x5E49, 0xA29B,
	0xD2D6, 0x7BEE, 0x97F0, 0xE28E, 0x2FFF, 0x48E4, 0x6367, 0x933F, 0x57C5, 0x28D4, 0x68A0, 0xD22E, 0x39A6, 0x9D2B, 0x7A64, 0x7E72,
	0x5379, 0xE86C, 0x7554, 0x8FBB, 0xC06A, 0x9533, 0x7EEC, 0x4D52, 0xA800, 0x5D35, 0xA47D, 0xE515, 0x8D19, 0x703B, 0x5A2E, 0x627C,
	0x7CEA, 0x1B2C, 0x5A05, 0x8598, 0x9E00, 0xCF01, 0x62D9, 0x7A10, 0x1F42, 0x87CE, 0x575D, 0x6E23, 0x86EF, 0x93C2, 0x3D1A, 0x89AA,
	0xE199, 0xBA1D, 0x1B72, 0x4513, 0x5131, 0xC23C, 0xBA9F, 0xA069, 0xFBFB, 0xDA92, 0x42B2, 0x3A48, 0xDB96, 0x5FAD, 0xBA96, 0xC6EB,
};
static const uint8_t orders[16][16] = {      // of the third ROM's word, its highest bit's place first
	{ 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 }, { 7, 6, 5, 14, 0, 15, 4, 3, 2, 8, 9, 10, 11, 12, 13, 1 },
	{ 9, 15, 14, 13, 12, 0, 1, 2, 10, 8, 7, 6, 5, 4, 3, 11 }, { 5, 4, 3, 2, 9, 14, 13, 12, 11, 6, 7, 8, 1, 15, 0, 10 },
	{ 12, 11, 0, 7, 8, 5, 6, 15, 10, 13, 14, 1, 2, 3, 4, 9 }, { 14, 0, 1, 2, 3, 9, 8, 7, 15, 5, 6, 13, 12, 11, 10, 4 },
	{ 13, 12, 11, 10, 2, 7, 8, 9, 0, 14, 15, 3, 4, 5, 6, 1 }, { 2, 9, 10, 11, 12, 7, 6, 5, 14, 3, 4, 0, 15, 1, 8, 13 },
	{ 8, 7, 4, 3, 2, 13, 12, 11, 0, 9, 10, 14, 15, 6, 5, 1 }, { 3, 2, 10, 11, 12, 5, 14, 0, 1, 4, 15, 6, 7, 8, 9, 13 },
	{ 2, 10, 6, 5, 4, 14, 13, 12, 11, 1, 0, 15, 9, 8, 7, 3 }, { 12, 11, 8, 1, 15, 3, 2, 9, 10, 13, 14, 4, 5, 6, 7, 0 },
	{ 8, 7, 0, 11, 12, 5, 6, 15, 14, 9, 10, 1, 2, 3, 4, 13 }, { 3, 2, 1, 0, 14, 9, 8, 7, 6, 4, 15, 13, 12, 11, 10, 5 },
	{ 2, 10, 11, 12, 13, 7, 8, 9, 15, 1, 0, 3, 4, 5, 6, 14 }, { 12, 11, 10, 9, 2, 7, 6, 5, 4, 13, 14, 0, 15, 1, 8, 3 },
};

// Where each bit comes from, the lowest one first. The three ROMs' words make 48 bits, the first ROM's the lowest.
static const uint8_t sei252Bits[48] = {
	4, 39, 38, 28, 19, 10, 1, 46, 34, 25, 16, 7, 44, 31, 22, 13,
	5, 32, 37, 29, 20, 11, 2, 41, 35, 24, 15, 6, 43, 30, 21, 12, 3, 40, 47, 27, 18, 9, 0, 42, 33, 26, 17, 8, 45, 36, 23, 14,
}, rise10Bits[48] = {
	40, 19, 41, 18, 32, 26, 31, 39, 20, 42, 28, 33, 21, 47, 38, 27, 43, 34, 22, 46, 17, 29, 37, 35, 30, 25, 44, 16, 36, 24, 45, 23,
	0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
}, rise11Bits[48] = {
	14, 1, 13, 32, 7, 30, 20, 25, 40, 17, 39, 22, 0, 43, 24, 45, 8, 42, 38, 10, 31, 19, 5, 47,
	27, 6, 44, 35, 28, 46, 36, 11, 12, 2, 21, 9, 33, 18, 26, 37, 3, 23, 15, 41, 29, 4, 34, 16,
}, tileBits[24] = { 2, 3, 12, 13, 8, 7, 1, 0, 23, 4, 14, 15, 11, 6, 22, 21, 20, 16, 17, 10, 5, 9, 19, 18 };

struct Mixer {
	uint64_t part[6][256];                   // what each byte becomes
};

static void mixerMake(struct Mixer* m, const uint8_t* from, unsigned bits) {
	memset(m, 0, sizeof(*m));
	for (unsigned to = 0; to < bits; to++) {
		for (unsigned value = 0; value < 256; value++) {
			m->part[from[to] >> 3][value] |= (uint64_t) (value >> (from[to] & 7) & 1) << to;
		}
	}
}

static inline uint64_t mixed(const struct Mixer* m, uint64_t x) {
	return m->part[0][x & 0xFF] | m->part[1][x >> 8 & 0xFF] | m->part[2][x >> 16 & 0xFF] | m->part[3][x >> 24 & 0xFF] | m->part[4][x >> 32 & 0xFF]
		| m->part[5][x >> 40 & 0xFF];
}

// A sum where only the bits of `carries` hand something on to the next one; the highest one's goes to the lowest
static inline uint32_t partialSum(uint32_t one, uint32_t two, uint32_t carries, unsigned bits) {
	uint64_t const all = (UINT64_C(1) << bits) - 1, a = one & all, b = two & all, c = carries;
	uint64_t const sum = ((a & c) + (b & c)) ^ ((a ^ b) & ~c);
	return (uint32_t) ((sum & all) ^ (sum >> bits & 1));
}

void spiTilesDecrypt(struct ArcMemory* m, enum SpiChip chip, bool letters) {
	static const uint32_t three[][3] = { { 0x5A3845, 0x77CF5B, 0x1378DF }, { 0x823146, 0x4DE2F8, 0x157ADC }, { 0xAEA754, 0xFE8530, 0xCCB666 } };
	static struct Mixer order;
	const uint32_t* const key = three[chip];
	mixerMake(&order, tileBits, 24);
	for (uint32_t i = 0; i < m->size / 3; i++) {
		uint8_t* const at = m->data + 3 * i;
		uint32_t const tile = i >> (letters ? 4 : 6) & 0xFFF;
		uint32_t const was = (uint32_t) mixed(&order, (uint32_t) at[0] << 16 | (uint32_t) at[1] << 8 | at[2]);
		uint32_t const is = partialSum(was, tile + key[0], key[1], 24) ^ key[2];
		at[0] = (uint8_t) (is >> 16), at[1] = (uint8_t) (is >> 8), at[2] = (uint8_t) is;
	}
}

// --- The sprites' ---

static bool keyBit(unsigned n, uint32_t block) {
	return (keys[block & 0xFF] >> (4 + n) & 1) ^ (block >> (8 + (n >> 2 & 3)) & 1);
}

// What is added to the two lowest and to the four other planes' words. A number up to 10 is one of the key's bits, HIGH and TOP are the place's own
static uint32_t added(const uint8_t* from, unsigned bits, uint32_t block) {
	uint32_t sum = 0;
	for (unsigned n = 0; n < bits; n++) {
		sum |= (uint32_t) (from[n] > 10 ? block >> (from[n] - 1) & 1 : keyBit(from[n], block)) << n;
	}
	return sum;
}

static void sei252Decrypt(uint8_t* const rom[3], uint32_t words) {
	enum { HIGH = 11, TOP = 12 };                // (the block's bits 10 and 11)
	static const uint8_t two[16] = { TOP, HIGH, 10, 5, 4, TOP, TOP, 7, 6, 1, 0, TOP, 9, 8, 3, 2 };
	static const uint8_t four[32] = {
		0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, HIGH, TOP, TOP, TOP, TOP, TOP, 7, TOP, 6, TOP, 5, TOP, 4, HIGH, 3, 10, 2, 9, 1, 8, 0,
	};
	static struct Mixer in, out, third[16];
	uint8_t planes[48], whole[48];
	for (unsigned n = 0; n < 8; n++) {           // the lowest plane's byte is the lowest
		for (unsigned plane = 0; plane < 4; plane++) {
			planes[8 * plane + n] = (uint8_t) (16 + 4 * n + plane);
		}
		planes[32 + n] = (uint8_t) (2 * n), planes[40 + n] = (uint8_t) (2 * n + 1);
	}
	mixerMake(&in, sei252Bits, 48), mixerMake(&out, planes, 48);
	for (unsigned i = 0; i < 16; i++) {
		for (unsigned n = 0; n < 48; n++) {
			whole[n] = (uint8_t) (n < 32 ? n : 32u + orders[i][47 - n]);
		}
		mixerMake(&third[i], whole, 48);
	}
	for (uint32_t i = 0; i < words; i++) {
		uint32_t const block = i >> 8;
		static uint32_t low, high;
		if (!(i & 0xFF)) {
			low = added(two, 16, block), high = added(four, 32, block);
		}
		uint64_t x = 0;
		for (unsigned n = 0; n < 3; n++) {
			x |= (uint64_t) (rom[n][2 * i] | (unsigned) rom[n][2 * i + 1] << 8) << 16 * n;
		}
		x = mixed(&in, mixed(&third[keys[block & 0xFF] & 15], x));
		uint32_t const one = partialSum((uint32_t) x & 0xFFFF, low, 0x3A59, 16) ^ 0x843A;
		uint32_t const other = partialSum((uint32_t) (x >> 16), high, 0x28D49CAC, 32) ^ 0xC8E29F84;
		x = mixed(&out, (uint64_t) other << 16 | one);
		for (unsigned n = 0; n < 3; n++) {
			rom[n][2 * i] = (uint8_t) (x >> (40 - 16 * n)), rom[n][2 * i + 1] = (uint8_t) (x >> (32 - 16 * n));
		}
	}
}

static void riseDecrypt(uint8_t* const rom[3], uint32_t words, bool later) {
	static struct Mixer in;
	mixerMake(&in, later ? rise11Bits : rise10Bits, 48);
	for (uint32_t i = 0; i < words; i++) {
		uint64_t x = 0;
		for (unsigned n = 0; n < 3; n++) {
			x |= (uint64_t) (rom[n][2 * i] | (unsigned) rom[n][2 * i + 1] << 8) << 16 * n;
		}
		x = mixed(&in, x);
		if (later) {                             // two times three planes
			x = (uint64_t) (partialSum((uint32_t) (x >> 24), 0xABCB64, 0x55AADD, 32) ^ 0xAB6A4C) << 24
				| (partialSum((uint32_t) x & 0xFFFFFF, i, 0xD6375B, 24) ^ 0x8BF23B);
		} else {                                 // two planes and four
			x = (uint64_t) (partialSum((uint32_t) (x >> 32), 0xABCB, 0x55AA, 16) ^ 0x6699) << 32
				| (partialSum((uint32_t) x, 0x6543219B, 0x1D463748, 32) ^ 0x0CA352A9);
		}
		for (unsigned n = 0; n < 3; n++) {
			rom[n][2 * i] = (uint8_t) (x >> (40 - 16 * n)), rom[n][2 * i + 1] = (uint8_t) (x >> (32 - 16 * n));
		}
	}
}

void spiBodiesDecrypt(struct ArcMemory* m, enum SpiChip chip) {
	uint32_t const third = m->size / 3;
	uint8_t* const rom[3] = { m->data, m->data + third, m->data + 2 * third };
	if (chip == SPI_SEI252) {
		sei252Decrypt(rom, third / 2);
	} else {
		riseDecrypt(rom, third / 2, chip == SPI_RISE11);
	}
}
