/* Copyright (c) Bryan McPhail, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/decocrpt.cpp, dataeast/deco102.cpp and dataeast/deco156.cpp (BSD-3-Clause). */

// What Data East's chips read encrypted: the tiles of its 56, 141 and 74, in blocks of 4 KB, and the programs of its 102, a 68000,
// and of its 156, an ARM.

#ifndef ARQCADE_DECOCRYPT_H
#define ARQCADE_DECOCRYPT_H

#include "../board.h"

enum DecoTiles { DECO_56, DECO_74, DECO_56_PLACES };  // the last: only the words' places are changed
void decoTilesDecrypt(struct ArcMemory* tiles, enum DecoTiles chip);

// words: a program in the host's order, made plain in place as it reads as data; opcodes: as many words, as it runs. The turns are each board's.
struct Deco102Turns {
	uint16_t address;
	uint8_t data, opcode;
};
void deco102Decrypt(uint16_t* words, uint16_t* opcodes, uint32_t count, const struct Deco102Turns* turns);
void deco156Decrypt(struct ArcMemory* program);  // of longwords with the lowest byte first; it reads and runs alike
void decoSamplesUnlace(struct ArcMemory* samples);  // of a YMZ280B or MSM6295 beside a 156: the lowest address line is where the highest of 21 should be

#endif
