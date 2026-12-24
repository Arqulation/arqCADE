/* Copyright (c) Nicola Salmoria
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's namco/namcoio.cpp (BSD-3-Clause). */

#include "namcoio.h"

#include <string.h>

enum { ORDER = 8 };                          // where in the memory the order is

static struct NamcoIo* n;
static const struct NamcoIoWiring* wires;

static uint8_t pressed(unsigned port) {      // the lines are low where a contact is closed
	return ~wires->in(port) & 15;
}

static void tell(unsigned port, uint8_t data) {
	if (wires->out) {
		wires->out(port, data);
	}
}

static void put(unsigned at, unsigned number) {
	n->ram[at] = number & 15;
}

static unsigned paid(unsigned slot) {        // the credits that a coin in this slot brings
	unsigned const coins = n->coinsPer[slot] & 7, bonus = n->coinsPer[slot] >> 3;
	n->paid[slot]++;
	if (n->paid[slot] >= coins) {
		n->paid[slot] = (uint8_t) (n->paid[slot] - coins);
		return (unsigned) (n->creditsPer[slot] - (int) bonus) & 0xFF;
	}
	return bonus;
}

// Coins and starts, with the credits as two digits, how many came and went, and each player's stick and buttons (held, and just pressed)
static void play(unsigned turned) {
	uint8_t const coins = pressed(0), new = coins & (uint8_t) ~n->coins;
	n->coins = coins;
	unsigned come = new & 1 ? paid(0) : 0;
	come = new & 2 ? paid(1) : come;
	come = new & 8 ? 1 : come;               // the service switch
	uint8_t const buttons = pressed(3), fresh = buttons & (uint8_t) ~n->buttons;
	n->buttons = buttons;
	unsigned gone = 0;
	if (!n->ram[9]) {                        // a game may begin
		gone = fresh & 4 ? n->credits >= 1 : fresh & 8 && n->credits >= 2 ? 2 : 0;
	}
	n->credits = (uint8_t) (n->credits + come - gone);
	put(0 ^ turned, n->credits / 10u);
	put(1 ^ turned, n->credits % 10u);
	if (come) {
		put(2 ^ turned, come);
	}
	if (gone) {
		put(3 ^ turned, gone);
	}
	put(4, pressed(1));
	put(5, (buttons & 5u) << 1 | (fresh & 5));
	put(6, pressed(2));
	put(7, (buttons & 10u) | (fresh & 10) >> 1);
}

static void switches(void) {                 // eight groups of four, by way of a selector
	for (unsigned half = 0; half < 2; half++) {
		tell(0, (uint8_t) half);
		for (unsigned i = 0; i < 4; i++) {
			put(2 * i + half, pressed(i));
		}
	}
}

static void prices(void) {
	for (unsigned slot = 0; slot < 2; slot++) {
		n->coinsPer[slot] = n->ram[9 + 2 * slot], n->creditsPer[slot] = n->ram[10 + 2 * slot];
	}
}

static uint8_t shifted(uint8_t s) {
	return (uint8_t) (s & 1 ? s ^ 0x90 : s) >> 1;
}

static void answer(void) {                   // the 58XX's test when the board starts: seven numbers of the seven that it is given
	static const uint8_t from[7] = { 11, 10, 9, 15, 14, 13, 12 };
	uint8_t start = 0x22, out[8] = { 0 };
	for (unsigned i = (n->ram[9] * 16u + n->ram[10]) & 0x7F; i; i--) {
		start = shifted(start);
	}
	for (unsigned i = 1; i < 8; i++) {
		uint8_t s = start, sum = 0;
		start = shifted(start);
		for (unsigned k = 0; k < 7; k++, s = shifted(s)) {
			sum ^= s & 1 ? (uint8_t) ~n->ram[from[k]] & 15 : 0;
		}
		out[i] = (uint8_t) ~sum & 15;
		n->ram[i] = out[i];
	}
	put(0, n->ram[9] == 15 ? 15 : 0);
}

static void run56(void) {
	unsigned sum = 0;
	switch (n->ram[ORDER]) {
	case 1:
		for (unsigned i = 0; i < 4; i++) {
			put(i, pressed(i));
		}
		tell(0, n->ram[9]);
		tell(1, n->ram[10]);
		break;
	case 2: prices(); break;
	case 4: play(0); break;
	case 7: put(2, 14), put(7, 6); break;    // its test
	case 8:
		for (unsigned i = 9; i < 16; i++) {
			sum += n->ram[i];
		}
		put(0, sum >> 4);
		put(1, sum);
		break;
	case 9: switches(); break;
	default: break;
	}
}

static void run58(void) {
	switch (n->ram[ORDER]) {
	case 1:
		for (unsigned i = 0; i < 4; i++) {
			put(4 + i, pressed(i));
		}
		tell(0, n->ram[9]);
		tell(1, n->ram[10]);
		break;
	case 2: prices(); break;
	case 3: play(2); break;
	case 4: switches(); break;
	case 5: answer(); break;
	default: break;
	}
}

void namcoIoRun(struct NamcoIo* io, const struct NamcoIoWiring* w) {
	n = io, wires = w;
	if (w->kind == NAMCOIO_56XX) {
		run56();
	} else if (w->kind == NAMCOIO_58XX) {
		run58();
	} else if (n->ram[ORDER] == 3) {         // the 59XX knows but one
		put(4, pressed(0)), put(5, pressed(2)), put(6, pressed(1)), put(7, pressed(3));
	}
}

void namcoIoReset(struct NamcoIo* io) {
	io->credits = 0;
	for (unsigned slot = 0; slot < 2; slot++) {
		io->paid[slot] = 0, io->coinsPer[slot] = 1, io->creditsPer[slot] = 1;
	}
}

void namcoIoPower(struct NamcoIo* io) {
	memset(io, 0, sizeof(*io));
	namcoIoReset(io);
}

void namcoIoLoaded(struct NamcoIo* io) {
	for (unsigned i = 0; i < 16; i++) {
		io->ram[i] &= 15;
	}
	memset(io->spare, 0, sizeof(io->spare));
}
