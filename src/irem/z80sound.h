/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's irem/m72_a.cpp (BSD-3-Clause). */

// The sound of Irem's M72, M75, M77, M80, M81, M82, M84, M85, M90, M97 and M99: a Z80 with a YM2151, and a DAC for samples from a ROM, whose
// address counts up with every byte that is played. An NMI comes for each byte, or the board plays them without the Z80. What the main
// processor says waits in a latch. Only where the parts are differs. Times are the board's own ticks from the frame's start.

#ifndef ARQCADE_IREM_Z80SOUND_H
#define ARQCADE_IREM_Z80SOUND_H

#include "../board.h"

enum { Z80SOUND_HERTZ = 3579545, Z80SOUND_NONE = 0xFF };  // the crystal's of all but copies; a port that isn't there
struct Z80SoundWires {
	uint8_t chip;                // the first of the YM2151's two ports
	uint8_t latch, heard;        // the main processor's byte; and what is written to when it was read
	uint8_t place, shift;        // the two halves of a sample's address, the low one first, in steps of 2 to the power of shift bytes
	uint8_t sample, dac;         // the byte that is there; the DAC, to which a write moves the address on
	bool pair;                   // two YM2203s in place of the YM2151 (a copy)
	bool byHand;                 // the board itself plays a sample, up to this byte:
	uint8_t last;
	bool swapped;                // the main processor's byte brings the NMI, and the timer holds INT down until it's taken; the YM2151 has neither (a copy)
	bool one;                    // everything on one speaker
	double fm, psg, voice;       // how loud they are
	uint32_t hertz;
	bool halved;                 // the YM2203s run at half of the Z80's clock
	uint8_t (*in)(uint16_t port);                // the ports that are a board's own, or NULL
	void (*out)(uint16_t port, uint8_t data);
};
extern struct ArcZ80Bus z80SoundBus;             // where the board puts the Z80's memory, after z80SoundLoad

// samples: may be NULL. base: the board's ticks in a second. period: those between two NMIs, or the bytes that the board plays; 0 for none
void z80SoundLoad(const struct Z80SoundWires* wires, const struct ArcMemory* samples, uint32_t base, uint32_t period);
void z80SoundPower(uint32_t first);              // when the first NMI is
void z80SoundTo(uint64_t ticks);
void z80SoundSend(uint64_t ticks, uint8_t data);
void z80SoundHold(uint64_t ticks, bool held);    // the Z80's reset
void z80SoundNmi(uint64_t ticks);
void z80SoundPlace(uint64_t ticks, uint32_t at); // where the sample is that is to be played
void z80SoundSpeak(uint64_t ticks, uint8_t level);  // somebody else has the DAC
uint8_t z80SoundSample(uint32_t at);             // a byte of that ROM
uint64_t z80SoundNow(void);                      // for the board's own ports
void z80SoundFrame(uint32_t length);             // to the frame's end; its sound goes out

#endif
