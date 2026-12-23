/* Copyright (c) Nicola Salmoria, Aaron Giles, Charles MacDonald, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Ported from MAME's sega/fd1089.cpp. */

// Hitachi's FD1089: a 68000 whose program is encrypted, by a key of 8 KiB in it, one way for opcodes and another for data

#ifndef ARQCADE_FD1089_H
#define ARQCADE_FD1089_H

#include <stdbool.h>
#include <stdint.h>

// Turns rom (words in the host's order) into what its data reads give, opcodes into what its fetches give.
void fd1089Decrypt(uint16_t* rom, uint16_t* opcodes, uint32_t size, const uint8_t* key, bool typeB);

#endif
