/* Copyright (c) Nicola Salmoria, Frank Palazzolo, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's universal/ladybug.cpp, sraider.cpp, zerohour.cpp and zerohour_stars.cpp (BSD-3-Clause). */

#include "universal.h"

#include <string.h>

uint16_t universalPens[UNIVERSAL_LETTERS][4], universalSpritePens[UNIVERSAL_SPRITES][4];

enum { HALVES = 2, MOST = 256, SECOND = 0x1FC71 };   // what the register holds where the second half begins
static struct {
	struct Star {
		uint16_t at;
		uint16_t color;
	} star[HALVES][MOST];
	unsigned count[HALVES];
} sky;

bool universalBlank(void) {
	unsigned const line = smallLine();
	return line < UNIVERSAL_FIRST || line >= UNIVERSAL_BLANK;
}

// --- Colors ---

static uint8_t reversed(unsigned four) {
	return (uint8_t) ((four & 1) << 3 | (four & 2) << 1 | (four & 4) >> 1 | (four & 8) >> 3);
}

bool universalColors(const struct UniversalColors* c) {
	static const struct ArcWire wire = { 2, { 470, 220 }, 470, 0 };
	static uint8_t const round[4] = { 0, 0x47, 0x97, 0xDE };
	const struct ArcMemory* const proms = arcMemory("proms");
	uint8_t levels[1][256];
	if (!proms || proms->size < 2 * UNIVERSAL_COLORS) {
		return false;
	}
	arcWires(&wire, 1, levels);
	for (unsigned i = 0; i < UNIVERSAL_COLORS; i++) {
		uint8_t const byte = c->low ? (uint8_t) ~proms->data[i] : proms->data[i];
		uint32_t color = 0;
		for (unsigned part = 0; part < 3; part++) {
			unsigned const n = (byte >> c->bits[part][0] & 1u) | (byte >> c->bits[part][1] & 1u) << 1;
			color = color << 8 | (c->measured ? round[n] : levels[0][n]);
		}
		smallHw.colors[i] = color;
	}
	for (unsigned i = 0; i < 4 * UNIVERSAL_LETTERS; i++) {
		unsigned const dot = i & 3, set = i >> 2;
		uint8_t const both = proms->data[UNIVERSAL_COLORS + i];
		universalPens[set][dot] = dot ? (uint16_t) (dot << 3 | set) : ARC_CLEAR;
		universalSpritePens[set][dot] = dot ? reversed(both & 15) : ARC_CLEAR;
		universalSpritePens[UNIVERSAL_LETTERS + set][dot] = dot ? reversed(both >> 4) : ARC_CLEAR;
	}
	return true;
}

// --- Stars ---

static void half(unsigned which, uint32_t state) {
	sky.count[which] = 0;
	for (uint32_t at = 0; at < 0x10000; at++) {
		uint32_t const fed = (~state >> 16 & 1) ^ (state >> 5 & 1);
		if ((state & 0xFF) == 0xFF && !fed && sky.count[which] < MOST) {
			sky.star[which][sky.count[which]++] = (struct Star) { (uint16_t) at, (uint16_t) (UNIVERSAL_STARS + (state >> 9 & 31)) };
		}
		state = (state << 1 & 0x1FFFE) | fed;
	}
}

void universalStarsLoad(void) {
	half(0, 0);
	half(1, SECOND);
	for (unsigned i = 0; i < 32; i++) {
		unsigned const red = i & 1 ? 0x97 : 0, green = (i & 4 ? 0x47 : 0) + (i & 2 ? 0x97 : 0), blue = (i & 16 ? 0x47 : 0) + (i & 8 ? 0x97 : 0);
		smallHw.colors[UNIVERSAL_STARS + i] = red << 16 | green << 8 | blue;
	}
}

void universalStarsOn(struct UniversalStars* s, bool on) {
	if (on && !s->on) {
		s->place = 0;
	}
	s->on = on;
}

void universalStarsNext(struct UniversalStars* s) {
	if (!s->on) {
		return;
	}
	s->second ^= 1;
	if (!s->second) {
		s->place = (uint16_t) (s->place + 2 * s->speed - 9);
	}
}

// (They don't turn with the picture, whose places are from the other side then.)
void universalStarsShow(const struct UniversalStars* s, struct KonamiPicture* p, bool every, int right) {
	struct KonamiClip const c = konamiClip(p);
	unsigned const which = s->second & 1;
	for (unsigned i = 0; s->on && i < sky.count[which]; i++) {
		unsigned const at = (s->place + sky.star[which][i].at) & 0xFFFF, across = at & 0xFF, down = at >> 8;
		int const x = smallHw.turnX ? UNIVERSAL_RIGHT - (int) across : (int) across, y = smallHw.turnY ? UNIVERSAL_BOTTOM - (int) down : (int) down;
		bool const odd = (across + 8) >> 4 & 1;
		if (odd == (every || (down & 1)) && x <= right && x >= c.left && x < c.right && y >= c.top && y < c.bottom) {
			p->dots[(y - p->top) * p->width + x - p->left] = sky.star[which][i].color;
		}
	}
}
