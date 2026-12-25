/* Copyright (c) Couriersud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/bwidow_a.cpp and bzone_a.cpp (BSD-3-Clause). */

#ifndef ARQCADE_ATARIVECTORCIRCUITS_H
#define ARQCADE_ATARIVECTORCIRCUITS_H

#include "../discrete/discrete.h"

#define BZ_INPUT NODE_01            // the tanks' sounds, a bit for each

enum AtariVectorCircuit { CIRCUIT_BWIDOW, CIRCUIT_GRAVITAR, CIRCUIT_TANKS };  // the first two listen to the streams 0 and 1, the tanks' to 0
const struct ArcNodeEntry* atariVectorCircuit(enum AtariVectorCircuit which);

#endif
