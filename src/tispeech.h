/* Copyright (c) Frank Palazzolo, Jarek Burczynski, Aaron Giles, Jonathan Gevaryahu, Raphael Nabet, Couriersud, Michael Zapf
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later */

// The voice inside Texas Instruments' speech chips, the TMS5100, the TMS5110 and the TMS5220 and their kin: a pulse or noise through a filter of ten
// stages. Its loudness, its pitch and the stages' coefficients come 40 times a second as numbers of places in tables, and it glides from one to the next in
// eight steps. The chips differ in their tables and in how they are told what to say.

#ifndef ARQCADE_TISPEECH_H
#define ARQCADE_TISPEECH_H

#include <stdbool.h>
#include <stdint.h>

enum { TI_STAGES = 10, TI_SILENCE = 0, TI_STOP = 15 };  // the last two: loudnesses that mean more

enum TiKind { TI_5110A, TI_M58817, TI_5200, TI_5220, TI_5100 };

struct TiFrame {                 // what a frame holds, as numbers of places in the tables
	uint8_t loudness, pitch;     // pitch 0: noise
	uint8_t stage[TI_STAGES];
};
struct TiVoice {                 // part of a board's state
	int32_t kept[TI_STAGES];     // what the filter's stages hold from one sample to the next
	int16_t stage[TI_STAGES];    // where it is just now
	int16_t loudness, before, pitch;
	uint16_t noise, beat;        // beat: samples since the last pulse
	struct TiFrame frame;        // where it goes to
	uint8_t asked;               // it is to speak
	uint8_t talks, sounds;       // it does from the next frame on; and it does now
	uint8_t turn, part, step;    // where in a frame it is: eight turns of 13 parts of two or three steps, a step to a sample
	uint8_t first;               // the step that a part begins with: 1 for the usual speed, 0 for the slow one
	uint8_t jumps;               // it doesn't glide to this frame, for it goes from voice to noise or back, or from silence
	uint8_t quiet, noisy;        // the last frame was silent, or noise
	uint8_t clear, clearLast;    // the frame that is spoken has nothing for any stage, or for the last six
	uint8_t still;               // the pulse is held at its beginning
	uint8_t spare[5];
};

void tiVoicePower(struct TiVoice* v);
void tiVoiceSpeak(struct TiVoice* v, bool slow);  // from the next frame on
bool tiVoiceBusy(const struct TiVoice* v);        // it speaks or is about to
// A sample, as MAME has it from -32768 to 32767. next() is called when the next frame is wanted.
int16_t tiVoiceSample(struct TiVoice* v, enum TiKind kind, void (*next)(struct TiVoice* v));
// For next(): a frame out of a stream of bits. dry() says that there are no more, and that what is left of the frame stays as it was; it may be NULL
void tiVoiceFrame(struct TiVoice* v, enum TiKind kind, unsigned (*bits)(unsigned count), bool (*dry)(void));
void tiVoiceLoaded(struct TiVoice* v, enum TiKind kind);

#endif
