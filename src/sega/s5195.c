/* Copyright (c) Aaron Giles
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's sega/315_5195.cpp (BSD-3-Clause). */

#include "s5195.h"
#include "s16cipher.h"

#include <string.h>

static struct S5195Board* b;

static const uint32_t regionSizes[4] = { 0x10000, 0x20000, 0x80000, 0x200000 };

// The first of the areas that has an address, 0 before 7. A region whose size is more than what is in it repeats it.
static const struct S5195Area* areaAt(uint32_t address, bool write, uint32_t* at) {
	for (unsigned i = 0; b->fixed && i < S5195_AREAS; i++) {
		const struct S5195Area* const a = &b->areas[i];
		if (a->size && address >= a->first && address <= a->last) {
			*at = (address - a->first) & (a->size - 1);
			return *at < a->there ? a : NULL;
		}
	}
	for (unsigned i = 0; !b->fixed && i < S5195_AREAS; i++) {
		const struct S5195Area* const a = &b->areas[i];
		uint32_t const size = regionSizes[b->chip->map[0x10 + 2 * a->region] & 3], base = ((uint32_t) b->chip->map[0x11 + 2 * a->region] << 16) & ~(size - 1);
		if (!a->size || (address & ~(size - 1)) != base || (address & (size - 1) & a->half) != (a->at & (size - 1))) {
			continue;
		}
		uint32_t const rest = address & (size - 1) & (a->size - 1);
		if (!write && (a->writeOnly || rest >= a->there)) {
			continue;
		}
		*at = rest;
		return a;
	}
	return NULL;
}

void s5195Map(void) {
	for (uint32_t page = 0; page < ARC_68K_PAGES; page++) {
		uint32_t at = 0;
		const struct S5195Area* const r = areaAt(page << ARC_68K_PAGE, false, &at);
		b->bus->read[page] = r && r->read ? r->read + at : NULL;
		const struct S5195Area* const w = areaAt(page << ARC_68K_PAGE, true, &at);
		b->bus->write[page] = w && w == r && w->write ? w->write + at : NULL;
	}
	s16CipherMap();
}

void s5195Irq(int level) {
	b->chip->irq = (uint8_t) level;
	arc68kIrq(b->cpu, level);
}

static void taken(int level) {
	(void) level;
	s5195Irq(0);
}

static uint16_t busRead(uint32_t address, uint16_t mask) {
	uint32_t at;
	const struct S5195Area* const a = areaAt(address, false, &at);
	return a ? b->read(a, at, mask) : b->fixed ? b->nothing : s5195Read(address >> 1 & 31);
}

static void busWrite(uint32_t address, uint16_t data, uint16_t mask) {
	uint32_t at;
	const struct S5195Area* const a = areaAt(address, true, &at);
	if (a) {
		b->write(a, at, data, mask);
	} else if ((mask & 0xFF) && !b->fixed) {
		s5195Write(address >> 1 & 31, (uint8_t) data);
	}
}

uint16_t s5195Word(uint32_t address) {
	const uint8_t* const page = b->bus->read[address >> ARC_68K_PAGE];
	uint16_t data;
	if (!page) {
		return busRead(address, 0xFFFF);
	}
	memcpy(&data, page + (address & 0xFFE), 2);
	return data;
}

static void wordWrite(uint32_t address, uint16_t data) {
	uint8_t* const page = b->bus->write[address >> ARC_68K_PAGE];
	if (page) {
		memcpy(page + (address & 0xFFE), &data, 2);
	} else {
		busWrite(address, data, 0xFFFF);
	}
}

void s5195Write(unsigned n, uint8_t data) {
	uint8_t* const m = b->chip->map;
	uint8_t const old = m[n];
	m[n] = data;
	switch (n) {
	case 0x02:
		if (((old ^ data) & 3) && b->cpu->held != ((data & 3) == 3)) {
			b->cpu->held = !b->cpu->held;
			if (b->cpu->held) {
				arc68kStop();
			} else {
				s16CipherReset();
				arc68kReset(b->cpu, b->bus);
			}
		}
		break;
	case 0x03:
		b->sound(data);
		break;
	case 0x04:
		if ((data & 7) != 7) {
			s5195Irq(~data & 7);
		}
		break;
	case 0x05:
		// A word moved for whoever writes here, which is how a protection processor sees the 68000's memory
		if (data == 1) {
			wordWrite((uint32_t) m[0x0A] << 17 | (uint32_t) m[0x0B] << 9 | (uint32_t) m[0x0C] << 1, (uint16_t) (m[0] << 8 | m[1]));
		} else if (data == 2) {
			uint16_t const word = s5195Word((uint32_t) m[0x07] << 17 | (uint32_t) m[0x08] << 9 | (uint32_t) m[0x09] << 1);
			m[0] = (uint8_t) (word >> 8), m[1] = (uint8_t) word;
		}
		break;
	default:
		if (n >= 0x10 && old != data) {
			s5195Map();
		}
		break;
	}
}

uint16_t s5195Read(unsigned n) {
	switch (n) {
	case 0: case 1:
		return b->chip->map[n];
	case 2:
		return (b->chip->map[2] & 3) == 3 ? 0x00 : 0x0F;
	case 3:
		if (b->heard) {
			b->heard();
		}
		return b->chip->fromSound;
	default:
		return b->cpu->bus;  // nothing answers
	}
}

void s5195Load(struct S5195Board* board) {
	b = board;
	b->bus->readOther = busRead, b->bus->writeOther = busWrite, b->bus->acknowledge = taken;
}
