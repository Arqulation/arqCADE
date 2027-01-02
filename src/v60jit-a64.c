/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The V60 recompiler's backend for AArch64, and through Arqulators' x64a64.h for x86-64 as well, where it can be checked against the processor itself.
//
// The registers that programs use most are in the host's, the others in their places in memory; the flags are together in one, as the host has its own.
// An instruction changes registers, flags or memory only once all of its accesses are known to be to plain memory: until then it can be given to the
// processor itself, whole.

#include "v60jit-internal.h"

#if V60_JIT

// w0 to w3 are scratch. The rest of these are spread over what x86-64 has, and the others are slots there.
#ifdef __x86_64__
#define A64X64_MAP { RDI, RSI, RDX, -1, -1, R8, R9, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, R15, -1, -1, -1, -1, -1, RBP, RBX, R12, R13, R14, -1 }
#include "../arqulators/emit/x64a64.h"
#else
#include "../arqulators/emit/a64emit.h"
#endif
#include "../arqulators/emit/codemem.h"

enum {
	W0, W1, W2, W3,      // (w3 has the host's address that is stored to, from locate on)
	RB = 16,             // the second operand's value, and scratch
	RA = 17,             // the first one's; or where a jump goes that is only known now
	RWRITE = 24,
	RFLAGS = 25,         // S, Z, CY and OV as bits 31 to 28
	RROOM = 26,          // the clocks left, but for those that the block has still to take off
	RCPU = 27,
	RREAD = 28,
	RMAP = 29,
	CY_AT = 29, OV_AT = 28,
};

// w4 to w15 are lost in calls
static const int8_t host[32] = { 5, 6, 4, 8, 10, 9, 13, 12, -1, -1, 7, 15, -1, 11, -1, -1, 14, 19, -1, -1, 20, -1, -1, -1, 21, 22, -1, -1, -1, -1, -1, 23 };

#define AT(field) ((uint32_t) offsetof(struct V60, field))
#define REG_AT(g) (AT(reg) + 4 * (uint32_t) (g))

static uint8_t* stubExit;     // w0 the address
static uint8_t* stubExitLink; // w0 the address, w2 the link's number
static uint8_t* stubLeave;    // the address is the processor's program counter
static uint8_t* stubDispatch; // RA the address
static uint8_t* stubStep;     // w0 the address, w1 where it goes on
static uint8_t* stubLoad;     // w0 where, w1 the size; gives w0
static uint8_t* stubStore;    // w0 where, w1 the size, w2 what
static uint8_t* stubWritten;  // x0 where in the host's memory, w1 the size

#define BYTES(p) ((uint8_t*) (p))
#define CODE(p) ((a64ins*) (void*) (p))

void v60BackendLink(uint8_t* site, const void* to) {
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

// The lowest bits of rn into rd from bit `at` on
static void emitPut(struct A64* e, int rd, int rn, int at, int width) {
	a64_bfm_w(e, rd, rn, (32 - at) & 31, width - 1);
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

#ifndef __x86_64__
static void emitGetFlags(struct A64* e, int rt) {
	a64(e, 0xD53B4200 | (uint32_t) rt);
}

static void emitSetFlags(struct A64* e, int rt) {
	a64(e, 0xD51B4200 | (uint32_t) rt);
}
#endif

// S and Z from the host's flags, behind a test (OV and CY are 0 then). w1 and w2 are lost
static void emitSigns(struct A64* e) {
#ifdef __x86_64__
	a64_cset_w(e, W1, A64_MI);
	a64_cset_w(e, W2, A64_EQ);
	a64_lsl_w_imm(e, RFLAGS, W1, 31);
	a64_lsl_w_imm(e, W2, W2, 30);
	a64_orr_w(e, RFLAGS, RFLAGS, W2);
#else
	emitGetFlags(e, RFLAGS);
#endif
}

// All four, behind an addition or a subtraction. w1, w2, RA and RB are lost
static void emitFlags(struct A64* e, bool sub) {
#ifdef __x86_64__
	a64_cset_w(e, W1, A64_MI);
	a64_cset_w(e, W2, A64_EQ);
	a64_cset_w(e, RA, sub ? A64_LO : A64_HS);
	a64_cset_w(e, RB, A64_VS);
	a64_lsl_w_imm(e, RFLAGS, W1, 31);
	a64_lsl_w_imm(e, W2, W2, 30);
	a64_orr_w(e, RFLAGS, RFLAGS, W2);
	a64_lsl_w_imm(e, RA, RA, CY_AT);
	a64_orr_w(e, RFLAGS, RFLAGS, RA);
	a64_lsl_w_imm(e, RB, RB, OV_AT);
	a64_orr_w(e, RFLAGS, RFLAGS, RB);
#else
	emitGetFlags(e, RFLAGS);
	if (sub) {
		a64_eor_w_imm(e, RFLAGS, RFLAGS, 1u << CY_AT);
	}
#endif
}

// --- Stubs ---

static void saveRegs(struct A64* e, bool all) {
	for (unsigned g = 0; g < 32; g++) {
		if (host[g] >= 0 && (all || host[g] < 19)) {
			a64_str_w(e, host[g], RCPU, REG_AT(g));
		}
	}
}

static void loadRegs(struct A64* e, bool all) {
	for (unsigned g = 0; g < 32; g++) {
		if (host[g] >= 0 && (all || host[g] < 19)) {
			a64_ldr_w(e, host[g], RCPU, REG_AT(g));
		}
	}
}

static const struct { uint16_t field; uint8_t bit; } flagAt[4] = {
	{ offsetof(struct V60, flags.S), 31 }, { offsetof(struct V60, flags.Z), 30 }, { offsetof(struct V60, flags.CY), CY_AT }, { offsetof(struct V60, flags.OV), OV_AT },
};

static void saveState(struct A64* e) {       // (w1 is lost)
	saveRegs(e, true);
	for (unsigned n = 0; n < 4; n++) {
		a64_ubfm_w(e, W1, RFLAGS, flagAt[n].bit, flagAt[n].bit);
		a64_strb_w(e, W1, RCPU, flagAt[n].field);
	}
	a64_str_w(e, RROOM, RCPU, AT(icount));
}

static void loadState(struct A64* e) {
	loadRegs(e, true);
	a64_mov_w_imm(e, RFLAGS, 0);
	for (unsigned n = 0; n < 4; n++) {
		a64_ldrb_w(e, W1, RCPU, flagAt[n].field);
		a64_cmp_w_imm(e, W1, 0);             // (one that comes from the status word may be more than 1)
		a64_cset_w(e, W1, A64_NE);
		emitPut(e, RFLAGS, W1, flagAt[n].bit, 1);
	}
	a64_ldr_w(e, RROOM, RCPU, AT(icount));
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
	a64_mov_x(e, RA, W1);
	emitLoadX(e, RCPU, RMAP, HEAD(cpu));
	emitLoadX(e, RREAD, RMAP, HEAD(read));
	emitLoadX(e, RWRITE, RMAP, HEAD(write));
	loadState(e);
	a64_br(e, RA);

	stubLeave = BYTES(e->p);
	a64_ldr_w(e, W0, RCPU, REG_AT(V60_PC));
	a64ins* const leave = a64_b(e);
	stubExitLink = BYTES(e->p);
	emitStoreW(e, W2, RMAP, HEAD(link));
	emitTo(leave, e->p);
	stubExit = BYTES(e->p);
	emitStoreW(e, W0, RMAP, HEAD(pc));
	saveState(e);
	a64_ldp_x(e, 19, 20, SP, 16);
	a64_ldp_x(e, 21, 22, SP, 32);
	a64_ldp_x(e, 23, 24, SP, 48);
	a64_ldp_x(e, 25, 26, SP, 64);
	a64_ldp_x(e, 27, 28, SP, 80);
	a64_ldp_x_post(e, 29, 30, SP, 96);
	a64_ret(e);

	stubDispatch = BYTES(e->p);
	a64_lsr_w_imm(e, W2, RA, 14);
	a64_eor_w(e, W2, W2, RA);
	a64_ubfm_w(e, W2, W2, 0, LOOKUP_BITS - 1);
	emitLoadX(e, W3, RMAP, HEAD(lookup));
	a64_add_x_lsl(e, W2, W3, W2, 4);
	a64_ldr_w(e, W3, W2, offsetof(struct Lookup, pc));
	a64_cmp_w(e, W3, RA);
	a64ins* const none = a64_bcond(e, A64_NE);
	a64_ldr_x(e, W2, W2, offsetof(struct Lookup, code));
	a64_br(e, W2);
	emitTo(none, e->p);
	j->miss = (void*) e->p;
	a64_mov_w(e, W0, RA);
	emitGo(e, stubExit);

	stubStep = BYTES(e->p);
	a64_stp_x_pre(e, RA, 30, SP, -16);
	a64_mov_w(e, W2, W1);
	saveState(e);
	a64_mov_w(e, W1, W2);
	a64_mov_x_imm(e, RB, (uintptr_t) v60HelpStep);
	a64_call_c(e, RB);
	loadState(e);
	a64_ldp_x_post(e, RA, 30, SP, 16);
	a64_ret(e);

	for (unsigned stores = 0; stores < 2; stores++) {
		*(stores ? &stubStore : &stubLoad) = BYTES(e->p);
		a64_stp_x_pre(e, RA, 30, SP, -16);
		saveRegs(e, false);
		a64_str_w(e, RROOM, RCPU, AT(icount));
		a64_mov_x_imm(e, RB, stores ? (uintptr_t) v60HelpStore : (uintptr_t) v60HelpLoad);
		a64_call_c(e, RB);
		loadRegs(e, false);
		a64_ldr_w(e, RROOM, RCPU, AT(icount));
		a64_ldp_x_post(e, RA, 30, SP, 16);
		a64_ret(e);
	}

	stubWritten = BYTES(e->p);
	a64_stp_x_pre(e, RA, 30, SP, -16);
	saveRegs(e, false);
	a64_mov_x_imm(e, RB, (uintptr_t) v60HelpWritten);
	a64_call_c(e, RB);
	loadRegs(e, false);
	a64_ldp_x_post(e, RA, 30, SP, 16);
	a64_ret(e);
}

bool v60BackendInit(struct Jit* j) {
	j->code = BYTES(a64_code_alloc(CODE_SIZE));
	if (!j->code) {
		return false;
	}
#ifdef __x86_64__
	static uint64_t* slots;                  // the same for all processors, as the stubs that are in use are the last one's
	slots = slots ? slots : A64Slots, A64Slots = slots;
#endif
	struct A64 e = { .p = CODE(j->code), .end = CODE(j->code + STUBS) };
	codeMemWrite();
	stubs(j, &e);
	codeMemRun();
	if (e.full) {
		return false;
	}
	__builtin___clear_cache((char*) j->code, (char*) e.p);
	j->start = j->code + STUBS;
	return true;
}

// --- What is compiled ---

static bool wantsMemory(const struct V60Operand* o) {
	return o->kind >= V60_MEM;
}

static bool steps(const struct V60Operand* o) {
	return o->kind == V60_INC || o->kind == V60_DEC;
}

static bool uses(const struct V60Operand* o, unsigned g) {
	return o->kind != V60_IMM && (o->base == g || o->index == g);
}

static bool hasTwo(unsigned kind) {
	return kind >= V60_MOV && kind <= V60_NOT1;
}

// Is any part of it at an address that is known, and in two pages?
static bool straddles(const struct Jit* j, const struct V60Operand* o, unsigned size) {
	unsigned const bytes = o->kind == V60_IND ? 4 : size;
	(void) j;
	return (o->kind == V60_MEM || o->kind == V60_IND) && o->base == V60_NONE && (o->kind == V60_IND || o->index == V60_NONE) && (o->by & (PAGE - 1)) > PAGE - bytes;
}

bool v60Whole(const struct Jit* j, const struct V60Inst* i) {
	switch (i->kind) {
	case V60_OTHER: case V60_STEP: case V60_PUSHM: case V60_POPM: case V60_PREPARE: case V60_DISPOSE: case V60_CALL: case V60_RET: return true;
	case V60_NOP: case V60_BCC: case V60_DBCC: case V60_TB: case V60_BR: case V60_BSR: case V60_RSR: return false;
	case V60_SHL: case V60_SHA: {
		int const count = i->a.kind == V60_IMM ? (int8_t) i->a.by : 99;
		if (count >= i->size * 8 || -count >= i->size * 8) {
			return true;
		}
		break;
	}
	case V60_PUSH: case V60_POP: case V60_JSR:
		if (uses(&i->a, V60_SP)) {
			return true;
		}
		break;
	default: break;
	}
	bool const two = hasTwo(i->kind);
	if ((i->kind != V60_MOVEA && i->kind != V60_JMP && i->kind != V60_JSR ? straddles(j, &i->a, i->from) : i->a.kind == V60_IND && straddles(j, &i->a, 4))
		|| (two && straddles(j, &i->b, i->size))) {
		return true;
	}
	return two && ((steps(&i->a) && uses(&i->b, i->a.base)) || (steps(&i->b) && uses(&i->a, i->b.base)));
}

// Only registers, so that nothing can lead out of the block there
static bool inside(const struct Jit* j, const struct V60Inst* i) {
	if (i->kind == V60_NOP) {
		return true;
	}
	return i->kind >= V60_MOV && i->kind <= V60_TEST && !v60Whole(j, i) && (i->kind == V60_MOVEA ? i->a.kind == V60_MEM : !wantsMemory(&i->a))
		&& (!hasTwo(i->kind) || !wantsMemory(&i->b));
}

// --- Blocks ---

enum Fresh { NOTHING, SUM, DIFFERENCE, SIGNS };  // what the host's flags are of; SIGNS: all but CY

struct Ctx {
	struct Jit* j;
	struct Block* b;
	const struct V60Inst* i;
	struct A64 e, c;     // the body, and the cold code
	uint32_t cost;       // clocks not taken from RROOM yet, without the instruction's own
	uint32_t reach;
	a64ins* slow[12];    // to where the processor itself runs the instruction
	unsigned slows;
	a64ins* back;        // from where a write to a program is looked at
	struct { uint8_t reg; int8_t by; } bumps[2];
	unsigned bumped;
	enum Fresh fresh;
	bool flags;          // does anything see the flags that this instruction makes?
	bool failed;
};

static void takeRoom(struct A64* e, uint32_t cost) {
	if (cost) {
		a64_sub_w_imm(e, RROOM, RROOM, cost);
	}
}

static void goLink(struct Ctx* x, struct A64* e, uint32_t target) {
	uint32_t number;
	struct Link* const l = v60JitLink(x->j, x->b, target, &number);
	if (!l) {
		x->failed = true;
		return;
	}
	l->site = BYTES(a64_link_site(e));
	l->stub = BYTES(x->c.p);
	a64_mov_w_imm(&x->c, W0, target);
	a64_mov_w_imm(&x->c, W2, number);
	emitGo(&x->c, stubExitLink);
}

static void addSlow(struct Ctx* x, a64ins* site) {
	if (x->slows == sizeof(x->slow) / sizeof(x->slow[0])) {
		x->failed = true;
		return;
	}
	x->slow[x->slows++] = site;
}

// The instruction's cold code: given to the processor itself, from which it comes back behind it. The host's flags are as they are here then
static void closeInst(struct Ctx* x) {
	struct A64* const c = &x->c;
	if (!x->slows && !x->back) {
		return;
	}
	if (x->slows) {
		for (unsigned n = 0; n < x->slows; n++) {
			emitTo(x->slow[n], c->p);
		}
		bool const jumps = x->i->kind == V60_OTHER || x->i->kind >= V60_BR;
		takeRoom(c, x->cost);
		a64_mov_w_imm(c, W0, x->i->pc);
		a64_mov_w_imm(c, W1, jumps ? (uint32_t) NOWHERE : x->i->pc + x->i->length);
		emitCall(c, stubStep);
		a64ins* const good = a64_cbz_w(c, W0);
		emitGo(c, stubLeave);
		emitTo(good, c->p);
		if (jumps) {
			a64_ldr_w(c, RA, RCPU, REG_AT(V60_PC));
			emitGo(c, stubDispatch);
		} else {
			a64_add_w_imm(c, RROOM, RROOM, x->cost + STEP);
		}
		x->slows = 0;
		if (jumps && !x->back) {
			return;
		}
	}
	if (x->back) {
		emitTo(x->back, c->p);
		x->back = NULL;
	}
#ifdef __x86_64__
	x->fresh = NOTHING;
#else
	if (x->fresh == DIFFERENCE) {
		a64_eor_w_imm(c, W1, RFLAGS, 1u << CY_AT);
		emitSetFlags(c, W1);
	} else if (x->fresh) {
		emitSetFlags(c, RFLAGS);
	}
#endif
	emitGo(c, x->e.p);
}

// --- Registers ---

static int getReg(struct A64* e, unsigned g, int spare) {
	if (host[g] >= 0) {
		return host[g];
	}
	a64_ldr_w(e, spare, RCPU, REG_AT(g));
	return spare;
}

static void putReg(struct A64* e, unsigned g, int from, unsigned size) {
	if (host[g] < 0) {
		(size == 4 ? a64_str_w : size == 2 ? a64_strh_w : a64_strb_w)(e, from, RCPU, REG_AT(g));
	} else if (size < 4) {
		emitPut(e, host[g], from, 0, 8 * (int) size);
	} else if (host[g] != from) {
		a64_mov_w(e, host[g], from);
	}
}

static void addReg(struct A64* e, unsigned g, int by) {  // (w1 is lost)
	int const r = getReg(e, g, W1);
	(by < 0 ? a64_sub_w_imm : a64_add_w_imm)(e, r, r, (uint32_t) (by < 0 ? -by : by));
	putReg(e, g, r, 4);
}

static void bumps(struct Ctx* x, struct A64* e) {
	for (unsigned n = 0; n < x->bumped; n++) {
		addReg(e, x->bumps[n].reg, x->bumps[n].by);
	}
}

static void applyBumps(struct Ctx* x) {
	bumps(x, &x->e);
	x->bumped = 0;
}

// --- Memory ---

struct Where {
	bool known;
	uint32_t at;
	int reg;             // w0, or a register of the program's
};

static struct Where sum(struct Ctx* x, int r, uint32_t by, unsigned index, unsigned size) {  // r: -1 for none
	struct A64* const e = &x->e;
	if (r < 0 && index == V60_NONE) {
		return (struct Where) { .known = true, .at = by };
	}
	if (r < 0) {
		a64_mov_w_imm(e, W0, by);
		r = W0;
	} else if (by) {
		emitAdd(e, W0, r, by);
		r = W0;
	}
	if (index != V60_NONE) {
		int n = getReg(e, index, W1);
		if (size > 1) {
			a64_lsl_w_imm(e, W1, n, size == 2 ? 1 : 2);
			n = W1;
		}
		a64_add_w(e, W0, r, n);
		r = W0;
	}
	return (struct Where) { .reg = r };
}

struct Place {                               // x1 is the page
	bool known;
	uint32_t in;                             // or it's in w2
};

static struct Place page(struct Ctx* x, const struct Where* w, unsigned size, int table) {
	struct A64* const e = &x->e;
	struct Place p = { .known = w->known, .in = w->at & (PAGE - 1) };
	if (w->known) {
		uint32_t const n = (w->at & ((1u << x->reach) - 1)) >> PAGE_BITS;
		if (n * 8 <= 32760) {
			a64_ldr_x(e, W1, table, n * 8);
		} else {
			a64_mov_w_imm(e, W1, n);
			a64_ldr_x_reg_lsl3(e, W1, table, W1);
		}
	} else {
		a64_ubfm_w(e, W1, w->reg, PAGE_BITS, (int) x->reach - 1);
		a64_ldr_x_reg_lsl3(e, W1, table, W1);
	}
	addSlow(x, a64_cbz_x(e, W1));
	if (!w->known) {
		a64_ubfm_w(e, W2, w->reg, 0, PAGE_BITS - 1);
		if (size > 1) {
			a64_cmp_w_imm(e, W2, PAGE - size);
			addSlow(x, a64_bcond(e, A64_HI));
		}
	}
	return p;
}

static void load(struct Ctx* x, const struct Where* w, unsigned size, int to) {
	struct A64* const e = &x->e;
	struct Place const p = page(x, w, size, RREAD);
	if (p.known && p.in % size == 0) {
		(size == 4 ? a64_ldr_w : size == 2 ? a64_ldrh_w : a64_ldrb_w)(e, to, W1, p.in);
	} else {
		if (p.known) {
			a64_mov_w_imm(e, W2, p.in);
		}
		(size == 4 ? a64_ldr_w_reg : size == 2 ? a64_ldrh_w_reg : a64_ldrb_w_reg)(e, to, W1, W2);
	}
}

static void addressTo(struct A64* c, const struct Where* w) {
	if (w->known) {
		a64_mov_w_imm(c, W0, w->at);
	} else if (w->reg != W0) {
		a64_mov_w(c, W0, w->reg);
	}
}

// The instruction's only access that isn't surely to plain memory: if it's to something else, a helper makes it, and the rest is as ever
static void loadAny(struct Ctx* x, const struct Where* w, unsigned size, int to) {
	struct A64* const c = &x->c;
	unsigned const before = x->slows;
	load(x, w, size, to);
	while (x->slows > before) {
		emitTo(x->slow[--x->slows], c->p);
	}
	takeRoom(c, x->cost + STEP);
	addressTo(c, w);
	a64_mov_w_imm(c, W1, size);
	emitCall(c, stubLoad);
	emitLoadW(c, W1, RMAP, HEAD(leaves));
	a64ins* const leave = a64_cbnz_w(c, W1);
	a64_mov_w(c, to, W0);
	a64_add_w_imm(c, RROOM, RROOM, x->cost + STEP);
	emitGo(c, x->e.p);
	emitTo(leave, c->p);
	a64_add_w_imm(c, RROOM, RROOM, STEP);    // (which it takes once more)
	a64_mov_w_imm(c, W0, x->i->pc);
	a64_mov_w_imm(c, W1, (uint32_t) NOWHERE);
	emitCall(c, stubStep);
	emitGo(c, stubLeave);
}

struct Value {
	bool known;
	uint32_t v;
	int reg;             // (its upper bits may be anything)
};

// Where to store, into x3: nothing can go wrong from here on
static void locate(struct Ctx* x, const struct Where* w, unsigned size) {
	struct Place const p = page(x, w, size, RWRITE);
	if (p.known) {
		a64_add_x_imm(&x->e, W3, W1, p.in);
	} else {
		a64_add_x(&x->e, W3, W1, W2);
	}
}

// ... or, for an instruction that does nothing else then but let registers move on, by a helper. Leads to its end
static a64ins* locateAny(struct Ctx* x, const struct Where* w, unsigned size, const struct Value* v) {
	struct A64* const c = &x->c;
	unsigned const before = x->slows;
	locate(x, w, size);
	while (x->slows > before) {
		emitTo(x->slow[--x->slows], c->p);
	}
	takeRoom(c, x->cost + STEP);
	if (v->known) {
		a64_mov_w_imm(c, W2, v->v);
	} else {
		a64_mov_w(c, W2, v->reg);
	}
	addressTo(c, w);
	a64_mov_w_imm(c, W1, size);
	emitCall(c, stubStore);
	bumps(x, c);
	emitLoadW(c, W1, RMAP, HEAD(leaves));
	a64ins* const leave = a64_cbnz_w(c, W1);
	a64_add_w_imm(c, RROOM, RROOM, x->cost + STEP);
	a64ins* const back = a64_b(c);
	emitTo(leave, c->p);
	a64_mov_w_imm(c, W0, x->i->pc + x->i->length);
	emitGo(c, stubExit);
	return back;
}

// The last that an instruction does. to: where it goes on, or RA has it
static void store(struct Ctx* x, int from, unsigned size, bool byReg, uint32_t to) {
	struct A64* const e = &x->e;
	struct A64* const c = &x->c;
	(size == 4 ? a64_str_w : size == 2 ? a64_strh_w : a64_strb_w)(e, from, W3, 0);
	a64_ubfm_w(e, W2, W3, V60_MAP_SHIFT, V60_MAP_SHIFT + 15);
	a64_ldrb_w_reg(e, W2, RMAP, W2);
	emitTo(a64_cbnz_w(e, W2), c->p);         // was there a program?
	a64_mov_x(c, W0, W3);
	a64_mov_w_imm(c, W1, size);
	emitCall(c, stubWritten);
	x->back = a64_cbz_w(c, W0);
	takeRoom(c, x->cost + STEP);
	if (byReg) {
		a64_mov_w(c, W0, RA);
	} else {
		a64_mov_w_imm(c, W0, to);
	}
	emitGo(c, stubExit);
}

static struct Where where(struct Ctx* x, const struct V60Operand* o, unsigned size) {
	struct A64* const e = &x->e;
	int const base = o->base == V60_NONE ? -1 : getReg(e, o->base, W0);
	if (steps(o)) {
		x->bumps[x->bumped].reg = o->base, x->bumps[x->bumped++].by = (int8_t) (o->kind == V60_INC ? (int) size : -(int) size);
		return sum(x, base, o->kind == V60_INC ? 0 : 0u - size, V60_NONE, 1);
	} else if (o->kind == V60_IND) {
		struct Where const at = sum(x, base, o->by, V60_NONE, 1);
		load(x, &at, 4, W0);
		return sum(x, W0, o->then, o->index, size);
	}
	return sum(x, base, o->by, o->index, size);
}

static struct Value value(struct Ctx* x, const struct V60Operand* o, unsigned size, int spare, bool only) {
	if (o->kind == V60_IMM) {
		return (struct Value) { .known = true, .v = o->by };
	} else if (o->kind == V60_REG) {
		return (struct Value) { .reg = getReg(&x->e, o->base, spare) };
	}
	struct Where const w = where(x, o, size);
	(only ? loadAny : load)(x, &w, size, spare);
	return (struct Value) { .reg = spare };
}

static int asReg(struct A64* e, const struct Value* v, int spare) {
	if (!v->known) {
		return v->reg;
	}
	a64_mov_w_imm(e, spare, v->v);
	return spare;
}

// --- Instructions ---

static uint32_t next(const struct V60Inst* i) {
	return i->pc + i->length;
}

// What is in w0 to an operand that may be read and written: located is whether x3 has its place
static void result(struct Ctx* x, const struct V60Operand* o, unsigned size) {
	applyBumps(x);
	if (o->kind == V60_REG) {
		putReg(&x->e, o->base, W0, size);
	} else {
		store(x, W0, size, false, next(x->i));
	}
}

static void move(struct Ctx* x, const struct V60Inst* i) {
	struct A64* const e = &x->e;
	unsigned const g = i->b.base;
	struct Value v;
	if (i->kind == V60_MOVEA) {
		struct Where const w = where(x, &i->a, i->from);
		v = (struct Value) { .known = w.known, .v = w.at, .reg = w.reg };
		if (!w.known && (wantsMemory(&i->b) || steps(&i->a))) {  // (w0 is wanted, or the register moves on)
			a64_mov_w(e, RA, w.reg);
			v.reg = RA;
		}
	} else {
		bool const straight = wantsMemory(&i->a) && i->b.kind == V60_REG && i->size == 4 && host[g] >= 0;
		int const to = straight ? host[g] : RA;
		v = value(x, &i->a, i->from, to, i->b.kind == V60_REG);
		if (v.known && i->from < i->size) {
			uint32_t const all = (1u << 8 * i->from) - 1;
			v.v = i->from == 1 ? (i->sign ? (uint32_t) (int8_t) v.v : v.v & all) : i->sign ? (uint32_t) (int16_t) v.v : v.v & all;
		} else if (i->from < i->size && (i->sign || i->a.kind == V60_REG)) {
			(i->from == 1 ? (i->sign ? a64_sxtb_w : a64_uxtb_w) : i->sign ? a64_sxth_w : a64_uxth_w)(e, to, v.reg);
			v.reg = to;
		}
	}
	if (i->b.kind == V60_REG) {
		applyBumps(x);
		if (v.known && i->size == 4 && host[g] >= 0) {
			a64_mov_w_imm(e, host[g], v.v);
		} else {
			putReg(e, g, asReg(e, &v, W0), i->size);
		}
		return;
	}
	struct Where const w = where(x, &i->b, i->size);
	a64ins* const other = locateAny(x, &w, i->size, &v);
	int const from = asReg(e, &v, RA);
	applyBumps(x);
	store(x, from, i->size, false, next(i));
	emitTo(other, e->p);
}

// The flags of a result whose highest bit is the register's, but for CY, which RB has as a bit; ov: so has RA OV
static void signs(struct Ctx* x, int top, bool ov) {
	struct A64* const e = &x->e;
	if (!x->flags) {
		return;
	}
	a64_tst_w(e, top, top);
	emitSigns(e);
	emitPut(e, RFLAGS, RB, CY_AT, 1);
	if (ov) {
		emitPut(e, RFLAGS, RA, OV_AT, 1);
	}
#ifndef __x86_64__
	x->fresh = ov ? NOTHING : SIGNS;
#endif
}

static void keepCarry(struct Ctx* x) {
	if (x->flags) {
		a64_ubfm_w(&x->e, RB, RFLAGS, CY_AT, CY_AT);
	}
}

static int toTop(struct A64* e, int to, int from, unsigned shift) {
	if (!shift) {
		return from;
	}
	a64_lsl_w_imm(e, to, from, (int) shift);
	return to;
}

static void operate(struct Ctx* x, const struct V60Inst* i) {
	struct A64* const e = &x->e;
	unsigned const size = i->size, shift = 32 - 8 * size;
	struct V60Operand const one = { .kind = V60_IMM, .by = 1 };
	bool const single = i->kind == V60_UP || i->kind == V60_DOWN || i->kind == V60_TEST;
	const struct V60Operand* const oa = i->kind == V60_UP || i->kind == V60_DOWN ? &one : &i->a;
	const struct V60Operand* const ob = single ? &i->a : &i->b;
	unsigned const kind = i->kind == V60_UP ? V60_ADD : i->kind == V60_DOWN ? V60_SUB : i->kind;
	struct Value a = { 0 }, b = { 0 };
	if (kind != V60_TEST) {
		a = value(x, oa, i->from, RA, ob->kind == V60_REG || ob->kind == V60_IMM);
	}
	bool const writes = v60Writes(kind), reads = kind != V60_NOT && kind != V60_NEG;
	if (ob->kind == V60_REG || ob->kind == V60_IMM) {
		if (reads) {
			b = value(x, ob, size, RB, false);
		}
	} else {
		struct Where const w = where(x, ob, size);
		if (reads) {
			(!writes && !wantsMemory(oa) ? loadAny : load)(x, &w, size, RB);
			b.reg = RB;
		}
		if (writes) {
			locate(x, &w, size);
		}
	}
	int const rb = reads ? asReg(e, &b, RB) : 0;
	switch (kind) {
	case V60_ADD: case V60_SUB: case V60_CMP: {
		bool const add = kind == V60_ADD;
		if (a.known && size == 4 && a.v < 4096) {
			(add ? a64_adds_w_imm : a64_subs_w_imm)(e, W0, rb, a.v);
		} else {
			int ra;
			if (a.known) {
				a64_mov_w_imm(e, W2, a.v << shift);
				ra = W2;
			} else {
				ra = toTop(e, W2, a.reg, shift);
			}
			(add ? a64_adds_w : a64_subs_w)(e, W0, toTop(e, W1, rb, shift), ra);
		}
		if (x->flags) {
			emitFlags(e, !add);
#ifndef __x86_64__
			x->fresh = add ? SUM : DIFFERENCE;
#endif
		}
		if (writes && shift) {
			a64_lsr_w_imm(e, W0, W0, (int) shift);
		}
		break;
	}
	case V60_NEG:
		a64_mov_w_imm(e, W1, 0);
		a64_subs_w(e, W0, W1, toTop(e, W2, asReg(e, &a, RA), shift));
		if (x->flags) {
			emitFlags(e, true);
#ifndef __x86_64__
			x->fresh = DIFFERENCE;
#endif
		}
		if (shift) {
			a64_lsr_w_imm(e, W0, W0, (int) shift);
		}
		break;
	case V60_TEST:
		a64_mov_w(e, W1, rb);
		a64_tst_w(e, toTop(e, W1, W1, shift), W1);
		emitSigns(e);
#ifndef __x86_64__
		x->fresh = SIGNS;
#endif
		break;
	case V60_AND: case V60_OR: case V60_XOR:
		(kind == V60_AND ? a64_and_w : kind == V60_OR ? a64_orr_w : a64_eor_w)(e, W0, rb, asReg(e, &a, RA));
		keepCarry(x);
		signs(x, toTop(e, W1, W0, shift), false);
		break;
	case V60_NOT:
		a64_mvn_w(e, W0, asReg(e, &a, RA));
		keepCarry(x);
		signs(x, toTop(e, W1, W0, shift), false);
		break;
	case V60_MUL: case V60_MULU: {
		bool const with = kind == V60_MUL;
		int const ra = asReg(e, &a, RA);
		if (size == 4) {
			(with ? a64_smull : a64_umull)(e, W0, rb, ra);
			a64_lsr_x_imm(e, W1, W0, 32);
			if (with) {
				a64_asr_w_imm(e, W2, W0, 31);
				a64_cmp_w(e, W1, W2);
			} else {
				a64_cmp_w_imm(e, W1, 0);
			}
		} else {
			(size == 2 ? (with ? a64_sxth_w : a64_uxth_w) : with ? a64_sxtb_w : a64_uxtb_w)(e, W1, rb);
			(size == 2 ? (with ? a64_sxth_w : a64_uxth_w) : with ? a64_sxtb_w : a64_uxtb_w)(e, W2, ra);
			a64_mul_w(e, W0, W1, W2);
			if (with) {
				(size == 2 ? a64_sxth_w : a64_sxtb_w)(e, W1, W0);
				a64_cmp_w(e, W1, W0);
			} else {
				a64_lsr_w_imm(e, W1, W0, 8 * (int) size);
				a64_cmp_w_imm(e, W1, 0);
			}
		}
		if (x->flags) {
			a64_cset_w(e, RA, A64_NE);
			keepCarry(x);
			signs(x, toTop(e, W1, W0, shift), true);
		}
		break;
	}
	case V60_SHL: case V60_SHA: {
		int const count = (int8_t) a.v;
		int const top = toTop(e, W1, rb, shift);
		bool const ov = kind == V60_SHA && count > 0;
		if (!count) {
			a64_mov_w(e, W0, rb);
			a64_mov_w_imm(e, RB, 0);
		} else if (count > 0) {
			a64_lsl_w_imm(e, W0, top, count);
			if (x->flags) {
				if (ov) {                        // has the sign changed on the way?
					a64_asr_w_imm(e, W2, top, 31 - count);
					a64_add_w_imm(e, W2, W2, 1);
					a64_cmp_w_imm(e, W2, 1);
					a64_cset_w(e, RA, A64_HI);
				}
				a64_ubfm_w(e, RB, top, 32 - count, 32 - count);
			}
			if (shift) {
				a64_lsr_w_imm(e, W0, W0, (int) shift);
			}
		} else {
			(kind == V60_SHA ? a64_asr_w_imm : a64_lsr_w_imm)(e, W0, top, (int) shift - count);
			if (x->flags) {
				a64_ubfm_w(e, RB, top, (int) shift - count - 1, (int) shift - count - 1);
			}
		}
		signs(x, toTop(e, W1, W0, shift), ov);
		break;
	}
	case V60_TEST1: case V60_SET1: case V60_CLR1: case V60_NOT1: {
		int mask = W2;
		if (a.known) {
			unsigned const n = a.v & 31;
			a64_ubfm_w(e, W1, rb, (int) n, (int) n);
			if (kind == V60_SET1) {
				a64_orr_w_imm(e, W0, rb, 1u << n);
			} else if (kind == V60_CLR1) {
				a64_and_w_imm(e, W0, rb, ~(1u << n));
			} else if (kind == V60_NOT1) {
				a64_eor_w_imm(e, W0, rb, 1u << n);
			}
		} else {
			a64_mov_w_imm(e, W2, 1);
			a64_lslv_w(e, W2, W2, a.reg);
			a64_lsrv_w(e, W1, rb, a.reg);
			if (kind == V60_SET1) {
				a64_orr_w(e, W0, rb, mask);
			} else if (kind == V60_CLR1) {
				a64_mvn_w(e, W2, W2);
				a64_and_w(e, W0, rb, mask);
			} else if (kind == V60_NOT1) {
				a64_eor_w(e, W0, rb, mask);
			}
		}
		if (x->flags) {
			emitPut(e, RFLAGS, W1, CY_AT, 1);
			a64_mvn_w(e, W1, W1);
			emitPut(e, RFLAGS, W1, 30, 1);
		}
		break;
	}
	default: x->failed = true; break;
	}
	if (writes) {
		result(x, ob, size);
	} else {
		applyBumps(x);
	}
}

// Leads to its return where `cond` holds. (Not the block's end: the host's flags stay as they are)
static a64ins* branch(struct Ctx* x, unsigned cond) {
	static const int8_t behind[4][16] = {
		[NOTHING] = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 },
		[SUM] = { A64_VS, A64_VC, A64_HS, A64_LO, A64_EQ, A64_NE, -1, -1, A64_MI, A64_PL, -1, -1, A64_LT, A64_GE, A64_LE, A64_GT },
		[DIFFERENCE] = { A64_VS, A64_VC, A64_LO, A64_HS, A64_EQ, A64_NE, A64_LS, A64_HI, A64_MI, A64_PL, -1, -1, A64_LT, A64_GE, A64_LE, A64_GT },
		[SIGNS] = { A64_VS, A64_VC, -1, -1, A64_EQ, A64_NE, -1, -1, A64_MI, A64_PL, -1, -1, A64_LT, A64_GE, A64_LE, A64_GT },
	};
	struct A64* const e = &x->e;
	int const straight = behind[x->fresh][cond];
	if (straight >= 0) {
		return a64_bcond(e, straight);
	}
	x->fresh = NOTHING;
	static const uint32_t bits[8] = { 1u << OV_AT, 1u << CY_AT, 1u << 30, 1u << CY_AT | 1u << 30, 1u << 31, 0, 1u << 31, 3u << 30 };
	int from = RFLAGS;
	if (cond >= V60_LT) {                    // S other than OV
		a64_lsl_w_imm(e, W1, RFLAGS, 31 - OV_AT);
		a64_eor_w(e, W1, W1, RFLAGS);
		from = W1;
	}
	emitTest(e, from, bits[cond >> 1]);
	return a64_bcond(e, cond & 1 ? A64_EQ : A64_NE);
}

static bool seen(const struct Jit* j, const struct V60Inst* in, unsigned count, unsigned n) {  // are its flags?
	bool const single = in[n].kind == V60_UP || in[n].kind == V60_DOWN;
	if ((single || v60Writes(in[n].kind)) && wantsMemory(single ? &in[n].a : &in[n].b)) {
		return true;                         // it may write over what is behind it here, and then the block is left at once
	}
	for (unsigned k = n + 1; k < count; k++) {
		if (!inside(j, &in[k])) {
			return true;
		}
		switch (in[k].kind) {
		case V60_ADD: case V60_SUB: case V60_CMP: case V60_NEG: case V60_UP: case V60_DOWN: case V60_TEST: return false;
		default: break;
		}
	}
	return true;
}

bool v60BackendCompile(struct Jit* j, struct Block* b, const struct V60Inst* in, unsigned count) {
	codeMemWrite();
	struct Ctx x = { .j = j, .b = b, .reach = j->host.reach,
		.e = { .p = CODE(j->hot), .end = CODE(j->hotEnd) }, .c = { .p = CODE(j->cold), .end = CODE(j->coldEnd) } };
	struct A64* const e = &x.e;
	struct A64* const c = &x.c;
	bool ended = false;
	b->entry = j->hot;
	if (!b->careful) {
		a64_cmp_w_imm(e, RROOM, (count - 1) * STEP);
		emitTo(a64_bcond(e, A64_LE), c->p);
		b->late = BYTES(a64_link_site(c));
		a64_mov_w_imm(c, W0, b->pc);
		emitGo(c, stubExit);
	}
	for (unsigned n = 0; n < count; n++, x.cost += STEP) {
		const struct V60Inst* const i = &in[n];
		x.i = i;
		if (b->careful) {
			a64_cmp_w_imm(e, RROOM, x.cost);
			emitTo(a64_bcond(e, A64_LE), c->p);
			takeRoom(c, x.cost);
			a64_mov_w_imm(c, W0, i->pc);
			emitGo(c, stubExit);
			x.fresh = NOTHING;
		}
		if (v60Whole(j, i)) {
			x.fresh = NOTHING;
			addSlow(&x, a64_b(e));
			ended = i->kind == V60_OTHER || i->kind >= V60_BR;
			closeInst(&x);
			continue;
		}
		if (i->kind != V60_BCC) {
			x.fresh = NOTHING;
		}
		switch (i->kind) {
		case V60_NOP: break;
		case V60_MOV: case V60_MOVEA: move(&x, i); break;
		case V60_PUSH: {
			struct Value const v = value(&x, &i->a, 4, RA, false);
			struct Where const w = sum(&x, host[V60_SP], 0u - 4, V60_NONE, 1);
			locate(&x, &w, 4);
			int const from = asReg(e, &v, RA);
			applyBumps(&x);
			addReg(e, V60_SP, -4);
			store(&x, from, 4, false, next(i));
			break;
		}
		case V60_POP: {
			struct Where const top = { .reg = host[V60_SP] };
			load(&x, &top, 4, RA);
			if (i->a.kind == V60_REG) {
				addReg(e, V60_SP, 4);
				putReg(e, i->a.base, RA, 4);
			} else {
				struct Where const w = where(&x, &i->a, 4);
				locate(&x, &w, 4);
				applyBumps(&x);
				addReg(e, V60_SP, 4);
				store(&x, RA, 4, false, next(i));
			}
			break;
		}
		case V60_BCC: {
			a64ins* const site = branch(&x, i->cond);
			emitTo(site, c->p);
			takeRoom(c, x.cost + STEP);
			goLink(&x, c, i->to);
			break;
		}
		case V60_DBCC: case V60_TB: {
			unsigned const g = i->a.base;
			a64ins* skip = NULL;
			a64ins* site;
			if (i->kind == V60_DBCC) {
				addReg(e, g, -1);
			}
			int const r = getReg(e, g, W1);
			if (i->kind == V60_TB) {
				site = a64_cbz_w(e, r);
			} else if (i->cond == V60_ALWAYS) {
				site = a64_cbnz_w(e, r);
			} else {
				skip = a64_cbz_w(e, r);
				site = branch(&x, i->cond);
			}
			emitTo(site, c->p);
			takeRoom(c, x.cost + STEP);
			goLink(&x, c, i->to);
			if (skip) {
				emitTo(skip, e->p);
			}
			break;
		}
		case V60_BR:
			takeRoom(e, x.cost + STEP);
			goLink(&x, e, i->to);
			ended = true;
			break;
		case V60_JMP: case V60_JSR: case V60_BSR: {
			struct Where to = { .known = true, .at = i->to };
			if (i->kind != V60_BSR) {
				to = where(&x, &i->a, 1);
			}
			if (!to.known) {
				a64_mov_w(e, RA, to.reg);
			}
			if (i->kind != V60_JMP) {
				struct Where const w = sum(&x, host[V60_SP], 0u - 4, V60_NONE, 1);
				locate(&x, &w, 4);
				applyBumps(&x);
				addReg(e, V60_SP, -4);
				a64_mov_w_imm(e, RB, next(i));
				store(&x, RB, 4, !to.known, to.at);
			}
			applyBumps(&x);
			closeInst(&x);
			takeRoom(e, x.cost + STEP);
			if (to.known) {
				goLink(&x, e, to.at);
			} else {
				emitGo(e, stubDispatch);
			}
			ended = true;
			break;
		}
		case V60_RSR: {
			struct Where const top = { .reg = host[V60_SP] };
			load(&x, &top, 4, RA);
			addReg(e, V60_SP, 4);
			closeInst(&x);
			takeRoom(e, x.cost + STEP);
			emitGo(e, stubDispatch);
			ended = true;
			break;
		}
		default:
			x.flags = b->careful || seen(j, in, count, n);
			operate(&x, i);
			break;
		}
		closeInst(&x);
	}
	if (!ended) {
		takeRoom(e, x.cost);
		goLink(&x, e, next(&in[count - 1]));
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
		v60BackendLink(b->out[n].site, b->out[n].stub);
	}
	codeMemRun();
	return true;
}

#endif
