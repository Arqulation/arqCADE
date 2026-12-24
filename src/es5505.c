/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 * After MAME 0.289's devices/sound/es5506.cpp (BSD-3-Clause); see LICENSES/BSD-3-Clause-MAME.txt. */

#include "es5505.h"

#include <stdbool.h>
#include <string.h>

enum { FRACTION = 11, PLACES = 0x7FFFFFFF, ONE = 1 << FRACTION };
enum {  // a voice's control
	STOPS = 3, LOOPS = 8, TURNS = 0x10, ASKS = 0x20, BACK = 0x40, ASKED = 0x80, POLE3_LOW = 0x400, POLE4_LOW = 0x800, ONES = 0xF000
};
enum { NOBODY = 0x80, MODE_ONES = 0x7F8 };

static void sort(struct Es5505* chip, unsigned n) {
	uint32_t const bit = UINT32_C(1) << n;
	chip->running = chip->voice[n].control & STOPS ? chip->running & ~bit : chip->running | bit;
}

void es5505Power(struct Es5505* chip) {
	memset(chip, 0, sizeof(*chip));
	for (unsigned n = 0; n < 32; n++) {
		chip->voice[n].control = STOPS;
		chip->voice[n].left = chip->voice[n].right = 0x80;
	}
	chip->active = 31;
	chip->vector = NOBODY;
}

// --- Its registers ---

static uint32_t half(uint32_t was, uint16_t data, uint16_t mask, unsigned shift) {
	return (was & ~((uint32_t) mask << shift)) | (uint32_t) (data & mask) << shift;
}

static uint16_t common(struct Es5505* chip, unsigned n) {  // the three that every page has
	uint16_t const vector = chip->vector;
	switch (n) {
	case 13:
		return chip->active;
	case 14:
		chip->vector = NOBODY;  // (the next voice that asks comes with its next sample)
		return vector;
	case 15:
		return chip->page;
	}
	return 0;
}

uint16_t es5505Read(struct Es5505* chip, unsigned n, const uint16_t* const rom[32]) {
	unsigned const which = chip->page & 31;
	struct Es5505Voice* const v = &chip->voice[which];
	n &= 15;
	if (chip->page >= 0x40) {
		return n == 8 ? chip->mode | MODE_ONES : common(chip, n);
	}
	if (n == 0) {
		return v->control | ONES;
	}
	if (chip->page >= 0x20) {
		switch (n) {
		case 1:
			return (uint16_t) v->o4;
		case 2:
			return (uint16_t) v->o3;
		case 3:
			return (uint16_t) v->o3Last;
		case 4:
			return (uint16_t) v->o2;
		case 5:
			return (uint16_t) v->o2Last;
		case 6:
			if (v->control & STOPS) {  // (a stopped voice's filter still runs, and settles on the word it is at: programs read the ROM so)
				v->o1 = rom[which] ? (int16_t) rom[which][v->at >> FRACTION & 0xFFFFF] : 0;
			}
			return (uint16_t) v->o1;
		}
		return common(chip, n);
	}
	switch (n) {
	case 1:
		return (uint16_t) (v->step >> 1);
	case 2:
		return (uint16_t) (v->start >> 18);
	case 3:
		return (uint16_t) (v->start >> 2);
	case 4:
		return (uint16_t) (v->end >> 18);
	case 5:
		return (uint16_t) (v->end >> 2);
	case 6:
		return v->k2;
	case 7:
		return v->k1;
	case 8:
		return (uint16_t) (v->left << 8);
	case 9:
		return (uint16_t) (v->right << 8);
	case 10:
		return (uint16_t) (v->at >> 18);
	case 11:
		return (uint16_t) (v->at >> 2);
	}
	return common(chip, n);
}

void es5505Write(struct Es5505* chip, unsigned n, uint16_t data, uint16_t mask) {
	unsigned const which = chip->page & 31;
	struct Es5505Voice* const v = &chip->voice[which];
	n &= 15;
	if (n == 13 && mask & 0xFF) {
		chip->active = data & 31;
	} else if (n == 15 && mask & 0xFF) {
		chip->page = data & 0x7F;
	}
	if (n >= 12) {
		return;
	}
	if (chip->page >= 0x40) {
		if (n == 8) {
			chip->mode = (uint16_t) half(chip->mode, data, mask & 0xF807, 0);
		}
		return;
	}
	if (n == 0) {
		v->control = (uint16_t) half(v->control, data, mask & 0x0FFF, 0);
		sort(chip, which);
		return;
	}
	if (chip->page >= 0x20) {
		int32_t* const outputs[7] = { NULL, &v->o4, &v->o3, &v->o3Last, &v->o2, &v->o2Last, &v->o1 };
		if (n < 7) {
			*outputs[n] = (int16_t) half((uint32_t) *outputs[n], data, mask, 0);
		}
		return;
	}
	switch (n) {
	case 1:
		v->step = half(v->step, data, mask & 0xFFFE, 1);
		break;
	case 2:
		v->start = half(v->start, data, mask & 0x1FFF, 18);
		break;
	case 3:
		v->start = half(v->start, data, mask & 0xFFE0, 2);
		break;
	case 4:
		v->end = half(v->end, data, mask & 0x1FFF, 18);
		break;
	case 5:
		v->end = half(v->end, data, mask & 0xFFE0, 2);
		break;
	case 6:
		v->k2 = (uint16_t) half(v->k2, data, mask & 0xFFF0, 0);
		break;
	case 7:
		v->k1 = (uint16_t) half(v->k1, data, mask & 0xFFF0, 0);
		break;
	case 8:
		v->left = mask & 0xFF00 ? (uint8_t) (data >> 8) : v->left;
		break;
	case 9:
		v->right = mask & 0xFF00 ? (uint8_t) (data >> 8) : v->right;
		break;
	case 10:
		v->at = half(v->at, data, mask & 0x1FFF, 18);
		break;
	case 11:
		v->at = half(v->at, data, mask, 2);
		break;
	}
}

// --- Its voices ---

static inline int32_t low(int32_t in, uint16_t k, int32_t was) {
	return (k >> 4) * (in - was) / 4096 + was;
}

static inline int32_t high(int32_t in, uint16_t k, int32_t was, int32_t inWas) {
	return in - inWas + (k >> 4) * was / 8192 + was / 2;
}

static inline int32_t filtered(struct Es5505Voice* v, int32_t s) {
	uint16_t const control = v->control;
	s = v->o1 = low(s, v->k1, v->o1);
	int32_t const o2 = v->o2, o3 = v->o3;
	s = low(s, v->k1, o2);
	v->o2Last = o2, v->o2 = s;
	if (control & POLE3_LOW) {
		s = low(s, v->k1, o3);
	} else if (control & POLE4_LOW) {
		s = low(s, v->k2, o3);
	} else {
		s = high(s, v->k2, o3, o2);
	}
	v->o3Last = o3, v->o3 = s;
	return v->o4 = control & POLE4_LOW ? low(s, v->k2, v->o4) : high(s, v->k2, v->o4, o3);
}

static inline int32_t louder(int32_t s, uint8_t volume) {
	uint32_t const by = ((volume & 15u) | 16u) << 11 >> (16 - (volume >> 4));
	return (int32_t) ((int64_t) s * by >> 11);
}

// It has passed an end, by that much.
static void ended(struct Es5505* chip, unsigned n, uint32_t over) {
	struct Es5505Voice* const v = &chip->voice[n];
	bool const back = v->control & BACK;
	v->control |= v->control & ASKS ? ASKED : 0;
	if (!(v->control & LOOPS)) {
		v->control |= 1;
		sort(chip, n);
	} else if (v->control & TURNS) {
		v->at = (back ? v->start + over : v->end - over) & PLACES;
		v->control ^= BACK;
	} else {
		v->at = (back ? v->end - over : v->start + over) & PLACES;
	}
}

void es5505Sample(struct Es5505* chip, const uint16_t* const rom[32], int32_t out[8]) {
	int32_t sums[8] = { 0 };
	for (unsigned n = 0; n <= chip->active; n++) {
		struct Es5505Voice* const v = &chip->voice[n];
		if (chip->running >> n & 1) {
			uint32_t const at = v->at, part = at & (ONE - 1);
			int32_t s = 0;
			if (rom[n]) {
				int32_t const a = (int16_t) rom[n][at >> FRACTION], b = (int16_t) rom[n][((at >> FRACTION) + 1) & 0xFFFFF];
				s = (a * (int32_t) (ONE - part) + b * (int32_t) part) >> FRACTION;
			}
			s = filtered(v, s);
			int32_t* const to = &sums[v->control >> 7 & 6];
			to[0] += louder(s, v->left), to[1] += louder(s, v->right);
			if (v->control & BACK) {
				v->at = (at - v->step) & PLACES;
				if (v->at < v->start) {
					ended(chip, n, v->start - v->at);
				}
			} else {
				v->at = (at + v->step) & PLACES;
				if (v->at > v->end) {
					ended(chip, n, v->at - v->end);
				}
			}
		}
		if (v->control & ASKED && chip->vector & NOBODY) {
			chip->vector = (uint8_t) n;
			v->control &= (uint16_t) ~ASKED;
		}
	}
	for (unsigned i = 0; i < 8; i++) {
		out[i] = sums[i] > 0x7FFFF ? 0x7FFFF : sums[i] < -0x80000 ? -0x80000 : sums[i];
	}
}

void es5505Loaded(struct Es5505* chip) {
	chip->active &= 31, chip->page &= 0x7F;
	chip->vector = chip->vector & NOBODY ? NOBODY : chip->vector & 31;
	for (unsigned n = 0; n < 32; n++) {
		struct Es5505Voice* const v = &chip->voice[n];
		int32_t* const outputs[6] = { &v->o1, &v->o2, &v->o2Last, &v->o3, &v->o3Last, &v->o4 };
		for (unsigned i = 0; i < 6; i++) {
			*outputs[i] = *outputs[i] > 0x3FFFF ? 0x3FFFF : *outputs[i] < -0x40000 ? -0x40000 : *outputs[i];
		}
		v->at &= PLACES, v->start &= PLACES, v->end &= PLACES, v->step &= 0x1FFFF;
		v->control &= 0x0FFF;
		sort(chip, n);
	}
}
