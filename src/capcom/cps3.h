/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef ARQCADE_CPS3_H
#define ARQCADE_CPS3_H

#include "board.h"

extern const struct ArcBoard cps3Board;

// For tests: the program as it is executed (sh2config.h), and the decryption
extern uintptr_t arcSh2Fetch[1u << 16];
uint16_t cps3Opcode(uint32_t A, uint16_t word);

#endif
