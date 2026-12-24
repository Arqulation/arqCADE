/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "eeprom.h"

#include <string.h>

enum { WRITE = 1750, ERASE = 1000, ALL = 8000 };  // microseconds

void eepromPower(struct Eeprom* e, bool wide) {
	uint8_t data[sizeof(e->data)];
	memcpy(data, e->data, sizeof(data));
	memset(e, 0, sizeof(*e));
	memcpy(e->data, data, sizeof(data));
	e->wide = wide;
	e->line = 1;  // DO floats, and the boards pull it up; it is also how "ready" reads
}

static uint16_t cell(const struct Eeprom* e, unsigned at) {
	return e->wide ? (uint16_t) (e->data[at * 2] << 8 | e->data[at * 2 + 1]) : e->data[at];
}

static void put(struct Eeprom* e, unsigned at, uint16_t value) {
	if (e->wide) {
		e->data[at * 2] = (uint8_t) (value >> 8);
		e->data[at * 2 + 1] = (uint8_t) value;
	} else {
		e->data[at] = (uint8_t) value;
	}
}

// A bit taken: acts once an instruction, or an instruction and its data, is whole
static void take(struct Eeprom* e, bool in, int32_t now) {
	unsigned const addressBits = e->wide ? 6 : 7, dataBits = e->wide ? 16 : 8, cells = 1u << addressBits;
	e->in = e->in << 1 | in;
	e->bits++;
	unsigned const head = 2 + addressBits;
	if (e->bits < head) {
		return;
	}
	unsigned const whole = e->bits > head ? e->in >> dataBits : e->in;
	unsigned const code = (e->bits > head && e->bits < head + dataBits ? 0 : whole) >> addressBits & 3, at = whole & (cells - 1);
	if (e->bits == head) {
		switch (code) {
		case 2:  // read: a zero first, then the cells one after another for as long as the clock goes
			e->reading = 1;
			e->address = (uint16_t) at;
			e->out = cell(e, at);
			e->outBits = (uint8_t) dataBits;
			e->line = 0;
			return;
		case 3:  // erase
			if (e->writable) {
				put(e, at, 0xFFFF);
				e->busy = now + ERASE;
			}
			e->started = 0, e->over = 1;
			return;
		case 0:
			switch (at >> (addressBits - 2)) {
			case 0: case 3:  // writing forbidden, allowed
				e->writable = at >> (addressBits - 2) == 3;
				e->started = 0, e->over = 1;
				return;
			case 2:  // erase it all
				if (e->writable) {
					memset(e->data, 0xFF, sizeof(e->data));
					e->busy = now + ALL;
				}
				e->started = 0, e->over = 1;
				return;
			}
		}
		return;  // write, or write them all: the data is still to come
	}
	if (e->bits == head + dataBits) {
		uint16_t const value = (uint16_t) (e->in & ((1u << dataBits) - 1));
		for (unsigned i = 0; e->writable && i < cells; i++) {
			if (code == 0 || i == at) {
				put(e, i, value);
			}
		}
		if (e->writable) {
			e->busy = now + (code ? WRITE : ALL);
		}
		e->started = 0, e->over = 1;
	}
}

void eepromSet(struct Eeprom* e, bool select, bool clock, bool in, int32_t now) {
	bool const rise = clock && !e->clock && e->selected;  // (one that comes along with CS is too early to count)
	e->clock = clock;
	if (!select) {
		e->selected = e->started = e->reading = e->over = 0;
		e->line = 1;
		return;
	}
	e->selected = 1;
	if (!rise) {
		return;
	}
	if (e->reading) {
		if (!e->outBits) {
			unsigned const cells = e->wide ? 64 : 128;
			e->address = (uint16_t) ((e->address + 1u) & (cells - 1));
			e->out = cell(e, e->address);
			e->outBits = e->wide ? 16 : 8;
		}
		e->line = e->out >> --e->outBits & 1;
	} else if (e->started) {
		take(e, in, now);
	} else if (in && !e->over && now >= e->busy) {
		e->started = 1;
		e->in = 0, e->bits = 0;
	}
}

void eepromFrame(struct Eeprom* e, int32_t length) {
	e->busy = e->busy > length ? e->busy - length : 0;
}

void eepromLoaded(struct Eeprom* e) {
	e->busy = e->busy < 0 || e->busy > 100000 ? 0 : e->busy;
	e->bits &= 31, e->over &= 1;
	e->outBits = e->outBits > 16 ? 16 : e->outBits;
	e->address &= e->wide ? 63 : 127;
	e->line = e->line != 0;
}
