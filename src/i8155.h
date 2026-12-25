/* Copyright (c) Curt Coder, AJR
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's machine/i8155.cpp (BSD-3-Clause). */

// Intel's 8155: 256 bytes of RAM, two ports of eight pins and one of six, and a timer of 14 bits that counts a clock of its own down, by twos. Its output
// is high for the first half of a count and low for the second, or low only for the count's last clock. (The ports' handshakes aren't here: no board uses
// them.) Times are in the timer's clocks, from the frame's start.

#ifndef ARQCADE_I8155_H
#define ARQCADE_I8155_H

#include <stdbool.h>
#include <stdint.h>

enum { I8155_COMMAND, I8155_A, I8155_B, I8155_C, I8155_LOW, I8155_HIGH };  // its registers. The first is read as its status
struct I8155 {                       // part of a board's state
	int64_t at;                      // when the half of a count under way is over
	int64_t pulse;                   // when the output goes low for the last clock, or INT64_MAX
	uint16_t length, count;          // the timer's as written, and the one under way, both with the two bits of its mode above them
	uint8_t command, reached;        // reached: a count is over, until the status is read
	uint8_t runs, second, output;    // second: that half is under way
	uint8_t latch[3];
	uint8_t spare[4];
	uint8_t ram[0x100];
};
struct I8155Wiring {
	uint8_t (*in)(unsigned port);                // the pins of port 0, 1 or 2 while it is an input; NULL for nothing
	void (*out)(unsigned port, uint8_t data);    // what a port that is an output has now
	void (*timer)(bool high);                    // the timer's output has changed
};

void i8155Power(struct I8155* c);
void i8155To(struct I8155* c, const struct I8155Wiring* w, int64_t now);
int64_t i8155Next(const struct I8155* c);        // when the timer's output may change next
// Both after i8155To
uint8_t i8155Read(struct I8155* c, const struct I8155Wiring* w, unsigned at, int64_t now);
void i8155Write(struct I8155* c, const struct I8155Wiring* w, unsigned at, uint8_t data, int64_t now);
void i8155Frame(struct I8155* c, int64_t clocks);
void i8155Loaded(struct I8155* c);

#endif
