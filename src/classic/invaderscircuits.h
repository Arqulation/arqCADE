/* Copyright (c) Nicola Salmoria, Tormod Tjaberg, Mirko Buffoni, Lee Taylor, Valerio Verrando, Zsolt Vasvari, Aaron Giles, Jonathan Gevaryahu, hap, Robbbert,
 *               Derrick Renaud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's midw8080/mw8080bw_a.cpp and 8080bw_a.cpp (BSD-3-Clause). */

// See invaderscircuits.c

#ifndef ARQCADE_INVADERSCIRCUITS_H
#define ARQCADE_INVADERSCIRCUITS_H

#include "../discrete/discrete.h"

enum InvadersCircuit { CIRCUIT_NONE, CIRCUIT_INVADERS, CIRCUIT_BALLBOMB, CIRCUIT_INDIANBT, CIRCUIT_POLARIS, CIRCUIT_SCHASER, CIRCUIT_CANE };

// Their inputs. The last two hear an SN76477 as their stream 0 too.
#define INVADERS_SAUCER_HIT NODE_01
#define INVADERS_FLEET NODE_02
#define INVADERS_BONUS NODE_03
#define INVADERS_HIT NODE_04
#define INVADERS_EXPLODES NODE_05
#define INVADERS_MISSILE NODE_06
#define BALLBOMB_MUSIC_DATA NODE_01
#define INDIANBT_MUSIC_DATA NODE_01
#define POLARIS_MUSIC_DATA NODE_01
#define POLARIS_SX0_EN NODE_02
#define POLARIS_SX1_EN NODE_03
#define POLARIS_SX2_EN NODE_04
#define POLARIS_SX3_EN NODE_05
#define POLARIS_SX5_EN NODE_06
#define POLARIS_SX6_EN NODE_07
#define POLARIS_SX7_EN NODE_08
#define POLARIS_SX9_EN NODE_09
#define POLARIS_SX10_EN NODE_10
#define SCHASER_DOT_EN NODE_01
#define SCHASER_DOT_SEL NODE_02
#define SCHASER_MUSIC_BIT NODE_04
#define SCHASER_SND_EN NODE_05
#define CANE_SND_EN NODE_05
#define CANE_MUSIC_DATA NODE_06
#define CANE_555_EN NODE_16

const struct ArcNodeEntry* invadersCircuit(enum InvadersCircuit of);

#endif
