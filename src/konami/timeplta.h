/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's shared/timeplt_a.cpp (BSD-3-Clause). */

// The sound board that timeplt, pooyan, rocnrope and tutankhm share: a Z80, two AY-3-8910s and a filter behind each of their outputs. It is the second
// processor of its machine.

#ifndef ARQCADE_KONAMI_TIMEPLTA_H
#define ARQCADE_KONAMI_TIMEPLTA_H

#include "small.h"

enum { TIMEPLTA_CPU = 1, TIMEPLTA_HERTZ = 1789773, TIMEPLTA_RAM = 0x400 };  // (an eighth of 14.31818 MHz)
enum { TIMEPLTA_FIRST, TIMEPLTA_SECOND, TIMEPLTA_CHIPS };                   // its place in the list of chips

#define TIMEPLTA_SOUND { SMALL_Z80, TIMEPLTA_HERTZ, "timeplt_audio:tpsound", timepltaRead, timepltaWrite, NULL, NULL, false }
#define TIMEPLTA_PSG .kind = SMALL_S_PSG, .hertz = TIMEPLTA_HERTZ, .gain = 0.60, .ohms = 1000.0 * 5100 / 6100, .farads = { 220e-9, 47e-9 }

extern const struct SmallChip timepltaChips[];

uint8_t timepltaRead(uint16_t at);
void timepltaWrite(uint16_t at, uint8_t data);
uint8_t timepltaIn(unsigned port);             // what drives the first AY-3-8910's ports
bool timepltaLoad(uint8_t* ram);               // where its RAM is
void timepltaLatch(uint8_t data);              // the main board's command,
void timepltaTrigger(bool on);                 // its interrupt, when this goes up,
void timepltaMute(bool mute);                  // and its amplifier's switch

#endif
