/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "lines.h"
#include "../strips.h"

enum { ENOUGH = 64 };
static void (*draws)(int from, int to);
static int first;

static void part(int top, int bottom) {
	draws(first + top, first + bottom);
}

void iremLines(void (*draw)(int from, int to), int from, int to) {
	if (to - from < ENOUGH) {
		draw(from, to);
	} else {
		draws = draw, first = from;
		arcStrips(part, to - from);
	}
}
