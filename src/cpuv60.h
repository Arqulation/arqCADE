/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The boards' NEC V60s and V70s, on one compiled copy of Arqulators' (cpu/v60): what board.h has for the 68000

#ifndef ARQCADE_CPUV60_H
#define ARQCADE_CPUV60_H

#include "v60.h"

#include <stdbool.h>
#include <stdint.h>

// Its 16 MiB in pages of 4 KiB: pointers for plain memory, and the board's functions for the rest, a word at a time from even
// addresses. A mask has 00ff for the even byte and ff00 for the odd one.
enum { ARC_V60_PAGE = 12, ARC_V60_PAGES = 1 << (24 - ARC_V60_PAGE), ARC_V60_STEP = 8 };
struct ArcV60Bus {
	const uint8_t* read[ARC_V60_PAGES];
	uint8_t* write[ARC_V60_PAGES];
	uint16_t (*readOther)(uint32_t address, uint16_t mask);
	void (*writeOther)(uint32_t address, uint16_t data, uint16_t mask);
	uint8_t (*vector)(void);  // what the board answers an interrupt with, less 0x40
};
struct ArcV60 {
	struct V60 cpu;
	int64_t clock;      // the cycles it has run from the frame's start
	uint8_t dead;       // it met an instruction it doesn't have, and stands still
	uint8_t spare[7];
};
void arcV60Power(struct ArcV60* p, bool v70);
void arcV60Run(struct ArcV60* p, struct ArcV60Bus* b, int64_t until);
void arcV60Irq(struct ArcV60* p, bool line);  // at any time: taken after the instruction that runs, if it runs
// While one runs, for the board's functions: its time, and its run ended after this instruction
int64_t arcV60Now(void);
void arcV60Stop(void);
void arcV60Loaded(void);  // the memory may be another: after a state was loaded

// The same with 26 of a V70's 32 address lines: 64 MiB, which such boards repeat (src/cpuv70.c). Its state is the same struct.
enum { ARC_V70_PAGES = 1 << (26 - ARC_V60_PAGE) };
struct ArcV70Bus {
	const uint8_t* read[ARC_V70_PAGES];
	uint8_t* write[ARC_V70_PAGES];
	uint16_t (*readOther)(uint32_t address, uint16_t mask);
	void (*writeOther)(uint32_t address, uint16_t data, uint16_t mask);
	uint8_t (*vector)(void);
};
void arcV70Power(struct ArcV60* p, bool v70);
void arcV70Run(struct ArcV60* p, struct ArcV70Bus* b, int64_t until);
void arcV70Irq(struct ArcV60* p, bool line);
int64_t arcV70Now(void);
void arcV70Stop(void);
void arcV70Loaded(void);

#endif
