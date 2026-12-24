/* Copyright (c) Mariusz Wojcieszek, R. Belmont, Joseph Zatarski
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 * After MAME 0.289's devices/machine/mc68681.cpp (BSD-3-Clause); see LICENSES/BSD-3-Clause-MAME.txt. */

// Motorola's MC68681, which has two serial channels, a timer, and eight outputs and six inputs of any use. The boards here have
// nothing on its serial lines: what a program sends is gone at once, and nothing comes in.

#ifndef ARQCADE_MC68681_H
#define ARQCADE_MC68681_H

#include <stdbool.h>
#include <stdint.h>

#define MC68681_NEVER INT64_MAX

struct Mc68681 {
	int64_t due;              // the clock at which the count runs out, MC68681_NEVER while it is stopped
	uint16_t preset;
	uint8_t source, mask, status, outputs, wiring, vector;
	uint8_t half;             // the timer's output, which turns each time the count runs out
	uint8_t taken;            // its vector was read for the interrupt that it asks for
	struct Mc68681Channel {
		uint8_t mode[2], next, ready;  // next: which mode register is next; ready: the transmitter is on
	} channel[2];
	uint8_t spare[4];
};

// All with the time by its own clock (X1, of about 4 MHz)
void mc68681Power(struct Mc68681* chip);
void mc68681To(struct Mc68681* chip, int64_t now);
uint8_t mc68681Read(struct Mc68681* chip, unsigned n, int64_t now, uint8_t inputs);
void mc68681Write(struct Mc68681* chip, unsigned n, uint8_t data, int64_t now);
uint8_t mc68681Vector(struct Mc68681* chip);
static inline bool mc68681Asks(const struct Mc68681* chip) {
	return chip->status & chip->mask;
}
uint8_t mc68681Pins(const struct Mc68681* chip);   // OP0 to OP7
void mc68681Frame(struct Mc68681* chip, int64_t clocks);
void mc68681Loaded(struct Mc68681* chip);

#endif
