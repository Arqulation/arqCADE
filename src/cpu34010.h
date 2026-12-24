/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Texas Instruments' TMS34010 and TMS34020: 32-bit processors for drawing. Their addresses count bits, their memory moves take fields of
// 1 to 32 bits from any of them, single instructions copy and fill rectangles of dots, and their own registers time the monitor's picture.

#ifndef ARQCADE_CPU34010_H
#define ARQCADE_CPU34010_H

#include "board.h"

enum { ARC_34010_PAGE = 16, ARC_34010_PAGES = 1 << (32 - ARC_34010_PAGE) };  // memory in pages of 64 Kbit, 8 KiB
enum { ARC_34010_ROW = 4096 };                                               // the most words that a row of video memory may have
enum { ARC_34010_INT1, ARC_34010_INT2 };                                     // its interrupt lines
enum { ARC_34010_LOW, ARC_34010_HIGH, ARC_34010_DATA, ARC_34010_CONTROL };   // what another processor sees of it: an address, what is there, HSTCTL

struct Arc34010 {              // part of a board's state
	int64_t clock;             // in its own cycles, from the frame's start: eight of its crystal's each, a 34020's four
	int64_t past;              // the cycles of the frames before
	int64_t until;             // while it runs: where it stops
	int64_t due;               // when the line below starts, in the board's ticks
	uint32_t r[32];            // A0 to A14, the stack pointer, B14 to B0; and one that is spare
	uint32_t pc, st;
	uint32_t pitch[3];         // what XY addresses multiply Y with: for a source, a target and a mask
	int32_t busy;              // the cycles that a drawing instruction still has to take
	int32_t line;              // the next line its registers count
	uint16_t io[64];           // its registers at C0000000
	uint16_t row[ARC_34010_ROW];  // the shift registers of the board's video memory
	uint8_t dot;               // a dot's bits: 1 << dot
	uint8_t asks;              // something has changed that may be an interrupt
	uint8_t waits;             // it was reset with its host's halt pin low and has not fetched its first address
	uint8_t steady;            // pictures since the blank's sides last changed
	uint8_t spare[4];
};

// The monitor's picture, as a chip that times it has set it up
struct Arc34010Screen {        // part of a board's state
	int64_t line;              // a line, in the board's ticks
	int32_t dots, lines;       // a line's dots and a picture's lines, with their blanks
	int32_t left, right, top, bottom;  // the first and last that are seen
};

// What a line is drawn from
struct Arc34010Line {
	int line;                  // in the picture
	int left, right;           // where its dots begin and where its blank does (HEBLNK, HSBLNK)
	int top, bottom;           // the same for the picture (VEBLNK, VSBLNK)
	uint16_t row, column;      // where in video memory it starts
	uint16_t repeat;           // the lines before it that were drawn from the same row
	bool on;                   // else all is blank
};

struct Arc34010Bus {
	const uint16_t* read[ARC_34010_PAGES];  // memory, words in the host's order; where there is none, the calls below
	uint16_t* write[ARC_34010_PAGES];
	uint16_t (*readOther)(uint32_t address);  // a word, by its first bit's address
	void (*writeOther)(uint32_t address, uint16_t data);
	void (*rowRead)(uint32_t address, uint16_t* row);         // video memory to its shift registers
	void (*rowWrite)(uint32_t address, const uint16_t* row);  // and back
	void (*draw)(const struct Arc34010Line* line);  // a line of the picture starts; NULL for a chip that no monitor hangs on
	void (*host)(bool high);                // its interrupt line to another processor; may be NULL
	void (*acknowledge)(unsigned line);     // INT1 or INT2 is taken; may be NULL
	const struct ArcClock* clock;           // its clock
	uint32_t videoTicks;                    // its video clock's period, in the board's ticks
	uint8_t dots;                           // dots a video clock
	bool halted;                            // it waits for another processor after a reset
	bool is34020;
};

void arc34010Map(struct Arc34010Bus* b, uint32_t start, uint32_t end, const void* read, void* write);  // bit addresses, whole pages; end: the last bit's
void arc34010Power(struct Arc34010* p, const struct Arc34010Bus* b);
void arc34010Reset(struct Arc34010* p, const struct Arc34010Bus* b);
void arc34010Run(struct Arc34010* p, const struct Arc34010Bus* b, int64_t until);  // may be called from another's bus, never its own
void arc34010Irq(struct Arc34010* p, unsigned line, bool high);
uint16_t arc34010HostRead(struct Arc34010* p, const struct Arc34010Bus* b, unsigned n);  // (it has to be run up to now before these)
void arc34010HostWrite(struct Arc34010* p, const struct Arc34010Bus* b, unsigned n, uint16_t data, uint16_t mask);
void arc34010Frame(struct Arc34010* p, int64_t cycles, int64_t ticks);
void arc34010Loaded(struct Arc34010* p, const struct Arc34010Bus* b);

// From its bus: when this is, and no further instruction before the board has had its turn
static inline int64_t arc34010Now(const struct Arc34010* p) {
	return p->clock;
}
static inline void arc34010Stop(struct Arc34010* p) {
	p->until = p->until < p->clock ? p->until : p->clock;
}

// The picture. A frame goes from the blank's start to the next one's, and runTo brings the board's processors to a time in between.
void arc34010ScreenSet(struct Arc34010Screen* s, int64_t line, int dots, int left, int right, int lines, int top, int bottom);  // right, bottom: one past
int64_t arc34010Picture(struct Arc34010* p, const struct Arc34010Bus* b, struct Arc34010Screen* s, void (*runTo)(int64_t ticks));  // gives its ticks
void arc34010LineStart(struct Arc34010* p, const struct Arc34010Bus* b, struct Arc34010Screen* s, int64_t now);  // for a board with more of them
void arc34010LineLook(const struct Arc34010* p, const struct Arc34010Bus* b, struct Arc34010Line* line);
void arc34010ScreenLoaded(struct Arc34010Screen* s, const struct Arc34010Screen* usual);

#endif
