/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The Kabuki: Capcom's Z80 that decrypts its program as it reads it, with a key kept by a battery.

#ifndef ARQCADE_KABUKI_H
#define ARQCADE_KABUKI_H

#include <stddef.h>
#include <stdint.h>

struct KabukiKey {
	uint32_t swaps[2];  // which bit of the address swaps each pair of bits, as eight octal digits' worth of hex
	uint16_t address;
	uint8_t flip;
};

// The key of the sets with this MAME init function's name, NULL for one that has none
const struct KabukiKey* kabukiKey(const char* init);
// The program at `start` of the Z80's memory as it reads it, for opcodes and for data. data may be from.
void kabukiDecode(const struct KabukiKey* key, const uint8_t* from, uint8_t* opcodes, uint8_t* data, uint16_t start, size_t length);
// A board's whole program: 32 KB at 0, and `banks` of 16 KB from 0x10000 on that the Z80 has at 0x8000. It is decoded in place for data, and what
// comes back is the same for opcodes, for the caller to free; or NULL if there is no memory for it
uint8_t* kabukiProgram(const struct KabukiKey* key, uint8_t* program, unsigned banks);

#endif
