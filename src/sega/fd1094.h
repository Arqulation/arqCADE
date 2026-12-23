/* Copyright (c) Nicola Salmoria, Andreas Naive, Charles MacDonald
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Ported from MAME's sega/fd1094.cpp. */

// Hitachi's FD1094: a 68000 whose program is encrypted, 256 ways that the program changes between as it runs. Its data
// isn't. What is asked for is decrypted a page at a time, and kept.

#ifndef ARQCADE_FD1094_H
#define ARQCADE_FD1094_H

#include <stdbool.h>
#include <stdint.h>

enum { FD1094_PAGE = 4096 };

struct Fd1094 {
	const uint16_t* rom;  // words in the host's order
	const uint8_t* key;   // 8 KiB, its first the way interrupts are encrypted
	uint32_t pages;
	uint16_t** made[256];
};

void fd1094Load(struct Fd1094* f, const uint16_t* rom, uint32_t size, const uint8_t* key);
void fd1094Free(struct Fd1094* f);
uint16_t* const* fd1094State(struct Fd1094* f, uint8_t state);  // its pages so far, NULL for those not made
const uint16_t* fd1094Page(struct Fd1094* f, uint8_t state, uint32_t page);

#endif
