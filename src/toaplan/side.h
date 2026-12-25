/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The sound of the many boards that have a Z80 for it, or that let the main processor do it: up to two FM chips of a kind, two AY-3-8910s,
// two MSM6295s and an MSM5205. The board says what there is and what the Z80 sees; this runs it all, times its interrupts and mixes. Times are in the
// board's ticks from the frame's start.

#ifndef ARQCADE_SIDE_H
#define ARQCADE_SIDE_H

#include "../board.h"
#include "../psg.h"

enum { SIDE_RAM = 0x2000 };
enum SideChip { SIDE_NO_CHIP, SIDE_2151, SIDE_2203, SIDE_3812, SIDE_3526 };
enum SideLatch {             // what a command does to the Z80
	SIDE_PLAIN,
	SIDE_NMI,                // unless it still has the one before to take
	SIDE_PULSE,              // an NMI for each
	SIDE_INT,                // until it has taken it
	SIDE_SEIBU,              // Seibu's sound board: an interrupt with a vector of its own, as the chip has, each once until the Z80 says that it is done
};
struct SideOki {
	const char* tag;         // the memory of its samples; NULL for none
	uint32_t hertz;
	bool fast;               // its pin 7 is high
	double gain;             // as MAME has it
};
struct Side {
	uint32_t ticks;          // the board's, a second
	uint32_t hertz;          // the Z80's clock; 0 for a board without
	enum SideLatch latch;
	enum SideChip chip;
	uint8_t chips;           // how many of them
	uint8_t asks;            // how many of them interrupt the Z80 with their timers
	uint16_t beats;          // interrupts a second beside theirs, each until it is taken
	uint32_t chipHertz;
	double gain;
	uint8_t psgs;            // AY-3-8910s
	uint32_t psgHertz;
	const struct PsgWiring* psg;  // each one's
	double psgGain;          // of those, or of the YM2203s' own
	struct SideOki oki[2];
	uint32_t dropHertz;      // the MSM5205's; 0 for none
	uint8_t dropClocks;      // from one nibble to the next
	double dropGain;         // as MAME has it
	int (*drop)(void);       // called at each: the level from then on
	uint32_t (*place)(unsigned n, uint32_t at);  // where in its memory an MSM6295 reads at one of its addresses; NULL for just there
	uint32_t rate;           // how many samples a second are mixed where no FM chip says it; 0 for 48,000
	bool stereo;             // the YM2151's two outputs, and the two MSM6295s, have a speaker each,
	bool both;               // but for these: both have both
	uint8_t (*pins)(unsigned n, unsigned port);  // what drives the YM2203s' ports; NULL for nothing
	void (*pinned)(unsigned n, unsigned port, uint8_t data);  // what they drive themselves
	void (*line)(bool asks, int64_t next);  // for a processor of the board's own: the first chip's line to it, and when that may next change by itself
};

extern struct ArcZ80Bus sideBus;     // for the board to fill in once this is loaded: what the Z80 sees, but not event and acknowledge
extern uint8_t sideRam[SIDE_RAM];

bool sideLoad(const struct Side* s);  // false if a memory is missing. It sets arcOutput.soundRate and registers the state
void sidePower(void);
void sideLoaded(void);                // when everything of a state is in place
void sideTo(uint64_t ticks);          // the Z80 is brought up to a time
uint64_t sideNow(void);               // its time, while it runs
void sideAsk(uint64_t ticks);         // INT, until it is taken
void sideNmi(void);                   // from the Z80's own side: an edge
void sideHold(uint64_t ticks, bool held);  // in reset
void sideReset(uint64_t ticks);       // the Z80 and the chips
unsigned sideFrame(uint32_t ticks, int32_t* sums);

// For either processor, by the time it is
uint8_t sideChipRead(uint64_t ticks, unsigned n, unsigned port);
void sideChipWrite(uint64_t ticks, unsigned n, unsigned port, uint8_t data);
uint8_t sidePsgRead(uint64_t ticks, unsigned n);
void sidePsgWrite(uint64_t ticks, unsigned n, bool address, uint8_t data);
uint8_t sideOkiRead(uint64_t ticks, unsigned n);
void sideOkiWrite(uint64_t ticks, unsigned n, uint8_t data);
void sideOkiTo(uint64_t ticks, unsigned n);        // before the board has it read elsewhere
void sideCommand(uint64_t ticks, uint8_t data);    // from the main processor to the Z80
uint8_t sideTake(void);                            // the Z80 takes it
void sideServed(bool command);                     // SIDE_SEIBU: the Z80 is done with an interrupt of a command, or of the chip
void sideLook(uint64_t ticks);                     // the first chip is brought up to a time, and `line` called
bool sideWaits(uint64_t ticks);                    // it hasn't yet
void sideAnswer(uint8_t data);                     // from the Z80
uint8_t sideAnswered(uint64_t ticks);

#endif
