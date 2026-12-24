/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARQCADE_CPS1_H
#define ARQCADE_CPS1_H

#include "../board.h"
#include "cpsvideo.h"

extern const struct ArcBoard cps1Board;

// How a set's CPS-B and PAL are wired (cps1-games.inc), for other makers' boards that copy this one. False for a set that MAME doesn't list, which gets
// the latest CPS-B's registers as they are at power-on, and no ROMs.
bool cps1Wire(const char* set, struct CpsVideoConfig* to, uint8_t inputs[2]);  // inputs: where among the CPS-B's registers IN2 and IN3 are, or 0

#endif
