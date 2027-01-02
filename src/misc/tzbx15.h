/* Copyright (c) Bryan McPhail, Angelo Salese
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tatsumi/tzbx15_sprites.cpp (BSD-3-Clause). */

// Tatsumi's TZB215 and TZB315: objects out of lists in ROM, each a pile of rows of 8 by 8 tiles that all shrink alike. The end of the same ROMs says which
// of 256 colors each dot of each of their sets has; the last of those is a shadow on what is behind.

#ifndef ARQCADE_TZBX15_H
#define ARQCADE_TZBX15_H

#include <stdbool.h>
#include <stdint.h>

struct Tzbx15 {
	const uint8_t* rom[2];       // for the even rows' lists and tiles, and for the odd ones'
	uint32_t size;               // of each
	uint32_t sets;               // the bytes at the end of each that are the colors' sets
};
struct Tzbx15Screen {
	int width, height;
	uint32_t* picture;
	uint8_t* shadow;             // 1 where the last object is a shadow
};

// What the 800h words of a list say, drawn on the picture with the 256 colors, or on `shadow` with colors NULL
void tzbx15Draw(const struct Tzbx15* t, const struct Tzbx15Screen* s, const uint16_t* list, const uint32_t* colors);
// Where there is a shadow, or with `other` where there is none, the picture gets darker.
void tzbx15Shade(const struct Tzbx15Screen* s, bool other);

#endif
