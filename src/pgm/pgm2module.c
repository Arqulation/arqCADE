/* Copyright (c) David Haywood, Xing Xing, Andreas Naive
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's igs/pgm2.cpp (BSD-3-Clause). */

#include "pgm2module.h"

#include <stddef.h>
#include <string.h>

enum { ORDER_BITS = 80, ALL_BITS = 152, ORDER_HELLO = 0x0D, ORDER_KEY = 0x25, SUMS_ON = 0x00C2, LAST_SUM = 4 };

// (Of the newest and the oldest the key isn't known: these are answers that their programs take too.)
static const struct Pgm2ModuleKey keys[] = {
	{ "kov3_104", { 0x40, 0xAC, 0x30, 0x00, 0x47, 0x49, 0x00, 0x00 }, { 0xEB, 0x7D, 0x8D, 0x90, 0x2C, 0xF4, 0x09, 0x82 }, 0x18EC71, 0xB89D },
	{ "kov3_102", { 0x49, 0xAC, 0xB0, 0xEC, 0x47, 0x49, 0x95, 0x38 }, { 0x09, 0xBD, 0xF1, 0x31, 0xE6, 0xF0, 0x65, 0x2B }, 0x021D37, 0x81D0 },
	{ "kov3_101", { 0xC1, 0x2C, 0xC1, 0xE5, 0x3C, 0xC1, 0x59, 0x9E }, { 0xF2, 0xB2, 0xF0, 0x89, 0x37, 0xF2, 0xC7, 0x0B }, 0x000000, 0xFFFF },
	{ "kov3_100", { 0x40, 0xAC, 0x30, 0x00, 0x47, 0x49, 0x00, 0x00 }, { 0x96, 0xF0, 0x91, 0xE1, 0xB3, 0xF1, 0xEF, 0x90 }, 0x3E8AA8, 0xC530 },
};

const struct Pgm2ModuleKey* pgm2ModuleKey(const char* init) {
	for (unsigned i = 0; i < sizeof(keys) / sizeof(*keys); i++) {
		if (!strcmp(keys[i].init, init)) {
			return &keys[i];
		}
	}
	return NULL;
}

void pgm2ModulePower(struct Pgm2Module* m) {
	memset(m, 0, sizeof(*m));
	m->bits = ALL_BITS - 1;  // (the lines fall once while the program sets them up)
}

static void answer(struct Pgm2Module* m, const struct Pgm2ModuleKey* k) {
	switch (m->got[0]) {
	case ORDER_HELLO:
		memset(m->answer, 0xA3, 4), memset(m->answer + 4, 0x6D, 4);
		break;
	case ORDER_KEY:
		for (unsigned i = 0; i < 8; i++) {
			m->answer[i] = k->key[i ^ 3] ^ m->got[i + 1];
		}
		break;
	default:
		break;
	}
	m->answer[8] = 0;
	for (unsigned i = 0; i < 8; i++) {
		m->answer[8] = (uint8_t) (m->answer[8] + m->answer[i]);
	}
}

// A bit goes over with each falling edge of the clock, the highest of a byte first.
void pgm2ModuleLines(struct Pgm2Module* m, const struct Pgm2ModuleKey* k, bool data, bool clock) {
	bool const falls = m->clock && !clock;
	m->clock = clock;
	if (!falls) {
		return;
	}
	unsigned const shift = ~m->bits & 7u;
	if (m->bits < ORDER_BITS) {
		uint8_t* const byte = &m->got[m->bits / 8];
		*byte = (uint8_t) ((*byte & ~(1u << shift)) | (unsigned) data << shift);
		if (++m->bits == ORDER_BITS) {
			answer(m, k);
		}
	} else {
		m->out = m->answer[(m->bits - ORDER_BITS) / 8] >> shift & 1;
		m->bits = m->bits + 1 < ALL_BITS ? (uint8_t) (m->bits + 1) : 0;
	}
}

// (The addresses that it writes to have parts of the key too; which of them the chip looks at isn't known.)
void pgm2ModuleWrite(struct Pgm2Module* m, const struct Pgm2ModuleKey* k, uint16_t data) {
	if (data == (uint16_t) ((k->key[0] | (uint32_t) k->key[1] << 8 | (uint32_t) k->key[2] << 16) >> 6)) {
		m->open = 1;
	} else if (data == SUMS_ON) {
		m->sums = 1;
	}
}

uint16_t pgm2ModuleSum(struct Pgm2Module* m, const struct Pgm2ModuleKey* k, unsigned word) {
	unsigned const at = ((word - 1) * 2 ^ 2) & 7;
	m->sums = word != LAST_SUM;
	return (uint16_t) ((k->sum[at] ^ k->key[at]) | (k->sum[at + 1] ^ k->key[at + 1]) << 8);
}

// Each is what the bytes of a quarter of the ROM add up to, in the order in which the program in the processor asks for them.
void pgm2ModuleSums(struct Pgm2ModuleKey* k, const uint8_t* rom, uint32_t size) {
	static const uint8_t places[4] = { 2, 6, 0, 4 };
	for (unsigned quarter = 0; quarter < 4; quarter++) {
		unsigned sum = 0;
		for (uint32_t i = 0; i < size / 4; i++) {
			sum += rom[quarter * (size / 4) + i];
		}
		k->sum[places[quarter]] = (uint8_t) sum, k->sum[places[quarter] + 1] = (uint8_t) (sum >> 8);
	}
}

void pgm2ModuleOpen(const struct Pgm2ModuleKey* k, const uint8_t* from, uint8_t* to, uint32_t size) {
	for (uint32_t i = 0; i + 1 < size; i += 2) {
		uint32_t const at = (i ^ k->address * 2) & (size - 1);
		to[i] = from[at] ^ (uint8_t) k->data, to[i + 1] = from[at + 1] ^ (uint8_t) (k->data >> 8);
	}
}

void pgm2ModuleLoaded(struct Pgm2Module* m) {
	m->bits = m->bits < ALL_BITS ? m->bits : 0;
}
