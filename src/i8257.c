/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "i8257.h"

#include <string.h>

enum { ROTATES = 0x10, STOPS = 0x40, RELOADS = 0x80, COUNT = 0x3FFF, PULSES = 4, MOST = 4 * (COUNT + 1) };

void i8257Power(struct I8257* d) {
	memset(d, 0, sizeof(*d));
	d->last = 3;
}

static uint8_t kindOf(const struct I8257Wiring* w, unsigned bits) {
	return (uint8_t) (w->crossed && bits ? bits == 1 ? 2 : 1 : bits);
}

uint8_t i8257Read(struct I8257* d, const struct I8257Wiring* w, unsigned at) {
	if (at & 8) {
		uint8_t const status = d->status;
		if ((at & 0xF) == 8) {
			d->status &= 0xF0;  // the four bits that say whether a channel is done are cleared
			return status;
		}
		return 0;
	}
	unsigned const channel = at >> 1 & 3;
	unsigned const whole = at & 1 ? d->count[channel] | (unsigned) kindOf(w, d->kind[channel]) << 14 : d->address[channel];
	d->second ^= 1;
	return (uint8_t) (d->second ? whole : whole >> 8);
}

void i8257Write(struct I8257* d, const struct I8257Wiring* w, unsigned at, uint8_t data) {
	if (at & 8) {
		d->mode = (at & 0xF) == 8 ? data : d->mode;
		return;
	}
	unsigned const channel = at >> 1 & 3, copies = (d->mode & RELOADS) && channel == 2 ? 2 : 1;
	for (unsigned n = channel; n < channel + copies; n++) {  // with RELOADS the fourth channel holds what the third begins with again
		uint16_t* const to = at & 1 ? &d->count[n] : &d->address[n];
		if (!d->second) {
			*to = (uint16_t) ((*to & 0xFF00) | data);
		} else if (at & 1) {
			*to = (uint16_t) ((*to & 0xFF) | (data & 0x3F) << 8);
			d->kind[n] = kindOf(w, data >> 6);
		} else {
			*to = (uint16_t) ((*to & 0xFF) | data << 8);
		}
	}
	d->second ^= 1;
}

unsigned i8257Run(struct I8257* d, const struct I8257Wiring* w) {
	unsigned done = 0;
	while (done < MOST) {
		unsigned const active = d->asked & d->mode & 0xF;
		if (!active) {
			break;
		}
		unsigned channel = d->mode & ROTATES ? (d->last + 1u) & 3 : 0;
		while (!(active >> channel & 1)) {
			channel = (channel + 1) & 3;
		}
		d->last = (uint8_t) channel;
		if (d->kind[channel] == 1) {
			w->write(d->address[channel], w->from(channel));
		} else if (d->kind[channel] == 2) {
			w->to(channel, w->read(d->address[channel]));
		}
		bool const over = d->count[channel] == 0;
		d->count[channel] = (uint16_t) ((d->count[channel] - 1) & COUNT), d->address[channel]++;
		if (over) {
			d->status |= (uint8_t) (1u << channel);
			if ((d->mode & RELOADS) && channel == 2) {
				d->address[2] = d->address[3], d->count[2] = d->count[3], d->kind[2] = d->kind[3];
			} else if (d->mode & STOPS) {
				d->mode &= (uint8_t) ~(1u << channel);
			}
		}
		done++;
	}
	return done * PULSES;
}

void i8257Loaded(struct I8257* d) {
	for (unsigned n = 0; n < 4; n++) {
		d->count[n] &= COUNT, d->kind[n] &= 3;
	}
	d->second &= 1, d->last &= 3, d->asked &= 0xF;
}
