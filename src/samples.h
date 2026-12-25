/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Recorded sounds, for boards whose sound circuits nobody has measured: MAME plays recordings of them, from packs that
// its users keep (one zip of WAV files a game), and so does this. Boards that play sounds out of their own ROMs at a rate
// of their own use it as well.

#ifndef ARQCADE_SAMPLES_H
#define ARQCADE_SAMPLES_H

#include "board.h"

enum { ARC_SAMPLE_CHANNELS = 16, ARC_SAMPLE_SOUNDS = 64 };
struct ArcSamples {  // a board keeps it in its state, set to zeros before arcSamplesPower
	struct ArcSampleChannel {
		uint64_t at;           // how far it has played, in 2^-32 of the sound's samples
		uint32_t from, count;  // the part of the sound that it plays
		uint32_t rate;         // samples a second: a board can change it while the sound plays
		uint16_t volume;       // 256: as recorded
		int8_t sound;          // -1: silent
		bool loop : 1, paused : 1;
		uint8_t side;          // 0: heard on both sides, 1: on the left, 2: on the right
	} channel[ARC_SAMPLE_CHANNELS];
};

// When a board is loaded. The pack is a zip or 7z called so in a folder "samples" beside the games or in the system folder;
// names are its files' without ".wav", up to a NULL, and sounds are numbered in that order. What isn't there stays silent, and
// problem says so. Where another pack has the same recording under a name of its own, that one's checksum (arcNameCrc of it with
// the ".wav") may follow after a '#', as eight hexadecimal digits: "shoot#e13bacf9".
void arcSamplesLoad(const char* pack, const char* const* names, char* problem, size_t size);
// A sound of the board's own: malloc'd, and freed here when the board goes.
void arcSamplesOwn(unsigned sound, int16_t* data, uint32_t count, uint32_t rate);
void arcSamplesFree(void);

void arcSamplesPower(struct ArcSamples* s);  // silent, at full volume
void arcSampleStart(struct ArcSamples* s, unsigned channel, unsigned sound, bool loop);
void arcSamplePart(struct ArcSamples* s, unsigned channel, unsigned sound, uint32_t from, uint32_t count, bool loop);
void arcSampleStop(struct ArcSamples* s, unsigned channel);
uint32_t arcSampleRate(unsigned sound);  // the samples a second that it was recorded at, 0 for one that isn't there
static inline bool arcSamplePlaying(const struct ArcSamples* s, unsigned channel) {
	return s->channel[channel].sound >= 0;
}
// The next n samples of all channels together, at `rate` a second (that of the mix, so that they are read only once)
void arcSamplesTo(struct ArcSamples* s, unsigned n, unsigned rate, struct ArcStream* out);

#endif
