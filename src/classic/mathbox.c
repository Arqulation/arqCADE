/* Copyright (c) Eric Smith
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's atari/mathbox.cpp (BSD-3-Clause). */

#include "mathbox.h"

#include <string.h>

void mathBoxReset(struct MathBox* m) {
	memset(m, 0, sizeof(*m));
}

static int16_t low(int16_t* r, uint8_t data) {
	return *r = (int16_t) ((*r & 0xFF00) | data);
}
static int16_t high(int16_t* r, uint8_t data) {
	return *r = (int16_t) ((*r & 0xFF) | data << 8);
}

// Two products of 16 bits each are added; of what is below the point, only whether it makes one more
static int16_t added(int32_t a, int32_t b, int16_t* below) {
	int16_t const sum = (int16_t) ((a >> 1 & 0x7FFF) + (b >> 1 & 0x7FFF));
	*below = sum;
	return (int16_t) ((a >> 16) + (b >> 16) + (sum < 0));
}

static void turnedAcross(struct MathBox* m) {
	int16_t below;
	m->result = m->r[7] = added(m->r[0] * m->r[4], -m->r[1] * m->r[5], &below);
}

static void turnedAlong(struct MathBox* m) {
	int16_t below;
	m->result = m->r[8] = added(m->r[1] * m->r[4], m->r[0] * m->r[5], &below);
	m->r[9] = (int16_t) ((uint16_t) below << 1);
}

// r7 divided by a number of 32 bits, a bit of the result a round
static void divided(struct MathBox* m, int16_t above, int16_t below) {
	bool const isNegative = (m->r[7] ^ above) < 0;
	int16_t rest = above, bits = below;
	if (above < 0) {
		rest = (int16_t) (-above - 1), bits = (int16_t) (-below - 1);
		if (bits < 0 && bits + 1 < 0) {
			rest++;
		}
		bits++;
	}
	int16_t const by = (int16_t) (m->r[7] >= 0 ? m->r[7] : -m->r[7]);
	for (int left = m->r[6]; ; left--) {
		rest = (int16_t) (rest - by);
		unsigned const carry = (uint16_t) bits >> 15;
		bits = (int16_t) ((uint16_t) bits << 1);
		if (rest >= 0) {
			bits++;
		} else {
			rest = (int16_t) (rest + by);
		}
		rest = (int16_t) (((uint16_t) rest << 1) + carry);
		if (left <= 0) {
			break;
		}
	}
	m->r[15] = -1;
	m->result = (int16_t) (isNegative ? -bits : bits);
}

static void far(struct MathBox* m) {        // about how long a line is: its longer side and three eighths of its shorter
	int16_t const a = m->r[2], b = m->r[3];
	int16_t less = b >= a ? a : b, more = b >= a ? b : a;
	less >>= 2;
	more = (int16_t) (more + less);
	m->result = (int16_t) (more + (less >> 1));
}

void mathBoxGo(struct MathBox* m, unsigned what, uint8_t data) {
	int16_t* const r = m->r;
	switch (what & 31) {
	case 0x00: case 0x02: case 0x04: case 0x06: case 0x08: case 0x0A: m->result = low(&r[what >> 1 & 7], data); break;
	case 0x01: case 0x03: case 0x05: case 0x07: case 0x09: m->result = high(&r[what >> 1 & 7], data); break;
	case 0x0C: m->result = r[6] = data; break;
	case 0x15: m->result = low(&r[7], data); break;
	case 0x16: m->result = high(&r[7], data); break;
	case 0x1A: m->result = low(&r[8], data); break;
	case 0x1B: m->result = high(&r[8], data); break;
	case 0x0D: m->result = low(&r[10], data); break;
	case 0x0E: m->result = high(&r[10], data); break;
	case 0x0F: m->result = low(&r[11], data); break;
	case 0x10: m->result = high(&r[11], data); break;
	case 0x17: m->result = r[7]; break;
	case 0x19: m->result = r[8]; break;
	case 0x18: m->result = r[9]; break;
	case 0x0B:
		high(&r[5], data);
		r[4] = (int16_t) (r[4] - r[2]), r[5] = (int16_t) (r[5] - r[3]);
		turnedAcross(m);
		r[15] = -1;
		break;
	case 0x11:                             // turned both ways, moved, and divided
		high(&r[5], data);
		turnedAcross(m);
		r[7] = (int16_t) (r[7] + r[2]);
		turnedAlong(m);
		r[8] = (int16_t) (r[8] + r[3]), r[9] &= ~0xFF;
		divided(m, r[8], r[9]);
		break;
	case 0x12:
		turnedAlong(m);
		if (r[15] >= 0) {                  // (as it is when it was reset, or after 1C)
			r[8] = (int16_t) (r[8] + r[3]), r[9] &= ~0xFF;
			divided(m, r[8], r[9]);
		}
		break;
	case 0x13: divided(m, r[8], r[9]); break;
	case 0x14: divided(m, r[11], r[10]); break;
	case 0x1C:                             // a line is halved, again and again, for where it meets the window
		high(&r[5], data);
		for (int left = r[6]; ; left--) {
			int16_t const x = (int16_t) ((r[4] + r[7]) >> 1), y = (int16_t) ((r[5] + r[8]) >> 1);
			r[15] = y;
			if (r[11] < x && y < x && x + y >= 0) {
				r[7] = x, r[8] = y;
			} else {
				r[4] = x, r[5] = y;
			}
			if (left <= 0) {
				break;
			}
		}
		r[6] = (int16_t) (r[6] > 0 ? -1 : r[6] - 1);
		m->result = r[8];
		break;
	case 0x1D:
		high(&r[3], data);
		r[2] = (int16_t) (r[2] - r[0]), r[2] = (int16_t) (r[2] < 0 ? -r[2] : r[2]);
		r[3] = (int16_t) (r[3] - r[1]), r[3] = (int16_t) (r[3] < 0 ? -r[3] : r[3]);
		far(m);
		break;
	case 0x1E: far(m); break;
	default: break;
	}
}
