/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The SH-3 recompiler's backend for AArch64, and through Arqulators' x64a64.h for x86-64 as well, where it can be checked against the exact processor.
//
// R0 to R15 and T are in the host's registers, the others in their places in memory.

#include "sh3jit-internal.h"

#if SH3_JIT

#include "cpush3ops.h"

#include <string.h>

// w0 to w3 are scratch. The rest of these are spread over what x86-64 has, and the others are slots there.
#ifdef __x86_64__
#define A64X64_MAP { RDI, RSI, RDX, -1, -1, R8, R9, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, R15, -1, -1, -1, -1, -1, RBP, RBX, R12, R13, R14, -1 }
#include "../arqulators/emit/x64a64.h"
#else
#include "../arqulators/emit/a64emit.h"
#endif
#include "../arqulators/emit/codemem.h"

enum {
	W0, W1, W2, W3,
	RCALL = 16,  // scratch as well, but for calls
	RTARGET = 17, // where a jump goes that is only known now, while what is in its slot runs
	RT = 25,
	RROOM = 26,  // the clocks to the limit, but for those that the block has still to take off
	RRAM = 27,
	RCPU = 28,
	RMAP = 29,
	STUB_ROOM = STUBS,
};

static const uint8_t host[16] = { 5, 6, 4, 7, 8, 9, 10, 11, 20, 21, 22, 23, 24, 12, 13, 19 };  // w4 to w15 are lost in calls

#define AT(field) ((uint32_t) offsetof(struct ArcSh3, field))
_Static_assert(offsetof(struct ArcSh3, cache) + sizeof(((struct ArcSh3*) 0)->cache) < 16380, "the cache is near");
_Static_assert(offsetof(struct ArcSh3, cache) % 4 == 0, "in words");
enum { VALID = 1, DIRTY = 2 };

static uint8_t* stubExit;     // w0 the address, w1 whether within a line
static uint8_t* stubExitLink; // w0 the address, w2 the link's number
static uint8_t* stubDispatch; // RTARGET the address
static uint8_t* stubFront;    // w0 where in area 3: is it in a line of its set that isn't the one used last? Then that comes first, and w1 is 1 (w0 stays)
static uint8_t* stubLoad;     // w0 where, x1 the exact processor's program counter and the bytes << 32, w2 the info
static uint8_t* stubStore;    // the same
static uint8_t* stubLine;     // w0 where, w2 the info
static uint8_t* stubPrefetch; // the same
static uint8_t* stubStatus;   // w0 what comes to SR, w2 the info
static uint8_t* stubWritten;  // w0 where in area 3, w1 the size

#define BYTES(p) ((uint8_t*) (p))
#define CODE(p) ((a64ins*) (void*) (p))

void sh3BackendLink(uint8_t* site, const void* to) {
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

// --- Stubs ---

static void saveRegs(struct A64* e, bool all) {
	for (unsigned n = 0; n < 16; n++) {
		if (all || host[n] < 19) {
			a64_str_w(e, host[n], RCPU, AT(r) + 4 * n);
		}
	}
}

static void loadRegs(struct A64* e, bool all) {
	for (unsigned n = 0; n < 16; n++) {
		if (all || host[n] < 19) {
			a64_ldr_w(e, host[n], RCPU, AT(r) + 4 * n);
		}
	}
}

static uint8_t* helper(struct A64* e, const void* function) {
	uint8_t* const at = BYTES(e->p);
	a64_stp_x_pre(e, RTARGET, 30, SP, -16);
	saveRegs(e, false);
	emitStoreW(e, RROOM, RMAP, HEAD(room));
	a64_mov_x_imm(e, RCALL, (uintptr_t) function);
	a64_call_c(e, RCALL);
	loadRegs(e, false);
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
	emitLoadX(e, RRAM, RMAP, HEAD(ram));
	emitLoadW(e, RROOM, RMAP, HEAD(room));
	a64_ldr_w(e, RT, RCPU, AT(t));
	loadRegs(e, true);
	a64_br(e, W1);

	stubExitLink = BYTES(e->p);
	emitStoreW(e, W2, RMAP, HEAD(link));
	a64_mov_w_imm(e, W1, 0);
	stubExit = BYTES(e->p);
	emitStoreW(e, W0, RMAP, HEAD(pc));
	emitStoreW(e, W1, RMAP, HEAD(inside));
	a64_str_w(e, RT, RCPU, AT(t));
	saveRegs(e, true);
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
	a64_ldr_w(e, W3, W2, offsetof(struct Lookup, pc));
	a64_cmp_w(e, W3, RTARGET);
	a64ins* const none = a64_bcond(e, A64_NE);
	a64_ldr_x(e, W2, W2, offsetof(struct Lookup, code));
	a64_br(e, W2);
	emitTo(none, e->p);
	a64_mov_w(e, W0, RTARGET);
	a64_mov_w_imm(e, W1, 0);
	emitGo(e, stubExit);

	stubFront = BYTES(e->p);
	a64_ldr_w(e, W1, RCPU, AT(low) + SH3_CCR);
	a64ins* const off = a64_tbz(e, W1, 24);  // (bytes, the highest first: its last one's lowest bit)
	a64_ubfm_w(e, W2, W0, 4, 11);
	a64_add_x_lsl(e, W2, RCPU, W2, 4);
	a64_ubfm_w(e, W3, W0, 4, 28);
	a64_lsl_w_imm(e, W3, W3, 2);
	a64_orr_w_imm(e, W3, W3, VALID | DIRTY);
	a64ins* found[ARC_SH3_WAYS];
	for (unsigned way = 1; way < ARC_SH3_WAYS; way++) {
		a64_ldr_w(e, W1, W2, AT(cache) + 4 * way);
		a64_orr_w_imm(e, RCALL, W1, DIRTY);
		a64_cmp_w(e, RCALL, W3);
		found[way] = a64_bcond(e, A64_EQ);
	}
	emitTo(off, e->p);
	a64_mov_w_imm(e, W1, 0);
	a64_ret(e);
	for (unsigned way = 1; way < ARC_SH3_WAYS; way++) {
		emitTo(found[way], e->p);
		for (unsigned n = way; n; n--) {
			a64_ldr_w(e, RCALL, W2, AT(cache) + 4 * (n - 1));
			a64_str_w(e, RCALL, W2, AT(cache) + 4 * n);
		}
		a64_str_w(e, W1, W2, AT(cache));
		a64_mov_w_imm(e, W1, 1);
		a64_ret(e);
	}

	stubLoad = helper(e, (const void*) sh3HelpLoad);
	// The cache's own lines, from F0000000 on: programs clear them all, one by one. Only one that has to go back to memory takes time
	uint8_t* const store = BYTES(e->p);
	a64_lsr_w_imm(e, W3, W0, 24);
	a64_cmp_w_imm(e, W3, 0xF0);
	a64ins* const other = a64_bcond(e, A64_NE);
	emitStoreX(e, W1, RMAP, HEAD(kept));
	a64ins* const byAddress = a64_tbnz(e, W0, 3);
	a64_ubfm_w(e, W3, W0, 4, 11);
	a64_lsl_w_imm(e, W3, W3, 2);
	a64_ubfm_w(e, RCALL, W0, 12, 13);
	a64_add_w(e, W3, W3, RCALL);
	a64_add_x_lsl(e, W3, RCPU, W3, 2);
	uint8_t* const at = BYTES(e->p);         // (in x3)
	a64_ldr_w(e, RCALL, W3, AT(cache));
	a64_and_w_imm(e, RCALL, RCALL, VALID | DIRTY);
	a64_cmp_w_imm(e, RCALL, VALID | DIRTY);
	a64ins* const goesBack = a64_bcond(e, A64_EQ);
	emitLoadW(e, W1, RMAP, HEAD(data));
	a64_mov_w_imm(e, RCALL, 0);
	emitStoreW(e, RCALL, RMAP, HEAD(leaves));
	a64ins* const empty = a64_tbz(e, W1, 0);
	a64_ldr_w(e, RCALL, W3, AT(cache));
	emitPut(e, RCALL, W1, 0, 2);
	emitTo(empty, e->p);
	a64_str_w(e, RCALL, W3, AT(cache));
	a64_ret(e);
	emitTo(byAddress, e->p);                 // the one of the set's that has this address, if any
	a64_lsr_x_imm(e, RCALL, W1, 32);
	a64_cmp_w_imm(e, RCALL, 4);              // (of less than a longword only its own bits count)
	a64ins* const part = a64_bcond(e, A64_NE);
	emitLoadW(e, W1, RMAP, HEAD(data));
	a64_ubfm_w(e, W1, W1, 10, 28);
	a64_lsl_w_imm(e, W1, W1, 8);
	a64_ubfm_w(e, W3, W0, 4, 9);
	emitPut(e, W1, W3, 2, 6);
	a64_orr_w_imm(e, W1, W1, VALID | DIRTY);
	a64_ubfm_w(e, W3, W0, 4, 11);
	a64_add_x_lsl(e, W3, RCPU, W3, 4);
	for (unsigned way = 0; way < ARC_SH3_WAYS; way++) {
		if (way) {
			a64_add_x_imm(e, W3, W3, 4);
		}
		a64_ldr_w(e, RCALL, W3, AT(cache));
		a64_orr_w_imm(e, RCALL, RCALL, DIRTY);
		a64_cmp_w(e, RCALL, W1);
		emitTo(a64_bcond(e, A64_EQ), at);
	}
	a64_mov_w_imm(e, RCALL, 0);
	emitStoreW(e, RCALL, RMAP, HEAD(leaves));
	a64_ret(e);
	emitTo(goesBack, e->p);
	emitLoadX(e, W1, RMAP, HEAD(kept));
	emitTo(other, e->p);
	emitTo(part, e->p);
	helper(e, (const void*) sh3HelpStore);
	stubStore = store;
	stubLine = helper(e, (const void*) sh3HelpLine);
	stubPrefetch = helper(e, (const void*) sh3HelpPrefetch);
	stubStatus = helper(e, (const void*) sh3HelpStatus);
	stubWritten = helper(e, (const void*) sh3HelpWritten);
}

bool sh3BackendInit(struct Jit* j) {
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
	const struct Inst* in;
	const struct Inst* slots;
	unsigned count;
	uint32_t check;      // the clocks from the start to the last look around
	struct A64 e, c;     // the body, and the cold code
	uint32_t cost;       // clocks not taken from RROOM yet
	bool inSlot;
	uint32_t target;     // of the jump whose slot it is, or 1 for the one in RTARGET
	int fresh;           // the host's condition that T is, or -1
	bool failed;
};

static void takeRoom(struct A64* e, uint32_t cost) {
	if (cost) {
		a64_sub_w_imm(e, RROOM, RROOM, cost);
	}
}

static uint32_t info(const struct Ctx* x, uint32_t pending) {
	uint32_t const rest = x->b->careful || x->inSlot || x->check < pending ? NO_CHECK : x->check - pending;
	return pending | rest << 16;
}

// A way out from the cold code, with RROOM right
static void coldExit(struct A64* c, uint32_t pc, bool inside) {
	a64_mov_w_imm(c, W0, pc);
	a64_mov_w_imm(c, W1, inside);
	emitGo(c, stubExit);
}

// ... behind an instruction, whose clocks are in x->cost not yet
static void leaveBehind(struct Ctx* x, const struct Inst* i) {
	struct A64* const c = &x->c;
	takeRoom(c, x->cost + i->cost);
	if (!x->inSlot) {
		coldExit(c, i->pc + 2, (i->pc + 2) & (LINE - 1));
	} else if (!(x->target & 1)) {
		coldExit(c, x->target, false);
	} else {
		a64_mov_w(c, W0, RTARGET);
		a64_mov_w_imm(c, W1, 0);
		emitGo(c, stubExit);
	}
}

static void goLink(struct Ctx* x, struct A64* e, uint32_t target) {
	uint32_t number;
	if (target & 1) {
		x->failed = true;
		return;
	}
	struct Link* const l = sh3JitLink(x->j, x->b, target, &number);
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

// The line of the cache that the program goes on in
static void line(struct Ctx* x, uint32_t pc) {
	struct A64* const e = &x->e;
	struct A64* const c = &x->c;
	uint32_t const pending = x->cost, set = pc >> 4 & (ARC_SH3_SETS - 1);
	a64_ldr_w(e, W0, RCPU, AT(cache) + set * 4 * ARC_SH3_WAYS);
	a64_mov_w_imm(e, W1, (pc & 0x1FFFFFFF) >> 4 << 2 | VALID | DIRTY);
	a64_orr_w_imm(e, W0, W0, DIRTY);
	a64_cmp_w(e, W0, W1);
	emitTo(a64_bcond(e, A64_NE), c->p);
	uint32_t const how = info(x, pending);
	a64_mov_w_imm(c, W0, pc);
	emitCall(c, stubFront);
	emitTo(a64_cbnz_w(c, W1), e->p);
	a64_mov_w_imm(c, W2, how);
	emitCall(c, stubLine);
	if (how >> 16 == NO_CHECK || x->check == pending) {  // (none is left to come)
		emitGo(c, e->p);
	} else {
		emitLoadW(c, W1, RMAP, HEAD(leaves));
		emitTo(a64_cbz_w(c, W1), e->p);
		takeRoom(c, pending);
		coldExit(c, pc, true);
	}
	x->fresh = -1;
}

// --- Memory ---

struct Access {
	bool load, sign;
	uint8_t size;
	int8_t reg;          // R0 to R15 that is loaded or stored, or -1
	uint16_t field;      // ... or the place of another register; 0 for none
	int8_t steps;        // a register that moves on, or -1
	int8_t by;
	enum { PLAIN, WITH_T, TESTS } how;
};

// What else the instruction does, once the memory has been read or written
static void finish(struct A64* e, const struct Access* a, const struct Inst* i) {
	if (a->load && a->field) {
		a64_str_w(e, W3, RCPU, a->field);
	}
	if (a->how == TESTS) {
		a64_mov_w_imm(e, W2, i->op & 0xFF);
		a64_tst_w(e, W3, W2);
		a64_cset_w(e, RT, A64_EQ);
	}
	if (a->steps >= 0 && !(a->load && a->steps == a->reg)) {
		emitAdd(e, host[a->steps], host[a->steps], (uint32_t) a->by);
	}
}

static int stored(struct A64* e, const struct Access* a) {  // (w3 at most)
	if (a->reg >= 0) {
		return host[a->reg];
	}
	a64_ldr_w(e, W3, RCPU, a->field);
	if (a->how == WITH_T) {
		a64_orr_w(e, W3, W3, RT);
	}
	return W3;
}

// The address is in `at`: w0, or one of R0 to R15's. known: it's this one, or 1
static void access(struct Ctx* x, const struct Inst* i, int at, uint32_t known, const struct Access* a) {
	struct A64* const e = &x->e;
	struct A64* const c = &x->c;
	a64ins* slow[2];
	unsigned slows = 0;
	int const d = a->load && a->reg >= 0 ? host[a->reg] : W3;
	uint32_t const lowest = a->size == 4 ? ~3u : a->size == 2 ? ~1u : ~0u, turn = 4u - a->size;
	bool const there = !(known & 1), inRam = there && known - BLOCK_AT < x->j->bus->ramSize;
	x->fresh = -1;
	const void* const again = e->p;
	if (inRam) {
		uint32_t const set = known >> 4 & (ARC_SH3_SETS - 1);
		a64_ldr_w(e, W2, RCPU, AT(cache) + set * 4 * ARC_SH3_WAYS);
		a64_mov_w_imm(e, W3, known >> 4 << 2 | VALID | DIRTY);
		a64_orr_w_imm(e, W2, W2, DIRTY);
		a64_cmp_w(e, W2, W3);
		slow[slows++] = a64_bcond(e, A64_NE);
		a64_mov_w_imm(e, W1, ((known - BLOCK_AT) & lowest) ^ turn);
	} else if (!there) {
		a64_eor_w_imm(e, W1, at, BLOCK_AT);
		a64_lsr_w_imm(e, W2, W1, (int) x->j->ramBits);
		slow[slows++] = a64_cbnz_w(e, W2);
		// Is it in the line that its set has used last? (one that isn't valid is 0, which none here is)
		a64_ubfm_w(e, W2, at, 4, 11);
		a64_add_x_lsl(e, W2, RCPU, W2, 4);
		a64_ldr_w(e, W3, W2, AT(cache));
		a64_lsr_w_imm(e, RCALL, at, 4);
		if (a->load) {
			a64_lsr_w_imm(e, W3, W3, 2);
			a64_cmp_w(e, W3, RCALL);
			slow[slows++] = a64_bcond(e, A64_NE);
		} else {
			a64_orr_w_imm(e, W3, W3, DIRTY);
			a64_lsl_w_imm(e, RCALL, RCALL, 2);
			a64_orr_w_imm(e, RCALL, RCALL, VALID | DIRTY);
			a64_cmp_w(e, W3, RCALL);
			slow[slows++] = a64_bcond(e, A64_NE);
			a64_str_w(e, W3, W2, AT(cache));
		}
		if (a->size != 1) {
			a64_and_w_imm(e, W1, W1, lowest);
		}
		if (turn) {
			a64_eor_w_imm(e, W1, W1, turn);
		}
	} else {
		slow[slows++] = a64_b(e);
	}
	if (inRam || !there) {
		if (a->load) {
			(a->size == 4 ? a64_ldr_w_reg : a->size == 2 ? a64_ldrh_w_reg : a64_ldrb_w_reg)(e, d, RRAM, W1);
			if (a->sign && a->size < 4) {
				(a->size == 2 ? a64_sxth_w : a64_sxtb_w)(e, d, d);
			}
		} else {
			int const v = stored(e, a);
			(a->size == 4 ? a64_str_w_reg : a->size == 2 ? a64_strh_w_reg : a64_strb_w_reg)(e, v, RRAM, W1);
			// Was there a program?
			a64_ubfm_w(e, W2, W1, SH3_MAP_SHIFT, SH3_MAP_SHIFT + 15);
			a64_ldrb_w_reg(e, W2, RMAP, W2);
			emitTo(a64_cbnz_w(e, W2), c->p);
			a64_and_w_imm(c, W0, W1, ~3u);
			a64_mov_w_imm(c, W1, 4);
			emitCall(c, stubWritten);
			emitTo(a64_cbz_w(c, W0), e->p);
			finish(c, a, i);
			leaveBehind(x, i);
		}
	}
	if (inRam || !there) {                   // not in the line used last
		emitTo(slow[--slows], c->p);
		if (there) {
			a64_mov_w_imm(c, W0, known);
		} else if (at != W0) {
			a64_mov_w(c, W0, at);
		}
		emitCall(c, stubFront);
		emitTo(a64_cbnz_w(c, W1), again);
	}
	if (slows) {
		emitTo(slow[0], c->p);
	}
	if (!a->load) {
		emitStoreW(c, stored(c, a), RMAP, HEAD(data));
	}
	if (there) {
		a64_mov_w_imm(c, W0, known);
	} else if (at != W0) {
		a64_mov_w(c, W0, at);
	}
	a64_mov_x_imm(c, W1, (uint64_t) a->size << 32 | (x->inSlot ? i->pc : i->pc + 2));
	a64_mov_w_imm(c, W2, info(x, x->cost + 1));
	emitCall(c, a->load ? stubLoad : stubStore);
	if (a->load) {
		if (a->sign && a->size < 4) {
			(a->size == 2 ? a64_sxth_w : a64_sxtb_w)(c, d, W0);
		} else {
			a64_mov_w(c, d, W0);
		}
	}
	emitLoadW(c, W1, RMAP, HEAD(leaves));
	emitTo(a64_cbz_w(c, W1), e->p);
	finish(c, a, i);
	leaveBehind(x, i);
	finish(e, a, i);
}

// --- Instructions ---

static void setT(struct Ctx* x, int cond) {
	a64_cset_w(&x->e, RT, cond);
#ifndef __x86_64__
	x->fresh = cond;                         // (nothing that changes the host's flags comes before the jump then)
#endif
}

static int address(struct Ctx* x, int base, uint32_t by) {
	if (!by) {
		return base;
	}
	emitAdd(&x->e, W0, base, by);
	return W0;
}

// All but the jumps
static void simple(struct Ctx* x, const struct Inst* i) {
	struct A64* const e = &x->e;
	unsigned const op = i->op, n = op >> 8 & 15, m = op >> 4 & 15;
	int const rn = host[n], rm = host[m], r0 = host[0];
	uint32_t const byte = op & 0xFF, small = op & 15;
	uint32_t const number = (uint32_t) (int8_t) op;
	x->fresh = -1;
#define LOADS(at, bytes, to) access(x, i, (at), 1, &(struct Access) { .load = true, .sign = true, .size = (bytes), .reg = (int8_t) (to), .steps = -1 })
#define LOADS_ON(bytes, to, on) access(x, i, host[on], 1, &(struct Access) { .load = true, .sign = true, .size = (bytes), .reg = (int8_t) (to), .steps = (int8_t) (on), .by = (bytes) })
#define STORES(at, bytes, from) access(x, i, (at), 1, &(struct Access) { .size = (bytes), .reg = (int8_t) (from), .steps = -1 })
#define STORES_DOWN(bytes, from) access(x, i, address(x, rn, 0u - (bytes)), 1, &(struct Access) { .size = (bytes), .reg = (int8_t) (from), .steps = (int8_t) n, .by = -(bytes) })
#define FIELD_DOWN(place, with) access(x, i, address(x, rn, 0u - 4), 1, &(struct Access) { .size = 4, .reg = -1, .field = (uint16_t) (place), .steps = (int8_t) n, .by = -4, .how = (with) })
#define FIELD_UP(place) access(x, i, rn, 1, &(struct Access) { .load = true, .size = 4, .reg = -1, .field = (uint16_t) (place), .steps = (int8_t) n, .by = 4 })
#define SUM(a, b) (a64_add_w(e, W0, (a), (b)), W0)
#define GBR(by) (a64_ldr_w(e, W0, RCPU, AT(gbr)), address(x, W0, (by)))
#define BANK (AT(bank) + 4 * (m & 7))
	switch (i->kind) {
	case I_STC_SR:
		a64_ldr_w(e, W0, RCPU, AT(sr));
		a64_orr_w(e, rn, W0, RT);
		break;
	case I_STC_GBR: a64_ldr_w(e, rn, RCPU, AT(gbr)); break;
	case I_STC_VBR: a64_ldr_w(e, rn, RCPU, AT(vbr)); break;
	case I_STC_SSR: a64_ldr_w(e, rn, RCPU, AT(ssr)); break;
	case I_STC_SPC: a64_ldr_w(e, rn, RCPU, AT(spc)); break;
	case I_STC_BANK: a64_ldr_w(e, rn, RCPU, BANK); break;
	case I_STS_MACH: a64_ldr_w(e, rn, RCPU, AT(mach)); break;
	case I_STS_MACL: a64_ldr_w(e, rn, RCPU, AT(macl)); break;
	case I_STS_PR: a64_ldr_w(e, rn, RCPU, AT(pr)); break;
	case I_LDC_GBR: a64_str_w(e, rn, RCPU, AT(gbr)); break;
	case I_LDC_VBR: a64_str_w(e, rn, RCPU, AT(vbr)); break;
	case I_LDC_SSR: a64_str_w(e, rn, RCPU, AT(ssr)); break;
	case I_LDC_SPC: a64_str_w(e, rn, RCPU, AT(spc)); break;
	case I_LDC_BANK: a64_str_w(e, rn, RCPU, BANK); break;
	case I_LDS_MACH: a64_str_w(e, rn, RCPU, AT(mach)); break;
	case I_LDS_MACL: a64_str_w(e, rn, RCPU, AT(macl)); break;
	case I_LDS_PR: a64_str_w(e, rn, RCPU, AT(pr)); break;
	case I_STSL_MACH: FIELD_DOWN(AT(mach), PLAIN); break;
	case I_STSL_MACL: FIELD_DOWN(AT(macl), PLAIN); break;
	case I_STSL_PR: FIELD_DOWN(AT(pr), PLAIN); break;
	case I_STCL_SR: FIELD_DOWN(AT(sr), WITH_T); break;
	case I_STCL_GBR: FIELD_DOWN(AT(gbr), PLAIN); break;
	case I_STCL_VBR: FIELD_DOWN(AT(vbr), PLAIN); break;
	case I_STCL_SSR: FIELD_DOWN(AT(ssr), PLAIN); break;
	case I_STCL_SPC: FIELD_DOWN(AT(spc), PLAIN); break;
	case I_STCL_BANK: FIELD_DOWN(BANK, PLAIN); break;
	case I_LDSL_MACH: FIELD_UP(AT(mach)); break;
	case I_LDSL_MACL: FIELD_UP(AT(macl)); break;
	case I_LDSL_PR: FIELD_UP(AT(pr)); break;
	case I_LDCL_GBR: FIELD_UP(AT(gbr)); break;
	case I_LDCL_VBR: FIELD_UP(AT(vbr)); break;
	case I_LDCL_SSR: FIELD_UP(AT(ssr)); break;
	case I_LDCL_SPC: FIELD_UP(AT(spc)); break;
	case I_LDCL_BANK: FIELD_UP(BANK); break;
	case I_PREF:
		a64_mov_w(e, W0, rn);
		a64_mov_w_imm(e, W2, x->cost + 1);
		emitCall(e, stubPrefetch);
		break;
	case I_NOP: break;
	case I_LDC_SR: {
		// The clocks it takes have passed when an interrupt is let in, which is where the next line begins: x->check has them
		struct A64* const c = &x->c;
		a64_mov_w(e, W0, rn);
		a64_mov_w_imm(e, W2, info(x, x->cost + 1));
		emitCall(e, stubStatus);
		emitTo(a64_cbnz_w(e, W0), c->p);
		takeRoom(c, x->cost);
		coldExit(c, i->pc, true);
		a64_and_w_imm(e, RT, rn, 1);
		emitLoadW(e, W1, RMAP, HEAD(leaves));
		emitTo(a64_cbnz_w(e, W1), c->p);
		leaveBehind(x, i);
		break;
	}
	case I_CLRT: a64_mov_w_imm(e, RT, 0); break;
	case I_SETT: a64_mov_w_imm(e, RT, 1); break;
	case I_CLRMAC:
		a64_mov_w_imm(e, W0, 0);
		a64_str_w(e, W0, RCPU, AT(mach)), a64_str_w(e, W0, RCPU, AT(macl));
		break;
	case I_CLRS: case I_SETS: case I_DIV0U:
		a64_ldr_w(e, W0, RCPU, AT(sr));
		if (i->kind == I_SETS) {
			a64_orr_w_imm(e, W0, W0, 2);
		} else {
			a64_and_w_imm(e, W0, W0, i->kind == I_CLRS ? ~2u : ~(3u << SR_Q_AT));
		}
		a64_str_w(e, W0, RCPU, AT(sr));
		if (i->kind == I_DIV0U) {
			a64_mov_w_imm(e, RT, 0);
		}
		break;
	case I_MOVT: a64_mov_w(e, rn, RT); break;

	case I_MOVB_S0: STORES(SUM(rn, r0), 1, m); break;
	case I_MOVW_S0: STORES(SUM(rn, r0), 2, m); break;
	case I_MOVL_S0: STORES(SUM(rn, r0), 4, m); break;
	case I_MOVB_L0: LOADS(SUM(rm, r0), 1, n); break;
	case I_MOVW_L0: LOADS(SUM(rm, r0), 2, n); break;
	case I_MOVL_L0: LOADS(SUM(rm, r0), 4, n); break;
	case I_MOVL_S4: STORES(address(x, rn, small * 4), 4, m); break;
	case I_MOVL_L4: LOADS(address(x, rm, small * 4), 4, n); break;
	case I_MOVB_S: STORES(rn, 1, m); break;
	case I_MOVW_S: STORES(rn, 2, m); break;
	case I_MOVL_S: STORES(rn, 4, m); break;
	case I_MOVB_M: STORES_DOWN(1, m); break;
	case I_MOVW_M: STORES_DOWN(2, m); break;
	case I_MOVL_M: STORES_DOWN(4, m); break;
	case I_MOVB_L: LOADS(rm, 1, n); break;
	case I_MOVW_L: LOADS(rm, 2, n); break;
	case I_MOVL_L: LOADS(rm, 4, n); break;
	case I_MOVB_P: LOADS_ON(1, n, m); break;
	case I_MOVW_P: LOADS_ON(2, n, m); break;
	case I_MOVL_P: LOADS_ON(4, n, m); break;
	case I_MOVB_S4: STORES(address(x, rm, small), 1, 0); break;
	case I_MOVW_S4: STORES(address(x, rm, small * 2), 2, 0); break;
	case I_MOVB_L4: LOADS(address(x, rm, small), 1, 0); break;
	case I_MOVW_L4: LOADS(address(x, rm, small * 2), 2, 0); break;
	case I_MOVB_SG: STORES(GBR(byte), 1, 0); break;
	case I_MOVW_SG: STORES(GBR(byte * 2), 2, 0); break;
	case I_MOVL_SG: STORES(GBR(byte * 4), 4, 0); break;
	case I_MOVB_LG: LOADS(GBR(byte), 1, 0); break;
	case I_MOVW_LG: LOADS(GBR(byte * 2), 2, 0); break;
	case I_MOVL_LG: LOADS(GBR(byte * 4), 4, 0); break;
	case I_TSTB:
		a64_ldr_w(e, W0, RCPU, AT(gbr));
		access(x, i, SUM(W0, r0), 1, &(struct Access) { .load = true, .size = 1, .reg = -1, .steps = -1, .how = TESTS });
		break;
	case I_MOVW_PC:
		access(x, i, W0, i->pc + 4 + byte * 2, &(struct Access) { .load = true, .sign = true, .size = 2, .reg = (int8_t) n, .steps = -1 });
		break;
	case I_MOVL_PC:
		access(x, i, W0, ((i->pc + 4) & ~3u) + byte * 4, &(struct Access) { .load = true, .size = 4, .reg = (int8_t) n, .steps = -1 });
		break;
	case I_MOVA: a64_mov_w_imm(e, r0, ((i->pc + 4) & ~3u) + byte * 4); break;

	case I_MULL:
		a64_mul_w(e, W0, rn, rm);
		a64_str_w(e, W0, RCPU, AT(macl));
		break;
	case I_MULUW: case I_MULSW:
		(i->kind == I_MULUW ? a64_uxth_w : a64_sxth_w)(e, W0, rn);
		(i->kind == I_MULUW ? a64_uxth_w : a64_sxth_w)(e, W1, rm);
		a64_mul_w(e, W0, W0, W1);
		a64_str_w(e, W0, RCPU, AT(macl));
		break;
	case I_DMULUL: case I_DMULSL:
		(i->kind == I_DMULUL ? a64_umull : a64_smull)(e, W0, rn, rm);
		a64_str_w(e, W0, RCPU, AT(macl));
		a64_lsr_x_imm(e, W0, W0, 32);
		a64_str_w(e, W0, RCPU, AT(mach));
		break;
	case I_DIV0S:
		a64_ldr_w(e, W0, RCPU, AT(sr));
		a64_lsr_w_imm(e, W1, rn, 31);
		a64_lsr_w_imm(e, W2, rm, 31);
		emitPut(e, W0, W1, SR_Q_AT, 1);
		emitPut(e, W0, W2, SR_M_AT, 1);
		a64_str_w(e, W0, RCPU, AT(sr));
		a64_eor_w(e, RT, W1, W2);
		break;
	case I_DIV1:
		// Both ways to go on, in 33 bits: the highest is what goes out, with the borrow or the carry
		a64_ldr_w(e, W0, RCPU, AT(sr));
		a64_mov_w(e, W1, rn);
		a64_mov_w(e, W3, rm);
		a64_add_x(e, W1, W1, W1);
		a64_mov_w(e, W2, RT);
		a64_add_x(e, W1, W1, W2);
		a64_add_x(e, W2, W1, W3);
		a64_sub_x(e, W3, W1, W3);
		a64_lsr_w_imm(e, W1, W0, SR_M_AT - SR_Q_AT);
		a64_eor_w(e, W1, W1, W0);
		emitTest(e, W1, 1u << SR_Q_AT);
		a64_csel_x(e, W3, W3, W2, A64_EQ);   // less, if Q is M
		a64_mov_w(e, rn, W3);
		a64_lsr_x_imm(e, W3, W3, 32);
		a64_and_w_imm(e, W3, W3, 1);
		a64_eor_w_imm(e, RT, W3, 1);
		a64_lsr_w_imm(e, W1, W0, SR_M_AT);
		a64_eor_w(e, W3, W3, W1);
		emitPut(e, W0, W3, SR_Q_AT, 1);
		a64_str_w(e, W0, RCPU, AT(sr));
		break;

	case I_TST: a64_tst_w(e, rn, rm); setT(x, A64_EQ); break;
	case I_AND: a64_and_w(e, rn, rn, rm); break;
	case I_XOR: a64_eor_w(e, rn, rn, rm); break;
	case I_OR: a64_orr_w(e, rn, rn, rm); break;
	case I_NOT: a64_mvn_w(e, rn, rm); break;
	case I_NEG: a64_neg_w(e, rn, rm); break;
	case I_ADD: a64_add_w(e, rn, rn, rm); break;
	case I_SUB: a64_sub_w(e, rn, rn, rm); break;
	case I_MOV: a64_mov_w(e, rn, rm); break;
	case I_ADDI: emitAdd(e, rn, rn, number); break;
	case I_MOVI: a64_mov_w_imm(e, rn, number); break;
	case I_CMPSTR:
		a64_eor_w(e, W0, rn, rm);
		a64_mov_w_imm(e, W1, 0x01010101);
		a64_sub_w(e, W1, W0, W1);
		a64_mvn_w(e, W0, W0);
		a64_and_w(e, W1, W1, W0);
		emitTest(e, W1, 0x80808080);
		setT(x, A64_NE);
		break;
	case I_XTRCT:
		a64_lsr_w_imm(e, W0, rn, 16);
		a64_lsl_w_imm(e, W1, rm, 16);
		a64_orr_w(e, rn, W0, W1);
		break;
	case I_SWAPB:
		a64_lsr_w_imm(e, W1, rm, 8);
		a64_mov_w(e, W0, rm);
		a64_mov_w(e, W2, rm);
		emitPut(e, W0, W1, 0, 8);
		emitPut(e, W0, W2, 8, 8);
		a64_mov_w(e, rn, W0);
		break;
	case I_SWAPW: a64_ror_w_imm(e, rn, rm, 16); break;
	case I_EXTUB: a64_uxtb_w(e, rn, rm); break;
	case I_EXTUW: a64_uxth_w(e, rn, rm); break;
	case I_EXTSB: a64_sxtb_w(e, rn, rm); break;
	case I_EXTSW: a64_sxth_w(e, rn, rm); break;

	case I_CMPEQ: a64_cmp_w(e, rn, rm); setT(x, A64_EQ); break;
	case I_CMPHS: a64_cmp_w(e, rn, rm); setT(x, A64_HS); break;
	case I_CMPGE: a64_cmp_w(e, rn, rm); setT(x, A64_GE); break;
	case I_CMPHI: a64_cmp_w(e, rn, rm); setT(x, A64_HI); break;
	case I_CMPGT: a64_cmp_w(e, rn, rm); setT(x, A64_GT); break;
	case I_CMPPZ: a64_cmp_w_imm(e, rn, 0); setT(x, A64_GE); break;
	case I_CMPPL: a64_cmp_w_imm(e, rn, 0); setT(x, A64_GT); break;
	case I_CMPEQI:
		if (number < 4096) {
			a64_cmp_w_imm(e, r0, number);
		} else {
			a64_mov_w_imm(e, W0, number);
			a64_cmp_w(e, r0, W0);
		}
		setT(x, A64_EQ);
		break;
	case I_DT: a64_subs_w_imm(e, rn, rn, 1); setT(x, A64_EQ); break;
	case I_ADDC: case I_SUBC: case I_NEGC:   // in 33 bits
		if (i->kind == I_NEGC) {
			a64_mov_w_imm(e, W0, 0);
		} else {
			a64_mov_w(e, W0, rn);
		}
		a64_mov_w(e, W1, rm);
		a64_mov_w(e, W2, RT);
		(i->kind == I_ADDC ? a64_add_x : a64_sub_x)(e, W0, W0, W1);
		(i->kind == I_ADDC ? a64_add_x : a64_sub_x)(e, W0, W0, W2);
		a64_mov_w(e, rn, W0);
		a64_lsr_x_imm(e, W0, W0, 32);
		a64_and_w_imm(e, RT, W0, 1);
		break;
	case I_ADDV: case I_SUBV:
		a64_eor_w(e, W1, rn, rm);
		(i->kind == I_ADDV ? a64_add_w : a64_sub_w)(e, W0, rn, rm);
		if (i->kind == I_ADDV) {
			a64_mvn_w(e, W1, W1);
		}
		a64_eor_w(e, W2, rn, W0);
		a64_and_w(e, W1, W1, W2);
		a64_mov_w(e, rn, W0);
		a64_lsr_w_imm(e, RT, W1, 31);
		break;

	case I_SHLL: a64_lsr_w_imm(e, RT, rn, 31); a64_lsl_w_imm(e, rn, rn, 1); break;
	case I_SHLR: a64_and_w_imm(e, RT, rn, 1); a64_lsr_w_imm(e, rn, rn, 1); break;
	case I_SHAR: a64_and_w_imm(e, RT, rn, 1); a64_asr_w_imm(e, rn, rn, 1); break;
	case I_ROTL: a64_lsr_w_imm(e, RT, rn, 31); a64_ror_w_imm(e, rn, rn, 31); break;
	case I_ROTR: a64_and_w_imm(e, RT, rn, 1); a64_ror_w_imm(e, rn, rn, 1); break;
	case I_ROTCL:
		a64_lsr_w_imm(e, W0, rn, 31);
		a64_lsl_w_imm(e, rn, rn, 1);
		a64_orr_w(e, rn, rn, RT);
		a64_mov_w(e, RT, W0);
		break;
	case I_ROTCR:
		a64_and_w_imm(e, W0, rn, 1);
		a64_lsr_w_imm(e, rn, rn, 1);
		a64_lsl_w_imm(e, W1, RT, 31);
		a64_orr_w(e, rn, rn, W1);
		a64_mov_w(e, RT, W0);
		break;
	case I_SHLL2: a64_lsl_w_imm(e, rn, rn, 2); break;
	case I_SHLL8: a64_lsl_w_imm(e, rn, rn, 8); break;
	case I_SHLL16: a64_lsl_w_imm(e, rn, rn, 16); break;
	case I_SHLR2: a64_lsr_w_imm(e, rn, rn, 2); break;
	case I_SHLR8: a64_lsr_w_imm(e, rn, rn, 8); break;
	case I_SHLR16: a64_lsr_w_imm(e, rn, rn, 16); break;
	case I_SHAD: case I_SHLD:                // (to the right by 32 less the lowest five bits: by 31 less them, and one more)
		a64_mov_w(e, W0, rn);
		a64_mov_w(e, W1, rm);
		a64_mvn_w(e, W2, W1);
		(i->kind == I_SHAD ? a64_asrv_w : a64_lsrv_w)(e, W2, W0, W2);
		(i->kind == I_SHAD ? a64_asr_w_imm : a64_lsr_w_imm)(e, W2, W2, 1);
		a64_lslv_w(e, W0, W0, W1);
		a64_cmp_w_imm(e, W1, 0);
		a64_csel_w(e, rn, W0, W2, A64_GE);
		break;
	case I_TSTI:
		if (byte) {
			a64_mov_w_imm(e, W1, byte);
			a64_tst_w(e, r0, W1);
			setT(x, A64_EQ);
		} else {
			a64_mov_w_imm(e, RT, 1);
		}
		break;
	case I_ANDI: case I_XORI: case I_ORI:
		a64_mov_w_imm(e, W1, byte);
		(i->kind == I_ANDI ? a64_and_w : i->kind == I_XORI ? a64_eor_w : a64_orr_w)(e, r0, r0, W1);
		break;
	default: x->failed = true; break;
	}
	x->cost += i->cost;
}

// The delay slot, and on to where the jump goes: to the block's end. x->cost has the jump's own clocks
static void slotAndGo(struct Ctx* x, const struct Inst* i, uint32_t target) {
	struct A64* const e = &x->e;
	const struct Inst* const s = &x->slots[i->slot];
	x->inSlot = true, x->target = target;
	if (!(s->pc & (LINE - 1))) {
		line(x, s->pc);
	}
	simple(x, s);
	takeRoom(e, x->cost);
	if (target & 1) {
		emitGo(e, stubDispatch);
	} else {
		goLink(x, e, target);
	}
	x->inSlot = false;
}

bool sh3BackendCompile(struct Jit* j, struct Block* b, const struct Inst* in, unsigned count, const struct Inst* slots, uint32_t check) {
	codeMemWrite();
	struct Ctx x = { .j = j, .b = b, .in = in, .slots = slots, .count = count, .check = check, .fresh = -1,
		.e = { .p = CODE(j->hot), .end = CODE(j->hotEnd) }, .c = { .p = CODE(j->cold), .end = CODE(j->coldEnd) } };
	struct A64* const e = &x.e;
	struct Later {                           // jumps with a slot from the middle of the block
		a64ins* site;
		uint32_t cost;
		const struct Inst* i;
	} later[MAX_INSTS];
	unsigned laters = 0;
	bool ended = false;
	b->entry = j->hot;
	if (!b->careful) {
		a64_cmp_w_imm(e, RROOM, check);
		emitTo(a64_bcond(e, A64_LE), x.c.p);
		b->late = BYTES(a64_link_site(&x.c));
		coldExit(&x.c, b->pc, false);
	}
	for (unsigned n = 0; n < count; n++) {
		const struct Inst* const i = &in[n];
		int const rn = host[i->op >> 8 & 15];
		if (!n || !(i->pc & (LINE - 1))) {
			if (b->careful) {
				a64_cmp_w_imm(e, RROOM, x.cost);
				emitTo(a64_bcond(e, A64_LE), x.c.p);
				takeRoom(&x.c, x.cost);
				coldExit(&x.c, i->pc, false);
			}
			line(&x, i->pc);
		}
		switch (i->kind) {
		case I_BT: case I_BF: case I_BTS: case I_BFS: {
			bool const set = i->kind == I_BT || i->kind == I_BTS, slow = i->kind >= I_BTS && i->kind != I_BF && i->kind != I_BT;
			a64ins* site;
			if (x.fresh >= 0) {
				site = a64_bcond(e, set ? x.fresh : x.fresh ^ 1);
			} else {
				site = (set ? a64_cbnz_w : a64_cbz_w)(e, RT);
			}
			if (slow) {
				later[laters++] = (struct Later) { site, x.cost + 2, i };
			} else {
				emitTo(site, x.c.p);
				takeRoom(&x.c, x.cost + 3);
				goLink(&x, &x.c, i->to);
			}
			x.cost++;
			break;
		}
		case I_BSR: case I_BSRF: case I_JSR: case I_BRA: case I_BRAF: case I_JMP: case I_RTS:
			if (i->kind == I_RTS) {
				a64_ldr_w(e, RTARGET, RCPU, AT(pr));
			} else if (i->kind == I_BSRF || i->kind == I_BRAF) {
				emitAdd(e, W0, rn, i->pc + 4);
				a64_mov_w(e, RTARGET, W0);
			} else if (i->kind == I_JSR || i->kind == I_JMP) {
				a64_mov_w(e, RTARGET, rn);
			}
			if (i->kind == I_BSR || i->kind == I_BSRF || i->kind == I_JSR) {
				a64_mov_w_imm(e, W0, i->pc + 4);
				a64_str_w(e, W0, RCPU, AT(pr));
			}
			x.cost += 2;
			slotAndGo(&x, i, i->to);
			ended = true;
			break;
		default: simple(&x, i); break;
		}
	}
	if (!ended) {
		uint32_t const next = in[count - 1].pc + 2;
		takeRoom(e, x.cost);
		if (next & (LINE - 1)) {             // what comes is the exact processor's
			a64_mov_w_imm(e, W0, next);
			a64_mov_w_imm(e, W1, 1);
			emitGo(e, stubExit);
		} else {
			goLink(&x, e, next);
		}
	}
	for (unsigned n = 0; n < laters; n++) {
		emitTo(later[n].site, e->p);
		x.cost = later[n].cost, x.fresh = -1;
		slotAndGo(&x, later[n].i, later[n].i->to);
	}
	if (e->full || x.c.full || x.failed) {
		codeMemRun();
		return false;
	}
	uint8_t* const hot = j->hot;
	uint8_t* const cold = j->cold;
	j->hot = (uint8_t*) (((uintptr_t) e->p + 15) & ~(uintptr_t) 15);
	j->cold = (uint8_t*) (((uintptr_t) x.c.p + 3) & ~(uintptr_t) 3);
	__builtin___clear_cache((char*) hot, (char*) j->hot);
	__builtin___clear_cache((char*) cold, (char*) j->cold);
	for (unsigned n = 0; n < b->outs; n++) {
		sh3BackendLink(b->out[n].site, b->out[n].stub);
	}
	codeMemRun();
	return true;
}

#endif
