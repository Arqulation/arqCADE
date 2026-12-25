/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The sound of boards that have a QS1000: with a latch for the main processor's commands, or with another processor that speaks to it by its serial port.
// Times are in the board's ticks from the frame's start.

#ifndef ARQCADE_QSSIDE_H
#define ARQCADE_QSSIDE_H

#include <stdbool.h>
#include <stdint.h>

enum { QS_SIDE_CLOCK = 24000000, QS_SIDE_RATE = QS_SIDE_CLOCK / 512 };  // its samples a second, and the mix's (a board's own arcOutput.soundRate)

// bank: how far apart the 64 KiB are that its program reads out of its ROM, 0 for a board where it can't. False if a memory is missing
bool qsSideLoad(uint32_t ticks, uint32_t bank, bool latch);
void qsSidePower(void);
void qsSideLoaded(void);                             // when everything of a state is in place
void qsSideCommand(uint64_t ticks, uint8_t data);    // into the latch
void qsSideReceive(uint64_t ticks, uint8_t data);    // a byte has come by the serial port
void qsSideFrame(uint32_t ticks, int32_t* sums, unsigned n);  // the frame's end: mixed into sums

#endif
