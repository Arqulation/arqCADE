/* Copyright (c) Bryan McPhail, Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's dataeast/decocrpt.cpp, dataeast/deco102.cpp and dataeast/deco156.cpp (BSD-3-Clause). */

#include "decocrypt.h"

#include <stdlib.h>
#include <string.h>

#include "decocrypt.inc"

enum { BLOCK = 0x800, BANK = 0x10000 };

static uint16_t moved(uint16_t data, const uint8_t from[16]) {  // from: which bit each of the result's is, the highest first
	unsigned to = 0;
	for (unsigned i = 0; i < 16; i++) {
		to = to << 1 | (data >> from[i] & 1);
	}
	return (uint16_t) to;
}

void decoTilesDecrypt(struct ArcMemory* tiles, enum DecoTiles chip) {
	static const uint16_t masks[16] = {
		0xD556, 0x73CB, 0x2963, 0x4B9A, 0xB3BC, 0xBC73, 0xCBC9, 0xAEB5, 0x1E6D, 0xD5B5, 0xE676, 0x5CC5, 0x395A, 0xDAAE, 0x2629, 0xE59E };
	static const uint8_t patterns[8][16] = {
		{ 15, 8, 9, 12, 10, 13, 11, 14, 2, 7, 4, 3, 1, 5, 6, 0 }, { 12, 10, 11, 9, 8, 15, 14, 13, 6, 0, 3, 5, 7, 4, 2, 1 },
		{ 8, 12, 11, 9, 13, 14, 15, 10, 4, 6, 5, 0, 3, 1, 7, 2 }, { 8, 9, 10, 13, 11, 15, 14, 12, 5, 4, 0, 7, 2, 6, 1, 3 },
		{ 12, 13, 14, 15, 8, 9, 10, 11, 1, 5, 0, 3, 2, 7, 6, 4 }, { 14, 15, 13, 8, 12, 10, 11, 9, 1, 2, 7, 6, 4, 3, 0, 5 },
		{ 13, 14, 10, 11, 9, 8, 12, 15, 3, 1, 7, 4, 5, 0, 2, 6 }, { 9, 8, 14, 10, 15, 11, 13, 12, 6, 0, 5, 2, 4, 1, 3, 7 } };
	const uint32_t* const how = blockWords[chip == DECO_74];
	uint8_t block[2 * BLOCK];
	for (size_t start = 0; start + sizeof(block) <= tiles->size; start += sizeof(block)) {
		uint8_t* const to = tiles->data + start;
		memcpy(block, to, sizeof(block));
		for (unsigned i = 0; i < BLOCK; i++) {
			unsigned const from = how[i] & 0x7FF;
			uint16_t word = (uint16_t) (block[2 * from] << 8 | block[2 * from + 1]);
			if (chip != DECO_56_PLACES) {
				word = moved(word ^ masks[how[i] >> 11 & 15], patterns[how[i] >> 15]);
			}
			to[2 * i] = (uint8_t) (word >> 8), to[2 * i + 1] = (uint8_t) word;
		}
	}
}

static uint16_t plain(uint16_t data, uint32_t address, uint8_t turn) {
	static const uint16_t masks[16] = {
		0xB52C, 0x2458, 0x139A, 0xC998, 0xCE8E, 0x5144, 0x0429, 0xAAD4, 0xA331, 0x3645, 0x69A3, 0xAC64, 0x1A53, 0x5083, 0x4DEA, 0xD237 };
	static const uint8_t patterns[16][16] = {
		{ 12, 8, 13, 11, 14, 10, 15, 9, 3, 2, 1, 0, 4, 5, 6, 7 }, { 10, 11, 14, 12, 15, 13, 8, 9, 6, 7, 5, 3, 0, 4, 2, 1 },
		{ 14, 13, 15, 9, 8, 12, 11, 10, 7, 4, 1, 5, 6, 0, 3, 2 }, { 15, 14, 8, 9, 10, 11, 13, 12, 1, 2, 7, 3, 4, 6, 0, 5 },
		{ 10, 9, 13, 14, 15, 8, 12, 11, 5, 2, 1, 0, 3, 4, 7, 6 }, { 8, 9, 15, 14, 10, 11, 13, 12, 0, 6, 5, 4, 1, 2, 3, 7 },
		{ 14, 8, 15, 9, 10, 11, 13, 12, 4, 5, 3, 0, 2, 7, 6, 1 }, { 13, 11, 12, 10, 15, 9, 14, 8, 6, 0, 7, 5, 1, 4, 3, 2 },
		{ 12, 11, 13, 10, 9, 8, 14, 15, 0, 2, 4, 6, 7, 5, 3, 1 }, { 15, 13, 9, 8, 10, 11, 12, 14, 2, 1, 0, 7, 6, 5, 4, 3 },
		{ 13, 8, 9, 10, 11, 12, 15, 14, 6, 0, 1, 2, 3, 7, 4, 5 }, { 12, 11, 10, 8, 9, 13, 14, 15, 6, 5, 4, 0, 7, 1, 2, 3 },
		{ 12, 15, 8, 13, 9, 11, 14, 10, 6, 5, 4, 3, 2, 1, 0, 7 }, { 11, 12, 13, 14, 15, 8, 9, 10, 4, 5, 7, 1, 6, 3, 2, 0 },
		{ 13, 8, 12, 14, 11, 15, 10, 9, 7, 6, 5, 4, 3, 2, 1, 0 }, { 15, 14, 13, 12, 11, 10, 9, 8, 0, 6, 7, 4, 3, 2, 1, 5 } };
	unsigned const pattern = ((address ^ turn) >> 4 & 15) ^ (address & 0x20000 ? 4 : 0), mask = ((address ^ turn) & 15) ^ (address & 0x40000 ? 2 : 0);
	return masks[mask] ^ moved(data, patterns[pattern]);
}

void deco102Decrypt(uint16_t* words, uint16_t* opcodes, uint32_t count, const struct Deco102Turns* turns) {
	static const uint16_t lines[16] = {  // what each address line of a word changes in where it is
		0xBE0B, 0x5699, 0x1322, 0x0004, 0x08A0, 0x0089, 0x0408, 0x1212, 0x08E0, 0x5499, 0x9A8B, 0x1222, 0x1200, 0x0008, 0x1210, 0x00E0 };
	uint16_t* const bank = malloc(BANK * sizeof(bank[0]));
	for (uint32_t start = 0; bank && start + BANK <= count; start += BANK) {
		memcpy(bank, words + start, BANK * sizeof(bank[0]));
		for (uint32_t i = 0; i < BANK; i++) {
			uint16_t from = turns->address;
			for (unsigned line = 0; line < 16; line++) {
				from ^= i >> line & 1 ? lines[line] : 0;
			}
			words[start + i] = plain(bank[from], start + i, turns->data);
			opcodes[start + i] = plain(bank[from], start + i, turns->opcode);
		}
	}
	free(bank);
}

void deco156Decrypt(struct ArcMemory* program) {
	enum { BLOCK = 0x10000, FIRST_PLACE = 0x92C6 };  // longwords
	static const uint16_t lines[16] = {  // what each address line of a longword changes in where it is
		0xCE4A, 0x4DB2, 0xEF60, 0x5737, 0x13DC, 0x4BD9, 0xA209, 0xD996, 0xA700, 0xECA0, 0x7529, 0x3100, 0x33B4, 0x6161, 0x1EEF, 0xF5A5 };
	static const uint32_t turns[16] = {  // and which two bits, from line 2 on
		0x04400000, 0x40000004, 0x00048000, 0x00000280, 0x00200040, 0x09000000, 0x00001100, 0x20002000,
		0x00000022, 0x000A0000, 0x10004000, 0x00010400, 0x80000010, 0x00000009, 0x02100000, 0x00800800 };
	static const uint32_t masks[4] = { 0xEC63197A, 0x58A5A55F, 0xE3A65F16, 0x28D93783 };
	static const uint8_t orders[4][32] = {  // where each bit comes from, the highest first
		{ 1, 4, 7, 28, 22, 18, 20, 9, 16, 10, 30, 2, 31, 24, 19, 29, 6, 21, 23, 11, 12, 13, 5, 0, 8, 26, 27, 15, 14, 17, 25, 3 },
		{ 14, 23, 28, 29, 6, 24, 10, 1, 5, 16, 7, 2, 30, 8, 18, 3, 31, 22, 25, 20, 17, 0, 19, 27, 9, 12, 21, 15, 26, 13, 4, 11 },
		{ 19, 30, 21, 4, 2, 18, 15, 1, 12, 25, 8, 0, 24, 20, 17, 23, 22, 26, 28, 16, 9, 27, 6, 11, 31, 10, 3, 13, 14, 7, 29, 5 },
		{ 30, 6, 15, 0, 31, 18, 26, 22, 14, 23, 19, 17, 10, 8, 11, 20, 1, 28, 2, 4, 9, 24, 25, 27, 7, 21, 13, 29, 5, 3, 16, 12 } };
	uint8_t* const block = malloc(BLOCK * 4);
	uint32_t const count = (uint32_t) program->size / 4;
	for (uint32_t start = 0; block && start < count; start += BLOCK) {
		uint32_t const size = count - start < BLOCK ? count - start : BLOCK;
		memcpy(block, program->data + (size_t) start * 4, (size_t) size * 4);
		for (uint32_t i = start; i < start + size; i++) {
			uint32_t from = FIRST_PLACE, word, out = 0;
			for (unsigned line = 0; line < 16; line++) {
				from ^= i >> line & 1 ? lines[line] : 0;
			}
			const uint8_t* const b = block + (size_t) (from % size) * 4;
			word = (uint32_t) b[3] << 24 | (uint32_t) b[2] << 16 | (uint32_t) b[1] << 8 | b[0];
			for (unsigned line = 0; line < 16; line++) {
				word ^= i >> (line + 2) & 1 ? turns[line] : 0;
			}
			word ^= masks[i & 3];
			for (unsigned bit = 0; bit < 32; bit++) {
				out = out << 1 | (word >> orders[i & 3][bit] & 1);
			}
			uint8_t* const to = program->data + (size_t) i * 4;
			to[0] = (uint8_t) out, to[1] = (uint8_t) (out >> 8), to[2] = (uint8_t) (out >> 16), to[3] = (uint8_t) (out >> 24);
		}
	}
	free(block);
}

void decoSamplesUnlace(struct ArcMemory* samples) {
	enum { HALF = 0x100000 };
	uint8_t* const old = samples ? malloc(2 * HALF) : NULL;
	for (size_t start = 0; old && start + 2 * HALF <= samples->size; start += 2 * HALF) {
		memcpy(old, samples->data + start, 2 * HALF);
		for (uint32_t i = 0; i < 2 * HALF; i++) {
			samples->data[start + (i & 1) * HALF + i / 2] = old[i];
		}
	}
	free(old);
}
