/* Copyright (c) 2004-2025 ares team, Near et al
 * Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later AND ISC
 *
 * Ported from ares, by way of arqSNES (ISC; see LICENSES/ISC-ares.txt). */

#include "upd96050.h"

#include <stdbool.h>
#include <string.h>

enum { PC_MASK = UPD96050_PROGRAM - 1, RP_MASK = UPD96050_TABLE - 1, DP_MASK = UPD96050_RAM - 1, UPPER = 0x2000 };
enum { REGISTERS = offsetof(struct Upd96050, ram) - offsetof(struct Upd96050, stack) };
enum { BYTES = 0x400, SECOND = 0x1000, REQUEST = 0x8000, KEPT = 0x907C };  // of the status: DRC, DRS, RQM, and what a program can't write

// --- Instructions ---

static uint16_t statusRead(const struct Upd96050* p) {
	return p->status & (p->status & BYTES ? (uint16_t) ~SECOND : 0xFFFF);
}

static void store(struct Upd96050* p, const struct Upd96050Rom* rom, unsigned to, uint16_t data, bool* wrote) {
	switch (to) {
	case 1: p->a = data; break;
	case 2: p->b = data; break;
	case 3: p->tr = data; break;
	case 4: p->dp = data & DP_MASK; break;
	case 5: p->rp = data & RP_MASK; break;
	case 6: p->dr = data, p->status |= REQUEST; break;
	case 7: p->status = (uint16_t) ((statusRead(p) & KEPT) | (data & ~KEPT)); break;
	case 8: case 9: p->so = data; break;
	case 10: p->k = (int16_t) data; break;
	case 11: p->k = (int16_t) data, p->l = (int16_t) rom->table[p->rp]; break;
	case 12: p->l = (int16_t) data, p->k = (int16_t) p->ram[p->dp | 0x40]; break;
	case 13: p->l = (int16_t) data; break;
	case 14: p->trb = data; break;
	case 15: *wrote |= p->ram[p->dp] != data, p->ram[p->dp] = data; break;
	default: break;
	}
}

static uint16_t fetch(struct Upd96050* p, const struct Upd96050Rom* rom, unsigned from) {
	switch (from) {
	case 0: return p->trb;
	case 1: return p->a;
	case 2: return p->b;
	case 3: return p->tr;
	case 4: return p->dp;
	case 5: return p->rp;
	case 6: return rom->table[p->rp];
	case 7: return (uint16_t) (0x8000 - p->flags[0].signs);
	case 8: p->status |= REQUEST; return p->dr;
	case 9: return p->dr;
	case 10: return statusRead(p);
	case 11: case 12: return 0;  // (the serial input, which nothing is connected to)
	case 13: return (uint16_t) p->k;
	case 14: return (uint16_t) p->l;
	default: return p->ram[p->dp];
	}
}

static void compute(struct Upd96050* p, unsigned what, unsigned which, uint16_t with) {
	uint16_t* const to = which ? &p->b : &p->a;
	struct Upd96050Flags* const f = &p->flags[which];
	unsigned const carry = p->flags[!which].carry, q = *to;
	unsigned r = 0;
	switch (what) {
	case 1: r = q | with; break;
	case 2: r = q & with; break;
	case 3: r = q ^ with; break;
	case 4: r = q - with; break;
	case 5: r = q + with; break;
	case 6: r = q - with - carry; break;
	case 7: r = q + with + carry; break;
	case 8: r = q - 1, with = 1; break;
	case 9: r = q + 1, with = 1; break;
	case 10: r = ~q; break;
	case 11: r = q >> 1 | (q & 0x8000); break;
	case 12: r = q << 1 | carry; break;
	case 13: r = q << 2 | 3; break;
	case 14: r = q << 4 | 15; break;
	default: r = q << 8 | q >> 8; break;
	}
	r &= 0xFFFF;
	f->zero = !r, f->sign = r >> 15;
	f->signs = f->overs ? f->signs : f->sign;
	if (what >= 4 && what <= 9) {
		unsigned const carries = q ^ with ^ r, overflow = (q ^ r) & (with ^ (what & 1 ? r : q));
		f->over = overflow >> 15 & 1;
		f->overs = f->over & f->overs ? f->sign == f->signs : f->over | f->overs;
		f->carry = (carries ^ overflow) >> 15 & 1;
	} else {
		f->over = f->overs = 0;
		f->carry = (uint8_t) (what == 11 ? q & 1 : what == 12 ? q >> 15 : 0);
	}
	*to = (uint16_t) r;
}

static void operate(struct Upd96050* p, const struct Upd96050Rom* rom, uint32_t op, bool* wrote) {
	unsigned const what = op >> 16 & 15, step = op >> 13 & 3, to = op & 15;
	uint16_t const moved = fetch(p, rom, op >> 4 & 15);
	if (what) {
		unsigned const by = op >> 20 & 3;
		compute(p, what, op >> 15 & 1, by == 0 ? p->ram[p->dp] : by == 1 ? moved : (uint16_t) (by == 2 ? p->m : p->n));
	}
	store(p, rom, to, moved, wrote);
	if (to != 4) {
		unsigned const column = p->dp & 15u;
		p->dp = (uint16_t) (step ? (p->dp & 0xF0) + (step == 1 ? (column + 1) & 15 : step == 2 ? (column - 1) & 15 : 0) : p->dp);
		p->dp = (p->dp ^ (op >> 9 & 15) << 4) & DP_MASK;
	}
	if (to != 5) {
		p->rp = (uint16_t) (p->rp - (op >> 8 & 1)) & RP_MASK;
	}
}

static bool isTaken(const struct Upd96050* p, unsigned when) {
	const struct Upd96050Flags *const a = &p->flags[0], *const b = &p->flags[1];
	unsigned const column = p->dp & 15u;
	switch (when & ~2u) {  // (bit 1: the other way round)
	case 0x80: return a->carry == (when >> 1 & 1);
	case 0x84: return b->carry == (when >> 1 & 1);
	case 0x88: return a->zero == (when >> 1 & 1);
	case 0x8C: return b->zero == (when >> 1 & 1);
	case 0x90: return a->over == (when >> 1 & 1);
	case 0x94: return b->over == (when >> 1 & 1);
	case 0x98: return a->overs == (when >> 1 & 1);
	case 0x9C: return b->overs == (when >> 1 & 1);
	case 0xA0: return a->sign == (when >> 1 & 1);
	case 0xA4: return b->sign == (when >> 1 & 1);
	case 0xA8: return a->signs == (when >> 1 & 1);
	case 0xAC: return b->signs == (when >> 1 & 1);
	case 0xB0: return column == (when & 2 ? 15 : 0);
	case 0xB1: return column != (when & 2 ? 15 : 0);
	case 0xB4: case 0xB8: return !(when & 2);  // (the serial lines' acknowledges)
	case 0xBC: return p->status >> 15 == (when >> 1 & 1);
	default: return false;
	}
}

static void jump(struct Upd96050* p, uint32_t op) {
	enum { INDIRECT = 0, GO = 0x100, CALL = 0x140 };
	unsigned const when = op >> 13 & 0x1FF;
	uint16_t const to = (uint16_t) ((p->pc & UPPER) | (op & 3) << 11 | (op >> 2 & 0x7FF));
	if (when == INDIRECT) {
		p->pc = p->so & PC_MASK;
	} else if ((when & ~1u) == GO || (when & ~1u) == CALL) {
		if (when & 0x40) {
			p->stack[p->sp] = p->pc;
			p->sp = (p->sp + 1) & 15;
		}
		p->pc = (uint16_t) (when & 1 ? to | UPPER : to & ~UPPER);
	} else if (isTaken(p, when)) {
		p->pc = to;
	}
}

// --- Running ---

static bool waits(uint32_t op) {  // a jump that changes nothing but the place in the program
	unsigned const when = op >> 13 & 0x1FF;
	return op >> 22 == 2 && when && (when & ~1u) != 0x140;
}

// Where a loop's last turn began, and all registers there. When it comes back with the same in all of them and has changed nothing in the RAM, it goes on
// like that until the other processor does something.
struct Turn {
	int64_t clock;
	uint16_t at;
	bool kept;
	uint8_t registers[REGISTERS];
};

static void turned(struct Upd96050* p, struct Turn* t, bool wrote, int64_t clock) {
	const uint8_t* const now = (const uint8_t*) p + offsetof(struct Upd96050, stack);
	if (t->at != p->pc) {
		t->at = p->pc, t->kept = false;
		return;
	}
	if (t->kept && !wrote && !memcmp(t->registers, now, REGISTERS)) {
		int64_t const turn = p->clock - t->clock;
		p->clock += p->clock < clock ? (clock - p->clock) / turn * turn : 0;
	}
	memcpy(t->registers, now, REGISTERS);
	t->clock = p->clock, t->kept = true;
}

void upd96050To(struct Upd96050* p, const struct Upd96050Rom* rom, int64_t clock) {
	struct Turn turn = { .at = UINT16_MAX };
	bool wrote = false;
	while (p->clock < clock) {
		bool back = false;
		uint16_t const at = p->pc;
		uint32_t const op = rom->program[at];
		p->pc = (at + 1) & PC_MASK;
		p->clock++;
		switch (op >> 22) {
		case 0: operate(p, rom, op, &wrote); break;
		case 1:
			operate(p, rom, op, &wrote);
			p->sp = (p->sp - 1) & 15;
			p->pc = p->stack[p->sp] & PC_MASK;
			break;
		case 2:
			jump(p, op);
			back = p->pc < at;
			break;
		default: store(p, rom, op & 15, (uint16_t) (op >> 6), &wrote); break;
		}
		int32_t const product = (int32_t) p->k * p->l;  // a sign and 30 bits
		p->m = (int16_t) (product >> 15), p->n = (int16_t) ((uint32_t) product << 1);
		if (p->pc == at && waits(op)) {
			p->clock = p->clock < clock ? clock : p->clock;  // (nothing happens until the other processor does something)
		} else if (back) {
			turned(p, &turn, wrote, clock);
			wrote = false;
		}
	}
}

uint8_t upd96050Read(struct Upd96050* p) {
	if (!(p->status & (BYTES | SECOND))) {
		p->status |= SECOND;
		return (uint8_t) p->dr;
	}
	bool const second = !(p->status & BYTES);
	p->status &= (uint16_t) ~(second ? REQUEST | SECOND : REQUEST);
	return (uint8_t) (second ? p->dr >> 8 : p->dr);
}

void upd96050Write(struct Upd96050* p, uint8_t data) {
	bool const second = !(p->status & BYTES) && p->status & SECOND;
	p->dr = (uint16_t) (second ? data << 8 | (p->dr & 0xFF) : (p->dr & 0xFF00) | data);
	if (!(p->status & (BYTES | SECOND))) {
		p->status |= SECOND;
	} else {
		p->status &= (uint16_t) ~(second ? REQUEST | SECOND : REQUEST);
	}
}

// --- Its state ---

void upd96050Load(struct Upd96050Rom* rom, const uint8_t* program, size_t programSize, const uint8_t* table, size_t tableSize) {
	memset(rom, 0, sizeof(*rom));
	for (size_t i = 0; i < UPD96050_PROGRAM && 4 * i + 3 < programSize; i++) {
		rom->program[i] = (uint32_t) program[4 * i] << 16 | (uint32_t) program[4 * i + 1] << 8 | program[4 * i + 2];
	}
	for (size_t i = 0; i < UPD96050_TABLE && 2 * i + 1 < tableSize; i++) {
		rom->table[i] = (uint16_t) (table[2 * i] << 8 | table[2 * i + 1]);
	}
}

void upd96050Reset(struct Upd96050* p) {
	size_t const from = offsetof(struct Upd96050, stack), to = offsetof(struct Upd96050, ram);
	memset((uint8_t*) p + from, 0, to - from);
}

void upd96050Loaded(struct Upd96050* p) {
	p->pc &= PC_MASK, p->rp &= RP_MASK, p->dp &= DP_MASK, p->sp &= 15;
	for (unsigned i = 0; i < 2; i++) {
		struct Upd96050Flags* const f = &p->flags[i];
		f->over &= 1, f->overs &= 1, f->zero &= 1, f->carry &= 1, f->sign &= 1, f->signs &= 1;
	}
}
