/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segaic16_road.cpp (BSD-3-Clause). */

// The road of Sega's driving games: for each line of the picture a row of a ROM, its place and its colors. One road on the
// boards of plain logic, two in the chip that followed.

#ifndef ARQCADE_S16ROAD_H
#define ARQCADE_S16ROAD_H

#include <stdbool.h>
#include <stdint.h>

enum S16RoadKind { S16_ROAD_HANGON, S16_ROAD_SHARRIER, S16_ROAD_CHIP };
struct S16RoadRom {
	enum S16RoadKind kind;
	uint8_t* dots;          // 512 to a row (malloc)
	uint16_t colors, ground, sky;  // where its colors, those beside it and a plain line's begin
	int left;               // how much further right than Out Run's the chip's picture is
};
struct S16Road {            // part of a board's state
	uint16_t ram[0x800];
	uint16_t shown[0x800];  // the chip: what it draws from, changed for ram as the program reads its control register
	uint8_t control;
};

bool s16RoadLoad(struct S16RoadRom* rom, enum S16RoadKind kind, const uint8_t* data, uint32_t size);  // makes dots
void s16RoadSwap(struct S16Road* r);
// A line's dots of 320, those before the tile layers or those behind: others are left as they are.
void s16RoadLine(const struct S16Road* r, const struct S16RoadRom* rom, unsigned y, bool front, uint16_t* out);

#endif
