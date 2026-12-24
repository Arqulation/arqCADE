/* Copyright (c) Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's irem/irem_cpu.cpp (BSD-3-Clause). */

// Irem's own V35s: NEC's version with a table inside that every opcode goes through, another table for nearly every game. (Its operands
// don't, and a program can leave that mode and come back.) They go by the number on the chip.

#ifndef ARQCADE_IREMCPU_H
#define ARQCADE_IREMCPU_H

#include <stdint.h>

enum IremCipher {
	IREM_011, IREM_012,
	IREM_015,  // and a later 012 (9123KK740, 9128KK440)
	IREM_014, IREM_016, IREM_017, IREM_018, IREM_019, IREM_020, IREM_022, IREM_023, IREM_024, IREM_025, IREM_026, IREM_CIPHERS
};
extern const uint8_t iremOpcodes[IREM_CIPHERS][256];

#endif
