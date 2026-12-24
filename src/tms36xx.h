/* Copyright (c) Juergen Buchmueller
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later */

// Texas Instruments' TMS3615 and TMS3617 and the MM6221AA, melody chips of the 1970s: a note sounds as up to six square waves, from the 16 foot pipe
// of an organ to the 2 foot one, each of which dies away as fast as the capacitor on its pin lets it. While a note sounds, the one before may still
// be heard. The first two are told every note; the MM6221AA has three tunes inside and is told which.

#ifndef ARQCADE_TMS36XX_H
#define ARQCADE_TMS36XX_H

#include "board.h"

enum { TMS36XX_RATE = 64, TMS36XX_VOICES = 6 };  // it makes a sample every 64th of its clock

struct Tms36xx {               // part of a board's state
	int64_t at;                // how far it has run, in samples
	int32_t beat, wait;        // until the tune's next note
	int32_t level[2 * TMS36XX_VOICES], fall[2 * TMS36XX_VOICES], count[2 * TMS36XX_VOICES], pitch[2 * TMS36XX_VOICES];
	uint16_t high;             // which of the waves are
	uint8_t tune, place, octave, second;  // second: the note sounds on the second six
};
struct Tms36xxWiring {
	uint32_t clock;
	uint16_t beat;             // thousandths of a second from one note of a tune to the next; 0 for a chip that is told its notes
	uint16_t decay[TMS36XX_VOICES];  // thousandths of a second until each voice is silent, or 0 for one that isn't used
	uint8_t off;               // the voices that are switched off just now, a bit each: they die away unheard
};

void tms36xxPower(struct Tms36xx* t);
void tms36xxTo(struct Tms36xx* t, const struct Tms36xxWiring* w, int64_t sample, struct ArcStream* s);  // before anything is written
void tms36xxTune(struct Tms36xx* t, uint8_t tune);                  // 0: silence
void tms36xxNote(struct Tms36xx* t, uint8_t octave, uint8_t note);  // from 0, a B, to 12, the B above it
void tms36xxFrame(struct Tms36xx* t, int64_t samples);
void tms36xxLoaded(struct Tms36xx* t);

#endif
