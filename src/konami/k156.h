/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// What Konami's boards of 1991 to 1998 have besides what k16.h gives them: the tiles of the 056832 (or of its forerunners 054156 and 054157), the
// 054338 that mixes colors, the 055555 that chooses among the sources of dots, the 053250's road and the timing chip 053252. A machine's row in
// k16's tables has these at K16_OWN places with the numbers here; its own begin with K156_BOARD.

#ifndef ARQCADE_KONAMI_K156_H
#define ARQCADE_KONAMI_K156_H

#include "k053250.h"
#include "k053252.h"
#include "k054338.h"
#include "k055555.h"
#include "k056832.h"
#include "k16.h"

enum { K156_RAM = 0x10000, K156_WORDS = 32 };
struct K156 {                    // a part of the state of its own
	struct K056832 tiles;
	struct K053250 road;
	struct K054338 mixer;
	struct K055555 chooser;
	struct K053252 beam;
	uint16_t words[K156_WORDS];  // the board's, such as its protection chip's
	uint16_t ram[K156_RAM / 2];  // the board's, as K16_MEMORY 0
};
extern struct K156 k156;
extern struct K156Hw {
	struct K056832Wiring tiles;
	struct K053250Wiring road;
} k156Hw;

enum K156Own {
	K156_TILES,                  // the page of the 056832's RAM that the program has chosen,
	K156_TILES_SECOND,           // or only the second word of each of its tiles
	K156_SET, K156_MORE,         // its registers, and the second chip's
	K156_ROM,                    // the part of its ROMs that the program has chosen
	K156_MIXER,                  // the 054338's registers
	K156_CHOOSER,                // the 055555's
	K156_ROAD, K156_ROAD_SET, K156_ROAD_ROM,  // the 053250's RAM, registers and ROM
	K156_BEAM,                   // the 053252
	K156_BOARD,
};

// From the machine's `load`; the wirings' other fields are its own to set. (layout: NULL for tiles of 5 bits a dot)
bool k156Load(const char* tiles, const struct ArcLayout* layout, const char* road);
void k156Unload(void);
void k156Power(void);
void k156FrameBegins(void);      // from its `line`, at the blank's end: the road takes one list more
uint16_t k156Read(unsigned n, unsigned at, uint16_t mask);
void k156Write(unsigned n, unsigned at, uint16_t data, uint16_t mask);
void k156Change(uint16_t* word, uint16_t data, uint16_t mask);  // a word of what is seen, once what the beam has passed is drawn

// The board's list of sprites as the 053247 gets it: those that are on closed up, and nothing behind them. An entry of `from` is `far` words
// after the one before, and its words are `apart`. Entries without any of the bits `wanted` in their first word's lower half are left out, too.
void k156List(const uint16_t* from, unsigned far, unsigned apart, uint16_t wanted);

// Shows a picture with mixed dots (k056832DrawMixed) and the 054338's three shadows. A dot K156_BEHIND has the color behind everything.
enum { K156_BEHIND = KONAMI_MIXED - 1 };
void k156Mix(const struct KonamiPicture* p, const uint32_t* colors);

#endif
