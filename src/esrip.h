/* Copyright (c) Philip Bennett
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cpu/esrip/esrip.cpp (BSD-3-Clause). */

// Entertainment Sciences' image processor: an AM29116 (16 bits, 32 registers) whose program has words of 56 bits, each of which also moves what is on its
// three buses between the list of what to draw, its own memory and the latches of a drawing circuit. Each word takes a cycle, and works one cycle after it
// was read.

#ifndef ARQCADE_ESRIP_H
#define ARQCADE_ESRIP_H

#include <stdbool.h>
#include <stdint.h>

enum { ESRIP_WORDS = 512, ESRIP_MEMORY = 0x2000, ESRIP_REGISTERS = 32, ESRIP_SCALES = 512 };

struct Esrip {                       // part of a board's state
	int64_t clock;
	uint64_t word;                   // the one that works: its bytes from the highest down, without the lowest
	uint16_t ram[ESRIP_REGISTERS], acc, latch, immediate, result;  // latch: of what comes in; immediate: the instruction that waits for its value
	uint16_t list, place;            // addresses in the list and in its own memory
	uint16_t figure, attribute, left, right, image;  // the drawing circuit's
	uint16_t draws;                  // cycles until that is done
	uint8_t status, tests, test;     // the flags, those that jumps see, and the one that was tested
	uint8_t waits;                   // for a value
	uint8_t pc, out;                 // out: what it says of itself, whose bit 0 is its program's upper half
	uint8_t xScale, yScale, bank, line, color;
	uint8_t held;
	uint8_t spare[4];
	uint16_t memory[ESRIP_MEMORY];
};
struct EsripWait {                   // where it goes round waiting for something; not part of a state
	int64_t clock, edge, owed;       // when it was at the loop's top, until when nothing that it sees changes, and how far it should have run
	int64_t turn;                    // the cycles of one turn, once two were alike
	bool isKnown, changes;           // changes: something happened since that the small part of its state doesn't show
	uint8_t top;
	struct Esrip was;
};
struct EsripBus {
	const uint8_t* program;          // 8 bytes to a word
	const uint8_t* scales;           // which lines of a figure are left out
	uint8_t* list;                   // 2048 words, the upper byte first
	uint8_t (*status)(int64_t now);  // what it sees of the board
	bool (*dark)(int64_t now);       // the beam is beside the picture
	unsigned (*draw)(const struct Esrip* e);  // gives the cycles that it takes
	int64_t (*steady)(int64_t now);  // until when status and dark stay as they are at this time, if nobody else changes anything
	struct EsripWait* wait;
};

void esripPower(struct Esrip* e);
void esripReset(struct Esrip* e);
void esripRun(struct Esrip* e, const struct EsripBus* b, int64_t until);
// Runs what esripRun left aside because it was only waiting. To be called before anything changes that it sees, and before its clock is set back.
void esripSettle(struct Esrip* e, const struct EsripBus* b);
void esripLoaded(struct Esrip* e);

#endif
