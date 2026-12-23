/* Copyright (c) Aaron Giles, Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segas16a.cpp (BSD-3-Clause). */

// A wheel and a pedal that are read by switches along their way, one closed at a time

#ifndef ARQCADE_S16PORTS_H
#define ARQCADE_S16PORTS_H

#include <stdint.h>

// The wheel's sixteen places from one end: eight on this port, eight on the other
static inline uint8_t s16Wheel(uint32_t wheel, unsigned other) {
	unsigned const at = wheel >> 4 & 15;
	return (uint8_t) ~(at >> 3 != other ? 0 : other ? 1u << (at & 7) : 0x80u >> at);
}
// The pedal's three, in the port's lowest bits; the rest of it as it is
static inline uint8_t s16Pedal(uint32_t pedal, uint8_t rest) {
	return (uint8_t) ((rest & 0xF8) | (7 & ~((1u << (pedal >> 6 & 3)) >> 1)));
}

#endif
