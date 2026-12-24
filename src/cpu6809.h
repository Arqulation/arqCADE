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
	uint8_t irqOnce, firqOnce; // those of irq and firq that the board lets go of as soon as the interrupt is taken
	uint8_t spare[1];
};
struct Arc6809Bus {
	const uint8_t* read[256];  // memory, in pages of 256 bytes; where there is none, the calls below
	uint8_t* write[256];
	const uint8_t* opcodes[256];  // where the first byte of each instruction reads as something else than data
	bool prefixed;             // the byte after a 10 or 11 at its start reads so as well
	uint8_t (*readOther)(uint16_t address);
	void (*writeOther)(uint16_t address, uint8_t data);
};

void arc6809Map(struct Arc6809Bus* b, unsigned start, unsigned end, const uint8_t* read, uint8_t* write);  // whole pages; end: the last byte of them
void arc6809Power(struct Arc6809* p, const struct Arc6809Bus* b);
void arc6809Reset(struct Arc6809* p, const struct Arc6809Bus* b);
void arc6809Run(struct Arc6809* p, const struct Arc6809Bus* b, int64_t until);  // (may not be called from its own bus)
void arc6809Stop(void);  // for a board's functions, which it calls: the run that is on ends after this instruction
void arc6809Nmi(struct Arc6809* p);  // an edge
void arc6809Ask(struct Arc6809* p, uint8_t irq, uint8_t firq);  // sources whose lines are held low until the interrupt is taken
void arc6809Loaded(struct Arc6809* p);

// Which interrupt the next step takes, and what the board lets go of then
enum { ARC_6809_NONE, ARC_6809_IRQ, ARC_6809_FIRQ, ARC_6809_NMI };
static inline unsigned arc6809Next(const struct Arc6809* p) {
	return p->cpu.nmi && p->cpu.nmiArmed ? ARC_6809_NMI : p->firq && !(p->cpu.cc & M6809_F) ? ARC_6809_FIRQ
		: p->irq && !(p->cpu.cc & M6809_I) ? ARC_6809_IRQ : ARC_6809_NONE;
}
static inline void arc6809Taken(struct Arc6809* p, unsigned which) {
	if (which == ARC_6809_IRQ) {
		p->irq &= (uint8_t) ~p->irqOnce, p->irqOnce = 0;
	} else if (which == ARC_6809_FIRQ) {
		p->firq &= (uint8_t) ~p->firqOnce, p->firqOnce = 0;
	}
}

#endif
