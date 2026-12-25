/* Copyright (c) Luca Elia
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cpu/tlcs90/tlcs90.cpp (BSD-3-Clause). */

// Toshiba's TLCS-90 with what the TMP90C840 has inside: 256 bytes of RAM, five timers, ports and interrupts. (Its 8 KiB of ROM, which the TMP90C841 goes
// without, are pages of the bus.) A program sees 64 KiB, and through IX and IY 1 MiB. Not there: the serial line, the A/D converter, DMA, the watchdog,
// the timers' outputs. Times are in clocks from the frame's start; an instruction takes two for each of its states.

#ifndef ARQCADE_TLCS90_H
#define ARQCADE_TLCS90_H

#include <stdbool.h>
#include <stdint.h>

enum { TLCS90_RAM = 0xFEC0, TLCS90_REGISTERS = 0xFFC0, TLCS90_REGISTERS_END = 0xFFF0 };
enum Tlcs90Line { TLCS90_NMI = 1, TLCS90_INT0 = 3, TLCS90_INT1 = 9, TLCS90_INT2 = 11 };  // (its interrupts, in the order they come first in)
struct Tlcs90Bus {
	const uint8_t* read[256];                  // pages of 256 bytes, of the first 64 KiB
	uint8_t* write[256];
	uint8_t (*readOther)(uint32_t address);
	void (*writeOther)(uint32_t address, uint8_t data);
	uint8_t (*in)(unsigned port);              // what is on a port's pins; NULL for all ones
	void (*out)(unsigned port, uint8_t data);  // a port is written: its pins that are outputs, the others 0. May be NULL
	void (*event)(int64_t now);                // called when the clock gets to Tlcs90.event, which it sets anew. May be NULL
};
struct Tlcs90 {                                // part of a board's state
	int64_t clock, event;
	int64_t next;                              // when a timer next comes to what it is compared with, and each of them
	int64_t at[5];
	int64_t start[5];                          // when each was last 0
	int64_t prescaler;                         // the same of what divides the clock for them
	uint8_t r[8], other[8];                    // B, C, D, E, H, L, A and F, and the second set
	uint16_t pc, sp, ix, iy;
	uint16_t asks, allowed;                    // interrupts
	uint8_t reg[48];                           // as last written
	uint8_t ram[TLCS90_REGISTERS - TLCS90_RAM];
	uint8_t count[4];                          // of a timer that counts how often the one before it matched
	uint8_t halted, enables, lines, longer;    // `longer`: see DJNZ
	uint8_t spare[4];
};

void tlcs90Map(struct Tlcs90Bus* b, uint16_t start, uint16_t end, const uint8_t* read, uint8_t* write);
void tlcs90Power(struct Tlcs90* p);
void tlcs90Reset(struct Tlcs90* p);
void tlcs90Run(struct Tlcs90* p, const struct Tlcs90Bus* bus, int64_t until);  // may be called from another's bus, never its own
int64_t tlcs90Now(void);                       // in the bus's functions
void tlcs90Set(struct Tlcs90* p, enum Tlcs90Line line, bool on);
void tlcs90Frame(struct Tlcs90* p, int64_t clocks);
void tlcs90Loaded(struct Tlcs90* p);

#endif
