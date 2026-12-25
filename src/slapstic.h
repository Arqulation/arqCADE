/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/slapstic.cpp (BSD-3-Clause). */

// Atari's SLAPSTIC: a chip that sees every address of the program's and picks one of four banks of ROM by the order in which some of them come.
// There were eighteen of them, which differ in the addresses.

#ifndef ARQCADE_SLAPSTIC_H
#define ARQCADE_SLAPSTIC_H

#include <stdbool.h>
#include <stdint.h>

struct SlapsticWiring {
	unsigned chip;                 // 101 to 118
	uint32_t start, end, mirror;   // where its ROM is
	bool isWide;                   // on a bus of 16 bits
};
struct Slapstic {                  // part of a board's state
	uint8_t state, bank, loaded, spare[5];
};

bool slapsticKnown(unsigned chip);
void slapsticReset(struct Slapstic* s, const struct SlapsticWiring* w);
// What the processor reads or writes, in its order; says whether the bank is another now. An address outside of its ROM matters only while
// slapsticListens says so.
bool slapsticSee(struct Slapstic* s, const struct SlapsticWiring* w, uint32_t address);
bool slapsticListens(const struct Slapstic* s, const struct SlapsticWiring* w);
void slapsticLoaded(struct Slapstic* s);

#endif
