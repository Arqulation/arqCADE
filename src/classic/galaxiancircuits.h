/* Copyright (c) Couriersud
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's galaxian/galaxian_a.cpp (BSD-3-Clause). */

// The circuits' switches and dials (see galaxiancircuits.c)

#ifndef ARC_CLASSIC_GALAXIANCIRCUITS_H
#define ARC_CLASSIC_GALAXIANCIRCUITS_H

#include "galaxiansets.h"
#include "../discrete/discrete.h"

#define GAL_INP_BG_DAC NODE_10
#define GAL_INP_FS1 NODE_20
#define GAL_INP_FS2 NODE_21
#define GAL_INP_FS3 NODE_22
#define GAL_INP_HIT NODE_23
#define GAL_INP_FIRE NODE_25
#define GAL_INP_VOL1 NODE_26
#define GAL_INP_VOL2 NODE_27
#define GAL_INP_PITCH NODE_28
#define SB_INP_NOISE_3 NODE_30
#define SB_INP_NOISE_2 NODE_31
#define SB_INP_NOISE_1 NODE_32

const struct ArcNodeEntry* galaxianCircuit(enum GalaxianNoises of);  // NULL: this board has none

#endif
