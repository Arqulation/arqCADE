/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Colors out of three PROMs of four bits, red, green and blue, whose outputs go through resistors of 1,000, 470, 220 and 100 ohms.

#ifndef ARQCADE_IREM_PROMHUE_H
#define ARQCADE_IREM_PROMHUE_H

#include <stdint.h>

static inline uint32_t promLevel(unsigned four) {
	return (four & 1) * 0x0E + (four >> 1 & 1) * 0x1F + (four >> 2 & 1) * 0x43 + (four >> 3 & 1) * 0x8F;
}

static inline uint32_t promHue(const uint8_t* proms, unsigned each, unsigned color) {  // each: the bytes of one PROM
	return promLevel(proms[color]) << 16 | promLevel(proms[each + color]) << 8 | promLevel(proms[2 * each + color]);
}

#endif
