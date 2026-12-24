/* Copyright (c) Ernesto Corvi
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After MAME's cpu/mb88xx/mb88xx.cpp (BSD-3-Clause). */

#include "mb88xx.h"

#include <string.h>

enum { BY_SERIAL = 1, BY_TIMER = 2, BY_LINE = 4, SERIAL = 0x30, SERIAL_ON = 0x20, COUNTS = 0x40, TIMER_ON = 0x80, TIMER_PART = 32, SIXTY_FOUR = 0x3F, PAGES = 0x7C0 };
enum { KEPT_JUMPS = 0x2000, KEPT_ZERO = 0x4000, KEPT_CARRY = 0x8000 };

static struct Mb88* c;
static int64_t until_;
static const struct Mb88Bus* b;

static uint8_t fetch(void) {
	uint8_t const data = b->program[c->pc & b->mask];
	c->pc = (c->pc + 1) & 0x7FF;
	return data;
}

static uint8_t* cell(void) {
	return &c->ram[(c->x << 4 | c->y) & (MB88_RAM - 1)];
}

static uint8_t portIn(unsigned port) {
	return b->in ? b->in(port) & 15 : 0;
}

static void portOut(unsigned port, uint8_t data) {
	if (b->out) {
		b->out(port, data & 15);
	}
}

// What a result of five bits leaves: the fifth forbids the next jump
static uint8_t fits(unsigned value) {
	c->jumps = !(value & 0x10);
	return value & 15;
}

static uint8_t fitsZero(unsigned value) {
	uint8_t const four = fits(value);
	c->zero = four == 0;
	return four;
}

static uint8_t carries(unsigned value) {
	uint8_t const four = fits(value);
	c->carry = !c->jumps;
	return four;
}

static uint8_t seen(uint8_t value) {           // one that is moved
	c->zero = value == 0, c->jumps = 1;
	return value;
}

static void compared(unsigned value) {         // equal ones forbid the next jump
	c->carry = value >> 4 & 1;
	c->zero = (value & 15) == 0, c->jumps = !c->zero;
}

static uint8_t exchanged(uint8_t* with, uint8_t value) {
	uint8_t const was = *with;
	*with = value;
	return seen(was);
}

static void call(uint16_t to, uint16_t flags) {
	c->stack[c->depth] = c->pc | flags;
	c->depth = (c->depth + 1) & 3;
	c->pc = to;
}

static uint16_t back(void) {
	c->depth = (c->depth - 1) & 3;
	c->pc = c->stack[c->depth] & 0x7FF;
	return c->stack[c->depth];
}

static void timerOn(struct Mb88* chip) {
	chip->low = (chip->low + 1) & 15;
	chip->high = (chip->high + !chip->low) & 15;
	if (!chip->low && !chip->high) {
		chip->over = 1, chip->asked |= BY_TIMER;
	}
}

static void pass(unsigned cycles) {
	c->clock += cycles;
	if (c->on & TIMER_ON) {
		c->before = (uint8_t) (c->before + cycles);
		if (c->before >= TIMER_PART) {
			c->before -= TIMER_PART;
			timerOn(c);
		}
	}
	for (unsigned i = 0; i < cycles && (c->on & SERIAL) == SERIAL_ON && !c->full; i++) {
		c->serial = (uint8_t) (c->serial >> 1 | (b->serial && b->serial() ? 8 : 0));
		if (++c->counted >= 4) {
			c->full = 1, c->asked |= BY_SERIAL;
		}
	}
	uint8_t const asked = c->asked & c->on;
	if (!c->busy && asked) {
		c->busy = 1, c->asked = 0;
		call(asked & BY_LINE ? 2 : asked & BY_TIMER ? 4 : 6, (uint16_t) ((c->carry ? KEPT_CARRY : 0) | (c->zero ? KEPT_ZERO : 0) | (c->jumps ? KEPT_JUMPS : 0)));
		c->jumps = 1;
		pass(3);
	}
}

static unsigned upper(uint8_t opcode) {        // from 20 on; says how many cycles
	uint8_t const bit = (uint8_t) (1 << (opcode & 3)), four = opcode & 15;
	switch (opcode >> 2) {
	case 0x30 >> 2: *cell() |= bit; break;
	case 0x34 >> 2: *cell() &= (uint8_t) ~bit; break;
	case 0x38 >> 2: c->jumps = !(*cell() & bit); return 1;
	case 0x40 >> 2: portOut(0, portIn(0) | bit); break;
	case 0x44 >> 2: portOut(0, portIn(0) & (uint8_t) ~bit); break;
	case 0x48 >> 2: c->jumps = !(portIn(2) & bit); return 1;
	case 0x4C >> 2: c->jumps = !(c->a & bit); return 1;
	case 0x50 >> 2: c->a = exchanged(&c->ram[opcode & 3], c->a); break;
	case 0x54 >> 2: c->y = exchanged(&c->ram[4 + (opcode & 3)], c->y); break;
	case 0x58 >> 2: case 0x5C >> 2: c->x = seen(opcode & 7); break;
	case 0x60 >> 2: case 0x64 >> 2: case 0x68 >> 2: case 0x6C >> 2: {
		uint16_t const to = (uint16_t) ((opcode & 7) << 8 | fetch());
		if (c->jumps && opcode & 8) {
			c->pc = to;
		} else if (c->jumps) {
			call(to, 0);
		}
		c->jumps = 1;
		return 2;
	}
	default:
		switch (opcode >> 4) {
		case 7: c->a = carries(four + c->a), c->zero = c->a == 0; return 1;
		case 8: c->y = seen(four); break;
		case 9: c->a = seen(four); break;
		case 0xA: compared((unsigned) (four - c->y)); return 1;
		case 0xB: compared((unsigned) (four - c->a)); return 1;
		default:
			c->pc = c->jumps ? (c->pc & PAGES) | (opcode & SIXTY_FOUR) : c->pc;
			break;
		}
		break;
	}
	c->jumps = 1;
	return 1;
}

static void one(void) {
	uint8_t const opcode = fetch();
	unsigned cycles = 1;
	uint8_t* const m = cell();
	uint8_t const yBit = (uint8_t) (1 << (c->y & 3));
	uint16_t kept;
	switch (opcode) {
	case 0x00: c->jumps = 1; break;
	case 0x01:                                 // half of the eight lines
		c->o = c->carry ? (uint8_t) ((c->o & 0x0F) | c->a << 4) : (c->o & 0xF0) | c->a;
		if (b->o) {
			b->o(c->o, c->carry);
		}
		c->jumps = 1;
		break;
	case 0x02:
		if (b->p) {
			b->p(c->a);
		}
		c->jumps = 1;
		break;
	case 0x03: portOut(c->y & 3, c->a), c->jumps = 1; break;
	case 0x04: c->y = c->a, c->jumps = 1; break;
	case 0x05: c->high = c->a, c->jumps = 1; break;
	case 0x06: c->low = c->a, c->jumps = 1; break;
	case 0x07: c->serial = c->a, c->jumps = 1; break;
	case 0x08: c->y = fitsZero(c->y + 1u); break;
	case 0x09: *m = fitsZero(*m + 1u); break;
	case 0x0A: *m = c->a, c->y = fitsZero(c->y + 1u); break;
	case 0x0B: c->a = exchanged(m, c->a); break;
	case 0x0C: c->a = carries((unsigned) c->a << 1 | c->carry), c->zero = c->a == 0; break;
	case 0x0D: c->a = seen(*m); break;
	case 0x0E: c->a = carries((unsigned) *m + c->a + c->carry), c->zero = c->a == 0; break;
	case 0x0F: c->a &= *m, c->zero = c->a == 0, c->jumps = !c->zero; break;
	case 0x10: c->a = carries(c->carry || c->a > 9 ? c->a + 6u : c->a); break;
	case 0x11: c->a = carries(c->carry || c->a > 9 ? c->a + 10u : c->a); break;
	case 0x12: c->a = seen(b->k ? b->k() & 15 : 0); break;
	case 0x13: c->a = seen(portIn(c->y & 3)); break;
	case 0x14: c->a = seen(c->y); break;
	case 0x15: c->a = seen(c->high); break;
	case 0x16: c->a = seen(c->low); break;
	case 0x17: c->a = seen(c->serial); break;
	case 0x18: c->y = fits(c->y - 1u); break;
	case 0x19: *m = fitsZero(*m - 1u); break;
	case 0x1A: *m = c->a, c->y = fitsZero(c->y - 1u); break;
	case 0x1B: kept = c->x, c->x = c->a & 7, c->a = seen((uint8_t) kept); break;
	case 0x1C: {
		uint8_t const all = (uint8_t) (c->a | c->carry << 4);
		c->jumps = !(all & 1), c->carry = all & 1;
		c->a = all >> 1, c->zero = c->a == 0;
		break;
	}
	case 0x1D: *m = c->a, c->jumps = 1; break;
	case 0x1E: c->a = carries((unsigned) *m - c->a - c->carry), c->zero = c->a == 0; break;
	case 0x1F: c->a |= *m, c->zero = c->a == 0, c->jumps = !c->zero; break;
	case 0x20: portOut(c->y >> 2, portIn(c->y >> 2) | yBit), c->jumps = 1; break;
	case 0x21: c->carry = 1, c->jumps = 1; break;
	case 0x22: portOut(c->y >> 2, portIn(c->y >> 2) & (uint8_t) ~yBit), c->jumps = 1; break;
	case 0x23: c->carry = 0, c->jumps = 1; break;
	case 0x24: c->jumps = !(portIn(c->y >> 2) & yBit); break;
	case 0x25: c->jumps = !c->line; break;
	case 0x26: c->jumps = !c->over, c->over = 0; break;
	case 0x27: c->jumps = !c->full, c->counted = c->full ? 0 : c->counted, c->full = 0; break;
	case 0x28: c->jumps = !c->carry; break;
	case 0x29: c->jumps = !c->zero; break;
	case 0x2A: *m = seen(c->serial); break;
	case 0x2B: c->serial = seen(*m); break;
	case 0x2C: back(), c->jumps = 1; break;
	case 0x2D: c->a = -c->a & 15, c->jumps = c->a != 0; break;
	case 0x2E: compared((unsigned) *m - c->a); break;
	case 0x2F: c->a ^= *m, c->zero = c->a == 0, c->jumps = !c->zero; break;
	case 0x3C:
		c->busy = 0;
		kept = back();
		c->jumps = (kept & KEPT_JUMPS) != 0, c->zero = (kept & KEPT_ZERO) != 0, c->carry = (kept & KEPT_CARRY) != 0;
		break;
	case 0x3D: c->pc = (uint16_t) ((b->program[c->pc & b->mask] & 0x1F) << 6 | c->a << 2), c->jumps = 1, cycles = 2; break;
	case 0x3E: c->on |= fetch(), c->jumps = 1, cycles = 2; break;
	case 0x3F: c->on &= (uint8_t) ~fetch(), c->jumps = 1, cycles = 2; break;
	default: cycles = upper(opcode); break;
	}
	pass(cycles);
}

void mb88Run(struct Mb88* chip, const struct Mb88Bus* bus, int64_t until) {
	struct Mb88* const outer = c;              // (a port may let another of them run)
	const struct Mb88Bus* const outerBus = b;
	int64_t const outerUntil = until_;
	c = chip, b = bus, until_ = until;
	while (c->clock < until_ && !c->held) {
		one();
	}
	c->clock = c->clock < until_ ? until_ : c->clock;
	c = outer, b = outerBus, until_ = outerUntil;
}

void mb88Stop(void) {
	until_ = c->clock;
}

void mb88Irq(struct Mb88* chip, bool on) {
	if (on && !chip->line && chip->on & BY_LINE) {
		chip->asked |= BY_LINE;
	}
	chip->line = on;
}

void mb88Count(struct Mb88* chip, bool on) {
	if (chip->count && !on && chip->on & COUNTS) {
		timerOn(chip);
	}
	chip->count = on;
}

void mb88Reset(struct Mb88* chip) {
	chip->pc = 0, chip->depth = 0;
	memset(chip->stack, 0, sizeof(chip->stack));
	chip->a = chip->x = chip->y = 0;
	chip->jumps = 1, chip->zero = chip->carry = chip->over = chip->full = 0;
	chip->on = chip->asked = chip->busy = 0;
	chip->high = chip->low = chip->before = 0, chip->serial = chip->counted = 0;
}

void mb88Power(struct Mb88* chip) {
	memset(chip, 0, sizeof(*chip));
	chip->jumps = 1;
}

void mb88Loaded(struct Mb88* chip) {
	for (unsigned i = 0; i < MB88_RAM; i++) {
		chip->ram[i] &= 15;
	}
	chip->pc &= 0x7FF, chip->depth &= 3, chip->a &= 15, chip->x &= 7, chip->y &= 15;
	chip->jumps &= 1, chip->zero &= 1, chip->carry &= 1, chip->over &= 1, chip->full &= 1, chip->busy &= 1, chip->line &= 1;
	chip->high &= 15, chip->low &= 15, chip->before %= TIMER_PART, chip->serial &= 15, chip->counted = chip->counted > 4 ? 0 : chip->counted, chip->count &= 1;
}
