/* Copyright (c) Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/deco_ace.cpp (BSD-3-Clause). */

#include "decoace.h"

enum { TOWARDS = 0x20, HOW_FAR = 0x23, MODE = 0x26, ADDS = 0x1000 };  // the registers after those of the levels: of each a red, a green, a blue

static unsigned faded(int color, int towards, int howFar, bool adds) {
	int const c = adds ? color + howFar : (color + (towards - color) * howFar / 255) & 0xFF;
	return (unsigned) (c > 255 ? 255 : c);
}

void decoAceColors(const uint16_t ace[DECO_ACE_WORDS], const uint16_t colors[2 * DECO_ACE_COLORS], uint32_t hues[2 * DECO_ACE_COLORS]) {
	bool const adds = ace[MODE] == ADDS;
	uint8_t red[256], green[256], blue[256];
	for (int i = 0; i < 256; i++) {
		red[i] = (uint8_t) faded(i, ace[TOWARDS] & 0xFF, ace[HOW_FAR] & 0xFF, adds);
		green[i] = (uint8_t) faded(i, ace[TOWARDS + 1] & 0xFF, ace[HOW_FAR + 1] & 0xFF, adds);
		blue[i] = (uint8_t) faded(i, ace[TOWARDS + 2] & 0xFF, ace[HOW_FAR + 2] & 0xFF, adds);
	}
	for (unsigned i = 0; i < DECO_ACE_COLORS; i++) {
		unsigned const b = colors[2 * i] & 0xFF, g = colors[2 * i + 1] >> 8, r = colors[2 * i + 1] & 0xFF;
		hues[i] = (uint32_t) red[r] << 16 | (uint32_t) green[g] << 8 | blue[b];
		hues[DECO_ACE_COLORS + i] = r << 16 | g << 8 | b;
	}
}

unsigned decoAceLevel(const uint16_t ace[DECO_ACE_WORDS], unsigned n) {
	unsigned const kept = ace[n & 31] & 0xFF;
	return kept > 0x20 ? 0x80 : kept == 0x20 ? 0 : 255 - (kept << 3);  // (over 20 are other ways to mix, not all known)
}
