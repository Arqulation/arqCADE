/* Copyright (c) hap
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/sound/i5000.cpp (BSD-3-Clause). */

#include "i5000snd.h"

#include <string.h>

enum { MARK = 0x7F7F, HEAD = 4, STARTS = 0x42, STOPS = 0x43 };

// The loudness goes down by a 1.032th part with each step from 2047 on; the last is silence
static uint16_t loudness(uint8_t step) {
	static uint16_t table[256];
	if (!table[0]) {
		double level = 2047.0;
		for (unsigned i = 0; i < 255; i++) {
			table[i] = (uint16_t) (level + 0.5);
			level /= 1.032;
		}
	}
	return table[step];
}

static uint16_t word(const struct I5000Rom* rom, uint32_t place) {
	const uint8_t* const at = rom->data + 2 * (size_t) (place & (rom->words - 1));
	return (uint16_t) (at[1] << 8 | at[0]);
}

// The next word of a sample; false at its end
static bool next(struct I5000Snd* s, const struct I5000Rom* rom, unsigned v) {
	s->voice[v].bit &= 15;
	s->voice[v].word = word(rom, s->voice[v].place);
	s->voice[v].place = (s->voice[v].place + 1) & (rom->words - 1);
	return s->voice[v].word != MARK;  // (the word behind that says how it ends, or goes on)
}

static void begin(struct I5000Snd* s, const struct I5000Rom* rom, unsigned v) {
	uint32_t const at = (uint32_t) s->registers[4 * v + 1] << 16 | s->registers[4 * v];
	uint16_t const kind = word(rom, at + 1);
	if (word(rom, at) != MARK) {
		return;
	}
	bool const three = kind == 0x0104 || kind == 0x0304;
	s->voice[v].least = three ? 0x140 : 0x100;
	s->voice[v].bits = three ? 3 : 4;
	s->voice[v].mask = three ? 14 : 15;
	s->voice[v].place = (at + HEAD) & (rom->words - 1);
	s->voice[v].wait = 0, s->voice[v].bit = 0;
	msm5205Reset(&s->voice[v].adpcm);
	s->voice[v].playing = next(s, rom, v);
}

void i5000sndWrite(struct I5000Snd* s, const struct I5000Rom* rom, unsigned at, uint16_t data) {
	at &= I5000_REGISTERS - 1;
	if (at < 4 * I5000_VOICES && (at & 3) == 2) {
		s->voice[at >> 2].each = (0x1FF - (data & 0xFF)) << (~data >> 8 & 3);
	} else if (at < 4 * I5000_VOICES && (at & 3) == 3) {
		s->voice[at >> 2].loud[0] = loudness((uint8_t) (data >> 8)), s->voice[at >> 2].loud[1] = loudness((uint8_t) data);
	} else if (at == STARTS || at == STOPS) {
		for (unsigned v = 0; v < I5000_VOICES; v++) {
			if (data >> v & 1 && at == STOPS) {
				s->voice[v].playing = 0;
			} else if (data >> v & 1 && !s->voice[v].playing) {
				begin(s, rom, v);
			}
		}
	}
	s->registers[at] = data;
}

uint16_t i5000sndRead(const struct I5000Snd* s, unsigned at) {
	unsigned playing = 0;
	for (unsigned v = 0; v < I5000_VOICES; v++) {
		playing |= (unsigned) s->voice[v].playing << v;
	}
	return (uint16_t) ((at & (I5000_REGISTERS - 1)) == STARTS ? playing : 0);
}

static void step(struct I5000Snd* s, const struct I5000Rom* rom, unsigned v) {
	s->voice[v].wait += s->voice[v].each;
	unsigned data = s->voice[v].word >> s->voice[v].bit;
	s->voice[v].bit += s->voice[v].bits;
	if (s->voice[v].bit & 16) {
		if (!next(s, rom, v)) {
			s->voice[v].playing = 0;
			s->voice[v].left = s->voice[v].right = 0;
			return;
		}
		data |= (unsigned) s->voice[v].word << (s->voice[v].bits - s->voice[v].bit);
	}
	int const level = msm6585Next(&s->voice[v].adpcm, data & s->voice[v].mask);
	s->voice[v].left = level * s->voice[v].loud[0] / 128, s->voice[v].right = level * s->voice[v].loud[1] / 128;
}

void i5000sndTo(struct I5000Snd* s, const struct I5000Rom* rom, int64_t samples, struct ArcStream* out) {
	for (; s->at < samples; s->at++) {
		int32_t left = 0, right = 0;
		for (unsigned v = 0; v < I5000_VOICES; v++) {
			if (!s->voice[v].playing) {
				continue;
			}
			s->voice[v].wait -= s->voice[v].least;
			if (s->voice[v].wait <= 0) {
				step(s, rom, v);
			}
			left += s->voice[v].left, right += s->voice[v].right;
		}
		arcStreamAdd(out, left, right);
	}
}

void i5000sndPower(struct I5000Snd* s, const struct I5000Rom* rom) {
	memset(s, 0, sizeof(*s));
	for (unsigned i = 0; i < 4 * I5000_VOICES; i++) {
		i5000sndWrite(s, rom, i, 0);
	}
}

void i5000sndFrame(struct I5000Snd* s, int64_t samples) {
	s->at -= samples;
}

void i5000sndLoaded(struct I5000Snd* s, const struct I5000Rom* rom) {
	for (unsigned v = 0; v < I5000_VOICES; v++) {
		msm5205Loaded(&s->voice[v].adpcm);
		s->voice[v].place &= rom->words - 1;
		s->voice[v].bit &= 15, s->voice[v].playing &= 1;
		s->voice[v].bits = s->voice[v].bits == 3 ? 3 : s->voice[v].bits || s->voice[v].playing ? 4 : 0;  // (0: it was never started)
	}
	s->at = 0;
}
