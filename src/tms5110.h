/* Copyright (c) Frank Palazzolo, Jarek Burczynski, Aaron Giles, Jonathan Gevaryahu, Couriersud, hap
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later */

// Texas Instruments' TMS5100 and TMS5110A and Mitsubishi's M58817: speech chips that get their orders over four lines (CTL) and a strobe (PDC), and what to
// say from a ROM made for them, a bit at a time. With them that ROM, the TMS6100 and Mitsubishi's M58819, and the logic with which other boards put an ordinary
// ROM in its place and let a small PROM give the orders.

#ifndef ARQCADE_TMS5110_H
#define ARQCADE_TMS5110_H

#include "board.h"
#include "tispeech.h"

enum { TMS5110_CLOCKS = 80 };    // to a sample

struct Tms5110 {                 // part of a board's state
	int64_t at;                  // how far it has run, in samples from the frame's start
	struct TiVoice voice;
	uint8_t lines, strobe;       // CTL and PDC
	uint8_t way;                 // which way CTL goes, and what with
	uint8_t addressed;           // the next order is four bits of an address
	uint8_t late;                // an address was given: the first bit from there doesn't count
	uint8_t read;                // the last four bits it was asked to read
	uint8_t spare[6];
};
struct Tms5110Wiring {
	enum TiKind kind;
	unsigned (*bit)(void);           // the next bit out of its ROM
	void (*address)(uint8_t data);   // four bits of where that is to be, the lowest ones first; NULL where the ROM has no such line
	void (*branch)(void);            // or it is where the next two bytes there say
};

void tms5110Power(struct Tms5110* t);
void tms5110To(struct Tms5110* t, const struct Tms5110Wiring* w, int64_t sample, struct ArcStream* s);  // before anything is written or read
void tms5110Write(struct Tms5110* t, const struct Tms5110Wiring* w, uint8_t lines, uint8_t strobe);
uint8_t tms5110Read(const struct Tms5110* t);  // CTL's lines
bool tms5110Busy(const struct Tms5110* t);     // it speaks or is about to: the M58817 has a pin for it
void tms5110Frame(struct Tms5110* t, int64_t samples);
void tms5110Loaded(struct Tms5110* t, const struct Tms5110Wiring* w);

struct Tms6100 {                 // part of a board's state
	uint32_t address;
	uint8_t bits, count;         // the byte that is being read, and how many of its bits or of an address's fours have gone
	uint8_t last;                // what it was told last
	uint8_t spare;
};

unsigned tms6100Bit(struct Tms6100* r, const uint8_t* rom, uint32_t size, bool turned);  // turned: the highest bit of a byte comes first, as in the M58819
void tms6100Address(struct Tms6100* r, uint8_t data);
void tms6100Branch(struct Tms6100* r, const uint8_t* rom, uint32_t size);

struct TmsProm {                 // part of a board's state
	int64_t at;                  // in its own clocks, from the frame's start
	uint32_t base, address;
	uint8_t bit;                 // which of the ROM's eight outputs goes to the chip
	uint8_t runs, count;         // it goes through the PROM's second half, and where in the PROM it is
	uint8_t spare[5];
};
struct TmsPromWiring {
	const uint8_t *prom, *rom;
	uint32_t size;               // of the ROM that is read, a power of two
	uint8_t strobe, lines[4], back, stop;  // which of a PROM's byte's bits each is; 8 is always 0 and 9 always 1. back: to the ROM's beginning
};

void tmsPromTo(struct TmsProm* p, const struct TmsPromWiring* w, int64_t clock, void (*order)(int64_t clock, uint8_t lines, uint8_t strobe));
unsigned tmsPromBit(struct TmsProm* p, const struct TmsPromWiring* w);
void tmsPromStart(struct TmsProm* p, const struct TmsPromWiring* w, uint32_t base, uint8_t bit);
void tmsPromFrame(struct TmsProm* p, int64_t clocks);
void tmsPromLoaded(struct TmsProm* p, const struct TmsPromWiring* w);

#endif
