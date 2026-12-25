// Copyright (c) 2026 Magnominus
//
// SPDX-License-Identifier: GPL-2.0-or-later

// Mitsubishi's M37450: their 740, a 6502 with bit instructions, short calls and a flag that lets the arithmetic work on a byte of memory instead of the
// accumulator; with 448 bytes of RAM, four ports and a converter for eight levels inside. Namco has it on its boards as the C68, which looks after the
// switches. Its timers and its serial port aren't here: no board uses them.

#ifndef ARQCADE_CPU37450_H
#define ARQCADE_CPU37450_H

#include <stdbool.h>
#include <stdint.h>

enum { ARC_37450_INT1 = 0x04, ARC_37450_INT2 = 0x08, ARC_37450_INT3 = 0x10 };  // its pins, as in the first of its two bytes of requests

struct Arc37450 {            // part of a board's state
	int64_t clock;           // in its own cycles, each four of its crystal's, from the frame's start
	int64_t converted;       // when the converter has its answer, or −1
	uint16_t pc;
	uint8_t a, x, y, s, flags;
	uint8_t onMemory;        // the arithmetic works on the byte at X
	uint8_t masked;          // the flags as they were when it last looked for an interrupt
	uint8_t taken;           // an interrupt comes next
	uint8_t waits;           // for one, in WIT or STP
	uint8_t held;            // in reset
	uint8_t asks[2], lets[2];  // its interrupts: which ask, which may
	uint8_t vector;          // of the last that asked: how many before the first
	uint8_t converter;
	uint8_t latch[4], driven[4];  // its ports 3 to 6
	uint8_t spare[6];
	uint8_t ram[0x200];
};
struct Arc37450Bus {
	const uint8_t* read[256];                     // from page 2 on; where there is none, the calls below
	uint8_t (*readOther)(uint16_t address);
	void (*writeOther)(uint16_t address, uint8_t data);
	uint8_t (*in)(unsigned port);                 // 3 to 6
	void (*out)(unsigned port, uint8_t data);
	uint8_t (*level)(unsigned input);             // what the converter finds
};

void arc37450Power(struct Arc37450* p);
void arc37450Reset(struct Arc37450* p);           // at its next cycle
void arc37450Run(struct Arc37450* p, const struct Arc37450Bus* b, int64_t until);
void arc37450Pin(struct Arc37450* p, uint8_t which, bool isLow, int64_t now);
static inline void arc37450Frame(struct Arc37450* p, int64_t cycles) {
	p->clock -= cycles;
	p->converted -= p->converted < 0 ? 0 : cycles;
}
void arc37450Loaded(struct Arc37450* p);

#endif
