/* Copyright (c) Ville Linde, Barry Rodewald, Carl, Philip Bennett
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/cpu/i386/i386.cpp (BSD-3-Clause): how many clocks each instruction takes. */

// Intel's 80386DX for boards: all of its own instructions, in real mode and in protected mode with segments of 16 and 32 bits.
//
// Not there, because no board needs it: pages (CR0's highest bit is kept and does nothing), more than one level of privilege, tasks, call gates, the
// virtual 8086, the segments' limits and rights (nothing is refused), and a coprocessor (its instructions are passed over).
//
// Memory is a table of pages of 4 KiB over the lowest 32 MiB of what `mask` leaves of an address; a page that is NULL is asked for with readOther and
// written with writeOther, 32 bits at a time: the address of a word of four bytes, and which of its bits are meant.
//
// The clock is the processor's own. `irq` is its INTR line, which vector() answers when the interrupt is taken (and lets go of, if the board does so).

#ifndef ARQCADE_CPU386_H
#define ARQCADE_CPU386_H

#include <stdbool.h>
#include <stdint.h>

enum { ARC386_PAGES = 8192, ARC386_PAGE = 0x1000 };

struct Arc386Segment {
	uint32_t base, limit;
	uint16_t selector;
	uint8_t rights, large;                       // large: 32-bit code, or a 32-bit stack pointer
};

struct Arc386 {
	int64_t clock;
	uint32_t r[8];                               // EAX ECX EDX EBX ESP EBP ESI EDI
	uint32_t eip;
	uint32_t zero, sign, parity, aux, carry, over;  // the flags, as what they are made of
	uint32_t cr[4], dr[8], tr[8];
	struct Arc386Segment seg[6];                 // ES CS SS DS FS GS
	struct Arc386Segment local, task;            // LDT and TSS
	uint32_t globalBase, vectorsBase;
	uint16_t globalLimit, vectorsLimit;
	uint16_t others;                             // the flags that no instruction makes: I/O's level (13, 12) and nested task (14)
	uint8_t enabled, down, trace;                // IF, DF, TF
	uint8_t later;                               // IF comes on behind the next instruction
	uint8_t halted;
	uint8_t irq;
	uint8_t held;                                // in reset
	uint8_t spare[3];
};

struct Arc386Bus {
	const uint8_t* read[ARC386_PAGES];
	uint8_t* write[ARC386_PAGES];
	uint32_t mask;
	uint32_t (*readOther)(uint32_t at, uint32_t mask);
	void (*writeOther)(uint32_t at, uint32_t data, uint32_t mask);
	uint32_t (*in)(uint16_t port, unsigned bytes);  // (either may be NULL)
	void (*out)(uint16_t port, uint32_t data, unsigned bytes);
	uint8_t (*vector)(void);
};

// Pages from start to end (its last byte), out of memory that holds them one after the other
void arc386Map(struct Arc386Bus* bus, uint32_t start, uint32_t end, const uint8_t* read, uint8_t* write);

void arc386Power(struct Arc386* which);
void arc386Reset(struct Arc386* which);
void arc386Run(struct Arc386* which, struct Arc386Bus* bus, int64_t until);
int64_t arc386Now(void);                         // the clock of the one that runs, at the start of its instruction
void arc386Stop(void);                           // ends its run behind this instruction
void arc386OnlyMemory(void);                     // for readOther: it was memory that only this processor writes, so a loop that reads it may be skipped
void arc386Frame(struct Arc386* which, int64_t passed);
void arc386Loaded(struct Arc386* which);

#endif
