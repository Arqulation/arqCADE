/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The picture's blank as a bit of an input port. MAME's lists leave it to the board to answer (arcPortLines), and many programs wait for it.

#ifndef ARQCADE_TOAPLAN_BLANK_H
#define ARQCADE_TOAPLAN_BLANK_H

#include <string.h>

#include "../board.h"

struct BlankPort {
	const uint32_t* value;  // the port, but for the blank
	uint32_t mask, low;     // the blank's bits, and those of them that are 0 while it lasts
};

static inline struct BlankPort blankPort(const char* tag) {
	struct ArcPortLine lines[8];
	struct BlankPort p = { arcPort(tag), 0, 0 };
	for (unsigned i = 0, n = arcPortLines(tag, lines, 8); i < n; i++) {
		if (!strcmp(lines[i].name, "screen:vblank")) {
			p.mask |= lines[i].mask, p.low |= lines[i].low ? lines[i].mask : 0;
		}
	}
	return p;
}

static inline uint32_t blankRead(const struct BlankPort* p, bool on) {
	return (*p->value & ~p->mask) | (p->low ^ (on ? p->mask : 0));
}

#endif
