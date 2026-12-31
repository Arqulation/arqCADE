/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// Chips that each make samples at a rate of their own, mixed at one rate: between two of a chip's samples the
// mix takes from both in proportion. All in integers, so that every machine gives the same sound.

#include "board.h"

#include <stddef.h>
#include <string.h>

int16_t arcSound[2 * ARC_SOUND_MAX];
unsigned arcSoundCount;

void arcStreamSet(struct ArcStream* s, double rate, double mixRate, double gain) {
	memset(s, 0, sizeof(*s));
	s->step = (uint64_t) (rate / mixRate * 4294967296.0 + 0.5);
	s->gain = (int32_t) (gain * 65536.0 + 0.5);
	s->count = 1;  // (a sample of silence, for the first one to come up from)
}

void arcStreamRate(struct ArcStream* s, double rate, double mixRate) {
	s->step = (uint64_t) (rate / mixRate * 4294967296.0 + 0.5);
}

enum {
	CARRIED = 4,      // the most samples a stream has left after a mix
	CARRIED_FAST = 8, // and one that a circuit reads (src/discrete), whose chip can make several for each of the circuit's
};

void arcStreamPart(struct ArcStream* s) {
	arcStatePart(s, offsetof(struct ArcStream, left), NULL);
	arcStatePart(s->left, CARRIED * sizeof(s->left[0]), NULL);
	arcStatePart(s->right, CARRIED * sizeof(s->right[0]), NULL);
}

void arcStreamPartFast(struct ArcStream* s) {
	arcStatePart(s->left + CARRIED, (CARRIED_FAST - CARRIED) * sizeof(s->left[0]), NULL);
	arcStatePart(s->right + CARRIED, (CARRIED_FAST - CARRIED) * sizeof(s->right[0]), NULL);
}

void arcStreamLoaded(struct ArcStream* s) {
	s->count = s->count < 1 ? 1 : s->count > CARRIED_FAST ? CARRIED_FAST : s->count;
	s->at &= UINT64_C(0x3FFFFFFFF);
	s->step &= UINT64_C(0xFFFFFFFFFF);
}

void arcStreamMix(struct ArcStream* s, int32_t* sums, unsigned n) {
	if (!s->count) {
		return;
	}
	uint32_t const lastOne = s->count - 1;
	if (s->step == UINT64_C(1) << 32) {
		// The mix is made at this chip's rate: its samples as they are
		for (unsigned i = 0; i < n; i++) {
			uint32_t const k = i + 1 < s->count ? i + 1 : lastOne;
			sums[2 * i] += (int32_t) ((int64_t) s->left[k] * s->gain >> 8);
			sums[2 * i + 1] += (int32_t) ((int64_t) s->right[k] * s->gain >> 8);
		}
		s->left[0] = s->left[lastOne], s->right[0] = s->right[lastOne];
		s->count = 1;
		return;
	}
	for (unsigned i = 0; i < n; i++) {
		s->at += s->step;
		uint32_t k = (uint32_t) (s->at >> 32);
		int64_t part = (int64_t) (s->at >> 16 & 0xFFFF);
		if (k >= lastOne) {
			k = lastOne, part = 0;  // (its next sample isn't made yet: the last one holds)
		}
		uint32_t const next = k < lastOne ? k + 1 : k;
		int64_t const l = s->left[k] * (65536 - part) + s->left[next] * part, r = s->right[k] * (65536 - part) + s->right[next] * part;
		sums[2 * i] += (int32_t) ((l >> 16) * s->gain >> 8);
		sums[2 * i + 1] += (int32_t) ((r >> 16) * s->gain >> 8);
	}
	// What the mix has passed is let go, all but the sample it is coming from.
	uint32_t gone = (uint32_t) (s->at >> 32);
	gone = gone < lastOne ? gone : lastOne;
	s->count -= gone;
	memmove(s->left, s->left + gone, s->count * sizeof(s->left[0]));
	memmove(s->right, s->right + gone, s->count * sizeof(s->right[0]));
	s->at -= (uint64_t) gone << 32;
	if (s->at >> 32) {
		s->at &= 0xFFFFFFFF;  // (the chip is a sample behind, so its last one was held)
	}
	for (; s->count > CARRIED; s->count--) {
		// (It is ahead, by a rate rounded or a state from elsewhere: the oldest goes unheard.)
		memmove(s->left, s->left + 1, (s->count - 1) * sizeof(s->left[0]));
		memmove(s->right, s->right + 1, (s->count - 1) * sizeof(s->right[0]));
	}
}

void arcSoundFinish(const int32_t* sums, unsigned n) {
	arcSoundCount = n;
	for (unsigned i = 0; i < 2 * n; i++) {
		int32_t const v = (sums[i] + 128) >> 8;
		arcSound[i] = (int16_t) (v > 32767 ? 32767 : v < -32768 ? -32768 : v);
	}
}
