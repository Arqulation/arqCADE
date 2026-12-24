/* Copyright (c) Couriersud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's nintendo/dkong_a.cpp (BSD-3-Clause). */

// See dkongcircuits.c

#ifndef ARQCADE_DKONGCIRCUITS_H
#define ARQCADE_DKONGCIRCUITS_H

#include "../discrete/discrete.h"

enum DkongCircuit { CIRCUIT_DKONG, CIRCUIT_RADARSCP, CIRCUIT_DKONGJR };
// What they hear of the latches: the bits of one at 6H, one of another at 5H, and the notes with the line that lets them fade
#define DS_SOUND0_INV NODE_01
#define DS_SOUND1_INV NODE_02
#define DS_SOUND2_INV NODE_03
#define DS_SOUND6_INV NODE_04
#define DS_SOUND7_INV NODE_05
#define DS_SOUND9_INV NODE_06
#define DS_DAC NODE_07
#define DS_DISCHARGE_INV NODE_08

const struct ArcNodeEntry* dkongCircuit(enum DkongCircuit of);

#endif
