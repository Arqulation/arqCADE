/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The ARM recompiler's backend for AArch64, and through Arqulators' x64a64.h for x86-64 as well, where it can be checked against the exact processor.
//
// R0 to R14 are in the host's registers, and so are the flags N, Z, C and V, each as 0 or 1.

#include "armjit-internal.h"

#if ARM_JIT

#include <string.h>

// w0 to w3 are scratch. The rest of these are spread over what x86-64 has, and the others are slots there.
#ifdef __x86_64__
#define A64X64_MAP { RDI, RSI, RDX, -1, R9, -1, -1, -1, -1, -1, -1, R8, -1, -1, -1, -1, -1, -1, -1, R15, RBP, RBX, -1, -1, -1, -1, -1, R12, R13, R14, -1 }
#include "../arqulators/emit/x64a64.h"
#else
#include "../arqulators/emit/a64emit.h"
#endif
#include "../arqulators/emit/codemem.h"

enum {
	W0, W1, W2, W3,
	RBUS = 11,
	RN = 12, RZ, RC, RV,
	RCALL = 16,   // scratch as well, but for calls
	RTARGET = 17, // where a jump goes that is only known now
	RROOM = 27,   // the clocks to the limit, but for those that the block has still to take off
	RCPU = 28,
	RMAP = 29,
	STUB_ROOM = STUBS,
};

static const uint8_t host[15] = { 19, 20, 21, 22, 23, 24, 25, 26, 4, 5, 6, 7, 8, 9, 10 };  // w4 to w15 are lost in calls

#define AT(field) ((uint32_t) offsetof(struct ArcArmCpu, field))
enum { AREA = sizeof(struct ArcArmArea), AREA_SIZE = offsetof(struct ArcArmArea, size), AREA_WRITES = offsetof(struct ArcArmArea, writes), AREA_WRITE = offsetof(struct ArcArmArea, write) };
_Static_assert(AREA == 24 && offsetof(struct ArcArmBus, area) == 0 && offsetof(struct ArcArmArea, read) == 0, "compiled code looks memory up there");

static uint8_t* stubExit;     // w0 the key
static uint8_t* stubExitLink; // w0 the key, w2 the link's number
static uint8_t* stubLeft;     // the processor's state is complete already
static uint8_t* stubDispatch; // RTARGET the key
static uint8_t* stubLoad;     // w0 where, x1 the instruction, w2 the info
static uint8_t* stubStore;    // the same
static uint8_t* stubExecute;  // the same, but for w0

#define BYTES(p) ((uint8_t*) (p))
#define CODE(p) ((a64ins*) (void*) (p))

void armBackendLink(uint8_t* site, const void* to) {
	a64_link(CODE(site), to);
}

// --- What the emitter hasn't ---

static void emitTest(struct A64* e, int rn, uint32_t mask) {
#ifdef __x86_64__
	int const h = x64In(e, rn, X64_S0);
	xTestI(X(e), 4, R(h), mask);
#else
	a64(e, 0x7200001F | (uint32_t) a64_logimm32(mask) << 10 | (uint32_t) rn << 5);
#endif
}

// By small offsets that may be negative
static void emitLoadX(struct A64* e, int rt, int rn, int off) {
#ifdef __x86_64__
	a64_ldr_x(e, rt, rn, (uint32_t) off);
#else
	a64(e, 0xF8400000 | ((uint32_t) off & 0x1FF) << 12 | (uint32_t) rn << 5 | (uint32_t) rt);
#endif
}

static void emitLoadW(struct A64* e, int rt, int rn, int off) {
#ifdef __x86_64__
	a64_ldr_w(e, rt, rn, (uint32_t) off);
#else
	a64(e, 0xB8400000 | ((uint32_t) off & 0x1FF) << 12 | (uint32_t) rn << 5 | (uint32_t) rt);
#endif
}

static void emitStoreW(struct A64* e, int rt, int rn, int off) {
#ifdef __x86_64__
	a64_str_w(e, rt, rn, (uint32_t) off);
#else
	a64(e, 0xB8000000 | ((uint32_t) off & 0x1FF) << 12 | (uint32_t) rn << 5 | (uint32_t) rt);
#endif
}

static void emitStoreX(struct A64* e, int rt, int rn, int off) {
#ifdef __x86_64__
	a64_str_x(e, rt, rn, (uint32_t) off);
#else
	a64(e, 0xF8000000 | ((uint32_t) off & 0x1FF) << 12 | (uint32_t) rn << 5 | (uint32_t) rt);
#endif
}

static void emitTo(a64ins* site, const void* to) {
	a64_patch(site, CODE(to));
}

static void emitGo(struct A64* e, const void* to) {
	emitTo(a64_b(e), to);
}

static void emitCall(struct A64* e, const void* to) {
	emitTo(a64_bl(e), to);
}

static void emitAdd(struct A64* e, int rd, int rn, uint32_t v) {  // (w3 is lost)
	if (v < 4096) {
		a64_add_w_imm(e, rd, rn, v);
	} else if (0u - v < 4096) {
		a64_sub_w_imm(e, rd, rn, 0u - v);
	} else {
		a64_mov_w_imm(e, W3, v);
		a64_add_w(e, rd, rn, W3);
	}
}

// --- Stubs ---

static void saveRegs(struct A64* e, bool all) {
	for (unsigned n = 0; n < 15; n++) {
		if (all || host[n] < 19) {
			a64_str_w(e, host[n], RCPU, AT(r) + 4 * n);
		}
	}
	emitStoreW(e, RN, RMAP, HEAD(n));
	emitStoreW(e, RZ, RMAP, HEAD(z));
	emitStoreW(e, RC, RMAP, HEAD(c));
	emitStoreW(e, RV, RMAP, HEAD(v));
}

static void loadRegs(struct A64* e, bool all) {
	for (unsigned n = 0; n < 15; n++) {
		if (all || host[n] < 19) {
			a64_ldr_w(e, host[n], RCPU, AT(r) + 4 * n);
		}
	}
	emitLoadW(e, RN, RMAP, HEAD(n));
	emitLoadW(e, RZ, RMAP, HEAD(z));
	emitLoadW(e, RC, RMAP, HEAD(c));
	emitLoadW(e, RV, RMAP, HEAD(v));
	emitLoadX(e, RBUS, RMAP, HEAD(bus));
}

static uint8_t* helper(struct A64* e, const void* function, bool all) {
	uint8_t* const at = BYTES(e->p);
	a64_stp_x_pre(e, RTARGET, 30, SP, -16);
	saveRegs(e, all);
	emitStoreW(e, RROOM, RMAP, HEAD(room));
	a64_mov_x_imm(e, RCALL, (uintptr_t) function);
	a64_call_c(e, RCALL);
	loadRegs(e, all);
	emitLoadW(e, RROOM, RMAP, HEAD(room));
	a64_ldp_x_post(e, RTARGET, 30, SP, 16);
	a64_ret(e);
	return at;
}

static void stubs(struct Jit* j, struct A64* e) {
	j->enter = (void (*)(void*, void*)) (void*) e->p;
	a64_stp_x_pre(e, 29, 30, SP, -96);
	a64_stp_x(e, 19, 20, SP, 16);
	a64_stp_x(e, 21, 22, SP, 32);
	a64_stp_x(e, 23, 24, SP, 48);
	a64_stp_x(e, 25, 26, SP, 64);
	a64_stp_x(e, 27, 28, SP, 80);
	a64_mov_x(e, RMAP, W0);
	emitLoadX(e, RCPU, RMAP, HEAD(cpu));
	emitLoadW(e, RROOM, RMAP, HEAD(room));
	loadRegs(e, true);
	a64_br(e, W1);

	stubExitLink = BYTES(e->p);
	emitStoreW(e, W2, RMAP, HEAD(link));
	stubExit = BYTES(e->p);
	emitStoreW(e, W0, RMAP, HEAD(key));
	saveRegs(e, true);
	stubLeft = BYTES(e->p);
	emitStoreW(e, RROOM, RMAP, HEAD(room));
	a64_ldp_x(e, 19, 20, SP, 16);
	a64_ldp_x(e, 21, 22, SP, 32);
	a64_ldp_x(e, 23, 24, SP, 48);
	a64_ldp_x(e, 25, 26, SP, 64);
	a64_ldp_x(e, 27, 28, SP, 80);
	a64_ldp_x_post(e, 29, 30, SP, 96);
	a64_ret(e);

	stubDispatch = BYTES(e->p);
	a64_lsr_w_imm(e, W2, RTARGET, 1);
	a64_lsr_w_imm(e, W3, RTARGET, 15);
	a64_eor_w(e, W2, W2, W3);
	a64_ubfm_w(e, W2, W2, 0, LOOKUP_BITS - 1);
	emitLoadX(e, W3, RMAP, HEAD(lookup));
	a64_add_x_lsl(e, W2, W3, W2, 4);
	a64_ldr_w(e, W3, W2, offsetof(struct Lookup, key));
	a64_cmp_w(e, W3, RTARGET);
	a64ins* const none = a64_bcond(e, A64_NE);
	a64_ldr_x(e, W2, W2, offsetof(struct Lookup, code));
	a64_br(e, W2);
	emitTo(none, e->p);
	j->none = BYTES(e->p);
	a64_mov_w(e, W0, RTARGET);
	emitGo(e, stubExit);

	stubLoad = helper(e, (const void*) armHelpLoad, false);
	stubStore = helper(e, (const void*) armHelpStore, false);
	stubExecute = helper(e, (const void*) armHelpExecute, true);
}

bool armBackendInit(struct Jit* j) {
	j->code = BYTES(a64_code_alloc(CODE_SIZE));
	if (!j->code) {
		return false;
	}
	struct A64 e = { .p = CODE(j->code), .end = CODE(j->code + STUB_ROOM) };
	codeMemWrite();
	stubs(j, &e);
	codeMemRun();
	if (e.full) {
		return false;
	}
	__builtin___clear_cache((char*) j->code, (char*) e.p);
	j->start = j->code + STUB_ROOM;
	return true;
}

// --- Blocks ---

struct Ctx {
	struct Jit* j;
	struct Block* b;
	struct A64 e, c;     // the body, and the cold code
	uint32_t cost;       // clocks not taken from RROOM yet
	uint32_t rest;       // clocks from behind this instruction to where the block looks for the last time, or NO_CHECK
	uint32_t known;      // r14 behind the first half of a long call, if it is hasKnown
	bool hasKnown;
	enum { NOT_FRESH, FRESH_ALL, FRESH_NZ } fresh;  // which of the flags the host's still are
	bool failed;
};

static void takeRoom(struct A64* e, uint32_t cost) {
	if (cost) {
		a64_sub_w_imm(e, RROOM, RROOM, cost);
	}
}

static uint32_t info(const struct Ctx* x) {
	return x->cost | x->rest << 16;
}

static uint32_t keyBehind(const struct Inst* in) {
	return (in->address + (in->thumb ? 2 : 4)) | in->thumb;
}

static void coldExit(struct A64* c, uint32_t key) {
	a64_mov_w_imm(c, W0, key);
	emitGo(c, stubExit);
}

static void goLink(struct Ctx* x, struct A64* e, uint32_t key) {
	uint32_t number;
	struct Link* const l = armJitLink(x->j, x->b, key, &number);
	if (!l) {
		x->failed = true;
		return;
	}
	l->site = BYTES(a64_link_site(e));
	l->stub = BYTES(x->c.p);
	a64_mov_w_imm(&x->c, W0, key);
	a64_mov_w_imm(&x->c, W2, number);
	emitGo(&x->c, stubExitLink);
}

static uint32_t ahead(const struct Inst* in) {   // what r15 is
	return in->address + (in->thumb ? 4 : 8);
}

static int reg(struct A64* e, const struct Inst* in, unsigned n, int scratch) {
	if (n < 15) {
		return host[n];
	}
	a64_mov_w_imm(e, scratch, ahead(in));
	return scratch;
}

// --- Flags ---

static void setNz(struct Ctx* x, int d) {
	struct A64* const e = &x->e;
	a64_cmp_w_imm(e, d, 0);
	a64_cset_w(e, RN, A64_MI);
	a64_cset_w(e, RZ, A64_EQ);
	x->fresh = FRESH_NZ;
}

// A branch that is taken if the condition is (not) met
static a64ins* branch(struct Ctx* x, unsigned cond, bool met) {
	struct A64* const e = &x->e;
	if (x->fresh == FRESH_ALL || (x->fresh == FRESH_NZ && (cond < 2 || cond == A64_MI || cond == A64_PL))) {
		return a64_bcond(e, (int) (met ? cond : cond ^ 1));
	}
	int flag = W0;
	x->fresh = NOT_FRESH;                    // (x86-64's are lost in this)
	switch (cond >> 1) {
	case 0: flag = RZ; break;
	case 1: flag = RC; break;
	case 2: flag = RN; break;
	case 3: flag = RV; break;
	case 4:                                  // C and not Z
		a64_eor_w_imm(e, W0, RZ, 1);
		a64_and_w(e, W0, W0, RC);
		break;
	case 5:                                  // N is V
		a64_eor_w(e, W0, RN, RV);
		a64_eor_w_imm(e, W0, W0, 1);
		break;
	default:
		a64_eor_w(e, W0, RN, RV);
		a64_orr_w(e, W0, W0, RZ);
		a64_eor_w_imm(e, W0, W0, 1);
		break;
	}
	bool const set = met != (cond & 1);
	return set ? a64_cbnz_w(e, flag) : a64_cbz_w(e, flag);
}

// --- Data processing ---

// A register shifted by a constant into `to`, and what was shifted out last into w2 if that is wanted
static int shifted(struct A64* e, const struct Inst* in, int to, bool carry) {
	const struct Operand* const o = &in->op2;
	int const m = reg(e, in, o->rm, to);
	unsigned const by = o->amount;
	switch (o->type) {
	case SHIFT_LSL:
		if (!by) {
			return m;
		}
		if (carry) {
			a64_ubfm_w(e, W2, m, (int) (32 - by), (int) (32 - by));
		}
		a64_lsl_w_imm(e, to, m, (int) by);
		return to;
	case SHIFT_LSR:
		if (carry) {
			a64_ubfm_w(e, W2, m, by ? (int) by - 1 : 31, by ? (int) by - 1 : 31);
		}
		if (by) {
			a64_lsr_w_imm(e, to, m, (int) by);
		} else {
			a64_mov_w_imm(e, to, 0);
		}
		return to;
	case SHIFT_ASR:
		if (carry) {
			a64_ubfm_w(e, W2, m, by ? (int) by - 1 : 31, by ? (int) by - 1 : 31);
		}
		a64_asr_w_imm(e, to, m, by ? (int) by : 31);
		return to;
	default:
		if (carry) {
			a64_ubfm_w(e, W2, m, (int) by - 1, (int) by - 1);
		}
		a64_ror_w_imm(e, to, m, (int) by);
		return to;
	}
}

// By a register's lowest byte (no flags are wanted). w0 and w2 are lost
static int shiftedByReg(struct A64* e, const struct Operand* o, int to) {
	int const m = host[o->rm], s = host[o->rs];
	a64_uxtb_w(e, W2, s);
	switch (o->type) {
	case SHIFT_LSL:
	case SHIFT_LSR:
		(o->type == SHIFT_LSL ? a64_lslv_w : a64_lsrv_w)(e, to, m, W2);
		a64_mov_w_imm(e, W0, 0);
		a64_cmp_w_imm(e, W2, 32);
		a64_csel_w(e, to, to, W0, A64_LO);
		break;
	case SHIFT_ASR:
		a64_mov_w_imm(e, W0, 31);
		a64_cmp_w_imm(e, W2, 32);
		a64_csel_w(e, W2, W2, W0, A64_LO);
		a64_asrv_w(e, to, m, W2);
		break;
	default:                                 // two shifts, the other way by what is left of 32
		a64_ubfm_w(e, W2, W2, 0, 4);
		a64_lsrv_w(e, W0, m, W2);
		a64_neg_w(e, W2, W2);
		a64_ubfm_w(e, W2, W2, 0, 4);
		a64_lslv_w(e, to, m, W2);
		a64_orr_w(e, to, to, W0);
		break;
	}
	return to;
}

static void jumpTo(struct Ctx* x, const struct Op* o) {  // RTARGET is the key
	takeRoom(&x->e, x->cost + o->takes);
	emitGo(&x->e, stubDispatch);
}

static void compute(struct Ctx* x, const struct Op* o) {
	struct A64* const e = &x->e;
	const struct Inst* const in = &o->in;
	const struct Operand* const p = &in->op2;
	unsigned const op = in->op;
	bool const flags = in->setFlags && o->flags, test = op >= ALU_TST && op <= ALU_CMN;
	bool const logical = op == ALU_AND || op == ALU_EOR || op == ALU_TST || op == ALU_TEQ || op >= ALU_ORR;
	bool const moves = p->isImm ? p->immRotated : p->type != SHIFT_LSL || p->amount;
	bool const carry = flags && logical && moves;
	bool const small = p->isImm && p->imm < 4096 && (op == ALU_ADD || op == ALU_SUB || op == ALU_CMP || op == ALU_CMN);
	int m = W1;
	if (p->isImm) {
		if (!small) {
			a64_mov_w_imm(e, W1, p->imm);
		}
		if (carry) {
			a64_mov_w_imm(e, W2, p->imm >> 31);
		}
	} else {
		m = p->byReg ? shiftedByReg(e, p, W1) : shifted(e, in, W1, carry);
	}
	int const n = op == ALU_MOV || op == ALU_MVN ? W0 : reg(e, in, in->rn, W0);
	int const d = test || in->rd == 15 ? W3 : host[in->rd];
	x->fresh = NOT_FRESH;
	switch (op) {
	case ALU_AND: case ALU_TST: a64_and_w(e, d, n, m); break;
	case ALU_EOR: case ALU_TEQ: a64_eor_w(e, d, n, m); break;
	case ALU_ORR: a64_orr_w(e, d, n, m); break;
	case ALU_MOV:
		if (d != m) {
			a64_mov_w(e, d, m);
		}
		break;
	case ALU_BIC: a64_mvn_w(e, W1, m); a64_and_w(e, d, n, W1); break;
	case ALU_MVN: a64_mvn_w(e, d, m); break;
	case ALU_SUB: case ALU_CMP: case ALU_RSB: case ALU_ADD: case ALU_CMN: {
		bool const adds = op == ALU_ADD || op == ALU_CMN;
		int const a = op == ALU_RSB ? m : n, b = op == ALU_RSB ? n : m;
		if (!flags && small) {
			(adds ? a64_add_w_imm : a64_sub_w_imm)(e, d, n, p->imm);
		} else if (!flags) {
			(adds ? a64_add_w : a64_sub_w)(e, d, a, b);
		} else {
			if (small) {
				(adds ? a64_adds_w_imm : a64_subs_w_imm)(e, d, n, p->imm);
			} else {
				(adds ? a64_adds_w : a64_subs_w)(e, d, a, b);
			}
			a64_cset_w(e, RN, A64_MI);
			a64_cset_w(e, RZ, A64_EQ);
			a64_cset_w(e, RC, A64_HS);
			a64_cset_w(e, RV, A64_VS);
			x->fresh = adds ? FRESH_NZ : FRESH_ALL;
		}
		break;
	}
	case ALU_ADC: a64_add_w(e, W3, n, m); a64_add_w(e, d, W3, RC); break;
	default: {                               // less one, and the carry
		int const a = op == ALU_RSC ? m : n, b = op == ALU_RSC ? n : m;
		a64_sub_w(e, W3, a, b);
		a64_add_w(e, W3, W3, RC);
		a64_sub_w_imm(e, d, W3, 1);
		break;
	}
	}
	if (flags && logical) {
		if (carry) {
			a64_mov_w(e, RC, W2);
		}
		setNz(x, d);
	}
	if (!test && in->rd == 15) {
		a64_and_w_imm(e, RTARGET, W3, ~1u);
		if (in->thumb) {
			a64_orr_w_imm(e, RTARGET, RTARGET, 1);
		}
		jumpTo(x, o);
	}
}

static void multiply(struct Ctx* x, const struct Op* o) {
	struct A64* const e = &x->e;
	const struct Inst* const in = &o->in;
	bool const flags = in->setFlags && o->flags;
	int const by = host[in->thumb ? in->rd : in->rs], m = host[in->thumb ? in->rs : in->rm];
	if (!in->thumb) {                        // a clock more for each byte of the multiplier behind its lowest
		a64_mov_w(e, W0, by);
		if (in->kind == I_MUL || in->signedMul) {
			a64_neg_w(e, W1, by);
			a64_cmp_w_imm(e, by, 0);
			a64_csel_w(e, W0, W1, W0, A64_LT);
		}
		a64_orr_w_imm(e, W0, W0, 1);
		a64_clz_w(e, W0, W0);
		a64_lsr_w_imm(e, W0, W0, 3);
		a64_sub_w_imm(e, W0, W0, 3);         // (0 to 3 less than nothing)
		a64_add_w(e, RROOM, RROOM, W0);
	}
	x->fresh = NOT_FRESH;
	if (in->kind == I_MUL) {
		a64_mul_w(e, W3, m, by);
		if (in->accumulate) {
			a64_add_w(e, W3, W3, host[in->rn]);
		}
		a64_mov_w(e, host[in->rd], W3);
		if (flags) {
			setNz(x, host[in->rd]);
		}
		return;
	}
	(in->signedMul ? a64_smull : a64_umull)(e, W3, m, by);
	if (in->accumulate) {
		a64_mov_w(e, W1, host[in->rd]);
		a64_mov_w(e, W0, host[in->rdHi]);
		a64_orr_x_lsl(e, W1, W1, W0, 32);
		a64_add_x(e, W3, W3, W1);
	}
	a64_lsr_x_imm(e, W1, W3, 32);
	a64_mov_w(e, host[in->rd], W3);
	a64_mov_w(e, host[in->rdHi], W1);        // (the same register: the upper half stays)
	if (flags) {
		a64_mov_w(e, W3, W3);
		a64_orr_w(e, W3, W3, W1);
		a64_cmp_w_imm(e, W3, 0);
		a64_cset_w(e, RZ, A64_EQ);
		a64_lsr_w_imm(e, RN, W1, 31);
	}
}

// --- Memory ---

static void moved(struct A64* e, const struct Inst* in, int to) {  // the base, moved (w1 is lost, and w3 isn't)
	int const base = host[in->rn];
	if (in->op2.isImm) {
		uint32_t const by = in->op2.imm;
		if (by < 4096) {
			(in->up ? a64_add_w_imm : a64_sub_w_imm)(e, to, base, by);
			return;
		}
		a64_mov_w_imm(e, W1, by);
		(in->up ? a64_add_w : a64_sub_w)(e, to, base, W1);
	} else {
		int const m = shifted(e, in, W1, false);
		(in->up ? a64_add_w : a64_sub_w)(e, to, base, m);
	}
}

// x1 the area, w2 its size or how much of it is written to, w3 where in it: for the address in w0
static void area(struct A64* e, bool write) {
	a64_lsr_w_imm(e, W1, W0, 24);
	a64_add_x_lsl(e, W1, W1, W1, 1);
	a64_add_x_lsl(e, W1, RBUS, W1, 3);
	a64_ldr_w(e, W2, W1, write ? AREA_WRITES : AREA_SIZE);
	a64_ubfm_w(e, W3, W0, 0, 23);
}

static void finish(struct A64* e, const struct Inst* in) {  // (what was loaded is in w3)
	if (in->writeback) {
		if (in->load) {
			a64_mov_w(e, W2, W3);
		}
		moved(e, in, W0);
		a64_mov_w(e, host[in->rn], W0);
		if (in->load) {
			a64_mov_w(e, W3, W2);
		}
	}
	if (in->load) {
		a64_mov_w(e, in->rd == 15 ? RTARGET : host[in->rd], W3);
	}
}

static void leaveIfAsked(struct Ctx* x, const struct Op* o, const void* again) {
	struct A64* const c = &x->c;
	emitLoadW(c, W1, RMAP, HEAD(leaves));
	emitTo(a64_cbz_w(c, W1), again);
	finish(c, &o->in);
	takeRoom(c, x->cost + o->takes);
	if (o->in.load && o->in.rd == 15) {
		a64_mov_w(c, W0, RTARGET);
		emitGo(c, stubExit);
	} else {
		coldExit(c, keyBehind(&o->in));
	}
}

static void single(struct Ctx* x, const struct Op* o) {
	struct A64* const e = &x->e;
	struct A64* const c = &x->c;
	const struct Inst* const in = &o->in;
	a64ins* slow[3];
	unsigned slows = 0;
	x->fresh = NOT_FRESH;
	if (in->rn == 15) {
		uint32_t const base = in->thumb ? ahead(in) & ~3u : ahead(in);
		if (in->op2.isImm) {
			a64_mov_w_imm(e, W0, in->up ? base + in->op2.imm : base - in->op2.imm);
		} else {
			int const m = shifted(e, in, W1, false);
			a64_mov_w_imm(e, W0, base);
			(in->up ? a64_add_w : a64_sub_w)(e, W0, W0, m);
		}
	} else if (in->pre) {
		moved(e, in, W0);
	} else {
		a64_mov_w(e, W0, host[in->rn]);
	}
	if (in->size > 1) {
		emitTest(e, W0, in->size - 1u);
		slow[slows++] = a64_bcond(e, A64_NE);
	}
	area(e, !in->load);
	a64_cmp_w(e, W3, W2);
	slow[slows++] = a64_bcond(e, A64_HS);
	if (in->load) {
		a64_ldr_x(e, W1, W1, 0);
		(in->size == 4 ? a64_ldr_w_reg : in->size == 2 ? a64_ldrh_w_reg : a64_ldrb_w_reg)(e, W3, W1, W3);
		if (in->signExtend) {
			(in->size == 2 ? a64_sxth_w : a64_sxtb_w)(e, W3, W3);
		}
	} else {
		a64_ubfm_w(e, W2, W0, ARM_MAP_SHIFT, ARM_MAP_SHIFT + 15);
		a64_ldrb_w_reg(e, W2, RMAP, W2);
		slow[slows++] = a64_cbnz_w(e, W2);
		a64_ldr_x(e, W1, W1, AREA_WRITE);
		(in->size == 4 ? a64_str_w_reg : in->size == 2 ? a64_strh_w_reg : a64_strb_w_reg)(e, host[in->rd], W1, W3);
	}
	const void* const again = e->p;
	for (unsigned n = 0; n < slows; n++) {
		emitTo(slow[n], c->p);
	}
	if (!in->load) {
		emitStoreW(c, host[in->rd], RMAP, HEAD(data));
	}
	a64_mov_x_imm(c, W1, (uintptr_t) o);
	a64_mov_w_imm(c, W2, info(x));
	emitCall(c, in->load ? stubLoad : stubStore);
	if (in->load) {
		a64_mov_w(c, W3, W0);
		if (in->signExtend) {
			(in->size == 2 ? a64_sxth_w : a64_sxtb_w)(c, W3, W3);
		}
	}
	leaveIfAsked(x, o, again);
	finish(e, in);
	if (in->load && in->rd == 15) {
		jumpTo(x, o);
	}
}

static void execute(struct Ctx* x, struct A64* c, const struct Op* o) {
	a64_mov_x_imm(c, W1, (uintptr_t) o);
	a64_mov_w_imm(c, W2, info(x));
	emitCall(c, stubExecute);
	emitLoadW(c, W1, RMAP, HEAD(leaves));
}

static void several(struct Ctx* x, const struct Op* o) {
	struct A64* const e = &x->e;
	struct A64* const c = &x->c;
	const struct Inst* const in = &o->in;
	unsigned const count = (unsigned) __builtin_popcount(in->list), past = 4 * (count - 1);
	int32_t const from = in->up ? (in->pre ? 4 : 0) : (in->pre ? -4 * (int32_t) count : 4 - 4 * (int32_t) count);
	int const base = host[in->rn];
	a64ins* slow[4];
	unsigned slows = 0;
	x->fresh = NOT_FRESH;
	emitAdd(e, W0, base, (uint32_t) from);
	emitTest(e, W0, 3);
	slow[slows++] = a64_bcond(e, A64_NE);
	area(e, !in->load);
	a64_add_w_imm(e, W3, W3, past);
	a64_cmp_w(e, W3, W2);
	slow[slows++] = a64_bcond(e, A64_HS);
	if (!in->load) {
		a64_ubfm_w(e, W2, W0, ARM_MAP_SHIFT, ARM_MAP_SHIFT + 15);
		a64_ldrb_w_reg(e, W2, RMAP, W2);
		slow[slows++] = a64_cbnz_w(e, W2);
		if (past) {
			a64_add_w_imm(e, W2, W0, past);
			a64_ubfm_w(e, W2, W2, ARM_MAP_SHIFT, ARM_MAP_SHIFT + 15);
			a64_ldrb_w_reg(e, W2, RMAP, W2);
			slow[slows++] = a64_cbnz_w(e, W2);
		}
	}
	a64_sub_w_imm(e, W3, W3, past);
	a64_ldr_x(e, W1, W1, in->load ? 0 : AREA_WRITE);
	a64_add_x(e, W1, W1, W3);
	for (unsigned n = 0, at = 0; n < 16; n++) {
		if (in->list >> n & 1) {
			(in->load ? a64_ldr_w : a64_str_w)(e, n == 15 ? RTARGET : host[n], W1, at);
			at += 4;
		}
	}
	if (in->writeback) {
		(in->up ? a64_add_w_imm : a64_sub_w_imm)(e, base, base, 4 * count);
	}
	const void* const again = e->p;
	for (unsigned n = 0; n < slows; n++) {
		emitTo(slow[n], c->p);
	}
	execute(x, c, o);
	if (in->load && in->list >> 15) {        // (it has jumped)
		emitGo(c, stubLeft);
		jumpTo(x, o);
	} else {
		emitTo(a64_cbz_w(c, W1), again);
		emitGo(c, stubLeft);
	}
}

// --- Jumps ---

static void jump(struct Ctx* x, const struct Op* o) {
	struct A64* const e = &x->e;
	const struct Inst* const in = &o->in;
	uint32_t key;
	switch (in->kind) {
	case I_B:
		if (in->link) {
			a64_mov_w_imm(e, host[14], in->address + 4);
		}
		key = (in->target & ~1u) | in->thumb;
		break;
	case I_BLX:
		a64_mov_w_imm(e, host[14], in->address + 4);
		key = in->target | 1;
		break;
	case I_BL2: case I_BLX2:
		if (!x->hasKnown) {
			emitAdd(e, W0, host[14], in->target);
			a64_and_w_imm(e, RTARGET, W0, in->kind == I_BL2 ? ~1u : ~3u);
			if (in->kind == I_BL2) {
				a64_orr_w_imm(e, RTARGET, RTARGET, 1);
			}
			a64_mov_w_imm(e, host[14], (in->address + 2) | 1);
			jumpTo(x, o);
			return;
		}
		key = in->kind == I_BL2 ? (x->known + in->target) | 1 : (x->known + in->target) & ~3u;
		a64_mov_w_imm(e, host[14], (in->address + 2) | 1);
		break;
	default:                                 // BX
		a64_mov_w(e, RTARGET, reg(e, in, in->rm, W0));
		if (in->link) {
			a64_mov_w_imm(e, host[14], in->thumb ? (in->address + 2) | 1 : in->address + 4);
		}
		jumpTo(x, o);
		return;
	}
	takeRoom(e, x->cost + o->takes);
	goLink(x, e, key);
}

static void body(struct Ctx* x, const struct Op* o) {
	struct A64* const e = &x->e;
	const struct Inst* const in = &o->in;
	if (!o->native) {
		execute(x, e, o);
		emitTo(a64_cbnz_w(e, W1), x->c.p);
		emitGo(&x->c, stubLeft);
		x->fresh = NOT_FRESH, x->hasKnown = false;
		return;
	}
	switch (in->kind) {
	case I_ALU: compute(x, o); break;
	case I_MUL: case I_MULL: multiply(x, o); break;
	case I_CLZ: a64_clz_w(e, host[in->rd], host[in->rm]); x->fresh = NOT_FRESH; break;
	case I_MEM: single(x, o); break;
	case I_BLOCK: several(x, o); break;
	case I_NOP: break;
	case I_BL1:
		a64_mov_w_imm(e, host[14], in->target);
		x->known = in->target, x->hasKnown = true;
		return;
	default: jump(x, o); break;
	}
	x->hasKnown = false;
}

bool armBackendCompile(struct Jit* j, struct Block* b, unsigned count) {
	codeMemWrite();
	struct Ctx x = { .j = j, .b = b, .e = { .p = CODE(j->hot), .end = CODE(j->hotEnd) }, .c = { .p = CODE(j->cold), .end = CODE(j->coldEnd) } };
	struct A64* const e = &x.e;
	struct A64* const c = &x.c;
	uint32_t check = 0;                      // clocks to where the last instruction begins, at most
	bool ended = false;
	for (unsigned n = 0; n + 1 < count; n++) {
		check += b->ops[n].most;
	}
	b->entry = j->hot;
	if (!b->careful) {
		a64_cmp_w_imm(e, RROOM, check);
		emitTo(a64_bcond(e, A64_LE), c->p);
		b->late = BYTES(a64_link_site(c));
		coldExit(c, b->key);
	}
	uint32_t left = check;
	for (unsigned n = 0; n < count; n++) {
		const struct Op* const o = &b->ops[n];
		const struct Inst* const in = &o->in;
		bool const last = n + 1 == count, jumps = in->kind == I_B;
		if (b->careful) {
			a64_cmp_w_imm(e, RROOM, x.cost);
			emitTo(a64_bcond(e, A64_LE), c->p);
			takeRoom(c, x.cost);
			coldExit(c, in->address | in->thumb);
			x.fresh = NOT_FRESH;
		}
		left -= last ? 0 : o->most;
		x.rest = last || b->careful ? NO_CHECK : left;
		if (in->cond == COND_AL) {
			body(&x, o);
			x.cost += o->takes;
			ended = last && o->native && (jumps || in->kind == I_BL2 || in->kind == I_BX || in->kind == I_BLX || in->kind == I_BLX2 || (in->kind == I_ALU && in->rd == 15)
				|| (in->kind == I_MEM && in->load && in->rd == 15) || (in->kind == I_BLOCK && in->load && in->list >> 15));
			continue;
		}
		if (in->cond > COND_AL) {            // never
			x.cost += 1;
			continue;
		}
		if (jumps && !in->link) {
			emitTo(branch(&x, in->cond, true), c->p);
			takeRoom(c, x.cost + o->takes);
			goLink(&x, c, (in->target & ~1u) | in->thumb);
			x.cost += in->thumb ? o->takes : 1;
			continue;
		}
		takeRoom(e, x.cost);
		x.cost = 0;
		emitTo(branch(&x, in->cond, false), c->p);
		takeRoom(c, 1);
		a64ins* const over = a64_b(c);
		x.fresh = NOT_FRESH;
		body(&x, o);
		takeRoom(e, o->takes);               // (behind a jump nobody comes by)
		emitTo(over, e->p);
		x.fresh = NOT_FRESH, x.hasKnown = false, x.cost = 0;
	}
	if (!ended) {
		takeRoom(e, x.cost);
		goLink(&x, e, keyBehind(&b->ops[count - 1].in));
	}
	if (e->full || c->full || x.failed) {
		codeMemRun();
		return false;
	}
	uint8_t* const hot = j->hot;
	uint8_t* const cold = j->cold;
	j->hot = (uint8_t*) (((uintptr_t) e->p + 15) & ~(uintptr_t) 15);
	j->cold = (uint8_t*) (((uintptr_t) c->p + 3) & ~(uintptr_t) 3);
	__builtin___clear_cache((char*) hot, (char*) j->hot);
	__builtin___clear_cache((char*) cold, (char*) j->cold);
	for (unsigned n = 0; n < b->outs; n++) {
		armBackendLink(b->out[n].site, b->out[n].stub);
	}
	codeMemRun();
	return true;
}

#endif
