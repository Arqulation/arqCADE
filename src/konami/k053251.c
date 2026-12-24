/* Copyright (c) Fabio Priuli, Acho A. Tang, R. Belmont
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's konami/k053251.cpp (BSD-3-Clause). */

#include "k053251.h"
#include "picture.h"

void k053251Sort(struct K053251Order* o) {
	bool const equal = o->maps > K053251_MAPS;
	for (unsigned a = 0; a < o->maps; a++) {
		for (unsigned b = a + 1; b < o->maps; b++) {
			unsigned const number = o->number[a];
			uint8_t const map = o->map[a];
			if (number < o->number[b] || (equal && number == o->number[b])) {
				o->number[a] = o->number[b], o->map[a] = o->map[b];
				o->number[b] = number, o->map[b] = map;
			}
		}
	}
}

void k053251Order(struct K053251Order* o, const struct K053251* k, const uint8_t source[K053251_MAPS]) {
	for (unsigned i = 0; i < K053251_MAPS; i++) {
		o->colors[i] = k053251Colors(k, source[i]);
		o->number[i] = k053251Priority(k, source[i]);
		o->map[i] = (uint8_t) i;
	}
	o->maps = K053251_MAPS;
	o->sprites = k053251Colors(k, 1);
	k053251Sort(o);
}

uint32_t k053251Under(const struct K053251Order* o, unsigned number) {
	static const uint32_t marks[] = { KONAMI_UNDER_1, KONAMI_UNDER_2, KONAMI_UNDER_4, KONAMI_UNDER_8 };
	uint32_t under = 0;
	for (unsigned i = 0; i < o->maps && i < sizeof(marks) / sizeof(marks[0]); i++) {
		under |= number > o->number[i] ? marks[i] : 0;
	}
	return under;
}
