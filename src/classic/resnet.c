/* Copyright (c) Couriersud, Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's emu/video/resnet.cpp and lib/util/palette.cpp (BSD-3-Clause). */

#include "resnet.h"

enum { FULL = 5000, HIGH = 4000, LOW = 50, TTL_OHMS = 50 };  // millivolts, and what a TTL output adds to a resistor when it is high

// All in whole numbers, so that every machine shows the same: conductances in 10^-11 siemens, voltages in millivolts, and in microvolts at the end
uint8_t netLevel(const struct Net* n, unsigned wire, unsigned bits) {
	const struct NetWire* const w = &n->wire[wire];
	int64_t const unit = INT64_C(100000000000);
	int64_t all = w->down ? unit / w->down : 0, sum = 0;
	if (w->up) {
		all += unit / w->up, sum += unit / w->up * n->supply;
	}
	for (unsigned i = 0; i < w->count; i++) {
		if (!(bits >> i & 1)) {
			all += unit / w->ohms[i], sum += n->drive == NET_FULL ? 0 : unit / w->ohms[i] * LOW;
		}
	}
	// A TTL output that is high doesn't pull down a wire that is higher still
	if (n->drive == NET_FULL || (n->drive == NET_TTL && (!all || sum / all <= HIGH))) {
		for (unsigned i = 0; i < w->count; i++) {
			if (bits >> i & 1) {
				int64_t const part = unit / (w->ohms[i] + (n->drive == NET_TTL ? TTL_OHMS : 0));
				all += part, sum += part * (n->drive == NET_TTL ? HIGH : FULL);
			}
		}
	}
	int64_t volts = all ? sum * 1000 / all : 0;
	int64_t const least = w->amp == NET_DARLINGTON ? 700000 : 0;
	volts -= w->amp == NET_EMITTER ? 700000 : 0;
	volts = volts < least ? least : volts;
	if (n->screen == NET_SANYO) {
		int64_t const most = FULL * 1000 - 1400000;
		volts = FULL * 1000 - volts - 700000;
		volts = (volts < 0 ? 0 : volts > most ? most : volts) * (FULL * 1000) / most;
	}
	return (uint8_t) ((volts * 255 + FULL * 400) / (FULL * 1000));
}

static uint32_t within(int32_t level) {
	return level < 0 ? 0 : level > 255 ? 255 : (uint32_t) level;
}

static int32_t bright(uint32_t color) {
	return (int32_t) (299 * (color >> 16 & 0xFF) + 587 * (color >> 8 & 0xFF) + 114 * (color & 0xFF));
}

void netSpread(uint32_t* colors, unsigned count) {
	int32_t least = 255000, most = 0;
	for (unsigned i = 0; i < count; i++) {
		int32_t const y = bright(colors[i]);
		least = y < least ? y : least, most = y > most ? y : most;
	}
	for (unsigned i = 0; i < count && most > least; i++) {
		int32_t const y = bright(colors[i]), blue = ((int32_t) (colors[i] & 0xFF) - y / 1000) * 492 / 1000;
		int32_t const red = ((int32_t) (colors[i] >> 16 & 0xFF) - y / 1000) * 877 / 1000, to = (y - least) * 256 / (most - least);
		colors[i] = within(to + 1140 * red / 1000) << 16 | within(to - 395 * blue / 1000 - 581 * red / 1000) << 8 | within(to + 2032 * blue / 1000);
	}
}
