/* Copyright (c) Mariusz Wojcieszek, R. Belmont, Joseph Zatarski
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 * After MAME 0.289's devices/machine/mc68681.cpp (BSD-3-Clause); see LICENSES/BSD-3-Clause-MAME.txt. */

#include "mc68681.h"

#include <string.h>

enum { READY_A = 1, COUNTED = 8, READY_B = 0x10, CHANGED = 0x80 };  // the interrupts' status
enum { TIMER = 0x40, EMPTY_READY = 0x0C };

static int32_t step(const struct Mc68681* c) {  // how many clocks a count takes
	switch (c->source >> 4 & 7) {
	case 0: case 4:
		return 4;   // (IP2, a quarter of X1 on the boards here)
	case 5:
		return 64;
	case 6:
		return 1;
	default:
		return 16;  // (a counter can also count what a channel sends)
	}
}

static int64_t period(const struct Mc68681* c) {
	return (int64_t) (c->preset ? c->preset : 1) * step(c);
}

static void sent(struct Mc68681* c) {
	c->status &= (uint8_t) ~(READY_A | READY_B);
	for (unsigned n = 0; n < 2; n++) {
		bool const echoes = c->channel[n].mode[1] & 0x40;
		c->status |= c->channel[n].ready && !echoes ? (n ? READY_B : READY_A) : 0;
	}
}

static void settle(struct Mc68681* c) {
	c->taken &= mc68681Asks(c);
}

void mc68681Power(struct Mc68681* c) {
	memset(c, 0, sizeof(*c));
	c->due = MC68681_NEVER;
	c->vector = 0x0F;
}

void mc68681To(struct Mc68681* c, int64_t now) {
	while (c->due <= now) {
		if (c->source & TIMER) {
			c->half ^= 1;
			c->status |= c->half ? 0 : COUNTED;
			c->due += period(c);
		} else {
			c->status |= COUNTED;
			c->due += (int64_t) 0xFFFF * step(c);
		}
	}
}

uint8_t mc68681Read(struct Mc68681* c, unsigned n, int64_t now, uint8_t inputs) {
	struct Mc68681Channel* const channel = &c->channel[n >> 3 & 1];
	uint8_t data = 0xFF;
	switch (n & 15) {
	case 0: case 8:
		data = channel->mode[channel->next];
		channel->next = 1;
		break;
	case 1: case 9:
		data = channel->ready ? EMPTY_READY : 0;
		data &= channel->mode[1] & 0x40 ? 0xFB : 0xFF;
		break;
	case 3: case 11:
		data = 0;
		break;
	case 4:
		data = inputs & 15;
		c->status &= (uint8_t) ~CHANGED;
		break;
	case 5:
		data = c->status;
		break;
	case 6: case 7: {
		int64_t const left = c->due == MC68681_NEVER || c->due < now ? 0 : (c->due - now) / step(c);
		data = (uint8_t) (n & 1 ? left : left >> 8);
		break;
	}
	case 10:
		data = 0x61;  // (what the first of them read as)
		break;
	case 12:
		data = c->vector;
		break;
	case 13:
		data = (uint8_t) (0x80 | (inputs & 0x3F) | (c->taken ? 0 : 0x40));
		break;
	case 14:  // start the count
		c->half = c->source & TIMER ? 0 : c->half;
		c->due = now + period(c);
		break;
	case 15:  // stop it; the timer only takes its interrupt back
		c->due = c->source & TIMER ? c->due : MC68681_NEVER;
		c->status &= (uint8_t) ~COUNTED;
		break;
	}
	settle(c);
	return data;
}

void mc68681Write(struct Mc68681* c, unsigned n, uint8_t data, int64_t now) {
	struct Mc68681Channel* const channel = &c->channel[n >> 3 & 1];
	switch (n & 15) {
	case 0: case 8:
		channel->mode[channel->next] = data;
		channel->next = 1;
		break;
	case 2: case 10:
		if ((data & 0x70) == 0x10) {
			channel->next = 0;
		} else if ((data & 0x70) == 0x30) {
			channel->ready = 0;
		}
		channel->ready = data & 8 ? 0 : data & 4 ? 1 : channel->ready;
		break;
	case 4: {
		bool const other = (c->source ^ data) & TIMER;
		c->source = data;
		if (other) {
			c->half = data & TIMER ? 0 : c->half;
			c->due = data & TIMER ? now + period(c) : MC68681_NEVER;
		}
		break;
	}
	case 5:
		c->mask = data;
		break;
	case 6:
		c->preset = (uint16_t) ((c->preset & 0x00FF) | data << 8);
		break;
	case 7:
		c->preset = (uint16_t) ((c->preset & 0xFF00) | data);
		break;
	case 12:
		c->vector = data;
		break;
	case 13:
		c->wiring = data;
		break;
	case 14:
		c->outputs |= data;
		break;
	case 15:
		c->outputs &= (uint8_t) ~data;
		break;
	}
	sent(c);
	settle(c);
}

uint8_t mc68681Vector(struct Mc68681* c) {
	c->taken = 1;
	return c->vector;
}

uint8_t mc68681Pins(const struct Mc68681* c) {  // (a bit set in the register is a pin low)
	uint8_t out = c->outputs;
	if ((c->wiring & 0x0C) == 4) {
		bool const high = c->source & TIMER ? c->half : c->status & COUNTED;
		out = (uint8_t) ((out & ~8) | (high ? 8 : 0));
	}
	static const uint8_t from[4] = { 2, 0x20, READY_A, READY_B };
	for (unsigned i = 0; i < 4; i++) {
		if (c->wiring >> (4 + i) & 1) {
			out = (uint8_t) ((out & ~(0x10 << i)) | (c->status & from[i] ? 0x10 << i : 0));
		}
	}
	return (uint8_t) ~out;
}

void mc68681Frame(struct Mc68681* c, int64_t clocks) {
	c->due = c->due == MC68681_NEVER ? c->due : c->due - clocks;
}

void mc68681Loaded(struct Mc68681* c) {
	c->half &= 1, c->taken &= 1;
	for (unsigned n = 0; n < 2; n++) {
		c->channel[n].next &= 1, c->channel[n].ready &= 1;
	}
	c->due = c->due == MC68681_NEVER ? c->due : c->due < 0 || c->due > 1 << 23 ? 0 : c->due;
}
