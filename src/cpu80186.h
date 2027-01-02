/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Intel's 80186: an 8086 with more instructions, on a bus of 16 bits, and on the same chip an interrupt controller, three timers, two DMA channels and
// the decoders for what is around it. It is used as the 8088 is (src/cpu8088.h).
//
// Its cycles are those that Intel's sheet gives for each instruction. Not counted: those it waits for its program's words, and the way into an
// interrupt's routine.
//
// Left out: its registers in memory in place of ports (bit 12 of its relocation register), and the iRMX mode of its interrupt controller (bit 14).

#ifndef ARQCADE_CPU80186_H
#define ARQCADE_CPU80186_H

#include "cpu8088.h"

enum { ARC_80186_TIMERS = 3, ARC_80186_CHANNELS = 2, ARC_80186_OUTSIDE = 4 };
struct Arc80186 {                // part of a board's state
	int64_t clock, event;        // from the frame's start, as the next; event: INT64_MAX for none
	int64_t runsOut[ARC_80186_TIMERS];  // when each timer comes to its end: INT64_MAX while none of them counts by itself
	struct Arc80186Dma {
		uint32_t source, target;
		uint16_t count, control;
		uint8_t asked;           // its DRQ pin
		uint8_t spare[3];
	} dma[ARC_80186_CHANNELS];
	struct Arc80186Timer {
		uint16_t count, most[2], control;
	} timer[ARC_80186_TIMERS];
	uint16_t r[8];               // AX, CX, DX, BX, SP, BP, SI, DI
	uint16_t segment[4];         // ES, CS, SS, DS
	uint16_t pc, flags;
	uint16_t place;              // the relocation register: where its own ports are
	uint16_t selects[5];         // UMCS, LMCS, PACS, MMCS, MPCS
	// The interrupt controller
	uint16_t asks, serves, causes, found, takes;  // who asks, who is being served, which timers ask, what it found last, and whom that serves
	uint16_t mask;               // the lowest priority that is let through
	uint8_t timers, channels[ARC_80186_CHANNELS], outside[ARC_80186_OUTSIDE];  // the control registers: each one's priority, and whether it is off
	uint8_t pins;                // INT0 to INT3
	uint8_t irq;                 // the controller asks
	uint8_t nmi;                 // an edge on NMI waits
	uint8_t test;                // its TEST input is low
	uint8_t held;                // held in reset
	uint8_t halted, deaf, trap;  // as an 8088's
	uint8_t settles;             // instructions until a changed DMA channel starts
	uint8_t last;                // the channel whose turn it was
	uint8_t spare[7];
};
struct Arc80186Bus {
	const uint8_t* read[ARC_8088_PAGES];  // memory, in pages of 1 KiB; where there is none, the calls below
	uint8_t* write[ARC_8088_PAGES];
	// Of words, at even addresses: the mask has 00FF for the lower byte and FF00 for the upper
	uint16_t (*readOther)(uint32_t address, uint16_t mask);
	void (*writeOther)(uint32_t address, uint16_t data, uint16_t mask);
	uint16_t (*in)(uint16_t port, uint16_t mask);
	void (*out)(uint16_t port, uint16_t data, uint16_t mask);
	void (*selected)(unsigned which, uint16_t data);  // a register of its decoders is written: 0 UMCS, 1 LMCS, 2 PACS, 3 MMCS, 4 MPCS, 5 the relocation register. Where that has them in memory (its bit 12), no page may cover them; or NULL
	void (*timerOut)(unsigned which, bool high);      // the output of timer 0 or 1; or NULL
	void (*event)(int64_t now);           // called when the clock gets to Arc80186.event, which it sets anew
};

void arc80186Map(struct Arc80186Bus* b, uint32_t start, uint32_t end, const void* read, void* write);  // whole pages; end: the last byte
void arc80186Power(struct Arc80186* p);
void arc80186Reset(struct Arc80186* p);
void arc80186Run(struct Arc80186* p, const struct Arc80186Bus* b, int64_t until);  // may be called from another's bus, never its own
int64_t arc80186Now(void);                                      // while it runs: its time
void arc80186Stop(void);                                        // its run ends after this instruction
void arc80186Pin(struct Arc80186* p, unsigned n, bool high);    // INT0 to INT3
void arc80186Ask(struct Arc80186* p, unsigned channel, bool high);  // DRQ0 and DRQ1
void arc80186Frame(struct Arc80186* p, int64_t cycles);
void arc80186Loaded(struct Arc80186* p);

#endif
