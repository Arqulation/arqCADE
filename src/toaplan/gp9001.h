/* Copyright (c) Quench, David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's toaplan/gp9001.cpp (BSD-3-Clause). */

// Toaplan's GP9001, which makes a whole picture of 320 x 240 dots: three maps of 32 x 32 tiles of 16 x 16 dots, and 256 sprites of up to
// 16 x 16 pieces of 8 x 8 dots, all from the same ROMs. Every tile and sprite has its own priority. It has RAM of its own, which a program
// gets at a word at a time by way of its ports. The sprites are drawn a picture ahead of time.

#ifndef ARQCADE_GP9001_H
#define ARQCADE_GP9001_H

#include "../board.h"

enum {
	GP9001_WIDTH = 320, GP9001_HEIGHT = 240, GP9001_DOTS = 432, GP9001_LINES = 262,  // (with the blanks)
	GP9001_LIST = 0x400, GP9001_PENS = 0x800,
	GP9001_BLANK = 230,  // the line on which it asks for its interrupt, counted from where MAME has the picture's first
	GP9001_BESIDE = 8,   // dots that a drawn line has more at both ends, for pieces that stick out
};
enum Gp9001Port { GP9001_AT, GP9001_RAM, GP9001_REGISTER, GP9001_VALUE };  // the last reads as whether it is in the blank
struct Gp9001 {                  // part of a board's state
	uint16_t maps[3][0x800];     // the rearmost first: two words to a place
	uint16_t list[GP9001_LIST];  // the sprites, four words each
	uint16_t at;                 // the word that the next access is to
	uint16_t scroll[8];          // across and down, of the maps and then the sprites
	uint8_t turned;              // a bit for each of those: it goes the other way
	uint8_t chosen;              // the register that the next value is for
	uint8_t asks;                // its interrupt
	uint8_t spare;
};
struct Gp9001Rom {
	uint8_t* data;
	uint32_t half;               // bytes from the first half of a piece to its second
	uint32_t count;              // pieces
	const uint8_t* banks;        // which 32,768 pieces stand in for each such part, eight of them; or NULL
	const int16_t* moved;        // what a copy of the chip adds to each of the scroll registers; or NULL
};

void gp9001Load(struct Gp9001Rom* r, uint8_t* data, uint32_t size);  // (it puts the dots in order, where they are)
void gp9001Power(struct Gp9001* v);
void gp9001Loaded(struct Gp9001* v);
uint16_t gp9001Read(struct Gp9001* v, enum Gp9001Port port, unsigned line);
void gp9001Write(struct Gp9001* v, enum Gp9001Port port, uint16_t data, uint16_t mask);
// Whether writing to a port changes what the lines still to be drawn look like
static inline bool gp9001Shows(const struct Gp9001* v, enum Gp9001Port port) {
	return port == GP9001_VALUE ? (v->chosen & 0x7F) < 6 : port == GP9001_RAM && (v->at & 0x1FFF) < 0x1800;
}
// A register of the boards': where the beam is
uint16_t gp9001Beam(unsigned line, unsigned dot);

// The sprites of a list, and then lines with everything: a priority in the upper four bits and a pen below it, 0 for nothing
struct Gp9001Plane {
	uint16_t dots[GP9001_HEIGHT][GP9001_BESIDE + GP9001_WIDTH + GP9001_BESIDE];
	bool used[GP9001_HEIGHT];  // whether there is anything on a line
};
void gp9001Sprites(const struct Gp9001* v, const struct Gp9001Rom* r, const uint16_t list[GP9001_LIST], struct Gp9001Plane* to);
void gp9001Line(const struct Gp9001* v, const struct Gp9001Rom* r, const struct Gp9001Plane* sprites, unsigned y, uint16_t to[GP9001_WIDTH]);

#endif
