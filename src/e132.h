/* Copyright (c) Pierpaolo Prazzoli
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/cpu/e132xs/e132xs.cpp, e132xs.h, e132xsop.hxx and e1defs.h (BSD-3-Clause). */

// Hyperstone's E1-16 and E1-32 (also Hynix's GMS30C2116 to 2232) as a board's processor: 32 bits, big-endian, with 32 global registers, a stack
// whose top are 64 local ones, 4 to 16 KiB of RAM inside, a timer and seven interrupt lines.
//
// Times are in cycles of its core (behind the clock multiplier) from the frame's start. As in MAME an instruction takes the cycles that it has in the
// manual when nothing has to be waited for: neither a slow memory nor a register that is still being loaded.

#ifndef ARQCADE_E132_H
#define ARQCADE_E132_H

#include <stdbool.h>
#include <stdint.h>

enum E132Kind { E132_16T, E132_32T, E132_16X, E132_32X, E132_16XS, E132_32XS };  // T: 4 KiB inside, X: 8, XS: 16; E1-16: 16 bits of data bus
enum { E132_INT1, E132_INT2, E132_INT3, E132_INT4, E132_IO1, E132_IO2, E132_IO3, E132_LINES };

// Memory is mapped by 64 KiB, words of 16 bits in the host's order, the upper half of 32 bits first. The rest is asked for 16 bits at a time, with the bytes
// wanted in the mask. Ports: the number is what the processor has on its bus from address bit 13 on
struct E132Bus {
	enum E132Kind kind;
	uint16_t (*readOther)(uint32_t address, uint16_t mask);
	void (*writeOther)(uint32_t address, uint16_t data, uint16_t mask);
	uint32_t (*in)(uint32_t port);
	void (*out)(uint32_t port, uint32_t data);
	void (*acknowledge)(unsigned line);      // its interrupt is taken; may be NULL
	const uint16_t* read[0x10000];
	uint16_t* write[0x10000];
	// A picture that writeOther has, for compiled code, which stores into it by itself: 16 bits at a time, but none that have a bit of `clear`. Bytes
	// don't get there. size: 0 for none
	struct E132Over {
		uint32_t from, size;                 // (whole words)
		uint16_t* to;
		uint16_t clear;
	} over;
};
struct E132 {
	uint32_t global[32], local[64];          // (the first two globals, PC and SR, are kept apart while it runs)
	uint32_t trapEntry, delayed;             // where a delayed branch goes
	int64_t clock;                           // the cycles it has run from the frame's start
	int64_t timerFrom, timerDue;             // the clock at which the timer stood at timerWas; when it interrupts next (INT64_MAX: never)
	uint32_t timerWas;
	uint16_t tick;                           // the clocks that a step of the timer takes
	uint8_t scale;                           // the cycles of one of its clocks are 1 << scale
	uint8_t slot, blocked;                   // the next instruction is the one behind a delayed branch; no interrupt before the next one
	uint8_t timerAsks, rescales;             // the timer's interrupt waits; TPR is about to count
	uint8_t down, downArmed;                 // it sleeps until an interrupt
	uint8_t spare[3];
	uint16_t inner[0x2000];                  // the memory inside
};

void e132Map(struct E132Bus* b, uint32_t start, uint32_t end, const void* read, void* write);  // end: its last byte
void e132Power(struct E132* p, struct E132Bus* b);
void e132Run(struct E132* p, struct E132Bus* b, int64_t until);
void e132Line(struct E132* p, unsigned line, bool on);  // also while it runs
// While it runs, for the board's functions
int64_t e132Now(void);
void e132Stop(void);                         // its run ends after this instruction
void e132Wait(unsigned cycles);
void e132Steady(void);                       // what `in` or `readOther` gives here stays the same until the run ends: a loop that waits for it can be cut short
uint32_t e132Pc(void);                       // where the next instruction is
void e132Frame(struct E132* p, int64_t cycles);
void e132Loaded(struct E132* p);

#endif
