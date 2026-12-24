/* Copyright (c) David Haywood, ElSemi
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's igs/pgmcrypt.cpp (BSD-3-Clause). */

// What lies over the programs on cartridges with an IGS027A

#ifndef ARQCADE_IGS027KEY_H
#define ARQCADE_IGS027KEY_H

#include <stdbool.h>
#include <stdint.h>

// Takes it away. name: whose key; data: the 68000's program from 100000 on as its bytes lie in the ROM, or the ARM's. False if there is no such key or the
// ROM is too small.
bool igs027Decrypt(const char* name, uint8_t* data, uint32_t size, bool arm);

#endif
