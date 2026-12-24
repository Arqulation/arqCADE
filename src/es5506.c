/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 * After MAME 0.289's devices/sound/es5506.cpp (BSD-3-Clause); see LICENSES/BSD-3-Clause-MAME.txt. */

#include "es5506.h"

#include <string.h>

enum { FRACTION = 11, ONE = 1 << FRACTION, WORDS = 0x200000, VOICES = 32, NOBODY = 0x80, LOUDEST = 0xFFFF, LIMIT = 1 << 19 };
enum {  // a voice's control
	STOPS = 3, STAYS = 4, LOOPS = 8, TURNS = 0x10, ASKS = 0x20, BACK = 0x40, ASKED = 0x80, POLE3_LOW = 0x100, POLE4_LOW = 0x200, SMALL = 0x2000
};
enum { VOICE_PAGE = 0x20, TEST_PAGE = 0x40 };

void es5506Power(struct Es5506* chip) {
	memset(chip, 0, sizeof(*chip));
	for (unsigned n = 0; n < VOICES; n++) {
		chip->voice[n].control = STOPS;
		chip->voice[n].left = chip->voice[n].right = 0x8000;
	}
	chip->active = VOICES - 1;
	chip->vector = NOBODY;
	chip->mode = 0x17;
}

// --- Its registers ---

static int32_t signedPole(uint32_t data) {
	return (int32_t) ((data & 0x3FFFF) ^ 0x20000) - 0x20000;
}

static void writeLow(struct Es5506* chip, struct Es5506Voice* v, unsigned n, uint32_t data) {
	int8_t const by = (int8_t) (data >> 8);
	switch (n) {
	case 0: v->control = (uint16_t) data; break;
	case 1: v->step = data & 0x1FFFF; break;
	case 2: v->left = data & 0xFFFF; break;
	case 3: v->leftBy = by; break;
	case 4: v->right = data & 0xFFFF; break;
	case 5: v->rightBy = by; break;
	case 6: v->moves = data & 0x1FF, v->moved = 0; break;
	case 7: v->k2 = data & 0xFFFF; break;
	case 8: v->k2By = by, v->slow = (uint8_t) ((v->slow & 1) | (data & 1) << 1); break;
	case 9: v->k1 = data & 0xFFFF; break;
	case 10: v->k1By = by, v->slow = (uint8_t) ((v->slow & 2) | (data & 1)); break;
	case 11: chip->active = data & 31; break;
	case 12: chip->mode = data & 31; break;
	default: break;
	}
}

static void writeHigh(struct Es5506* chip, struct Es5506Voice* v, unsigned n, uint32_t data) {
	switch (n) {
	case 0: v->control = (uint16_t) data; break;
	case 1: v->start = data & 0xFFFFF800; break;
	case 2: v->end = data & 0xFFFFFF80; break;
	case 3: v->at = data; break;
	case 4: v->o4 = signedPole(data); break;
	case 5: v->o3 = signedPole(data); break;
	case 6: v->o3Last = signedPole(data); break;
	case 7: v->o2 = signedPole(data); break;
	case 8: v->o2Last = signedPole(data); break;
	case 9: v->o1 = signedPole(data); break;
	case 10: chip->wordStart = data & 0x7F; break;
	case 11: chip->wordEnd = data & 0x7F; break;
	case 12: chip->sideEnd = data & 0x7F; break;
	default: break;
	}
}

void es5506Write(struct Es5506* chip, unsigned address, uint8_t data) {
	struct Es5506Voice* const v = &chip->voice[chip->page % VOICES];
	unsigned const shift = 24 - 8 * (address & 3), n = address >> 2 & 15;
	uint32_t const all = (chip->written & ~(UINT32_C(0xFF) << shift)) | (uint32_t) data << shift;
	chip->written = all;
	if (shift) {
		return;
	}
	chip->written = 0;
	if (n == 15) {
		chip->page = all & 0x7F;
	} else if (chip->page < VOICE_PAGE) {
		writeLow(chip, v, n, all);
	} else if (chip->page < TEST_PAGE) {
		writeHigh(chip, v, n, all);
	}
}

static uint32_t common(struct Es5506* chip, unsigned n, uint16_t level) {  // the three that every page has
	uint32_t const vector = chip->vector;
	switch (n) {
	case 13:
		return level & 0x3FF;
	case 14:
		if (chip->page < TEST_PAGE) {
			chip->vector = NOBODY;               // (the next voice that asks comes with its next sample)
		}
		return vector;
	case 15:
		return chip->page;
	default:
		return 0;
	}
}

static uint32_t readLow(const struct Es5506* chip, const struct Es5506Voice* v, unsigned n) {
	switch (n) {
	case 0: return v->control;
	case 1: return v->step;
	case 2: return (uint32_t) v->left;
	case 3: return (uint32_t) (uint8_t) v->leftBy << 8;
	case 4: return (uint32_t) v->right;
	case 5: return (uint32_t) (uint8_t) v->rightBy << 8;
	case 6: return v->moves;
	case 7: return (uint32_t) v->k2;
	case 8: return (uint32_t) (uint8_t) v->k2By << 8 | v->slow >> 1;
	case 9: return (uint32_t) v->k1;
	case 10: return (uint32_t) (uint8_t) v->k1By << 8 | (v->slow & 1);
	case 11: return chip->active;
	default: return chip->mode;
	}
}

static uint32_t readHigh(const struct Es5506* chip, const struct Es5506Voice* v, unsigned n) {
	switch (n) {
	case 0: return v->control;
	case 1: return v->start;
	case 2: return v->end;
	case 3: return v->at;
	case 4: return (uint32_t) v->o4 & 0x3FFFF;
	case 5: return (uint32_t) v->o3 & 0x3FFFF;
	case 6: return (uint32_t) v->o3Last & 0x3FFFF;
	case 7: return (uint32_t) v->o2 & 0x3FFFF;
	case 8: return (uint32_t) v->o2Last & 0x3FFFF;
	case 9: return (uint32_t) v->o1 & 0x3FFFF;
	case 10: return chip->wordStart;
	case 11: return chip->wordEnd;
	default: return chip->sideEnd;
	}
}

uint8_t es5506Read(struct Es5506* chip, unsigned address, uint16_t level) {
	const struct Es5506Voice* const v = &chip->voice[chip->page % VOICES];
	unsigned const n = address >> 2 & 15;
	if (!(address & 3)) {                    // all of it is taken with the first byte
		if (n >= 13 || chip->page >= TEST_PAGE) {
			chip->answer = common(chip, n, level);
		} else {
			chip->answer = chip->page < VOICE_PAGE ? readLow(chip, v, n) : readHigh(chip, v, n);
		}
	}
	return (uint8_t) (chip->answer >> (24 - 8 * (address & 3)));
}

// --- Its voices ---

static inline int32_t times(int32_t a, int32_t k) {
	return (int32_t) ((uint32_t) a * (uint32_t) (k >> 4));
}

static inline int32_t low(int32_t in, int32_t k, int32_t was) {
	return times(in - was, k) / 4096 + was;
}

static inline int32_t high(int32_t in, int32_t k, int32_t was, int32_t inWas) {
	return in - inWas + times(was, k) / 8192 + was / 2;
}

static inline int32_t filtered(struct Es5506Voice* v, int32_t s) {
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

static inline int32_t louder(int32_t s, int32_t volume) {
	uint32_t const by = ((volume >> 4 & 0xFFu) | 0x100u) << 7 >> (16 - (volume >> 12));
	return (int32_t) ((int64_t) s * by >> 11);
}

static inline int32_t moved(int32_t from, int32_t by) {
	int32_t const to = from + by;
	return to < 0 ? 0 : to > LOUDEST ? LOUDEST : to;
}

static void move(struct Es5506Voice* v) {
	bool const eighth = !(v->moved & 7);
	v->moves--, v->moved++;
	v->left = moved(v->left, v->leftBy);
	v->right = moved(v->right, v->rightBy);
	if (eighth || !(v->slow & 1)) {
		v->k1 = moved(v->k1, v->k1By);
	}
	if (eighth || !(v->slow & 2)) {
		v->k2 = moved(v->k2, v->k2By);
	}
}

// It has passed an end, by that much
static void ended(struct Es5506Voice* v, uint32_t over) {
	bool const back = v->control & BACK;
	v->control |= v->control & ASKS ? ASKED : 0;
	switch (v->control & (LOOPS | TURNS)) {
	case 0:
		v->control |= 1;
		break;
	case LOOPS | TURNS:
		v->at = back ? v->start + over : v->end - over;
		v->control ^= BACK;
		break;
	default:
		v->at = back ? v->end - over : v->start + over;
		if (v->control & TURNS) {             // once round, and then on past the ends
			v->control = (uint16_t) ((v->control & ~TURNS) | STAYS);
		}
		break;
	}
}

static int32_t smallSample(uint16_t word) {    // sign, three bits of exponent and four of mantissa, in the upper byte
	unsigned const raw = (word & 0xFF00u) | 0x80u, exponent = raw >> 13;
	uint32_t const mantissa = raw << 3 & 0xFFFF;
	return exponent ? (int16_t) (mantissa >> 1 | (~mantissa & 0x8000)) >> (7 - exponent) : (int16_t) mantissa >> 7;
}

static inline uint16_t wordAt(const struct Es5506Rom* rom, uint32_t n) {
	return n < rom->count ? rom->words[n] : 0;
}

void es5506Sample(struct Es5506* chip, const struct Es5506Rom rom[ES5506_ROMS], int32_t out[2 * ES5506_PAIRS]) {
	int32_t sums[16] = { 0 };
	for (unsigned n = 0; n <= chip->active; n++) {
		struct Es5506Voice* const v = &chip->voice[n];
		if (v->start == v->end) {
			v->control |= 1;
		}
		if (!(v->control & STOPS)) {
			const struct Es5506Rom* const from = &rom[v->control >> 14];
			uint32_t const at = v->at, part = at & (ONE - 1);
			uint16_t const one = wordAt(from, at >> FRACTION), two = wordAt(from, ((at >> FRACTION) + 1) % WORDS);
			int32_t const a = v->control & SMALL ? smallSample(one) : (int16_t) one, b = v->control & SMALL ? smallSample(two) : (int16_t) two;
			int32_t const s = filtered(v, (a * (int32_t) (ONE - part) + b * (int32_t) part) >> FRACTION);
			if (v->moves) {
				move(v);
			}
			int32_t* const to = &sums[v->control >> 9 & 14];
			to[0] += louder(s, v->left), to[1] += louder(s, v->right);
			if (v->control & BACK) {
				v->at = at - v->step;
				if (v->at < v->start && !(v->control & STAYS)) {
					ended(v, v->start - v->at);
				}
			} else {
				v->at = at + v->step;
				if (v->at > v->end && !(v->control & STAYS)) {
					ended(v, v->at - v->end);
				}
			}
		} else if (v->moves) {
			move(v);
		}
		if (v->control & ASKED && chip->vector & NOBODY) {
			chip->vector = (uint8_t) n;
			v->control &= (uint16_t) ~ASKED;
		}
	}
	for (unsigned i = 0; i < 2 * ES5506_PAIRS; i++) {
		out[i] = sums[i] >= LIMIT ? LIMIT - 1 : sums[i] < -LIMIT ? -LIMIT : sums[i];
	}
}

static int32_t kept(int32_t value, int32_t least, int32_t most) {
	return value < least ? least : value > most ? most : value;
}

void es5506Loaded(struct Es5506* chip) {
	chip->active %= VOICES, chip->page &= 0x7F;
	chip->vector = chip->vector & NOBODY ? NOBODY : chip->vector % VOICES;
	for (unsigned n = 0; n < VOICES; n++) {
		struct Es5506Voice* const v = &chip->voice[n];
		int32_t *const poles[6] = { &v->o1, &v->o2, &v->o2Last, &v->o3, &v->o3Last, &v->o4 }, *const levels[4] = { &v->left, &v->right, &v->k1, &v->k2 };
		for (unsigned i = 0; i < 6; i++) {
			*poles[i] = kept(*poles[i], -(1 << 20), 1 << 20);
		}
		for (unsigned i = 0; i < 4; i++) {
			*levels[i] = kept(*levels[i], 0, LOUDEST);
		}
		v->step &= 0x1FFFF, v->moves &= 0x1FF, v->slow &= 3;
	}
}
