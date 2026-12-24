/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segausb.cpp (BSD-3-Clause). */

// Sega's Universal Sound Board of 1981: an 8035 that plays whatever its program makes it. Three 8253s make two tones each, and the width of the
// pulses that switch the resistors of two low-pass filters for a noise; a converter sets the loudness of each. The program is in RAM that the main
// board fills while the 8035 is held, or in ROMs of its own.

#ifndef ARQCADE_SEGA_USB_H
#define ARQCADE_SEGA_USB_H

#include "../board.h"

enum { USB_MIX_HERTZ = 50000 };        // what it gives a second

struct ArcStream* segaUsbLoad(uint64_t base);  // base: the board's ticks a second. With "usbcpu" for its ROM, if there is one
void segaUsbPower(double mixRate, double gain);
uint8_t segaUsbRead(uint64_t ticks);
void segaUsbWrite(uint64_t ticks, uint8_t data);
uint8_t segaUsbProgramRead(uint16_t at);
void segaUsbProgramWrite(uint16_t at, uint8_t data);  // which does nothing while the 8035 runs
void segaUsbHeard(uint64_t ticks, bool heard);  // whether what comes after the board lets it through (it does at power on)
void segaUsbFrame(uint64_t ticks);     // runs up to there, where the frame ends

#endif
