/* Copyright (c) Nicola Salmoria, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause
 * Ported from MAME (src/devices/machine/segacrp2_device.cpp, BSD-3-Clause) */

#include "segacrp2.h"

// By address bits 14, 12, 9, 6, 3 and 0: which way round bits 6, 4, 2 and 0 are, and which of them are turned over; for
// an opcode and for data. The turning goes by a run of twenty, from the start again in the second half.
static const uint8_t turned[20] = { 0x04, 0x54, 0x51, 0x15, 0x40, 0x44, 0x01, 0x51, 0x55, 0x10, 0x44, 0x41, 0x05, 0x55, 0x50, 0x14, 0x41, 0x45, 0x00, 0x50 };
static const uint8_t turnedOn[4] = { 0x54, 0x11, 0x45, 0x40 };
static const uint8_t ways[128] = {
	0, 0, 0, 0, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 4, 5, 5, 5, 5, 5, 6, 6, 6, 6, 6, 7, 7, 7, 7, 7, 8, 8, 8, 8,
	9, 9, 9, 9, 9, 10, 10, 10, 10, 10, 11, 11, 11, 11, 11, 12, 12, 12, 12, 12, 13, 13,
	8, 8, 8, 8, 9, 9, 9, 9, 9, 10, 10, 10, 10, 10, 11, 11, 11, 11, 12, 12, 12, 12, 12, 13, 13, 13, 13, 13, 14, 14, 14, 14, 14, 15, 15, 15, 15, 15,
	16, 16, 16, 16, 17, 17, 17, 17, 17, 18, 18, 18, 18, 18, 19, 19, 19, 19, 19, 20, 20, 20, 20, 20, 21, 21,
};
static const uint8_t orders[24][4] = {
	{ 6, 4, 2, 0 }, { 4, 6, 2, 0 }, { 2, 4, 6, 0 }, { 0, 4, 2, 6 }, { 6, 2, 4, 0 }, { 6, 0, 2, 4 }, { 6, 4, 0, 2 }, { 2, 6, 4, 0 },
	{ 4, 2, 6, 0 }, { 4, 6, 0, 2 }, { 6, 0, 4, 2 }, { 0, 6, 4, 2 }, { 4, 0, 6, 2 }, { 0, 4, 6, 2 }, { 6, 2, 0, 4 }, { 2, 6, 0, 4 },
	{ 0, 6, 2, 4 }, { 2, 0, 6, 4 }, { 0, 2, 6, 4 }, { 4, 2, 0, 6 }, { 2, 4, 0, 6 }, { 4, 0, 2, 6 }, { 2, 0, 4, 6 }, { 0, 2, 4, 6 },
};

static uint8_t one(uint8_t from, unsigned n) {
	const uint8_t* const o = orders[ways[n]];
	unsigned const step = (n & 63) % 24;
	uint8_t const over = step < 20 ? turned[step] : turnedOn[step - 20];
	return (uint8_t) (((from & 0xAA) | (from >> o[0] & 1) << 6 | (from >> o[1] & 1) << 4 | (from >> o[2] & 1) << 2 | (from >> o[3] & 1)) ^ over);
}

void segacrp2Decrypt(uint8_t* rom, uint8_t* opcodes) {
	for (unsigned a = 0; a < 0x8000; a++) {
		unsigned const n = (a >> 14 & 1) << 6 | (a >> 12 & 1) << 5 | (a >> 9 & 1) << 4 | (a >> 6 & 1) << 3 | (a >> 3 & 1) << 2 | (a & 1) << 1;
		uint8_t const from = rom[a];
		opcodes[a] = one(from, n);
		rom[a] = one(from, n + 1);
	}
}
