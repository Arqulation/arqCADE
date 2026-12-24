/* Copyright (c) Tony La Porta
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's devices/cpu/pic16c5x/pic16c5x.cpp (BSD-3-Clause), and Microchip's data sheet of the PIC16C5X. */

#include "pic16c5x.h"

#include <string.h>

enum { CARRY = 0x01, DIGIT = 0x02, ZERO = 0x04, POWERED = 0x08, IN_TIME = 0x10, PAGES = 0xE0 };  // the status register: C, DC, Z, /PD, /TO, PA
enum { RATE = 0x07, FOR_WATCHDOG = 0x08, FALLING = 0x10, FROM_PIN = 0x20, OPTIONS = 0x3F };    // the option register
enum { INDIRECT, TIMER, COUNTER, STATUS, SELECT, PORT_A, PORT_B, PORT_C, OWN };                // the registers before the RAM
enum { TIMER_WAITS = 2 };

// The place in the four banks that an address stands for: the lower half of each is the same
static unsigned place(const struct Pic16c5xBus* b, unsigned at) {
	at &= b->banked ? 0x7F : 0x1F;
	return at & 0x10 ? at : at & 0x0F;
}

static uint8_t portGet(const struct Pic16c5x* p, const struct Pic16c5xBus* b, unsigned port) {
	uint8_t const pins = p->inputs[port], data = pins ? (uint8_t) (((b->in ? b->in(port) : 0xFF) & pins) | (p->latch[port] & ~pins)) : p->latch[port];
	return port ? data : data & 0x0F;
}

static void portPut(const struct Pic16c5x* p, const struct Pic16c5xBus* b, unsigned port) {
	uint8_t const driven = (uint8_t) (~p->inputs[port] & (port ? 0xFF : 0x0F));
	if (b->out) {
		b->out(port, p->latch[port] & driven, driven);
	}
}

static uint8_t get(const struct Pic16c5x* p, const struct Pic16c5xBus* b, unsigned at) {
	at = place(b, at ? at | (p->select & 0x60) : p->select);
	switch (at) {
	case INDIRECT:
		return 0;
	case TIMER:
		return p->timer;
	case COUNTER:
		return (uint8_t) p->pc;
	case STATUS:
		return p->status;
	case SELECT:
		return p->select | (b->banked ? 0x80 : 0xE0);
	case PORT_A: case PORT_B:
		return portGet(p, b, at - PORT_A);
	case PORT_C:
		return b->three ? portGet(p, b, 2) : p->ram[at];
	default:
		return p->ram[at];
	}
}

// Returns the cycles that it takes longer
static unsigned put(struct Pic16c5x* p, const struct Pic16c5xBus* b, unsigned at, uint8_t data) {
	at = place(b, at ? at | (p->select & 0x60) : p->select);
	switch (at) {
	case INDIRECT:
		return 0;
	case TIMER:
		p->timer = data, p->waits = TIMER_WAITS;
		p->divided = p->option & FOR_WATCHDOG ? p->divided : 0;
		return 0;
	case COUNTER:
		p->pc = (uint16_t) (((p->status & PAGES) << 4 | data) & b->mask);
		return 1;
	case STATUS:
		p->status = (uint8_t) ((p->status & (POWERED | IN_TIME)) | (data & ~(POWERED | IN_TIME)));
		return 0;
	case SELECT:
		p->select = data;
		return 0;
	case PORT_A: case PORT_B: case PORT_C:
		if (at < PORT_C || b->three) {
			p->latch[at - PORT_A] = data;
			portPut(p, b, at - PORT_A);
			return 0;
		}
		// fall through
	default:
		p->ram[at] = data;
		return 0;
	}
}

static void flag(struct Pic16c5x* p, uint8_t which, bool on) {
	p->status = (uint8_t) (on ? p->status | which : p->status & ~which);
}

static unsigned skip(struct Pic16c5x* p, const struct Pic16c5xBus* b, bool on) {
	p->pc = (p->pc + on) & b->mask;
	return on;
}

// Those of a register and W; the result goes to one of them. The flags are set last: they win if it went to the status register.
static unsigned register_(struct Pic16c5x* p, const struct Pic16c5xBus* b, unsigned op) {
	unsigned const at = op & 31;
	uint8_t const x = get(p, b, at);
	unsigned result, longer = 0;
	uint8_t const carry = p->status & CARRY;
	switch (op >> 6) {
	case 0x2:
		result = x - p->w;
		break;
	case 0x3: case 0xB:
		result = x - 1u;
		break;
	case 0x4:
		result = x | p->w;
		break;
	case 0x5:
		result = x & p->w;
		break;
	case 0x6:
		result = x ^ p->w;
		break;
	case 0x7:
		result = x + p->w;
		break;
	case 0x8:
		result = x;
		break;
	case 0x9:
		result = ~x;
		break;
	case 0xA: case 0xF:
		result = x + 1u;
		break;
	case 0xC:
		result = x >> 1 | carry << 7;
		break;
	case 0xD:
		result = x << 1 | carry;
		break;
	default:
		result = x << 4 | x >> 4;
		break;
	}
	uint8_t const y = (uint8_t) result, w = p->w;
	if (op & 0x20) {
		longer = put(p, b, at, y);
	} else {
		p->w = y;
	}
	switch (op >> 6) {
	case 0x2:
		flag(p, ZERO, !y), flag(p, CARRY, x >= w), flag(p, DIGIT, (x & 15) >= (w & 15));
		return longer;
	case 0x7:
		flag(p, ZERO, !y), flag(p, CARRY, result >> 8), flag(p, DIGIT, (x & 15) + (w & 15) > 15);
		return longer;
	case 0xB: case 0xF:
		return longer + skip(p, b, !y);
	case 0xC:
		flag(p, CARRY, x & 1);
		return longer;
	case 0xD:
		flag(p, CARRY, x >> 7);
		return longer;
	case 0xE:
		return longer;
	default:
		flag(p, ZERO, !y);
		return longer;
	}
}

static unsigned small(struct Pic16c5x* p, const struct Pic16c5xBus* b, unsigned op) {
	switch (op) {
	case 0x02:
		p->option = p->w & OPTIONS;
		return 0;
	case 0x03:
	case 0x04:
		p->watched = 0, p->divided = p->option & FOR_WATCHDOG ? 0 : p->divided;
		p->asleep = op == 0x03;
		flag(p, IN_TIME, true), flag(p, POWERED, !p->asleep);
		return 0;
	case 0x05: case 0x06: case 0x07:
		if (op < 0x07 || b->three) {
			p->inputs[op - 5] = p->w;
			portPut(p, b, op - 5);
		}
		return 0;
	default:
		if (op >> 5 == 1) {
			return put(p, b, op & 31, p->w);
		} else if (op >> 5 == 3) {
			unsigned const longer = put(p, b, op & 31, 0);
			flag(p, ZERO, true);
			return longer;
		} else if (op == 0x40) {
			p->w = 0;
			flag(p, ZERO, true);
		}
		return 0;
	}
}

static unsigned step(struct Pic16c5x* p, const struct Pic16c5xBus* b) {
	unsigned const op = b->program[p->pc & b->mask] & 0xFFF, page = (p->status & PAGES) << 4u, bit = 1u << (op >> 5 & 7);
	p->pc = (p->pc + 1) & b->mask;
	switch (op >> 8) {
	case 0x0:
		return 1 + (op >> 6 < 2 ? small(p, b, op) : register_(p, b, op));
	case 0x1: case 0x2: case 0x3:
		return 1 + register_(p, b, op);
	case 0x4:
		return 1 + put(p, b, op & 31, (uint8_t) (get(p, b, op & 31) & ~bit));
	case 0x5:
		return 1 + put(p, b, op & 31, (uint8_t) (get(p, b, op & 31) | bit));
	case 0x6:
		return 1 + skip(p, b, !(get(p, b, op & 31) & bit));
	case 0x7:
		return 1 + skip(p, b, get(p, b, op & 31) & bit);
	case 0x8:
		p->w = (uint8_t) op;
		p->pc = p->stack[1] & b->mask, p->stack[1] = p->stack[0];
		return 2;
	case 0x9:
		p->stack[0] = p->stack[1], p->stack[1] = p->pc;
		p->pc = (uint16_t) ((page | (op & 0xFF)) & b->mask);
		return 2;
	case 0xA: case 0xB:
		p->pc = (uint16_t) ((page | (op & 0x1FF)) & b->mask);
		return 2;
	case 0xC:
		p->w = (uint8_t) op;
		return 1;
	default:
		p->w = (uint8_t) (op >> 8 == 0xD ? p->w | op : op >> 8 == 0xE ? p->w & op : p->w ^ op);
		flag(p, ZERO, !p->w);
		return 1;
	}
}

static void count(struct Pic16c5x* p, unsigned cycles) {
	unsigned const waits = p->waits < cycles ? p->waits : cycles;
	p->waits = (uint8_t) (p->waits - waits), cycles -= waits;
	if (!(p->option & FOR_WATCHDOG)) {
		unsigned const all = p->divided + cycles, by = (p->option & RATE) + 1u;
		p->divided = (uint16_t) (all & ((1u << by) - 1)), cycles = all >> by;
	}
	p->timer = (uint8_t) (p->timer + cycles);
}

void pic16c5xReset(struct Pic16c5x* p, const struct Pic16c5xBus* b) {
	p->pc = b->mask;               // (its first instruction is the last word of the program)
	p->option = OPTIONS;
	p->status &= (uint8_t) ~PAGES;
	p->divided = 0, p->waits = 0, p->watched = 0, p->asleep = 0;
	for (unsigned i = 0; i < 3; i++) {
		p->inputs[i] = 0xFF;
		if (i < 2 || b->three) {
			portPut(p, b, i);
		}
	}
}

void pic16c5xPower(struct Pic16c5x* p, const struct Pic16c5xBus* b) {
	memset(p, 0, sizeof(*p));
	p->status = POWERED | IN_TIME;
	pic16c5xReset(p, b);
}

static void watch(struct Pic16c5x* p, const struct Pic16c5xBus* b, unsigned cycles) {
	p->watched += cycles;
	if (p->watched < b->watchdog) {
		return;
	}
	p->watched -= b->watchdog;
	if (p->option & FOR_WATCHDOG && ++p->divided < 1u << (p->option & RATE)) {
		return;
	}
	pic16c5xReset(p, b);
	flag(p, IN_TIME, false);
}

void pic16c5xRun(struct Pic16c5x* p, const struct Pic16c5xBus* b, int64_t until) {
	if (p->held || (p->asleep && !b->watchdog)) {
		p->clock = p->clock > until ? p->clock : until;
		return;
	}
	for (p->stops = 0; p->clock < until && !p->stops;) {
		unsigned cycles = 1;
		if (!p->asleep) {
			cycles = step(p, b);
			if (!(p->option & FROM_PIN)) {
				count(p, cycles);
			}
		}
		p->clock += cycles;
		if (b->watchdog) {
			watch(p, b, cycles);
		}
	}
}

void pic16c5xPin(struct Pic16c5x* p, bool high) {
	if (p->option & FROM_PIN && !p->asleep && high != p->pin && high != !!(p->option & FALLING)) {
		count(p, 1);
	}
	p->pin = high;
}

void pic16c5xLoaded(struct Pic16c5x* p) {
	p->clock = p->clock < -100000000 || p->clock > 100000000 ? 0 : p->clock;
	p->option &= OPTIONS, p->pin &= 1, p->asleep &= 1, p->held &= 1, p->stops = 0;
	p->waits = p->waits > TIMER_WAITS ? 0 : p->waits;
}
