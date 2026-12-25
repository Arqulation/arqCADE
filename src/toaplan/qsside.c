/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "qsside.h"
#include "../qs1000.h"

#include <string.h>

_Static_assert(QS_SIDE_RATE == QS_SIDE_CLOCK / QS1000_CLOCKS, "the mix has the chip's own rate");

static struct {
	struct Qs1000 chip;
	struct ArcClock clock;
	uint8_t command;
	uint8_t spare[7];
} side;
static struct ArcStream notes;
static struct Qs1000Wiring wiring;
static uint32_t second;

static void bring(uint64_t ticks) {
	qs1000Run(&side.chip, &wiring, arcCycles(&side.clock, ticks), &notes);
}

static uint8_t latched(void) {
	return side.command;
}

static void taken(void) {
	qs1000Ask(&side.chip, false);
}

static uint8_t one(void) {                   // (Eolith's boards have nothing there, and MAME this)
	return 1;
}

bool qsSideLoad(uint32_t ticks, uint32_t bank, bool latch) {
	const struct ArcMemory *const program = arcMemory("qs1000:cpu"), *const samples = arcMemory("qs1000");
	if (!program || program->size < 0x8000 || !samples) {
		return false;
	}
	second = ticks;
	wiring = (struct Qs1000Wiring) { program->data, program->size, bank, samples->data, samples->size, latch ? latched : one, latch ? taken : NULL };
	arcStatePart(&side, sizeof(side), NULL);
	arcStreamPart(&notes);
	return true;
}

void qsSidePower(void) {
	memset(&side, 0, sizeof(side));
	arcClockSet(&side.clock, QS_SIDE_CLOCK, second);
	qs1000Power(&side.chip);
	arcStreamSet(&notes, QS_SIDE_RATE, arcOutput.soundRate, 1.0 / 256);
}

void qsSideLoaded(void) {
	side.clock.hertz = QS_SIDE_CLOCK, side.clock.base = second, side.clock.rest %= second;
	qs1000Loaded(&side.chip);
	arcStreamLoaded(&notes);
}

void qsSideCommand(uint64_t ticks, uint8_t data) {
	bring(ticks);
	side.command = data;
	qs1000Ask(&side.chip, true);
}

void qsSideReceive(uint64_t ticks, uint8_t data) {
	bring(ticks);
	qs1000Receive(&side.chip, data);
}

void qsSideFrame(uint32_t ticks, int32_t* sums, unsigned n) {
	bring(ticks);
	arcStreamMix(&notes, sums, n);
	qs1000Frame(&side.chip, arcClockFrame(&side.clock, ticks));
}
