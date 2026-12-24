/* Copyright (c) Nicola Salmoria, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause */

// Sega's encrypted Z80s of 1982 to 1986 (315-5xxx): the first 32 KiB of the program are read through one scramble for opcodes and another
// for data. Bits 7, 5 and 3 of a byte change places and are turned over, by bits 12, 8, 4 and 0 of its address.

#ifndef ARQCADE_SEGACRPT_H
#define ARQCADE_SEGACRPT_H

#include <stdint.h>

// chip: 5006 for a 315-5006. The data in place; whether that chip is known. A bank of 32 KiB at most, from its own start.
int segacrptDecrypt(unsigned chip, uint8_t* rom, uint8_t* opcodes, uint32_t size);

#endif
