/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "orca.h"
#include "../konami/layers.h"
#include "../konami/small.h"

enum { COLORS = 256, BLOCK = 16 };

uint16_t orcaPens[ORCA_SETS][4], orcaSpritePens[ORCA_SETS][4];

void orcaPensSet(void) {
	for (unsigned i = 0; i < ORCA_SETS * 4; i++) {
		orcaPens[i / 4][i % 4] = (uint16_t) i, orcaSpritePens[i / 4][i % 4] = i % 4 ? (uint16_t) i : ARC_CLEAR;
	}
}

// Dots are kept in blocks of 16 x 16, or 8 x 16 where a tile is that narrow, each of which is made of cells of 8 x 8.
bool orcaTiles(struct ArcTiles* t, const char* tag, uint32_t from, uint32_t count, unsigned width, unsigned height, uint32_t apart, bool turned) {
	const struct ArcMemory* const rom = arcMemory(tag);
	unsigned const bits = apart ? 1 : 2, cell = 64 * bits, narrow = width < BLOCK ? width : BLOCK, row = narrow / 8 * cell;
	unsigned const across = width > BLOCK ? width / BLOCK : 1;
	struct ArcLayout layout = { .width = (uint8_t) width, .height = (uint8_t) height, .planes = 2, .step = width * height * bits,
		.plane = { 0, apart ? apart * 8 : 4 } };
	if (!rom || from >= rom->size || from + apart >= rom->size) {
		return false;
	}
	struct ArcMemory part = *rom;
	part.data = rom->data + from, part.size = rom->size - from;
	layout.count = count ? count : (uint32_t) ((part.size - apart) * 8 / layout.step);
	if (((uint64_t) layout.count * layout.step + (uint64_t) apart * 8) > (uint64_t) part.size * 8) {
		return false;
	}
	if (turned) {
		uint32_t const first = layout.plane[0];
		layout.plane[0] = layout.plane[1], layout.plane[1] = first;
	}
	for (unsigned i = 0; i < width; i++) {
		unsigned const in = i % BLOCK, group = apart ? 8 : 4;
		layout.x[i] = in % group + in / group * 64 + i / BLOCK * 2 * row;
	}
	for (unsigned i = 0; i < height; i++) {
		layout.y[i] = i % 8 * 8 + i % BLOCK / 8 * row + i / BLOCK * across * 2 * row;
	}
	return arcTilesLoad(t, &part, &layout);
}

bool orcaColors(void) {
	const struct ArcMemory* const proms = arcMemory("proms");
	uint8_t both[COLORS];
	if (!proms || proms->size < 2 * COLORS) {
		return false;
	}
	for (unsigned i = 0; i < COLORS; i++) {
		both[i] = (uint8_t) ((proms->data[i] & 15) | proms->data[COLORS + i] << 4);
	}
	smallColorsRound(both, COLORS, arcMameLike);  // (MAME gives blue the weights that the upper two of three resistors have)
	return true;
}

void orcaColors444(const uint8_t* proms) {
	static uint8_t const weights[4] = { 0x0E, 0x1F, 0x43, 0x8F };
	for (unsigned i = 0; i < COLORS; i++) {
		uint32_t color = 0;
		for (unsigned part = 0; part < 3; part++) {
			uint32_t level = 0;
			for (unsigned bit = 0; bit < 4; bit++) {
				level += proms[part * COLORS + i] >> bit & 1 ? weights[bit] : 0;
			}
			color = color << 8 | level;
		}
		smallHw.colors[i] = color;
	}
}
