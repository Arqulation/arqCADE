/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Zaccaria's sound board 1B11142: a 6802 that speaks through a TMS5200 and works a DAC, and tells a second one, which plays on two AY-3-8910s behind
// a circuit of filters, what to play. It has the second and the third place among the processors of a small board, whose first is the host.

#ifndef ARQCADE_ZACCARIA_SOUND_H
#define ARQCADE_ZACCARIA_SOUND_H

#include "../konami/small.h"

enum { ZAC_AUDIO = 1, ZAC_MELODY };               // the processors,
enum { ZAC_HERTZ = 894886, ZAC_BEATS = 1024 };    // which have a fourth of 3.579545 MHz; and half a period of the melody's time base
enum { ZAC_RATE = 48000 };

extern const struct SmallChip zacChips[];
extern const struct SmallCircuit zacCircuit;

void zacCommand(uint8_t data);                    // from the host; bit 7 is low while there is one
bool zacAnswer(void);                             // the ACS line to it, by a processor's time
uint8_t zacAudioRead(uint16_t at);
void zacAudioWrite(uint16_t at, uint8_t data);
uint8_t zacMelodyRead(uint16_t at);
void zacMelodyWrite(uint16_t at, uint8_t data);
void zacBeat(void);
void zacMap(void);
void zacLoad(void);
void zacPower(void);
void zacLoaded(void);

// Where the 6802s have their RAM: 80 bytes each
uint8_t* zacRam(unsigned cpu);

#endif
