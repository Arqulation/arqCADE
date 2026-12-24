/* Copyright (c) David Haywood, Xing Xing, Andreas Naive, Miodrag Milanovic
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's igs/pgm2.cpp and pgm2_memcard.cpp (BSD-3-Clause). */

#include "pgm2card.h"

#include <string.h>

enum { REG_ORDER = 0, REG_MORE = 1, REG_ASK = 2, REG_STATUS = 3, REG_VALUE = 4, REG_TAKEN = 5,
	ACCEPTED = 0xF7, DONE = 0xF2, NO_CARD = 0xF4, READ_ONLY_BYTES = 0x20, ATTEMPTS = 7,
	ANSWERS_AFTER = 1000, DONE_AFTER = 10000 };  // parts of a second: guesses, as MAME's
enum Order { ORDER_TEST = 0xE0, ORDER_FILL = 0xE1, ORDER_RESULT = 0xF6, CARD_INSERT = 0xC0, CARD_READY = 0xC1, CARD_READ = 0xC2, CARD_WRITE = 0xC3, CARD_CODE_READ = 0xC4,
	CARD_CODE_WRITE = 0xC5, CARD_PROTECT = 0xC6, CARD_PROTECTION = 0xC7, CARD_WRITE_BYTE = 0xC8, CARD_CODE_GIVE = 0xC9 };

static void byteWrite(struct Pgm2Card* c, uint8_t at, uint8_t data) {
	if (at >= READ_ONLY_BYTES || c->writable[at >> 3] >> (at & 7) & 1) {
		c->data[at] = data;
	}
}

static void codeGive(struct Pgm2Reader* r, struct Pgm2Card* c, uint8_t slot, const uint8_t code[3]) {
	if (!(c->attempts & ATTEMPTS)) {
		return;
	}
	if (!memcmp(c->code, code, 3)) {
		r->open |= slot;
		c->attempts = ATTEMPTS;
	} else {
		r->open &= (uint8_t) ~slot;
		c->attempts >>= 1;
	}
}

static uint8_t order(struct Pgm2Reader* r, struct Pgm2Card* cards) {
	uint32_t const all = r->reg[REG_ORDER];
	uint8_t const which = (uint8_t) all, first = (uint8_t) (all >> 8), second = (uint8_t) (all >> 16), third = (uint8_t) (all >> 24);
	struct Pgm2Card* const c = &cards[first & 3];
	uint8_t const slot = (uint8_t) (1 << (first & 3));
	uint8_t* const mine = r->shared[~r->bank & 1];
	bool const in = r->in & slot, open = r->open & slot;
	r->order = which;
	switch (which) {
	case ORDER_RESULT:
		r->reg[REG_STATUS] = r->result[0], r->reg[REG_VALUE] = r->result[1];
		r->order = 0;
		return ACCEPTED;
	case ORDER_TEST:
		r->result[0] = all, r->result[1] = r->reg[REG_MORE];
		return ACCEPTED;
	case ORDER_FILL:  // (where it is told how much of the RAM isn't known)
		if (second == 2) {
			memset(mine, third, PGM2_SHARED);
		}
		r->result[0] = which, r->result[1] = 0;
		return ACCEPTED;
	default:
		break;
	}
	if (which < CARD_INSERT || which > CARD_CODE_GIVE) {
		return NO_CARD;
	}
	r->result[0] = which;
	switch (which) {
	case CARD_READ:
		for (unsigned i = 0; in && i < third; i++) {
			r->shared[(i / PGM2_SHARED + ~r->bank) & 1][i % PGM2_SHARED] = c->data[(second + i) & 0xFF];
		}
		return in || !third ? ACCEPTED : NO_CARD;
	case CARD_WRITE:
		for (unsigned i = 0; open && in && i < third; i++) {
			byteWrite(c, (uint8_t) (second + i), r->shared[(i / PGM2_SHARED + ~r->bank) & 1][i % PGM2_SHARED]);
		}
		return in || !third ? ACCEPTED : NO_CARD;
	case CARD_CODE_READ:
		r->result[1] = !in ? r->result[1] : open ? c->code[0] | (uint32_t) c->code[1] << 8 | (uint32_t) c->code[2] << 16 : 0xFFFFFF;
		break;
	case CARD_CODE_WRITE:
		if (in && open) {
			*(second & 3 ? &c->code[(second & 3) - 1] : &c->attempts) = third;
		}
		break;
	case CARD_PROTECT:
		if (in && open) {
			c->writable[second & 3] &= third;
		}
		break;
	case CARD_PROTECTION:
		r->result[1] = !in ? r->result[1] : c->writable[0] | (uint32_t) c->writable[1] << 8 | (uint32_t) c->writable[2] << 16 | (uint32_t) c->writable[3] << 24;
		break;
	case CARD_WRITE_BYTE:
		if (in && open) {
			byteWrite(c, second, third);
		}
		break;
	case CARD_CODE_GIVE:
		if (in) {
			codeGive(r, c, slot, (const uint8_t[3]) { second, third, (uint8_t) r->reg[REG_MORE] });
		}
		break;
	default:  // (whether there is a card, and whether it is ready)
		break;
	}
	return in ? ACCEPTED : NO_CARD;
}

bool pgm2ReaderWrite(struct Pgm2Reader* r, struct Pgm2Card* cards, unsigned reg, uint32_t data, uint32_t mask, int64_t now, uint32_t hertz) {
	r->reg[reg] = (r->reg[reg] & ~mask) | (data & mask);
	if (!r->reg[reg] || (reg != REG_ASK && reg != REG_TAKEN)) {
		return false;
	}
	if (reg == REG_ASK) {
		uint8_t const status = order(r, cards);
		r->reg[REG_STATUS] = (r->reg[REG_STATUS] & 0xFF00FFFF) | (uint32_t) status << 16;
		r->due = now + hertz / ANSWERS_AFTER;
		return false;
	}
	if (r->order) {
		r->reg[REG_STATUS] = (r->reg[REG_STATUS] & 0xFF00FFFF) | (uint32_t) DONE << 16;
		r->due = now + hertz / DONE_AFTER;
		r->order = 0;
	}
	return true;
}
