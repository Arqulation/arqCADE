/* Copyright (c) Ed Bernard, Jonathan Gevaryahu, hap
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sound/s14001a.cpp (BSD-3-Clause). */

#include "s14001a.h"

#include <string.h>

enum State { IDLE, WAITS, LIST_HIGH, LIST_LOW, SOUND, KIND, SPEAKS, ENDS, STATES };
enum { MIDDLE = 7, TOP = 15, STEPS = 32, LENGTH = 0x80, PIECES = 0x200 };

static uint16_t placeOf(const struct S14001a* s) {
	uint8_t const step = s->voiced && s->length & 1 && s->state == SPEAKS ? STEPS - 1 - s->step : s->step;
	return (uint16_t) (s->piece << 3 | step >> 2);
}

// The level's way hangs on the two bits before as well. (Backwards it is what it was the other way round.)
static void levelMove(struct S14001a* s, uint8_t byte) {
	static const uint8_t ways[4][4] = { { 3, 3, 1, 1 }, { 1, 1, 0, 0 }, { 0, 0, 1, 1 }, { 1, 1, 3, 3 } };
	unsigned const quarter = s->length & 3;
	bool const back = s->voiced && quarter & 1, begins = !s->step;
	unsigned const place = (s->step & 3u) ^ (back ? 3u : 0), bits = byte >> (6 - 2 * place) & 3, was = quarter == 0 && begins ? 2 : s->was;
	int const way = back ? begins ? 0 : ways[was][bits] : ways[bits][was];
	bool const up = back ? was < 2 : bits >= 2;
	s->was = (uint8_t) bits;
	if (s->silent || (s->voiced && quarter & 2)) {
		s->level = MIDDLE;
		return;
	}
	int const from = quarter == 0 && begins ? MIDDLE : s->level, to = up ? from + way : from - way;
	s->level = (uint8_t) (to < 0 ? 0 : to > TOP ? TOP : to);
}

static uint8_t speak(struct S14001a* s, uint8_t byte) {
	levelMove(s, byte);
	bool const quarter = s->step == STEPS - 1, period = quarter && (s->length & 0x0F) == 0x0F, ends = period && s->length == LENGTH - 1;
	s->step = (s->step + 1) % STEPS;
	s->length = (uint8_t) ((s->length + quarter) % LENGTH);
	if (s->voiced && period) {
		s->length = (uint8_t) ((s->length & 0x70) | s->again << 2);
	}
	if (s->voiced ? period : quarter) {
		s->piece = (s->piece + 1) % PIECES;
	}
	s->at = ends && !s->last ? s->list : placeOf(s);
	return !ends ? SPEAKS : s->last ? ENDS : SOUND;
}

static void step(struct S14001a* s, const uint8_t* rom) {
	uint8_t const byte = rom[s->at % S14001A_ROM];
	uint8_t next = IDLE;
	s->level = s->state == SPEAKS ? s->level : MIDDLE;
	switch (s->state) {
	case WAITS:                       // the word is taken for as long as START is high
		s->piece = s->word >> 2, s->step = (uint8_t) ((s->word & 3) << 3);
		s->at = placeOf(s);
		s->busy = 1;
		next = LIST_HIGH;
		break;
	case LIST_HIGH:
		s->list = (uint16_t) (byte << 4);
		s->step = (s->step + 4) % STEPS;
		s->at = placeOf(s);
		next = LIST_LOW;
		break;
	case LIST_LOW:
		s->list |= byte >> 4;
		s->at = s->list;
		next = SOUND;
		break;
	case SOUND:
		s->piece = (uint16_t) (byte << 1), s->step = 0;
		s->at = ++s->list;
		next = KIND;
		break;
	case KIND:
		s->last = byte >> 7, s->voiced = byte >> 6 & 1, s->silent = byte >> 5 & 1, s->again = byte & 3;
		s->length = (uint8_t) ((byte & 0x1F) << 2), s->step = 0;
		s->list++;
		s->at = placeOf(s);
		next = SPEAKS;
		break;
	case SPEAKS:
		next = speak(s, byte);
		break;
	case ENDS: break;
	default: s->busy = 0; break;
	}
	s->state = s->start ? WAITS : next;
}

int s14001aClock(struct S14001a* s, const uint8_t* rom) {
	s->half ^= 1;
	if (s->half) {
		step(s, rom);
	} else {
		s->heard = s->level;
	}
	return s->heard - MIDDLE;
}

void s14001aWord(struct S14001a* s, uint8_t word) {
	s->word = word & 0x3F;
}

void s14001aStart(struct S14001a* s, bool on) {
	s->state = on && !s->start ? WAITS : s->state;
	s->start = on;
}

void s14001aPower(struct S14001a* s) {
	memset(s, 0, sizeof(*s));
	s->level = s->heard = MIDDLE;
}

void s14001aLoaded(struct S14001a* s) {
	s->state %= STATES, s->step %= STEPS, s->length %= LENGTH, s->piece %= PIECES;
	s->level &= TOP, s->heard &= TOP, s->was &= 3, s->again &= 3;
	s->half &= 1, s->start &= 1, s->busy &= 1, s->last &= 1, s->voiced &= 1, s->silent &= 1;
}
