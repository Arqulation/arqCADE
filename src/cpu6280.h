/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Hudson's HuC6280 as a board's processor, on arqPCE's instructions, a bus access to each of its cycles: a 65C02 with 8 KiB pages in 2 MiB
// of memory, a timer and an interrupt controller on the chip. (Its sound generator is used by none of these boards.) Times are in ticks
// of the crystal, of which it makes a cycle from three at high speed and from twelve at low.

#ifndef ARQCADE_CPU6280_H
#define ARQCADE_CPU6280_H

#include <stdbool.h>
#include <stdint.h>

#include "huc6280.h"

struct Arc6280 {       // part of a board's state; its clock, from the frame's start, is cpu.clock
	int64_t event;
	struct HuC6280 cpu;
	uint8_t held;      // in reset
	uint8_t slow;      // its timer takes so many times 1,024 cycles to a step: 1, but for a comparison with MAME, which has 2 on some boards
	uint8_t spare[2];
};
struct Arc6280Bus {
	const uint8_t* read[256];  // memory, in banks of 8 KiB; where there is none, the calls below
	uint8_t* write[256];
	uint8_t (*readOther)(uint32_t address);  // 21 bits of it
	void (*writeOther)(uint32_t address, uint8_t data);
	void (*store)(unsigned n, uint8_t data);  // ST0, ST1 and ST2, which write to a chip that the PC Engine has; may be NULL
	uint8_t (*in)(void);                      // the pins of its port; may be NULL
	void (*out)(uint8_t data);
	void (*event)(int64_t now);               // called when the clock gets to Arc6280.event, which it sets anew
	void (*acknowledge)(unsigned line);       // the interrupt is taken: HUC6280_IRQ1, HUC6280_IRQ2; may be NULL
};

void arc6280Map(struct Arc6280Bus* b, unsigned start, unsigned end, const uint8_t* read, uint8_t* write);  // whole banks, up to end
void arc6280Power(struct Arc6280* p, const struct Arc6280Bus* b);
void arc6280Reset(struct Arc6280* p, const struct Arc6280Bus* b);
void arc6280Line(struct Arc6280* p, unsigned line, bool active);  // HUC6280_IRQ1 or HUC6280_IRQ2. (NMI: cpu.nmi = true, at the edge)
void arc6280Run(struct Arc6280* p, const struct Arc6280Bus* b, int64_t until);  // (may not be called from its own bus)
void arc6280Frame(struct Arc6280* p, int64_t ticks);
void arc6280Loaded(struct Arc6280* p);

#endif
