/* Copyright (c) Angelo Salese, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's jaleco/ms1_gatearray.cpp (BSD-3-Clause). */

#include "jalgate.h"

#include <string.h>

static const uint8_t crossings[JAL_KINDS][4][16] = {
	[JAL_D65006] = { { 13, 14, 15, 0, 1, 8, 9, 10, 11, 12, 5, 6, 7, 2, 3, 4 }, { 15, 13, 11, 9, 7, 5, 3, 1, 14, 12, 10, 8, 6, 4, 2, 0 },
		{ 0, 1, 2, 3, 4, 5, 6, 7, 11, 10, 9, 8, 15, 14, 13, 12 } },
	[JAL_GS88000] = { { 13, 14, 15, 0, 10, 9, 8, 1, 6, 5, 12, 11, 7, 2, 3, 4 }, { 15, 13, 11, 9, 7, 5, 3, 1, 8, 10, 12, 14, 0, 2, 4, 6 },
		{ 4, 5, 6, 7, 0, 1, 2, 3, 11, 10, 9, 8, 15, 14, 13, 12 } },
	[JAL_UNKNOWN] = { { 13, 0, 10, 9, 6, 14, 11, 15, 5, 12, 7, 2, 3, 8, 1, 4 }, { 4, 5, 6, 7, 0, 1, 2, 3, 11, 10, 9, 8, 15, 14, 13, 12 },
		{ 15, 13, 11, 9, 12, 14, 0, 7, 5, 3, 1, 8, 10, 2, 4, 6 }, { 4, 5, 1, 2, 14, 13, 3, 11, 10, 9, 6, 7, 0, 8, 15, 12 } },
};
static const uint16_t sequences[JAL_KINDS][5] = {  // the four words that it waits for, and its answer
	[JAL_D65006] = { 0x0000, 0x0055, 0x00AA, 0x00FF, 0x835D }, [JAL_GS88000] = { 0x00FF, 0x0055, 0x00AA, 0x0000, 0x889E },
};

static uint16_t swapped(unsigned word, const uint8_t* order) {
	unsigned out = 0;
	for (unsigned i = 0; i < 16; i++) {
		out = out << 1 | (word >> order[i] & 1);
	}
	return (uint16_t) out;
}

void jalUncross(enum JalGateKind kind, uint16_t* program, uint32_t size) {
	static const uint8_t parts[5][2] = { { 0, 1 }, { 2, 2 }, { 0, 1 }, { 1, 1 }, { 2, 2 } }, others[5][2] = { { 0, 1 }, { 2, 3 }, { 0, 1 }, { 1, 1 }, { 3, 3 } };
	uint32_t const words = (size < JAL_GATED ? size : JAL_GATED) / 2;
	for (uint32_t i = 0; kind != JAL_PLAIN && i < words; i++) {
		unsigned const part = i >> 14 < 4 ? i >> 14 : 4, all = (i & 0x124) == 0x124;
		program[i] = swapped(program[i], crossings[kind][(kind == JAL_UNKNOWN ? others : parts)[part][all]]);
	}
}

uint32_t jalGatePlace(const struct JalGate* g) {
	return (uint32_t) (g->words[4] << 6) & 0x3FFC0;
}

bool jalGateWrite(struct JalGate* g, enum JalGateKind kind, uint32_t address, uint16_t data, uint16_t mask) {
	const uint16_t* const wanted = sequences[kind];
	unsigned const at = address >> 1 & (JAL_GATE_WORDS - 1);
	bool const before = g->answers;
	if (!wanted[4]) {
		return false;
	}
	g->words[at] = (uint16_t) ((g->words[at] & ~mask) | (data & mask));
	g->answers = at == 4 && !memcmp(g->words, wanted, 4 * sizeof(wanted[0]));
	return before || g->answers;
}

bool jalGateRead(const struct JalGate* g, enum JalGateKind kind, uint32_t address, uint16_t* data) {
	if (!g->answers || address >= JAL_GATED || (address & 0x3FFC0) != jalGatePlace(g)) {
		return false;
	}
	*data = sequences[kind][4];
	return true;
}
