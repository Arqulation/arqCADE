/* Copyright (c) Angelo Salese
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later AND GPL-2.0-or-later
 *
 * After MAME's nichibutsu/nb1412m2.cpp (LGPL-2.1-or-later). */

#include "nb1412.h"

#include <string.h>

enum {
	TIMER = 256 * 35, SAMPLE = 256 * 12,  // clocks, by the rate (the rates are guesses of MAME's that sound right)
	END = 0x80,                  // the byte that ends a sample
	WHOLE = 0x43,                // what the key and what is taken away add up to
};
enum Register { STOP = 0x11, RATE = 0x18, HOW = 0x32, FROM = 0x33, KEY = 0x35, BYTE = 0x37, TIMER_ON = 0x40, TIMER_DONE = 0x41, FIRST = 0x51, KEPT = 0x90 };
enum { PLAY = 2 };               // in register HOW

void nb1412Power(struct Nb1412* c) {
	memset(c, 0, sizeof(*c));
	c->timer = c->sample = INT64_MAX;
	c->at = 0xFF, c->rate = 2, c->step = SAMPLE / 2, c->kept[0] = 0x18;
}

void nb1412Select(struct Nb1412* c, uint8_t at) {
	c->at = at;
}

static void half(uint16_t* word, bool low, uint8_t data) {
	*word = (uint16_t) (low ? (*word & 0xFF00) | data : (*word & 0x00FF) | data << 8);
}

void nb1412Write(struct Nb1412* c, uint8_t data, int64_t now) {
	switch (c->at) {
	case STOP:
		c->sample = data ? c->sample : INT64_MAX;
		break;
	case RATE: c->rate = (uint8_t) ((data >> 4 & 3) + 1); break;
	case HOW:
		if (data == PLAY) {
			c->next = c->first, c->step = (uint16_t) (SAMPLE / c->rate), c->sample = now + c->step;
		}
		break;
	case FROM: case FROM + 1: half(&c->from, c->at != FROM, data); break;
	case KEY: case KEY + 1: half(&c->key, c->at != KEY, data); break;
	case TIMER_ON: c->timer = now + TIMER / c->rate; break;
	case TIMER_DONE: c->done = 0, c->timer = INT64_MAX; break;
	case FIRST: case FIRST + 1: half(&c->first, c->at != FIRST, data); break;
	default:
		if (c->at >= KEPT && c->at < KEPT + NB1412_KEPT) {
			c->kept[c->at - KEPT] = data;
		}
		break;
	}
}

uint8_t nb1412Read(const struct Nb1412* c, const struct ArcMemory* rom) {
	switch (c->at) {
	case BYTE: return (uint8_t) (rom->data[c->from & 0x1FFF & (rom->size - 1)] - (WHOLE - rom->data[c->key & (rom->size - 1)]));
	case TIMER_DONE: return c->done;
	default: return c->at >= KEPT && c->at < KEPT + NB1412_KEPT ? c->kept[c->at - KEPT] : 0;
	}
}

int64_t nb1412Next(const struct Nb1412* c) {
	return c->timer < c->sample ? c->timer : c->sample;
}

bool nb1412Due(struct Nb1412* c, const struct ArcMemory* rom, int64_t now, uint8_t* level) {
	if (now >= c->timer) {
		c->done = 1, c->timer = INT64_MAX;
	}
	if (now < c->sample) {
		return false;
	}
	*level = rom->data[c->next & (rom->size - 1)];
	c->next++;
	c->sample = *level == END ? INT64_MAX : c->sample + c->step;
	return true;
}

void nb1412Frame(struct Nb1412* c, int64_t clocks) {
	c->timer -= c->timer == INT64_MAX ? 0 : clocks;
	c->sample -= c->sample == INT64_MAX ? 0 : clocks;
}

void nb1412Loaded(struct Nb1412* c) {
	c->rate = c->rate < 1 || c->rate > 4 ? 2 : c->rate, c->done &= 1;
	c->step = c->step < SAMPLE / 4 || c->step > SAMPLE ? SAMPLE / 2 : c->step;
	c->timer = c->timer != INT64_MAX && (c->timer < -1000 || c->timer > 200000) ? INT64_MAX : c->timer;
	c->sample = c->sample != INT64_MAX && (c->sample < -1000 || c->sample > 200000) ? INT64_MAX : c->sample;
}
