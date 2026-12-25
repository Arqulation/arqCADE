/* Copyright (c) Aaron Giles, Couriersud, Stephane Humbert, Robbbert, Nicola Salmoria, Norbert Kehrer
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later */

// The ciphers of the boards of galaxian.c and of their copies: address lines and data lines that go to other places than they are named for.

#ifndef ARQCADE_GALAXIANROM_H
#define ARQCADE_GALAXIANROM_H

#include <stdint.h>

enum { GALAXIAN_DECODED = 0x8000 };
// Puts right what is in the set's memories, by the name MAME has for the way. decoded: the opcodes of the main processor's program where they
// are encrypted apart from data, or harem's bank three times over with the opcodes of all three after that
void galaxianRoms(const char* way, uint8_t decoded[2 * GALAXIAN_DECODED]);

#endif
