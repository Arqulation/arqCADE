/* Copyright (c) Steve Ellenoff, R. Belmont, Ryan Holtz
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later */

// An ARM as a board's processor, on the arq emulators' shared one (arqulators/cpu/arm): the functions arcArm… are an ARM7TDMI's, arcArm9… an ARM946E-S's.
//
// The ARM7TDMI's bus has no wait states here: an access is a cycle. How long an ARM946E-S takes behind its caches depends on memories that nobody has
// measured on these boards, so its instructions take what MAME's cpu/arm7 (BSD-3-Clause) gives them, which is three cycles for most. The MAME-like mode
// has those times for both.
//
// The addresses are divided into areas of 16 MB, and each may have memory from its start on. The bytes of a longword lie with the lowest first, so a
// 16-bit processor's words (which are in the host's order) are its halfwords. Everything else is asked for by longwords.
//
// A short loop that waits for something is passed over up to the end of the run. What a board's function answers counts as something that may be another
// value the next time, so a loop that asks for it goes on, unless the function says by arcArmSteady() that only an event or another processor changes it.

#ifndef ARQCADE_CPUARM_H
#define ARQCADE_CPUARM_H

#include <stdbool.h>
#include <stdint.h>

enum { ARC_ARM_AREAS = 256 };
struct ArcArmArea {
	const uint8_t* read;
	uint8_t* write;
	uint32_t size, writes;  // how many bytes from the area's start on are memory, and how many of them take what is written
};
struct ArcArmBus {
	struct ArcArmArea area[ARC_ARM_AREAS];
	uint32_t (*readOther)(uint32_t address, uint32_t mask);  // address: a longword's; mask: the bytes that are wanted
	void (*writeOther)(uint32_t address, uint32_t data, uint32_t mask);
	bool fiqPulse;       // a fast interrupt is asked for by a pulse, so its line falls when it is taken
};
struct ArcArmCpu {       // as arqulators/cpu/arm/arm.h wants it
	uint32_t r[16], cpsr, spsr;
	uint32_t bank[6][7];
	uint32_t bankSpsr[6];
	uint32_t prefetch[2];
	uint32_t mode;
	bool irqMasked, fetchSeq;
	uint8_t spare[2];
};
struct ArcArm {
	int64_t clock;       // the cycles it has run from the frame's start
	struct ArcArmCpu cpu;
	uint32_t control;    // the ARM946E-S's: register 1 of its system coprocessor
	uint8_t irq, fiq;    // its two interrupt lines
	uint8_t held;        // held in reset
	uint8_t waiting;     // the ARM946E-S: for an interrupt
};

static inline void arcArmMap(struct ArcArmBus* b, uint32_t start, const void* read, void* write, uint32_t size) {
	b->area[start >> 24] = (struct ArcArmArea) { read, write, read ? size : 0, write ? size : 0 };
}

#define ARC_ARM_FUNCTIONS(name) \
	void name##Power(struct ArcArm* p, struct ArcArmBus* b); \
	void name##Reset(struct ArcArm* p, struct ArcArmBus* b); \
	void name##Run(struct ArcArm* p, struct ArcArmBus* b, int64_t until); /* may be called from another processor's bus */ \
	/* While it runs, for the board's functions: its time, the instruction's address, its run ended after this instruction, and see above */ \
	int64_t name##Now(void); \
	uint32_t name##Pc(void); \
	void name##Stop(void); \
	void name##Steady(void); \
	void name##Frame(struct ArcArm* p, int64_t cycles); \
	void name##Loaded(struct ArcArm* p, struct ArcArmBus* b); /* once its memory is in place again */ \
	void name##Mapped(void)  /* an area is other memory now, or the memory changed without the processor */
ARC_ARM_FUNCTIONS(arcArm);
ARC_ARM_FUNCTIONS(arcArm9);

#endif
