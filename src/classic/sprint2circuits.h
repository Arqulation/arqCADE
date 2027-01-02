/* Copyright (c) Hans Andersson
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/sprint2_a.cpp (BSD-3-Clause). */

// What goes into the sound circuits of sprint2, sprint1 and dominos.

#ifndef ARQCADE_SPRINT2CIRCUITS_H
#define ARQCADE_SPRINT2CIRCUITS_H

#include "../discrete/discrete.h"

enum {
	SPRINT2_SKIDSND1_EN = NODE_01,
	SPRINT2_SKIDSND2_EN = NODE_02,
	SPRINT2_MOTORSND1_DATA = NODE_03,
	SPRINT2_MOTORSND2_DATA = NODE_04,
	SPRINT2_CRASHSND_DATA = NODE_05,
	SPRINT2_ATTRACT_EN = NODE_06,
	SPRINT2_NOISE_RESET = NODE_07,
};
enum {
	DOMINOS_FREQ_DATA = SPRINT2_MOTORSND1_DATA,
	DOMINOS_AMP_DATA = SPRINT2_CRASHSND_DATA,
	DOMINOS_TUMBLE_EN = SPRINT2_SKIDSND1_EN,
	DOMINOS_ATTRACT_EN = SPRINT2_ATTRACT_EN,
};

const struct ArcNodeEntry* sprint2Circuit(void);  // two outputs: left and right
const struct ArcNodeEntry* sprint1Circuit(void);
const struct ArcNodeEntry* dominosCircuit(void);

#endif
