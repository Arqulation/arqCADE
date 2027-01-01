/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The TMS32010 recompiler's backend for AArch64, and through Arqulators' x64a64.h for x86-64 as well.
//
// The accumulator, the product and the auxiliary registers are in the host's registers, and the rest stays where it is. RROOM is how many cycles there are
// left as the block began: they are taken off at its end.

#include "tms32010jit-internal.h"

#if TMS32010_JIT

#include <string.h>

#ifdef __x86_64__
#define A64X64_MAP { RDI, RSI, RDX, -1, -1, R8, R9, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, RBX, RBP, R12, R13, -1, R14, R15, -1, -1, -1, -1, -1 }
#include "../arqulators/emit/x64a64.h"
#else
#include "../arqulators/emit/a64emit.h"
#endif
#include "../arqulators/emit/codemem.h"

enum {
	W0, W1, W2, W3, W4,            // scratch; a call loses them
	RCALL = 16,
	RCHIP = 19, RACC, RPRODUCT, RROOM, RAR = 24,  // and 25
	FRAME = 80, LINK_AT = 64, END_AT = 72,
};

#define BYTES(p) ((uint8_t*) (p))
#define CODE(p) ((a64ins*) (void*) (p))
#define AT(field) ((uint32_t) offsetof(struct Tms32010, field))

struct Ctx {
	struct Jit* j;
	struct Block* b;
	struct A64 hot, cold;
	bool careful;
};

static void here(struct A64* e, a64ins* site) {
	a64_patch(site, CODE(e->p));
}

static void loadSigned(struct A64* e, int rt, int rn, uint32_t off) {
#ifdef __x86_64__
	a64_ldrh_w(e, rt, rn, off);
	a64_sxth_w(e, rt, rt);
#else
	a64_ldrsh_w(e, rt, rn, off);
#endif
}

static void addShifted(struct A64* e, int rd, int rm, unsigned by, bool subtracts) {  // with the flags; rm is lost
#ifdef __x86_64__
	if (by) {
		a64_lsl_w_imm(e, rm, rm, (int) by);
	}
	(subtracts ? a64_subs_w : a64_adds_w)(e, rd, rd, rm);
#else
	a64(e, (subtracts ? 0x6B000000 : 0x2B000000) | (uint32_t) rm << 16 | by << 10 | (uint32_t) rd << 5 | (uint32_t) rd);
#endif
}

// --- Ways out ---

// To another block, or back to the front end: kind says why
static void leaveTo(struct Ctx* x, struct A64* e, unsigned pc, unsigned kind) {
	struct Jit* const j = x->j;
	struct Link* const l = &j->links[j->linkCount++];
	*l = (struct Link) { .site = BYTES(a64_b(e)), .from = x->b, .pc = (uint16_t) pc, .kind = (uint8_t) kind };
	struct A64* const c = &x->cold;
	here(c, CODE(l->site));
	a64_mov_w_imm(c, W0, j->linkCount);
	a64_patch(a64_b(c), CODE(j->leave));
}

static void statusSet(struct A64* e, unsigned from, unsigned to) {  // what the program has done to the mode
	unsigned const was = modeBits(from), is = modeBits(to);
	if (was == is) {
		return;
	}
	a64_ldrh_w(e, W1, RCHIP, AT(status));
	for (unsigned bit = 1; bit < 0x10000; bit <<= 1) {
		if ((was ^ is) & bit) {
			(is & bit ? a64_orr_w_imm : a64_and_w_imm)(e, W1, W1, is & bit ? bit : ~bit);
		}
	}
	a64_strh_w(e, W1, RCHIP, AT(status));
}

static void putsSet(struct A64* e, bool puts) {
	if (puts) {
		a64_mov_w_imm(e, W1, 1);
		a64_strb_w(e, W1, RCHIP, AT(puts));
	} else {
		a64_strb_w(e, WZR, RCHIP, AT(puts));
	}
}

static void takeTime(struct A64* e, unsigned cycles) {
	if (cycles) {
		a64_sub_w_imm(e, RROOM, RROOM, cycles);
	}
}

// --- Its parts ---

static int pointed(const struct Inst* i) {
	return RAR + (i->mode >> 1 & 1);
}

static void counts(struct A64* e, int ar, int by) {  // W3 is lost
	if (by) {
		(by > 0 ? a64_add_w_imm : a64_sub_w_imm)(e, W3, ar, 1);
		a64_bfm_w(e, ar, W3, 0, 8);
	}
}

static int countsBy(const struct Inst* i) {
	return i->op & 0x80 ? (int) (i->op >> 5 & 1) - (int) (i->op >> 4 & 1) : 0;
}

static unsigned placeOf(const struct Inst* i) {
	return (i->mode & 1u) << 7 | (i->op & 0x7F);
}

static void place(struct A64* e, const struct Inst* i) {  // W2: the RAM, from the word that is pointed to
	a64_and_w_imm(e, W2, pointed(i), 0xFF);
	a64_add_x_lsl(e, W2, RCHIP, W2, 1);
}

static void fetch(const struct Ctx* x, struct A64* e, const struct Inst* i, int to, bool isSigned) {  // W2 and W3 are lost
	unsigned const at = placeOf(i);
	if (i->op & 0x80) {
		place(e, i);
		(isSigned ? loadSigned : a64_ldrh_w)(e, to, W2, AT(ram));
		counts(e, pointed(i), countsBy(i));
	} else if (at < x->j->bus.words) {
		(isSigned ? loadSigned : a64_ldrh_w)(e, to, RCHIP, AT(ram) + 2 * at);
	} else {
		a64_mov_w_imm(e, to, 0);
	}
}

static void storeAt(const struct Ctx* x, struct A64* e, unsigned at, int from) {
	if (at < x->j->bus.words) {
		a64_strh_w(e, from, RCHIP, AT(ram) + 2 * at);
	}
}

static void store(const struct Ctx* x, struct A64* e, const struct Inst* i, int from) {  // the same are lost
	if (i->op & 0x80) {
		place(e, i);
		counts(e, pointed(i), countsBy(i));            // (an auxiliary register is stored as it is after that)
		a64_strh_w(e, from, W2, AT(ram));
	} else {
		storeAt(x, e, placeOf(i), from);
	}
}

static void overflows(struct Ctx* x, const struct Inst* i) {  // after a sum in RACC
	struct A64 *const e = &x->hot, *const c = &x->cold;
	a64ins* const site = a64_bcond(e, A64_VS);
	here(c, site);
	a64_ldrh_w(c, W1, RCHIP, AT(status));
	a64_orr_w_imm(c, W1, W1, OVERFLOWS);
	a64_strh_w(c, W1, RCHIP, AT(status));
	if (i->mode & 4) {                                // (its sign is the wrong one now)
		a64_asr_w_imm(c, RACC, RACC, 31);
		a64_eor_w_imm(c, RACC, RACC, 0x80000000);
	}
	a64_patch(a64_b(c), CODE(e->p));
}

static void addProduct(struct Ctx* x, const struct Inst* i, bool subtracts) {
	(subtracts ? a64_subs_w : a64_adds_w)(&x->hot, RACC, RACC, RPRODUCT);
	overflows(x, i);
}

static void call(struct A64* e, const struct Inst* i, const void* function) {  // at the clock before this instruction
	a64_ldr_x(e, W3, SP, END_AT);
	a64_sxtw(e, W4, RROOM);
	a64_sub_x(e, W3, W3, W4);
	if (i->before) {
		a64_add_x_imm(e, W3, W3, i->before);
	}
	a64_str_x(e, W3, RCHIP, AT(clock));
	a64_mov_x_imm(e, RCALL, (uint64_t) (uintptr_t) function);
	a64_call_c(e, RCALL);
}

static a64ins* asked(struct A64* e) {                 // whether the board wants it to stop, or interrupts it
	a64_ldrb_w(e, W1, RCHIP, AT(asks));
	a64_ldrb_w(e, W2, RCHIP, AT(stops));
	a64_orr_w(e, W1, W1, W2);
	return a64_cbnz_w(e, W1);
}

static void port(struct Ctx* x, const struct Inst* i) {
	struct A64 *const e = &x->hot, *const c = &x->cold;
	const struct Tms32010Bus* const b = &x->j->bus;
	unsigned const number = i->op >> 8 & 7;
	if (i->op & 0x800) {
		fetch(x, e, i, W1, false);
		if (!b->out) {
			return;
		}
		a64_mov_w_imm(e, W0, number);
		call(e, i, (const void*) (uintptr_t) b->out);
	} else if (b->in) {
		a64_mov_w_imm(e, W0, number);
		call(e, i, (const void*) (uintptr_t) b->in);
		store(x, e, i, W0);
	} else {
		a64_mov_w_imm(e, W0, 0xFFFF);
		store(x, e, i, W0);
		return;
	}
	here(c, asked(e));
	takeTime(c, i->before + i->cost);
	statusSet(c, x->b->mode, i->after);
	putsSet(c, false);
	leaveTo(x, c, i->next, LEFT);
}

static void moves(struct Ctx* x, const struct Inst* i) {
	struct A64* const e = &x->hot;
	unsigned const upper = i->op >> 8;
	switch (upper) {
	case 0x60: case 0x62:
		fetch(x, e, i, W0, false);
		addShifted(e, RACC, W0, 16, upper == 0x62);
		overflows(x, i);
		break;
	case 0x61: case 0x63:
		fetch(x, e, i, W0, false);
		addShifted(e, RACC, W0, 0, upper == 0x63);
		overflows(x, i);
		break;
	case 0x65:
		fetch(x, e, i, W0, false);
		a64_lsl_w_imm(e, RACC, W0, 16);
		break;
	case 0x66: fetch(x, e, i, RACC, false); break;
	case 0x68: counts(e, pointed(i), countsBy(i)); break;
	case 0x69:
		fetch(x, e, i, W0, false);
		storeAt(x, e, placeOf(i) + 1, W0);
		break;
	case 0x6A: case 0x6B: case 0x6C:
		fetch(x, e, i, W0, false);
		a64_strh_w(e, W0, RCHIP, AT(t));
		if (upper == 0x6B) {
			storeAt(x, e, placeOf(i) + 1, W0);
		}
		if (upper != 0x6A) {
			addProduct(x, i, false);
		}
		break;
	case 0x6D:
		fetch(x, e, i, W0, true);
		loadSigned(e, W1, RCHIP, AT(t));
		a64_mul_w(e, RPRODUCT, W0, W1);
		a64_and_w_imm(e, W0, RPRODUCT, 0x40000000);   // only the one product that it has no room for has this bit and not the one above it
		a64_lsl_w_imm(e, W0, W0, 1);
		a64_orr_w(e, RPRODUCT, RPRODUCT, W0);
		break;
	case 0x70: case 0x71: a64_mov_w_imm(e, RAR + (int) (upper & 1), i->op & 0xFF); break;
	case 0x78: fetch(x, e, i, W0, false), a64_eor_w(e, RACC, RACC, W0); break;
	case 0x79: fetch(x, e, i, W0, false), a64_and_w(e, RACC, RACC, W0); break;
	case 0x7A: fetch(x, e, i, W0, false), a64_orr_w(e, RACC, RACC, W0); break;
	case 0x7E: a64_mov_w_imm(e, RACC, i->op & 0xFF); break;
	default: break;                                   // the page, or nothing
	}
}

static void plain(struct Ctx* x, const struct Inst* i) {
	struct A64* const e = &x->hot;
	switch (i->op & 0x1F) {
	case 0x01: case 0x02:
		a64_ldrh_w(e, W1, RCHIP, AT(status));
		(i->op & 1 ? a64_orr_w_imm : a64_and_w_imm)(e, W1, W1, i->op & 1 ? MASKED : ~(uint32_t) MASKED);
		a64_strh_w(e, W1, RCHIP, AT(status));
		break;
	case 0x08: {
		a64ins* const isPositive = a64_tbz(e, RACC, 31);
		a64_neg_w(e, RACC, RACC);
		if (i->mode & 4) {
			a64ins* const fits = a64_tbz(e, RACC, 31);
			a64_mov_w_imm(e, RACC, 0x7FFFFFFF);
			here(e, fits);
		}
		here(e, isPositive);
		break;
	}
	case 0x09: a64_mov_w_imm(e, RACC, 0); break;
	case 0x0E: a64_mov_w(e, RACC, RPRODUCT); break;
	case 0x0F: addProduct(x, i, false); break;
	case 0x10: addProduct(x, i, true); break;
	default: break;
	}
}

static void instruction(struct Ctx* x, const struct Inst* i) {
	struct A64* const e = &x->hot;
	unsigned const by = i->op >> 8 & 15;
	switch (i->op >> 12) {
	case 0x0: case 0x1:
		fetch(x, e, i, W0, true);
		addShifted(e, RACC, W0, by, i->op >> 12);
		overflows(x, i);
		break;
	case 0x2:
		fetch(x, e, i, RACC, true);
		if (by) {
			a64_lsl_w_imm(e, RACC, RACC, (int) by);
		}
		break;
	case 0x3:
		if (by < 2) {
			store(x, e, i, RAR + (int) by);
		} else if (by >> 1 == 4) {
			fetch(x, e, i, W0, false);
			a64_mov_w(e, RAR + (int) (by & 1), W0);
		}
		break;
	case 0x4: port(x, i); break;
	case 0x5:
		if (by & 8) {
			a64_lsr_w_imm(e, W0, RACC, 16 - (int) (by & 7));
			store(x, e, i, W0);
		} else if (!by) {
			store(x, e, i, RACC);
		}
		break;
	case 0x6: case 0x7: (i->op >> 8 == 0x7F ? plain : moves)(x, i); break;
	case 0x8: case 0x9:
		loadSigned(e, W0, RCHIP, AT(t));
		a64_mov_w_imm(e, W1, (uint32_t) ((int32_t) ((i->op & 0x1FFFu) ^ 0x1000) - 0x1000));
		a64_mul_w(e, RPRODUCT, W0, W1);
		break;
	default: break;
	}
}

// --- The end of a block ---

static void either(struct Ctx* x, const struct Inst* i, a64ins* takes) {
	leaveTo(x, &x->hot, i->next, NEXT);
	here(&x->hot, takes);
	leaveTo(x, &x->hot, i->to, NEXT);
}

static void stackMoves(struct A64* e, bool up) {      // for a push all go one down, for a pull one up
	for (unsigned n = 0; n < 3; n++) {
		unsigned const from = up ? 2 - n : n + 1, to = up ? from + 1 : n;
		a64_ldrh_w(e, W1, RCHIP, AT(stack) + 2 * from);
		a64_strh_w(e, W1, RCHIP, AT(stack) + 2 * to);
	}
}

static void ends(struct Ctx* x, const struct Inst* i, unsigned cycles) {
	static const uint8_t conditions[6] = { A64_LT, A64_LE, A64_GT, A64_GE, A64_NE, A64_EQ };
	struct A64 *const e = &x->hot, *const c = &x->cold;
	unsigned const upper = i->op >> 8;
	bool const branches = i->op >= 0xF400 && upper != 0xF7, returns = upper == 0x7F && (i->op & 0x1F) == 0x0D;
	if (upper == 0xF6) {
		call(e, i, (const void*) (uintptr_t) x->j->bus.bio);
		a64_and_w_imm(e, W0, W0, 0xFF);
		a64_str_w(e, W0, SP, LINK_AT);
	}
	takeTime(e, cycles);
	statusSet(e, x->b->mode, i->after);
	putsSet(e, i->puts);
	if (returns) {
		a64_ldrh_w(e, W0, RCHIP, AT(stack) + 6);
		stackMoves(e, true);
		a64_strh_w(e, W0, RCHIP, AT(pc));
		a64_mov_w_imm(e, W0, 0);
		a64_patch(a64_b(e), CODE(x->j->leave));
	} else if (!branches) {
		leaveTo(x, e, i->next, NEXT);
	} else if (upper == 0xF4) {
		a64_and_w_imm(e, W4, pointed(i), COUNTS);
		counts(e, pointed(i), -1);
		either(x, i, a64_cbnz_w(e, W4));
	} else if (upper == 0xF5) {
		a64_ldrh_w(e, W1, RCHIP, AT(status));
		a64_and_w_imm(e, W2, W1, 0x7FFF);
		a64_strh_w(e, W2, RCHIP, AT(status));
		either(x, i, a64_tbnz(e, W1, 15));
	} else if (upper == 0xF6) {
		here(c, asked(e));
		a64_mov_w_imm(c, W1, i->to);
		a64_mov_w_imm(c, W2, i->next);
		a64_ldr_w(c, W0, SP, LINK_AT);
		a64_cmp_w_imm(c, W0, 0);
		a64_csel_w(c, W1, W1, W2, A64_NE);
		a64_strh_w(c, W1, RCHIP, AT(pc));
		a64_mov_w_imm(c, W0, 0);
		a64_patch(a64_b(c), CODE(x->j->leave));
		a64_ldr_w(e, W0, SP, LINK_AT);
		either(x, i, a64_cbnz_w(e, W0));
	} else if (upper < 0xFA) {
		if (upper == 0xF8) {
			stackMoves(e, false);
			a64_mov_w_imm(e, W1, i->next & (WORDS - 1u));
			a64_strh_w(e, W1, RCHIP, AT(stack) + 6);
		}
		leaveTo(x, e, i->to, NEXT);
	} else {
		a64_cmp_w_imm(e, RACC, 0);
		either(x, i, a64_bcond(e, conditions[upper - 0xFA]));
	}
}

// --- For the front end ---

static void outer(struct A64* e, bool load) {          // the caller's registers
	for (int r = 19, at = 0; r < 26; r += 2, at += 16) {
		(load ? a64_ldp_x : a64_stp_x)(e, r, r + 1, SP, at);
	}
}

static void stubs(struct Jit* j) {
	struct A64 e = { .p = CODE(j->code), .end = CODE(j->start) };
	void* const enter = e.p;
	memcpy(&j->enter, &enter, sizeof(enter));
	// (x30 is kept in the lowest place, with what a call of C needs)
	a64_sub_x_imm(&e, SP, SP, 16);
	a64_str_x(&e, 30, SP, 0);
	a64_sub_x_imm(&e, SP, SP, FRAME);
	outer(&e, false);
	a64_mov_x(&e, RCHIP, W0);
	a64_mov_w(&e, RROOM, W2);
	a64_mov_x_imm(&e, W3, (uint64_t) (uintptr_t) &j->end);
	a64_ldr_x(&e, W3, W3, 0);
	a64_str_x(&e, W3, SP, END_AT);
	a64_ldr_w(&e, RACC, RCHIP, AT(acc));
	a64_ldr_w(&e, RPRODUCT, RCHIP, AT(product));
	a64_ldrh_w(&e, RAR, RCHIP, AT(ar[0]));
	a64_ldrh_w(&e, RAR + 1, RCHIP, AT(ar[1]));
	a64_br(&e, W1);
	j->leave = BYTES(e.p);
	a64_ldr_x(&e, W3, SP, END_AT);
	a64_sxtw(&e, W4, RROOM);
	a64_sub_x(&e, W3, W3, W4);
	a64_str_x(&e, W3, RCHIP, AT(clock));
	a64_str_w(&e, RACC, RCHIP, AT(acc));
	a64_str_w(&e, RPRODUCT, RCHIP, AT(product));
	a64_strh_w(&e, RAR, RCHIP, AT(ar[0]));
	a64_strh_w(&e, RAR + 1, RCHIP, AT(ar[1]));
	outer(&e, true);
	a64_add_x_imm(&e, SP, SP, FRAME);
#ifdef __x86_64__
	emitOp1(X(&e), 4, 0x89, A64X64Map[0], R(RAX));     // (where C has a result)
#endif
	a64_ldr_x(&e, 30, SP, 0);
	a64_add_x_imm(&e, SP, SP, 16);
	a64_ret(&e);
	__builtin___clear_cache((char*) j->code, (char*) e.p);
}

bool tms32010BackendInit(struct Jit* j, size_t size) {
	enum { STUBS = 4096 };
	j->code = BYTES(a64_code_alloc(STUBS + size));
	if (!j->code) {
		return false;
	}
	j->start = j->code + STUBS, j->codeEnd = j->start + size;
	codeMemWrite();
	stubs(j);
	codeMemRun();
	return true;
}

void tms32010BackendCompile(struct Jit* j, struct Block* b, const struct Inst* in, unsigned count, bool careful) {
	codeMemWrite();
	struct Ctx x = { .j = j, .b = b, .careful = careful };
	struct A64 *const e = &x.hot, *const c = &x.cold;
	uint8_t *const hot = j->hot, *const cold = j->cold;
	const struct Inst* const last = &in[count - 1];
	// A careful copy is seldom run, so all of it is with the cold code
	uint8_t* const body = careful ? cold : hot;
	e->p = CODE(body), e->end = CODE(body + (careful ? COLD_ROOM / 2 : HOT_ROOM));
	c->p = CODE(careful ? cold + COLD_ROOM / 2 : cold), c->end = CODE(cold + COLD_ROOM);
	if (!careful) {
		b->entry = body;
		a64_cmp_w_imm(e, RROOM, last->before);
		a64ins* const over = a64_bcond(e, A64_GT);
		leaveTo(&x, e, b->pc, LATE);
		b->late = j->links[j->linkCount - 1].site;
		here(e, over);
	} else {
		b->twin = body;
	}
	for (unsigned n = 0; n < count; n++) {
		const struct Inst* const i = &in[n];
		if (careful) {
			a64_cmp_w_imm(e, RROOM, i->before);
			here(c, a64_bcond(e, A64_LE));
			takeTime(c, i->before);
			statusSet(c, b->mode, i->mode);
			if (n) {
				putsSet(c, in[n - 1].puts);
			}
			leaveTo(&x, c, i->pc, LEFT);
		}
		instruction(&x, i);
		if (i == last) {
			ends(&x, i, i->before + i->cost);
		}
	}
	__builtin___clear_cache((char*) body, (char*) e->p);
	__builtin___clear_cache((char*) (careful ? cold + COLD_ROOM / 2 : cold), (char*) c->p);
	if (careful) {
		j->cold = BYTES(c->p);
	} else {
		j->hot = BYTES(e->p), j->cold = BYTES(c->p);
	}
	codeMemRun();
}

void tms32010BackendLink(uint8_t* site, const void* to) {
	a64_link(CODE(site), to);
}

#endif
