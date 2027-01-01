/* Copyright (c) Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME 0.289's devices/cpu/tms57002/tms57002.cpp, tms57kdec.cpp and tmsinstr.lst (BSD-3-Clause); see LICENSES/BSD-3-Clause-MAME.txt. */

// Texas Instruments' TMS57002 (DASP), which adds echoes and the like to a sound: a program of up to 256 instructions runs once for each sample,
// on 256 coefficients, 288 words of its own and a delay memory outside. Each instruction can move, calculate and move again. Another
// processor loads the program and the coefficients a byte at a time, and can change coefficients while it runs.

#ifndef ARQCADE_TMS57002_H
#define ARQCADE_TMS57002_H

#include <stdbool.h>
#include <stdint.h>

enum { TMS57002_UPDATES = 16 };
struct Tms57002 {                // part of a board's state
	int64_t macc, maccRead, maccWrite;  // the product's sum now, and as the two instructions before left it
	uint32_t st0, st1, sti;      // its own two registers of modes, and what it is at
	uint32_t aacc, creg, xoa, xba, xwr, xrd, xrdNext, xAddress;
	uint32_t in[4], out[4];      // 24 bits each
	uint32_t updates[TMS57002_UPDATES];
	uint8_t updateHead, updateTail, updateAt;
	uint8_t pc, ca, id, ba0, ba1, repeats, repeatsNext;
	uint8_t host[4], hostAt;
	uint8_t held;                // in reset
	uint32_t program[256], c[256], d0[256], d1[32];
};

void tms57002Power(struct Tms57002* p);
void tms57002Hold(struct Tms57002* p, bool held);  // its /RESET
void tms57002Pload(struct Tms57002* p, bool high);
void tms57002Cload(struct Tms57002* p, bool high);
void tms57002Write(struct Tms57002* p, uint8_t data);
uint8_t tms57002Read(struct Tms57002* p);
bool tms57002Dready(const struct Tms57002* p);     // its pins, as they are
bool tms57002Pc0(const struct Tms57002* p);
bool tms57002Empty(const struct Tms57002* p);
// One sample: what the last run left goes out, in[] comes in, and the program runs for as many instructions at most. The memory has size bytes, a
// power of two.
void tms57002Sample(struct Tms57002* p, uint8_t* memory, uint32_t size, unsigned steps, const int32_t in[4], int32_t out[4]);
void tms57002Loaded(struct Tms57002* p);

#endif
