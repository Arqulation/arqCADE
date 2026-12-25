/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// What many small boards have in common: one 68000, 68EC020 or Z80 with RAM, ports and an interrupt or a few at fixed lines, a picture that is drawn at the
// blank, and the sound of side.h. The board says where all of it is; this loads, runs and saves it. For a Z80 the board fills in plainBus itself.

#ifndef ARQCADE_PLAIN_H
#define ARQCADE_PLAIN_H

#include "../board.h"
#include "../tiles.h"
#include "side.h"

enum { PLAIN_RAMS = 16, PLAIN_PORTS = 12, PLAIN_ASKS = 4 };
enum { PLAIN_INT = 1, PLAIN_NMI = 2 };   // a Z80's levels
struct Plain {
	bool z80, m68020;                    // or a 68000
	uint32_t hertz;                      // the processor's
	uint32_t ticks, line;                // the board's, a second and a line
	uint16_t lines, bottom;              // a frame's; the blank begins with line `bottom`
	uint16_t guessed;                    // the microseconds that MAME has the blank last for, where it doesn't go by the lines
	uint16_t width, height;              // of what is seen
	uint32_t rom;                        // the bytes of "maincpu" that a 68000 has from address 0 on
	struct PlainRam {
		uint32_t at, size;
		uint16_t* words;
	} ram[PLAIN_RAMS];                   // up to the first of size 0
	struct {
		uint32_t at;
		const char* tag;
	} ports[PLAIN_PORTS];                // up to the first without a tag; a bit for the blank is answered here
	struct PlainAsk {
		uint16_t line;
		uint8_t level;
	} asks[PLAIN_ASKS];                  // interrupts, each until it is taken; up to the first of level 0
	bool stay;                           // or until the program says that it has seen them: plainServed()
	bool (*wants)(unsigned level);       // whether one of them comes this time; NULL: always
	struct Side side;                    // but for its ticks
	uint16_t (*read)(uint32_t address, uint16_t mask);  // the rest, a word at a time; NULL if nothing else is there
	void (*write)(uint32_t address, uint16_t data, uint16_t mask);
	void (*others)(uint32_t ticks);      // more processors of the board's own are brought up to a time, once the first is there; NULL for none
	void (*draw)(void);                  // the picture, from what the memories hold at the blank
	void (*blank)(void);                 // what else happens then, once it is drawn; NULL for nothing
	void (*mix)(uint32_t ticks, int32_t* sums, unsigned n);  // sound of the board's own, at the frame's end; NULL for none
};

extern struct ArcZ80Bus plainBus;        // for the board to fill in once this is loaded, but not acknowledge

bool plainLoad(const struct Plain* p);   // sets arcOutput, and registers the state; false if a memory is missing
void plainPower(void);
void plainLoaded(void);
void plainFrame(void);
uint64_t plainNow(void);                 // the processor's time while it runs, in ticks
bool plainBlank(void);                   // whether the picture's blank is on now (for a port that the board reads by itself: blank.h)
void plainAsk(unsigned level);           // an interrupt beside those
void plainServed(unsigned level);
void plainHeard(void);                   // the program has shown the watchdog that it runs. (It sleeps until the first time.)

// The tiles of a memory that has a byte for each dot already: not to be freed
bool plainRaw(struct ArcTiles* t, const char* tag, unsigned side);
// Tiles of 8, 16 or 32 dots each way out of ROMs that have a plane each, `bytes` from one to the next (0: one right after the other)
bool plainPlanes(struct ArcTiles* t, const char* tag, unsigned side, unsigned planes, bool lastHighest, uint32_t bytes);
enum PlainColors { PLAIN_XRGB, PLAIN_XBGR, PLAIN_RGBX, PLAIN_RGBRGBX };  // 5 bits a color: which bits of a word they are, from the top. The last has four each, then the lowest of each
void plainColors(uint32_t* to, const uint16_t* from, unsigned count, enum PlainColors order);
void plainPut(uint16_t* to, uint16_t data, uint16_t mask);

#endif
