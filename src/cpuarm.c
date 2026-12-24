/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#define ARM(name) arcArm_##name
#define BOARDS(name) arcArm##name
#define ARM_V5TE 0
#define ARM_COPROCESSOR 0
#include "cpuarm.inc"
