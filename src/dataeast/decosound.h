/* Copyright (c) Bryan McPhail
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * How the parts are wired: after MAME's dataeast/dec0.cpp and dataeast/cninja.cpp (BSD-3-Clause). */

// The sound half of Data East's boards: a 6502 up to about 1989 and a HuC6280 after it (or a Z80 or a 6809), a latch that the main
// processor writes to, and some of a YM2203, a YM3526 or YM3812, a YM2151, up to three MSM6295s and an MSM5205. What there is, where, and how
// loud is a table of each board's.

#ifndef ARQCADE_DECOSOUND_H
#define ARQCADE_DECOSOUND_H

#include "../board.h"
#include "../cpu6280.h"
#include "../cpu6502.h"
#include "../cpu6809.h"

enum DecoCpu { DECO_6502, DECO_6280, DECO_Z80, DECO_6809, DECO_NOBODY };  // the last: the chips are the main processor's own
enum DecoPart {       // what is somewhere in the sound processor's memory
	DECO_NOTHING, DECO_OPN, DECO_OPN_2, DECO_OPL, DECO_OPM, DECO_OKI, DECO_OKI_2, DECO_OKI_3,
	DECO_LATCH,       // what the main processor wrote
	DECO_WAITS,       // whether that is still to be read: 0 if so, 1 if not
	DECO_VOICE,       // the byte for the MSM5205
	DECO_BOARD,       // something of the board's own: its calls
};
enum { DECO_OKIS = 3 };
struct DecoPlace {
	uint32_t from, to;    // a Z80's ports have 10000 added
	enum DecoPart part;
};
enum DecoVoice {      // how the MSM5205 asks for its next byte, of which it plays the upper half first
	DECO_VOICE_HOLD,  // by an interrupt that is let go when it is taken
	DECO_VOICE_WRITE, // or when the byte is written
	DECO_VOICE_LATE,  // the same, and the half byte is taken in the middle of a period, not at its start: the upper one after an interrupt
};
struct DecoSound {
	enum DecoCpu cpu;
	enum Arc6502Kind kind;                 // of a 6502
	uint32_t hertz;                        // its cycles in a second, a HuC6280's at high speed
	uint32_t mameHertz;                    // what MAME gives it where that is something else, or 0
	uint8_t mameSlow;                      // and how much slower MAME has a HuC6280's timer, or 0
	uint32_t mameRate;                     // the dots or pictures a second of MAME's screen (slices.h), of the board's only processor or its main one; or 0
	const uint8_t* program;                // as large as the processor's addresses go, 64 KB
	uint8_t portMask;                      // the lines of a Z80's ports that count, or 0 if the board has the ports
	uint32_t programFrom;                  // where in them it begins
	uint32_t programTo;                    // and its last byte, if that isn't FFFF (or 7FFF, of a Z80's that begins at 0)
	uint32_t ramFrom, ramSize;
	const struct DecoPlace* places;
	unsigned count;
	uint32_t opn, opl, opm, oki[DECO_OKIS], voice;  // the chips' clocks, 0 for one that isn't there
	bool opnTwice;                         // there are two YM2203s, of which the first has its interrupts and its ports wired
	bool opl2;                             // a YM3812, not a YM3526
	bool okiLow;                           // the MSM6295s' pin 7 is low: 165 clocks to a sample, not 132
	bool portsProgram;                     // a Z80 reads its program through its ports too
	bool stereo;                           // the YM2151's sides are the board's
	bool opmBoth;                          // its status is read at both its addresses
	const struct ArcMemory* samples[DECO_OKIS];
	uint32_t okiFixed[DECO_OKIS];          // up to where an MSM6295 reads its samples as they are, below a bank
	double fmGain, psgGain, oplGain, opmGain, okiGain[DECO_OKIS], voiceGain;  // as MAME has them
	bool opnAsks, oplAsks, opmAsks;        // whose interrupts reach the processor. (A HuC6280 has them on its second line.)
	bool latchNmi;                         // the latch asks for an NMI
	bool latchEach;                        // each time, not only if what was there has been read
	bool latchIrq;                         // or for an interrupt, a HuC6280's first or a 6809's fast one
	bool chipsFast;                        // a 6809 has the chips on its fast interrupt, and the latch on the other
	enum DecoVoice voiceKind;
	uint8_t (*read)(uint32_t address);     // DECO_BOARD's, and a Z80's ports from 10000 on; may be NULL
	void (*write)(uint32_t address, uint8_t data);
	void (*pins)(uint8_t pins);            // the YM2151's two output pins, CT1 the lower bit; may be NULL
	void (*ports)(unsigned port, uint8_t data);  // the YM2203's two ports, FF while they are inputs; may be NULL
};

void decoSoundLoad(const struct DecoSound* sound, uint64_t ticksSecond);  // sets arcOutput.soundRate, and has its state kept
void decoSoundPower(void);
void decoSoundTo(uint64_t ticks);                           // runs the processor
void decoSoundLatch(uint64_t ticks, uint8_t data);          // the main processor writes to it
bool decoSoundPending(uint64_t ticks);                      // whether that is still to be read
void decoSoundHold(uint64_t ticks, bool held);              // the processor, in reset
unsigned decoSoundFrame(uint64_t ticks, int32_t* sums);     // to the frame's end: its sound, and how many pairs that is

// From the board's own calls. (What the first two set isn't in this part's state: once more after one is loaded.)
void decoSoundMap(uint32_t from, uint32_t to, const uint8_t* rom);
void decoSoundPlaces(const struct DecoPlace* places, unsigned count);
void decoSoundOkiBank(unsigned chip, uint32_t from);        // from where on in its samples the chip reads
void decoSoundVoice(bool silent, bool asks);                // the MSM5205 is held in reset; its interrupts reach the processor
uint8_t* decoSoundRam(void);
uint8_t decoSoundLatched(void);                              // what is in the latch, which stays unread; and that it is read now
void decoSoundTaken(void);

// Where this processor is the board's only one, or its main one
void decoSoundShare(uint32_t from, uint32_t to, uint8_t* ram);  // more RAM, of the board's
void decoSoundNmi(void);
uint64_t decoSoundNow(void);                                // the time it is at, in ticks
bool decoSoundSees(uint64_t ticks);                         // whether what comes at a time is there when the access under way begins,
bool decoSoundIsOver(uint64_t ticks);                       // and whether what ends then is over (slices.h)

// A YM2151 and an MSM6295 that the main processor has to itself
uint8_t decoSoundOpmRead(uint64_t ticks, unsigned port);
void decoSoundOpmWrite(uint64_t ticks, unsigned port, uint8_t data);
uint8_t decoSoundOkiRead(uint64_t ticks, unsigned chip);
void decoSoundOkiWrite(uint64_t ticks, unsigned chip, uint8_t data);
void decoSoundOkiFrom(uint64_t ticks, unsigned chip, uint32_t from);  // from where on in its samples it reads

// How loud a board has an MSM6295, or the YM2151 (chip DECO_OKIS), on each side, of 256. At first as loud as can be
void decoSoundLevel(uint64_t ticks, unsigned chip, unsigned left, unsigned right);

#endif
