/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/cpu/xa/xa.cpp and xa_ops.cpp (BSD-3-Clause), and Philips' XA user guide where those have no instruction. */

// Philips' 80C51XA: a processor of 16 bits that an 8051's program can be translated for, here with its program of up to 64 KB and 2 KB of RAM inside. It is
// kept to its first page of 64 KB (the bit PZ of SCR is set). Its timers, serial ports and watchdog aren't here: their registers read as 0.

#ifndef ARQCADE_CPUXA_H
#define ARQCADE_CPUXA_H

#include <stdbool.h>
#include <stdint.h>

enum { ARC_XA_ROM = 0x10000, ARC_XA_RAM = 0x800, ARC_XA_IRQS = 4 };

struct ArcXaBus {
	const uint8_t* rom;                              // ARC_XA_ROM bytes
	uint8_t (*in)(unsigned port);                    // what a port's pins read as
	void (*out)(unsigned port, uint8_t data);
};
struct ArcXa {
	int64_t clock;            // the cycles it has run from the frame's start
	uint16_t r[19];           // four banks of R0 to R3, then R4 to R6
	uint16_t user, system;    // its two stack pointers, one of which is R7
	uint16_t pc;
	uint8_t flags, mode;      // PSWL and PSWH
	uint8_t enabled;          // IEL
	uint8_t asked;            // a bit for each interrupt that waits: 0 and 2 are the pins' falling edges
	uint8_t serving;
	uint8_t scr;
	uint8_t ports[8];         // how each pin drives: PxCFGA, then PxCFGB
	uint8_t spare[4];
	uint8_t ram[ARC_XA_RAM];
};

void arcXaReset(struct ArcXa* p, const struct ArcXaBus* bus);
void arcXaRun(struct ArcXa* p, const struct ArcXaBus* bus, int64_t until);
// While it runs, for the board's functions: its time, and its run ended after this instruction
int64_t arcXaNow(void);
void arcXaStop(void);
static inline void arcXaAsk(struct ArcXa* p, unsigned which) {
	p->asked |= (uint8_t) (1u << which);
}
static inline void arcXaFrame(struct ArcXa* p, int64_t cycles) {
	p->clock -= cycles;
}
void arcXaLoaded(struct ArcXa* p);

#endif
