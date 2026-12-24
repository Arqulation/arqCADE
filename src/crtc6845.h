/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Motorola's MC6845 counts a picture's characters and lines, and says which address and which line of a character is shown now. A board asks for the
// picture that its registers describe, and when the next one begins: the counting goes on through whatever a program writes, and it starts when the
// registers make sense for the first time.

#ifndef ARQCADE_CRTC6845_H
#define ARQCADE_CRTC6845_H

#include <stdbool.h>
#include <stdint.h>

struct Crtc6845 {              // part of a board's state
	uint8_t reg[32];
	uint8_t chosen;
	uint8_t counts, adjusts;   // it runs; and it is in the lines after the last row
	uint8_t raster, row, adjust;
	uint8_t spare[2];
	int32_t line;              // when its next line begins, in ticks from the board's frame's start
	int32_t blank;             // when the last blank began, the same: 0 or before
};
struct Crtc6845Picture {
	unsigned columns, lines;   // of a whole picture, in characters and in lines
	unsigned width, height;    // what is seen of it, in the same
	unsigned tall;             // lines of a character
	unsigned start;            // the first character's address
	unsigned cursor;           // the one whose lines from cursorTop to cursorBottom the cursor lights up
	unsigned cursorTop, cursorBottom;
	bool cursorOn;             // it is wanted; the chip has some of them blink
};

void crtc6845Power(struct Crtc6845* c);
void crtc6845Write(struct Crtc6845* c, unsigned port, uint8_t data);  // 0 chooses a register, 1 writes to it
uint8_t crtc6845Read(const struct Crtc6845* c);                       // the chosen register: only the cursor's place can be read
bool crtc6845Picture(const struct Crtc6845* c, struct Crtc6845Picture* p);  // false while the registers don't describe one

// The counting, in the board's ticks, of which a character has "character" and the blank before each picture "blank"
bool crtc6845To(struct Crtc6845* c, int32_t now, int32_t character, int32_t blank);  // true: a picture has begun
int32_t crtc6845Next(const struct Crtc6845* c, int32_t character);    // when its next picture begins (INT32_MAX: it doesn't run)
void crtc6845Frame(struct Crtc6845* c, int32_t length);               // the board's frame, a blank's start to the next, is over
void crtc6845Loaded(struct Crtc6845* c);

#endif
