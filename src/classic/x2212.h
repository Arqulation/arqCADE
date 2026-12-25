/* Copyright (c) smf, Barry Rodewald
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's machine/x2212.cpp (BSD-3-Clause). */

// Xicor's X2212: 256 times four bits of RAM, all of which go to an EEPROM and back at once.

#ifndef ARQCADE_X2212_H
#define ARQCADE_X2212_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

enum { X2212_SIZE = 0x100 };
struct X2212 {                    // part of a board's state; what stays is the board's to keep (arcKept)
	uint8_t kept[X2212_SIZE], ram[X2212_SIZE];
	uint8_t stores, recalls, spare[6];
};

static inline void x2212Blank(struct X2212* x) {  // as new
	memset(x->kept, 0xFF, sizeof(x->kept));
}
static inline void x2212Power(struct X2212* x) {
	memset(x->ram, 0xFF, sizeof(x->ram));
	x->stores = x->recalls = 0;
}
static inline void x2212Store(struct X2212* x, bool on) {
	if (on && !x->stores) {
		memcpy(x->kept, x->ram, sizeof(x->kept));
	}
	x->stores = on;
}
static inline void x2212Recall(struct X2212* x, bool on) {
	if (on && !x->recalls) {
		memcpy(x->ram, x->kept, sizeof(x->ram));
	}
	x->recalls = on;
}

#endif
