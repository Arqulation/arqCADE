/* Copyright (c) 2026 Magnominus
 * Copyright (c) 2025 Chris Siebert
 *
 * SPDX-License-Identifier: GPL-2.0-or-later AND MIT */

// Ricoh's 2A03: a 6502 without decimal numbers, and a sound generator with two pulses, a triangle, noise and samples that it reads out of the
// processor's memory by itself. The generator is that of arqNES (src/apu.c), whose times follow TriCNES (MIT), in larger steps: four of the
// processor's cycles to a sample.

#ifndef ARQCADE_RP2A03_H
#define ARQCADE_RP2A03_H

#include <stdbool.h>
#include <stdint.h>

#include "board.h"
#include "m6502.h"

enum { RP2A03_CYCLES = 4 };        // to a sample

struct Rp2a03Envelope {
	uint8_t volume, constant, halt, starts, divider, decay, length, enabled;
};
struct Rp2a03Pulse {
	int32_t timer;
	uint16_t period;
	uint8_t duty, step;
	uint8_t sweeps, sweepPeriod, sweepDown, sweepShift, sweepReload, sweepCounter;
	uint8_t spare[2];
	struct Rp2a03Envelope envelope;
};
struct Rp2a03 {                    // part of a board's state
	int64_t clock;                 // in its own cycles, from the frame's start
	int64_t heard;                 // how far its sound is made, in cycles
	int64_t event;                 // when the sound next has something to say to the processor
	struct M6502 cpu;
	uint8_t held;                  // in reset
	uint8_t frameIrq, sampleIrq;
	uint8_t five, quiet;           // the frame counter: five steps in place of four, and without its interrupt
	uint8_t part;                  // which of its steps is next
	uint8_t spare[3];
	int32_t frame;                 // cycles until then
	struct Rp2a03Pulse pulse[2];
	struct Rp2a03Envelope hiss;
	int32_t triangleTimer, hissTimer, sampleTimer;
	uint16_t trianglePeriod, shifter;
	uint8_t triangleStep, linear, linearLoad, linearStarts, linearHolds, triangleLength, triangleOn;
	uint8_t hissRate, hissShort;
	uint8_t sampleRate, sampleAsks, sampleLoops, sampleLevel, sampleBits, sampleCount, sampleBuffer, sampleFull, sampleSilent;
	uint8_t from, length;          // of the sample, as they were written
	uint16_t at, left;             // where it is read, and how many bytes are to come
	uint8_t spare2[4];
};
struct Rp2a03Bus {
	const uint8_t* read[256];      // memory, in pages of 256 bytes; where there is none, the calls below
	uint8_t* write[256];
	uint8_t (*readOther)(uint16_t address);   // 4016 and 4017 too
	void (*writeOther)(uint16_t address, uint8_t data);
	bool echo;                     // what is written to the sound's registers is written to the memory at page 0 and on too
	struct ArcStream* stream;      // where its sound goes: full scale is 1.0
};

void rp2a03Map(struct Rp2a03Bus* b, unsigned start, unsigned end, const uint8_t* read, uint8_t* write);  // whole pages, up to end
void rp2a03Power(struct Rp2a03* p, const struct Rp2a03Bus* b);
void rp2a03Hold(struct Rp2a03* p, const struct Rp2a03Bus* b, bool held);  // its reset pin
void rp2a03Nmi(struct Rp2a03* p);
void rp2a03Run(struct Rp2a03* p, const struct Rp2a03Bus* b, int64_t until);
void rp2a03Frame(struct Rp2a03* p, int64_t cycles);
void rp2a03Loaded(struct Rp2a03* p);

#endif
