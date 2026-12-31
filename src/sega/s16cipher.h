/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The encrypted 68000s of Sega's 16-bit boards, put between a board's ROMs and its bus

#ifndef ARQCADE_S16CIPHER_H
#define ARQCADE_S16CIPHER_H

#include "../board.h"

enum S16Cipher {
	S16_PLAIN, S16_FD1089A, S16_FD1089B, S16_FD1094,
	S16_APART,    // a copied board with the opcodes in ROMs of their own ("maincpux")
	S16_MOVED,    // a copied board with the first 64 KiB's opcodes at 0x30000, and the next 128's where they are
	S16_SWAPPED,  // a copied board with each byte of an opcode the other way round
};

// An FD1094's key: part of a board's state
struct S16Key {
	uint8_t key, interrupted;  // interrupted: an interrupt's is used instead
};

// For the program of either 68000, whose key is named after it. After the program's words are in the host's order and before the bus is first mapped; false with the reason in problem.
// The bus must stay where it is, and have its functions set already.
bool s16CipherLoad(enum S16Cipher which, struct ArcMemory* program, struct Arc68kBus* bus, struct S16Key* key, char* problem, size_t size);
void s16CipherFree(void);
void s16CipherSide(unsigned side);  // two boards beside each other (0, which is so without this, and 1): what follows is for this one
void s16CipherMap(void);    // after what the bus reads has changed, or the key was put back from a state
void s16CipherForget(void);  // an FD1094's program is in RAM, and may be another now: nothing decrypted is kept
void s16CipherReset(void);  // the 68000 is reset (called before arc68kPower and arc68kReset)

#endif
