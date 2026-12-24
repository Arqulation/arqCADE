/* Copyright (c) Andreas Naive, David Haywood, MetalliC
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's igs/igs036crypt.cpp and machine/atmel_arm_aic.cpp (BSD-3-Clause). */

#include "igs036.h"

#include <string.h>

// --- The interrupt controller ---

enum { AT_MODES = 0x000, AT_VECTORS = 0x080, AT_VECTOR = 0x100, AT_FAST_VECTOR = 0x104, AT_STATUS = 0x108, AT_PENDING = 0x10C, AT_ENABLED = 0x110, AT_CORE = 0x114,
	AT_ENABLE = 0x120, AT_DISABLE = 0x124, AT_CLEAR = 0x128, AT_SET = 0x12C, AT_END = 0x130, AT_SPURIOUS = 0x134, AT_DEBUG = 0x138, AT_FAST_ON = 0x140, AT_FAST_OFF = 0x144,
	AT_FAST = 0x148, MODE_LEVEL = 7, MODE_EDGE = 0x20, MODE_POSITIVE = 0x40, ASKS = 2 };

static int levelNow(const struct Igs036Irq* q) {
	return q->depth ? q->level[q->depth - 1] : -1;
}

static uint32_t waiting(const struct Igs036Irq* q) {
	return q->enabled & q->pending & ~q->fast;
}

static void check(struct Igs036Irq* q) {
	q->core = 0;
	for (uint32_t left = waiting(q); left; left &= left - 1) {
		if ((int) (q->mode[__builtin_ctz(left)] & MODE_LEVEL) > levelNow(q)) {
			q->core = ASKS;
		}
	}
	q->core |= (q->enabled & q->pending & q->fast) != 0;
}

// The source with the highest level that isn't below the one being handled, of two alike the one with the lower number
static uint32_t vectorTake(struct Igs036Irq* q) {
	int best = -1, level = levelNow(q);
	for (int n = IGS036_SOURCES - 1; n > 0; n--) {
		if (waiting(q) >> n & 1 && (int) (q->mode[n] & MODE_LEVEL) >= level) {
			best = n, level = (int) (q->mode[n] & MODE_LEVEL);
		}
	}
	q->core &= ~(uint32_t) ASKS;
	if (best < 0) {
		return q->spurious;
	}
	q->status = (uint32_t) best;
	if (q->depth < IGS036_LEVELS) {
		q->level[q->depth++] = (uint8_t) level;
	}
	if (q->mode[best] & MODE_EDGE) {
		q->pending &= ~(1u << best);
	}
	return q->vector[best];
}

void igs036IrqPower(struct Igs036Irq* q) {
	memset(q, 0, sizeof(*q));
	q->fast = 1;
}

void igs036IrqSet(struct Igs036Irq* q, unsigned source, bool on) {
	if (on) {
		q->pending |= 1u << source;
	} else if (q->mode[source] & MODE_POSITIVE) {
		q->pending &= ~(1u << source);
	}
	check(q);
}

uint32_t igs036IrqRead(struct Igs036Irq* q, uint32_t at) {
	if (at < AT_VECTORS) {
		return q->mode[at / 4];
	}
	if (at < AT_VECTOR) {
		return q->vector[(at - AT_VECTORS) / 4];
	}
	switch (at) {
	case AT_VECTOR: return vectorTake(q);
	case AT_FAST_VECTOR: return q->enabled & q->pending & q->fast ? q->vector[0] : q->spurious;
	case AT_STATUS: return q->status;
	case AT_PENDING: return q->pending;
	case AT_ENABLED: return q->enabled;
	case AT_CORE: return q->core;
	case AT_FAST: return q->fast;
	default: return 0;
	}
}

void igs036IrqWrite(struct Igs036Irq* q, uint32_t at, uint32_t data, uint32_t mask) {
	uint32_t* const reg = at < AT_VECTORS ? &q->mode[at / 4] : at < AT_VECTOR ? &q->vector[(at - AT_VECTORS) / 4] : at == AT_SPURIOUS ? &q->spurious : at == AT_DEBUG ? &q->off : NULL;
	data &= mask;
	if (reg) {
		*reg = (*reg & ~mask) | data;
		if (at == AT_DEBUG) {
			check(q);
		}
		return;
	}
	switch (at) {
	case AT_ENABLE: q->enabled |= data; break;
	case AT_DISABLE: q->enabled &= ~data; break;
	case AT_CLEAR: q->pending &= ~data; break;
	case AT_SET: q->pending |= data; break;
	case AT_FAST_ON: q->fast |= data; break;
	case AT_FAST_OFF: q->fast &= ~data | 1; break;
	case AT_END:
		q->status = 0;
		q->depth -= q->depth > 0;
		break;
	default: return;
	}
	check(q);
}

void igs036IrqLoaded(struct Igs036Irq* q) {
	q->depth = q->depth > IGS036_LEVELS ? IGS036_LEVELS : q->depth;
}

// --- The cipher ---

// Words of 16 bits, each with 24 bits of address: "low" are the lowest 8, "high" the others. A word is turned round by a number of bits that depends on its
// address, its bits change places, and then each is xored: with a bit of the key that the low address picks, or with a fixed one, as two address bits decide.
//
// The high bits are in four groups. Of each group the highest bit that is set picks a small function of the low bits, which says whether the word is
// turned by this group's number of places; another function gives the direction. The first group, when it turns, reverses the other three's decision.

enum { GROUPS = 4, GROUP_BITS = 4, HIGH_BITS = 16, LOWS = 256, FIXED = 0x1A3A };
enum Function { F_0, F_1, F_3, F_4, F_7, F_NOT3, F_NOT4, F_NOT7, F_XOR37, F_SAME37, F_XOR47, F_SAME47, F_NOR34, F_3OR_NOT4 };

static unsigned functionOf(enum Function f, unsigned low) {
	unsigned const b3 = low >> 3 & 1, b4 = low >> 4 & 1, b7 = low >> 7 & 1;
	switch (f) {
	case F_0: return 0;
	case F_1: return 1;
	case F_3: return b3;
	case F_4: return b4;
	case F_7: return b7;
	case F_NOT3: return !b3;
	case F_NOT4: return !b4;
	case F_NOT7: return !b7;
	case F_XOR37: return b3 ^ b7;
	case F_SAME37: return b3 ^ b7 ^ 1;
	case F_XOR47: return b4 ^ b7;
	case F_SAME47: return b4 ^ b7 ^ 1;
	case F_NOR34: return !(b3 | b4);
	default: return b3 | !b4;
	}
}

static const uint8_t groupBits[GROUPS][GROUP_BITS] = { { 15, 11, 7, 5 }, { 14, 9, 3, 2 }, { 13, 10, 6, 1 }, { 12, 8, 4, 0 } };  // from the highest down
static const uint8_t groupTurn[GROUPS] = { 9, 1, 2, 4 };
static const uint8_t turns[HIGH_BITS][4] = {  // whether, by the low address's two lowest bits (bit 15's isn't known)
	{ F_3, F_NOT3, F_3, F_NOT3 }, { F_3, F_NOT3, F_3, F_NOT3 }, { F_4, F_4, F_4, F_4 }, { F_4, F_NOT4, F_4, F_NOT4 },
	{ F_3, F_3, F_3, F_3 }, { F_NOR34, F_7, F_7, F_0 }, { F_0, F_1, F_0, F_1 }, { F_3OR_NOT4, F_XOR37, F_SAME37, F_NOT3 },
	{ F_3, F_3, F_NOT3, F_NOT3 }, { F_4, F_4, F_NOT4, F_NOT4 }, { F_0, F_0, F_0, F_0 }, { F_NOR34, F_7, F_NOT7, F_1 },
	{ F_3, F_NOT3, F_3, F_NOT3 }, { F_0, F_1, F_1, F_0 }, { F_4, F_NOT4, F_4, F_NOT4 }, { F_0, F_0, F_0, F_0 },
};
static const uint8_t directions[GROUPS][8] = {  // to which side, by its three lowest
	{ F_3, F_NOT7, F_7, F_0, F_1, F_NOT7, F_7, F_0 }, { F_4, F_XOR47, F_SAME47, F_NOT4, F_4, F_XOR47, F_SAME47, F_NOT4 },
	{ F_0, F_NOT7, F_NOT7, F_0, F_0, F_NOT7, F_NOT7, F_0 }, { F_3, F_XOR37, F_SAME37, F_NOT3, F_3, F_XOR37, F_SAME37, F_NOT3 },
};
// When a bit is xored with the key: the address bits that decide it, and what they have to be
static const uint32_t keyed[16][2] = {
	{ 0x000101, 0x000001 }, { 0x000802, 0x000800 }, { 0x000204, 0x000004 }, { 0x000408, 0x000408 }, { 0x010010, 0x000010 }, { 0x020020, 0x000020 },
	{ 0x040040, 0x000040 }, { 0x080080, 0x080080 }, { 0x100100, 0x000100 }, { 0x200200, 0x200000 }, { 0x400400, 0x400000 }, { 0x800801, 0x000001 },
	{ 0x001004, 0x001000 }, { 0x002010, 0x002000 }, { 0x004040, 0x000040 }, { 0x008100, 0x008100 },
};

// Which of the 16 have what they need among some of the address bits
static uint32_t keyedBy(uint32_t word, uint32_t bits) {
	uint32_t met = 0;
	for (unsigned n = 0; n < 16; n++) {
		met |= (uint32_t) ((word & keyed[n][0] & bits) == (keyed[n][1] & bits)) << n;
	}
	return met;
}

static uint16_t bitsMoved(uint16_t word) {
	static const uint8_t from[16] = { 10, 9, 8, 7, 0, 15, 6, 5, 14, 13, 4, 3, 12, 11, 2, 1 };  // for the highest bit first
	uint16_t moved = 0;
	for (unsigned i = 0; i < 16; i++) {
		moved = (uint16_t) (moved << 1 | (word >> from[i] & 1));
	}
	return moved;
}

void igs036Decipher(const uint8_t* from, uint8_t* to, uint32_t size, uint32_t at, const uint8_t key[IGS036_KEYS]) {
	static uint8_t whether[HIGH_BITS + 1][LOWS], always[LOWS];  // (the last: no bit of the group is set)
	static int8_t side[GROUPS][LOWS];
	static uint16_t movedLow[LOWS], movedHigh[LOWS], lowMet[LOWS];
	for (unsigned low = 0; low < LOWS; low++) {
		unsigned const b0 = low & 1, b1 = low >> 1 & 1, b3 = low >> 3 & 1, b4 = low >> 4 & 1, b7 = low >> 7 & 1, seen = low ^ (low >> 2 & 1) * 0x1B;
		int const sign = (int) b0 * 2 - 1;
		int turn = ((int) (4 * b0) + (int) b4 * sign + 4 * (int) b3 * sign) * ((b7 | (b0 ^ b1 ^ 1)) ? 1 : -1) + 2 * (int) ((b0 ^ b1) & (b7 ^ 1));
		always[low] = (uint8_t) (turn & 15);
		for (unsigned bit = 0; bit < HIGH_BITS; bit++) {
			whether[bit][low] = (uint8_t) functionOf(turns[bit][seen & 3], seen);
		}
		for (unsigned g = 0; g < GROUPS; g++) {
			side[g][low] = (int8_t) ((functionOf(directions[g][low & 7], low) ? 1 : -1) * groupTurn[g]);
		}
		movedLow[low] = bitsMoved((uint16_t) low), movedHigh[low] = bitsMoved((uint16_t) (low << 8));
		lowMet[low] = (uint16_t) keyedBy(low, LOWS - 1);
	}
	for (uint32_t i = 0, word = at / 2; i + 1 < size;) {
		uint32_t const high = word >> 8, highMet = keyedBy(word, ~(LOWS - 1u));
		const uint8_t* which[GROUPS];
		for (unsigned g = 0; g < GROUPS; g++) {
			unsigned bit = HIGH_BITS;
			for (unsigned n = GROUP_BITS; n--;) {
				bit = high >> groupBits[g][n] & 1 ? groupBits[g][n] : bit;
			}
			which[g] = whether[bit];
		}
		do {
			unsigned const low = word & 0xFF, first = which[0][low];
			int const turn = always[low] + (first ? side[0][low] : 0) + (which[1][low] ^ first ? side[1][low] : 0) + (which[2][low] ^ first ? side[2][low] : 0)
				+ (which[3][low] ^ first ? side[3][low] : 0);
			uint32_t const cipher = from[i] | (uint32_t) from[i + 1] << 8, turned = (cipher * 0x10001u) >> (16 - (turn & 15)) & 0xFFFF;
			uint32_t const with = highMet & lowMet[low], plain = (uint32_t) (movedLow[turned & 0xFF] | movedHigh[turned >> 8]) ^ (with & key[low] * 0x101u) ^ (~with & FIXED);
			to[i] = (uint8_t) plain, to[i + 1] = (uint8_t) (plain >> 8);
			i += 2, word++;
		} while (word & 0xFF && i + 1 < size);
	}
}
