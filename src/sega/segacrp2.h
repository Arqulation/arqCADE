/* Copyright (c) Nicola Salmoria, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause */

// Sega's encrypted Z80s from 1985 on (315-5136, 315-5162, 315-5176 to 315-5179 and 317-0004 to 317-0007): the first 32 KiB of the program
// are read through one scramble for opcodes and another for data

#ifndef ARQCADE_SEGACRP2_H
#define ARQCADE_SEGACRP2_H

#include <stdint.h>

// chip: 5177 for a 315-5177 (also marked 317-5000), 4 for a 317-0004. 32 KiB each, the data in place; whether that chip is known.
int segacrp2Decrypt(unsigned chip, uint8_t* rom, uint8_t* opcodes);

#endif
