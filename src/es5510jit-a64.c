/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The ES5510 recompiler's backend for AArch64, and through Arqulators' x64a64.h for x86-64 as well.
//
// What the exact processor finds out for each step is known beforehand here, but for whether a step that may be skipped is: which results are kept when, and
// what the memory cycles do. What waits for the next steps is in the host's registers, and so are the few of the chip's that are used most.

#include "es5510jit-internal.h"

#if ES5510_JIT

#include <string.h>

#ifdef __x86_64__
#define A64X64_MAP { RDI, RSI, RDX, -1, -1, R8, R9, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, RBX, RBP, R12, R13, -1, R14, R15, -1, -1, -1, -1, -1 }
#include "../arqulators/emit/x64a64.h"
#else
#include "../arqulators/emit/a64emit.h"
#endif
#include "../arqulators/emit/codemem.h"

enum {
	W0, W1, W2, W3, W4, W12 = 12,  // scratch
	RAT = 5,       // and 6: where the last two memory cycles go, by the step's lowest bit
	ROUT = 7,      // and 8: what waits to be written to memory
	RLENGTH = 9,   // the delay memory's length, and one more step
	RSKIP = 10,    // and 11: whether the last two steps are skipped, by the step's lowest bit
	RCALL = 16,
	RCHIP = 19, RMEMORY, RSUM, RHIGH, RWORD, RA, RB, RC, RD, RBASE,  // the chip, its memory, sum, SUM_HIGH, MEMORY_WORD, the operands, BASE
	FRAME = 160, SPILL = 96,
};

#define BYTES(p) ((uint8_t*) (p))
#define CODE(p) ((a64ins*) (void*) (p))
#define AT(field) ((uint32_t) offsetof(struct Es5510, field))
#define REG_AT(n) (4 * (uint32_t) (n))
_Static_assert(offsetof(struct Es5510, r) == 0 && offsetof(struct Es5510, memory) < 4096, "all of it is near");

struct Ctx {
	struct A64 hot, cold;
	const struct Step* step;
	struct Mode mode;
	unsigned end;
	int outs;        // how many wait to be written, or -1 where only the chip knows
	bool moved;      // the program may have set the memory's size or the product's shift
};

// --- What the emitter hasn't ---

static void emitAdds8(struct A64* e, int rd, int rn, int rm) {  // rn + (rm << 8), with the flags
#ifdef __x86_64__
	a64_lsl_w_imm(e, W4, rm, 8);
	a64_adds_w(e, rd, rn, W4);
#else
	a64(e, 0x2B002000 | (uint32_t) rm << 16 | (uint32_t) rn << 5 | (uint32_t) rd);
#endif
}

static void emitSign48(struct A64* e, int rd, int rn) {
#ifdef __x86_64__
	x64Shift(e, X_SHL, 8, rd, rn, 16);
	x64Shift(e, X_SAR, 8, rd, rd, 16);
#else
	a64(e, 0x9340BC00 | (uint32_t) rn << 5 | (uint32_t) rd);
#endif
}

static void emitUpper(struct A64* e, int rd, int rn) {          // bits 24 to 47
#ifdef __x86_64__
	a64_lsr_x_imm(e, rd, rn, 24);
	a64_and_w_imm(e, rd, rd, WORD);
#else
	a64(e, 0xD358BC00 | (uint32_t) rn << 5 | (uint32_t) rd);
#endif
}

static void emitLoadWord(struct A64* e, int rt, int rn, int rm) {  // 16 bits from rn + 2 * rm
#ifdef __x86_64__
	x64Load(e, 2, rt, x64Index(e, rn, rm, 1));
#else
	a64(e, 0x78607800 | (uint32_t) rm << 16 | (uint32_t) rn << 5 | (uint32_t) rt);
#endif
}

static void emitStoreWord(struct A64* e, int rt, int rn, int rm) {
#ifdef __x86_64__
	struct Opnd const m = x64Index(e, rn, rm, 1);
	x64Store(e, 2, rt, m);
#else
	a64(e, 0x78207800 | (uint32_t) rm << 16 | (uint32_t) rn << 5 | (uint32_t) rt);
#endif
}

static void here(struct A64* e, a64ins* site) {
	a64_patch(site, CODE(e->p));
}

static void saveAll(struct A64* e, bool load) {  // the registers that a call loses
	for (int r = RAT, at = SPILL; r <= RSKIP + 1; r += 2, at += 16) {
		(load ? a64_ldp_x : a64_stp_x)(e, r, r + 1, SP, at);
	}
}

static void call(struct A64* e, const void* function) {
	saveAll(e, false);
	a64_mov_x_imm(e, RCALL, (uint64_t) (uintptr_t) function);
	a64_call_c(e, RCALL);
	saveAll(e, true);
}

// --- Registers of the chip ---

static void readReg(struct A64* e, int rd, unsigned n) {
	int const in = n == SUM_HIGH ? RHIGH : n == MEMORY_WORD ? RWORD : n == BASE ? RBASE : n == NIL ? WZR : -1;
	if (in == WZR) {
		a64_mov_w_imm(e, rd, 0);
	} else if (in >= 0) {
		a64_mov_w(e, rd, in);
	} else {
		a64_ldr_w(e, rd, RCHIP, REG_AT(n));
	}
}

static void lengthSet(struct Ctx* x, struct A64* e, int from) {  // from: LENGTH's value
	if (x->moved) {
		a64_ldr_w(e, W2, RCHIP, AT(memoryStep));
	} else {
		a64_mov_w_imm(e, W2, 1u << x->mode.memoryShift);
	}
	a64_add_w(e, RLENGTH, from, W2);
}

// v isn't W2, and is still there but after the last four
static void writeReg(struct Ctx* x, unsigned way, unsigned n, int v) {
	struct A64* const e = &x->hot;
	if (way == NOWHERE) {
		return;
	}
	if (way == SIMPLY || n == BASE_A || n == BASE_B || n == BASE || n == LENGTH) {
		a64_str_w(e, v, RCHIP, REG_AT(n));
		if (n == BASE) {
			a64_mov_w(e, RBASE, v);
		} else if (n == LENGTH) {
			lengthSet(x, e, v);
		}
		return;
	}
	if (n == FLAGS_AT || n == MASK_AT) {
		a64_lsr_w_imm(e, W2, v, 16);
		a64_and_w_imm(e, W2, W2, n == FLAGS_AT ? FLAGS : FLAGS | NOT);
		a64_strb_w(e, W2, RCHIP, n == FLAGS_AT ? AT(flags) : AT(mask));
		a64_lsl_w_imm(e, W2, W2, 16);
		a64_str_w(e, W2, RCHIP, REG_AT(n));
		return;
	}
	if (n >= ES5510_IN - 1 && n <= OUT_LEFT) {
		a64_and_w_imm(e, W2, v, 0xFFFF00);
		a64_str_w(e, W2, RCHIP, REG_AT(n));
		return;
	}
	a64_str_x(e, RSUM, RCHIP, AT(sum));
	a64_str_w(e, v, SP, SPILL - 8);         // it goes on to the delay memory from here, too
	a64_mov_w(e, W2, v);
	a64_mov_x(e, W0, RCHIP);
	a64_mov_w_imm(e, W1, n);
	call(e, (const void*) es5510Special);
	if (n == SUM_LOW || n == SUM_HIGH) {
		a64_ldr_x(e, RSUM, RCHIP, AT(sum));
		a64_ldr_w(e, RHIGH, RCHIP, REG_AT(SUM_HIGH));
	} else {
		x->moved = true;
	}
	if (n == MEMORY_WORD) {
		a64_ldr_w(e, RBASE, RCHIP, REG_AT(BASE));
		a64_ldr_w(e, W1, RCHIP, REG_AT(LENGTH));
		lengthSet(x, e, W1);
	}
	a64_ldr_w(e, W0, SP, SPILL - 8);
}

static bool isCalled(unsigned way, unsigned n) {  // writeReg() leaves the value in W0
	return way == SPECIALLY && (n == SUM_LOW || n == SUM_HIGH || n == MEMORY_WORD || n == SIGNAL);
}

// --- What waits to be written to memory ---

static void outsForget(struct Ctx* x) {     // from here on only the chip knows how many
	if (x->outs >= 0) {
		a64_mov_w_imm(&x->hot, W2, (uint32_t) x->outs);
		a64_strb_w(&x->hot, W2, RCHIP, AT(outs));
		x->outs = -1;
	}
}

static void putOut(struct Ctx* x, int v) {
	struct A64* const e = &x->hot;
	if (x->outs >= 0) {
		if (x->outs == 2) {
			a64_mov_w(e, ROUT, ROUT + 1);
		}
		a64_lsr_w_imm(e, x->outs ? ROUT + 1 : ROUT, v, 8);
		x->outs += x->outs < 2;
		return;
	}
	a64_lsr_w_imm(e, W1, v, 8);
	a64_ldrb_w(e, W2, RCHIP, AT(outs));
	a64_cmp_w_imm(e, W2, 2);
	a64ins* const full = a64_bcond(e, A64_HS);
	a64ins* const first = a64_cbz_w(e, W2);
	a64_mov_w(e, ROUT + 1, W1);
	a64ins* const both = a64_b(e);
	here(e, first);
	a64_mov_w(e, ROUT, W1);
	here(e, both);
	a64_add_w_imm(e, W2, W2, 1);
	a64_strb_w(e, W2, RCHIP, AT(outs));
	a64ins* const done = a64_b(e);
	here(e, full);
	a64_mov_w(e, ROUT, ROUT + 1);
	a64_mov_w(e, ROUT + 1, W1);
	here(e, done);
}

static void takeOut(struct Ctx* x) {
	struct A64* const e = &x->hot;
	a64_mov_w(e, ROUT, ROUT + 1);
	if (x->outs >= 0) {
		x->outs -= x->outs > 0;
		return;
	}
	a64_ldrb_w(e, W2, RCHIP, AT(outs));
	a64ins* const none = a64_cbz_w(e, W2);
	a64_sub_w_imm(e, W2, W2, 1);
	a64_strb_w(e, W2, RCHIP, AT(outs));
	here(e, none);
}

// --- Memory cycles ---

static unsigned cycleOf(const struct Ctx* x, int n) {  // -1 and -2: the last sample's
	return es5510CycleOf(&x->step[n < 0 ? (int) x->end + 1 + n : n]);
}

static int addressOf(struct Ctx* x, int n) {           // of the word that step n's cycle is for
	int const at = RAT + (n & 1);
	if (n < 0 || x->moved || x->mode.memoryShift < 8) {
		a64_and_w_imm(&x->hot, W1, at, ES5510_WORDS - 1);
		return W1;
	}
	return at;
}

static void address(struct Ctx* x, int n) {
	struct A64* const e = &x->hot;
	const struct Step* const s = &x->step[n];
	int const to = RAT + (n & 1);
	if (!s->fetches && cycleOf(x, n) != WRITE) {
		return;
	}
	if (s->from == FROM_IO) {
		a64_mov_w_imm(e, to, 0);
		return;
	}
	a64_ldr_w(e, W0, RCHIP, REG_AT(n));
	if (s->from == FROM_DELAY) {
		struct A64* const c = &x->cold;
		a64_add_w(e, W0, W0, RBASE);
		a64_subs_w(e, W1, W0, RLENGTH);
		a64_csel_w(e, W0, W1, W0, A64_HS);
		a64_cmp_w(e, W0, RLENGTH);
		a64ins* const far = a64_bcond(e, A64_HS);
		a64_patch(far, CODE(c->p));
		a64_mov_w(c, W1, RLENGTH);
		call(c, (const void*) es5510HelpWrap);
		a64ins* const back = a64_b(c);
		a64_patch(back, CODE(e->p));
	} else {
		a64_ldr_w(e, W1, RCHIP, REG_AT(s->from == FROM_A ? BASE_A : BASE_B));
		a64_add_w(e, W0, W0, W1);
	}
	if (x->moved) {
		a64_ldr_w(e, W1, RCHIP, AT(memoryMask));
		a64_ldrb_w(e, W2, RCHIP, AT(memoryShift));
		a64_and_w(e, W0, W0, W1);
		a64_lsrv_w(e, to, W0, W2);
	} else if (x->mode.memoryShift < 24) {
		a64_ubfm_w(e, to, W0, x->mode.memoryShift, 23);
	} else {
		a64_mov_w_imm(e, to, 0);
	}
}

// --- Products ---

// Whether anything asks for SUM_LOW, SUM_HIGH (as `which`) or how the sum ran over, once the product that is kept at the start of step n is there
static bool sumAsked(const struct Ctx* x, unsigned n, unsigned which) {
	for (unsigned k = n;; k++) {
		const struct Step *const s = &x->step[k], *const last = &x->step[k ? k - 1 : x->end];
		if (k >= x->end || s->a == which || s->b == which || s->c == which || s->d == which || last->to - (unsigned) SUM_LOW <= 1 || last->product - (unsigned) SUM_LOW <= 1) {
			return true;
		}
		if (s->multiplies && !s->skips) {
			return false;                     // the next one takes its place
		}
	}
}

static void product(struct Ctx* x, unsigned n) {   // of the step before n
	struct A64 *const e = &x->hot, *const c = &x->cold;
	const struct Step* const last = &x->step[n ? n - 1 : x->end];
	bool const waits = last->productKind & DELAY;
	if (n && !last->multiplies) {
		return;
	}
	if (last->skips && waits) {
		outsForget(x);
	}
	a64ins* const skip = last->skips ? a64_cbnz_w(e, RSKIP + ((n - 1) & 1)) : NULL;
	a64_sbfm_w(e, W0, RC, 0, 23);
	a64_sbfm_w(e, W1, RD, 0, 23);
	a64_smull(e, W0, W0, W1);
	unsigned shift = x->mode.productShift;
	if (x->moved) {                           // by one or by two
		a64_ldrb_w(e, W2, RCHIP, AT(productShift));
		a64_add_x(e, W1, W0, W0);
		a64_cmp_w_imm(e, W2, 1);
		a64_csel_x(e, W0, W0, W1, A64_EQ);
		shift = 1;
	}
	if (last->adds) {
		a64_add_x_lsl(e, RSUM, RSUM, W0, (int) shift);
	} else {
		a64_lsl_x_imm(e, RSUM, W0, (int) shift);
	}
	bool const low = sumAsked(x, n, SUM_LOW), high = sumAsked(x, n, SUM_HIGH) || last->productWay != NOWHERE || waits;
	if (low || high) {
		emitSign48(e, W0, RSUM);
		a64_cmp_x(e, W0, RSUM);
		a64ins* const over = a64_bcond(e, A64_NE);
		emitUpper(e, RHIGH, RSUM);
		if (low) {
			a64_and_w_imm(e, W1, RSUM, WORD);
		}
		a64_strb_w(e, WZR, RCHIP, AT(overflow));
		a64ins* const site = CODE(e->p);
		a64_patch(over, CODE(c->p));          // the most or the least there is
		a64_lsr_x_imm(c, W0, RSUM, 63);
		a64_mov_w_imm(c, RHIGH, MOST);
		a64_add_w(c, RHIGH, RHIGH, W0);
		if (low) {
			a64_sub_w_imm(c, W1, W0, 1);
			a64_and_w_imm(c, W1, W1, WORD);
		}
		a64_mov_w_imm(c, W2, 1);
		a64_strb_w(c, W2, RCHIP, AT(overflow));
		a64ins* const back = a64_b(c);
		a64_patch(back, site);
		if (low) {
			a64_str_w(e, W1, RCHIP, REG_AT(SUM_LOW));
		}
	}
	if (isCalled(last->productWay, last->product) && waits) {
		a64_mov_w(e, W3, RHIGH);
		writeReg(x, last->productWay, last->product, W3);
		putOut(x, W0);
	} else {
		writeReg(x, last->productWay, last->product, RHIGH);
		if (waits) {
			putOut(x, RHIGH);
		}
	}
	if (skip) {
		here(e, skip);
	}
}

// --- Sums ---

static void largest(struct A64* c) {     // the most, or the least if RA is below nothing
	a64_lsr_w_imm(c, W0, RA, 23);
	a64_mov_w_imm(c, W2, MOST);
	a64_add_w(c, W0, W0, W2);
}

// Without its flags; gives the register that the result is in
static int plainSum(struct Ctx* x, unsigned op) {
	struct A64 *const e = &x->hot, *const c = &x->cold;
	switch (op) {
	case ADD: case SUB: {
		int with = RB;
		if (op == SUB) {
			a64_neg_w(e, W1, RB);
			with = W1;
		}
		a64_lsl_w_imm(e, W0, RA, 8);
		emitAdds8(e, W0, W0, with);
		a64ins* const over = a64_bcond(e, A64_VS);
		a64_lsr_w_imm(e, W0, W0, 8);
		a64_patch(over, CODE(c->p));
		largest(c);
		a64_patch(a64_b(c), CODE(e->p));
		return W0;
	}
	case ADDU: case SUBU:
		(op == ADDU ? a64_add_w : a64_sub_w)(e, W0, RA, RB);
		a64_and_w_imm(e, W0, W0, WORD);
		return W0;
	case AND: a64_and_w(e, W0, RA, RB); return W0;
	case OR: a64_orr_w(e, W0, RA, RB); return W0;
	case XOR: a64_eor_w(e, W0, RA, RB); return W0;
	case ABS:
		a64_sbfm_w(e, W0, RB, 23, 23);
		a64_and_w_imm(e, W0, W0, WORD);
		a64_eor_w(e, W0, W0, RB);
		return W0;
	case MOV: return RB;
	case CMP: return RA;
	case ASL2: case ASL8: {
		a64_sbfm_w(e, W0, RB, 0, 23);
		a64_lsl_w_imm(e, W0, W0, op == ASL2 ? 2 : 8);
		a64_sbfm_w(e, W1, W0, 0, 23);
		a64_cmp_w(e, W0, W1);
		a64ins* const over = a64_bcond(e, A64_NE);
		a64_and_w_imm(e, W0, W0, WORD);
		a64_patch(over, CODE(c->p));
		a64_lsr_w_imm(c, W0, RB, 23);
		a64_mov_w_imm(c, W2, MOST);
		a64_add_w(c, W0, W0, W2);
		a64_patch(a64_b(c), CODE(e->p));
		return W0;
	}
	case LS15:
		a64_lsl_w_imm(e, W0, RB, 15);
		a64_and_w_imm(e, W0, W0, MOST);
		return W0;
	case DIFF:
		a64_mov_w_imm(e, W0, MOST);
		a64_sub_w(e, W0, W0, RB);
		a64_and_w_imm(e, W0, W0, WORD);
		return W0;
	case ASR:
		a64_sbfm_w(e, W0, RB, 1, 23);
		a64_and_w_imm(e, W0, W0, WORD);
		return W0;
	}
	a64_mov_w_imm(e, W0, 0);
	return W0;
}

// The same with them, which are the chip's then
static int flaggedSum(struct Ctx* x, unsigned op) {
	struct A64 *const e = &x->hot, *const c = &x->cold;
	int at = W0;
	if (op == MOV || op == END) {
		at = plainSum(x, op);
		a64_ldrb_w(e, W1, RCHIP, AT(flags));
	} else if (op <= CMP || op == DIFF) {
		int with = RB;
		if (op != ADD && op != ADDU) {
			a64_neg_w(e, W1, RB);
			with = W1;
		}
		if (op == DIFF) {
			a64_mov_w_imm(e, W0, (uint32_t) MOST << 8);
		} else {
			a64_lsl_w_imm(e, W0, RA, 8);
		}
		emitAdds8(e, W0, W0, with);
		a64_cset_w(e, W1, A64_EQ);
		a64_cset_w(e, W2, A64_LT);
		a64_cset_w(e, W3, A64_VS);
		a64_cset_w(e, W4, A64_HS);
		a64_cset_w(e, W12, A64_MI);
		a64_orr_x_lsl(e, W1, W1, W2, 1);
		a64_orr_x_lsl(e, W1, W1, W3, 2);
		a64_orr_x_lsl(e, W1, W1, W4, 3);
		a64_orr_x_lsl(e, W1, W1, W12, 4);
		a64_lsl_w_imm(e, W1, W1, 3);
		a64_lsr_w_imm(e, W0, W0, 8);
		if (op == ADD || op == SUB) {
			a64_patch(a64_cbnz_w(e, W3), CODE(c->p));
			largest(c);
			a64_and_w_imm(c, W1, W1, FLAGS & ~(NEGATIVE | ZERO));
			a64_lsr_w_imm(c, W2, RA, 23);
			a64_orr_x_lsl(c, W1, W1, W2, 7);
			a64_patch(a64_b(c), CODE(e->p));
		}
	} else {
		a64_ldrb_w(e, W0, RCHIP, AT(flags));
		a64_lsl_w_imm(e, W0, W0, 8);
		a64_add_w_imm(e, W0, W0, op);
		a64_mov_w(e, W1, RA);
		a64_mov_w(e, W2, RB);
		call(e, (const void*) es5510HelpOperate);
		a64_lsr_x_imm(e, W1, W0, 32);
		a64_mov_w(e, W0, W0);
	}
	a64_strb_w(e, W1, RCHIP, AT(flags));
	a64_lsl_w_imm(e, W1, W1, 16);
	a64_str_w(e, W1, RCHIP, REG_AT(FLAGS_AT));
	return at;
}

static bool sumDone(const struct Step* s) {            // whether anything comes of it
	return s->sums && !(s->plain && s->op == CMP);
}

static void sum(struct Ctx* x, unsigned n) {           // of the step before n
	struct A64* const e = &x->hot;
	const struct Step* const last = &x->step[n ? n - 1 : x->end];
	bool const updates = !last->skips || last->op == CMP, kept = last->op != CMP, waits = kept && last->toKind & DELAY;
	bool const flagged = updates && (!n || !last->plain);  // (the last sample's is as it comes)
	if (n && !sumDone(last)) {
		return;
	}
	bool const skips = last->skips && kept;
	if (skips && waits) {
		outsForget(x);
	}
	a64ins* const skip = skips ? a64_cbnz_w(e, RSKIP + ((n - 1) & 1)) : NULL;
	int at = flagged ? flaggedSum(x, last->op) : plainSum(x, last->op);
	if (kept) {
		if (!(flagged && last->to == FLAGS_AT)) {      // (those of the sum are the ones that stay)
			writeReg(x, last->toWay, last->to, at);
			at = isCalled(last->toWay, last->to) ? W0 : at;
		}
		if (waits) {
			putOut(x, at);
		}
	}
	if (skip) {
		here(e, skip);
	}
}

// --- A whole program ---

static void outer(struct A64* e, bool load) {          // the caller's registers
	for (int r = 19, at = 0; r < 29; r += 2, at += 16) {
		(load ? a64_ldp_x : a64_stp_x)(e, r, r + 1, SP, at);
	}
	// (x29 isn't touched)
	(load ? a64_ldr_x : a64_str_x)(e, 30, SP, SPILL - 16);
}

static void instruction(struct Ctx* x, unsigned n) {
	struct A64* const e = &x->hot;
	const struct Step* const s = &x->step[n];
	int const before = (int) n - 2;
	bool const last = n + 1 >= x->end;                 // what it reads stays for the host and the next sample
	if (cycleOf(x, before) != WRITE && (before < 0 || x->step[before].fetches)) {
		if (cycleOf(x, before) == NOTHING) {
			a64_mov_w_imm(e, RWORD, 0);
		} else {
			emitLoadWord(e, RWORD, RMEMORY, addressOf(x, before));
			a64_lsl_w_imm(e, RWORD, RWORD, 8);
		}
	}
	address(x, (int) n);
	if (s->skips) {
		a64_ldrb_w(e, W0, RCHIP, AT(flags));
		a64_ldrb_w(e, W1, RCHIP, AT(mask));
		a64_and_w(e, W0, W0, W1);
		a64_ubfm_w(e, W1, W1, 2, 2);
		a64_cmp_w_imm(e, W0, 0);
		a64_cset_w(e, W0, A64_NE);
		a64_eor_w(e, RSKIP + (n & 1), W0, W1);
	}
	product(x, n);
	if (last || s->multiplies) {
		readReg(e, RC, s->c);
		readReg(e, RD, s->d);
	}
	sum(x, n);
	if (s->op != END && (last || sumDone(s))) {
		if (last || !((s->op >= ABS && s->op <= ASL8) || s->op == LS15 || s->op == DIFF || s->op == ASR)) {
			readReg(e, RA, s->a);
		}
		readReg(e, RB, s->b);
	}
	if (cycleOf(x, (int) n - 1) == WRITE) {
		emitStoreWord(e, ROUT, RMEMORY, addressOf(x, (int) n - 1));
	}
	if (cycleOf(x, (int) n - 1) == WRITE || cycleOf(x, (int) n - 1) == DUMP) {
		takeOut(x);
	}
}

bool es5510BackendInit(uint8_t** code) {
	*code = BYTES(a64_code_alloc(BLOCKS * (size_t) (HOT_ROOM + COLD_ROOM)));
	return *code != NULL;
}

bool es5510BackendCompile(struct Block* b, const struct Step* step) {
	codeMemWrite();
	struct Ctx x = { .step = step, .mode = b->mode, .end = b->mode.end, .outs = b->mode.outs };
	struct A64* const e = &x.hot;
	unsigned const end = x.end;
	x.hot.p = CODE(b->hot), x.hot.end = CODE(b->hot + HOT_ROOM), x.cold.p = CODE(b->cold), x.cold.end = CODE(b->cold + COLD_ROOM);
	a64_sub_x_imm(e, SP, SP, FRAME);
	outer(e, false);
	a64_mov_x(e, RCHIP, W0);
	a64_add_x_imm(e, RMEMORY, RCHIP, AT(memory));
	a64_ldr_x(e, RSUM, RCHIP, AT(sum));
	a64_ldr_w(e, RHIGH, RCHIP, REG_AT(SUM_HIGH));
	a64_ldr_w(e, RWORD, RCHIP, REG_AT(MEMORY_WORD));
	a64_ldr_w(e, RBASE, RCHIP, REG_AT(BASE));
	a64_ldr_w(e, RA, RCHIP, AT(a));
	a64_ldr_w(e, RB, RCHIP, AT(b));
	a64_ldr_w(e, RC, RCHIP, AT(c));
	a64_ldr_w(e, RD, RCHIP, AT(d));
	a64_ldr_w(e, RAT + 1, RCHIP, AT(ram[0].address));
	a64_ldr_w(e, RAT, RCHIP, AT(ram[1].address));
	a64_ldrh_w(e, ROUT, RCHIP, AT(out[0]));
	a64_ldrh_w(e, ROUT + 1, RCHIP, AT(out[1]));
	a64_ldr_w(e, W1, RCHIP, REG_AT(LENGTH));
	lengthSet(&x, e, W1);
	if (step[end].skips) {
		a64_ldrb_w(e, W0, RCHIP, AT(multiplies));
		a64_eor_w_imm(e, RSKIP + 1, W0, 1);
	}
	for (unsigned n = 0; n <= end; n++) {
		instruction(&x, n);
	}

	if (step[end].op == END) {                         // the delay memory moves on
		a64_ldr_w(e, W1, RCHIP, REG_AT(LENGTH));
		if (x.moved) {
			a64_ldr_w(e, W2, RCHIP, AT(memoryStep));
		} else {
			a64_mov_w_imm(e, W2, 1u << x.mode.memoryShift);
		}
		a64_subs_w(e, W0, RBASE, W2);
		a64_csel_w(e, W0, W1, W0, A64_LT);
		a64_str_w(e, W0, RCHIP, REG_AT(BASE));
	}
	a64_str_x(e, RSUM, RCHIP, AT(sum));
	a64_str_w(e, RHIGH, RCHIP, REG_AT(SUM_HIGH));
	a64_str_w(e, RWORD, RCHIP, REG_AT(MEMORY_WORD));
	a64_str_w(e, RA, RCHIP, AT(a));
	a64_str_w(e, RB, RCHIP, AT(b));
	a64_str_w(e, RC, RCHIP, AT(c));
	a64_str_w(e, RD, RCHIP, AT(d));
	a64_str_w(e, RAT + (end & 1), RCHIP, AT(ram[0].address));
	a64_str_w(e, RAT + (~end & 1), RCHIP, AT(ram[1].address));
	a64_strh_w(e, ROUT, RCHIP, AT(out[0]));
	a64_strh_w(e, ROUT + 1, RCHIP, AT(out[1]));
	outsForget(&x);
	if (step[end].skips) {
		a64_eor_w_imm(e, W0, RSKIP + (end & 1), 1);
		a64_strb_w(e, W0, RCHIP, AT(multiplies));
		if (step[end].op != CMP) {
			a64_strb_w(e, W0, RCHIP, AT(writes));
		}
	}
	outer(e, true);
	a64_add_x_imm(e, SP, SP, FRAME);
	a64_ret(e);
	if (x.hot.full || x.cold.full) {
		codeMemRun();
		return false;
	}
	__builtin___clear_cache((char*) b->hot, (char*) x.hot.p);
	__builtin___clear_cache((char*) b->cold, (char*) x.cold.p);
	void* const code = b->hot;
	memcpy(&b->code, &code, sizeof(code));
	codeMemRun();
	return true;
}

#endif
