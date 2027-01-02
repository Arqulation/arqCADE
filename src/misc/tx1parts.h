/* Copyright (c) Philip Bennett
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tatsumi/tx1.h, tx1_m.cpp and tx1_v.cpp (BSD-3-Clause). */

// The two parts of Tatsumi's racing boards that are made of logic chips: the one that multiplies for the second 8086 (tx1math.c), and the one that draws
// (tx1road.c).

#ifndef ARQCADE_TX1PARTS_H
#define ARQCADE_TX1PARTS_H

#include <stdbool.h>
#include <stdint.h>

enum { TX1_RAM = 0x800, TX1_WIDTH = 256, TX1_HEIGHT = 240, TX1_SCREENS = 3 };

// --- The multiplier, which a PROM leads through its steps ---

struct Tx1Math {                 // part of the board's state
	int32_t product;             // W in its lower half, Z in the upper
	uint32_t steps;              // what it was last told, four bits each
	int16_t x, y;
	uint16_t given, at, now;     // what the 8086 wrote or read last, the PROM's address, and its word
	uint16_t shifter, latch, result;
	uint8_t state, lower;        // lower: W is read next
	uint8_t first;
	uint8_t spare;
};
struct Tx1Roms {
	const uint16_t *table, *prom;  // the multiplier's numbers and its PROM
	const uint8_t* program;      // the second 8086's, from address 0 on
	const uint16_t* ram;         // its first 2 KiB
	bool later;                  // buggyboy's and its kin's, which have less of it
};

uint16_t tx1MathRead(struct Tx1Math* m, const struct Tx1Roms* r, unsigned offset);  // offset: in bytes from 3000
void tx1MathWrite(struct Tx1Math* m, const struct Tx1Roms* r, unsigned offset, uint16_t data);
uint16_t tx1MathSees(struct Tx1Math* m, const struct Tx1Roms* r, uint32_t address);  // a word of RAM (800-FFF) or ROM (5000-7FFF) that it takes as well

// --- The picture ---

struct Tx1Video {                // part of the board's state
	uint32_t bank, bankStep;     // how far the road leans
	uint16_t colors, down, downStep;
	uint16_t gas;
	uint8_t flags, turned, locked;
	uint8_t stripes, stripesStep;
	uint8_t wall, wallCount, sky, shift;
	uint8_t drawn;               // there is something to show
	uint8_t spare[2];
};
struct Tx1Look {
	const uint16_t *text, *road, *objects;
	const uint8_t *letters, *shapes, *roadRom, *map, *luts, *proms;
	int screens;
	bool later, junior;
};

void tx1VideoLoad(const struct Tx1Look* look);
void tx1RoadWrite(struct Tx1Video* v, bool later, unsigned offset, uint16_t data);  // the second 8086's registers; offset: in bytes from 2400
// Draws a picture of numbers of 256 colors, screens * 256 to a line (to: NULL to only move the counters on)
void tx1Draw(struct Tx1Video* v, const struct Tx1Look* look, uint8_t* to);

#endif
