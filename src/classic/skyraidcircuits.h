/* Copyright (c) Derrick Renaud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/skyraid_a.cpp (BSD-3-Clause). */

// What goes into skyraid's sound circuit.

#ifndef ARQCADE_SKYRAIDCIRCUITS_H
#define ARQCADE_SKYRAIDCIRCUITS_H

#include "../discrete/discrete.h"

enum {
	SKYRAID_PLANE_SWEEP_EN = NODE_01,
	SKYRAID_MISSILE_EN = NODE_02,
	SKYRAID_EXPLOSION_EN = NODE_03,
	SKYRAID_PLANE_ON_EN = NODE_04,
	SKYRAID_ATTRACT_EN = NODE_05,
};
#define SKYRAID_PLANE_ON__IC_E8 SKYRAID_PLANE_ON_EN

const struct ArcNodeEntry* skyraidCircuit(void);

#endif
