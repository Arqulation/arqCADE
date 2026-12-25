/* Copyright (c) Mathis Rosenhauer
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's video/avgdvg.cpp (BSD-3-Clause). */

// Atari's vector generators. Both are a program in a PROM of 256 steps that reads a list out of the board's memory and moves the beam by it: the
// first with counters (the "digital" one), the later one with voltages on capacitors (the "analog" one, of which every game has a kind of its
// own). They run beside the processor, which starts them and can ask whether they are through.

#ifndef ARQCADE_AVGDVG_H
#define ARQCADE_AVGDVG_H

#include "../vector.h"

#define AVG_HERTZ 12096000

enum AvgKind {
	AVG_DIGITAL,
	AVG_ANALOG,       // eight colors
	AVG_SIDEWAYS,     // tempest's: a RAM of colors, and the picture stands on its side
	AVG_SPARKLING,    // mhavoc's: lines that sparkle, a window, and a ROM in banks
	AVG_BRIGHT,       // starwars': 255 steps of brightness
	AVG_WORDS,        // quantum's: it reads 16 bits at a time, and stands on its side too
	AVG_WINDOW,       // bzone's
};
struct AvgWiring {
	enum AvgKind kind;
	uint16_t (*read)(unsigned at);  // its memory, from where its list begins: a byte, or a word of AVG_WORDS
	const uint8_t* steps;           // the PROM
	const uint8_t* colors;          // the RAM that has them, one a byte
	const uint8_t* bank;            // AVG_SPARKLING's ROM
	struct ArcVectorArea area;      // what of its picture is seen
};
struct Avg {                        // part of a board's state; times are in its clocks, from the frame's start
	int64_t runs;                   // when it goes on
	int64_t halts;                  // when it says that it is through
	int32_t x, y;                   // the beam, in 65536ths
	int32_t window[4];              // left, top, right, bottom
	uint32_t count;                 // of what waits to be shown
	uint32_t luck;                  // where the sparkles begin
	uint16_t pc, dx, dy, timer, data, stack[4], across;
	uint8_t sp, state, scale, light, op, halt, done, flipX, flipY;
	uint8_t top, latch, shift, color;
	uint8_t sparkles, sparkle, map, left, right;
	uint8_t spare[2];
};

void avgLoad(const struct AvgWiring* w);  // when a board is loaded: also its picture, and what waits as a part of the state
void avgPower(struct Avg* v);
void avgReset(struct Avg* v);             // the program's, too
void avgGo(struct Avg* v, int64_t now);   // it starts on its list
void avgTo(struct Avg* v, int64_t now);   // does what is due
static inline int64_t avgNext(const struct Avg* v) {
	return v->halts < v->runs ? v->halts : v->runs;
}
static inline bool avgDone(const struct Avg* v) {
	return v->done;
}
void avgFrame(struct Avg* v, int64_t clocks);
void avgLoaded(struct Avg* v);

#endif
