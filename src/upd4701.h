/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// NEC's uPD4701, which counts what a trackball turns on two axes, 12 bits each, and is read in halves. Here it is told where the ports are once
// a frame.

#ifndef ARQCADE_UPD4701_H
#define ARQCADE_UPD4701_H

#include <stdint.h>

struct Upd4701 {                 // part of a board's state
	uint16_t count[2], start[2]; // across and down: the count, and what it was as it was last reset
	uint16_t last[2];            // the port's value then
};

static inline void upd4701Move(struct Upd4701* u, unsigned axis, uint32_t port) {
	u->count[axis] = (uint16_t) (u->count[axis] + (port & 0xFFF) - u->last[axis]);
	u->last[axis] = port & 0xFFF;
}

static inline void upd4701Reset(struct Upd4701* u, unsigned axis) {
	u->start[axis] = u->count[axis];
}

// half: across low, across high, down low, down high. switches: its three pins for them, a bit each for those that are closed
static inline uint8_t upd4701Read(const struct Upd4701* u, unsigned half, uint8_t switches) {
	unsigned const value = ((unsigned) u->count[half >> 1 & 1] - u->start[half >> 1 & 1]) & 0xFFF;
	return (uint8_t) (half & 1 ? value >> 8 | (switches ? (switches | 8u) << 4 : 0) : value);
}

#endif
