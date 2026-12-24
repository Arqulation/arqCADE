/* Copyright (c) K.Wilkins, Brad Oliver, Bernd Wiebelt, Allard van der Bas
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/asteroid_a.cpp and asteroid.cpp (BSD-3-Clause). */

#ifndef ARQCADE_ASTEROIDCIRCUITS_H
#define ARQCADE_ASTEROIDCIRCUITS_H

#include "../discrete/discrete.h"

#define ASTEROID_SAUCER_SND_EN NODE_01
#define ASTEROID_SAUCER_FIRE_EN NODE_02
#define ASTEROID_SAUCER_SEL NODE_03
#define ASTEROID_THRUST_EN NODE_04
#define ASTEROID_SHIP_FIRE_EN NODE_05
#define ASTEROID_LIFE_EN NODE_06
#define ASTEROID_NOISE_RESET NODE_07
#define ASTEROID_THUMP_EN NODE_08
#define ASTEROID_THUMP_DATA NODE_09
#define ASTEROID_EXPLODE_DATA NODE_10
#define ASTEROID_EXPLODE_PITCH NODE_11
#define LLANDER_TONE3K_EN NODE_01
#define LLANDER_TONE6K_EN NODE_02
#define LLANDER_THRUST_DATA NODE_03
#define LLANDER_EXPLOD_EN NODE_04
#define LLANDER_NOISE_RESET NODE_05

enum AsteroidCircuit { CIRCUIT_ASTEROID, CIRCUIT_ASTDELUX, CIRCUIT_LLANDER };
const struct ArcNodeEntry* asteroidCircuit(enum AsteroidCircuit which);

#endif
