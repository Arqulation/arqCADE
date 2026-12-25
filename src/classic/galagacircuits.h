/* Copyright (c) Derrick Renaud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/galaga_a.cpp (BSD-3-Clause). */

// What makes sounds of the numbers that Namco's 54XX and 52XX give (see galagacircuits.c)

#ifndef ARQCADE_GALAGACIRCUITS_H
#define ARQCADE_GALAGACIRCUITS_H

#include "../discrete/discrete.h"

#define NAMCO_54XX_DATA NODE_01  // the first of its three
#define NAMCO_52XX_DATA NODE_04

const struct ArcNodeEntry* galagaCircuit(bool speech);  // with the 52XX's part, or without

#endif
