/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Sony's CXD1095: four ports of eight lines and one of four, each half of a port made an input or an output by two registers

#ifndef ARQCADE_CXD1095_H
#define ARQCADE_CXD1095_H

#include <stdint.h>

enum { CXD1095_PORTS = 5 };
struct Cxd1095 {                    // part of a board's state
	uint8_t latch[CXD1095_PORTS];
	uint8_t outs[CXD1095_PORTS];    // which lines are outputs
	uint8_t spare[6];
};
static inline uint8_t cxd1095Read(const struct Cxd1095* c, unsigned n, uint8_t outside) {  // outside: what drives port n's lines
	return n < CXD1095_PORTS ? (uint8_t) ((outside & ~c->outs[n]) | (c->latch[n] & c->outs[n])) : 0;
}
static inline void cxd1095Write(struct Cxd1095* c, unsigned n, uint8_t data) {
	if (n < CXD1095_PORTS) {
		c->latch[n] = data;
	} else if (n == 6) {
		for (unsigned p = 0; p < 4; p++) {
			c->outs[p] = (uint8_t) ((data >> 2 * p & 1 ? 0 : 0x0F) | (data >> 2 * p & 2 ? 0 : 0xF0));
		}
	} else if (n == 7) {
		c->outs[4] = ~data & 0x0F;
	}
}
static inline uint8_t cxd1095Pins(const struct Cxd1095* c, unsigned n) {  // its outputs, 0 for an input
	return c->latch[n] & c->outs[n];
}

#endif
