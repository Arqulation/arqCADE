/* Copyright (c) Juergen Buchmueller, Mike Balfour, Howie Cohen, Olivier Galibert, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sound/upd7759.cpp (BSD-3-Clause). */

#include "upd7759.h"

#include <string.h>

enum { IDLE, DROP, START, FIRST, LAST_SAMPLE, DUMMY1, HIGH, LOW, DUMMY2, HEADER, COUNT, UPPER, LOWER, STATES };

void upd7759Power(struct Upd7759* u) {
	memset(u, 0, sizeof(*u));
	u->reset = u->md = u->rate = 1;
}

static void adpcm(struct Upd7759* u, unsigned nibble) {
	static const uint8_t steps[16][8] = {
		{ 0, 0, 1, 2, 3, 5, 7, 10 }, { 0, 1, 2, 3, 4, 6, 8, 13 }, { 0, 1, 2, 4, 5, 7, 10, 15 }, { 0, 1, 3, 4, 6, 9, 13, 19 },
		{ 0, 2, 3, 5, 8, 11, 15, 23 }, { 0, 2, 4, 7, 10, 14, 19, 29 }, { 0, 3, 5, 8, 12, 16, 22, 33 }, { 1, 4, 7, 10, 15, 20, 29, 43 },
		{ 1, 4, 8, 13, 18, 25, 35, 53 }, { 1, 6, 10, 16, 22, 31, 43, 64 }, { 2, 7, 12, 19, 27, 37, 51, 76 }, { 2, 9, 16, 24, 34, 46, 64, 96 },
		{ 3, 11, 19, 29, 41, 57, 79, 117 }, { 4, 13, 24, 36, 50, 69, 96, 143 }, { 4, 16, 29, 44, 62, 85, 118, 175 }, { 6, 20, 36, 54, 76, 104, 144, 214 },
	};
	static const int8_t moves[8] = { -1, -1, 0, 0, 1, 2, 2, 3 };
	int const step = steps[u->level][nibble & 7];
	u->sample = (int16_t) (u->sample + (nibble & 8 ? -step : step));
	int const level = u->level + moves[nibble & 7];
	u->level = (int8_t) (level < 0 ? 0 : level > 15 ? 15 : level);
}

static void ask(struct Upd7759* u, int32_t clocks, uint8_t next) {
	u->drq = 1;
	u->left = clocks, u->state = next;
}

// The numbers of clocks are MAME's, some measured there and some guessed.
bool upd7759Step(struct Upd7759* u) {
	bool const before = u->drq;
	switch (u->state) {
	case IDLE:
		u->left = 4;
		break;
	case DROP:
		u->drq = 0;
		u->left = u->afterLeft, u->state = u->after;
		break;
	case START:
		u->wanted = 0x10;  // (fed from outside; the number would come from the port otherwise)
		u->left = 70, u->state = FIRST;
		break;
	case FIRST:
		ask(u, 44, LAST_SAMPLE);
		break;
	case LAST_SAMPLE:
		u->last = u->fifo;
		ask(u, 28, u->wanted > u->last ? IDLE : DUMMY1);
		break;
	case DUMMY1:
		ask(u, 32, HIGH);
		break;
	case HIGH:
		ask(u, 44, LOW);
		break;
	case LOW:
		ask(u, 36, DUMMY2);
		break;
	case DUMMY2:
		u->heard = 0;
		ask(u, 36, HEADER);
		break;
	case HEADER:
		u->repeat -= u->repeat != 0;
		u->header = u->fifo;
		u->rate = (uint8_t) ((u->header & 0x3F) + 1);
		switch (u->header >> 6) {
		case 0:  // silence
			ask(u, 1024 * u->rate, u->header == 0 && u->heard ? IDLE : HEADER);
			u->sample = 0, u->level = 0;
			break;
		case 1:
			u->nibbles = 256;
			ask(u, 36, UPPER);
			break;
		case 2:
			ask(u, 36, COUNT);
			break;
		default:
			u->repeat = (uint8_t) ((u->header & 7) + 1);
			ask(u, 36, HEADER);
			break;
		}
		u->heard |= u->header != 0;
		break;
	case COUNT:
		u->nibbles = (uint16_t) (u->fifo + 1);
		ask(u, 36, UPPER);
		break;
	case UPPER:
		u->data = u->fifo;
		adpcm(u, u->data >> 4);
		ask(u, u->rate * 4, --u->nibbles ? LOWER : HEADER);
		break;
	default:
		adpcm(u, u->data & 15);
		u->left = u->rate * 4, u->state = --u->nibbles ? UPPER : HEADER;
		break;
	}
	if (u->drq) {
		u->after = u->state, u->afterLeft = u->left - 21;
		u->state = DROP, u->left = 21;
	}
	return u->drq && !before;
}

void upd7759Reset(struct Upd7759* u, bool high) {
	if (u->reset && !high) {
		uint8_t const md = u->md, fifo = u->fifo;
		memset(u, 0, sizeof(*u));
		u->md = md, u->fifo = fifo;
	}
	u->reset = high;
}

void upd7759Md(struct Upd7759* u, bool high) {
	if (u->state == IDLE && u->reset) {
		if (u->md && !high) {
			u->slave = 1;
			u->state = START, u->left = 0;
		} else if (!u->md && high) {
			u->slave = 0;
		}
	}
	u->md = high;
}

void upd7759Loaded(struct Upd7759* u) {
	u->state = u->state < STATES ? u->state : IDLE;
	u->after = u->after < STATES && u->after != DROP ? u->after : IDLE;
	u->level = u->level < 0 || u->level > 15 ? 0 : u->level;
	u->rate = u->rate < 1 || u->rate > 64 ? 1 : u->rate;
	u->left = u->left < 0 || u->left > 65536 ? 0 : u->left;
	u->afterLeft = u->afterLeft < -21 || u->afterLeft > 65536 ? 0 : u->afterLeft;
}
