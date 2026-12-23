/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The CPS-B-21's raster counters, which the CPS2 and one CPS1 board use: two count lines and ask for an interrupt, and
// the third puts it off for some of a line. (The study of the chip calls them not fully understood: this is MAME's
// account, capcom/cps1.cpp and cps1_v.cpp; BSD-3-Clause.)

#ifndef ARQCADE_CPSRASTER_H
#define ARQCADE_CPSRASTER_H

#include <stdbool.h>
#include <stdint.h>

struct CpsRaster {
	uint16_t count[3], reload[3];
};

static inline void cpsRasterPower(struct CpsRaster* r) {
	*r = (struct CpsRaster) { { 0 }, { 0x1FF, 0x1FF, 0 } };
}

// A line starts. True if an interrupt is due in it, count[2] times two dots from its start.
static inline bool cpsRasterLine(struct CpsRaster* r, unsigned line) {
	bool due = false;
	for (unsigned n = 0; n < 2; n++) {
		r->count[n] = line ? (r->count[n] - 1) & 0x1FF : r->reload[n];
		due |= !r->count[n];
	}
	r->count[2] = r->reload[2];
	return due;
}

// The CPS-B's registers 0x0e to 0x12. dots: how far into the line; written: what register 0x0e was written
static inline uint16_t cpsRasterRead(const struct CpsRaster* r, unsigned offset, uint32_t dots, uint16_t written) {
	if (offset == 0x0E) {
		return (uint16_t) ((((r->count[2] - dots / 2) << 1) & 0x1FE) | (written & 1));
	}
	return r->count[offset >> 1 & 1] & 0x1FF;
}

static inline void cpsRasterWrite(struct CpsRaster* r, unsigned offset, uint16_t data) {
	if (offset == 0x0E) {
		r->reload[2] = data >> 1 & 0xFF;
		return;
	}
	unsigned const n = offset >> 1 & 1;
	r->reload[n] = data & 0x1FF;
	if (data & 0x8000) {
		r->count[n] = r->reload[n];
	}
}

#endif
