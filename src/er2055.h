/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's machine/er2055.cpp (BSD-3-Clause). */

// GI's ER2055: 64 bytes that stay without power (EAROM). Which byte, what goes into it and what to do are on its lines; a falling clock does it.

#ifndef ARQCADE_ER2055_H
#define ARQCADE_ER2055_H

#include <stdbool.h>
#include <stdint.h>

enum { ER2055_SIZE = 64 };
struct Er2055 {                // part of a board's state; what stays is the board's to keep (arcKept)
	uint8_t bytes[ER2055_SIZE];
	uint8_t lines, address, data, spare;
};

void er2055Blank(struct Er2055* e);  // as new: all bits are ones
void er2055Power(struct Er2055* e);  // (its bytes stay)
void er2055Address(struct Er2055* e, uint8_t address);
void er2055Data(struct Er2055* e, uint8_t data);
void er2055Control(struct Er2055* e, bool select1, bool select2, bool c1, bool c2);
void er2055Clock(struct Er2055* e, bool on);
uint8_t er2055Read(const struct Er2055* e);
void er2055Loaded(struct Er2055* e);

#endif
