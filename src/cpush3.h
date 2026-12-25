/* Copyright (c) Jesus Ramos, R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later */

// Hitachi's SH7709S, an SH-3, as a board's processor: big-endian, with its cache of 16 KB and what a miss costs on its bus, its timers, its
// interrupt controller, its DMA controller and its ports. The MMU, the serial ports, the clock and the converters are registers and no more.
//
// After Hitachi's SH-3 Programming Manual and the SH7709S's hardware manual; what the bus takes is after MAME's cpu/sh/sh7709s.cpp, and
// what the timers do in the mode for comparing (flat) after its sh4tmu.cpp (BSD-3-Clause).
//
// Memory in areas 0 and 3 is longwords in the host's order. Everything else on the bus is asked for by its physical address, of 29 bits.

#ifndef ARQCADE_CPUSH3_H
#define ARQCADE_CPUSH3_H

#include <stdbool.h>
#include <stdint.h>

enum { ARC_SH3_SETS = 256, ARC_SH3_WAYS = 4, ARC_SH3_TIMERS = 3, ARC_SH3_DMAS = 4, ARC_SH3_LOW = 0x200, ARC_SH3_HIGH = 0x200 };
enum ArcSh3Port { ARC_SH3_A, ARC_SH3_B, ARC_SH3_C, ARC_SH3_D, ARC_SH3_E, ARC_SH3_F, ARC_SH3_G, ARC_SH3_H, ARC_SH3_J, ARC_SH3_K, ARC_SH3_L, ARC_SH3_SC };

struct ArcSh3Bus {
	const uint32_t* rom;                 // area 0, from its start on; its size is a power of two
	uint32_t romSize;
	uint32_t* ram;                       // area 3, likewise
	uint32_t ramSize;
	uint32_t (*read)(uint32_t address, int size);  // size: 1, 2 or 4 bytes; the value in its lowest bits
	void (*write)(uint32_t address, uint32_t data, int size);
	uint8_t (*pins)(unsigned port);      // a port's pins, from outside
	void (*latch)(unsigned port, uint8_t data);  // the program has written a port's register
	bool flat;                           // its memories take no time, its instructions and timers take what they do in MAME: to be compared with its interpreter
};

struct ArcSh3Timer {
	uint32_t constant, count;
	uint16_t control;
	uint16_t spare[3];
	int64_t since;                       // when it had this count
};
struct ArcSh3 {
	int64_t clock;                       // the core's clocks it has run from the frame's start
	uint32_t r[16], bank[8];             // R0 to R7 are those of the bank that SR selects, and bank has the other one's
	uint32_t pc, pr, gbr, vbr, mach, macl, spc, ssr;
	uint32_t sr, t;                      // T is kept apart
	uint32_t cache[ARC_SH3_SETS][ARC_SH3_WAYS];  // a set's lines, the one used last first: number << 2 | dirty << 1 | valid
	int64_t backUntil, chargedAt;        // until when a line is written back; when the last row of the SDRAM is closed
	int64_t event;                       // when a timer or the DMA has to be looked at next
	int64_t dmaEnd[ARC_SH3_DMAS];        // when a transfer that is under way ends
	struct ArcSh3Timer timer[ARC_SH3_TIMERS];
	uint32_t lastArea, lastRow;
	uint8_t low[ARC_SH3_LOW];            // the registers from FFFFFE00 on
	uint8_t high[ARC_SH3_HIGH];          // and those from A4000000 on, as bytes
	uint8_t latch[12];                   // the ports' own registers
	uint8_t dmaBusy;                     // a bit for each channel
	uint8_t sleeping;
	uint8_t level;                       // the interrupt that waits: its level, 0 for none, and its code
	uint8_t pinsLow;                     // IRQ0 to IRQ5: those that are low
	uint16_t code;
	uint8_t spare[6];
};

void arcSh3Power(struct ArcSh3* p, const struct ArcSh3Bus* b);
void arcSh3Run(struct ArcSh3* p, const struct ArcSh3Bus* b, int64_t until);
void arcSh3Pin(struct ArcSh3* p, unsigned n, bool low);  // IRQ0 to IRQ5
void arcSh3Frame(struct ArcSh3* p, int64_t clocks);
void arcSh3Loaded(struct ArcSh3* p, const struct ArcSh3Bus* b);

// While it runs, for the board's functions
int64_t arcSh3Now(void);
uint32_t arcSh3Pc(void);
void arcSh3Stop(void);
void arcSh3Steady(int64_t until);  // from read or pins: the same will be read again until then, so that a loop that waits for it can be passed over

#endif
