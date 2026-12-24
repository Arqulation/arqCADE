/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Intel's 8257, which moves bytes between memory and the board over four channels while the processor stands still. After Intel's data sheet. A
// transfer takes four pulses of its clock. All that are asked for are done at once here, and the board holds the processor for as long as that took.

#ifndef ARQCADE_I8257_H
#define ARQCADE_I8257_H

#include <stdbool.h>
#include <stdint.h>

struct I8257 {            // part of a board's state
	uint16_t address[4], count[4];  // count: of the transfers still to do, less one
	uint8_t kind[4];      // 0 only counts, 1 writes to memory, 2 reads it
	uint8_t mode, status;
	uint8_t second;       // the next byte is a register's higher one
	uint8_t last;         // the channel that was served last
	uint8_t asked;        // the DREQ inputs, a bit each
	uint8_t spare[3];
};
struct I8257Wiring {
	uint8_t (*read)(uint16_t address);                   // memory
	void (*write)(uint16_t address, uint8_t data);
	uint8_t (*from)(unsigned channel);                   // the board's side
	void (*to)(unsigned channel, uint8_t data);
	bool crossed;         // the lines for reading and writing are the other way round, and so is what kind means
};

void i8257Power(struct I8257* d);
uint8_t i8257Read(struct I8257* d, const struct I8257Wiring* w, unsigned at);
void i8257Write(struct I8257* d, const struct I8257Wiring* w, unsigned at, uint8_t data);
unsigned i8257Run(struct I8257* d, const struct I8257Wiring* w);  // what is asked for now; gives how long it took, in pulses of its clock
void i8257Loaded(struct I8257* d);

#endif
