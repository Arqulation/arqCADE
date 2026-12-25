/* Copyright (c) 2004-2025 ares team, Near et al
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later AND ISC
 *
 * Ported from ares, by way of arqSNES (ISC; see LICENSES/ISC-ares.txt). */

// NEC's uPD96050: a processor of 16 bits for signals, with its program and its table in ROMs of its own, an instruction a clock. Another processor sees
// one register of it, a byte at a time, and its RAM.

#ifndef ARQCADE_UPD96050_H
#define ARQCADE_UPD96050_H

#include <stddef.h>
#include <stdint.h>

enum { UPD96050_PROGRAM = 0x4000, UPD96050_TABLE = 0x800, UPD96050_RAM = 0x800 };
struct Upd96050Flags {
	uint8_t over, overs, zero, carry, sign, signs;  // OV0, OV1, Z, C, S0, S1
};
struct Upd96050 {                    // part of a board's state
	int64_t clock;                   // how far it has run, from the frame's start
	uint16_t stack[16];
	uint16_t pc, rp, dp, so, tr, trb, dr, status;
	int16_t k, l, m, n;
	uint16_t a, b;
	struct Upd96050Flags flags[2];   // a's and b's
	uint8_t sp;
	uint8_t spare[7];
	uint16_t ram[UPD96050_RAM];
};
struct Upd96050Rom {
	uint32_t program[UPD96050_PROGRAM];
	uint16_t table[UPD96050_TABLE];
};

void upd96050Load(struct Upd96050Rom* rom, const uint8_t* program, size_t programSize, const uint8_t* table, size_t tableSize);  // high bytes first
void upd96050Reset(struct Upd96050* p);                 // the clock and the RAM stay
void upd96050To(struct Upd96050* p, const struct Upd96050Rom* rom, int64_t clock);
// From outside, after upd96050To. A byte's address in the RAM: the even one is a word's lower
uint8_t upd96050Read(struct Upd96050* p);
void upd96050Write(struct Upd96050* p, uint8_t data);
static inline uint8_t upd96050RamRead(const struct Upd96050* p, unsigned at) {
	return (uint8_t) (p->ram[at / 2 % UPD96050_RAM] >> 8 * (at & 1));
}
static inline void upd96050RamWrite(struct Upd96050* p, unsigned at, uint8_t data) {
	uint16_t* const word = &p->ram[at / 2 % UPD96050_RAM];
	*word = (uint16_t) (at & 1 ? (*word & 0xFF) | data << 8 : (*word & 0xFF00) | data);
}
void upd96050Loaded(struct Upd96050* p);

#endif
