/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "eeprom.h"

#include <stddef.h>
#include <string.h>

enum { WRITE = 1750, ERASE = 1000, ALL = 8000 };  // microseconds

static const struct {
	uint8_t head;        // bits of an instruction up to its last one of address
	uint8_t cells;       // bits of address that count
	uint8_t data;        // bits of a cell
} kinds[] = { { 2 + 7, 7, 8 }, { 2 + 6, 6, 16 }, { 2 + 9, 7, 8 }, { 2 + 9, 8, 8 }, { 2 + 9, 9, 8 }, { 2 + 8, 8, 16 }, { 2 + 8, 7, 16 } };
_Static_assert(offsetof(struct Eeprom66, more) == offsetof(struct Eeprom, data) + 128, "a 93C66's data is in one piece");

void eepromPower(struct Eeprom* e, enum EepromKind kind) {
	uint8_t data[sizeof(e->data)];
	memcpy(data, e->data, sizeof(data));
	memset(e, 0, sizeof(*e));
	memcpy(e->data, data, sizeof(data));
	e->kind = (uint8_t) kind;
	e->line = 1;  // DO floats, and the boards pull it up; it is also how "ready" reads
}

static uint8_t* byteAt(struct Eeprom* e, unsigned at) {
	return at < sizeof(e->data) ? &e->data[at] : &((struct Eeprom66*) e)->more[at - sizeof(e->data)];
}

static uint16_t cell(struct Eeprom* e, unsigned at) {
	return kinds[e->kind].data == 16 ? (uint16_t) (*byteAt(e, at * 2) << 8 | *byteAt(e, at * 2 + 1)) : *byteAt(e, at);
}

static void put(struct Eeprom* e, unsigned at, uint16_t value) {
	if (kinds[e->kind].data == 16) {
		*byteAt(e, at * 2) = (uint8_t) (value >> 8);
		*byteAt(e, at * 2 + 1) = (uint8_t) value;
	} else {
		*byteAt(e, at) = (uint8_t) value;
	}
}

// A bit taken: acts once an instruction, or an instruction and its data, is whole
static void take(struct Eeprom* e, bool in, int32_t now) {
	unsigned const head = kinds[e->kind].head, addressBits = head - 2, dataBits = kinds[e->kind].data, cells = 1u << kinds[e->kind].cells;
	e->in = e->in << 1 | in;
	e->bits++;
	if (e->bits < head) {
		return;
	}
	unsigned const whole = e->bits > head ? e->in >> dataBits : e->in;
	unsigned const code = (e->bits > head && e->bits < head + dataBits ? 0 : whole) >> addressBits & 3, at = whole & (cells - 1);
	unsigned const more = whole >> (addressBits - 2) & 3;  // the four instructions with code 0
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
			if (e->kind == EEPROM_ER5911) {
				return;  // a write there: the data is still to come
			}
			if (e->writable) {
				put(e, at, 0xFFFF);
				e->busy = now + ERASE;
			}
			e->started = 0, e->over = 1;
			return;
		case 0:
			switch (more) {
			case 0: case 3:  // writing forbidden, allowed
				e->writable = more == 3;
				e->started = 0, e->over = 1;
				return;
			case 2:  // erase it all
				if (e->writable) {
					for (unsigned i = 0; i < cells; i++) {
						put(e, i, 0xFFFF);
					}
					e->busy = now + ALL;
				}
				e->started = 0, e->over = 1;
				return;
			default:
				if (e->kind == EEPROM_ER5911) {  // which has no such instruction
					e->started = 0, e->over = 1;
				}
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
			unsigned const cells = 1u << kinds[e->kind].cells;
			e->address = (uint16_t) ((e->address + 1u) & (cells - 1));
			e->out = cell(e, e->address);
			e->outBits = kinds[e->kind].data;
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
	e->kind = e->kind > EEPROM_56_WORDS ? EEPROM_BYTES : e->kind;
	e->address &= (uint16_t) ((1u << kinds[e->kind].cells) - 1);
	e->line = e->line != 0;
}
