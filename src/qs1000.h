/* Copyright (c) Philip Bennett
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 * After MAME 0.289's devices/sound/qs1000.cpp (BSD-3-Clause); see LICENSES/BSD-3-Clause-MAME.txt. */

// QDSP's QS1000: an 8052 and 32 voices that play samples out of a memory of up to 16 MiB. The boards have the 8052's program in a ROM of their own. It gets
// its commands from a latch on port 1, or as MIDI by the serial port.
//
// Nobody has written down what the chip does with its envelopes, filters and loops; as in MAME a voice plays its sample once, from start to end.

#ifndef ARQCADE_QS1000_H
#define ARQCADE_QS1000_H

#include "board.h"
#include "cpu8051.h"

enum { QS1000_VOICES = 32, QS1000_CLOCKS = 512 };  // clocks from one sample to the next, as they are made here
struct Qs1000Voice {
	uint32_t at, start, loop, end;           // samples' numbers: a byte each, or from the start on half a byte
	uint32_t part;                           // of 1 << 18 to the next one
	uint16_t pitch;
	int16_t signal, level;                   // the ADPCM's, and what is heard
	uint8_t step;                            // the ADPCM's
	uint8_t kind;
	uint8_t reg[16];
};
struct Qs1000 {
	struct Arc8051 cpu;
	struct Qs1000Voice voice[QS1000_VOICES];
	int64_t made;                            // the clock up to which there are samples
	uint8_t ram[256];
	uint8_t reg[18];
	uint8_t bank;
	uint8_t odd;                             // the 8052's cycles begin so many clocks behind the frame's start
	uint8_t spare[4];
};
struct Qs1000Wiring {
	const uint8_t* program;                  // the first 32 KiB run, and all of it can be read,
	uint32_t programSize;
	uint32_t bank;                           // 64 KiB at a time, of which one begins so far behind the other; 0 for a board where nothing is read there
	const uint8_t* samples;
	uint32_t samplesSize;
	uint8_t (*command)(void);                // what is on port 1
	void (*taken)(void);                     // the 8052 has taken it; may be NULL
};

void qs1000Power(struct Qs1000* q);
// Up to a clock of its 24 MHz from the frame's start; its samples go to `out`, in 16 bits and 8 below: a gain of 1 is 1 / 256 for that stream
void qs1000Run(struct Qs1000* q, const struct Qs1000Wiring* w, int64_t clocks, struct ArcStream* out);
// For a chip that has been run up to now
void qs1000Ask(struct Qs1000* q, bool on);       // a command waits
void qs1000Receive(struct Qs1000* q, uint8_t data);  // a byte has come in by the serial port
void qs1000Frame(struct Qs1000* q, int64_t clocks);
void qs1000Loaded(struct Qs1000* q);

#endif
