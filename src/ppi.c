/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "ppi.h"

#include <string.h>

enum { A_TWO_WAY = 0x40, A_MODE = 0x60, A_IN = 0x10, C_UPPER_IN = 0x08, B_MODE = 0x04, B_IN = 0x02, C_LOWER_IN = 0x01 };

// Port A in mode 2: a bus that goes both ways
static bool twoWay(const struct ArcPpi* p) {
	return p->control & A_TWO_WAY;
}

static bool strobed(const struct ArcPpi* p, unsigned n) {
	return n ? (p->control & (B_MODE | B_IN)) == B_MODE : twoWay(p) || (p->control & (A_MODE | A_IN)) == 0x20;
}

// An input of mode 1
static bool strobes(const struct ArcPpi* p, unsigned n) {
	return n ? (p->control & (B_MODE | B_IN)) == (B_MODE | B_IN) : (p->control & (A_MODE | A_IN)) == (0x20 | A_IN);
}

static bool input(const struct ArcPpi* p, unsigned n) {
	return n ? p->control & B_IN : !twoWay(p) && (p->control & A_IN);
}

void arcPpiReset(struct ArcPpi* p) {
	arcPpiWrite(p, 3, 0x9B);
}

void arcPpiWrite(struct ArcPpi* p, unsigned n, uint8_t data) {
	switch (n & 3) {
	case 0: case 1:
		if (!strobes(p, n & 3)) {
			p->latch[n & 3] = data;
			p->empty[n & 3] = 0;
		}
		break;
	case 2:
		p->latch[2] = data;
		break;
	case 3:
		if (data & 0x80) {
			memset(p, 0, sizeof(*p));
			p->control = data;
			p->empty[0] = p->empty[1] = 1;
		} else {
			unsigned const bit = data >> 1 & 7;
			p->latch[2] = (uint8_t) ((p->latch[2] & ~(1u << bit)) | (data & 1u) << bit);
			if ((bit == 6 && strobed(p, 0)) || (bit == 4 && strobes(p, 0))) {
				p->enabled[0] = data & 1;
			} else if (bit == 2 && (strobed(p, 1) || strobes(p, 1))) {
				p->enabled[1] = data & 1;
			}
		}
		break;
	}
}

void arcPpiTaken(struct ArcPpi* p, unsigned n) {
	if (!strobes(p, n & 1)) {
		p->empty[n & 1] = 1;
	}
}

void arcPpiStrobe(struct ArcPpi* p, unsigned n, uint8_t data) {
	if (strobes(p, n & 1)) {
		p->latch[n & 1] = data;
		p->empty[n & 1] = 0;
	}
}

uint8_t arcPpiTake(struct ArcPpi* p, unsigned n) {
	uint8_t const data = p->empty[n & 1] ? 0 : p->latch[n & 1];
	p->empty[n & 1] = 1;
	return data;
}

// Port C's lines that the other two have in mode 1, and which those are
static uint8_t handshakes(const struct ArcPpi* p, bool reading, uint8_t* which) {
	uint8_t lines = 0;
	*which = 0;
	if (twoWay(p)) {
		*which |= reading ? 0xF8 : 0xA8;
		lines |= (uint8_t) (p->empty[0] << 7 | p->enabled[0] << 6 | (p->latch[2] & 0x10) | (p->empty[0] & p->enabled[0]) << 3);
	} else if (strobed(p, 0)) {
		*which |= reading ? 0xC8 : 0x88;
		lines |= (uint8_t) (p->empty[0] << 7 | p->enabled[0] << 6 | (p->empty[0] & p->enabled[0]) << 3);
	}
	if (strobes(p, 0)) {
		*which |= reading ? 0x38 : 0x28;
		lines |= (uint8_t) (!p->empty[0] << 5 | p->enabled[0] << 4 | ((!p->empty[0]) & p->enabled[0]) << 3);
	}
	if (strobed(p, 1) || strobes(p, 1)) {
		unsigned const buffer = strobed(p, 1) ? p->empty[1] : !p->empty[1];
		*which |= reading ? 0x07 : 0x03;
		lines |= (uint8_t) (p->enabled[1] << 2 | buffer << 1 | (buffer & p->enabled[1]));
	}
	return lines & *which;
}

static uint8_t portC(const struct ArcPpi* p, uint8_t outside, bool reading) {
	uint8_t which;
	uint8_t const lines = handshakes(p, reading, &which);
	uint8_t const in = (uint8_t) (((p->control & C_UPPER_IN) || twoWay(p) ? 0xF0 : 0) | (p->control & C_LOWER_IN ? 0x0F : 0) | (strobed(p, 0) ? 0x40 : 0)
		| (strobes(p, 0) ? 0x10 : 0) | (strobed(p, 1) || strobes(p, 1) ? 0x04 : 0));
	return (uint8_t) (lines | (((outside & in) | (p->latch[2] & ~in)) & ~which));
}

uint8_t arcPpiRead(const struct ArcPpi* p, unsigned n, uint8_t outside) {
	switch (n & 3) {
	case 0: case 1:
		return !(n & 3) && twoWay(p) ? 0 : input(p, n & 3) ? outside : p->latch[n & 3];  // (nothing is ever strobed in)
	case 2:
		return portC(p, outside, true);
	default:
		return p->control;
	}
}

uint8_t arcPpiPins(const struct ArcPpi* p, unsigned n, uint8_t floating) {
	return n == 2 ? portC(p, floating, false) : input(p, n) ? floating : p->latch[n];
}
