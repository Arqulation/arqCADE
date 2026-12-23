/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The CPS2's encryption: what the 68000 reads as program is decrypted with the game's key, by its address. What it
// reads as data isn't.

#ifndef ARQCADE_CPS2CRYPT_H
#define ARQCADE_CPS2CRYPT_H

#include <stdint.h>

// key: the 20 bytes as MAME's .key files have them. Words in the host's order.
void cps2Decrypt(const uint8_t key[20], const uint16_t* program, uint16_t* opcodes, uint32_t words);
// The other way, for the test program
void cps2Encrypt(const uint8_t key[20], const uint16_t* opcodes, uint16_t* program, uint32_t words);

#endif
