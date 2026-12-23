/* Copyright (c) Nicola Salmoria, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause */

// Sega's 315-5177 (317-5000): a Z80 that reads its first 32 KiB through one scramble for opcodes and another for data

#ifndef ARQCADE_SEGACRP2_H
#define ARQCADE_SEGACRP2_H

#include <stdint.h>

void segacrp2Decrypt(uint8_t* rom, uint8_t* opcodes);  // 32 KiB each; the data in place

#endif
