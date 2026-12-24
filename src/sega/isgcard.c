/* Copyright (c) David Haywood
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/segas16b_isgsm.cpp (BSD-3-Clause). */

// A board of 2006 that is a System 16B and has no program ROMs, only a start-up program: that copies a game from a card into the memories which
// stand where the ROMs were, through a port that can turn, combine and repeat the bytes

#include "isgcard.h"

#include <stdlib.h>
#include <string.h>

enum { AHEAD = 0x08, RUNS = 0x04, AFTER = 0x10, FULL = 8 };  // the mode's bits; the kind's: bytes are turned as they land; no more run bits

static struct {
	const struct IsgCardTo* to;
	const uint8_t* card;
	uint32_t size;                                     // a power of two
	uint8_t xored;
	bool asks;                                         // this card's chip answers with the bits elsewhere
} hw;

// order: which bit becomes the highest, and so on
static uint32_t bitsMoved(uint32_t value, const uint8_t* order, unsigned count) {
	uint32_t out = 0;
	for (unsigned i = 0; i < count; i++) {
		out = out << 1 | (value >> order[i] & 1);
	}
	return out;
}

// words: how many of them are scrambled; turned: the address lines that are the other way round
static bool unscramble(uint16_t* rom, uint32_t words, uint32_t turned, const uint8_t* order) {
	uint16_t* const copy = malloc(2 * (size_t) words);
	if (!copy) {
		return false;
	}
	for (uint32_t at = 0; at < words; at++) {
		copy[at ^ turned] = (uint16_t) bitsMoved(rom[at], order, 16);
	}
	memcpy(rom, copy, 2 * (size_t) words);
	free(copy);
	return true;
}

bool isgCardLoad(const char* init, struct ArcMemory* bios, struct ArcMemory* card, const struct IsgCardTo* to) {
	static uint8_t const starts[16] = { 6, 14, 4, 2, 12, 10, 8, 0, 1, 9, 11, 13, 3, 5, 7, 15 };
	static uint8_t const first[16] = { 8, 4, 12, 3, 6, 7, 1, 0, 15, 11, 5, 14, 10, 2, 9, 13 }, second[16] = { 4, 0, 12, 5, 7, 3, 1, 14, 10, 11, 9, 6, 15, 2, 13, 8 };
	if (!bios || bios->size < 0x100000 || !card || card->size < 0x200000 || card->size & (card->size - 1)) {
		return false;
	}
	arcWordsToHost(bios->data, bios->size);
	arcWordsToHost(card->data, card->size);
	memset(&hw, 0, sizeof(hw));
	hw.to = to, hw.card = card->data, hw.size = (uint32_t) card->size;
	bool fine = unscramble((uint16_t*) (void*) bios->data, 0x20000 / 2, 0x4127, starts);
	if (!strcmp(init, "shinfz")) {
		hw.xored = 0x66, hw.asks = true;
		fine = fine && unscramble((uint16_t*) (void*) card->data, 0x200000 / 2, 0x68956, first);
	} else if (!strcmp(init, "tetrbx")) {
		hw.xored = 0x73;
		fine = fine && unscramble((uint16_t*) (void*) card->data, 0x80000 / 2, 0x2A6E6, second);
	}
	return fine;
}

void isgCardPower(struct IsgCard* c) {
	memset(c, 0, sizeof(*c));
}

static uint8_t turned(const struct IsgCard* c, uint8_t data) {
	unsigned const by = ((c->kind >> 5) - 1) & 7;
	return (uint8_t) (data << by | data >> (8 - by));
}

static void byteWrite(struct IsgCard* c, uint8_t data) {
	const struct IsgCardTo* const to = &hw.to[c->kind & 15];
	c->to = (c->mode & AHEAD ? c->to + 1 : c->to - 1) & 0xFFFFFFF;  // (before it is written)
	if (c->to >= to->size) {
		return;
	}
	uint8_t const was = to->data[c->to];
	switch (c->mode & 3) {
	case 1: data ^= was; break;
	case 2: data |= was; break;
	case 3: data &= was; break;
	default: break;
	}
	data = c->kind & AFTER ? turned(c, data) : data;
	to->data[c->to] = data;
	if (to->changed) {
		to->changed(c->to);
	}
}

static void dataWrite(struct IsgCard* c, uint8_t data) {
	unsigned times = 1;
	data = c->kind & AFTER ? data : turned(c, data);
	if ((c->kind & 15) >= ISG_CARD_PLACES) {
		return;
	}
	if (c->mode & RUNS && c->repeats) {                // how often the last byte comes again
		times = data + 2u, data = c->byte;
		c->repeats = 0;
	} else if (c->mode & RUNS && c->bit == FULL) {
		c->runs = data, c->bit = 0;
		times = 0;
	} else if (c->mode & RUNS) {
		if (!(c->runs << c->bit & 0x80)) {
			c->byte = data, c->repeats = 1;
		}
		c->bit++;
	}
	while (times--) {
		byteWrite(c, data);
	}
}

void isgCardWrite(struct IsgCard* c, unsigned at, uint16_t data) {
	static uint8_t const answers[32] = { 19, 20, 25, 26, 15, 0, 16, 2, 8, 9, 13, 14, 31, 21, 7, 18, 11, 30, 22, 17, 3, 4, 12, 28, 29, 5, 27, 10, 23, 24, 1, 6 };
	switch (at) {
	case 0x00: dataWrite(c, (uint8_t) data); break;
	case 0x02: c->kind = (uint8_t) data; break;
	case 0x04: c->toHigh = data; break;
	case 0x06:
		c->mode = (uint8_t) (c->toHigh >> 12), c->to = data | (c->toHigh & 0xFFFu) << 16;
		c->bit = FULL, c->runs = c->repeats = 0;
		break;
	case 0x14: c->atHigh = data; break;
	case 0x16: c->at = data | (uint32_t) c->atHigh << 16; break;
	case 0x18: c->askedHigh = data; break;
	case 0x1A:
		c->answer = data | (uint32_t) c->askedHigh << 16;
		c->answer = hw.asks ? bitsMoved(c->answer, answers, 32) : c->answer;
		break;
	default: break;
	}
}

uint16_t isgCardRead(struct IsgCard* c, unsigned at, uint16_t switches) {
	switch (at) {
	case 0x10:
		c->at++;
		return hw.card[(c->at & (hw.size - 1)) ^ 1] ^ hw.xored;
	case 0x12: return switches;
	case 0x18: return (uint16_t) (c->answer >> 16);
	case 0x1A: return (uint16_t) c->answer;
	default: return 0;
	}
}

void isgCardLoaded(struct IsgCard* c) {
	c->bit = c->bit > FULL ? FULL : c->bit, c->repeats &= 1, c->mode &= 15;
	c->to &= 0xFFFFFFF;
}
