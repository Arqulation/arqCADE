/* Copyright (c) Philip Bennett
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's tatsumi/tx1_m.cpp (BSD-3-Clause). */

// An SN74S516 multiplies and divides 16 bits. Which of its steps comes next is in a PROM of 512 words, that the 8086 enters or moves on by the address it
// reads or writes, and that goes on by itself until a word with its highest bit set.

#include "tx1parts.h"

enum { MULTIPLIES, TO_SHIFTER, SHIFTS, LOW_PART, TABLE, FROM_SHIFTER, FIRST_CLEAR, FIRST_SET };  // what a word of the PROM opens
enum { STOPS = 0x8000, IDLE = 0x4000, NO_HIGH = 0x80, NO_LOW = 0x40, WHOLE = 0x2000, ENTERS = 0x100, GOES_ON = 0x80, STEPS = 512 };

static uint16_t left(uint16_t v, unsigned by) {
	return (uint16_t) (v << by | v >> (16 - by));
}

static void work(struct Tx1Math* m, unsigned order) {
	static const uint8_t next[16][8] = {
		{ 4, 4, 4, 4, 5, 1, 1, 0 }, { 4, 4, 4, 4, 5, 5, 3, 0 }, { 15, 15, 15, 15, 15, 15, 15, 15 }, { 4, 4, 4, 4, 5, 5, 11, 0 },
		{ 8, 8, 8, 8, 8, 8, 8, 8 }, { 10, 10, 10, 10, 10, 10, 10, 10 }, { 15, 15, 15, 15, 15, 15, 15, 15 }, { 15, 15, 15, 15, 15, 15, 15, 15 },
		{ 4, 4, 4, 4, 5, 0, 1, 0 }, { 15, 15, 15, 15, 15, 15, 15, 15 }, { 4, 4, 4, 4, 4, 5, 1, 0 }, { 4, 4, 4, 4, 5, 5, 1, 0 },
		{ 15, 15, 15, 15, 15, 15, 15, 15 }, { 15, 15, 15, 15, 15, 15, 15, 15 }, { 15, 15, 15, 15, 15, 15, 15, 15 }, { 15, 15, 15, 15, 15, 15, 15, 15 },
	};
	uint32_t const product = (uint32_t) ((int32_t) m->x * m->y), before = (uint32_t) m->product;
	m->state = next[m->state & 15][order];
	if (m->state == 4) {
		uint32_t now = before;
		switch (m->steps) {
		case 0: case 0x60: now = product; break;
		case 2: case 0x62: case 0x6660: now = before + product; break;
		case 3: case 0x63: now = before - product; break;
		case 0x61: now = 0 - product; break;
		case 0x660: now = product + (before & 0xFFFF0000); break;
		case 0x661: case 0x662: now = (0 - product) + (before & 0xFFFF0000); break;
		}
		m->product = (int32_t) now, m->lower = 0, m->state = 8;
	} else if (m->state == 5) {
		int64_t z = 0, w = 0;
		if (!m->x) {
			z = w = 0xFFFF;
		} else if (m->steps == 4 || m->steps == 0x664) {
			z = (int32_t) ((int64_t) m->product / m->x), w = (int64_t) m->product % m->x;
		} else if (m->steps == 0x6664) {
			z = (uint16_t) before / m->x, w = (uint16_t) before % m->x;
		}
		if (m->x && z > 0xFFFF) {
			z |= 0xFF00;
		}
		m->product = (int32_t) ((uint32_t) (uint16_t) z << 16 | (uint16_t) w), m->lower = 0, m->state = 10;
	}
}

static void halfSet(struct Tx1Math* m, bool upper, uint16_t data) {
	m->product = (int32_t) (upper ? ((uint32_t) m->product & 0xFFFF) | (uint32_t) data << 16 : ((uint32_t) m->product & 0xFFFF0000) | data);
}

static uint16_t multiplier(struct Tx1Math* m, unsigned order, uint16_t data) {  // gives back what is on its bus after that
	unsigned const state = m->state;
	bool const fresh = state == 0 || state == 8 || state == 10;
	if (!fresh && state != 1 && state != 3 && state != 11) {
		return data;
	}
	m->steps = (fresh || (state == 1 && m->steps == 0x6666) ? 0 : m->steps << 4) | order;
	if (order < 4) {
		m->y = (int16_t) data;
	} else if (order == 7) {
		if (state == 11) {
			halfSet(m, true, 0);
		} else if (state != 1) {
			data = (uint16_t) ((uint32_t) m->product >> (m->lower ? 0 : 16));
			m->lower ^= 1;
		}
		if (!state) {
			return data;
		}
	} else if (fresh ? order == 6 || (order == 5 && !state) : false) {
		m->x = (int16_t) data;
	} else if (state == 1 && order == 6) {
		halfSet(m, true, data);
	} else if (state == 3 && order != 5) {
		halfSet(m, false, data);
	}
	work(m, order);
	return data;
}

static unsigned orderNow(const struct Tx1Math* m) {
	unsigned const order = m->now & 7;
	return order & 4 ? order : order | m->first;
}

static uint16_t tableNow(const struct Tx1Math* m, const struct Tx1Roms* r) {
	unsigned const high = m->now & WHOLE ? m->shifter & 0x700 : m->at << 3 & 0x700;
	return r->table[((m->now & 0x1C00) << 1 | (m->shifter & 0xFF) | high) & 0x3FFF];
}

static bool rounds(const struct Tx1Math* m) {              // the sine's table is used in parts, of which the shifter's bits tell
	unsigned const s = m->shifter;
	return !(s & 0x600) || (s & 0x480) == 0x480 || (s & 0x300) == 0x200 || (s & 0x180) == 0x100 || !(m->now & 0x200) || (m->now & 0x1C00);
}

static uint16_t chosen(const struct Tx1Math* m, const struct Tx1Roms* r, bool other) {
	unsigned const by = (m->now >> 8 & 2) | ((m->now >> 8 & 1 & other) ^ 1);
	return by == 0 ? m->latch : by == 1 ? tableNow(m, r) : by == 2 ? left(m->latch, 4) : left((uint16_t) (m->latch << 8 | m->latch >> 8), 3);
}

static void takes(struct Tx1Math* m, const struct Tx1Roms* r, unsigned opens, uint16_t data) {  // a product into the register behind it
	bool const high = !(m->now & NO_HIGH), low = !(m->now & NO_LOW);  // (by the PROM's names, which have them the other way round)
	uint16_t* const to = r->later ? &m->shifter : &m->latch;
	uint16_t mask = 0xFFFF;
	if (!(high && low)) {
		if (r->later) {
			mask = opens == LOW_PART ? low ? 0xFFF0 : 0x000F : low ? 0xF000 : 0x0FFF;
		} else if (opens == LOW_PART) {
			mask = low ? 0xFFE0 : 0x001F;
		} else {
			mask = low ? rounds(m) ? 0xF000 : 0xFFE0 : rounds(m) ? 0x0FFF : 0x001F;
		}
	}
	*to = (*to & (uint16_t) ~mask) | (data & mask);
}

static void go(struct Tx1Math* m, const struct Tx1Roms* r) {
	for (unsigned i = 0; i < STEPS; i++) {
		uint16_t const before = m->now, word = r->prom[m->at];
		bool const acts = !(word & IDLE) && ((before & IDLE) || (!(before & NO_HIGH) && !(word & NO_LOW)));
		unsigned const opens = word >> 3 & 7;
		m->now = word & 0x7FFF;
		if (opens == FIRST_CLEAR) {
			m->first = 0;
		}
		if (acts) {
			unsigned const order = orderNow(m);
			if (opens == TABLE) {
				multiplier(m, order, r->later ? tableNow(m, r) : chosen(m, r, rounds(m)));
			} else if (r->later && opens == FROM_SHIFTER) {
				m->shifter = multiplier(m, order, m->shifter);
			} else if ((m->now & (NO_HIGH | NO_LOW)) != (NO_HIGH | NO_LOW)) {
				takes(m, r, opens, multiplier(m, order, 0));
			} else if (opens == TO_SHIFTER) {
				m->shifter = multiplier(m, order, m->shifter);
			} else {
				multiplier(m, order, 0xFFFF);
			}
		}
		if (r->later && (m->now >> 8 & 3) == 1) {
			m->shifter = left(m->shifter, 12);
		} else if (r->later && (m->now >> 8 & 3) == 2) {
			m->shifter = left(m->shifter, 4);
		}
		if (word & STOPS) {
			break;
		}
		m->at = (m->at + 1) & (STEPS - 1);
	}
}

static void goOn(struct Tx1Math* m, const struct Tx1Roms* r) {
	m->at = (m->at + 1) & (STEPS - 1);
	go(m, r);
}

static void byAddress(struct Tx1Math* m, const struct Tx1Roms* r, unsigned offset) {
	if (offset & ENTERS) {
		m->at = offset << 2 & (STEPS - 1);
		go(m, r);
	} else if (offset & GOES_ON) {
		goOn(m, r);
	}
}

static void shifted(struct Tx1Math* m, const struct Tx1Roms* r) {  // by as many places as the number given has before its first 1
	unsigned by = m->given >> 11 & 7, n = 0;
	bool const down = by != 0;
	if (!down) {
		unsigned const s = m->given >> 7 & 15;
		by = ((s & 1) << 3 | (s & 2) << 1 | (s & 4) >> 1 | s >> 3) >> 1;
	}
	while (by) {
		by >>= 1, n++;
	}
	if (r->later) {
		m->shifter = n ? left(m->shifter, down ? 16 - n : n) : m->shifter;
	} else {
		m->shifter = (uint16_t) (down ? m->shifter >> n : m->shifter << n);
	}
}

uint16_t tx1MathRead(struct Tx1Math* m, const struct Tx1Roms* r, unsigned offset) {
	unsigned const opens = m->now >> 3 & 7;
	if (offset < 0x400) {
		m->result = multiplier(m, offset & 0x200 ? orderNow(m) : offset >> 1 & 7, m->result);
	} else if (offset < 0x800) {
		m->result = r->later ? m->shifter : 0xFFFF;
	} else if (offset >= 0xC00) {
		m->result = r->later ? tableNow(m, r) : chosen(m, r, opens != LOW_PART && rounds(m));
		if (r->later && opens == TO_SHIFTER) {
			m->shifter = m->result;
		}
		if (offset < 0xE00) {
			if (!r->later && opens == TO_SHIFTER) {
				m->shifter = m->result & 0x3FFF;
			} else if (!r->later && opens == SHIFTS) {
				m->shifter = m->result;
			}
			if (opens != FIRST_SET) {
				goOn(m, r);
				if (!r->later) {
					return m->result;
				}
			}
		}
	} else {
		m->result = opens != TO_SHIFTER ? 0xFFFF : r->later ? m->shifter : m->shifter & 0x3FFF;
	}
	byAddress(m, r, offset);
	return m->result;
}

void tx1MathWrite(struct Tx1Math* m, const struct Tx1Roms* r, unsigned offset, uint16_t data) {
	m->given = data;
	if (offset < 0x400) {
		m->given = multiplier(m, offset & 0x200 ? orderNow(m) : offset >> 1 & 7, m->given);
	} else if (offset < 0x800) {
		m->shifter = r->later ? data : data & 0x3FFF;
	} else if (offset < 0xC00) {
		if (!r->later || (m->now >> 8 & 3) == 3) {
			shifted(m, r);
		}
	} else if (!r->later) {
		m->latch = data;
	}
	byAddress(m, r, offset);
}

uint16_t tx1MathSees(struct Tx1Math* m, const struct Tx1Roms* r, uint32_t address) {
	unsigned const opens = m->now >> 3 & 7;
	m->given = address < 0x1000 ? r->ram[(address & (TX1_RAM - 1)) >> 1] : (uint16_t) (r->program[address] | r->program[address + 1] << 8);
	if (opens == FIRST_SET) {
		m->first = m->given >> 14 & 1;
	} else if (opens == MULTIPLIES) {
		m->given = multiplier(m, orderNow(m), m->given);
	} else if (opens == TO_SHIFTER) {
		m->shifter = m->given;
	} else if (opens == SHIFTS) {
		if (!r->later) {
			shifted(m, r);
			m->shifter &= 0x7FF;
		} else if ((m->now >> 8 & 3) == 3) {
			shifted(m, r);
		}
	}
	if (opens != FIRST_SET) {
		goOn(m, r);
	}
	return m->given;
}
