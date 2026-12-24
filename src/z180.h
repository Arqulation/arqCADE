/* Copyright (c) Juergen Buchmueller
 * Copyright (c) AJR
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cpu/z180/z180.cpp and hd647180x.cpp (BSD-3-Clause), and Hitachi's HD647180X hardware manual (U94, 1988). */

// Hitachi's HD64180, which Zilog sells as the Z80180, and the HD647180X, the same with 16 KiB of ROM, 512 bytes of RAM and seven ports inside: a Z80
// with some instructions more and fewer states for the others, and a memory management unit that maps its 64 KiB into 1 MiB. The Z80's instructions are
// Arqulators'; what is here is the rest. Its two timers are, but of its serial ports only what a program sees when nobody is at the other end, and the DMA
// from and to ports isn't: no board uses them yet.
//
// It runs at half its crystal. Times are in its states from the frame's start, as with struct ArcZ80. Zilog's Z8S180 (`fast`) can run at the whole crystal, if
// its program says so: its times are in the crystal's clocks.

#ifndef ARQCADE_Z180_H
#define ARQCADE_Z180_H

#include "board.h"

struct ArcZ180Bus {
	const uint8_t* read[256];               // pages of 4 KiB of the 1 MiB; NULL for the functions
	uint8_t* write[256];
	uint8_t (*readOther)(uint32_t address);
	void (*writeOther)(uint32_t address, uint8_t data);
	uint8_t (*in)(uint16_t port);           // those outside; the ones of the chip itself (0 to 3F, or to 7F of the HD647180X) don't come here
	void (*out)(uint16_t port, uint8_t data);
	void (*event)(int64_t now);             // at the time `event`; it sets the next
	void (*acknowledge)(void);              // /INT0 is taken
	const uint8_t* rom;                     // the HD647180X's 16 KiB, which this is then
	uint8_t (*pins)(unsigned port);         // what comes in at its ports, A to G; NULL for all high
	void (*drives)(unsigned port, uint8_t data, uint8_t which);  // and what goes out, on the pins whose bits are set in `which`; may be NULL
	bool fast;                              // it is a Z8S180
	bool alone;                             // no cable is at its first serial port, whose /CTS is high then
};
struct ArcZ180 {
	struct Z80 cpu;
	int64_t clock, event;                   // the next time it has to stop for the board (INT64_MAX: none)
	uint8_t irq[3], nmi;                    // /INT0, /INT1 and /INT2 are low; an NMI has come
	uint8_t vector;                         // on the bus when /INT0 is taken
	uint8_t held;                           // by /RESET
	uint8_t sleeps;                         // after SLP
	uint8_t phase;                          // of the ten states in which its free counter counts once, and its timers every other time
	uint8_t io[128];                        // the registers of its own
	uint8_t ram[512];
	uint32_t pages[16];                     // where the 4 KiB pages of its 64 KiB are, from the registers
	uint8_t high[2];                        // the timers' upper bytes, as they were when the lower ones were read
	uint8_t seen, calls;                    // a bit for each timer: its control or its count has been read since its flag; MAME: it interrupts
	uint8_t spare[4];
};

void arcZ180Map(struct ArcZ180Bus* bus, uint32_t start, uint32_t end, const void* read, void* write);
void arcZ180Power(struct ArcZ180* p);
void arcZ180Reset(struct ArcZ180* p);
void arcZ180Run(struct ArcZ180* p, const struct ArcZ180Bus* bus, int64_t until);  // may be called while another processor is in the middle of an access
int64_t arcZ180Now(void);                   // during an access, or an event
void arcZ180Frame(struct ArcZ180* p, int64_t states);
void arcZ180Loaded(struct ArcZ180* p);

#endif
