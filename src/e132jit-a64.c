/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

// The Hyperstone recompiler's backend for AArch64, and through Arqulators' x64a64.h for x86-64 as well, where it can be checked against the exact
// processor.
//
// The global registers are in the host's, the local ones, which move, in their places in memory. The flags are as the host has them.

#include "e132jit-internal.h"

#if E132_JIT

#include <string.h>

// w0 to w3 are scratch. The rest of these are spread over what x86-64 has, and the others are slots there.
#ifdef __x86_64__
#define A64X64_MAP { RDI, RSI, RDX, -1, -1, R8, R9, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, R15, -1, -1, -1, -1, -1, RBP, RBX, R12, R13, R14, -1 }
#include "../arqulators/emit/x64a64.h"
enum { F_N = 7, F_Z = 6, F_C = 0, F_V = 11 };
#else
#include "../arqulators/emit/a64emit.h"
enum { F_N = 31, F_Z = 30, F_C = 29, F_V = 28 };
#endif
#include "../arqulators/emit/codemem.h"

enum {
	W0, W1, W2, W3,
	RCALL = 16,
	RAFTER = 17, // the length of the last instruction before the block
	RWRITE = 24,
	RFLAGS = 25,
	RROOM = 26,  // the cycles to the limit, but for those that the block has still to take off
	RREAD = 27,
	RCPU = 28,
	RMAP = 29,
	STUB_ROOM = 8192,
};

// Which registers the global ones are in: w4 to w15 are lost in calls
static const uint8_t host[32] = {
	[2] = 19, [3] = 5, [4] = 6, [5] = 20, [6] = 21, [7] = 22, [8] = 23, [9] = 4, [10] = 7, [11] = 8, [12] = 9, [13] = 10, [14] = 11, [15] = 12, [G_SP] = 13,
};

enum { GLOBALS = offsetof(struct E132, global), LOCALS = offsetof(struct E132, local), STATUS = GLOBALS + 4, INNER = offsetof(struct E132, inner) };
_Static_assert(INNER < 4096, "the memory inside is near");

static uint8_t* stubExit;     // w0 the address, w1 what comes to `after`
static uint8_t* stubExitLink; // and w2 the link's number
static uint8_t* stubLeft;     // everything is in place
static uint8_t* stubDispatch; // w0 the address, w1 the mode
static uint8_t* stubWritten;  // x0 where, w1 the size
static uint8_t* stubLoad;     // w0 where, x1 the address behind the instruction and the bytes << 32, w2 the info
static uint8_t* stubStore;    // the same
static uint8_t* stubStep;     // w0 the address, w1 the next, w2 the info, w3 what is to come
static uint8_t* stubAgain;    // w0 the address behind the branch, w1 the length before, w2 the info

#define BYTES(p) ((uint8_t*) (p))
#define CODE(p) ((a64ins*) (void*) (p))

uint32_t e132BackendFlags(uint32_t sr) {
	return (sr & SR_Z ? 1u << F_Z : 0) | (sr & SR_N ? 1u << F_N : 0) | (sr & SR_V ? 1u << F_V : 0) | (sr & SR_C ? 1u << F_C : 0);
}

uint32_t e132BackendSr(uint32_t flags) {
	return (flags >> F_Z & 1) * SR_Z | (flags >> F_N & 1) * SR_N | (flags >> F_V & 1) * SR_V | (flags >> F_C & 1) * SR_C;
}

void e132BackendLink(uint8_t* site, const void* to) {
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

// The flags as they are, into a register
static void emitGetFlags(struct A64* e, int rd) {
#ifdef __x86_64__
	int const h = x64Out(rd, X64_S0);
	e8(X(e), 0x9C);
	xPop(X(e), h);
	x64Put(e, rd, h);
#else
	a64(e, 0xD53B4200 | (uint32_t) rd);
#endif
}

static bool emitFits(uint32_t v) {           // a logical instruction's immediate
#ifdef __x86_64__
	return v != 0;
#else
	return a64_logimm32(v) >= 0;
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

static void emitStoreB(struct A64* e, int rt, int rn, int off) {
#ifdef __x86_64__
	a64_strb_w(e, rt, rn, (uint32_t) off);
#else
	a64(e, 0x38000000 | ((uint32_t) off & 0x1FF) << 12 | (uint32_t) rn << 5 | (uint32_t) rt);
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

// --- Stubs ---

static void saveRegs(struct A64* e, bool all) {
	for (unsigned n = 2; n < 32; n++) {
		if (host[n] && (all || host[n] < 19)) {
			a64_str_w(e, host[n], RCPU, GLOBALS + 4 * n);
		}
	}
}

static void loadRegs(struct A64* e, bool all) {
	for (unsigned n = 2; n < 32; n++) {
		if (host[n] && (all || host[n] < 19)) {
			a64_ldr_w(e, host[n], RCPU, GLOBALS + 4 * n);
		}
	}
}

static uint8_t* helper(struct A64* e, const void* function, bool all, bool times) {
	uint8_t* const at = BYTES(e->p);
	a64_stp_x_pre(e, RAFTER, 30, SP, -16);
	saveRegs(e, all);
	if (all) {
		emitStoreW(e, W2, RMAP, HEAD(info));
		emitStoreW(e, W3, RMAP, HEAD(back));
		emitStoreW(e, RAFTER, RMAP, HEAD(after));
		emitStoreW(e, RFLAGS, RMAP, HEAD(flags));
	}
	if (all || times) {
		emitStoreW(e, RROOM, RMAP, HEAD(room));
	}
	a64_mov_x_imm(e, RCALL, (uintptr_t) function);
	a64_call_c(e, RCALL);
	loadRegs(e, all);
	if (all || times) {
		emitLoadW(e, RROOM, RMAP, HEAD(room));
	}
	if (all) {
		emitLoadW(e, RFLAGS, RMAP, HEAD(flags));
	}
	a64_ldp_x_post(e, RAFTER, 30, SP, 16);
	a64_ret(e);
	return at;
}

// A half or a word for the picture that the board has (see E132Bus), which is most of what some programs store: without a call. The rest goes on to the
// helper right behind this. (Only w0 to w3 and w16 are free.)
static void overWord(struct A64* e) {        // w1 to x3, but for the halves with a bit of w2
	a64_lsr_w_imm(e, W0, W1, 16);
	a64_tst_w(e, W0, W2);
	a64ins* const first = a64_bcond(e, A64_NE);
	a64_strh_w(e, W0, W3, 0);
	emitTo(first, e->p);
	a64_tst_w(e, W1, W2);
	a64ins* const second = a64_bcond(e, A64_NE);
	a64_strh_w(e, W1, W3, 2);
	emitTo(second, e->p);
}

static uint8_t* overStub(struct A64* e) {
	enum { FROM = offsetof(struct E132Over, from), SIZE = offsetof(struct E132Over, size), TO = offsetof(struct E132Over, to), CLEAR = offsetof(struct E132Over, clear) };
	uint8_t* const at = BYTES(e->p);
	emitLoadX(e, W3, RMAP, HEAD(over));
	a64_ldr_w(e, RCALL, W3, FROM);
	a64_ldr_w(e, W3, W3, SIZE);
	a64_sub_w(e, RCALL, W0, RCALL);
	a64_cmp_w(e, RCALL, W3);
	a64ins* const elsewhere = a64_bcond(e, A64_HS);
	a64_lsr_x_imm(e, W3, W1, 32);
	a64_cmp_w_imm(e, W3, 4);
	a64ins* const pair = a64_bcond(e, A64_HI);
	a64ins* const word = a64_bcond(e, A64_EQ);
	a64_cmp_w_imm(e, W3, 2);
	a64ins* const byte = a64_bcond(e, A64_NE);
	emitLoadX(e, W3, RMAP, HEAD(over));
	emitLoadW(e, W1, RMAP, HEAD(data[0]));
	a64_ldrh_w(e, W2, W3, CLEAR);
	a64_ldr_x(e, W3, W3, TO);
	a64_and_w_imm(e, RCALL, RCALL, ~1u);
	a64_tst_w(e, W1, W2);
	a64ins* const clear = a64_bcond(e, A64_NE);
	a64_strh_w_reg(e, W1, W3, RCALL);
	a64ins* const stored = a64_b(e);

	emitTo(pair, e->p);                  // (the first word here, the second as a word by itself; one across the picture's end is the helper's)
	emitLoadX(e, W3, RMAP, HEAD(over));
	a64_ldr_w(e, W3, W3, SIZE);
	a64_and_w_imm(e, RCALL, RCALL, ~3u);
	a64_sub_w(e, W3, W3, RCALL);
	a64_cmp_w_imm(e, W3, 8);
	a64ins* const across = a64_bcond(e, A64_LO);
	emitLoadX(e, W3, RMAP, HEAD(over));
	emitLoadW(e, W1, RMAP, HEAD(data[0]));
	a64_ldrh_w(e, W2, W3, CLEAR);
	a64_ldr_x(e, W3, W3, TO);
	a64_add_x(e, W3, W3, RCALL);
	overWord(e);
	emitLoadW(e, W1, RMAP, HEAD(data[1]));
	a64_add_x_imm(e, W3, W3, 4);
	overWord(e);
	a64ins* const both = a64_b(e);

	emitTo(word, e->p);
	emitLoadX(e, W3, RMAP, HEAD(over));
	emitLoadW(e, W1, RMAP, HEAD(data[0]));
	a64_ldrh_w(e, W2, W3, CLEAR);
	a64_ldr_x(e, W3, W3, TO);
	a64_and_w_imm(e, RCALL, RCALL, ~3u);
	a64_add_x(e, W3, W3, RCALL);
	overWord(e);

	emitTo(clear, e->p), emitTo(stored, e->p), emitTo(byte, e->p), emitTo(both, e->p);
	a64_mov_w_imm(e, W1, 1);
	emitStoreB(e, W1, RMAP, HEAD(wrote));
	a64_mov_w_imm(e, W1, 0);
	emitStoreW(e, W1, RMAP, HEAD(leaves));
	a64_ret(e);
	emitTo(elsewhere, e->p), emitTo(across, e->p);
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
	emitLoadX(e, RREAD, RMAP, HEAD(read));
	a64_mov_x_imm(e, W2, offsetof(struct E132Bus, write) - offsetof(struct E132Bus, read));
	a64_add_x(e, RWRITE, RREAD, W2);
	emitLoadW(e, RROOM, RMAP, HEAD(room));
	emitLoadW(e, RFLAGS, RMAP, HEAD(flags));
	emitLoadW(e, RAFTER, RMAP, HEAD(after));
	loadRegs(e, true);
	a64_br(e, W1);

	stubExitLink = BYTES(e->p);
	emitStoreW(e, W2, RMAP, HEAD(link));
	stubExit = BYTES(e->p);
	emitStoreW(e, W0, RMAP, HEAD(pc));
	emitStoreW(e, W1, RMAP, HEAD(after));
	emitStoreW(e, RFLAGS, RMAP, HEAD(flags));
	saveRegs(e, true);
	a64ins* const out = a64_b(e);
	stubLeft = BYTES(e->p);
	a64_mov_w_imm(e, W0, 1);
	emitStoreW(e, W0, RMAP, HEAD(raw));
	emitTo(out, e->p);
	emitStoreW(e, RROOM, RMAP, HEAD(room));
	a64_ldp_x(e, 19, 20, SP, 16);
	a64_ldp_x(e, 21, 22, SP, 32);
	a64_ldp_x(e, 23, 24, SP, 48);
	a64_ldp_x(e, 25, 26, SP, 64);
	a64_ldp_x(e, 27, 28, SP, 80);
	a64_ldp_x_post(e, 29, 30, SP, 96);
	a64_ret(e);

	stubDispatch = BYTES(e->p);
	a64_orr_x_lsl(e, W1, W0, W1, 32);        // (as the lookup has the two)
	a64_lsr_x_imm(e, W2, W1, 32 - 6);
	a64_and_w_imm(e, W2, W2, ~63u);
	a64_lsr_w_imm(e, W3, W0, 1);
	a64_eor_w(e, W2, W2, W3);
	a64_lsr_w_imm(e, W3, W0, 15);
	a64_eor_w(e, W2, W2, W3);
	a64_ubfm_w(e, W2, W2, 0, LOOKUP_BITS - 1);
	emitLoadX(e, W3, RMAP, HEAD(lookup));
	a64_add_x_lsl(e, W2, W3, W2, 4);
	a64_ldr_x(e, W3, W2, offsetof(struct Lookup, pc));
	a64_cmp_x(e, W3, W1);
	a64ins* const none = a64_bcond(e, A64_NE);
	a64_ldr_x(e, W2, W2, offsetof(struct Lookup, code));
	a64_br(e, W2);
	emitTo(none, e->p);
	a64_mov_w(e, W1, RAFTER);
	emitGo(e, stubExit);

	stubWritten = helper(e, (const void*) e132HelpWritten, false, false);
	stubLoad = helper(e, (const void*) e132HelpLoad, false, true);
	stubStore = overStub(e);
	helper(e, (const void*) e132HelpStore, false, true);
	stubStep = helper(e, (const void*) e132HelpStep, true, true);
	stubAgain = helper(e, (const void*) e132HelpAgain, true, true);
}

bool e132BackendInit(struct Jit* j) {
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

// Flags that the last instruction to set them left, not worked out yet: from what they can be got again
enum Late { LATE_NONE, LATE_ADD, LATE_SUB, LATE_CMP, LATE_NZ, LATE_Z };
static const uint8_t lateMask[] = { 0, SR_FLAGS, SR_FLAGS, SR_FLAGS, SR_N | SR_Z, SR_Z };

struct Ctx {
	struct Jit* j;
	struct Block* b;
	const struct Inst* in;
	const struct Inst* slots;
	unsigned count, at;
	struct A64 e, c;     // the body, and the cold code
	uint32_t cost;       // cycles not taken from RROOM yet
	uint32_t next;       // where the program goes on behind the instruction
	uint32_t prev;       // the length of the instruction before it
	bool inSlot;         // it's behind a delayed branch that is taken
	enum Late late;
	int lateA, lateB, lateR; // registers, or -1: first, second (or lateImm), and the result
	uint32_t lateImm;
	enum Late fresh;     // the host's flags are the last instruction's, of this kind
	bool failed;
};

static unsigned second(unsigned g) {
	return g < G_LOCAL ? g + 1 : G_LOCAL + ((g - G_LOCAL + 1) & 63);
}

static bool inHost(unsigned g) {
	return g < 32 && host[g];
}

static uint32_t placeOf(unsigned g) {
	return g < G_LOCAL ? GLOBALS + 4 * g : LOCALS + 4 * (g - G_LOCAL);
}

static int readReg(struct A64* e, unsigned g, int scratch) {
	if (inHost(g)) {
		return host[g];
	}
	if (g == G_ZERO) {
		a64_mov_w_imm(e, scratch, 0);
	} else {
		a64_ldr_w(e, scratch, RCPU, placeOf(g));
	}
	return scratch;
}

static int destReg(unsigned g, int scratch) {
	return inHost(g) ? host[g] : scratch;
}

static void wrote(struct A64* e, unsigned g, int h) {
	if (!inHost(g)) {
		a64_str_w(e, h, RCPU, placeOf(g));
	} else if (host[g] != h) {
		a64_mov_w(e, host[g], h);
	}
}

static void emitAdd(struct A64* e, int rd, int rn, uint32_t v, int scratch) {
	if (v < 4096) {
		a64_add_w_imm(e, rd, rn, v);
	} else if (0u - v < 4096) {
		a64_sub_w_imm(e, rd, rn, 0u - v);
	} else {
		a64_mov_w_imm(e, scratch, v);
		a64_add_w(e, rd, rn, scratch);
	}
}

static unsigned setsOf(const struct Inst* i) {
	switch (i->kind) {
	case K_ADD: case K_SUB: case K_CMP: case K_SHL: return SR_FLAGS;
	case K_MOV: return i->access ? 0 : i->b == G_NONE ? SR_N | SR_Z | SR_V : SR_N | SR_Z;
	case K_AND: case K_ANDN: case K_OR: case K_XOR: case K_NOT: case K_TEST: return SR_Z;
	case K_SHR: case K_SAR: case K_SHR2: case K_SAR2: return SR_C | SR_N | SR_Z;
	case K_MUL: case K_MULU: case K_MULS: return SR_N | SR_Z;
	default: return 0;
	}
}

// Which of these flags are looked at behind the instruction, before others take their place: in the low bits those that have to be in RFLAGS, and above 4
// those that only a way out needs
static unsigned observed(const struct Ctx* x, unsigned mask) {
	if (x->inSlot) {
		return mask;
	}
	unsigned hard = 0, soft = 0;
	for (unsigned n = x->at + 1; n < x->count && mask; n++) {
		const struct Inst* const i = &x->in[n];
		soft |= x->b->careful ? mask : 0;
		switch (i->kind) {
		case K_SET: hard |= mask & i->flags; break;
		case K_LOAD: case K_STORE: case K_FRAME: soft |= mask; break;
		case K_RETURN: return hard | (soft | mask) << 4;
		case K_BRANCH: case K_DELAYED: case K_STEP: case K_CALL: hard |= mask; break;
		default: break;
		}
		mask &= ~setsOf(i);
	}
	return hard | mask | soft << 4;
}

static unsigned hostFlags(unsigned flags) {
	return e132BackendFlags(flags);
}

// RFLAGS from the host's flags after an addition or subtraction. other: the host did the other of the two. What the host's flags still are; w3 is lost
static enum Late takeFlags(struct A64* e, enum Late what, bool other) {
	enum Late fresh = what;
	emitGetFlags(e, RFLAGS);
#ifdef __x86_64__
	if (other) {
		a64_eor_w_imm(e, RFLAGS, RFLAGS, 1u << F_C);
		fresh = LATE_NONE;
	}
	if (what == LATE_CMP) {                  // N: less, with signs
		a64_lsr_w_imm(e, W3, RFLAGS, F_V - F_N);
		a64_and_w_imm(e, W3, W3, 1u << F_N);
		a64_eor_w(e, RFLAGS, RFLAGS, W3);
		fresh = LATE_NONE;
	}
#else
	(void) other;
	if (what != LATE_ADD) {                  // its carry after a subtraction is the other way round, however it was made
		a64_eor_w_imm(e, RFLAGS, RFLAGS, 1u << F_C);
	}
	if (what == LATE_CMP) {
		a64(e, 0x4A000000 | RFLAGS << 16 | (F_N - F_V) << 10 | RFLAGS << 5 | RFLAGS);
	}
#endif
	return fresh;
}

// ... and those that tell what a result is; w3 is lost
static enum Late takeResult(struct A64* e, enum Late what, int r) {
	a64_tst_w(e, r, r);
	if (what == LATE_NZ) {
		emitGetFlags(e, W3);
#ifdef __x86_64__
		a64_and_w_imm(e, W3, W3, 1u << F_N | 1u << F_Z);
#endif
		a64_and_w_imm(e, RFLAGS, RFLAGS, ~(1u << F_N | 1u << F_Z));
		a64_orr_w(e, RFLAGS, RFLAGS, W3);
	} else {
		a64_cset_w(e, W3, A64_EQ);
		emitPut(e, RFLAGS, W3, F_Z, 1);
	}
#ifdef __x86_64__
	return LATE_NONE;
#else
	return what;
#endif
}

// rd (31: only the flags) = rn plus or minus an immediate. Whether the host did the other of the two
static bool emitSet(struct A64* e, bool sub, int rd, int rn, uint32_t v, int scratch) {
	bool const small = v < 4096, other = !small && 0u - v < 4096;
	if (small || other) {
		uint32_t const by = small ? v : 0u - v;
		if (sub != other) {
			if (rd == 31) {
				a64_cmp_w_imm(e, rn, by);
			} else {
				a64_subs_w_imm(e, rd, rn, by);
			}
		} else {
			a64_adds_w_imm(e, rd == 31 ? scratch : rd, rn, by);
		}
	} else {
		a64_mov_w_imm(e, scratch, v);
		if (sub) {
			if (rd == 31) {
				a64_cmp_w(e, rn, scratch);
			} else {
				a64_subs_w(e, rd, rn, scratch);
			}
		} else {
			a64_adds_w(e, rd == 31 ? scratch : rd, rn, scratch);
		}
	}
	return other;
}

// The late flags, worked out again, in either part of the code. w2 and w3 are lost, not w0 and w1.
static void lateFlags(const struct Ctx* x, struct A64* e) {
	if (x->late == LATE_NONE) {
		return;
	}
	if (x->late >= LATE_NZ) {
		takeResult(e, x->late, readReg(e, (unsigned) x->lateR, W2));
		return;
	}
	bool const sub = x->late != LATE_ADD;
	int a;
	if (x->lateA >= 0) {
		a = readReg(e, (unsigned) x->lateA, W2);
	} else {
		// The first operand from the result
		int const r = readReg(e, (unsigned) x->lateR, W2);
		if (x->lateB < 0) {
			emitAdd(e, W2, r, sub ? x->lateImm : 0u - x->lateImm, W3);
		} else {
			int const b = readReg(e, (unsigned) x->lateB, W3);
			(sub ? a64_add_w : a64_sub_w)(e, W2, r, b);
		}
		a = W2;
	}
	bool other = false;
	if (x->lateB < 0) {
		other = emitSet(e, sub, 31, a, x->lateImm, W3);
	} else {
		int const b = readReg(e, (unsigned) x->lateB, W3);
		if (sub) {
			a64_cmp_w(e, a, b);
		} else {
			a64_adds_w(e, W3, a, b);
		}
	}
	takeFlags(e, x->late, other);
}

static void settleFlags(struct Ctx* x) {
	if (x->late != LATE_NONE) {
		lateFlags(x, &x->e);
		x->late = LATE_NONE;
		x->fresh = LATE_NONE;
	}
}

// Before the instruction's own code, which sets these flags and writes a register (or G_NONE): late flags are worked out if they couldn't be any more
// and anything will look at them
static void before(struct Ctx* x, unsigned sets, unsigned g) {
	if (x->late == LATE_NONE) {
		return;
	}
	if (sets) {
		unsigned const left = lateMask[x->late] & ~sets;
		if (left && observed(x, left)) {
			settleFlags(x);
		}
		x->late = LATE_NONE;
	} else if (x->late >= LATE_NZ ? x->lateR == (int) g : x->lateB == (int) g || (x->lateA >= 0 ? x->lateA : x->lateR) == (int) g) {
		settleFlags(x);
	}
}

static uint32_t info(const struct Ctx* x, const struct Inst* i) {
	return x->cost | (uint32_t) (x->b->careful || x->inSlot ? 0 : i->rest) << 16;
}

static void takeRoom(struct A64* e, uint32_t cost) {
	if (cost) {
		a64_sub_w_imm(e, RROOM, RROOM, cost);
	}
}

// A way out from the cold code, with RROOM right
static void coldExit(const struct Ctx* x, struct A64* c, uint32_t pc, uint32_t after) {
	lateFlags(x, c);
	a64_mov_w_imm(c, W0, pc);
	if (after == AFTER_UNKNOWN) {
		a64_mov_w(c, W1, RAFTER);
	} else {
		a64_mov_w_imm(c, W1, after);
	}
	emitGo(c, stubExit);
}

static void goLink(struct Ctx* x, struct A64* e, uint32_t target, uint32_t frame, uint32_t length) {
	uint32_t number;
	struct Link* const l = e132JitLink(x->j, x->b, target, modeOf(x->j, frame), &number);
	if (!l) {
		x->failed = true;
		return;
	}
	a64_mov_w_imm(e, RAFTER, length);
	l->site = BYTES(a64_link_site(e));
	l->stub = BYTES(x->c.p);
	a64_mov_w_imm(&x->c, W0, target);
	a64_mov_w_imm(&x->c, W1, length);
	a64_mov_w_imm(&x->c, W2, number);
	emitGo(&x->c, stubExitLink);
}

// The instruction by the exact processor. pays: the block takes its cycles off as well, later on
static void step(struct Ctx* x, struct A64* e, const struct Inst* i, bool pays) {
	a64_mov_w_imm(e, W0, i->pc);
	a64_mov_w_imm(e, W1, x->next);
	a64_mov_w_imm(e, W2, info(x, i));
	a64_mov_w_imm(e, W3, (x->cost + (pays ? i->cost : 0)) | x->prev << 16 | (uint32_t) i->newFrame << 20 | (uint32_t) x->inSlot << 31);
	emitCall(e, stubStep);
}

// --- Instructions ---

static void addSub(struct Ctx* x, const struct Inst* i) {
	struct A64* const e = &x->e;
	bool const sub = i->kind != K_ADD, keep = i->kind != K_CMP, immediate = i->b == G_NONE;
	enum Late const what = i->kind == K_ADD ? LATE_ADD : i->kind == K_SUB ? LATE_SUB : LATE_CMP;
	unsigned const seen = observed(x, SR_FLAGS);
	x->late = LATE_NONE;
	int const a = readReg(e, i->a, W0), b = immediate ? -1 : readReg(e, i->b, W1), d = keep ? destReg(i->d, W2) : W2;
	bool const canLate = !keep || immediate || i->b != i->d;
	if (!(seen & 15) && (!seen || canLate)) {
		if (keep) {
			if (immediate) {
				emitAdd(e, d, a, sub ? 0u - i->imm : i->imm, W3);
			} else {
				(sub ? a64_sub_w : a64_add_w)(e, d, a, b);
			}
			wrote(e, i->d, d);
		}
		x->fresh = LATE_NONE;
		if (seen) {
			x->late = what;
			x->lateA = keep && i->a == i->d ? -1 : i->a;
			x->lateB = immediate ? -1 : i->b;
			x->lateImm = i->imm;
			x->lateR = keep ? i->d : -1;
		}
		return;
	}
	bool other = false;
	if (immediate) {
		other = emitSet(e, sub, keep ? d : 31, a, i->imm, W3);
	} else if (!sub) {
		a64_adds_w(e, d, a, b);
	} else if (keep) {
		a64_subs_w(e, d, a, b);
	} else {
		a64_cmp_w(e, a, b);
	}
	x->fresh = takeFlags(e, what, other);
	if (keep) {
		wrote(e, i->d, d);
	}
}

// A result just made, in a register that isn't w3, and in g unless that is G_NONE
static void result(struct Ctx* x, enum Late what, unsigned g, int h) {
	unsigned const seen = observed(x, lateMask[what]);
	x->fresh = LATE_NONE;
	if (!seen) {
		return;
	}
	if (!(seen & 15) && g != G_NONE) {
		x->late = what, x->lateR = (int) g, x->lateA = x->lateB = -1;
		return;
	}
	x->fresh = takeResult(&x->e, what, h);
}

static void move(struct Ctx* x, const struct Inst* i) {
	struct A64* const e = &x->e;
	unsigned const sets = setsOf(i);
	before(x, sets, i->d);
	if (i->b != G_NONE) {
		int r;
		if (inHost(i->d) && !inHost(i->b)) {
			r = readReg(e, i->b, host[i->d]);
		} else {
			r = readReg(e, i->b, W2);
			wrote(e, i->d, r);
		}
		result(x, LATE_NZ, i->d, r);
		return;
	}
	int const d = destReg(i->d, W2);
	a64_mov_w_imm(e, d, i->imm);
	wrote(e, i->d, d);
	unsigned const seen = observed(x, sets);
	if (seen) {
		uint32_t const flags = (i->imm ? 0 : 1u << F_Z) | (i->imm >> 31 ? 1u << F_N : 0);
		a64_mov_w_imm(e, W3, ~hostFlags(sets));
		a64_and_w(e, RFLAGS, RFLAGS, W3);
		if (flags) {
			a64_orr_w_imm(e, RFLAGS, RFLAGS, flags);
		}
		x->fresh = LATE_NONE;
	}
}

static void logic(struct Ctx* x, const struct Inst* i) {
	struct A64* const e = &x->e;
	bool const keep = i->kind != K_TEST;
	before(x, SR_Z, keep ? i->d : G_NONE);
	int const d = keep ? destReg(i->d, W2) : W2;
	if (i->kind == K_NOT) {
		a64_mvn_w(e, d, readReg(e, i->b, W0));
	} else {
		int const a = readReg(e, i->a, W0);
		if (i->b != G_NONE) {
			int s = readReg(e, i->b, W1);
			if (i->kind == K_ANDN) {
				a64_mvn_w(e, W3, s);
				s = W3;
			}
			(i->kind == K_OR ? a64_orr_w : i->kind == K_XOR ? a64_eor_w : a64_and_w)(e, d, a, s);
		} else {
			uint32_t const v = i->kind == K_ANDN ? ~i->imm : i->imm;
			if (emitFits(v)) {
				(i->kind == K_OR ? a64_orr_w_imm : i->kind == K_XOR ? a64_eor_w_imm : a64_and_w_imm)(e, d, a, v);
			} else {
				a64_mov_w_imm(e, W1, v);
				(i->kind == K_OR ? a64_orr_w : i->kind == K_XOR ? a64_eor_w : a64_and_w)(e, d, a, W1);
			}
		}
	}
	if (keep) {
		wrote(e, i->d, d);
	}
	result(x, LATE_Z, keep ? i->d : G_NONE, d);
}

static void shift(struct Ctx* x, const struct Inst* i) {
	struct A64* const e = &x->e;
	bool const left = i->kind == K_SHL, sign = i->kind == K_SAR, immediate = i->b == G_NONE;
	unsigned const sets = setsOf(i), seen = observed(x, sets);
	unsigned const own = (seen | seen >> 4) & (SR_C | SR_V);
	before(x, sets, i->d);
	x->fresh = LATE_NONE;
	int const d = destReg(i->d, W2);
	int v = readReg(e, i->a, W0);
	int const by = (int) i->imm;
	int const r = immediate ? -1 : readReg(e, i->b, W1);
	if (own & SR_C) {
		if (immediate) {
			if (by) {
				a64_lsr_w_imm(e, W3, v, left ? 32 - by : by - 1);
			} else {
				a64_mov_w_imm(e, W3, 0);
			}
		} else {
			// The last bit out, or none
			if (left) {
				a64_neg_w(e, W3, r);
			} else {
				a64_sub_w_imm(e, W3, r, 1);
			}
			a64_lsrv_w(e, W3, v, W3);
			emitTest(e, r, 31);
			a64_csel_w(e, W3, W3, WZR, A64_NE);
		}
		emitPut(e, RFLAGS, W3, F_C, 1);
	}
	if (own & SR_V && v != W0) {
		a64_mov_w(e, W0, v);
		v = W0;
	}
	int const amount = r >= 0 && r == d ? W1 : r;  // (it's needed again below)
	if (own & SR_V && amount != r) {
		a64_mov_w(e, W1, r);
	}
	if (!immediate) {
		(left ? a64_lslv_w : sign ? a64_asrv_w : a64_lsrv_w)(e, d, v, r);
	} else if (by) {
		(left ? a64_lsl_w_imm : sign ? a64_asr_w_imm : a64_lsr_w_imm)(e, d, v, by);
	} else {
		a64_mov_w(e, d, v);
	}
	wrote(e, i->d, d);
	if (own & SR_V) {
		// Too large if it doesn't come back
		if (!immediate) {
			a64_asrv_w(e, W3, d, amount);
		} else if (by) {
			a64_asr_w_imm(e, W3, d, by);
		} else {
			a64_mov_w(e, W3, d);
		}
		a64_cmp_w(e, W3, W0);
		a64_cset_w(e, W3, A64_NE);
		emitPut(e, RFLAGS, W3, F_V, 1);
	}
	result(x, LATE_NZ, i->d, d);
}

static void shiftPair(struct Ctx* x, const struct Inst* i) {
	struct A64* const e = &x->e;
	unsigned const low = second(i->d), sets = setsOf(i), seen = observed(x, sets);
	settleFlags(x);
	x->fresh = LATE_NONE;
	int const by = (int) i->imm;
	readReg(e, i->d, W0), readReg(e, low, W1);
	if (seen) {
		if (by) {
			a64_lsr_w_imm(e, W3, W1, by - 1);
		} else {
			a64_mov_w_imm(e, W3, 0);
		}
		emitPut(e, RFLAGS, W3, F_C, 1);
	}
	if (by) {
		a64_lsr_w_imm(e, W1, W1, by);
		a64_lsl_w_imm(e, W2, W0, 32 - by);
		a64_orr_w(e, W1, W1, W2);
		(i->kind == K_SAR2 ? a64_asr_w_imm : a64_lsr_w_imm)(e, W0, W0, by);
		wrote(e, i->d, W0), wrote(e, low, W1);
	}
	if (seen) {
		a64_lsr_w_imm(e, W3, W0, 31);
		emitPut(e, RFLAGS, W3, F_N, 1);
		a64_orr_w(e, W3, W0, W1);
		a64_cmp_w_imm(e, W3, 0);
		a64_cset_w(e, W3, A64_EQ);
		emitPut(e, RFLAGS, W3, F_Z, 1);
	}
}

static void multiply(struct Ctx* x, const struct Inst* i) {
	struct A64* const e = &x->e;
	unsigned const sets = setsOf(i), seen = observed(x, sets), low = second(i->d), extra = i->most - i->cost;
	if (i->kind == K_MUL) {
		before(x, sets, i->d);
	} else {
		settleFlags(x);
	}
	x->fresh = LATE_NONE;
	int const a = readReg(e, i->a, W0), b = readReg(e, i->b, W1);
	// Large numbers take longer
	if (i->kind == K_MULU) {
		a64_orr_w(e, W2, a, b);
	} else {
		a64_mov_w_imm(e, W3, 0x8000);
		a64_add_w(e, W2, a, W3);
		a64_add_w(e, W3, b, W3);
		a64_orr_w(e, W2, W2, W3);
	}
	a64_lsr_w_imm(e, W2, W2, 16);
	a64_cmp_w_imm(e, W2, 0);
	a64_cset_w(e, W2, A64_NE);
	if (extra > 1) {
		a64_lsl_w_imm(e, W2, W2, __builtin_ctz(extra));
	}
	a64_sub_w(e, RROOM, RROOM, W2);
	if (i->kind == K_MUL) {
		int const d = destReg(i->d, W2);
		a64_mul_w(e, d, a, b);
		wrote(e, i->d, d);
		result(x, LATE_NZ, i->d, d);
		return;
	}
	(i->kind == K_MULS ? a64_smull : a64_umull)(e, W0, a, b);
	a64_lsr_x_imm(e, W1, W0, 32);
	wrote(e, i->d, W1), wrote(e, low, W0);
	if (seen) {
		a64_lsr_w_imm(e, W3, W1, 31);
		emitPut(e, RFLAGS, W3, F_N, 1);
		a64_orr_w(e, W3, W0, W1);
		a64_cmp_w_imm(e, W3, 0);
		a64_cset_w(e, W3, A64_EQ);
		emitPut(e, RFLAGS, W3, F_Z, 1);
	}
}

// Whether any of the flags is set, or none: the host's condition
// The multiplications whose results are in G14 and G15, or only in this one. The flags stay
static void wide(struct Ctx* x, const struct Inst* i) {
	struct A64* const e = &x->e;
	settleFlags(x);
	x->fresh = LATE_NONE;
	int const a = readReg(e, i->a, W0), b = readReg(e, i->b, W1);
	bool const adds = i->imm == 0x10A || i->imm == 0x10E, subtracts = i->imm == 0x11A || i->imm == 0x11E;
	if (i->imm < 0x104 || i->imm == 0x10A || i->imm == 0x11A) {
		int const low = destReg(15, W2);
		a64_mul_w(e, adds || subtracts ? W3 : low, a, b);
		if (adds) {
			a64_add_w(e, low, readReg(e, 15, W2), W3);
		} else if (subtracts) {
			a64_sub_w(e, low, readReg(e, 15, W2), W3);
		}
		wrote(e, 15, low);
		return;
	}
	(i->imm == 0x104 ? a64_umull : a64_smull)(e, W3, a, b);
	if (adds || subtracts) {
		int const high = readReg(e, 14, W0), low = readReg(e, 15, W1);
		a64_mov_w(e, W2, low);
		a64_orr_x_lsl(e, W2, W2, high, 32);
		(adds ? a64_add_x : a64_sub_x)(e, W3, W2, W3);
	}
	a64_lsr_x_imm(e, W1, W3, 32);
	a64_mov_w(e, W0, W3);
	wrote(e, 14, W1), wrote(e, 15, W0);
}

static int condition(struct Ctx* x, unsigned flags, bool not) {
	enum Late const f = x->fresh;
	bool const taken = f == LATE_SUB || f == LATE_CMP, all = taken || f == LATE_ADD;
	int c = -1;
	switch (flags) {
	case SR_V: c = all ? A64_VS : -1; break;
	case SR_Z: c = f != LATE_NONE ? A64_EQ : -1; break;
	case SR_C: c = taken ? A64_LO : all ? A64_HS : -1; break;
	case SR_C | SR_Z: c = taken ? A64_LS : -1; break;
	case SR_N: c = f == LATE_CMP ? A64_LT : all || f == LATE_NZ ? A64_MI : -1; break;
	default: c = f == LATE_CMP || f == LATE_NZ ? A64_LE : -1; break;
	}
	if (c < 0) {
		emitTest(&x->e, RFLAGS, hostFlags(flags));
		x->fresh = LATE_NONE;
		c = A64_NE;
	}
	return not ? c ^ 1 : c;
}

// A load or a store that the board has to do, by a call. It comes back to behind the instruction, or leaves there
static void outside(struct Ctx* x, const struct Inst* i, int at, unsigned other) {
	struct A64* const e = &x->e;
	struct A64* const c = &x->c;
	bool const load = i->kind == K_LOAD, two = i->access == A_TWO;
	uint32_t const by = i->behind ? i->imm : i->moves;
	if (!load) {
		emitStoreW(c, readReg(c, i->d, W3), RMAP, HEAD(data[0]));
		if (two) {
			emitStoreW(c, readReg(c, other, W3), RMAP, HEAD(data[1]));
		}
	}
	if (at != W0) {
		a64_mov_w(c, W0, at);
	}
	a64_mov_x_imm(c, W1, (uint64_t) (two ? 8 : i->access == A_WORD ? 4 : i->access <= A_SBYTE ? 1 : 2) << 32 | x->next);
	// With a displacement the first cycle has passed when the board is asked
	uint32_t const early = i->len > 2 ? 1u << x->j->scale : 0;
	a64_mov_w_imm(c, W2, info(x, i) + ((i->cost - early) << 16) + early);
	emitCall(c, load ? stubLoad : stubStore);
	if ((i->behind || i->moves) && !(load && (i->a == i->d || (two && i->a == other)))) {
		emitAdd(c, destReg(i->a, W1), readReg(c, i->a, W1), by, W3);
		wrote(c, i->a, destReg(i->a, W1));
	}
	if (load) {
		int const d = destReg(i->d, W3);
		if (i->access == A_SBYTE) {
			a64_sxtb_w(c, d, W0);
		} else if (i->access == A_SHALF) {
			a64_sxth_w(c, d, W0);
		} else {
			a64_mov_w(c, d, W0);
		}
		wrote(c, i->d, d);
		if (two) {
			int const d2 = destReg(other, W3);
			a64_lsr_x_imm(c, W0, W0, 32);
			a64_mov_w(c, d2, W0);
			wrote(c, other, d2);
		}
	}
	emitLoadW(c, W1, RMAP, HEAD(leaves));
	emitTo(a64_cbz_w(c, W1), e->p);
	takeRoom(c, x->cost + i->cost);
	coldExit(x, c, x->next, i->len / 2);
}

static void access(struct Ctx* x, const struct Inst* i) {
	struct A64* const e = &x->e;
	struct A64* const c = &x->c;
	bool const load = i->kind == K_LOAD, two = i->access == A_TWO, word = two || i->access == A_WORD, moves = i->behind || i->moves;
	uint32_t const by = i->behind ? i->imm : i->moves;
	unsigned const other = i->d == G_ZERO ? G_ZERO : second(i->d);
	a64ins* slow[6];
	unsigned slows = 0;
	if (load) {
		before(x, 0, i->d);
		if (two) {
			before(x, 0, other);
		}
	}
	if (moves) {
		before(x, 0, i->a);
	}
	x->fresh = LATE_NONE;
	int at = W0, base = -1;
	if (i->a == G_NONE) {
		a64_mov_w_imm(e, W0, i->imm);
	} else {
		base = readReg(e, i->a, W0);
		slow[slows++] = a64_cbz_w(e, base);  // an error
		if (!moves && i->imm) {
			emitAdd(e, W0, base, i->imm, W3);
		} else {
			at = base;
		}
	}
	if (i->checked) {
		int const v = readReg(e, i->d, W1);
		if (i->access == A_BYTE) {
			a64_add_w_imm(e, W3, v, 0x80);
			a64_cmp_w_imm(e, W3, 0x180);
		} else {
			a64_mov_w_imm(e, W3, 0x8000);
			a64_add_w(e, W3, v, W3);
			a64_mov_w_imm(e, W1, 0x18000);
			a64_cmp_w(e, W3, W1);
		}
		slow[slows++] = a64_bcond(e, A64_HS);
	}
	a64_lsr_w_imm(e, W1, at, 16);
	a64_ldr_x_reg_lsl3(e, W2, load ? RREAD : RWRITE, W1);
	a64ins* const none = a64_cbz_x(e, W2);
	if (word) {
		a64_and_w_imm(e, W1, at, 0xFFFC);
	} else {
		a64_and_w_imm(e, W1, at, i->access <= A_SBYTE ? 0xFFFF : 0xFFFE);
		if (i->access <= A_SBYTE) {
			a64_eor_w_imm(e, W1, W1, 1);
		}
	}
	if (two) {
		a64_mov_w_imm(e, W3, 0xFFFC);
		a64_cmp_w(e, W1, W3);
		slow[slows++] = a64_bcond(e, A64_EQ);
	}
	uint8_t* const got = BYTES(e->p);        // x2 and x1 together are where
	if (load) {
		if (word) {
			int const d = destReg(i->d, W3);
			a64_ldr_w_reg(e, d, W2, W1);
			a64_ror_w_imm(e, d, d, 16);
			if (moves && i->a != i->d && !(two && i->a == other)) {
				// (first, as d may be the address's register otherwise)
				if (d == W3) {
					wrote(e, i->d, d);
				}
				emitAdd(e, destReg(i->a, W0), base, by, W3);
				wrote(e, i->a, destReg(i->a, W0));
			} else if (d == W3) {
				wrote(e, i->d, d);
			}
			if (two) {
				int const d2 = destReg(other, W3);
				a64_add_w_imm(e, W1, W1, 4);
				a64_ldr_w_reg(e, d2, W2, W1);
				a64_ror_w_imm(e, d2, d2, 16);
				wrote(e, other, d2);
			}
		} else {
			int const d = destReg(i->d, W3);
			(i->access <= A_SBYTE ? a64_ldrb_w_reg : a64_ldrh_w_reg)(e, d, W2, W1);
			if (i->access == A_SBYTE) {
				a64_sxtb_w(e, d, d);
			} else if (i->access == A_SHALF) {
				a64_sxth_w(e, d, d);
			}
			wrote(e, i->d, d);
			if (moves && i->a != i->d) {
				emitAdd(e, destReg(i->a, W0), base, by, W3);
				wrote(e, i->a, destReg(i->a, W0));
			}
		}
	} else {
		int const v = readReg(e, i->d, W3);
		if (word) {
			a64_ror_w_imm(e, W3, v, 16);
			a64_str_w_reg(e, W3, W2, W1);
			if (two) {
				a64_ror_w_imm(e, W3, readReg(e, other, W3), 16);
				a64_add_w_imm(e, W1, W1, 4);
				a64_str_w_reg(e, W3, W2, W1);
			}
		} else {
			(i->access <= A_SBYTE ? a64_strb_w_reg : a64_strh_w_reg)(e, v, W2, W1);
		}
		if (moves) {
			emitAdd(e, destReg(i->a, W0), base, by, W3);
			wrote(e, i->a, destReg(i->a, W0));
		}
		// Was there a program?
		a64_add_x(e, W0, W2, W1);
		a64_lsr_x_imm(e, W3, W0, E132_MAP_SHIFT);
		a64_uxth_w(e, W3, W3);
		a64_ldrb_w_reg(e, W3, RMAP, W3);
		if (two) {
			a64_sub_x_imm(e, W0, W0, 4);
			a64_lsr_x_imm(e, W2, W0, E132_MAP_SHIFT);
			a64_uxth_w(e, W2, W2);
			a64_ldrb_w_reg(e, W2, RMAP, W2);
			a64_orr_w(e, W3, W3, W2);
		}
		emitTo(a64_cbnz_w(e, W3), c->p);
		a64_mov_w_imm(c, W1, two ? 8 : word ? 4 : 2);
		if (i->access <= A_SBYTE) {
			a64_lsr_x_imm(c, W0, W0, 1);
			a64_lsl_x_imm(c, W0, W0, 1);
		}
		emitCall(c, stubWritten);
		emitTo(a64_cbz_w(c, W0), e->p);
		takeRoom(c, x->cost + i->cost);
		coldExit(x, c, x->next, i->len / 2);
	}
	// Memory inside, and what only the exact processor does
	emitTo(none, c->p);
	if (word) {
		a64_lsr_w_imm(c, W1, at, 29);
		a64_cmp_w_imm(c, W1, 6);
		a64ins* const out = a64_bcond(c, A64_NE);
		a64_and_w_imm(c, W1, at, x->j->inner & ~3u);
		if (two) {
			a64_mov_w_imm(c, W3, x->j->inner & ~3u);
			a64_cmp_w(c, W1, W3);
			slow[slows++] = a64_bcond(c, A64_EQ);
		}
		a64_mov_x(c, W2, RCPU);
		a64_add_w_imm(c, W1, W1, INNER);
		emitGo(c, got);
		emitTo(out, c->p);
	}
	outside(x, i, at, other);
	for (unsigned n = 0; n < slows; n++) {
		emitTo(slow[n], c->p);
	}
	lateFlags(x, c);
	step(x, c, i, true);
	emitTo(a64_cbz_x(c, W0), e->p);
	emitGo(c, stubLeft);
}

static void frame(struct Ctx* x, const struct Inst* i) {
	struct A64* const e = &x->e;
	struct A64* const c = &x->c;
	x->fresh = LATE_NONE;
	// Do the local registers' oldest have to go to memory?
	uint32_t const more = (64 - 10 - (i->newFrame + (i->imm ? i->imm : 16))) & 127;
	a64_lsr_w_imm(e, W0, host[G_SP], 2);
	a64_add_w_imm(e, W0, W0, more);
	emitTest(e, W0, 0x40);
	emitTo(a64_bcond(e, A64_NE), c->p);
	a64_ldr_w(e, W1, RCPU, STATUS);
	a64_and_w_imm(e, W1, W1, 0x001FFFFF);
	a64_mov_w_imm(e, W2, (uint32_t) i->newFrame << 25 | i->imm << 21);
	a64_orr_w(e, W1, W1, W2);
	a64_str_w(e, W1, RCPU, STATUS);
	lateFlags(x, c);
	step(x, c, i, true);
	emitTo(a64_cbz_x(c, W0), e->p);
	emitGo(c, stubLeft);
}

static void call(struct Ctx* x, const struct Inst* i) {
	struct A64* const e = &x->e;
	struct A64* const c = &x->c;
	uint32_t const length = i->len / 2;
	unsigned const to = G_LOCAL + ((i->frame + i->d) & 63);
	settleFlags(x);
	x->fresh = LATE_NONE;
	if (i->a != G_NONE) {
		emitAdd(e, W0, readReg(e, i->a, W0), i->imm, W3);
	}
	// The status register as a whole
	a64_ldr_w(e, W1, RCPU, STATUS);
#ifdef __x86_64__
	a64_lsr_w_imm(e, W2, RFLAGS, F_C);
	a64_lsr_w_imm(e, W3, RFLAGS, F_Z);
	emitPut(e, W2, W3, 1, 2);
#else
	a64_lsr_w_imm(e, W2, RFLAGS, F_C);
#endif
	a64_lsr_w_imm(e, W3, RFLAGS, F_V);
	emitPut(e, W2, W3, 3, 1);
	emitPut(e, W1, W2, 0, 4);
	a64_mov_w_imm(e, W3, length);
	emitPut(e, W1, W3, LENGTH_AT, 2);
	a64_str_w(e, W1, RCPU, placeOf(second(to)));
	a64_ubfm_w(e, W2, W1, 18, 18);
	a64_mov_w_imm(e, W3, x->next);
	a64_orr_w(e, W2, W2, W3);
	a64_str_w(e, W2, RCPU, placeOf(to));
	a64_and_w_imm(e, W1, W1, 0x001FFFFF);
	a64_mov_w_imm(e, W3, (uint32_t) i->newFrame << 25 | 6u << 21);
	a64_orr_w(e, W1, W1, W3);
	a64_str_w(e, W1, RCPU, STATUS);
	takeRoom(e, x->cost + i->cost);
	a64_cmp_w_imm(e, RROOM, 0);
	emitTo(a64_bcond(e, A64_LE), c->p);
	if (i->a == G_NONE) {
		a64_mov_w_imm(c, W0, i->imm);
	}
	a64_mov_w_imm(c, W1, length | AFTER_BLOCKED);
	emitGo(c, stubExit);
	if (i->a == G_NONE) {
		goLink(x, e, i->imm, i->newFrame, length);
	} else {
		a64_mov_w_imm(e, RAFTER, length);
		a64_mov_w_imm(e, W1, modeOf(x->j, i->newFrame));
		emitGo(e, stubDispatch);
	}
}

static void goBack(struct Ctx* x, const struct Inst* i) {
	struct A64* const e = &x->e;
	struct A64* const c = &x->c;
	int const s = readReg(e, i->a, W0);
	a64_mov_w(e, W1, readReg(e, i->d, W1));
	emitPut(e, W1, s, 18, 1);                // S
	a64_ldr_w(e, W2, RCPU, STATUS);
	// Not if it changes who runs, or how, nor if registers have to come from memory
	a64_eor_w(e, W2, W2, W1);
	a64_mov_w_imm(e, W3, SR_L | SR_S | SR_P | SR_ODD);
	a64_and_w(e, W2, W2, W3);
	a64_cmp_w_imm(e, W2, 0);
	a64ins* const odd = a64_bcond(e, A64_NE);
	a64_lsr_w_imm(e, W2, W1, 25);
	a64_lsr_w_imm(e, W3, host[G_SP], 2);
	a64_sub_w(e, W3, W2, W3);
	emitTest(e, W3, 0x40);
	emitTo(a64_bcond(e, A64_NE), c->p);
	emitTo(odd, c->p);
	takeRoom(c, x->cost);
	coldExit(x, c, i->pc, x->prev);
	a64_str_w(e, W1, RCPU, STATUS);
#ifdef __x86_64__
	a64_and_w_imm(e, RFLAGS, W1, 1);
	a64_lsr_w_imm(e, W3, W1, 1);
	emitPut(e, RFLAGS, W3, F_Z, 2);
#else
	a64_lsl_w_imm(e, RFLAGS, W1, F_C);
#endif
	a64_lsr_w_imm(e, W3, W1, 3);
	emitPut(e, RFLAGS, W3, F_V, 1);
	takeRoom(e, x->cost + i->cost);
	a64_and_w_imm(e, W0, s, ~1u);
	if (x->j->scale) {
		a64_orr_w_imm(e, W1, W2, (uint32_t) x->j->scale << 7);
	} else {
		a64_mov_w(e, W1, W2);
	}
	a64_mov_w_imm(e, RAFTER, 0);
	emitGo(e, stubDispatch);
}

static void simple(struct Ctx* x, const struct Inst* i) {
	struct A64* const e = &x->e;
	switch (i->kind) {
	case K_ADD: case K_SUB: case K_CMP: addSub(x, i); break;
	case K_MOV: move(x, i); break;
	case K_SHR: case K_SAR: case K_SHL: shift(x, i); break;
	case K_SHR2: case K_SAR2: shiftPair(x, i); break;
	case K_MUL: case K_MULU: case K_MULS: multiply(x, i); break;
	case K_WIDE: wide(x, i); break;
	case K_LOAD: case K_STORE: access(x, i); break;
	case K_ZEROS: {
		before(x, 0, i->d);
		x->fresh = LATE_NONE;
		int const d = destReg(i->d, W2);
		a64_clz_w(e, d, readReg(e, i->a, W0));
		wrote(e, i->d, d);
		break;
	}
	case K_SET: {
		settleFlags(x);
		int const d = destReg(i->d, W2);
		a64_cset_w(e, d, condition(x, i->flags, i->not));
		if (i->imm != 1) {
			a64_neg_w(e, d, d);
			x->fresh = LATE_NONE;
		}
		wrote(e, i->d, d);
		break;
	}
	default: logic(x, i); break;
	}
	x->cost += i->cost;
}

static void again(struct Ctx* x, const struct Inst* i) {
	if (x->b->idle && x->b->backAt == i->pc + i->len && i->imm <= i->pc) {
		struct A64* const e = &x->e;
		a64_mov_w_imm(e, W0, i->pc + i->len);
		a64_mov_w_imm(e, W1, x->prev);
		a64_mov_w_imm(e, W2, x->cost);
		emitCall(e, stubAgain);
		x->fresh = LATE_NONE;
	}
}

// A delayed branch that is taken, and what is behind it: to the block's end
static void delayed(struct Ctx* x, const struct Inst* i) {
	struct A64* const e = &x->e;
	struct A64* const c = &x->c;
	const struct Inst* const s = &x->slots[i->slot];
	again(x, i);
	x->cost += i->cost;
	if (x->b->careful || x->b->idle) {         // (rounds may just have been left out)
		a64_cmp_w_imm(e, RROOM, x->cost);
		emitTo(a64_bcond(e, A64_LE), c->p);
		takeRoom(c, x->cost);
		a64_mov_w_imm(c, W2, i->imm);
		emitStoreW(c, W2, RMAP, HEAD(delayed));
		coldExit(x, c, s->pc, i->len / 2 | AFTER_SLOT | AFTER_BLOCKED);
		x->fresh = LATE_NONE;
	}
	x->inSlot = true;
	x->next = i->imm, x->prev = i->len / 2;
	simple(x, s);
	settleFlags(x);
	takeRoom(e, x->cost);
	goLink(x, e, i->imm, i->frame, s->len / 2);
	x->inSlot = false;
}

bool e132BackendCompile(struct Jit* j, struct Block* b, const struct Inst* in, unsigned count, const struct Inst* slots, unsigned most) {
	codeMemWrite();
	struct Ctx x = { .j = j, .b = b, .in = in, .slots = slots, .count = count,
		.e = { .p = CODE(j->hot), .end = CODE(j->hotEnd) }, .c = { .p = CODE(j->cold), .end = CODE(j->coldEnd) } };
	struct A64* const e = &x.e;
	struct Later {                           // delayed branches from the middle of the block
		a64ins* site;
		uint32_t cost, prev;
		unsigned at;
	} later[MAX_INSTS];
	unsigned laters = 0;
	uint32_t const step1 = 1u << j->scale;
	b->entry = j->hot;
	if (!b->careful) {
		a64_cmp_w_imm(e, RROOM, most);
		emitTo(a64_bcond(e, A64_LE), x.c.p);
		b->late = BYTES(a64_link_site(&x.c));
		coldExit(&x, &x.c, b->pc, AFTER_UNKNOWN);
	}
	bool stores = false;
	for (unsigned n = 0; n < count; n++) {
		stores |= in[n].kind == K_STORE || (in[n].kind == K_DELAYED && slots[in[n].slot].kind == K_STORE);
	}
	if (stores) {
		a64_mov_w_imm(e, W0, 1);
		emitStoreB(e, W0, RMAP, HEAD(wrote));
	}
	bool ended = false;
	for (unsigned n = 0; n < count; n++) {
		const struct Inst* const i = &in[n];
		bool const last = n + 1 == count;
		x.at = n;
		x.next = i->pc + i->len;
		x.prev = n ? in[n - 1].len / 2u : AFTER_UNKNOWN;
		if (b->careful) {
			a64_cmp_w_imm(e, RROOM, x.cost);
			emitTo(a64_bcond(e, A64_LE), x.c.p);
			takeRoom(&x.c, x.cost);
			coldExit(&x, &x.c, i->pc, x.prev);
			x.fresh = LATE_NONE;
		}
		switch (i->kind) {
		case K_STEP:
			settleFlags(&x);
			step(&x, e, i, false);
			emitTo(a64_cbnz_x(e, W0), x.c.p);
			emitGo(&x.c, stubLeft);
			x.fresh = LATE_NONE;
			break;
		case K_FRAME: frame(&x, i); x.cost += i->cost; break;
		case K_CALL: call(&x, i); ended = true; break;
		case K_RETURN: goBack(&x, i); ended = true; break;
		case K_BRANCH: case K_DELAYED: {
			bool const slow = i->kind == K_DELAYED;
			settleFlags(&x);
			a64ins* past = NULL;
			if (i->flags != ALWAYS) {
				int const cond = condition(&x, i->flags, i->not);
				if (!last) {
					a64ins* const site = a64_bcond(e, cond);
					if (slow) {
						later[laters++] = (struct Later) { site, x.cost, x.prev, n };
					} else {
						emitTo(site, x.c.p);
						takeRoom(&x.c, x.cost + i->cost);
						goLink(&x, &x.c, i->imm, i->frame, i->len / 2);
					}
					x.cost += step1;
					break;
				}
				past = a64_bcond(e, cond ^ 1);
			}
			uint32_t const cost = x.cost;
			if (slow) {
				delayed(&x, i);
			} else {
				again(&x, i);
				takeRoom(e, cost + i->cost);
				goLink(&x, e, i->imm, i->frame, i->len / 2);
			}
			if (past) {
				emitTo(past, e->p);
				takeRoom(e, cost + step1);
				goLink(&x, e, i->pc + i->len, i->frame, i->len / 2);
			}
			ended = true;
			break;
		}
		default: simple(&x, i); break;
		}
	}
	if (!ended) {
		const struct Inst* const last = &in[count - 1];
		settleFlags(&x);
		takeRoom(e, x.cost);
		goLink(&x, e, last->pc + last->len, last->newFrame, last->len / 2);
	}
	for (unsigned n = 0; n < laters; n++) {
		emitTo(later[n].site, e->p);
		x.at = later[n].at, x.cost = later[n].cost, x.prev = later[n].prev;
		x.late = x.fresh = LATE_NONE;
		delayed(&x, &in[x.at]);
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
		e132BackendLink(b->out[n].site, b->out[n].stub);
	}
	codeMemRun();
	return true;
}

#endif
