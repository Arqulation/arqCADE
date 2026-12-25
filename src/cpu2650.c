/* Copyright (c) Juergen Buchmueller
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After Signetics' manual of the 2650, and MAME's cpu/s2650/s2650.cpp (BSD-3-Clause) for the timing. */

#include "cpu2650.h"

#include <stddef.h>
#include <string.h>

enum { WITHIN = 0x1FFF, PAGE = 0x6000, SPACE = 0x7FFF };
enum { INDIRECT = 0x80, FAR = 6 };                                         // the bit of an address, and the clocks it costs
enum { CARRY = 1, UNSIGNED = 2, OVERFLOWS = 4, WITH_CARRY = 8, SECOND = 0x10, DIGIT = 0x20, CONDITION = 0xC0, PLUS = 0x40, MINUS = 0x80 };
enum { DEPTH = 7, UNUSED = 0x18, INHIBIT = 0x20, FLAG = 0x40, SENSE = 0x80 };
enum { ALWAYS = 3 };

static inline uint8_t load(const struct Arc2650Bus* b, uint16_t at) {
	const uint8_t* const page = b->read[at >> 8];
	return page ? page[at & 0xFF] : b->readOther ? b->readOther(at) : 0xFF;
}

static inline void store(const struct Arc2650Bus* b, uint16_t at, uint8_t data) {
	uint8_t* const page = b->write[at >> 8];
	if (page) {
		page[at & 0xFF] = data;
	} else if (b->writeOther) {
		b->writeOther(at, data);
	}
}

static inline uint16_t onward(uint16_t at, unsigned by) {  // it goes round within a page
	return (uint16_t) ((at & PAGE) | ((at + by) & WITHIN));
}

static inline uint8_t next(struct Arc2650* p, const struct Arc2650Bus* b) {
	uint16_t const at = p->pc;
	p->pc = onward(at, 1);
	return load(b, at);
}

static inline uint8_t* reg(struct Arc2650* p, unsigned n) {
	return &p->r[n && (p->lower & SECOND) ? n + 3 : n];
}

static inline void condition(struct Arc2650* p, uint8_t v) {
	p->lower = (uint8_t) ((p->lower & ~CONDITION) | (v & 0x80 ? MINUS : v ? PLUS : 0));
}

static void upperSet(struct Arc2650* p, const struct Arc2650Bus* b, uint8_t to) {
	uint8_t const changed = p->upper ^ to;
	p->upper = to & (uint8_t) ~(UNUSED | SENSE);
	if ((changed & FLAG) && b->flag) {
		b->flag(to & FLAG);
	}
}

static uint8_t upper(const struct Arc2650* p, const struct Arc2650Bus* b) {
	return (uint8_t) (p->upper | (b->sense && b->sense() ? SENSE : 0));
}

// --- Addresses ---

static uint16_t through(struct Arc2650* p, const struct Arc2650Bus* b, uint16_t at) {
	p->clock += FAR;
	uint8_t const high = load(b, at);
	return (uint16_t) ((high << 8 | load(b, onward(at, 1))) & SPACE);
}

static uint16_t nearBy(struct Arc2650* p, const struct Arc2650Bus* b, uint16_t from, uint8_t how) {  // 64 bytes to and fro
	uint16_t const at = onward(from, (how & 0x7Fu) ^ 0x40u) - 0x40u;
	uint16_t const place = (uint16_t) ((from & PAGE) | (at & WITHIN));
	return how & INDIRECT ? through(p, b, place) : place;
}

static uint16_t relative(struct Arc2650* p, const struct Arc2650Bus* b) {
	uint8_t const how = next(p, b);
	return nearBy(p, b, p->pc, how);
}

// Within the page, and perhaps with an index, which can count up or down first: then it is R0 that is worked on.
static uint16_t absolute(struct Arc2650* p, const struct Arc2650Bus* b, unsigned* which) {
	uint8_t const high = next(p, b);
	uint16_t at = (uint16_t) ((p->pc & PAGE) | ((high << 8 | next(p, b)) & WITHIN));
	at = high & INDIRECT ? through(p, b, at) : at;
	if (high & 0x60) {
		uint8_t* const index = reg(p, *which);
		*index += (high & 0x60) == 0x20 ? 1 : (high & 0x60) == 0x40 ? 0xFF : 0;
		at = onward(at, *index);
		*which = 0;
	}
	return at;
}

static uint16_t anywhere(struct Arc2650* p, const struct Arc2650Bus* b) {  // where a branch goes
	uint8_t const high = next(p, b);
	uint16_t const at = (uint16_t) ((high << 8 | next(p, b)) & SPACE);
	return high & INDIRECT ? through(p, b, at) : at;
}

static void call(struct Arc2650* p, uint16_t to) {
	p->upper = (uint8_t) ((p->upper & ~DEPTH) | ((p->upper + 1) & DEPTH));
	p->stack[p->upper & DEPTH] = p->pc;
	p->pc = to;
}

static void back(struct Arc2650* p) {
	p->pc = p->stack[p->upper & DEPTH] & SPACE;
	p->upper = (uint8_t) ((p->upper & ~DEPTH) | ((p->upper - 1) & DEPTH));
}

// --- What it works out ---

static uint8_t sum(struct Arc2650* p, uint8_t a, uint8_t v, unsigned carry) {
	unsigned const all = a + v + carry;
	uint8_t const to = (uint8_t) all;
	p->lower = (uint8_t) ((p->lower & ~(CARRY | OVERFLOWS | DIGIT)) | all >> 8 | ((a ^ v ^ all) & 0x10) << 1
		| ((a ^ all) & (v ^ all) & 0x80 ? OVERFLOWS : 0));
	return to;
}

static void compare(struct Arc2650* p, uint8_t a, uint8_t v) {
	int const difference = p->lower & UNSIGNED ? a - v : (int8_t) a - (int8_t) v;
	p->lower = (uint8_t) ((p->lower & ~CONDITION) | (difference < 0 ? MINUS : difference ? PLUS : 0));
}

static void rotate(struct Arc2650* p, uint8_t* r, bool left) {
	uint8_t const was = *r;
	unsigned const out = left ? was >> 7 : was & 1;
	unsigned const in = p->lower & WITH_CARRY ? p->lower & CARRY : out;
	*r = (uint8_t) (left ? was << 1 | in : was >> 1 | in << 7);
	if (p->lower & WITH_CARRY) {
		p->lower = (uint8_t) ((p->lower & ~(CARRY | DIGIT)) | out | (*r & DIGIT));
	}
	condition(p, *r);
	p->lower = (uint8_t) ((p->lower & ~OVERFLOWS) | ((*r ^ was) & 0x80 ? OVERFLOWS : 0));
}

static void adjust(struct Arc2650* p, uint8_t* r) {  // DAR: after a subtraction, or after an addition of numbers 66 too large
	*r += p->lower & CARRY ? 0 : 0xA0;
	*r = p->lower & DIGIT ? *r : (uint8_t) ((*r & 0xF0) | ((*r + 0x0A) & 0x0F));
}

static void tests(struct Arc2650* p, uint8_t v, uint8_t bits) {  // whether all of them are set
	p->lower = (uint8_t) ((p->lower & ~CONDITION) | ((v & bits) != bits ? MINUS : 0));
}

enum { LOD, EOR, AND, IOR, ADD, SUB, STR, COM };

static void calculate(struct Arc2650* p, unsigned how, uint8_t* r, uint8_t v) {
	unsigned const carry = p->lower & CARRY, uses = p->lower & WITH_CARRY;
	switch (how) {
	case LOD: *r = v; break;
	case EOR: *r ^= v; break;
	case AND: *r &= v; break;
	case IOR: *r |= v; break;
	case ADD: *r = sum(p, *r, v, uses ? carry : 0); break;
	case SUB: *r = sum(p, *r, (uint8_t) ~v, uses ? carry : 1); break;  // (its carry is one when nothing was borrowed)
	default:
		compare(p, *r, v);
		return;
	}
	condition(p, *r);
}

// The instructions of which bit 4 is 0: `how` with a register, or with R0 and a register, by what bits 2 and 3 say.
static void data(struct Arc2650* p, const struct Arc2650Bus* b, uint8_t op) {
	unsigned const how = op >> 5;
	unsigned which = op & 3;
	switch (op >> 2 & 3) {
	case 0:
		p->clock += 6;
		if (op == 0x40) {
			p->halted = 1;
		} else if (how == STR) {     // (with R0 it does nothing, and is the NOP)
			*reg(p, which) = p->r[0];
			if (which) {
				condition(p, p->r[0]);
			}
		} else {
			calculate(p, how, &p->r[0], *reg(p, which));
		}
		break;
	case 1:
		p->clock += 6;
		if (how != STR) {
			uint8_t const v = next(p, b);
			calculate(p, how, reg(p, which), v);
		}
		break;
	case 2: {
		p->clock += 9;
		uint16_t const at = relative(p, b);
		if (how == STR) {
			store(b, at, *reg(p, which));
		} else {
			calculate(p, how, reg(p, which), load(b, at));
		}
		break;
	}
	default: {
		p->clock += 12;
		uint16_t const at = absolute(p, b, &which);
		if (how == STR) {
			store(b, at, *reg(p, which));
		} else {
			calculate(p, how, reg(p, which), load(b, at));
		}
		break;
	}
	}
}

// --- The others ---

static void branch(struct Arc2650* p, const struct Arc2650Bus* b, uint8_t op) {
	unsigned const how = op >> 5, which = op & 3;
	bool const far = op & 4, calls = how == 1 || how == 3 || how == 5;
	uint8_t* const r = reg(p, which);
	bool goes;
	p->clock += 9;
	if (how >= 4 && how <= 5 && which == ALWAYS) {  // from address 0, or from an address and R3 on
		uint16_t const to = far ? (uint16_t) ((anywhere(p, b) + *r) & SPACE) : nearBy(p, b, 0, next(p, b));
		if (calls) {
			call(p, to);
		} else {
			p->pc = to;
		}
		return;
	}
	switch (how) {
	case 0: case 1: goes = which == ALWAYS || p->lower >> 6 == which; break;
	case 2: case 3: goes = *r != 0; break;
	case 4: case 5: goes = p->lower >> 6 != which; break;
	case 6: goes = ++*r != 0; break;
	default: goes = --*r != 0; break;
	}
	if (!goes) {
		p->pc = onward(p->pc, far ? 2 : 1);
		return;
	}
	uint16_t const to = far ? anywhere(p, b) : relative(p, b);
	if (calls) {
		call(p, to);
	} else {
		p->pc = to;
	}
}

static void single(struct Arc2650* p, const struct Arc2650Bus* b, uint8_t op) {  // 10 to 13, 30 to 33 and so on
	unsigned const which = op & 3;
	uint8_t* const r = reg(p, which);
	p->clock += 6;
	switch (op >> 5) {
	case 0:
		if (which >= 2) {
			p->r[0] = which == 2 ? upper(p, b) : p->lower;
			condition(p, p->r[0]);
		}
		break;
	case 1:
	case 3:
		*r = b->inOwn ? b->inOwn(op >> 5 == 1 ? ARC_2650_CONTROL : ARC_2650_DATA) : 0;
		condition(p, *r);
		break;
	case 2:
		rotate(p, r, false);
		break;
	case 4:
		if (which == 2) {
			upperSet(p, b, p->r[0]);
		} else if (which == 3) {
			p->lower = p->r[0];
		}
		break;
	case 5:
	case 7:
		if (b->outOwn) {
			b->outOwn(op >> 5 == 5 ? ARC_2650_CONTROL : ARC_2650_DATA, *r);
		}
		break;
	default:
		rotate(p, r, true);
		break;
	}
}

static void status(struct Arc2650* p, const struct Arc2650Bus* b, unsigned which, uint8_t bits) {  // CPSU, CPSL, PPSU, PPSL
	switch (which) {
	case 0: upperSet(p, b, p->upper & (uint8_t) ~bits); break;
	case 1: p->lower &= (uint8_t) ~bits; break;
	case 2: upperSet(p, b, p->upper | bits); break;
	default: p->lower |= bits; break;
	}
}

static void mixed(struct Arc2650* p, const struct Arc2650Bus* b, uint8_t op) {  // 14 to 17, 34 to 37 and so on
	unsigned const which = op & 3;
	uint8_t* const r = reg(p, which);
	p->clock += 9;
	switch (op >> 5) {
	case 0:
	case 1:
		if (which == ALWAYS || p->lower >> 6 == which) {
			back(p);
			p->clock += op >> 5 ? 0 : 6;
			p->upper &= op >> 5 ? (uint8_t) ~INHIBIT : 0xFF;
		}
		break;
	case 2: {
		uint8_t const port = next(p, b);
		*r = b->in ? b->in(port) : 0;
		condition(p, *r);
		break;
	}
	case 3:
		status(p, b, which, next(p, b));
		break;
	case 4:
		adjust(p, r);
		break;
	case 5:
		if (which < 2) {
			uint8_t const bits = next(p, b);
			tests(p, which ? p->lower : upper(p, b), bits);
		}
		break;
	case 6: {
		uint8_t const port = next(p, b);
		if (b->out) {
			b->out(port, *r);
		}
		break;
	}
	default:
		tests(p, *r, next(p, b));
		break;
	}
}

// --- Running ---

static void interrupt(struct Arc2650* p, const struct Arc2650Bus* b) {
	uint8_t const how = p->vector;
	p->halted = 0;
	p->clock += 9;
	if (b->acknowledge) {
		b->acknowledge();
	}
	uint16_t const to = nearBy(p, b, 0, how);
	p->upper |= INHIBIT;
	call(p, to);
}

void arc2650Run(struct Arc2650* p, const struct Arc2650Bus* b, int64_t until) {
	while (p->clock < until) {
		if (p->clock >= p->event) {
			b->event(p->clock);
		}
		if (p->irq && !p->held && !(p->upper & INHIBIT)) {
			interrupt(p, b);
			continue;
		}
		if (p->held || p->halted) {
			p->clock = p->event < until ? (p->event > p->clock ? p->event : p->clock + 1) : until;
			continue;
		}
		uint8_t const op = next(p, b);
		if (!(op & 0x10)) {
			data(p, b, op);
		} else if (op & 8) {
			branch(p, b, op);
		} else if (op & 4) {
			mixed(p, b, op);
		} else {
			single(p, b, op);
		}
	}
}

void arc2650Map(struct Arc2650Bus* b, uint16_t start, uint16_t end, const void* read, void* write) {
	for (unsigned page = start >> 8; page <= end >> 8; page++) {
		size_t const at = (page - (start >> 8)) << 8;
		b->read[page] = read ? (const uint8_t*) read + at : NULL;
		b->write[page] = write ? (uint8_t*) write + at : NULL;
	}
}

void arc2650Reset(struct Arc2650* p) {
	memset(p->r, 0, sizeof(p->r));
	memset(p->stack, 0, sizeof(p->stack));
	p->pc = 0, p->upper = 0, p->lower = UNSIGNED | WITH_CARRY;
	p->halted = 0;
}

void arc2650Power(struct Arc2650* p) {
	memset(p, 0, sizeof(*p));
	p->event = INT64_MAX;
	arc2650Reset(p);
}

void arc2650Frame(struct Arc2650* p, int64_t clocks) {
	p->clock -= clocks;
	p->event -= p->event == INT64_MAX ? 0 : clocks;
}

void arc2650Loaded(struct Arc2650* p) {
	p->pc &= SPACE;
	p->upper &= (uint8_t) ~(UNUSED | SENSE);
	p->irq = p->irq != 0, p->held = p->held != 0, p->halted = p->halted != 0;
	p->clock = p->clock < 0 || p->clock > 1000000 ? 0 : p->clock;
}
