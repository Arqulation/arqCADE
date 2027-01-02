/* Copyright (c) Derrick Renaud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/videopin_a.cpp (BSD-3-Clause). */

// What goes into videopin's sound circuit.

#ifndef ARQCADE_VIDEOPINCIRCUITS_H
#define ARQCADE_VIDEOPINCIRCUITS_H

#include "../discrete/discrete.h"

enum {
	VIDEOPIN_OCTAVE_DATA = NODE_01,
	VIDEOPIN_NOTE_DATA = NODE_02,
	VIDEOPIN_BELL_EN = NODE_03,
	VIDEOPIN_BONG_EN = NODE_04,
	VIDEOPIN_ATTRACT_EN = NODE_05,
	VIDEOPIN_VOL_DATA = NODE_06,
};

const struct ArcNodeEntry* videopinCircuit(void);

#endif
