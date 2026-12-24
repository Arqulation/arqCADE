/* Copyright (c) Victor Trucco, Steve Ellenoff, Phil Stroffolino, Tatsuyuki Satoh, Tomasz Slanina, Nicola Salmoria, Vas Crabb
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's taito/gladiatr.cpp (BSD-3-Clause). */

#include "pair.h"
#include "../board.h"

// The main program first reads its switches there. Then it gives an order at a time: 1 is for what the second said of its own test, 40 if it
// is well; 2 for the second's switches; and from 3 on each byte that one side writes is the next that the other reads. Bit 6 is for the
// parity, which the main side has even and the second odd: so it goes over the other way round.
enum { WELL = 0x40, NOTHING = 0x17, PARITY = 0x40 };

uint8_t taitoPairMainRead(const struct TaitoPair* p, unsigned a0, uint8_t first, uint8_t second) {
	if (a0) {
		return p->asked != 1 || p->told || arcMameLike;
	}
	switch (p->asked) {
	case 0: return first;
	case 1: return arcMameLike ? WELL : p->result;
	case 2: return second;
	default: return p->toMain;
	}
}

void taitoPairMainWrite(struct TaitoPair* p, unsigned a0, uint8_t data) {
	if (!a0) {
		p->toSecond = data ^ PARITY;
		return;
	}
	if (data == 3 && p->asked != 3) {
		p->toMain = NOTHING, p->toSecond = WELL;
	}
	p->asked = data & 3;
}

uint8_t taitoPairRead(const struct TaitoPair* p, unsigned a0, uint8_t second) {
	return a0 ? 1 : !p->told ? second : p->asked == 3 ? p->toSecond : 0;
}

void taitoPairWrite(struct TaitoPair* p, unsigned a0, uint8_t data) {
	if (a0) {
		p->told = data == 0xF0 ? 0 : p->told;
	} else if (!p->told) {
		p->result = data, p->told = 1;
	} else {
		p->toMain = data ^ PARITY;
	}
}

void taitoPairLoaded(struct TaitoPair* p) {
	p->asked &= 3;
}

// It is asked for one of the three groups, and has a credit to tell of in the highest bit.
uint8_t taitoHandsRead(struct TaitoHands* h, unsigned a0, uint8_t starts, uint8_t player1, uint8_t player2) {
	if (a0) {
		return 1;
	}
	if (h->alive) {
		h->alive = 0;
		return 0x66;
	}
	uint8_t const credit = h->credits ? 0x80 : 0;
	h->credits -= credit != 0;
	return (uint8_t) ((h->choice & 2 ? player1 & 0x3F : h->choice & 4 ? player2 & 0x3F : starts & 0x1F) | credit);
}

void taitoHandsWrite(struct TaitoHands* h, unsigned a0, uint8_t data) {
	if (!a0) {
		h->choice = data & 7;
	} else if (data == 0x80) {
		h->alive = 1;
	} else if ((data & 0xF8) == 0x80) {
		h->perCoin = data & 7;
	}
}

void taitoHandsCoin(struct TaitoHands* h, bool in) {
	h->credits = (uint8_t) (in && !h->coin ? h->credits + (h->perCoin ? h->perCoin : 1) : h->credits);
	h->coin = in;
}
