/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The boards' NEC V20s, V30s, V33s, V25s and V35s, on one compiled copy of Arqulators' (cpu/nec) for each kind: what board.h has for the Z80

#ifndef ARQCADE_CPUNEC_H
#define ARQCADE_CPUNEC_H

#include "nec.h"

#include <stdbool.h>
#include <stdint.h>

enum ArcNecKind { ARC_V20, ARC_V25, ARC_V30, ARC_V33, ARC_V35 };

// Its 1 MiB in pages of 1 KiB: pointers for plain memory (words lower byte first), and the board's functions for the rest. The V30, V33 and
// V35 ask for a word at a time, from even addresses; a mask has 00ff for the even byte and ff00 for the odd one, and what is
// written as a byte is in both. The V20 and V25 ask for a byte at any address, with 00ff.
enum { ARC_NEC_PAGE = 10, ARC_NEC_PAGES = 1 << (20 - ARC_NEC_PAGE) };
struct ArcNecBus {
	enum ArcNecKind kind;
	const uint8_t* read[ARC_NEC_PAGES];
	uint8_t* write[ARC_NEC_PAGES];
	uint16_t (*readOther)(uint32_t address, uint16_t mask);
	void (*writeOther)(uint32_t address, uint16_t data, uint16_t mask);
	uint16_t (*in)(uint16_t port, uint16_t mask);  // ports, the same way; NULL where there are none
	void (*out)(uint16_t port, uint16_t data, uint16_t mask);
	uint8_t (*vector)(void);     // INT is taken: gives the number on the bus, and may lower the line; NULL for ArcNec.vector
	void (*event)(int64_t now);  // called when the clock gets to ArcNec.event, which it sets anew
	// The V25 and V35 alone
	const uint8_t* opcodes;      // what each opcode stands for, on those that are encrypted; else NULL
	uint8_t (*portIn)(unsigned n);  // ports 0 to 2, and 3 for PT; NULL where nothing is wired
	void (*portOut)(unsigned n, uint8_t data);
};
struct ArcNec {
	struct Nec cpu;
	int64_t event;      // INT64_MAX for none; its time, like the clock (cpu.clock), counts from the frame's start
	int64_t cut, gap;   // MAME-like: when MAME next ends its turn for the sound's sake, and how often it does, in 2^-16 cycles
	uint8_t irq;        // the INT line
	uint8_t nmi;        // an edge on NMI waits
	uint8_t vector;     // what is on the bus when INT is taken
	uint8_t held;       // held in reset
	uint8_t edges, pins;  // INTP0 to INTP2 of the V25 and V35: rising edges that wait, and the lines (arcNecPin)
	uint8_t polls;      // the POLL pin is high: a POLL instruction doesn't end
	uint8_t spare;
};
// The clock counts the cycles of the V20, V30 and V33. A V25's or V35's counts those that its pins get, two to eight for each of its own.
void arcNecMap(struct ArcNecBus* b, uint32_t start, uint32_t end, const void* read, void* write);  // end: its last byte
void arcNecPower(struct ArcNec* p, struct ArcNecBus* b);
void arcNecReset(struct ArcNec* p, struct ArcNecBus* b);
void arcNecRun(struct ArcNec* p, struct ArcNecBus* b, int64_t until);  // may be called from another's bus, never its own
int64_t arcNecNow(void);   // while one runs: its time
void arcNecStop(void);     // and its run ended after this instruction
void arcNecPin(struct ArcNec* p, unsigned n, bool line);  // INTP0 to INTP2: an interrupt at each rising edge
void arcNecFrame(struct ArcNec* p, struct ArcNecBus* b, int64_t cycles);
void arcNecLoaded(struct ArcNec* p, struct ArcNecBus* b);

// Of the files that have one kind each (cpuv20.c and so on)
struct ArcNecCore {
	void (*reset)(struct ArcNec* p, struct ArcNecBus* b);
	void (*run)(struct ArcNec* p, struct ArcNecBus* b, int64_t until);
	int64_t (*now)(void);
	void (*stop)(void);
	void (*frame)(struct ArcNec* p, int64_t cycles);
	void (*loaded)(struct ArcNec* p, struct ArcNecBus* b);
};
extern const struct ArcNecCore arcV20, arcV25, arcV30, arcV33, arcV35;

#endif
