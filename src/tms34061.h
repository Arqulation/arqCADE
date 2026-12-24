/* Copyright (c) Zsolt Vasvari, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's video/tms34061.cpp (BSD-3-Clause). */

// Texas Instruments' TMS34061, which looks after video memories: it makes the picture's timing, asks for an interrupt at a line, and gives a program
// ways to the memory: by row and column, by an X and a Y of its own that move with each access, or a whole row at once through the memories' shift
// registers. The memory is the board's, a byte a place; many boards have another one beside it, which takes what a latch holds with every write.
//
// Its lines count from the vertical sync's beginning; `tms34061Line` and `tms34061Dot` say where in what is seen the interrupt lies.

#ifndef ARQCADE_TMS34061_H
#define ARQCADE_TMS34061_H

#include <stdbool.h>
#include <stdint.h>

enum { TMS34061_ROW = 0x100 };       // bytes to a row, on the boards here
enum Tms34061Register {
	TMS34061_SYNC_END, TMS34061_BLANK_END, TMS34061_BLANK_START, TMS34061_TOTAL,          // across, in clocks,
	TMS34061_V_SYNC_END, TMS34061_V_BLANK_END, TMS34061_V_BLANK_START, TMS34061_V_TOTAL,  // and down
	TMS34061_STEP, TMS34061_START, TMS34061_INTERRUPT, TMS34061_CONTROL_1, TMS34061_CONTROL_2, TMS34061_STATUS, TMS34061_XY_OFFSET, TMS34061_XY,
	TMS34061_ADDRESS, TMS34061_LINE, TMS34061_REGISTERS
};
struct Tms34061 {                    // part of a board's state
	uint16_t registers[TMS34061_REGISTERS];
	uint8_t shifter[TMS34061_ROW];
	uint8_t latch;
	uint8_t spare[3];
};
struct Tms34061Memory {
	uint8_t* data;
	uint8_t* latched;                // or NULL
	uint32_t size;                   // of each: a power of two
};

void tms34061Power(struct Tms34061* t);
// function: 0 and 2 the registers, 1 at X and Y, 3 at a row and a column, 4 the shift register into a row, 5 a row into it
void tms34061Write(struct Tms34061* t, const struct Tms34061Memory* m, unsigned function, unsigned row, unsigned column, uint8_t data);
uint8_t tms34061Read(struct Tms34061* t, const struct Tms34061Memory* m, unsigned function, unsigned row, unsigned column, unsigned line);
static inline bool tms34061Shows(unsigned function, unsigned column) {  // whether a write there changes the picture's shape or place
	return !(function & 5) && (column >> 2 <= TMS34061_START || column >> 2 == TMS34061_CONTROL_2);
}
static inline bool tms34061Times(unsigned function, unsigned column) {  // or when the interrupt comes
	return !(function & 5) && column >> 2 == TMS34061_INTERRUPT;
}
unsigned tms34061Line(const struct Tms34061* t);  // the line of the interrupt, from the first that is seen
void tms34061Met(struct Tms34061* t);             // the beam is there
static inline bool tms34061Asks(const struct Tms34061* t) {
	return (t->registers[TMS34061_STATUS] & 1) && (t->registers[TMS34061_CONTROL_1] & 0x0400);
}
static inline bool tms34061Blank(const struct Tms34061* t) {
	return !(t->registers[TMS34061_CONTROL_2] & 0x2000);
}
uint32_t tms34061Start(const struct Tms34061* t, uint32_t size);  // where the picture begins

#endif
