// Copyright (c) 2026 Magnominus
//
// SPDX-License-Identifier: GPL-2.0-or-later

// Hitachi's HD63705Z0: a 6805 in CMOS with 64 KB of addresses, 384 bytes of RAM and 8 KB of program inside, and a converter for levels. Namco has it on
// its boards as the C65, which looks after the switches. Its timers and its serial port aren't here: no board uses them.

#ifndef ARQCADE_CPU63705_H
#define ARQCADE_CPU63705_H

#include <stdbool.h>
#include <stdint.h>

enum Arc63705Ask {        // in the order in which they are served; the first of all isn't masked
	ARC_63705_PIN, ARC_63705_PIN2, ARC_63705_CONVERTED, ARC_63705_TIMER, ARC_63705_TIMER2, ARC_63705_TIMER3, ARC_63705_PARALLEL, ARC_63705_SERIAL,
	ARC_63705_NMI
};
struct Arc63705 {         // part of a board's state
	int64_t clock;        // in its own cycles, each four of its crystal's, from the frame's start
	uint16_t pc, sp;
	uint16_t asks;        // a bit for each of the above, until it is served
	uint8_t a, x, cc;
	uint8_t held;         // in reset
	uint8_t spare[6];
	uint8_t ram[0x180];   // from 40 on
};
struct Arc63705Bus {
	const uint8_t* read[256];               // memory, in pages of 256 bytes; where there is none, the calls below
	uint8_t (*readOther)(uint16_t address);
	void (*writeOther)(uint16_t address, uint8_t data);  // everything that isn't its RAM
};

void arc63705Power(struct Arc63705* p, const struct Arc63705Bus* b);
void arc63705Reset(struct Arc63705* p, const struct Arc63705Bus* b);
void arc63705Run(struct Arc63705* p, const struct Arc63705Bus* b, int64_t until);
static inline void arc63705Ask(struct Arc63705* p, enum Arc63705Ask what) {
	p->asks |= (uint16_t) (1u << what);
}
static inline void arc63705Frame(struct Arc63705* p, int64_t cycles) {
	p->clock -= cycles;
}
void arc63705Loaded(struct Arc63705* p);

#endif
