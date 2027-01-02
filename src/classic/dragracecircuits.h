/* Copyright (c) Derrick Renaud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/dragrace_a.cpp (BSD-3-Clause). */

// What goes into dragrace's sound circuit.

#ifndef ARQCADE_DRAGRACECIRCUITS_H
#define ARQCADE_DRAGRACECIRCUITS_H

#include "../discrete/discrete.h"

enum {
	DRAGRACE_SCREECH1_EN = NODE_01,
	DRAGRACE_SCREECH2_EN = NODE_02,
	DRAGRACE_LOTONE_EN = NODE_03,
	DRAGRACE_HITONE_EN = NODE_04,
	DRAGRACE_EXPLODE1_EN = NODE_05,
	DRAGRACE_EXPLODE2_EN = NODE_06,
	DRAGRACE_MOTOR1_DATA = NODE_07,
	DRAGRACE_MOTOR2_DATA = NODE_08,
	DRAGRACE_MOTOR1_EN = NODE_80,
	DRAGRACE_MOTOR2_EN = NODE_81,
	DRAGRACE_KLEXPL1_EN = NODE_82,
	DRAGRACE_KLEXPL2_EN = NODE_83,
	DRAGRACE_ATTRACT_EN = NODE_09,
};

const struct ArcNodeEntry* dragraceCircuit(void);  // two outputs: left and right

#endif
