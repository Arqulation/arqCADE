/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "samples.h"

#include "archive.h"
#include "sets.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct {
	int16_t* data;
	uint32_t count, rate;
} sounds[ARC_SAMPLE_SOUNDS];

void arcSamplesFree(void) {
	for (unsigned i = 0; i < ARC_SAMPLE_SOUNDS; i++) {
		free(sounds[i].data);
	}
	memset(sounds, 0, sizeof(sounds));
}

void arcSamplesOwn(unsigned sound, int16_t* data, uint32_t count, uint32_t rate) {
	free(sounds[sound].data);
	sounds[sound].data = data, sounds[sound].count = data ? count : 0, sounds[sound].rate = rate;
}

static uint32_t little(const uint8_t* p, unsigned bytes) {
	uint32_t v = 0;
	while (bytes--) {
		v = v << 8 | p[bytes];
	}
	return v;
}

// A WAV file of whole numbers, 8 or 16 bits; two channels are put together.
static bool wave(unsigned sound, const uint8_t* file, uint32_t size) {
	if (size < 12 || memcmp(file, "RIFF", 4) || memcmp(file + 8, "WAVE", 4)) {
		return false;
	}
	uint32_t rate = 0, channels = 0, bits = 0;
	for (uint32_t at = 12; size - at >= 8;) {
		const uint8_t* const chunk = file + at + 8;
		uint32_t length = little(file + at + 4, 4);
		length = length < size - at - 8 ? length : size - at - 8;  // (some say more than there is)
		if (!memcmp(file + at, "fmt ", 4) && length >= 16) {
			uint32_t const kind = little(chunk, 2);
			channels = little(chunk + 2, 2), rate = little(chunk + 4, 4), bits = little(chunk + 14, 2);
			if ((kind != 1 && kind != 0xFFFE) || !channels || channels > 2 || (bits != 8 && bits != 16) || !rate || rate > 384000) {
				return false;
			}
		} else if (!memcmp(file + at, "data", 4) && rate) {
			uint32_t const bytes = bits / 8, count = length / (bytes * channels);
			int16_t* const data = count ? malloc(count * sizeof(*data)) : NULL;
			if (!data) {
				return false;
			}
			for (uint32_t i = 0; i < count; i++) {
				int32_t sum = 0;
				for (uint32_t c = 0; c < channels; c++) {
					const uint8_t* const p = chunk + (i * channels + c) * bytes;
					sum += bytes == 1 ? (*p - 0x80) * 256 : (int16_t) little(p, 2);
				}
				data[i] = (int16_t) (sum / (int32_t) channels);
			}
			arcSamplesOwn(sound, data, count, rate);
			return true;
		}
		at += 8 + length;
		at += length & 1 && at < size;
	}
	return false;
}

void arcSamplesLoad(const char* pack, const char* const* names, char* problem, size_t size) {
	char path[4096 + 512];
	struct ArcArchive a;
	arcSamplesFree();
	if (!arcSoundPack(pack, path, sizeof(path)) || !arcArchiveOpen(&a, path)) {
		snprintf(problem, size, "without its sounds, which are recordings: %s.zip, in a folder called samples beside the games", pack);
		return;
	}
	unsigned missing = 0;
	for (unsigned i = 0; names[i] && i < ARC_SAMPLE_SOUNDS; i++) {
		char name[128];
		int const n = snprintf(name, sizeof(name), "%.*s.wav", (int) strcspn(names[i], "#"), names[i]);
		const char* const other = strchr(names[i], '#');
		uint32_t const wanted = arcNameCrc(name, (size_t) n), otherwise = other ? (uint32_t) strtoul(other + 1, NULL, 16) : wanted;
		bool there = false;
		for (int k = 0; k < a.count && !there; k++) {
			if (a.members[k].name == wanted || a.members[k].name == otherwise) {
				uint8_t* const file = arcArchiveRead(&a, &a.members[k]);
				there = file && wave(i, file, a.members[k].size);
				free(file);
			}
		}
		missing += !there;
	}
	arcArchiveClose(&a);
	if (missing) {
		snprintf(problem, size, "%u of its sounds aren't in %s.zip", missing, pack);
	}
}

void arcSamplesPower(struct ArcSamples* s) {
	for (unsigned i = 0; i < ARC_SAMPLE_CHANNELS; i++) {
		memset(&s->channel[i], 0, sizeof(s->channel[i]));
		s->channel[i].volume = 256, s->channel[i].sound = -1;
	}
}

void arcSamplePart(struct ArcSamples* s, unsigned channel, unsigned sound, uint32_t from, uint32_t count, bool loop) {
	struct ArcSampleChannel* const c = &s->channel[channel];
	uint32_t const all = sound < ARC_SAMPLE_SOUNDS ? sounds[sound].count : 0;
	from = from < all ? from : all;
	c->at = 0, c->from = from, c->count = count < all - from ? count : all - from;
	c->rate = all ? sounds[sound].rate : 0, c->loop = loop, c->sound = c->count ? (int8_t) sound : -1;
}

void arcSampleStart(struct ArcSamples* s, unsigned channel, unsigned sound, bool loop) {
	arcSamplePart(s, channel, sound, 0, UINT32_MAX, loop);
}

uint32_t arcSampleRate(unsigned sound) {
	return sound < ARC_SAMPLE_SOUNDS && sounds[sound].count ? sounds[sound].rate : 0;
}

void arcSampleStop(struct ArcSamples* s, unsigned channel) {
	s->channel[channel].sound = -1;
}

void arcSamplesTo(struct ArcSamples* s, unsigned n, unsigned rate, struct ArcStream* out) {
	int32_t sums[2][256];
	while (n) {
		unsigned const now = n < 256 ? n : 256;
		n -= now;
		memset(sums, 0, sizeof(sums));
		for (unsigned i = 0; i < ARC_SAMPLE_CHANNELS; i++) {
			struct ArcSampleChannel* const c = &s->channel[i];
			if (c->sound < 0 || c->paused) {
				continue;
			}
			// (a state from a machine that has another pack can point past this one's sound)
			if (c->sound >= ARC_SAMPLE_SOUNDS || !c->count || c->from > sounds[c->sound].count || c->count > sounds[c->sound].count - c->from) {
				c->sound = -1;
				continue;
			}
			const int16_t* const data = sounds[c->sound].data + c->from;
			uint64_t const step = ((uint64_t) c->rate << 32) / rate, end = (uint64_t) c->count << 32;
			for (unsigned k = 0; k < now; k++) {
				if (c->at >= end) {
					if (!c->loop) {
						c->sound = -1;
						break;
					}
					c->at %= end;
				}
				uint32_t const at = (uint32_t) (c->at >> 32), next = at + 1 < c->count ? at + 1 : 0;
				int32_t const part = (int32_t) (c->at >> 17 & 0x7FFF);
				int32_t const v = (data[at] * (0x8000 - part) + data[next] * part) >> 15;
				int32_t const loud = v * c->volume >> 8;
				sums[0][k] += c->side == 2 ? 0 : loud, sums[1][k] += c->side == 1 ? 0 : loud;
				c->at += step;
			}
		}
		for (unsigned k = 0; k < now; k++) {
			arcStreamAdd(out, sums[0][k], sums[1][k]);
		}
	}
}
