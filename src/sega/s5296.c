/* Copyright (c) hap
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/315_5296.cpp (BSD-3-Clause). */

#include "s5296.h"

uint8_t s5296Read(const struct S5296* io, unsigned n, const uint32_t* const in[8]) {
	n &= 0x3F;
	if (n < 8) {
		return io->way >> n & 1 ? io->out[n] : (uint8_t) *in[n];
	}
	switch (n) {
	case 8: return 'S';
	case 9: return 'E';
	case 10: return 'G';
	case 11: return 'A';
	case 12: case 14: return io->count;
	case 13: case 15: return io->way;
	default: return 0xFF;
	}
}

void s5296Write(struct S5296* io, unsigned n, uint8_t data, void (*pins)(unsigned port, uint8_t data)) {
	n &= 0x3F;
	if (n < 8) {
		io->out[n] = data;
		if (io->way >> n & 1) {
			pins(n, data);
		}
	} else if (n == 14) {
		io->count = data;
	} else if (n == 15) {
		uint8_t const change = io->way ^ data;
		io->way = data;
		for (unsigned i = 0; i < 8; i++) {
			if (change >> i & 1) {
				pins(i, data >> i & 1 ? io->out[i] : 0);
			}
		}
	}
}
