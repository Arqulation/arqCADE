/* Copyright (c) Vas Crabb
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/machine/s2636.cpp (BSD-3-Clause). */

// Signetics' 2636, made for consoles: four objects of 8 dots by 10, which come again further down as often as there is room, four digits for a score,
// and a coarse background of bars. It says which of them have met. (Its interrupt and its tone, half a turn of which lasts one line more than its
// register 0C7 says, aren't here yet.)

#ifndef ARQCADE_S2636_H
#define ARQCADE_S2636_H

#include <stdbool.h>
#include <stdint.h>

enum { S2636_OBJECTS = 4 };
struct S2636 {                      // part of a board's state
	uint8_t memory[256];
	int16_t left[S2636_OBJECTS];    // lines until an object begins; while it is drawn, eighths of its own lines until it ends
	uint8_t drawn[S2636_OBJECTS], again[S2636_OBJECTS];
	int16_t line;                   // of the picture, from its first one
	uint8_t blank;                  // the next line is a picture's first
	uint8_t spare[5];
};
struct S2636Look {                  // how a board has it
	int right, down;                // where its picture is, from the screen's corner
	unsigned wide, width;           // the screen's dots to one of its own, and to a line
};

void s2636Power(struct S2636* p);
uint8_t s2636Read(struct S2636* p, uint8_t at);
void s2636Write(struct S2636* p, uint8_t at, uint8_t data);
void s2636Blank(struct S2636* p);
// The next line of the picture: a color of three bits for each dot, with S2636_SOLID for an object's or a digit's
enum { S2636_SOLID = 8 };
void s2636Line(struct S2636* p, const struct S2636Look* look, uint8_t* dots);
void s2636Loaded(struct S2636* p);

#endif
