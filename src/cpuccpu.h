/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/cpu/ccpu/ccpu.cpp (BSD-3-Clause). */

// Cinematronics' processor of logic chips, 12 bits wide, whose instructions move the beam of a vector monitor. It waits for each picture's end.

#ifndef ARQCADE_CPUCCPU_H
#define ARQCADE_CPUCCPU_H

#include <stdbool.h>
#include <stdint.h>

struct ArcCcpu {               // part of a board's state
	int64_t clock;
	uint16_t pc, a, b, i, j, p, t;
	int16_t x, y;              // where the beam is
	uint16_t a0, nc;           // what its tests look at
	uint16_t compared, value;
	uint16_t sign[3];          // the sign comes two instructions late
	uint8_t second;            // the accumulator that is used: A or B
	uint8_t outside;           // the last answer of what is wired to it
	uint8_t waits;             // for the picture's end
	uint8_t missed;            // pictures since the program last said that it is alive
	uint8_t spare[6];
};
struct ArcCcpuBus {
	const uint8_t* (*opcodes)(uint16_t address);  // the byte at a program address
	uint16_t* ram;                                // 256 words; a board can change it on the way
	uint8_t (*in)(unsigned port);                 // one bit: 0 to 15 with the one accumulator, 16 to 23 with the other
	void (*out)(unsigned port, bool high);
	bool (*outside)(void);                        // what a JMI looks at, or NULL: the sign
	void (*line)(int x, int y, int toX, int toY, unsigned shift);
};

void arcCcpuPower(struct ArcCcpu* c);
void arcCcpuRun(struct ArcCcpu* c, const struct ArcCcpuBus* b, int64_t until);
void arcCcpuPicture(struct ArcCcpu* c);  // one ends
void arcCcpuFrame(struct ArcCcpu* c, int64_t cycles);
void arcCcpuLoaded(struct ArcCcpu* c);

#endif
