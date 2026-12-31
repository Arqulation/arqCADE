/* Copyright (c) Angelo Salese, Sandro Ronco
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * After MAME's devices/video/hd63484.cpp (BSD-3-Clause). */

// Hitachi's HD63484, a CRT controller that draws: it is given commands with their parameters, and draws lines, rectangles, arcs, patterns and copies
// into memory of its own, of which up to four parts show. Its commands take no time here, as in MAME.

#ifndef ARQCADE_HD63484_H
#define ARQCADE_HD63484_H

#include <stdbool.h>
#include <stdint.h>

struct Hd63484 {               // part of a board's state
	uint32_t pointer[4];       // where the 68000 reads and writes in each part, by RWP
	uint32_t start[4];         // of what shows of each
	uint32_t origin;           // of the drawing, in words,
	uint8_t originPart, originDot, pointerPart;
	uint8_t address;           // the register that is reached now
	uint8_t registers[0x100];
	uint16_t parameters[512];  // the command's, as they come
	uint16_t count, command;
	uint16_t answers[8];       // for the 68000 to read
	uint8_t answered, busy;    // how many there are; and whether a command still waits for parameters
	uint8_t failed, words;     // the last command was none; and how many a pattern or a polygon has
	uint16_t colors[2], compare, edge, mask;
	uint16_t area[4];
	uint16_t patternPlace[3];  // its registers 5 to 7
	uint16_t pattern[16];
	int16_t x, y;              // where the drawing has got to
};
struct Hd63484Memory {
	uint16_t* words;
	uint32_t count;            // beyond which there is nothing
};

void hd63484Power(struct Hd63484* p);
void hd63484Loaded(struct Hd63484* p);
uint16_t hd63484Read(struct Hd63484* p, unsigned n, unsigned line);  // n 0: its state; 1: the register. The line is the screen's
void hd63484Write(struct Hd63484* p, const struct Hd63484Memory* memory, unsigned n, uint16_t data);
// A line of what it shows, on a screen whose first is top. false: it shows nothing there, and nothing is written
bool hd63484Line(const struct Hd63484* p, const struct Hd63484Memory* memory, unsigned top, unsigned line, unsigned width, uint16_t* to);

#endif
