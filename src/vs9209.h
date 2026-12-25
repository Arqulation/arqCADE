/* Copyright (c) AJR
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's vsystem/vs9209.cpp (BSD-3-Clause). */

// Video System's VS9209: eight ports of eight bits (the last has four), each bit of which is an input or an output

#ifndef ARQCADE_VS9209_H
#define ARQCADE_VS9209_H

#include <stdint.h>

struct Vs9209 {              // part of a board's state
	uint8_t latch[8], outputs[8];
};
// pins: what the board has at that port's inputs
static inline uint8_t vs9209Read(const struct Vs9209* v, unsigned port, uint8_t pins) {
	uint8_t const own = port == 7 ? 0x0F : 0xFF;
	return (uint8_t) ((pins & ~v->outputs[port] & own) | (v->latch[port] & v->outputs[port]));
}
static inline void vs9209Write(struct Vs9209* v, unsigned at, uint8_t data) {  // at: from 8 on, which bits are outputs
	data &= (at & 7) == 7 ? 0x0F : 0xFF;
	(at & 8 ? v->outputs : v->latch)[at & 7] = data;
}

#endif
