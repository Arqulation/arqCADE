/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#define ARM(name) arcArm9_##name
#define BOARDS(name) arcArm9##name
#define ARM_V5TE 1
#define ARM_COPROCESSOR 1
#include "cpuarm.inc"
