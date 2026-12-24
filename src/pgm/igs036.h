/* Copyright (c) Andreas Naive, David Haywood, MetalliC
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's igs/igs036crypt.cpp and machine/atmel_arm_aic.cpp (BSD-3-Clause). */

// What IGS's 036 has around its ARM946E-S (src/cpuarm.h): the interrupt controller of Atmel's ARM processors, and the cipher of the program outside it.
//
// The controller has 32 sources, each with a level from 0 to 7 and the address of its handler. The program reads the address of the one that comes first,
// which raises the level, and writes to END when it is done. (The fast interrupt isn't there: no program here has a source for it.)

#ifndef ARQCADE_IGS036_H
#define ARQCADE_IGS036_H

#include <stdbool.h>
#include <stdint.h>

enum { IGS036_SOURCES = 32, IGS036_LEVELS = 8, IGS036_IRQ_BYTES = 0x14C, IGS036_KEYS = 256 };
struct Igs036Irq {                // part of a board's state
	uint32_t enabled, pending, fast;
	uint32_t mode[IGS036_SOURCES], vector[IGS036_SOURCES], spurious;
	uint32_t status;              // the source that is being handled
	uint32_t core, off;           // whether the processor is asked, and what keeps that from it
	uint8_t level[IGS036_LEVELS]; // the levels that are being handled, one above the other
	uint8_t depth;
	uint8_t spare[3];
};
void igs036IrqPower(struct Igs036Irq* q);
void igs036IrqSet(struct Igs036Irq* q, unsigned source, bool on);
uint32_t igs036IrqRead(struct Igs036Irq* q, uint32_t at);  // at: from the controller's first register on
void igs036IrqWrite(struct Igs036Irq* q, uint32_t at, uint32_t data, uint32_t mask);
static inline bool igs036IrqWanted(const struct Igs036Irq* q) {  // the processor's interrupt line
	return q->core & ~q->off & 2;
}
void igs036IrqLoaded(struct Igs036Irq* q);

// Deciphers size bytes of a program that lies from the byte address `at` of the ROM's area on. Both may be the same.
void igs036Decipher(const uint8_t* from, uint8_t* to, uint32_t size, uint32_t at, const uint8_t key[IGS036_KEYS]);

#endif
