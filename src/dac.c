/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "dac.h"

#include <string.h>

enum { SLOW = 14 };

void arcDacPower(struct ArcDac* d) {
	memset(d, 0, sizeof(*d));
	d->slow = SLOW;
}

void arcDacTo(struct ArcDac* d, unsigned steps, int64_t step, struct ArcStream* to) {
	while (d->at < step) {
		unsigned const wanted = steps - d->have;
		unsigned const part = step - d->at < wanted ? (unsigned) (step - d->at) : wanted;
		int32_t sound[2];
		d->at += part, d->have = (uint16_t) (d->have + part);
		for (unsigned i = 0; i < 2; i++) {
			d->sum[i] += (int64_t) d->level[i] * part;
			if (d->have == steps) {
				sound[i] = (int32_t) (d->sum[i] / steps - (d->rest[i] >> d->slow));
				d->rest[i] += sound[i], d->sum[i] = 0;
			}
		}
		if (d->have == steps) {
			d->have = 0;
			arcStreamAdd(to, sound[0], sound[1]);
		}
	}
}

void arcDacWrite(struct ArcDac* d, uint8_t level) {
	d->level[0] = d->level[1] = (int16_t) ((level - 128) * 256);
}

void arcDacLevels(struct ArcDac* d, int16_t left, int16_t right) {
	d->level[0] = left, d->level[1] = right;
}

void arcDacFrame(struct ArcDac* d, int64_t steps) {
	d->at -= steps;
}

void arcDacLoaded(struct ArcDac* d, unsigned steps) {
	d->have = (uint16_t) (d->have % steps), d->slow = d->slow < 1 || d->slow > SLOW ? SLOW : d->slow;
	d->at = d->at < -65536 || d->at > 65536 ? 0 : d->at;  // (past 0 when something was written as the frame ended)
}
