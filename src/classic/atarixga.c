/* Copyright (c) Morten Shearman Kirkegaard, Samuel Neves, Peter Wilhelmsen
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/atarixga.cpp (BSD-3-Clause). */

#include "atarixga.h"

enum { RESET_094, KEYS_094, DECIPHERS_094 };
enum { KEYS_095, DECIPHERS_095, WORKS_095, ANSWERS_095 };
#define UPPER 0xFFFF0000u
#define LOWER 0x0000FFFFu

// What a key's byte stands for: the steps that the cipher's register takes. Only half of them are there, the others are these turned over
static const uint8_t steps[2][128] = {
	{
		0x6B, 0x11, 0x1B, 0x19, 0x4B, 0x50, 0x17, 0x09, 0x5D, 0x69, 0x43, 0x33, 0x0F, 0x0C, 0x28, 0x3F,
		0x00, 0x20, 0x15, 0x3C, 0x57, 0x38, 0x00, 0x07, 0x49, 0x25, 0x61, 0x2F, 0x2B, 0x4E, 0x64, 0x00,
		0x45, 0x41, 0x6D, 0x52, 0x31, 0x66, 0x22, 0x59, 0x00, 0x70, 0x6F, 0x5B, 0x46, 0x6E, 0x67, 0x5A,
		0x26, 0x30, 0x2C, 0x65, 0x21, 0x3D, 0x58, 0x00, 0x5E, 0x44, 0x0D, 0x40, 0x6C, 0x1C, 0x51, 0x0A,
		0x35, 0x2A, 0x13, 0x4D, 0x63, 0x00, 0x00, 0x3A, 0x00, 0x48, 0x54, 0x24, 0x60, 0x1E, 0x2E, 0x01,
		0x56, 0x03, 0x37, 0x00, 0x04, 0x00, 0x05, 0x06, 0x00, 0x55, 0x1F, 0x02, 0x36, 0x14, 0x00, 0x3B,
		0x5F, 0x0E, 0x1D, 0x0B, 0x27, 0x2D, 0x3E, 0x00, 0x00, 0x5C, 0x47, 0x68, 0x42, 0x53, 0x32, 0x23,
		0x4A, 0x62, 0x4F, 0x00, 0x00, 0x16, 0x39, 0x08, 0x6A, 0x34, 0x10, 0x29, 0x12, 0x1A, 0x4C, 0x18,
	}, {
		0x00, 0x3C, 0x0D, 0x0B, 0x5E, 0x09, 0x2A, 0x31, 0x00, 0x56, 0x11, 0x4D, 0x14, 0x34, 0x3A, 0x44,
		0x24, 0x41, 0x51, 0x28, 0x1E, 0x2F, 0x68, 0x00, 0x5C, 0x49, 0x18, 0x04, 0x37, 0x00, 0x07, 0x6B,
		0x58, 0x46, 0x0F, 0x60, 0x4B, 0x6D, 0x53, 0x20, 0x00, 0x70, 0x62, 0x6F, 0x59, 0x61, 0x6E, 0x54,
		0x4A, 0x19, 0x38, 0x6C, 0x42, 0x52, 0x1F, 0x01, 0x57, 0x12, 0x15, 0x45, 0x3D, 0x0E, 0x5F, 0x32,
		0x4F, 0x36, 0x00, 0x2C, 0x06, 0x00, 0x26, 0x6A, 0x64, 0x5B, 0x48, 0x22, 0x17, 0x3F, 0x1B, 0x03,
		0x66, 0x1D, 0x2E, 0x00, 0x67, 0x00, 0x00, 0x00, 0x65, 0x23, 0x40, 0x1C, 0x50, 0x2D, 0x00, 0x27,
		0x13, 0x16, 0x3E, 0x33, 0x1A, 0x39, 0x43, 0x02, 0x00, 0x63, 0x5A, 0x55, 0x47, 0x10, 0x4C, 0x21,
		0x5D, 0x05, 0x00, 0x08, 0x25, 0x29, 0x30, 0x69, 0x00, 0x4E, 0x35, 0x3B, 0x00, 0x0C, 0x0A, 0x2B,
	},
};

static uint16_t up(uint16_t x, uint16_t taps) {
	return (uint16_t) (x << 1 | __builtin_parity(x & taps));
}
static uint16_t down(uint16_t x, uint16_t taps) {
	return (uint16_t) (x >> 1 | __builtin_parity(x & taps) << 15);
}
static unsigned keyOf(bool second, uint8_t byte) {
	return steps[second][byte & 0x80 ? byte ^ 0xA8 : byte];
}

static uint16_t power094(unsigned key, unsigned bit) {
	static const uint16_t starts[16] = {
		0x5E85, 0xBD0B, 0x2493, 0x17A3, 0x2F47, 0x0005, 0x000B, 0x0017, 0x002F, 0x005E, 0x00BD, 0x017A, 0x02F4, 0x05E8, 0x0BD0, 0x17A1,
	};
	uint16_t x = bit == 16 ? starts[4] ^ starts[5] : starts[bit];
	for (unsigned i = 0; i < key; i++) {
		x = up(x, 0x8016);
	}
	return x;
}
static uint16_t decipher094(uint8_t byte, uint16_t word) {
	unsigned const key = keyOf(false, byte);
	if (!(word & (word - 1))) {
		return power094(key, word ? (unsigned) __builtin_ctz(word) : 16);
	}
	uint16_t plain = 0, x = 0x8010;
	for (unsigned i = 0; i < 16; i++) {
		plain ^= word >> i & 1 ? power094(key, i < 5 ? i : i + 1) : 0;
	}
	for (unsigned i = 0; i < key + 3; i++, x = down(x, 0x002D)) {
		if (x == word) {
			return plain == 1 ? 0 : down(plain, 0x002D);
		}
	}
	return plain;
}

static uint16_t power095(unsigned key, unsigned bit, uint8_t constant) {
	uint16_t x = (uint16_t) (1u << bit % 16);
	for (unsigned i = 0; i < key + (bit == 15 || bit == 16 ? 13 : 14); i++) {
		x = up(x, 0xC100 | constant);
	}
	return x;
}
static uint16_t decipher095(uint8_t byte, uint16_t word, uint8_t constant) {
	unsigned const key = keyOf(true, byte);
	uint16_t const taps = (uint16_t) (0x8201 | constant << 1);
	if (!(word & (word - 1))) {
		return power095(key, word ? (unsigned) __builtin_ctz(word) : 16, constant);
	}
	uint16_t plain = 0, x = 0xC000;
	for (unsigned i = 0; i < 16; i++) {
		plain ^= word >> i & 1 ? power095(key, i < 15 ? i : 16, constant) : 0;
	}
	for (unsigned i = 0; i < key + 13; i++, x = down(x, taps)) {
		if (x == word) {
			return plain == 1 ? 0 : down(plain, taps);
		}
	}
	return plain;
}

// The key's place is made of the address's bits, in another order and some of them turned over
static unsigned placeOf(uint16_t at, const uint8_t* bits, unsigned count, unsigned turned) {
	unsigned place = 0;
	for (unsigned i = 0; i < count; i++) {
		place |= (at >> bits[i] & 1u) << i;
	}
	return place ^ turned;
}

static void keysWrite(struct AtariXga* x, uint32_t at, uint32_t data, uint32_t mask) {
	if (mask & UPPER) {
		x->keys[at >> 1 & 0x7FE] = (uint16_t) (data >> 16);
	}
	if (mask & LOWER) {
		x->keys[(at >> 1 & 0x7FE) + 1] = (uint16_t) data;
	}
}

static uint32_t read094(struct AtariXga* x, uint32_t at, uint32_t mask) {
	static const uint8_t bits[10] = { 4, 2, 8, 3, 1, 6, 7, 5, 9, 10 };
	x->mode = at == 0xFC0 ? RESET_094 : at == 0x10 ? KEYS_094 : at == 0x20 ? DECIPHERS_094 : x->mode;
	uint16_t const from = (uint16_t) (at - 0x400 + (mask & LOWER ? 2 : 0));
	if (x->mode != DECIPHERS_094 || from != x->at) {
		return 0;
	}
	uint32_t const plain = decipher094((uint8_t) x->keys[placeOf(from, bits, 10, 0x099)], x->word);
	return mask & UPPER ? plain << 16 : plain;
}

static uint32_t read095(struct AtariXga* x, uint32_t at, uint32_t mask) {
	switch (at + (mask & LOWER ? 2 : 0)) {
	case 0x020: x->mode = KEYS_095; return 0;
	case 0x042: x->mode = DECIPHERS_095; return 0;
	case 0xC00: x->mode = WORKS_095; return ~0u;
	case 0xFC0: x->mode = ANSWERS_095; return (uint32_t) x->answer << 16;
	default: return 0;
	}
}

uint32_t atariXgaRead(struct AtariXga* x, enum AtariXgaKind kind, uint32_t at, uint32_t mask) {
	return kind == ATARI_XGA_094 ? read094(x, at, mask) : read095(x, at, mask);
}

void atariXgaWrite(struct AtariXga* x, enum AtariXgaKind kind, uint32_t at, uint32_t data, uint32_t mask) {
	static const uint8_t bits[12] = { 8, 2, 7, 1, 4, 5, 3, 6, 9, 10, 11, 12 };
	uint16_t const word = (uint16_t) (mask & LOWER ? data : data >> 16), to = (uint16_t) (at + (mask & LOWER ? 2 : 0));
	if (kind == ATARI_XGA_094) {
		if (x->mode == KEYS_094) {
			keysWrite(x, at, data, mask);
		} else if (x->mode == DECIPHERS_094) {
			x->at = to, x->word = word;
		}
	} else if (x->mode == KEYS_095) {
		keysWrite(x, at, data, mask);
	} else if (x->mode == DECIPHERS_095) {
		x->answer = decipher095((uint8_t) x->keys[placeOf(to, bits, 12, 0x0B3)], word, x->constant);
	}
}

uint32_t atariXgaFeedbackRead(struct AtariXga* x, uint32_t at, uint32_t mask) {
	uint32_t const word = x->feedback[at >> 2 & 63];
	if (x->feedbackAt == (at >> 2 & 63)) {
		x->constant = (uint8_t) (mask & UPPER ? word >> 16 : word);
	}
	return word;
}
void atariXgaFeedbackWrite(struct AtariXga* x, uint32_t at, uint32_t data, uint32_t mask) {
	(void) mask;
	x->feedbackAt = at >> 2 & 63, x->feedback[at >> 2 & 63] = data;
}
