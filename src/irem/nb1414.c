/* Copyright (c) Angelo Salese
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later AND GPL-2.0-or-later
 *
 * After MAME's nichibutsu/nb1414m4.cpp (LGPL-2.1-or-later). */

#include "nb1414.h"

#include <string.h>

enum { ROM = 0x4000, BLINKS = 0x10, NEVER = 0xFFFF };  // BLINKS: the frame's bit that has a text shown or not
enum Ask { PAD_1 = 2, PAD_2, COINS, SWITCHES_1, SWITCHES_2, HOW, Y_LOW = 11, Y_HIGH, X_LOW, X_HIGH, CREDITS, SLOT_B, TUNE };  // what the map's first bytes are
enum Text {                      // where the ROM has what the chip writes: the place in the map, and then the letters and their looks
	INSERT = 0x001, LOOK = 0x013, CREDIT = 0x023, CREDIT_COUNT = 0x045, START = 0x049, ONE_PLAYER = 0x07B, TWO_PLAYERS = 0x0AD, HIGH = 0x0DF,
	PLAYER_1 = 0x0FB, SCORE_1 = 0x10D, PLAYER_2 = 0x117, SCORE_2 = 0x129, OVER = 0x133,
	LIVES = 0x1F5, LEVEL = 0x1F8, TABLE = 0x262, DEMO = 0x294, SLOTS = 0x2C6, SOUND = 0x2D2, WHO = 0x2D6, LISTS = 0x308, ON_OFF = 0x310, SCREENS = 0x330,
};

static uint8_t* map;
static unsigned mapSize;
static const uint8_t* rom;

static uint8_t from(unsigned at) {
	return rom[at & (ROM - 1)];
}

static unsigned place(unsigned text) {
	return (from(text) << 8 | from(text + 1)) & 0x3FFF;
}

static void put(unsigned at, uint8_t letter) {
	if (at >= NB1414_ASKS && at < mapSize) {
		map[at] = letter;
	}
}

// So many letters and then their looks out of the ROM, or as many blanks
static void copy(unsigned text, unsigned to, unsigned count, bool shown) {
	for (unsigned i = 0; i < count; i++) {
		if (to + i >= NB1414_ASKS) {
			put(to + i, shown ? from(text + i) : ' ');
			put(to + i + NB1414_LETTERS, shown ? from(text + count + i) : from(LOOK));
		}
	}
}

static void write(unsigned text, unsigned count, bool shown) {
	copy(text + 2, place(text), count, shown);
}

static void digits(unsigned text, uint8_t both) {
	unsigned const to = place(text);
	put(to, (uint8_t) ('0' + (both >> 4)));
	put(to + 1, (uint8_t) ('0' + (both & 15)));
}

static void insert(const struct Nb1414* c, bool blink) {
	if (c->playing) {
		return;
	}
	if (map[CREDITS]) {
		write(START, 0x18, true);
	} else {
		write(INSERT, 0x10, blink);
	}
}

static void credit(const struct Nb1414* c, bool blink) {
	uint8_t const count = map[CREDITS];
	unsigned const to = place(CREDIT_COUNT);
	write(CREDIT, 0x10, true);
	put(to, count >> 4 ? (uint8_t) ('0' + (count >> 4)) : ' ');
	put(to + NB1414_LETTERS, from(CREDIT_COUNT + 2));
	put(to + 1, (uint8_t) ('0' + (count & 15)));
	put(to + 1 + NB1414_LETTERS, from(CREDIT_COUNT + 3));
	if (!c->playing && count) {
		write(count == 1 ? ONE_PLAYER : TWO_PLAYERS, 0x18, blink);
	}
}

// Six digits of a score, without the zeros before it, and two that are always there
static void score(unsigned text, unsigned player) {
	unsigned const to = place(text);
	bool begun = false;
	for (unsigned i = 0; i < 6; i++) {
		unsigned const digit = map[5 + player * 3 + i / 2] >> (i & 1 ? 0 : 4) & 15;
		begun = begun || digit;
		put(to + i, begun ? (uint8_t) ('0' + digit) : ' ');
		put(to + i + NB1414_LETTERS, from(text + 2 + i));
	}
	put(to + 6, begun ? '0' : ' ');
	put(to + 6 + NB1414_LETTERS, from(text + 8));
	put(to + 7, '0');
	put(to + 7 + NB1414_LETTERS, from(text + 9));
}

static void screen(struct Nb1414* c, unsigned command, uint32_t frame) {
	c->playing = command >> 7 & 1;
	if (c->last == command && frame - c->when <= 1) {
		return;  // (one program asks for the same again right after its own text is written, which stays)
	}
	unsigned const text = place(SCREENS + (command & 15) * 2);
	if (text & 0x7FF) {
		for (unsigned i = NB1414_ASKS; i < NB1414_LETTERS; i++) {
			map[i] = from(text), map[i + NB1414_LETTERS] = from(text + 1);
		}
	} else {
		copy(text, 0, NB1414_LETTERS, true);
	}
	c->last = (uint16_t) command, c->when = frame;
}

static void lights(unsigned list, unsigned count, uint8_t bits) {  // a column of ON and OFF, the highest bit's first
	unsigned const to = place(LISTS + list * 2);
	for (unsigned i = 0; i < count; i++) {
		copy(ON_OFF + (bits >> (count - 1 - i) & 1) * 6, to + i * 0x20, 3, true);
	}
}

static void test(unsigned player) {
	put(place(LIVES), (uint8_t) ('0' + (map[HOW] & 7)));
	copy(LEVEL + 2 + (map[HOW] >> 4 & 3) * 0x18, place(LEVEL), 12, true);
	copy(TABLE + 2 + (map[HOW] >> 7) * 0x18, place(TABLE), 12, true);
	copy(DEMO + 2 + (map[HOW] >> 6 & 1) * 0x18, place(DEMO), 12, true);
	for (unsigned i = 0; i < 4; i++) {
		put(place(SLOTS + i * 3), (uint8_t) ('0' + (map[CREDITS + i / 2] >> (i & 1 ? 0 : 4) & 15)));
	}
	digits(SOUND, map[TUNE]);
	copy(WHO + 2 + player * 0x18, place(WHO), 12, true);
	lights(0, 5, map[COINS]), lights(1, 7, map[PAD_1 + player]), lights(2, 8, map[SWITCHES_1]), lights(3, 8, map[SWITCHES_2]);
}

static void game(const struct Nb1414* c, unsigned command, bool blink) {
	write(HIGH, 8, true);
	write(PLAYER_1, 8, !(command & 1));
	score(SCORE_1, 0);
	if (command & 0x80) {
		write(PLAYER_2, 8, !(command & 2));
		score(SCORE_2, 1);
	}
	if (!(command & 4)) {
		write(OVER, 0x10, true);
		insert(c, blink);
		if (!(command & 0x18)) {
			credit(c, blink);
		}
	}
}

void nb1414Power(struct Nb1414* c) {
	memset(c, 0, sizeof(*c));
	c->last = NEVER;
}

void nb1414Run(struct Nb1414* c, uint8_t* letters, unsigned size, const uint8_t* data, uint32_t frame) {
	bool const blink = frame & BLINKS;
	map = letters, mapSize = size, rom = data;
	c->x = (uint16_t) (map[X_LOW] | map[X_HIGH] << 8), c->y = (uint16_t) (map[Y_LOW] | map[Y_HIGH] << 8);
	unsigned const command = map[1];
	switch (map[0]) {
	case 0x00: insert(c, blink), credit(c, blink); break;
	case 0x02: screen(c, command & 0x87, frame); break;
	case 0x06: test(command & 1); break;
	case 0x0E: game(c, command, blink); break;
	default: break;
	}
}

void nb1414Loaded(struct Nb1414* c) {
	c->playing &= 1;
}
