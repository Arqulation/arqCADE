/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Intel's 8080A, and the 8085A, which has other timings, four more interrupts, a wire in and a wire out of its own, and some instructions
// that Intel never wrote about. It is used as the Z80 is (src/board.h).

#ifndef ARQCADE_CPU8080_H
#define ARQCADE_CPU8080_H

#include <stdbool.h>
#include <stdint.h>

enum { ARC_8085_RST55 = 1, ARC_8085_RST65 = 2, ARC_8085_RST75 = 4, ARC_8085_TRAP = 8 };  // the 8085's four more interrupts
struct Arc8080 {                 // part of a board's state
	int64_t clock, event;        // in its own states, from the frame's start; while it runs, clock is where its instruction ends
	uint16_t pc, sp;
	uint8_t r[8];                // B, C, D, E, H, L, the flags, A
	uint8_t irq;                 // the INT line (the 8085's INTR)
	uint8_t vector;              // the instruction that is on the bus when INT is taken: one of the eight RSTs, C7 to FF
	uint8_t held;                // held in reset
	uint8_t enabled;             // its INTE output: interrupts are let through
	uint8_t settling;            // the last instruction let them through, which counts from the next one's end
	uint8_t halted;
	// The 8085's
	uint8_t lines, waits, masks; // its other interrupts: the lines, TRAP and RST 7.5 since their edges, and those its program masks (the first three)
	uint8_t before;              // what INTE was when TRAP came, for the next RIM to tell: 0 or 1, or 2 for no TRAP
	uint8_t serial;              // its SOD output
	uint8_t everEnabled;         // INTE has been high since the power came on
};
struct Arc8080Bus {
	const uint8_t* read[256];    // memory, in pages of 256 bytes; where there is none, the calls below
	const uint8_t* fetch[256];   // the same for the first byte of each instruction, where a program is encrypted
	uint8_t* write[256];
	uint8_t (*readOther)(uint16_t address);
	void (*writeOther)(uint16_t address, uint8_t data);
	uint8_t (*in)(uint8_t port);
	void (*out)(uint8_t port, uint8_t data);
	void (*event)(int64_t now);  // called when the clock gets to Arc8080.event, which it sets anew
	void (*acknowledge)(void);   // INT is taken; may be NULL
	bool is8085;
	bool (*serial)(void);        // the 8085's SID input; may be NULL
};

void arc8080Map(struct Arc8080Bus* b, uint16_t start, uint16_t end, const void* read, void* write);  // whole pages; end: the last byte
void arc8080Power(struct Arc8080* p);
void arc8080Reset(struct Arc8080* p);
void arc8080Run(struct Arc8080* p, const struct Arc8080Bus* b, int64_t until);  // may be called from another's bus, never its own
void arc8085Lines(struct Arc8080* p, uint8_t lines);  // the four of the 8085 as they are now, a bit each
void arc8080Frame(struct Arc8080* p, int64_t states);
void arc8080Loaded(struct Arc8080* p);

#endif
