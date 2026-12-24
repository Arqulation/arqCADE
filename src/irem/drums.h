/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The drums of the M62's sound board, circuits of transistors that four pins of an AY-3-8910 set off
#ifndef ARQCADE_IREM_DRUMS_H
#define ARQCADE_IREM_DRUMS_H

#include <stdint.h>

void drumsLoad(double rate);         // samples a second
void drumsPower(void);
void drumsPins(uint8_t pins);        // from here on: bass drum, snare, open hat, closed hat
double drumsNext(void);              // the next sample: how far their amplifier's output is from where it rests, in V

#endif
