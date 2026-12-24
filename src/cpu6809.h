/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Motorola's 6809 on Arqulators' instructions: an 8-bit processor with two stacks, two registers to index with and two kinds of
// interrupt besides NMI.

#ifndef ARQCADE_CPU6809_H
#define ARQCADE_CPU6809_H

#include <stdbool.h>
#include <stdint.h>

#include "m6809.h"

struct Arc6809 {               // part of a board's state
	int64_t clock;             // in its own cycles: a 6809's are each four of its crystal's
	struct M6809 cpu;
	uint8_t irq, firq;         // held low: a bit for each of the board's sources
	uint8_t held;              // in reset
	uint8_t spare[3];
};
struct Arc6809Bus {
	const uint8_t* read[256];  // memory, in pages of 256 bytes; where there is none, the calls below
	uint8_t* write[256];
	const uint8_t* opcodes[256];  // where the first byte of each instruction reads as something else than data
	uint8_t (*readOther)(uint16_t address);
	void (*writeOther)(uint16_t address, uint8_t data);
};

void arc6809Map(struct Arc6809Bus* b, unsigned start, unsigned end, const uint8_t* read, uint8_t* write);  // whole pages, up to end
void arc6809Power(struct Arc6809* p, const struct Arc6809Bus* b);
void arc6809Reset(struct Arc6809* p, const struct Arc6809Bus* b);
void arc6809Run(struct Arc6809* p, const struct Arc6809Bus* b, int64_t until);  // (may not be called from its own bus)
void arc6809Stop(void);        // from the bus of one that runs: its run ends after this instruction, for a board on which others have to catch up first
void arc6809Nmi(struct Arc6809* p);  // an edge
void arc6809Loaded(struct Arc6809* p);

#endif
