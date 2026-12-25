/* Copyright (c) Carl
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-or-later
 *
 * After Intel's manual of the 8086 family, and MAME's cpu/i86/i86.cpp (BSD-3-Clause) for the timing. */

#include "cpu8088.h"
#include "board.h"

#include <stddef.h>
#include <string.h>

enum { AX, CX, DX, BX, SP, BP, SI, DI };
enum { ES, CS, SS, DS, NONE };
enum { CF = 0x001, PF = 0x004, AF = 0x010, ZF = 0x040, SF = 0x080, TF = 0x100, IF = 0x200, DF = 0x400, OF = 0x800, FLAGS = 0xFD5, ONES = 0xF002 };
enum { DIVIDED = 0, TRAPPED, EDGE, BROKEN, OVERFLOWED };  // its own interrupts
enum { WITHIN = (1 << ARC_8088_PAGE) - 1, SPACE = 0xFFFFF };
enum { PREFIXES = 16 };                                   // at most, before one instruction

static int64_t limit;                                     // where the running one stops for now

// --- Memory ---

static inline unsigned load(const struct Arc8088Bus* b, uint32_t at) {
	const uint8_t* const page = b->read[(at & SPACE) >> ARC_8088_PAGE];
	return page ? page[at & WITHIN] : b->readOther ? b->readOther(at & SPACE) : 0xFF;
}

static inline void store(const struct Arc8088Bus* b, uint32_t at, unsigned data) {
	uint8_t* const page = b->write[(at & SPACE) >> ARC_8088_PAGE];
	if (page) {
		page[at & WITHIN] = (uint8_t) data;
	} else if (b->writeOther) {
		b->writeOther(at & SPACE, (uint8_t) data);
	}
}

static unsigned loads(const struct Arc8088Bus* b, uint32_t at, bool wide) {
	unsigned const low = load(b, at);
	return wide ? low | load(b, at + 1) << 8 : low;
}

static void stores(const struct Arc8088Bus* b, uint32_t at, unsigned data, bool wide) {
	store(b, at, data);
	if (wide) {
		store(b, at + 1, data >> 8);
	}
}

static inline uint32_t place(const struct Arc8088* p, unsigned segment, unsigned offset) {
	return ((uint32_t) p->segment[segment] << 4) + (offset & 0xFFFF);
}

static inline unsigned next(struct Arc8088* p, const struct Arc8088Bus* b) {
	return load(b, place(p, CS, p->pc++));
}

static unsigned nexts(struct Arc8088* p, const struct Arc8088Bus* b, bool wide) {
	unsigned const low = next(p, b);
	return wide ? low | next(p, b) << 8 : low;
}

static void push(struct Arc8088* p, const struct Arc8088Bus* b, unsigned data) {
	stores(b, place(p, SS, p->r[SP] - 2u), data, true);
	p->r[SP] = (uint16_t) (p->r[SP] - 2);
}

static uint16_t pop(struct Arc8088* p, const struct Arc8088Bus* b) {
	unsigned const data = loads(b, place(p, SS, p->r[SP]), true);
	p->r[SP] = (uint16_t) (p->r[SP] + 2);
	return (uint16_t) data;
}

static unsigned receive(const struct Arc8088Bus* b, unsigned port, bool wide) {
	unsigned const low = b->in ? b->in((uint16_t) port) : 0xFF;
	return !wide ? low : low | (b->in ? b->in((uint16_t) (port + 1)) : 0xFFu) << 8;
}

static void send(const struct Arc8088Bus* b, unsigned port, unsigned data, bool wide) {
	for (unsigned i = 0; b->out && i <= wide; i++) {
		b->out((uint16_t) (port + i), (uint8_t) (data >> 8 * i));
	}
}

// --- Operands ---

struct Operand {
	uint32_t at;
	uint16_t offset;
	uint8_t n;                                            // the register, where it is one
	bool memory;
};

static unsigned registerGet(const struct Arc8088* p, unsigned n, bool wide) {
	return wide ? p->r[n] : n < 4 ? p->r[n] & 0xFFu : p->r[n - 4] >> 8;
}

static void registerSet(struct Arc8088* p, unsigned n, unsigned data, bool wide) {
	uint16_t* const r = &p->r[wide ? n : n & 3];
	*r = (uint16_t) (wide ? data : n < 4 ? (*r & 0xFF00) | (data & 0xFF) : (*r & 0xFF) | data << 8);
}

static struct Operand operand(struct Arc8088* p, const struct Arc8088Bus* b, unsigned form, unsigned segment) {
	static uint8_t const takes[3][8] = { { 7, 8, 8, 7, 5, 5, 6, 5 }, { 11, 12, 12, 11, 9, 9, 9, 9 }, { 11, 12, 11, 11, 9, 9, 9, 9 } };
	struct Operand o = { .n = form & 7, .memory = form < 0xC0 };
	unsigned const mode = form >> 6;
	if (!o.memory) {
		return o;
	}
	unsigned offset, usual = DS;
	switch (form & 7) {
	case 0: offset = p->r[BX] + p->r[SI]; break;
	case 1: offset = p->r[BX] + p->r[DI]; break;
	case 2: offset = p->r[BP] + p->r[SI], usual = SS; break;
	case 3: offset = p->r[BP] + p->r[DI], usual = SS; break;
	case 4: offset = p->r[SI]; break;
	case 5: offset = p->r[DI]; break;
	case 6: offset = mode ? p->r[BP] : nexts(p, b, true), usual = mode ? SS : DS; break;
	default: offset = p->r[BX]; break;
	}
	offset += mode == 2 ? nexts(p, b, true) : mode ? (unsigned) (int8_t) next(p, b) : 0;
	p->clock += takes[mode][form & 7];
	o.offset = (uint16_t) offset, o.at = place(p, segment < NONE ? segment : usual, offset);
	return o;
}

static unsigned get(const struct Arc8088* p, const struct Arc8088Bus* b, const struct Operand* o, bool wide) {
	return o->memory ? loads(b, o->at, wide) : registerGet(p, o->n, wide);
}

static void put(struct Arc8088* p, const struct Arc8088Bus* b, const struct Operand* o, unsigned data, bool wide) {
	if (o->memory) {
		stores(b, o->at, data, wide);
	} else {
		registerSet(p, o->n, data, wide);
	}
}

static uint16_t second(const struct Arc8088Bus* b, const struct Operand* o) {  // the segment of a far pointer
	return (uint16_t) loads(b, o->at - o->offset + ((o->offset + 2u) & 0xFFFF), true);
}

// --- Sums ---

enum { ADD, OR, ADC, SBB, AND, SUB, XOR, CMP };

static void flagSet(struct Arc8088* p, unsigned flags, bool on) {
	p->flags = (uint16_t) (on ? p->flags | flags : p->flags & ~flags);
}

static void judge(struct Arc8088* p, unsigned v, bool wide) {
	unsigned const half = (v ^ v >> 4) & 15;
	flagSet(p, SF, v >> (wide ? 8 : 0) & 0x80);
	flagSet(p, ZF, !(v & (wide ? 0xFFFF : 0xFF)));
	flagSet(p, PF, !(0x6996 >> half & 1));
}

static unsigned sum(struct Arc8088* p, unsigned how, unsigned v, unsigned by, bool wide) {
	unsigned const top = wide ? 0x8000 : 0x80, all = 2 * top - 1, carry = p->flags & CF;
	unsigned to = 0;
	bool over = false, half = false;
	switch (how) {
	case ADD: case ADC:
		to = v + by + (how == ADC ? carry : 0), over = (v ^ to) & (by ^ to) & top, half = (v ^ by ^ to) & AF;
		break;
	case SUB: case SBB: case CMP:
		to = v - by - (how == SBB ? carry : 0), over = (v ^ by) & (v ^ to) & top, half = (v ^ by ^ to) & AF;
		break;
	case OR: to = v | by; break;
	case AND: to = v & by; break;
	default: to = v ^ by; break;
	}
	flagSet(p, CF, to > all);
	flagSet(p, OF, over);
	flagSet(p, AF, half);
	judge(p, to & all, wide);
	return to & all;
}

static unsigned step1(struct Arc8088* p, unsigned v, bool down, bool wide) {  // INC and DEC, which leave the carry alone
	unsigned const carry = p->flags & CF, to = sum(p, down ? SUB : ADD, v, 1, wide);
	flagSet(p, CF, carry);
	return to;
}

static unsigned turn(struct Arc8088* p, unsigned how, unsigned v, bool wide) {  // a shift or a rotation by one place
	unsigned const top = wide ? 0x8000 : 0x80, all = 2 * top - 1, carry = p->flags & CF;
	unsigned to, out = v & (how & 1 ? 1 : top);
	switch (how) {
	case 0: to = v << 1 | (out ? 1 : 0); break;
	case 1: to = v >> 1 | (out ? top : 0); break;
	case 2: to = v << 1 | carry; break;
	case 3: to = v >> 1 | (carry ? top : 0); break;
	case 4: to = v << 1; break;
	case 5: to = v >> 1; break;
	case 6: to = all, out = 0; break;                     // (not in the manual)
	default: to = v >> 1 | (v & top); break;
	}
	to &= all;
	flagSet(p, CF, out);
	flagSet(p, OF, how != 6 && (v ^ to) & top);
	if (how >= 4) {
		judge(p, to, wide);
	}
	return to;
}

static void decimal(struct Arc8088* p, bool down) {       // DAA and DAS
	unsigned const v = p->r[AX] & 0xFF;
	bool const half = (p->flags & AF) || (v & 15) > 9, full = (p->flags & CF) || v > (p->flags & AF ? 0x9F : 0x99);
	unsigned const by = (half ? 6 : 0) + (full ? 0x60 : 0), to = down ? v - by : v + by;
	registerSet(p, AX, to, false);
	flagSet(p, AF, half);
	flagSet(p, CF, full);
	judge(p, to & 0xFF, false);
}

static void ascii(struct Arc8088* p, bool down) {         // AAA and AAS
	bool const half = (p->flags & AF) || (p->r[AX] & 15) > 9;
	if (half) {
		unsigned const low = p->r[AX] & 0xFF, high = p->r[AX] >> 8;
		p->r[AX] = (uint16_t) (((down ? high - 1 : high + 1) & 0xFF) << 8 | ((down ? low - 6 : low + 6) & 0xFF));
	}
	p->r[AX] &= 0xFF0F;
	flagSet(p, AF | CF, half);
}

// --- Interrupts ---

static void interrupt(struct Arc8088* p, const struct Arc8088Bus* b, int number) {  // -1: the bus says which
	push(p, b, p->flags | ONES);
	flagSet(p, TF | IF, false);
	unsigned const n = number >= 0 ? (unsigned) number : b->acknowledge ? b->acknowledge() : p->vector;
	unsigned const to = loads(b, n * 4, true), segment = loads(b, n * 4 + 2, true);
	push(p, b, p->segment[CS]);
	push(p, b, p->pc);
	p->pc = (uint16_t) to, p->segment[CS] = (uint16_t) segment;
}

static void flagsPop(struct Arc8088* p, const struct Arc8088Bus* b) {
	p->flags = pop(p, b) & FLAGS;
	p->trap = p->flags & TF ? 1 : p->trap;
	p->clock += 12;
}

// --- Its instructions ---

static void jump(struct Arc8088* p, const struct Arc8088Bus* b, bool so, unsigned taken, unsigned not) {
	int const by = (int8_t) next(p, b);
	p->pc = (uint16_t) (p->pc + (so ? by : 0));
	p->clock += so ? taken : not;
}

static bool condition(const struct Arc8088* p, unsigned n) {
	unsigned const f = p->flags;
	bool const less = !(f & SF) != !(f & OF);
	bool so;
	switch (n >> 1 & 7) {
	case 0: so = f & OF; break;
	case 1: so = f & CF; break;
	case 2: so = f & ZF; break;
	case 3: so = f & (CF | ZF); break;
	case 4: so = f & SF; break;
	case 5: so = f & PF; break;
	case 6: so = less; break;
	default: so = less || f & ZF; break;
	}
	return so != (n & 1);
}

static bool strings(unsigned code) {
	return (code >= 0xA4 && code < 0xA8) || (code >= 0xAA && code < 0xB0);
}

static void string(struct Arc8088* p, const struct Arc8088Bus* b, unsigned code, unsigned segment) {  // one step of it
	bool const wide = code & 1;
	unsigned const by = (p->flags & DF ? -1u : 1u) << wide, what = code >> 1 & 7;
	uint32_t const from = place(p, segment < NONE ? segment : DS, p->r[SI]), to = place(p, ES, p->r[DI]);
	unsigned v;
	switch (what) {
	case 2: stores(b, to, loads(b, from, wide), wide), p->clock += 18; break;
	case 3: v = loads(b, to, wide), sum(p, CMP, loads(b, from, wide), v, wide), p->clock += 22; break;
	case 5: stores(b, to, p->r[AX], wide), p->clock += 11; break;
	case 6: registerSet(p, AX, loads(b, from, wide), wide), p->clock += 12; break;
	default: sum(p, CMP, registerGet(p, AX, wide), loads(b, to, wide), wide), p->clock += 15; break;
	}
	p->r[SI] = (uint16_t) (p->r[SI] + (what == 5 || what == 7 ? 0 : by));
	p->r[DI] = (uint16_t) (p->r[DI] + (what == 6 ? 0 : by));
}

// Again and again until CX is 0, a comparison ends it, or it is time for something else: then it goes on after that
static void repeated(struct Arc8088* p, const struct Arc8088Bus* b, unsigned code, unsigned segment, bool equal, uint16_t start) {
	bool const compares = (code & 6) == 6;
	p->clock += 2;
	while (p->r[CX]) {
		string(p, b, code, segment);
		p->r[CX]--;
		if (compares && !(p->flags & ZF) == equal) {
			return;
		} else if (p->r[CX] && p->clock >= limit) {
			p->pc = start;
			return;
		}
	}
}

static void multiply(struct Arc8088* p, const struct Arc8088Bus* b, unsigned form, unsigned segment, bool wide) {  // F6 and F7
	struct Operand const o = operand(p, b, form, segment);
	unsigned const v = get(p, b, &o, wide), how = form >> 3 & 7, more = o.memory ? wide ? 10 : 6 : 0;
	uint32_t const whole = wide ? (uint32_t) p->r[DX] << 16 | p->r[AX] : p->r[AX];
	unsigned const all = wide ? 0xFFFF : 0xFF;
	switch (how) {
	case 0: case 1:
		sum(p, AND, v, nexts(p, b, wide), wide);
		p->clock += o.memory ? 10 : 4;
		return;
	case 2:
		put(p, b, &o, ~v, wide);
		p->clock += o.memory ? 16 : 3;
		return;
	case 3:
		put(p, b, &o, sum(p, SUB, 0, v, wide), wide);
		p->clock += o.memory ? 16 : 3;
		return;
	case 4: case 5: {
		int32_t const a = wide ? (int16_t) p->r[AX] : (int8_t) p->r[AX], c = wide ? (int16_t) v : (int8_t) v;
		uint32_t const to = how == 4 ? (whole & all) * v : (uint32_t) (a * c);
		p->r[AX] = (uint16_t) to;
		if (wide) {
			p->r[DX] = (uint16_t) (to >> 16);
		}
		bool const big = how == 4 ? (to & ~(uint32_t) all) != 0 : (int32_t) to != (wide ? (int16_t) to : (int8_t) to);
		flagSet(p, CF | OF, big);
		flagSet(p, ZF, !(wide ? to : to & 0xFFFF));
		p->clock += (how == 4 ? wide ? 118 : 70 : wide ? 128 : 80) + more;
		return;
	}
	default: break;
	}
	bool fits = v != 0;
	uint32_t to = 0, rest = 0;
	if (fits && how == 6) {
		to = whole / v, rest = whole % v, fits = to <= all;
	} else if (fits) {                                    // (it can't give the most negative number)
		int64_t const a = wide ? (int32_t) whole : (int16_t) whole, c = wide ? (int16_t) v : (int8_t) v, most = all >> 1;
		to = (uint32_t) (a / c), rest = (uint32_t) (a % c), fits = a / c <= most && a / c >= -most;
	}
	if (!fits) {
		interrupt(p, b, DIVIDED);
	} else {
		p->r[AX] = (uint16_t) (wide ? to : (to & 0xFF) | rest << 8);
		if (wide) {
			p->r[DX] = (uint16_t) rest;
		}
		flagSet(p, ZF, !(to & all));
	}
	p->clock += (how == 6 ? wide ? 144 : 80 : wide ? 165 : 101) + more;
}

static void group(struct Arc8088* p, const struct Arc8088Bus* b, unsigned form, unsigned segment, bool wide) {  // FE and FF
	struct Operand const o = operand(p, b, form, segment);
	unsigned const how = form >> 3 & 7, v = get(p, b, &o, wide);
	if (how < 2) {
		put(p, b, &o, step1(p, v, how, wide), wide);
		p->clock += o.memory ? 15 : wide ? 2 : 3;
		return;
	}
	switch (wide ? how : 7) {
	case 2:
		push(p, b, p->pc);
		p->pc = (uint16_t) v;
		p->clock += o.memory ? 21 : 16;
		break;
	case 3: {
		unsigned const old = p->segment[CS];
		p->segment[CS] = second(b, &o);
		push(p, b, old);
		push(p, b, p->pc);
		p->pc = (uint16_t) v;
		p->clock += 37;
		break;
	}
	case 4:
		p->pc = (uint16_t) v;
		p->clock += o.memory ? 18 : 11;
		break;
	case 5:
		p->pc = (uint16_t) v, p->segment[CS] = second(b, &o);
		p->clock += 24;
		break;
	case 6:
		push(p, b, !o.memory && o.n == SP ? v - 2 : v);
		p->clock += o.memory ? 24 : 15;
		break;
	default: p->clock += 10; break;
	}
}

static void low(struct Arc8088* p, const struct Arc8088Bus* b, unsigned code, unsigned segment) {  // 00 to 3F
	unsigned const how = code >> 3 & 7;
	bool const wide = code & 1;
	switch (code & 7) {
	case 0: case 1: case 2: case 3: {
		unsigned const form = next(p, b), n = form >> 3 & 7;
		struct Operand const o = operand(p, b, form, segment);
		unsigned const v = get(p, b, &o, wide), r = registerGet(p, n, wide);
		bool const away = !(code & 2);
		unsigned const to = away ? sum(p, how, v, r, wide) : sum(p, how, r, v, wide);
		if (how != CMP && away) {
			put(p, b, &o, to, wide);
		} else if (how != CMP) {
			registerSet(p, n, to, wide);
		}
		p->clock += !o.memory ? 3 : how != CMP && away && !(arcMameLike && code == 0x31) ? 16 : 9;  // (a slip of MAME's)
		break;
	}
	case 4: case 5: {
		unsigned const to = sum(p, how, registerGet(p, AX, wide), nexts(p, b, wide), wide);
		if (how != CMP) {
			registerSet(p, AX, to, wide);
		}
		p->clock += 4;
		break;
	}
	case 6:
		push(p, b, p->segment[how & 3]);
		p->clock += 14;
		break;
	default:
		if (code < 0x20) {
			p->segment[how & 3] = pop(p, b);
			p->deaf = how == SS;
			p->clock += 12;
		} else {
			if (code < 0x30) {
				decimal(p, code == 0x2F);
			} else {
				ascii(p, code == 0x3F);
			}
			p->clock += 4;
		}
	}
}

static void step(struct Arc8088* p, const struct Arc8088Bus* b) {
	uint16_t const start = p->pc;
	unsigned segment = NONE, code = next(p, b), again = 0;
	for (unsigned i = 0; i < PREFIXES; i++) {
		if ((code & 0xE7) == 0x26) {
			segment = code >> 3 & 3, p->clock += 2;
		} else if ((code & 0xFE) == 0xF0) {               // LOCK
			p->clock += 2;
		} else if ((code & 0xFE) == 0xF2) {
			again = code;
		} else {
			break;
		}
		code = next(p, b);
	}
	if (again && strings(code)) {
		repeated(p, b, code, segment, again & 1, start);
		return;
	}
	bool const wide = code & 1;
	unsigned const n = code & 7;
	switch (code >> 3) {
	case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: case 0x05: case 0x06: case 0x07: low(p, b, code, segment); return;
	case 0x08: case 0x09:
		p->r[n] = (uint16_t) step1(p, p->r[n], code & 8, true);
		p->clock += 2;
		return;
	case 0x0A:
		push(p, b, n == SP ? p->r[SP] - 2u : p->r[n]);
		p->clock += 15;
		return;
	case 0x0B: {
		uint16_t const v = pop(p, b);
		p->r[n] = v;
		p->clock += 12;
		return;
	}
	case 0x0C: case 0x0D: case 0x0E: case 0x0F: jump(p, b, condition(p, code & 15), 16, 4); return;
	case 0x12:                                            // XCHG; 90 does nothing
		code = p->r[n], p->r[n] = p->r[AX], p->r[AX] = (uint16_t) code;
		p->clock += n ? 3 : 2;
		return;
	case 0x16: case 0x17:
		registerSet(p, n, nexts(p, b, code & 8), code & 8);
		p->clock += 4;
		return;
	case 0x1B:                                            // for a processor beside it
		operand(p, b, next(p, b), segment);
		p->clock += 2;
		return;
	default: break;
	}
	switch (code) {
	case 0x80: case 0x81: case 0x82: case 0x83: {
		unsigned const form = next(p, b), how = form >> 3 & 7;
		struct Operand const o = operand(p, b, form, segment);
		unsigned const v = get(p, b, &o, wide), by = code == 0x83 ? (uint16_t) (int8_t) next(p, b) : nexts(p, b, wide), to = sum(p, how, v, by, wide);
		p->clock += !o.memory ? 4 : how == CMP ? 10 : 17;
		if (how != CMP) {
			put(p, b, &o, to, wide);
		}
		break;
	}
	case 0x84: case 0x85: case 0x86: case 0x87: {
		unsigned const form = next(p, b), r = form >> 3 & 7;
		struct Operand const o = operand(p, b, form, segment);
		unsigned const v = get(p, b, &o, wide), with = registerGet(p, r, wide);
		if (code < 0x86) {
			sum(p, AND, v, with, wide);
			p->clock += o.memory ? 9 : 3;
		} else {
			registerSet(p, r, v, wide);
			put(p, b, &o, with, wide);
			p->clock += o.memory ? 17 : 4;
		}
		break;
	}
	case 0x88: case 0x89: case 0x8A: case 0x8B: case 0x8C: case 0x8E: {
		unsigned const form = next(p, b), r = form >> 3 & 7;
		struct Operand const o = operand(p, b, form, segment);
		if (code & 2) {
			unsigned const v = get(p, b, &o, wide || code == 0x8E);
			if (code == 0x8E) {
				p->segment[r & 3] = (uint16_t) v, p->deaf = 1;
			} else {
				registerSet(p, r, v, wide);
			}
			p->clock += o.memory ? 8 : 2;
		} else {
			put(p, b, &o, code == 0x8C ? p->segment[r & 3] : registerGet(p, r, wide), wide || code == 0x8C);
			p->clock += o.memory ? 9 : 2;
		}
		break;
	}
	case 0x8D: {
		unsigned const form = next(p, b);
		p->r[form >> 3 & 7] = operand(p, b, form, segment).offset;
		p->clock += 2;
		break;
	}
	case 0x8F: {
		unsigned const v = pop(p, b);
		struct Operand const o = operand(p, b, next(p, b), segment);
		put(p, b, &o, v, true);
		p->clock += o.memory ? 25 : 12;
		break;
	}
	case 0x98: p->r[AX] = (uint16_t) (int8_t) p->r[AX], p->clock += 2; break;
	case 0x99: p->r[DX] = p->r[AX] & 0x8000 ? 0xFFFF : 0, p->clock += 5; break;
	case 0x9A: {
		unsigned const to = nexts(p, b, true), into = nexts(p, b, true);
		push(p, b, p->segment[CS]);
		push(p, b, p->pc);
		p->pc = (uint16_t) to, p->segment[CS] = (uint16_t) into;
		p->clock += 28;
		break;
	}
	case 0x9B: p->clock += 3; break;                      // (its TEST input isn't wired on any board here)
	case 0x9C: push(p, b, p->flags | ONES), p->clock += 14; break;
	case 0x9D: flagsPop(p, b); break;
	case 0x9E: p->flags = (uint16_t) ((p->flags & 0xFF00) | (p->r[AX] >> 8 & FLAGS)), p->clock += 4; break;
	case 0x9F: registerSet(p, 4, (p->flags | ONES) & 0xFF, false), p->clock += 4; break;
	case 0xA0: case 0xA1: registerSet(p, AX, loads(b, place(p, segment < NONE ? segment : DS, nexts(p, b, true)), wide), wide), p->clock += 10; break;
	case 0xA2: case 0xA3: stores(b, place(p, segment < NONE ? segment : DS, nexts(p, b, true)), p->r[AX], wide), p->clock += 10; break;
	case 0xA8: case 0xA9: sum(p, AND, registerGet(p, AX, wide), nexts(p, b, wide), wide), p->clock += 4; break;
	case 0xC0: case 0xC2: case 0xC8: case 0xCA: {
		unsigned const more = nexts(p, b, true);
		p->pc = pop(p, b);
		if (code & 8) {
			p->segment[CS] = pop(p, b);
		}
		p->r[SP] = (uint16_t) (p->r[SP] + more);
		p->clock += code & 8 ? 31 : 24;
		break;
	}
	case 0xC1: case 0xC3: p->pc = pop(p, b), p->clock += 20; break;
	case 0xC9: case 0xCB: p->pc = pop(p, b), p->segment[CS] = pop(p, b), p->clock += 32; break;
	case 0xC4: case 0xC5: {
		unsigned const form = next(p, b);
		struct Operand const o = operand(p, b, form, segment);
		p->r[form >> 3 & 7] = (uint16_t) get(p, b, &o, true);
		p->segment[wide ? DS : ES] = second(b, &o);
		p->clock += 24;
		break;
	}
	case 0xC6: case 0xC7: {
		struct Operand const o = operand(p, b, next(p, b), segment);
		put(p, b, &o, nexts(p, b, wide), wide);
		p->clock += o.memory ? 10 : 4;
		break;
	}
	case 0xCC: interrupt(p, b, BROKEN), p->clock += 2; break;
	case 0xCD: interrupt(p, b, (int) next(p, b)); break;
	case 0xCE:
		p->clock += p->flags & OF ? 2 : 4;
		if (p->flags & OF) {
			interrupt(p, b, OVERFLOWED);
		}
		break;
	case 0xCF: p->pc = pop(p, b), p->segment[CS] = pop(p, b), flagsPop(p, b), p->clock += 32; break;
	case 0xD0: case 0xD1: case 0xD2: case 0xD3: {
		unsigned const form = next(p, b), how = form >> 3 & 7, by = code & 2 ? p->r[CX] & 0xFF : 1;
		struct Operand const o = operand(p, b, form, segment);
		unsigned v = get(p, b, &o, wide);
		p->clock += !(code & 2) ? o.memory ? 15 : 2 : (o.memory ? 20 : 8) + 4 * by;
		for (unsigned i = 0; i < by; i++) {
			v = turn(p, how, v, wide);
		}
		if (by) {
			put(p, b, &o, v, wide);
		}
		break;
	}
	case 0xD4: {
		unsigned const by = next(p, b), v = p->r[AX] & 0xFF;
		if (!by) {
			interrupt(p, b, DIVIDED);
			break;
		}
		p->r[AX] = (uint16_t) (v / by << 8 | v % by);
		judge(p, p->r[AX], false);
		p->clock += 83;
		break;
	}
	case 0xD5:
		p->r[AX] = ((p->r[AX] >> 8) * next(p, b) + p->r[AX]) & 0xFF;
		judge(p, p->r[AX], false);
		p->clock += 60;
		break;
	case 0xD6: registerSet(p, AX, p->flags & CF ? 0xFF : 0, false), p->clock += 3; break;
	case 0xD7: registerSet(p, AX, load(b, place(p, segment < NONE ? segment : DS, p->r[BX] + (p->r[AX] & 0xFFu))), false), p->clock += 11; break;
	case 0xE0: case 0xE1: p->r[CX]--, jump(p, b, p->r[CX] && !(p->flags & ZF) != wide, wide ? 18 : 17, wide ? 6 : 5); break;
	case 0xE2: p->r[CX]--, jump(p, b, p->r[CX], 17, 5); break;
	case 0xE3: jump(p, b, !p->r[CX], 18, 6); break;
	case 0xE4: case 0xE5: registerSet(p, AX, receive(b, next(p, b), wide), wide), p->clock += wide ? 14 : 10; break;
	case 0xE6: case 0xE7: send(b, next(p, b), p->r[AX], wide), p->clock += wide ? 14 : 10; break;
	case 0xE8: {
		unsigned const by = nexts(p, b, true);
		push(p, b, p->pc);
		p->pc = (uint16_t) (p->pc + by);
		p->clock += 19;
		break;
	}
	case 0xE9: code = nexts(p, b, true), p->pc = (uint16_t) (p->pc + code), p->clock += 15; break;
	case 0xEA: {
		unsigned const to = nexts(p, b, true), into = nexts(p, b, true);
		p->pc = (uint16_t) to, p->segment[CS] = (uint16_t) into;
		p->clock += 15;
		break;
	}
	case 0xEB: jump(p, b, true, 15, 0); break;
	case 0xEC: case 0xED: registerSet(p, AX, receive(b, p->r[DX], wide), wide), p->clock += wide ? 12 : 8; break;
	case 0xEE: case 0xEF: send(b, p->r[DX], p->r[AX], wide), p->clock += wide ? 12 : 8; break;
	case 0xF4: p->halted = 1; break;
	case 0xF5: p->flags ^= CF, p->clock += 2; break;
	case 0xF6: case 0xF7: multiply(p, b, next(p, b), segment, wide); break;
	case 0xF8: case 0xF9: flagSet(p, CF, wide), p->clock += 2; break;
	case 0xFA: case 0xFB: flagSet(p, IF, wide), p->deaf = wide, p->clock += 2; break;
	case 0xFC: case 0xFD: flagSet(p, DF, wide), p->clock += 2; break;
	case 0xFE: case 0xFF: group(p, b, next(p, b), segment, wide); break;
	default: string(p, b, code, segment); break;          // A4 to A7, AA to AF
	}
}

// --- Running ---

void arc8088Run(struct Arc8088* p, const struct Arc8088Bus* b, int64_t until) {
	int64_t const outer = limit;
	limit = until;
	bool stopped = false;
	while (p->clock < until && !stopped) {
		if (p->clock >= p->event) {
			b->event(p->clock);
		}
		int64_t const most = p->event < until ? p->event : until;
		limit = most;
		if (p->held) {
			p->clock = most > p->clock ? most : p->clock + 1;
			continue;
		}
		if (p->deaf) {
			p->deaf = 0;
		} else if (p->nmi) {
			p->nmi = p->halted = 0;
			interrupt(p, b, EDGE);
		} else if (p->irq && p->flags & IF) {
			p->halted = 0;
			interrupt(p, b, -1);
		}
		if (p->halted) {
			p->clock = most > p->clock ? most : p->clock + 1;
			continue;
		}
		if (p->trap == 2) {
			p->trap = 0;
			interrupt(p, b, TRAPPED);
		} else if (p->trap) {
			p->trap = 2;
		}
		step(p, b);
		stopped = limit < 0;
	}
	limit = outer;
}

void arc8088Stop(void) {
	limit = -1;
}

void arc8088Map(struct Arc8088Bus* b, uint32_t start, uint32_t end, const void* read, void* write) {
	for (uint32_t page = start >> ARC_8088_PAGE; page <= end >> ARC_8088_PAGE; page++) {
		size_t const at = (size_t) (page - (start >> ARC_8088_PAGE)) << ARC_8088_PAGE;
		b->read[page] = read ? (const uint8_t*) read + at : NULL;
		b->write[page] = write ? (uint8_t*) write + at : NULL;
	}
}

void arc8088Reset(struct Arc8088* p) {
	memset(p->segment, 0, sizeof(p->segment));
	p->segment[CS] = 0xFFFF, p->pc = 0, p->flags = 0;
	p->nmi = p->halted = p->deaf = p->trap = 0;
}

void arc8088Power(struct Arc8088* p) {
	memset(p, 0, sizeof(*p));
	p->event = INT64_MAX;
	arc8088Reset(p);
}

void arc8088Frame(struct Arc8088* p, int64_t cycles) {
	p->clock -= cycles;
	p->event -= p->event == INT64_MAX ? 0 : cycles;
}

void arc8088Loaded(struct Arc8088* p) {
	p->flags &= FLAGS;
	p->irq = p->irq != 0, p->nmi = p->nmi != 0, p->held = p->held != 0, p->halted = p->halted != 0, p->deaf = p->deaf != 0;
	p->trap = p->trap > 2 ? 0 : p->trap;
	p->clock = p->clock < 0 || p->clock > 1000000 ? 0 : p->clock;
}
