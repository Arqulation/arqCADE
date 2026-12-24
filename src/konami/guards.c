/* Copyright (c) R. Belmont, Acho A. Tang, Phil Stroffolino, Olivier Galibert
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/konamigx_m.cpp (BSD-3-Clause). */

#include "guards.h"
#include "k16.h"

#include <math.h>
#include <stdlib.h>

enum { ADDRESSES = 0xFFFFFF, WHOLE = 0x1000000 };

static uint8_t byteAt(uint32_t address) {
	return (uint8_t) (k16Read(address & ADDRESSES & ~1u) >> (address & 1 ? 0 : 8));
}

static void bytePut(uint32_t address, uint8_t data) {
	uint32_t const word = address & ADDRESSES & ~1u;
	k16Write(word, k16Mixed(k16Read(word), (uint16_t) (data * 0x101), address & 1 ? 0x00FF : 0xFF00));
}

static int numberAt(uint32_t address) {
	return (int16_t) k16Read(address & ADDRESSES & ~1u);
}

// --- The 053990 ---

static uint32_t shortAddress(const uint16_t* w) {  // (its upper half has something else in the upper byte)
	return (w[1] & 0xFFu) << 16 | w[0];
}

static void blockCopy(const uint16_t* w, bool words) {
	uint32_t from = shortAddress(&w[0]), to = shortAddress(&w[2]);
	unsigned const size = words ? 2 : 1, count = (w[8] >> 8) * ((w[8] & 0xFF) == 2 ? 2u : 1u);
	for (unsigned i = 0; i < count; i++, from += size + (w[10] & 0xFF), to += size + (w[11] & 0xFF)) {
		if (words) {
			k16Write(to & ADDRESSES & ~1u, k16Read(from & ADDRESSES & ~1u));
		} else {
			bytePut(to, byteAt(from));
		}
	}
}

// One word of each of 256 entries gets another table's added to it.
static void tableAdd(const uint16_t* w) {
	enum { ENTRIES = 256 };
	unsigned const word = 2 * (w[8] & 0xFFu);
	uint32_t from = shortAddress(&w[0]) + word, to = shortAddress(&w[2]) + word, add = shortAddress(&w[4]);
	for (unsigned i = 0; i < ENTRIES; i++, from += w[1] >> 8, to += w[3] >> 8, add += w[5] >> 8) {
		k16Write(to & ADDRESSES & ~1u, (uint16_t) (numberAt(from) + numberAt(add)));
	}
}

void k053990Write(uint16_t w[GUARD_WORDS], unsigned n, uint16_t data, uint16_t mask) {
	enum { START = 12, HOW = 13, HOW_TOO = 15 };
	w[n] = k16Mixed(w[n], data, mask);
	if (n == START && (mask & 0xFF00)) {
		switch ((w[HOW] & 0xFF) << 8 | (w[HOW_TOO] & 0xFF)) {
		case 0xFFFF: blockCopy(w, true); break;
		case 0xFF00: blockCopy(w, false); break;
		case 0x00FF: tableAdd(w); break;
		default: break;
		}
	}
}

// --- The 055550 ---

static uint32_t longAt(const uint16_t* w) {
	return (uint32_t) w[0] << 16 | w[1];
}

static void blockFill(const uint16_t* w) {
	uint32_t const to = longAt(&w[7]);
	uint64_t const size = (uint64_t) longAt(&w[10]) * ((w[0] & 0xFF) + 1);
	for (uint32_t i = 0; i < size && i < WHOLE; i += 2) {
		k16Write((to + i) & ADDRESSES & ~1u, w[13]);
	}
}

// Four bytes of every eight. (viostorm brings a table of colors to its place so.)
static void halfCopy(const uint16_t* w) {
	uint32_t const to = longAt(&w[7]), from = longAt(&w[2]), count = longAt(&w[10]) >> 2;
	for (uint32_t i = 0; i < count && i < WHOLE / 4; i++) {
		for (unsigned half = 0; half < 4; half += 2) {
			k16Write((to + 4 * i + half) & ADDRESSES & ~1u, k16Read((from + 8 * i + half) & ADDRESSES & ~1u));
		}
	}
}

static bool apart(uint32_t one, uint32_t other) {  // on one axis: each has a place, a middle and a reach
	return abs(numberAt(one) + numberAt(one + 2) - numberAt(other) - numberAt(other + 2)) >= numberAt(one + 4) + numberAt(other + 4);
}

// Which of the things in a table touch each other: each has a byte for every one behind it.
static void touchFind(const uint16_t* w) {
	enum { AXES = 3, AXIS = 6, TOUCHED = 0x80, LONGEST = 0x10000 };
	uint32_t const count = w[0] & 0xFF, table = longAt(&w[2]), size = longAt(&w[5]), marks = w[1] >> 7;
	if (size > LONGEST) {
		return;
	}
	for (uint32_t i = 0; i < count; i++) {
		uint32_t const one = table + i * size;
		for (uint32_t at = marks; at < size; at++) {
			bytePut(one + at, 0);
		}
		for (uint32_t k = i + 1; k <= count; k++) {
			bool near = true;
			for (uint32_t axis = 0; axis < AXES && near; axis++) {
				near = !apart(one + axis * AXIS, table + k * size + axis * AXIS);
			}
			if (near) {
				bytePut(one + marks + k - i - 1, TOUCHED);
			}
		}
	}
}

// Where to go, as a 256th of a turn, to get nearer by so much
static uint16_t direction(int dx, int dy) {
	enum { HALF = 128, QUARTER = 64 };
	if (!dx) {
		return dy > 0 ? 0 : dy < 0 ? HALF : (uint8_t) k16Now();  // (nobody knows what it says of a way of no length)
	}
	static const double pi = 3.14159265358979323846;
	int const angle = (int) (atan((double) dy / dx) * HALF / pi) + (dx < 0 ? HALF : 0);
	return (uint16_t) ((angle - QUARTER) & 0xFF);
}

// (viostorm asks for 87 as well, once a frame. It isn't known what for.)
void k055550Write(uint16_t w[GUARD_WORDS], unsigned n, uint16_t data, uint16_t mask) {
	enum { DIRECTION = 16 };
	w[n] = k16Mixed(w[n], data, mask);
	if (n == 0 && (mask & 0xFF00)) {
		switch (data >> 8) {
		case 0x97: case 0x9F: blockFill(w); break;
		case 0x98: halfCopy(w); break;
		case 0xA0: touchFind(w); break;
		case 0xC0: w[DIRECTION] = direction((int16_t) w[12], (int16_t) w[13]); break;
		default: break;
		}
	}
}
