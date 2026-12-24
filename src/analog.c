/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "analog.h"

#include <math.h>
#include <string.h>

int32_t arcRcPart(double ohms, double farads, double hertz) {
	return (int32_t) ((1.0 - exp(-1.0 / (ohms * farads * hertz))) * (1 << 30) + 0.5);
}

void arc555Set(struct Arc555Parts* p, double first, double second, double farads, double supply, double hertz) {
	*p = (struct Arc555Parts) { arcRcPart(first + second, farads, hertz), arcRcPart(second, farads, hertz), ARC_VOLTS(supply) };
}

void arc555Power(struct Arc555* t) {
	memset(t, 0, sizeof(*t));
	t->high = 1;
}

void arc555Loaded(struct Arc555* t) {
	t->high &= 1;
}
