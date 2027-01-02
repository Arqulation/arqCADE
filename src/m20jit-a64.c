/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The 68020 recompiler's backend for AArch64, and through Arqulators' x64a64.h for x86-64 as well, where it can be checked against the processor itself.
//
// All registers are in the host's (or in slots, where that has too few); the flags are together in one, as the host has its own, but for X. An instruction
// changes registers, flags or memory only once all of its accesses are known to be to plain memory: until then it can be given to the processor itself, whole.

#include "m20jit-internal.h"

#if M20_JIT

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
	RTWICE = 18,         // whether the first operand's longword is across two of the bus's, until its clocks are taken
	RX = 23,             // X, 0 or 1
	RWRITE = 24,
	RFLAGS = 25,         // N, Z, C and V as bits 31 to 28
	RROOM = 26,          // the clocks left, but for those that the block has still to take off
	RCPU = 27,
	RREAD = 28,
	RMAP = 29,
	C_AT = 29, V_AT = 28,
	BUS = 3,             // clocks of a bus cycle
	SP_ = 15,            // the program's stack pointer
};

// w4 to w15 are lost in calls
static const int8_t host[16] = { 5, 6, 4, 7, 8, 9, 10, 11, 19, 20, 12, 13, 14, 15, 21, 22 };

#define AT(field) ((uint32_t) offsetof(struct M68020, field))
#define REG_AT(g) (AT(r) + 4 * (uint32_t) (g))

static uint8_t* stubExit;     // w0 the address
static uint8_t* stubExitLink; // w0 the address, w2 the link's number
static uint8_t* stubLeave;    // the address is the processor's program counter
static uint8_t* stubDispatch; // RA the address
static uint8_t* stubLoad;     // w0 the address, w1 the size
static uint8_t* stubStep;     // w0 the address, w3 where it goes on, w2 the most clocks
static uint8_t* stubWritten;  // x0 where in the host's memory, w1 the size

#define BYTES(p) ((uint8_t*) (p))
#define CODE(p) ((a64ins*) (void*) (p))

void m20BackendLink(uint8_t* site, const void* to) {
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

// N and Z from the host's flags, behind a test (V and C are 0 then). w1 and w2 are lost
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
	a64_lsl_w_imm(e, RA, RA, C_AT);
	a64_orr_w(e, RFLAGS, RFLAGS, RA);
	a64_lsl_w_imm(e, RB, RB, V_AT);
	a64_orr_w(e, RFLAGS, RFLAGS, RB);
#else
	emitGetFlags(e, RFLAGS);
	if (sub) {
		a64_eor_w_imm(e, RFLAGS, RFLAGS, 1u << C_AT);
	}
#endif
}

// --- Stubs ---

static void saveRegs(struct A64* e, bool all) {
	for (unsigned g = 0; g < 16; g++) {
		if (all || host[g] < 19) {
			a64_str_w(e, host[g], RCPU, REG_AT(g));
		}
	}
}

static void loadRegs(struct A64* e, bool all) {
	for (unsigned g = 0; g < 16; g++) {
		if (all || host[g] < 19) {
			a64_ldr_w(e, host[g], RCPU, REG_AT(g));
		}
	}
}

static void saveState(struct A64* e) {       // (w1 is lost)
	saveRegs(e, true);
	a64_and_w_imm(e, W1, RFLAGS, 1u << 31);
	a64_str_w(e, W1, RCPU, AT(n));
	a64_ubfm_w(e, W1, RFLAGS, 30, 30);
	a64_eor_w_imm(e, W1, W1, 1);
	a64_str_w(e, W1, RCPU, AT(z));
	a64_ubfm_w(e, W1, RFLAGS, C_AT, C_AT);
	a64_str_w(e, W1, RCPU, AT(c));
	a64_ubfm_w(e, W1, RFLAGS, V_AT, V_AT);
	a64_lsl_w_imm(e, W1, W1, 31);
	a64_str_w(e, W1, RCPU, AT(v));
	a64_str_w(e, RX, RCPU, AT(x));
	emitStoreW(e, RROOM, RMAP, HEAD(room));
}

static void loadState(struct A64* e) {
	loadRegs(e, true);
	a64_ldr_w(e, W1, RCPU, AT(n));
	a64_and_w_imm(e, RFLAGS, W1, 1u << 31);
	a64_ldr_w(e, W1, RCPU, AT(z));
	a64_cmp_w_imm(e, W1, 0);
	a64_cset_w(e, W1, A64_EQ);
	emitPut(e, RFLAGS, W1, 30, 1);
	a64_ldr_w(e, W1, RCPU, AT(c));
	emitPut(e, RFLAGS, W1, C_AT, 1);
	a64_ldr_w(e, W1, RCPU, AT(v));
	a64_lsr_w_imm(e, W1, W1, 31);
	emitPut(e, RFLAGS, W1, V_AT, 1);
	a64_ldr_w(e, RX, RCPU, AT(x));
	a64_and_w_imm(e, RX, RX, 1);
	emitLoadW(e, RROOM, RMAP, HEAD(room));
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
	a64_ldr_w(e, W0, RCPU, AT(pc));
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
	saveState(e);
	a64_mov_w(e, W1, W3);
	a64_mov_x_imm(e, RB, (uintptr_t) m20HelpStep);
	a64_call_c(e, RB);
	loadState(e);
	a64_ldp_x_post(e, RA, 30, SP, 16);
	a64_ret(e);

	stubLoad = BYTES(e->p);
	a64_stp_x_pre(e, RA, 30, SP, -16);
	saveRegs(e, false);
	emitStoreW(e, RROOM, RMAP, HEAD(room));
	a64_mov_x_imm(e, RB, (uintptr_t) m20HelpLoad);
	a64_call_c(e, RB);
	loadRegs(e, false);
	emitLoadW(e, RROOM, RMAP, HEAD(room));
	a64_ldp_x_post(e, RA, 30, SP, 16);
	a64_ret(e);

	stubWritten = BYTES(e->p);
	a64_stp_x_pre(e, RA, 30, SP, -16);
	saveRegs(e, false);
	a64_mov_x_imm(e, RB, (uintptr_t) m20HelpWritten);
	a64_call_c(e, RB);
	loadRegs(e, false);
	a64_ldp_x_post(e, RA, 30, SP, 16);
	a64_ret(e);
}

bool m20BackendInit(struct Jit* j) {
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

int32_t m20Cost(const struct M20Inst* i) {
	if (i->kind == M20C_STEP) {
		return 0;
	}
	return i->clocks + BUS * (int32_t) m20cCycles(i);
}

int32_t m20Most(const struct M20Inst* i) {
	if (i->kind == M20C_STEP || i->kind == M20C_OTHER) {
		return 140;                          // (a long division, with an operand from memory)
	}
	return m20Cost(i) + BUS * (int32_t) m20cCycles(i) + (i->kind == M20C_DBCC ? i->more : 0);
}

static bool inMemory(const struct M20Operand* o) {
	return o->kind >= M20C_MEM;
}

static bool steps(const struct M20Operand* o) {
	return o->kind == M20C_INC || o->kind == M20C_DEC;
}

static bool uses(const struct M20Operand* o, unsigned g) {
	return o->kind != M20C_IMM && (o->reg == g || (o->kind == M20C_MEM && o->index == g));
}

static uint32_t next(const struct M20Inst* i) {
	return i->pc + i->length;
}

static bool usesTop(const struct M20Operand* o) {
	return uses(o, SP_);
}

// At an address that is known, where compiled code can't get at it
static bool awkward(const struct M20Operand* o, unsigned size) {
	bool const known = o->kind == M20C_MEM && o->reg == M20C_NONE && o->index == M20C_NONE && !o->live;
	return known && size > 1 && (o->by & 1 || (o->by & (PAGE - 1)) > PAGE - size);
}

bool m20Whole(const struct M20Inst* i) {
	unsigned const size = i->size;
	switch (i->kind) {
	case M20C_OTHER: case M20C_STEP: case M20C_NEGX: case M20C_ADDX: case M20C_SUBX: case M20C_ROXR: case M20C_ROXL: return true;
	case M20C_NOP: case M20C_BCC: case M20C_BRA: case M20C_BSR: case M20C_RTS: return i->to & 1;
	case M20C_DBCC: return i->cond != 1 || i->to & 1;
	case M20C_ASR: case M20C_ASL: case M20C_LSR: case M20C_LSL: case M20C_ROR: case M20C_ROL: return i->a.kind != M20C_IMM;
	case M20C_SCC: return inMemory(&i->b);
	case M20C_LINK: case M20C_UNLK: return i->b.reg == SP_;
	case M20C_LEA: return false;
	case M20C_JMP: return i->a.reg == M20C_NONE && i->a.index == M20C_NONE && i->a.by & 1;
	case M20C_JSR: case M20C_PEA: return usesTop(&i->a) || (i->kind == M20C_JSR && i->a.reg == M20C_NONE && i->a.index == M20C_NONE && i->a.by & 1);
	case M20C_STORES: case M20C_LOADS: {
		const struct M20Operand* const o = i->kind == M20C_STORES ? &i->b : &i->a;
		return !i->list || (steps(o) && i->list >> o->reg & 1) || (i->kind == M20C_STORES && o->kind == M20C_DEC && i->list >> (15 - o->reg) & 1)
			|| (o->kind == M20C_MEM && o->reg == M20C_NONE && o->index == M20C_NONE);
	}
	default: break;
	}
	if (awkward(&i->a, size) || awkward(&i->b, size)) {
		return true;
	}
	return (steps(&i->a) && uses(&i->b, i->a.reg)) || (steps(&i->b) && uses(&i->a, i->b.reg));
}

// Only registers, so that nothing can lead out of the block there
static bool inside(const struct M20Inst* i) {
	return i->kind < M20C_BCC && !m20Whole(i) && (i->kind == M20C_LEA || (i->kind != M20C_PEA && i->kind != M20C_LINK && i->kind != M20C_UNLK
		&& i->kind != M20C_STORES && i->kind != M20C_LOADS && !inMemory(&i->a) && !inMemory(&i->b)));
}

// --- Blocks ---

enum Fresh { NOTHING, SUM, DIFFERENCE, SIGNS };  // what the host's flags are of; SIGNS: C and V are 0

struct Ctx {
	struct Jit* j;
	struct Block* b;
	const struct M20Inst* i;
	struct A64 e, c;     // the body, and the cold code
	uint32_t cost;       // clocks not taken from RROOM yet, without the instruction's own
	uint32_t own;        // and those
	uint32_t reach;
	a64ins* slow[16];    // to where the processor itself runs the instruction
	unsigned slows;
	a64ins* back;        // from where a write to a program is looked at
	struct { uint8_t reg; int8_t by; } bumps[2];
	unsigned bumped;
	unsigned twice;      // bus cycles more, if RTWICE has a 1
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
	struct Link* const l = m20JitLink(x->j, x->b, target, &number);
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
		bool const jumps = x->i->kind == M20C_OTHER || x->i->kind >= M20C_BCC;
		takeRoom(c, x->cost);
		a64_mov_w_imm(c, W0, x->i->pc);
		a64_mov_w_imm(c, W3, jumps ? (uint32_t) NOWHERE : next(x->i));
		a64_mov_w_imm(c, W2, jumps ? 0xFFFF : (uint32_t) m20Most(x->i));
		emitCall(c, stubStep);
		a64ins* const good = a64_cbz_w(c, W0);
		emitGo(c, stubLeave);
		emitTo(good, c->p);
		if (jumps) {
			a64_ldr_w(c, RA, RCPU, AT(pc));
			emitGo(c, stubDispatch);
		} else if (x->cost + x->own) {
			a64_add_w_imm(c, RROOM, RROOM, x->cost + x->own);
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
		a64_eor_w_imm(c, W1, RFLAGS, 1u << C_AT);
		emitSetFlags(c, W1);
	} else if (x->fresh) {
		emitSetFlags(c, RFLAGS);
	}
#endif
	emitGo(c, x->e.p);
}

// --- Registers ---

static void putReg(struct A64* e, unsigned g, int from, unsigned size) {
	if (size < 4) {
		emitPut(e, host[g], from, 0, 8 * (int) size);
	} else if (host[g] != from) {
		a64_mov_w(e, host[g], from);
	}
}

static void addReg(struct A64* e, unsigned g, int by) {
	(by < 0 ? a64_sub_w_imm : a64_add_w_imm)(e, host[g], host[g], (uint32_t) (by < 0 ? -by : by));
}

static void applyBumps(struct Ctx* x) {
	for (unsigned n = 0; n < x->bumped; n++) {
		addReg(&x->e, x->bumps[n].reg, x->bumps[n].by);
	}
	x->bumped = 0;
}

// --- Memory ---

struct Where {
	bool known;
	uint32_t at;
	int reg;             // w0, or a register of the program's
};

// A number that the program changes, as it is in its instruction now
static void fetch(struct Ctx* x, const struct M20Operand* o, int to) {
	struct A64* const e = &x->e;
	a64_mov_x_imm(e, W1, (uintptr_t) (x->b->source + (x->i->pc - x->b->pc) + o->field));
	if (o->bytes == 4) {
		a64_ldr_w(e, to, W1, 0);
		a64_ror_w_imm(e, to, to, 16);
	} else {
		a64_ldrh_w(e, to, W1, 0);
		a64_sxth_w(e, to, to);
	}
}

static struct Where where(struct Ctx* x, const struct M20Operand* o) {
	struct A64* const e = &x->e;
	if (o->live) {
		fetch(x, o, W0);
		if (o->reg != M20C_NONE) {
			a64_add_w(e, W0, W0, host[o->reg]);
		}
		return (struct Where) { .reg = W0 };
	}
	if (o->reg == M20C_NONE && o->index == M20C_NONE) {
		return (struct Where) { .known = true, .at = o->by };
	}
	if (steps(o)) {
		int const by = o->kind == M20C_INC ? o->step : -o->step;
		x->bumps[x->bumped].reg = o->reg, x->bumps[x->bumped++].by = (int8_t) by;
		if (o->kind == M20C_INC) {
			return (struct Where) { .reg = host[o->reg] };
		}
		a64_sub_w_imm(e, W0, host[o->reg], o->step);
		return (struct Where) { .reg = W0 };
	}
	int r = o->reg == M20C_NONE ? -1 : host[o->reg];
	if (r < 0) {
		a64_mov_w_imm(e, W0, o->by);
		r = W0;
	} else if (o->by) {
		emitAdd(e, W0, r, o->by);
		r = W0;
	}
	if (o->index != M20C_NONE) {
		int n = host[o->index];
		if (!o->wide) {
			a64_sxth_w(e, W1, n);
			n = W1;
		}
		if (o->shift) {
			a64_lsl_w_imm(e, W1, n, o->shift);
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

// bytes: of all that is there; size: of each. The first two instructions aren't kept from what is odd
static struct Place page(struct Ctx* x, const struct Where* w, unsigned size, unsigned bytes, int table) {
	struct A64* const e = &x->e;
	struct Place p = { .known = w->known, .in = w->at & (PAGE - 1) };
	if (w->known) {
		uint32_t const n = (w->at & (UINT32_MAX >> (32 - x->reach))) >> PAGE_BITS;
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
			emitTest(e, W2, 1);
			addSlow(x, a64_bcond(e, A64_NE));    // (TBNZ doesn't reach the cold code)
		}
		if (bytes > 2) {
			a64_cmp_w_imm(e, W2, PAGE - bytes);
			addSlow(x, a64_bcond(e, A64_HI));
		}
	}
	return p;
}

// Longwords that are across two of the bus's take a cycle more. Known here: `count` of them; or as w2 says
static void across(struct Ctx* x, const struct Place* p, unsigned count, bool now) {
	struct A64* const e = &x->e;
	if (p->known) {
		if (p->in & 2) {
			takeRoom(e, BUS * count);
		}
		return;
	}
	int const r = now ? W2 : RTWICE;
	a64_ubfm_w(e, r, W2, 1, 1);
	if (now) {
		if (count == 1) {
			a64_add_x_lsl(e, r, r, r, 1);
		} else {
			a64_mov_w_imm(e, W1, BUS * count);
			a64_mul_w(e, r, r, W1);
		}
		a64_sub_w(e, RROOM, RROOM, r);
	} else {
		x->twice = count;
	}
}

static void takeTwice(struct Ctx* x) {       // nothing leads to the processor itself from here on
	struct A64* const e = &x->e;
	if (x->twice) {
		a64_add_x_lsl(e, RTWICE, RTWICE, RTWICE, 1);
		a64_sub_w(e, RROOM, RROOM, RTWICE);
		x->twice = 0;
	}
}

static void load(struct Ctx* x, const struct Where* w, unsigned size, int to) {
	struct A64* const e = &x->e;
	struct Place const p = page(x, w, size, size, RREAD);
	if (size == 4 && !p.known) {
		across(x, &p, 1, false);
	}
	if (p.known) {
		a64_mov_w_imm(e, W2, size == 1 ? p.in ^ 1 : p.in);
	} else if (size == 1) {
		a64_eor_w_imm(e, W2, W2, 1);
	}
	(size == 4 ? a64_ldr_w_reg : size == 2 ? a64_ldrh_w_reg : a64_ldrb_w_reg)(e, to, W1, W2);
	if (size == 4) {
		a64_ror_w_imm(e, to, to, 16);
	}
}

// Clocks that an instruction takes behind its only access, a read; or -1 if it isn't such a one
static int behindRead(const struct M20Inst* i) {
	bool const a = inMemory(&i->a), b = inMemory(&i->b);
	if (a == b) {
		return -1;
	}
	switch (i->kind) {
	case M20C_MOVE: case M20C_MOVEA: case M20C_ADD: case M20C_SUB: case M20C_AND: case M20C_OR: case M20C_EOR: case M20C_ADDA: case M20C_SUBA: return a ? 2 : -1;
	case M20C_CMP: return 2;
	case M20C_CMPA: return 4;
	case M20C_TST: return b ? 2 : -1;
	case M20C_BTST: return b ? 4 : -1;
	case M20C_MULU: case M20C_MULS: return a ? 27 : -1;
	default: return -1;
	}
}

// As load. What isn't plain memory is read by a helper then, and the rest of the instruction is as ever
static void loadAny(struct Ctx* x, const struct Where* w, unsigned size, int to) {
	struct A64* const c = &x->c;
	int const rest = behindRead(x->i);
	if (rest < 0 || (w->known && w->at & (size - 1) & 3)) {
		load(x, w, size, to);
		return;
	}
	unsigned const before = x->slows;
	load(x, w, size, to);
	while (x->slows > before) {
		emitTo(x->slow[--x->slows], c->p);
	}
	if (w->known) {
		a64_mov_w_imm(c, W0, w->at);
	} else {
		if (w->reg != W0) {
			a64_mov_w(c, W0, w->reg);
		}
		if (size > 1) {
			emitTest(c, W0, size - 1);
			addSlow(x, a64_bcond(c, A64_NE));
		}
	}
	uint32_t const used = x->own - (uint32_t) rest;
	takeRoom(c, x->cost + used);
	a64_mov_w_imm(c, W1, size);
	emitCall(c, stubLoad);
	emitLoadW(c, W1, RMAP, HEAD(leaves));
	a64ins* const leave = a64_cbnz_w(c, W1);
	a64_mov_w(c, to, W0);
	if (size == 4) {
		a64_mov_w_imm(c, RTWICE, 0);
	}
	a64_add_w_imm(c, RROOM, RROOM, x->cost + used);
	emitGo(c, x->e.p);
	emitTo(leave, c->p);
	a64_add_w_imm(c, RROOM, RROOM, used);    // (which it takes once more)
	a64_mov_w_imm(c, W0, x->i->pc);
	a64_mov_w_imm(c, W3, (uint32_t) NOWHERE);
	a64_mov_w_imm(c, W2, 0xFFFF);
	emitCall(c, stubStep);
	emitGo(c, stubLeave);
}

struct Value {
	bool known;
	uint32_t v;
	int reg;             // (its upper bits may be anything)
};

// Where to store, into x3: nothing can go wrong from here on. again: it's where this instruction has read
static void locate(struct Ctx* x, const struct Where* w, unsigned size, bool again) {
	struct A64* const e = &x->e;
	struct Place const p = page(x, w, size, size, RWRITE);
	if (size == 1 && !p.known) {
		a64_eor_w_imm(e, W2, W2, 1);
	}
	if (p.known) {
		a64_add_x_imm(e, W3, W1, size == 1 ? p.in ^ 1 : p.in);
	} else {
		a64_add_x(e, W3, W1, W2);
	}
	takeTwice(x);
	(void) again;
	if (size == 4) {
		across(x, &p, 1, true);
	}
}

// The last that an instruction does. to: where it goes on, or RA has it. bytes: that were written (from is -1) by itself
static void written(struct Ctx* x, unsigned bytes, bool byReg, uint32_t to) {
	struct A64* const e = &x->e;
	struct A64* const c = &x->c;
	a64_ubfm_w(e, W2, W3, M20_MAP_SHIFT, M20_MAP_SHIFT + 15);
	a64_ldrb_w_reg(e, W2, RMAP, W2);
	if (bytes > 4) {
		a64_add_x_imm(e, W1, W3, bytes - 1);
		a64_ubfm_w(e, W1, W1, M20_MAP_SHIFT, M20_MAP_SHIFT + 15);
		a64_ldrb_w_reg(e, W1, RMAP, W1);
		a64_orr_w(e, W2, W2, W1);
	}
	emitTo(a64_cbnz_w(e, W2), c->p);         // was there a program?
	a64_mov_x(c, W0, W3);
	a64_mov_w_imm(c, W1, bytes);
	emitCall(c, stubWritten);
	x->back = a64_cbz_w(c, W0);
	takeRoom(c, x->cost + x->own);
	if (byReg) {
		a64_mov_w(c, W0, RA);
	} else {
		a64_mov_w_imm(c, W0, to);
	}
	emitGo(c, stubExit);
}

static void store(struct Ctx* x, int from, unsigned size, bool byReg, uint32_t to) {
	struct A64* const e = &x->e;
	if (size == 4) {
		a64_ror_w_imm(e, W2, from, 16);
		from = W2;
	}
	(size == 4 ? a64_str_w : size == 2 ? a64_strh_w : a64_strb_w)(e, from, W3, 0);
	written(x, size, byReg, to);
}

static struct Value value(struct Ctx* x, const struct M20Operand* o, unsigned size, int spare) {
	if (o->kind == M20C_IMM && o->live) {
		fetch(x, o, spare);
		return (struct Value) { .reg = spare };
	} else if (o->kind == M20C_IMM) {
		return (struct Value) { .known = true, .v = o->by };
	} else if (o->kind == M20C_REG) {
		return (struct Value) { .reg = host[o->reg] };
	}
	struct Where const w = where(x, o);
	loadAny(x, &w, size, spare);
	if (w.known && size == 4 && w.at & 2) {  // (as across does, once nothing leads to the processor itself)
		a64_mov_w_imm(&x->e, RTWICE, 1);
		x->twice = 1;
	}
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

static int toTop(struct A64* e, int to, int from, unsigned shift) {
	if (!shift) {
		return from;
	}
	a64_lsl_w_imm(e, to, from, (int) shift);
	return to;
}

// The flags of a result; carry: RB has C as a bit
static void signs(struct Ctx* x, int from, unsigned size, bool carry, bool over) {
	struct A64* const e = &x->e;
	if (!x->flags) {
		return;
	}
	int const top = toTop(e, W1, from, 32 - 8 * size);
	a64_tst_w(e, top, top);
	emitSigns(e);
	if (carry) {
		emitPut(e, RFLAGS, RB, C_AT, 1);
	}
	if (over) {
		emitPut(e, RFLAGS, RA, V_AT, 1);
	}
#ifndef __x86_64__
	x->fresh = carry || over ? NOTHING : SIGNS;
#endif
}

static int extended(struct A64* e, const struct Value* v, unsigned size, int to) {
	if (v->known) {
		a64_mov_w_imm(e, to, size == 2 ? (uint32_t) (int16_t) v->v : v->v);
		return to;
	} else if (size == 2) {
		a64_sxth_w(e, to, v->reg);
		return to;
	}
	return v->reg;
}

static void move(struct Ctx* x, const struct M20Inst* i) {
	struct A64* const e = &x->e;
	unsigned const size = i->size;
	struct Value const v = value(x, &i->a, size, RA);
	if (i->kind == M20C_MOVEA) {
		takeTwice(x);
		int const from = extended(e, &v, size, W0);
		applyBumps(x);
		putReg(e, i->b.reg, from, 4);
		return;
	}
	if (i->b.kind == M20C_REG) {
		takeTwice(x);
		int const from = asReg(e, &v, RA);
		applyBumps(x);
		signs(x, from, size, false, false);
		putReg(e, i->b.reg, from, size);
		return;
	}
	struct Where const w = where(x, &i->b);
	locate(x, &w, size, false);
	int const from = asReg(e, &v, RA);
	if (from != RA) {                        // (the register that is stored may be the one that moves on: it goes as it was)
		a64_mov_w(e, RA, from);
	}
	applyBumps(x);
	signs(x, RA, size, false, false);
	store(x, RA, size, false, next(i));
}

static void setX(struct Ctx* x, bool sub) {
	a64_cset_w(&x->e, RX, sub ? A64_LO : A64_HS);
}

static void operate(struct Ctx* x, const struct M20Inst* i) {
	struct A64* const e = &x->e;
	unsigned const size = i->size, shift = 32 - 8 * size, kind = i->kind;
	bool const single = kind == M20C_TST || kind == M20C_CLR || kind == M20C_NEG || kind == M20C_NOT;
	bool const writes = kind != M20C_TST && kind != M20C_CMP && kind != M20C_BTST, reads = kind != M20C_CLR;
	struct Value a = { 0 }, b = { 0 };
	if (!single) {
		a = value(x, &i->a, size, RA);
	}
	if (!inMemory(&i->b)) {
		b = value(x, &i->b, size, RB);
	} else {
		struct Where const w = where(x, &i->b);
		if (reads) {
			unsigned const before = x->twice;
			loadAny(x, &w, size, RB);
			x->twice = before;               // (locate takes both, or below)
			b.reg = RB;
		}
		if (writes) {
			locate(x, &w, size, reads);
			if (reads && size == 4) {
				if (!w.known) {
					a64_sub_w(e, RROOM, RROOM, W2);
				} else if (w.at & 2) {
					takeRoom(e, BUS);
				}
			}
		} else if (size == 4) {              // CMPI, and TST
			if (w.known) {
				takeRoom(e, w.at & 2 ? BUS : 0);
			} else {
				x->twice = 1;
			}
		}
	}
	takeTwice(x);
	int const rb = reads ? asReg(e, &b, RB) : 0;
	switch (kind) {
	case M20C_ADD: case M20C_SUB: case M20C_CMP: {
		bool const add = kind == M20C_ADD;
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
		if (kind != M20C_CMP) {
			setX(x, !add);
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
	case M20C_NEG:
		a64_mov_w_imm(e, W1, 0);
		a64_subs_w(e, W0, W1, toTop(e, W2, rb, shift));
		setX(x, true);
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
	case M20C_TST: signs(x, rb, size, false, false); break;
	case M20C_CLR:
		a64_mov_w_imm(e, W0, 0);
		a64_mov_w_imm(e, RFLAGS, 1u << 30);
		break;
	case M20C_AND: case M20C_OR: case M20C_EOR:
		(kind == M20C_AND ? a64_and_w : kind == M20C_OR ? a64_orr_w : a64_eor_w)(e, W0, rb, asReg(e, &a, RA));
		signs(x, W0, size, false, false);
		break;
	case M20C_NOT:
		a64_mvn_w(e, W0, rb);
		signs(x, W0, size, false, false);
		break;
	case M20C_BTST: case M20C_BCHG: case M20C_BCLR: case M20C_BSET: {
		unsigned const bits = size == 1 ? 7 : 31;
		if (a.known) {
			unsigned const n = a.v & bits;
			a64_ubfm_w(e, W1, rb, (int) n, (int) n);
			if (kind == M20C_BSET) {
				a64_orr_w_imm(e, W0, rb, 1u << n);
			} else if (kind == M20C_BCLR) {
				a64_and_w_imm(e, W0, rb, ~(1u << n));
			} else if (kind == M20C_BCHG) {
				a64_eor_w_imm(e, W0, rb, 1u << n);
			}
		} else {
			a64_and_w_imm(e, RA, a.reg, bits);
			a64_lsrv_w(e, W1, rb, RA);
			if (kind != M20C_BTST) {
				a64_mov_w_imm(e, W2, 1);
				a64_lslv_w(e, W2, W2, RA);
				if (kind == M20C_BCLR) {
					a64_mvn_w(e, W2, W2);
				}
				(kind == M20C_BSET ? a64_orr_w : kind == M20C_BCLR ? a64_and_w : a64_eor_w)(e, W0, rb, W2);
			}
		}
		a64_mvn_w(e, W1, W1);
		emitPut(e, RFLAGS, W1, 30, 1);
		break;
	}
	case M20C_ASR: case M20C_LSR: case M20C_ASL: case M20C_LSL: {
		int const n = (int) a.v, bits = 8 * (int) size, top = toTop(e, W1, rb, shift);
		bool const left = kind == M20C_ASL || kind == M20C_LSL, over = kind == M20C_ASL;
		if (left) {
			a64_lsl_w_imm(e, W0, top, n);
			if (over && x->flags) {          // has the sign changed on the way?
				a64_asr_w_imm(e, W2, top, 31 - n);
				a64_add_w_imm(e, W2, W2, 1);
				a64_cmp_w_imm(e, W2, 1);
				a64_cset_w(e, RA, A64_HI);
			}
			a64_ubfm_w(e, RX, top, 32 - n, 32 - n);
			if (shift) {
				a64_lsr_w_imm(e, W0, W0, (int) shift);
			}
		} else {
			if (n == bits) {
				if (kind == M20C_ASR) {
					a64_asr_w_imm(e, W0, top, 31);
				} else {
					a64_mov_w_imm(e, W0, 0);
				}
			} else {
				(kind == M20C_ASR ? a64_asr_w_imm : a64_lsr_w_imm)(e, W0, top, (int) shift + n);
			}
			a64_ubfm_w(e, RX, top, (int) shift + n - 1, (int) shift + n - 1);
		}
		if (x->flags) {
			a64_mov_w(e, RB, RX);
		}
		signs(x, W0, size, true, over);
		break;
	}
	case M20C_ROR: case M20C_ROL: {
		unsigned const bits = 8 * size, n = a.v & (bits - 1), right = kind == M20C_ROR ? n : (bits - n) & (bits - 1);
		if (size == 4) {
			a64_ror_w_imm(e, W0, rb, (int) right);
		} else if (!right) {
			a64_mov_w(e, W0, rb);
		} else {
			a64_ubfm_w(e, W1, rb, (int) right, (int) bits - 1);
			a64_lsl_w_imm(e, W0, rb, (int) (bits - right));
			a64_orr_w(e, W0, W0, W1);
		}
		if (x->flags) {
			int const at = kind == M20C_ROL ? 0 : (int) bits - 1;
			a64_ubfm_w(e, RB, W0, at, at);
		}
		signs(x, W0, size, true, false);
		break;
	}
	default: x->failed = true; break;
	}
	applyBumps(x);
	if (writes && i->b.kind == M20C_REG) {
		putReg(e, i->b.reg, W0, size);
	} else if (writes) {
		store(x, W0, size, false, next(i));
	}
}

static void onAddress(struct Ctx* x, const struct M20Inst* i) {
	struct A64* const e = &x->e;
	struct Value const v = value(x, &i->a, i->size, RA);
	takeTwice(x);
	int const g = host[i->b.reg];
	if (v.known && v.v < 4096 && i->size == 4 && i->kind != M20C_CMPA) {
		(i->kind == M20C_ADDA ? a64_add_w_imm : a64_sub_w_imm)(e, g, g, v.v);
		return;
	}
	int const from = extended(e, &v, i->size, W2);
	if (from != W2) {
		a64_mov_w(e, W2, from);
	}
	applyBumps(x);
	if (i->kind == M20C_CMPA) {
		a64_subs_w(e, W0, g, W2);
		if (x->flags) {
			emitFlags(e, true);
#ifndef __x86_64__
			x->fresh = DIFFERENCE;
#endif
		}
	} else {
		(i->kind == M20C_ADDA ? a64_add_w : a64_sub_w)(e, g, g, W2);
	}
}

static void several(struct Ctx* x, const struct M20Inst* i) {
	struct A64* const e = &x->e;
	bool const stores = i->kind == M20C_STORES;
	const struct M20Operand* const o = stores ? &i->b : &i->a;
	unsigned const size = i->size, count = (unsigned) __builtin_popcount(i->list), bytes = count * size;
	struct Where w;
	if (o->kind == M20C_DEC) {
		a64_sub_w_imm(e, W0, host[o->reg], bytes);
		w = (struct Where) { .reg = W0 };
	} else if (o->kind == M20C_INC) {
		w = (struct Where) { .reg = host[o->reg] };
	} else {
		w = where(x, o);
	}
	struct Place const p = page(x, &w, 2, bytes, stores ? RWRITE : RREAD);
	a64_add_x(e, W3, W1, W2);
	if (size == 4) {
		across(x, &p, count, true);
	}
	for (unsigned n = 0, at = 0; n < 16; n++) {
		if (!((o->kind == M20C_DEC ? i->list >> (15 - n) : i->list >> n) & 1)) {
			continue;
		}
		if (stores && size == 4) {
			a64_ror_w_imm(e, W2, host[n], 16);
			a64_str_w(e, W2, W3, at);
		} else if (stores) {
			a64_strh_w(e, host[n], W3, at);
		} else if (size == 4) {
			a64_ldr_w(e, W2, W3, at);
			a64_ror_w_imm(e, host[n], W2, 16);
		} else {
			a64_ldrh_w(e, W2, W3, at);
			a64_sxth_w(e, host[n], W2);
		}
		at += size;
	}
	if (o->kind == M20C_DEC || o->kind == M20C_INC) {
		addReg(e, o->reg, o->kind == M20C_DEC ? -(int) bytes : (int) bytes);
	}
	if (stores) {
		written(x, bytes, false, next(i));
	}
}

static void addOdd(struct Ctx* x) {         // (a jump to an odd address is an exception)
	emitTest(&x->e, RA, 1);
	addSlow(x, a64_bcond(&x->e, A64_NE));
}

// Leads to its return where `cond` holds. (Not the block's end: the host's flags stay as they are)
static a64ins* branch(struct Ctx* x, unsigned cond) {
	static const int8_t behind[4][16] = {
		[NOTHING] = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 },
		[SUM] = { -1, -1, -1, -1, A64_LO, A64_HS, A64_NE, A64_EQ, A64_VC, A64_VS, A64_PL, A64_MI, A64_GE, A64_LT, A64_GT, A64_LE },
		[DIFFERENCE] = { -1, -1, A64_HI, A64_LS, A64_HS, A64_LO, A64_NE, A64_EQ, A64_VC, A64_VS, A64_PL, A64_MI, A64_GE, A64_LT, A64_GT, A64_LE },
		[SIGNS] = { -1, -1, A64_NE, A64_EQ, A64_LO, A64_HS, A64_NE, A64_EQ, A64_VC, A64_VS, A64_PL, A64_MI, A64_GE, A64_LT, A64_GT, A64_LE },
	};
	struct A64* const e = &x->e;
	int const straight = behind[x->fresh][cond];
	if (straight >= 0) {
		return a64_bcond(e, straight);
	}
	x->fresh = NOTHING;
	static const uint32_t bits[8] = { 0, 1u << C_AT | 1u << 30, 1u << C_AT, 1u << 30, 1u << V_AT, 1u << 31, 1u << 31, 3u << 30 };
	int from = RFLAGS;
	if (cond >= 12) {                        // N other than V. (Nothing is in the bits below V)
		a64_lsl_w_imm(e, W1, RFLAGS, 31 - V_AT);
		a64_eor_w(e, W1, W1, RFLAGS);
		from = W1;
	}
	emitTest(e, from, bits[cond >> 1]);
	return a64_bcond(e, cond & 1 ? A64_NE : A64_EQ);
}

static bool seen(const struct M20Inst* in, unsigned count, unsigned n) {  // are its flags?
	if (inMemory(&in[n].b)) {
		return true;                         // it may write over what is behind it here, and then the block is left at once
	}
	for (unsigned k = n + 1; k < count; k++) {
		switch (in[k].kind) {                // these make all of them and look at none, whoever runs them
		case M20C_MOVE: case M20C_ADD: case M20C_SUB: case M20C_AND: case M20C_OR: case M20C_EOR: case M20C_CMP: case M20C_CMPA: case M20C_TST: case M20C_CLR:
		case M20C_NEG: case M20C_NOT: case M20C_EXT: case M20C_SWAP: case M20C_MULU: case M20C_MULS: case M20C_ASR: case M20C_ASL: case M20C_LSR: case M20C_LSL:
		case M20C_ROR: case M20C_ROL:
			return false;
		default: break;
		}
		if (!inside(&in[k]) || k + 1 == count || in[k].kind == M20C_SCC) {
			return true;
		}
	}
	return true;
}

static void push(struct Ctx* x, int from, bool byReg, uint32_t to) {  // (it may be the stack pointer's own, or w0)
	struct A64* const e = &x->e;
	applyBumps(x);
	addReg(e, SP_, -4);
	store(x, from, 4, byReg, to);
}

static void locateTop(struct Ctx* x) {
	a64_sub_w_imm(&x->e, W0, host[SP_], 4);
	struct Where const w = { .reg = W0 };
	locate(x, &w, 4, false);
}

bool m20BackendCompile(struct Jit* j, struct Block* b, const struct M20Inst* in, unsigned count) {
	codeMemWrite();
	struct Ctx x = { .j = j, .b = b, .reach = j->host.reach,
		.e = { .p = CODE(j->hot), .end = CODE(j->hotEnd) }, .c = { .p = CODE(j->cold), .end = CODE(j->coldEnd) } };
	struct A64* const e = &x.e;
	struct A64* const c = &x.c;
	bool ended = false;
	b->entry = j->hot;
	if (!b->careful) {
		a64_cmp_w_imm(e, RROOM, (uint32_t) b->need);
		emitTo(a64_bcond(e, A64_LE), c->p);
		b->late = BYTES(a64_link_site(c));
		a64_mov_w_imm(c, W0, b->pc);
		emitGo(c, stubExit);
	}
	for (unsigned n = 0; n < count; n++, x.cost += x.own) {
		const struct M20Inst* const i = &in[n];
		x.i = i, x.own = (uint32_t) m20Cost(i), x.twice = 0;
		if (b->careful) {
			a64_cmp_w_imm(e, RROOM, x.cost);
			emitTo(a64_bcond(e, A64_LE), c->p);
			takeRoom(c, x.cost);
			a64_mov_w_imm(c, W0, i->pc);
			emitGo(c, stubExit);
			x.fresh = NOTHING;
		}
		if (m20Whole(i)) {
			x.fresh = NOTHING;
			addSlow(&x, a64_b(e));
			ended = i->kind == M20C_OTHER || i->kind >= M20C_BCC;
			closeInst(&x);
			if (ended) {
				count = n + 1;
				break;
			}
			continue;
		}
		if (i->kind != M20C_BCC && i->kind != M20C_SCC) {
			x.fresh = NOTHING;
		}
		x.flags = b->careful || seen(in, count, n);
		switch (i->kind) {
		case M20C_NOP: break;
		case M20C_MOVE: case M20C_MOVEA: move(&x, i); break;
		case M20C_ADDA: case M20C_SUBA: case M20C_CMPA: onAddress(&x, i); break;
		case M20C_EXT:
			(i->from == 1 ? a64_sxtb_w : a64_sxth_w)(e, W0, host[i->b.reg]);
			signs(&x, W0, i->size, false, false);
			putReg(e, i->b.reg, W0, i->size);
			break;
		case M20C_SWAP:
			a64_ror_w_imm(e, host[i->b.reg], host[i->b.reg], 16);
			signs(&x, host[i->b.reg], 4, false, false);
			break;
		case M20C_EXG:
			a64_mov_w(e, W0, host[i->a.reg]);
			a64_mov_w(e, host[i->a.reg], host[i->b.reg]);
			a64_mov_w(e, host[i->b.reg], W0);
			break;
		case M20C_MULU: case M20C_MULS: {
			struct Value const v = value(&x, &i->a, 2, RA);
			int const g = host[i->b.reg], ra = asReg(e, &v, RA);
			(i->kind == M20C_MULS ? a64_sxth_w : a64_uxth_w)(e, W1, ra);
			(i->kind == M20C_MULS ? a64_sxth_w : a64_uxth_w)(e, W2, g);
			applyBumps(&x);
			a64_mul_w(e, g, W1, W2);
			signs(&x, g, 4, false, false);
			break;
		}
		case M20C_LEA: {
			struct Where const w = where(&x, &i->a);
			if (w.known) {
				a64_mov_w_imm(e, host[i->b.reg], w.at);
			} else {
				putReg(e, i->b.reg, w.reg, 4);
			}
			break;
		}
		case M20C_PEA: {
			struct Where const w = where(&x, &i->a);
			if (w.known) {
				a64_mov_w_imm(e, RA, w.at);
			} else {
				a64_mov_w(e, RA, w.reg);
			}
			locateTop(&x);
			push(&x, RA, false, next(i));
			break;
		}
		case M20C_SCC: {
			a64_mov_w_imm(e, W0, 0xFF);
			if (i->cond > 1) {
				a64ins* const site = branch(&x, i->cond);
				a64_mov_w_imm(e, W0, 0);
				emitTo(site, e->p);
			} else if (i->cond == 1) {
				a64_mov_w_imm(e, W0, 0);
			}
			putReg(e, i->b.reg, W0, 1);
			x.fresh = NOTHING;
			break;
		}
		case M20C_LINK:
			locateTop(&x);
			a64_mov_w(e, RA, host[i->b.reg]);
			a64_mov_w(e, host[i->b.reg], W0);
			emitAdd(e, host[SP_], W0, i->list);
			// (emitAdd may have used w3: where to store once more. Nothing leads away any longer)
			if (i->list + 4096 >= 8192) {
				a64_ubfm_w(e, W1, W0, PAGE_BITS, (int) x.reach - 1);
				a64_ldr_x_reg_lsl3(e, W1, RWRITE, W1);
				a64_ubfm_w(e, W2, W0, 0, PAGE_BITS - 1);
				a64_add_x(e, W3, W1, W2);
			}
			store(&x, RA, 4, false, next(i));
			break;
		case M20C_UNLK: {
			struct Where const w = { .reg = host[i->b.reg] };
			load(&x, &w, 4, RA);
			takeTwice(&x);
			a64_add_w_imm(e, host[SP_], host[i->b.reg], 4);
			a64_mov_w(e, host[i->b.reg], RA);
			break;
		}
		case M20C_STORES: case M20C_LOADS: several(&x, i); break;
		case M20C_BCC: {
			a64ins* const site = branch(&x, i->cond);
			emitTo(site, c->p);
			takeRoom(c, x.cost + x.own + i->more);
			goLink(&x, c, i->to);
			break;
		}
		case M20C_DBCC: {
			int const g = host[i->b.reg];
			a64_uxth_w(e, W1, g);
			a64_sub_w_imm(e, W0, W1, 1);
			putReg(e, i->b.reg, W0, 2);
			emitTo(a64_cbnz_w(e, W1), c->p);
			takeRoom(c, x.cost + x.own);
			goLink(&x, c, i->to);
			takeRoom(e, i->more);
			break;
		}
		case M20C_BRA:
			takeRoom(e, x.cost + x.own);
			goLink(&x, e, i->to);
			ended = true;
			break;
		case M20C_JMP: case M20C_JSR: case M20C_BSR: {
			struct Where to = { .known = true, .at = i->to };
			if (i->kind != M20C_BSR) {
				to = where(&x, &i->a);
			}
			if (!to.known) {
				a64_mov_w(e, RA, to.reg);
				addOdd(&x);
			}
			if (i->kind != M20C_JMP) {
				locateTop(&x);
				a64_mov_w_imm(e, RB, next(i));
				push(&x, RB, !to.known, to.at);
			}
			closeInst(&x);
			takeRoom(e, x.cost + x.own);
			if (to.known) {
				goLink(&x, e, to.at);
			} else {
				emitGo(e, stubDispatch);
			}
			ended = true;
			break;
		}
		case M20C_RTS: {
			struct Where const top = { .reg = host[SP_] };
			load(&x, &top, 4, RA);
			addOdd(&x);
			takeTwice(&x);
			addReg(e, SP_, 4);
			closeInst(&x);
			takeRoom(e, x.cost + x.own);
			emitGo(e, stubDispatch);
			ended = true;
			break;
		}
		default: operate(&x, i); break;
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
		m20BackendLink(b->out[n].site, b->out[n].stub);
	}
	codeMemRun();
	return true;
}

#endif
