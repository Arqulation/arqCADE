/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's machine/er2055.cpp (BSD-3-Clause). */

#include "er2055.h"

#include <string.h>

enum { CLOCK = 1, C1 = 2, C2 = 4, SELECT1 = 8, SELECT2 = 16, SELECTED = SELECT1 | SELECT2 };

void er2055Blank(struct Er2055* e) {
	memset(e->bytes, 0xFF, sizeof(e->bytes));
}

void er2055Power(struct Er2055* e) {
	e->lines = e->address = e->data = 0;
}

void er2055Address(struct Er2055* e, uint8_t address) {
	e->address = address & (ER2055_SIZE - 1);
}

void er2055Data(struct Er2055* e, uint8_t data) {
	e->data = data;
}

static void act(struct Er2055* e) {
	uint8_t* const at = &e->bytes[e->address];
	switch (e->lines & (C1 | C2)) {
	case 0: *at &= e->data; break;       // a write only clears bits
	case C2: *at = 0xFF; break;
	default: break;
	}
}

void er2055Control(struct Er2055* e, bool select1, bool select2, bool c1, bool c2) {
	uint8_t const was = e->lines;
	e->lines = (uint8_t) ((was & CLOCK) | (c1 ? C1 : 0) | (c2 ? C2 : 0) | (select1 ? SELECT1 : 0) | (select2 ? SELECT2 : 0));
	if ((e->lines & SELECTED) == SELECTED && e->lines != was) {
		act(e);
	}
}

void er2055Clock(struct Er2055* e, bool on) {
	uint8_t const was = e->lines;
	e->lines = (uint8_t) ((was & ~CLOCK) | on);
	if ((e->lines & SELECTED) == SELECTED && was & CLOCK && !on) {
		if (e->lines & C1) {
			e->data = e->bytes[e->address];
		}
		act(e);
	}
}

uint8_t er2055Read(const struct Er2055* e) {
	return e->data;
}

void er2055Loaded(struct Er2055* e) {
	e->address &= ER2055_SIZE - 1, e->lines &= CLOCK | C1 | C2 | SELECTED;
}
