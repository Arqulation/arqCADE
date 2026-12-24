/* Copyright (c) Christian Brunschen
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 * After MAME 0.289's devices/cpu/es5510/es5510.cpp (BSD-3-Clause); see LICENSES/BSD-3-Clause-MAME.txt. */

// Ensoniq's ES5510 (ESP), which adds echoes and the like to a sound: 160 instructions that run once a sample, each with a 24-bit
// sum, a 24-bit product and a word of the delay memory, on 192 registers. A program has no jumps.

#ifndef ARQCADE_ES5510_H
#define ARQCADE_ES5510_H

#include <stdbool.h>
#include <stdint.h>

enum { ES5510_STEPS = 160, ES5510_WORDS = 0x10000 };  // (as much memory as Taito's sound board has)
enum { ES5510_IN = 235 };                            // the first serial input's left, in the registers; its right is one before, the next input two on

struct Es5510Ram {
	uint32_t address;
	uint8_t kind, spare[3];
};
struct Es5510 {
	int32_t r[256];             // 24 bits each, the special registers as they read
	uint64_t program[ES5510_STEPS];
	int64_t sum;                // the multiplier's, 48 bits (and more, once it has run over)
	uint64_t programLatch;
	uint32_t latch, outLatch, inLatch, addressLatch;  // the host's
	int32_t memoryMask, memoryStep;
	int16_t out[2];             // what waits to be written to memory
	uint8_t outs, memoryShift, productShift, overflow, flags, mask;
	uint8_t readsMemory, halted;
	// What the last instruction left unfinished, for the first of the next sample
	struct Es5510Ram ram[2];    // the last one's, and the one's before
	int32_t a, b, c, d;
	uint8_t op, to, toKind, updates, writes;   // the sum's: its operation, its register, where it goes, and whether flags and result are kept
	uint8_t product, productKind, adds, multiplies;
	uint8_t spare[7];
	int16_t memory[ES5510_WORDS];
};

void es5510Power(struct Es5510* chip);
uint8_t es5510Read(const struct Es5510* chip, unsigned n);
void es5510Write(struct Es5510* chip, unsigned n, uint8_t data);
void es5510Halt(struct Es5510* chip, bool halted);
// The program, once: takes six words and gives two, in pairs with the left first
void es5510Sample(struct Es5510* chip, const int16_t in[6], int16_t out[2]);
void es5510Loaded(struct Es5510* chip);

#endif
