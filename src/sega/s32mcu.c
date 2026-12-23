/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segas32.cpp and segas32_m.cpp (BSD-3-Clause). */

#include "s32mcu.h"

#include "../board.h"

#include <stdlib.h>
#include <string.h>

#include "nec.h"

enum { ROM_SIZE = 0x10000 };

static struct Nec v25;
uint8_t s32McuShared[S32_MCU_SHARED];
static const uint8_t* program;
static uint8_t opcodes[256];

static uint8_t busRead(uint32_t a) {
	unsigned const block = a >> 16;
	return block == 0 || block == 15 ? program[a & (ROM_SIZE - 1)] : block == 1 ? s32McuShared[a & (S32_MCU_SHARED - 1)] : 0xFF;
}

static void busWrite(uint32_t a, uint8_t data) {
	if (a >> 16 == 1) {
		s32McuShared[a & (S32_MCU_SHARED - 1)] = data;
	}
}

#define nec v25
#define NEC_READ(a) busRead(a)
#define NEC_WRITE(a, data) busWrite((a), (data))
#define NEC_OPCODES opcodes
#include "nec.inc"
#undef nec

// What the encrypted opcodes stand for, in pairs, as far as they are known: those the programs have
static const uint8_t ga2[][2] = {
	{ 0x02, 0xEA }, { 0x05, 0x8B }, { 0x1F, 0xFA }, { 0x2A, 0x3B }, { 0x2C, 0x49 }, { 0x35, 0xE8 }, { 0x38, 0x75 }, { 0x3D, 0x3A }, { 0x44, 0x8D },
	{ 0x4C, 0xBF }, { 0x4E, 0x88 }, { 0x53, 0x81 }, { 0x70, 0x02 }, { 0x7F, 0xBC }, { 0x83, 0x8A }, { 0x8A, 0x83 }, { 0x9D, 0xB8 }, { 0x9E, 0x26 },
	{ 0xAD, 0xB5 }, { 0xAF, 0xEB }, { 0xBB, 0xB2 }, { 0xC3, 0xC3 }, { 0xD8, 0xB9 }, { 0xD9, 0xBB }, { 0xDB, 0x43 }, { 0xF2, 0x8E }, { 0xFB, 0xBE },
	{ 0xFD, 0x80 },
};
static const uint8_t arf[][2] = {
	{ 0x02, 0x43 }, { 0x06, 0x83 }, { 0x0A, 0xEA }, { 0x0D, 0xBC }, { 0x0E, 0x73 }, { 0x20, 0x3A }, { 0x23, 0xBE }, { 0x2E, 0x80 }, { 0x31, 0xB5 },
	{ 0x37, 0x26 }, { 0x4B, 0xE8 }, { 0x4C, 0x8D }, { 0x4E, 0x8B }, { 0x53, 0xFA }, { 0x55, 0x8A }, { 0x77, 0xBA }, { 0x78, 0x88 }, { 0x97, 0xBB },
	{ 0xAD, 0x75 }, { 0xAF, 0xBF }, { 0xB8, 0x03 }, { 0xB9, 0x3B }, { 0xBA, 0x8E }, { 0xBB, 0x74 }, { 0xBE, 0x81 }, { 0xC3, 0xC3 }, { 0xD7, 0xB9 },
	{ 0xD8, 0xB2 }, { 0xDD, 0x49 }, { 0xE8, 0xEB }, { 0xFE, 0x02 }, { 0xFF, 0xB8 },
};

static unsigned scrambled(unsigned a) {  // the ROM's address lines, from the uppermost
	static const uint8_t lines[16] = { 14, 11, 15, 12, 13, 4, 3, 7, 5, 10, 2, 8, 9, 6, 1, 0 };
	unsigned result = 0;
	for (unsigned i = 0; i < 16; i++) {
		result = result << 1 | (a >> lines[i] & 1);
	}
	return result;
}

bool s32McuLoad(uint8_t* rom, uint32_t size, enum S32McuKey key) {
	uint8_t* const copy = size >= ROM_SIZE ? malloc(ROM_SIZE) : NULL;
	if (!copy) {
		return false;
	}
	memcpy(copy, rom, ROM_SIZE);
	for (unsigned i = 0; i < ROM_SIZE; i++) {
		rom[i] = copy[scrambled(i)];
	}
	free(copy);
	program = rom;
	memset(opcodes, 0, sizeof(opcodes));
	unsigned const count = key == S32_MCU_GA2 ? sizeof(ga2) / 2 : sizeof(arf) / 2;
	for (unsigned i = 0; i < count; i++) {
		const uint8_t* const pair = key == S32_MCU_GA2 ? ga2[i] : arf[i];
		opcodes[pair[0]] = pair[1];
	}
	arcStatePart(&v25, sizeof(v25), necLoaded);
	arcStatePart(s32McuShared, sizeof(s32McuShared), NULL);
	return true;
}

void s32McuPower(void) {
	memset(s32McuShared, 0, sizeof(s32McuShared));
	necPower();
}

void s32McuRun(int64_t clock) {
	necRun(clock);
}

void s32McuFrame(int64_t clocks) {
	necFrame(clocks);
}
