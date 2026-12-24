/* Copyright (c) Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/deco_ace.cpp (BSD-3-Clause). */

// Data East's chip 99, "ACE", between the colors and the screen: it fades them, and says how much of what is behind some of the dots shows
// through them.

#ifndef ARQCADE_DECOACE_H
#define ARQCADE_DECOACE_H

#include <stdbool.h>
#include <stdint.h>

enum { DECO_ACE_WORDS = 0x28, DECO_ACE_COLORS = 0x800 };
// The colors as they are, a word with a blue and one with a green and a red each, into twice as many: first faded, then as they were
void decoAceColors(const uint16_t ace[DECO_ACE_WORDS], const uint16_t colors[2 * DECO_ACE_COLORS], uint32_t hues[2 * DECO_ACE_COLORS]);
unsigned decoAceLevel(const uint16_t ace[DECO_ACE_WORDS], unsigned n);  // of 256, how much of the dot itself is seen: register n's
static inline uint32_t decoBlend(uint32_t under, uint32_t over, unsigned level) {
	uint32_t const outer = ((over & 0xFF00FF) * level + (under & 0xFF00FF) * (256 - level)) >> 8 & 0xFF00FF;
	return outer | (((over & 0xFF00) * level + (under & 0xFF00) * (256 - level)) >> 8 & 0xFF00);
}

#endif
