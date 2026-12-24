/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "crtc6845.h"

#include <string.h>

void crtc6845Power(struct Crtc6845* c) {
	memset(c, 0, sizeof(*c));
	c->reg[0] = 0xFF, c->reg[2] = c->reg[3] = 1, c->reg[4] = 0x7F, c->reg[9] = 0x1F;  // (whatever they hold then: MAME's, which are no picture)
}

void crtc6845Write(struct Crtc6845* c, unsigned port, uint8_t data) {
	static uint8_t const bits[16] = { 0xFF, 0xFF, 0xFF, 0xFF, 0x7F, 0x1F, 0x7F, 0x7F, 0xFF, 0x1F, 0x7F, 0x1F, 0x3F, 0xFF, 0x3F, 0xFF };
	if (!(port & 1)) {
		c->chosen = data & 31;
	} else if (c->chosen < 16) {
		c->reg[c->chosen] = data & bits[c->chosen];
	}
}

uint8_t crtc6845Read(const struct Crtc6845* c) {
	return c->chosen == 14 || c->chosen == 15 ? c->reg[c->chosen] : 0;
}

bool crtc6845Picture(const struct Crtc6845* c, struct Crtc6845Picture* p) {
	const uint8_t* const r = c->reg;
	p->tall = r[9] + 1u;
	p->columns = r[0] + 1u, p->lines = (r[4] + 1u) * p->tall + r[5];
	p->width = r[1], p->height = r[6] * p->tall;
	p->start = (unsigned) r[12] << 8 | r[13];
	p->cursor = (unsigned) r[14] << 8 | r[15];
	p->cursorTop = r[10] & 31, p->cursorBottom = r[11], p->cursorOn = (r[10] >> 5 & 3) != 1;
	return p->width && p->height && p->width <= p->columns && p->height <= p->lines && r[2] <= p->columns && r[7] * p->tall <= p->lines;
}

// One line on
static bool lineNext(struct Crtc6845* c, int32_t blank) {
	const uint8_t* const r = c->reg;
	if (c->raster == r[9]) {
		if (c->row == r[4]) {
			c->adjusts = 1, c->adjust = 0;
		}
		c->raster = 0, c->row = (c->row + 1) & 127;
	} else {
		c->raster = (c->raster + 1) & 31;
	}
	if (!c->adjusts) {
		return false;
	} else if (c->adjust != r[5]) {
		c->adjust = (c->adjust + 1) & 31;
		return false;
	}
	c->adjusts = c->raster = c->row = 0;
	c->blank = c->line - blank;
	return true;
}

bool crtc6845To(struct Crtc6845* c, int32_t now, int32_t character, int32_t blank) {
	struct Crtc6845Picture picture;
	int32_t const line = (c->reg[0] + 1) * character;
	bool began = false;
	if (!c->counts && crtc6845Picture(c, &picture)) {
		c->counts = 1, c->line = now + line;
	}
	while (c->counts && c->line <= now) {
		began |= lineNext(c, blank);
		c->line += line;
	}
	return began;
}

int32_t crtc6845Next(const struct Crtc6845* c, int32_t character) {
	const uint8_t* const r = c->reg;
	int32_t const lines = c->adjusts ? ((r[5] - c->adjust) & 31) : ((r[9] - c->raster) & 31) + ((r[4] - c->row) & 127) * (r[9] + 1) + r[5];
	return c->counts ? c->line + lines * (r[0] + 1) * character : INT32_MAX;
}

void crtc6845Frame(struct Crtc6845* c, int32_t length) {
	c->line -= c->counts ? length : 0;
	c->blank = 0;
}

void crtc6845Loaded(struct Crtc6845* c) {
	c->chosen &= 31, c->counts &= 1, c->adjusts &= 1, c->raster &= 31, c->row &= 127, c->adjust &= 31;
	c->line = c->line < -(1 << 24) || c->line > 1 << 24 ? 0 : c->line;
	c->blank = c->blank < -(1 << 24) || c->blank > 0 ? 0 : c->blank;
}
