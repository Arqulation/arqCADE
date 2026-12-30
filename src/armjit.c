/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "armjit-internal.h"

#if ARM_JIT

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static struct Jit jit;                       // (one for the processor that runs: no board has two)

void arcArm9_decodeArm(struct Inst* in, uint32_t address, uint32_t opcode);
void arcArm9_decodeThumb(struct Inst* in, uint32_t address, uint16_t opcode);

// --- Decoding ---

// Where the program is, and how many bytes there are from there on. outside: nothing is written there
static const uint8_t* sourceOf(const struct Jit* j, uint32_t key, uint32_t* room, bool* outside) {
	uint32_t const pc = key & ~1u, at = pc & 0xFFFFFF;
	const struct ArcArmArea* const a = &j->bus->area[pc >> 24];
	*room = 0, *outside = false;
	if (at >= a->size || (!(key & 1) && pc & 2)) {
		return NULL;
	}
	*room = a->size - at, *outside = at >= a->writes;
	return a->read + at;
}

static bool isTest(const struct Inst* in) {
	return in->op >= ALU_TST && in->op <= ALU_CMN;
}

static bool isLogical(const struct Inst* in) {
	return in->op == ALU_AND || in->op == ALU_EOR || in->op == ALU_TST || in->op == ALU_TEQ || in->op >= ALU_ORR;
}

static bool turnsCarry(const struct Operand* o) {   // through the carry, by one
	return !o->isImm && !o->byReg && o->type == SHIFT_ROR && !o->amount;
}

// What the backend has code for. The rest is rare, or changes how the processor runs
static bool isNative(const struct Inst* in) {
	const struct Operand* const o = &in->op2;
	switch (in->kind) {
	case I_ALU:
		if (turnsCarry(o) || (in->rd == 15 && (in->setFlags || isTest(in))) || (!o->isImm && o->byReg && (in->rn == 15 || o->rm == 15 || o->rs == 15))) {
			return false;
		}
		if (in->setFlags && !isLogical(in) && (in->op == ALU_ADC || in->op == ALU_SBC || in->op == ALU_RSC)) {
			return false;
		}
		return !(in->setFlags && isLogical(in) && !o->isImm && o->byReg);
	case I_MEM:
		return in->size != 8 && !turnsCarry(o) && !(in->rd == 15 && (!in->load || in->size != 4)) && !(in->writeback && in->rn == 15);
	case I_BLOCK:
		return in->list && !in->userBank && in->rn != 15 && !(in->writeback && in->list >> in->rn & 1) && (in->load || !(in->list >> 15));
	case I_MUL:
		return in->rd != 15 && !(in->accumulate && in->rn == 15) && in->rs != 15 && (in->thumb || in->rm != 15);
	case I_MULL:
		return in->rd != 15 && in->rdHi != 15 && in->rs != 15 && in->rm != 15;
	case I_CLZ:
		return in->rd != 15 && in->rm != 15;
	case I_B: case I_BL1: case I_BL2: case I_BX: case I_BLX: case I_BLX2: case I_NOP:
		return true;
	default:
		return false;
	}
}

static bool ends(const struct Inst* in) {    // no going on behind it, if its condition is met
	switch (in->kind) {
	case I_ALU: return in->rd == 15 && !isTest(in);
	case I_MEM: return in->load && in->rd == 15;
	case I_BLOCK: return in->load && in->list >> 15;
	case I_B: case I_BL2: case I_BX: case I_BLX: case I_BLX2: case I_SWI: case I_BKPT: case I_UNDEFINED: case I_STUB: return true;
	case I_MSR: return !in->spsr && in->fieldMask & 0xFF;
	default: return false;
	}
}

enum { SETS_NZ = 1, SETS_C = 2, SETS_V = 4, SETS_ALL = 7 };

static unsigned setsFlags(const struct Op* o) {
	const struct Inst* const in = &o->in;
	if (!o->native || !in->setFlags) {
		return 0;
	}
	if (in->kind == I_MUL || in->kind == I_MULL) {
		return SETS_NZ;
	}
	if (in->kind != I_ALU) {
		return 0;
	}
	bool const keeps = in->op2.isImm ? !in->op2.immRotated : in->op2.type == SHIFT_LSL && !in->op2.amount && !in->op2.byReg;
	return !isLogical(in) ? SETS_ALL : keeps ? SETS_NZ : SETS_NZ | SETS_C;
}

// Whether somebody may look at the flags, or leave with them, before others are set
static bool looksAtFlags(const struct Op* o) {
	const struct Inst* const in = &o->in;
	if (!o->native || in->cond != COND_AL || in->kind == I_MEM || in->kind == I_BLOCK || ends(in)) {
		return true;
	}
	return in->kind == I_ALU && (in->op == ALU_ADC || in->op == ALU_SBC || in->op == ALU_RSC);
}

static void liveFlags(struct Op* o, unsigned count, bool careful) {
	unsigned live = SETS_ALL;
	for (unsigned n = count; n--;) {
		unsigned const sets = setsFlags(&o[n]);
		o[n].flags = careful || sets & live;
		if (o[n].in.cond == COND_AL) {
			live &= ~sets;
		}
		live = looksAtFlags(&o[n]) ? SETS_ALL : live;
	}
}

static void decode(uint32_t pc, bool thumb, struct Op* o) {
	uint32_t const opcode = armOpcode(pc, thumb);
	if (thumb) {
		arcArm9_decodeThumb(&o->in, pc, (uint16_t) opcode);
	} else {
		arcArm9_decodeArm(&o->in, pc, opcode);
	}
	o->native = isNative(&o->in);
	o->takes = (uint8_t) armTakes(&o->in);
	bool const multiplies = !thumb && (o->in.kind == I_MUL || o->in.kind == I_MULL);
	o->most = multiplies ? MULTIPLY_MOST : o->takes;
	o->flags = true;
}

// --- Blocks ---

static struct Block** hashOf(struct Jit* j, uint32_t key) {
	return &j->hash[lookupAt(key) & (HASH - 1)];
}

struct Link* armJitLink(struct Jit* j, struct Block* from, uint32_t key, uint32_t* number) {
	uint32_t n = j->linkSpare;
	if (n) {
		j->linkSpare = (uint32_t) (uintptr_t) j->links[n - 1];
	} else if (j->linkCount == j->linkCap) {
		uint32_t const cap = j->linkCap ? j->linkCap * 2 : 4096;
		struct Link** const more = realloc(j->links, cap * sizeof(*more));
		if (!more) {
			return NULL;
		}
		j->links = more, j->linkCap = cap;
	}
	struct Link* const l = &from->out[from->outs++];
	n = n ? n : ++j->linkCount;
	*l = (struct Link) { .key = key, .from = from, .number = n };
	j->links[n - 1] = l;
	*number = n;
	return l;
}

// A block's links' numbers are for others again: until then each spare one's place has the next's number
static void spareLinks(struct Jit* j, struct Block* b) {
	while (b->outs) {
		uint32_t const n = b->out[--b->outs].number;
		j->links[n - 1] = (struct Link*) (uintptr_t) j->linkSpare;
		j->linkSpare = n;
	}
}

static void freeBlock(struct Block* b) {
	free(b->out), free(b->bytes), free(b->ops), free(b);
}

static void setLookup(struct Jit* j, uint32_t key, void* code) {
	struct Lookup* const l = &j->lookup[lookupAt(key)];
	if (code) {
		*l = (struct Lookup) { .key = key, .code = code };
	} else if (l->key == key) {
		*l = (struct Lookup) { .key = 2, .code = j->none };  // no block has this
	}
}

static unsigned pageOf(uint32_t at) {
	return at >> 10 & (PAGES - 1);
}

#define EACH_PAGE(b, n) (unsigned n = pageOf((b)->key & ~1u), end_ = (pageOf(((b)->key & ~1u) + (b)->span - 1) + 1) & (PAGES - 1); n != end_; n = (n + 1) & (PAGES - 1))
#define EACH_BYTE(b, n) (unsigned n = armCodeAt((b)->key & ~1u), end_ = (armCodeAt(((b)->key & ~1u) + (b)->span - 1) + 1) & (ARM_MAP - 1); n != end_; n = (n + 1) & (ARM_MAP - 1))

static void markPages(struct Jit* j, const struct Block* b) {
	for EACH_BYTE(b, n) {
		j->map[n] = 1;
	}
}

static bool addPages(struct Jit* j, struct Block* b) {
	if (b->outside) {
		return true;
	}
	for EACH_PAGE(b, n) {
		struct PageNode* const node = malloc(sizeof(*node));
		if (!node) {
			return false;
		}
		*node = (struct PageNode) { b, j->pages[n] };
		j->pages[n] = node;
	}
	markPages(j, b);
	return true;
}

static void dropPages(struct Jit* j, const struct Block* b) {
	for EACH_PAGE(b, n) {
		for (struct PageNode** at = &j->pages[n]; *at; at = &(*at)->next) {
			if ((*at)->block == b) {
				struct PageNode* const gone = *at;
				*at = gone->next;
				free(gone);
				break;
			}
		}
	}
	for EACH_BYTE(b, n) {
		j->map[n] = 0;
	}
	for EACH_PAGE(b, n) {
		for (const struct PageNode* node = j->pages[n]; node; node = node->next) {
			markPages(j, node->block);
		}
	}
}

static void removeBlock(struct Jit* j, struct Block* b) {
	if (!b->valid) {
		return;
	}
	b->valid = false;
	j->live[b->stretch] -= b->length;
	j->kills++;
	if (!b->careful) {
		setLookup(j, b->key, NULL);
	}
	for (struct Link* l = b->incoming; l; l = l->next) {
		l->to = NULL;
		armBackendLink(l->site, l->stub);
	}
	b->incoming = NULL;
	for (unsigned n = 0; n < b->outs; n++) {
		struct Link* const l = &b->out[n];
		if (l->to) {
			struct Link** at = &l->to->incoming;
			while (*at && *at != l) {
				at = &(*at)->next;
			}
			if (*at) {
				*at = l->next;
			}
			l->to = NULL;
			armBackendLink(l->site, l->stub);
		}
	}
	if (!b->careful && !b->outside) {
		dropPages(j, b);
	}
	if (b->twin) {
		removeBlock(j, b->twin);
	}
}

// Lays a stretch out from its start: nothing in it may be in use
static void fill(struct Jit* j, unsigned n) {
	uint8_t* const base = j->start + (size_t) n * j->stretchSize;
	j->stretch = n;
	j->hot = base, j->hotEnd = base + j->stretchSize / 8 * 3;
	j->cold = j->hotEnd, j->coldEnd = base + j->stretchSize;
}

static void takeOff(struct Block** list, const struct Block* b, bool hash) {
	while (*list && *list != b) {
		list = hash ? &(*list)->hashNext : &(*list)->stretchNext;
	}
	if (*list) {
		*list = hash ? b->hashNext : b->stretchNext;
	}
}

// All blocks with code in a stretch go, each with its careful copy or the block it is a copy of, so nothing leads there
static void evict(struct Jit* j, unsigned n) {
	while (j->in[n]) {
		struct Block* const b = j->in[n];
		struct Block* const pair[2] = { b, b->twin };
		removeBlock(j, b);
		for (unsigned i = 0; i < 2; i++) {
			struct Block* const gone = pair[i];
			if (gone) {
				takeOff(&j->in[gone->stretch], gone, false);
				if (!gone->careful) {
					takeOff(hashOf(j, gone->key), gone, true);
				}
				spareLinks(j, gone);
				freeBlock(gone);
			}
		}
	}
	j->reclaims++;
}

// Goes on in the next stretch, or, with all of them begun, in the one with the least code still in use. Not in the one just filled, nor where the
// block is that gets a careful copy.
static bool nextStretch(struct Jit* j) {
	if (j->used < j->stretches) {
		fill(j, j->used++);
		return true;
	}
	int least = -1;
	for (unsigned n = 0; n < j->stretches; n++) {
		if (n != j->stretch && !(j->pinned && n == j->pinned->stretch) && (least < 0 || j->live[n] < j->live[least])) {
			least = (int) n;
		}
	}
	if (least < 0) {
		return false;
	}
	evict(j, (unsigned) least);
	fill(j, (unsigned) least);
	return true;
}

static void flush(struct Jit* j) {
	for (unsigned n = 0; n < STRETCHES; n++) {
		for (struct Block* b = j->in[n], *next; b; b = next) {
			next = b->stretchNext;
			freeBlock(b);
		}
		j->in[n] = NULL, j->live[n] = 0;
	}
	memset(j->hash, 0, sizeof(j->hash));
	for (unsigned p = 0; p < PAGES; p++) {
		for (struct PageNode* n = j->pages[p], *next; n; n = next) {
			next = n->next;
			free(n);
		}
		j->pages[p] = NULL;
	}
	memset(j->map, 0, sizeof(j->map));
	for (unsigned n = 0; n < 1u << LOOKUP_BITS; n++) {
		j->lookup[n] = (struct Lookup) { .key = 2, .code = j->none };
	}
	j->linkCount = j->linkSpare = 0;
	j->used = 1;
	j->killed = true;
	fill(j, 0);
	j->flushes++;
}

static bool among(const uint32_t* list, uint32_t key) {
	return list[key >> 1 & 63] == key;
}

static struct Block* compile(struct Jit* j, uint32_t key, bool careful) {
	uint32_t room;
	bool outside;
	const uint8_t* const source = sourceOf(j, key, &room, &outside);
	bool const thumb = key & 1;
	uint32_t const pc = key & ~1u, width = thumb ? 2 : 4;
	if (!source || among(j->idle, key)) {
		return NULL;
	}
	// The same code as before, come back
	for (struct Block* b = *hashOf(j, key); b && !careful; b = b->hashNext) {
		if (b->key == key && !b->valid && b->source == source && !memcmp(b->bytes, b->source, b->size)) {
			b->valid = true;
			j->live[b->stretch] += b->length;
			if (b->twin) {
				b->twin->valid = true;
				j->live[b->twin->stretch] += b->twin->length;
			}
			b->fires = 0;
			if (!addPages(j, b)) {
				return NULL;
			}
			setLookup(j, key, b->entry);
			j->revived++;
			return b;
		}
	}
	struct Block* const b = calloc(1, sizeof(*b));
	if (!b) {
		return NULL;
	}
	b->ops = calloc(MAX_INSTS, sizeof(*b->ops));
	b->out = calloc(2 * MAX_INSTS + 2, sizeof(*b->out));
	if (!b->ops || !b->out) {
		freeBlock(b);
		return NULL;
	}
	unsigned count = 0;
	b->backTo = 1;
	while (count < MAX_INSTS && room >= (count + 3) * width) {
		struct Op* const o = &b->ops[count];
		decode(pc + count * width, thumb, o);
		count++;
		if (o->in.kind == I_B && o->in.target <= o->in.address && o->in.address - o->in.target <= IDLE_FAR && b->backTo == 1) {
			b->backTo = o->in.target, b->backAt = o->in.address;
		}
		if ((ends(&o->in) && o->in.cond == COND_AL) || b->backTo == pc) {  // (a loop's own block is no longer than it has to be)
			break;
		}
	}
	if (!count || (!careful && count == 1 && !b->ops[0].native)) {
		freeBlock(b);
		return NULL;
	}
	liveFlags(b->ops, count, careful);
	b->key = key, b->size = count * width, b->span = (count + 2) * width, b->source = source, b->outside = outside, b->careful = careful;
	b->bytes = malloc(b->size);
	if (!b->bytes) {
		freeBlock(b);
		return NULL;
	}
	memcpy(b->bytes, b->source, b->size);
	for (unsigned tries = 0; ; tries++) {
		const uint8_t* const hot = j->hot;
		const uint8_t* const cold = j->cold;
		if (j->hotEnd - hot >= HOT_ROOM && j->coldEnd - cold >= COLD_ROOM && armBackendCompile(j, b, count)) {
			b->length = (uint32_t) ((j->hot - hot) + (j->cold - cold));
			break;
		}
		spareLinks(j, b);
		uint64_t const reclaims = j->reclaims;
		bool const more = !tries && nextStretch(j);
		j->killed |= reclaims != j->reclaims;  // a link that the caller has may be gone
		if (!more) {
			freeBlock(b);
			return NULL;
		}
	}
	b->valid = true;
	b->stretch = (uint8_t) j->stretch;
	j->live[b->stretch] += b->length;
	b->stretchNext = j->in[b->stretch], j->in[b->stretch] = b;
	j->compiled++;
	if (careful) {
		j->carefuls++;
		return b;
	}
	b->hashNext = *hashOf(j, key), *hashOf(j, key) = b;
	if (!addPages(j, b)) {
		removeBlock(j, b);
		return NULL;
	}
	setLookup(j, key, b->entry);
	return b;
}

static struct Block* find(struct Jit* j, uint32_t key) {
	for (struct Block* b = *hashOf(j, key); b; b = b->hashNext) {
		if (b->key == key && b->valid) {
			return b;
		}
	}
	return NULL;
}

// --- Changes to the program ---

void armJitWritten(uint32_t at, unsigned size) {
	struct Jit* const j = &jit;
	j->writes++;
	for (unsigned n = pageOf(at), end = (pageOf(at + size - 1) + 1) & (PAGES - 1); n != end; n = (n + 1) & (PAGES - 1)) {
		for (struct PageNode* node = j->pages[n]; node; ) {
			struct Block* const b = node->block;
			uint32_t const from = b->key & ~1u;
			if (at < from + b->span && at + size > from) {
				j->killed = true;            // (what lies behind a block isn't its own, but the processor has fetched it)
				if (memcmp(b->bytes, b->source, b->size)) {
					removeBlock(j, b);
					node = j->pages[n];      // (its copy, or another list's node, may have gone as well)
					continue;
				}
			}
			node = node->next;
		}
	}
}

// Blocks whose program isn't what it was, or is elsewhere, go
static void verify(struct Jit* j) {
	for (unsigned n = 0; n < j->used; n++) {
		for (struct Block* b = j->in[n]; b; b = b->stretchNext) {
			uint32_t room;
			bool outside;
			if (b->valid && !b->careful && (sourceOf(j, b->key, &room, &outside) != b->source || room < b->span || outside != b->outside || memcmp(b->bytes, b->source, b->size))) {
				removeBlock(j, b);
			}
		}
	}
	j->remapped = false;
}

void armJitLoaded(void) {
	jit.remapped = true;
}

void armJitForget(void) {
	if (jit.ready) {
		flush(&jit);
	}
	jit.p = NULL;
}

// --- From compiled code ---

// How far compiled code may go at once, so that the clocks are a number of 32 bits
static int64_t limitOf(int64_t clock) {
	int64_t const stop = armLimit(), far = clock + 0x20000000;
	return stop < far ? stop : far;
}

// began: when the instruction did; takes: with it
static void behind(struct Jit* j, int64_t began, int64_t takes, uint32_t info) {
	int64_t const after = began + takes, limit = limitOf(after);
	uint32_t const rest = info >> 16;
	j->h.leaves = j->killed || j->remapped || armDue() || (rest != NO_CHECK && limit <= after + (int64_t) rest);
	j->h.limit = limit > began ? limit : began;  // (the board may have ended the run, by a limit long ago; the clock is worked out from this one)
	j->h.room = (int32_t) (j->h.limit - began + (info & 0xFFFF));
}

static inline int64_t clockAt(const struct Jit* j, uint32_t info) {
	return j->h.limit - j->h.room + (info & 0xFFFF);
}

static void fetched(struct Jit* j, const struct Inst* in) {  // what the processor has of the two instructions behind this one
	uint32_t const width = in->thumb ? 2 : 4;
	j->h.prefetch[0] = armOpcode(in->address + width, in->thumb), j->h.prefetch[1] = armOpcode(in->address + 2 * width, in->thumb);
}

uint32_t armHelpLoad(uint32_t address, const struct Op* o, uint32_t info) {
	struct Jit* const j = &jit;
	int64_t const began = clockAt(j, info);
	j->helped[0]++;
	fetched(j, &o->in);                      // (a board's answer may put other memory there)
	uint32_t const value = armLoad(address, o->in.size, o->in.address, began + 2);
	behind(j, began, o->takes, info);
	j->h.old = j->h.leaves && o->in.rd != 15;
	return value;
}

void armHelpStore(uint32_t address, const struct Op* o, uint32_t info) {
	struct Jit* const j = &jit;
	int64_t const began = clockAt(j, info);
	j->helped[1]++;
	fetched(j, &o->in);
	armStore(address, j->h.data, o->in.size, o->in.address, began + 2);
	behind(j, began, o->takes, info);
	j->h.old = j->h.leaves;
}

static void flagsOut(struct Jit* j) {        // to the processor's state
	struct ArcArmCpu* const c = j->h.cpu;
	c->cpsr = (c->cpsr & 0x0FFFFFFF) | j->h.n << 31 | j->h.z << 30 | j->h.c << 29 | j->h.v << 28;
}

static void flagsIn(struct Jit* j) {
	uint32_t const f = j->h.cpu->cpsr;
	j->h.n = f >> 31, j->h.z = f >> 30 & 1, j->h.c = f >> 29 & 1, j->h.v = f >> 28 & 1;
}

void armHelpExecute(uint32_t none, const struct Op* o, uint32_t info) {
	struct Jit* const j = &jit;
	int64_t const began = clockAt(j, info);
	int64_t clock = began;
	(void) none;
	j->helped[2]++, j->executed[o->in.kind & 63]++;
	flagsOut(j);
	j->h.cpu->cpsr = o->in.thumb ? j->h.cpu->cpsr | PSR_T : j->h.cpu->cpsr & ~PSR_T;  // (compiled code may have come from the other kind)
	bool const simply = armExecute(&o->in, &clock);
	flagsIn(j);
	behind(j, began, clock - began, info);
	if (!simply || j->h.leaves) {
		j->h.leaves = j->h.whole = 1;
		j->h.room = (int32_t) (j->h.limit - clock);
	} else {
		j->h.room -= (int32_t) (clock - began - o->takes);  // (compiled code takes off the rest)
	}
}

// --- Waiting loops: the exact processor's ---

void armJitWaited(uint32_t key) {
	jit.idleRounds[key >> 1 & 63] = 0;
	jit.skips++;
}

// An event came while the program was at key: if that is in a loop time after time, it may only be waiting
static void nominate(struct Jit* j, uint32_t key) {
	uint32_t const pc = key & ~1u;
	for (unsigned n = 0; n < j->used; n++) {
		for (struct Block* b = j->in[n]; b; b = b->stretchNext) {
			uint32_t const to = b->backTo | (b->key & 1);
			if (!b->valid || b->careful || b->backTo == 1 || (b->key & 1) != (key & 1) || pc < b->backTo || pc > b->backAt || among(j->notIdle, to)) {
				continue;
			}
			if (j->round - b->hitRound > IDLE_WINDOW) {
				b->hits = 0;
			}
			b->hitRound = j->round;
			if (++b->hits >= IDLE_NOMINATE) {
				j->idle[to >> 1 & 63] = to;
				j->idleRounds[to >> 1 & 63] = 0;
				struct Block* const first = find(j, to);
				if (first) {
					removeBlock(j, first);
				}
				return;
			}
		}
	}
}

// --- Running ---

static void stopped(int signal);

static bool begin(struct Jit* j, struct ArcArm* p, const struct ArcArmBus* b) {
	if (!j->ready && !j->failed) {
		const char* const set = getenv("ARQCADE_JIT");
		const char* const small = getenv("ARQCADE_JITSMALL");  // to see code memory run out soon
		bool const tiny = small && *small == '1';
		j->stats = getenv("ARQCADE_JITSTATS") != NULL;
		if (j->stats) {
			signal(SIGTERM, stopped);
		}
		j->failed = (set && *set == '0') || !armBackendInit(j);
		j->stretchSize = tiny ? SMALL_STRETCH : STRETCH, j->stretches = tiny ? SMALL_STRETCHES : STRETCHES;
		j->ready = !j->failed;
	}
	if (!j->ready) {
		return false;
	}
	j->p = p, j->bus = b;
	j->h.cpu = &p->cpu, j->h.bus = b, j->h.lookup = j->lookup;
	for (unsigned n = 0; n < 64; n++) {
		j->idle[n] = j->notIdle[n] = 2;      // (nothing has this: Thumb's have bit 0 set, and ARM's never bit 1)
	}
	flush(j);
	j->remapped = false;
	armCode = j->map;
	return true;
}

static struct Block* wanted(struct Jit* j, uint32_t key) {
	struct Block* b = find(j, key);
	uint8_t* const seen = &j->seen[lookupAt(key)];
	if (!b && ++*seen >= COMPILE_AFTER) {
		*seen = COMPILE_AFTER;
		b = compile(j, key, false);
	}
	return b;
}

// What the exact processor has between two instructions
static void arrive(struct Jit* j) {
	struct ArcArmCpu* const c = j->h.cpu;
	bool const thumb = j->h.key & 1;
	uint32_t const pc = j->h.key & ~1u, width = thumb ? 2 : 4;
	flagsOut(j);
	c->cpsr = thumb ? c->cpsr | PSR_T : c->cpsr & ~PSR_T;
	c->r[15] = pc + width;
	c->prefetch[0] = j->h.old ? j->h.prefetch[0] : armOpcode(pc, thumb), c->prefetch[1] = j->h.old ? j->h.prefetch[1] : armOpcode(pc + width, thumb);
	c->fetchSeq = true;
	c->irqMasked = c->cpsr & PSR_I;
}

bool armJitRun(struct ArcArm* p, const struct ArcArmBus* bus, bool* ran) {
	struct Jit* const j = &jit;
	struct ArcArmCpu* const c = &p->cpu;
	bool const thumb = c->cpsr & PSR_T;
	uint32_t const width = thumb ? 2 : 4, pc = c->r[15] - width, key = pc | thumb;
	if (!armJitOn || pc & (thumb ? 1 : 3) || ((j->p != p || j->bus != bus) && !begin(j, p, bus))) {
		return false;
	}
	if (p->clock >= armLimit() || armDue() || c->irqMasked != ((c->cpsr & PSR_I) != 0) || p->control & INTERWORK_OFF) {
		return false;
	}
	if (j->remapped) {
		verify(j);
	}
	if (among(j->idle, key)) {
		unsigned const n = key >> 1 & 63;
		if (++j->idleRounds[n] > IDLE_GIVE_UP) {
			j->idle[n] = 2, j->notIdle[n] = key;  // it does something: compiled, as other loops are
		}
		return false;
	}
	const struct Lookup* const l = &j->lookup[lookupAt(key)];
	void* code = l->key == key ? l->code : NULL;
	if (!code) {
		struct Block* const b = wanted(j, key);
		if (!b) {
			j->refused++;
			return false;
		}
		setLookup(j, key, b->entry);
		code = b->entry;
	}
	if (c->prefetch[0] != armOpcode(pc, thumb) || c->prefetch[1] != armOpcode(pc + width, thumb)) {
		return false;                        // (the program changed behind its back)
	}
	j->round++;
	*ran = true;
	j->h.old = j->h.whole = 0;
	flagsIn(j);
	for (;;) {
		j->killed = false;
		j->h.limit = limitOf(p->clock);
		j->h.room = (int32_t) (j->h.limit - p->clock);
		j->h.link = 0;
		j->entries++;
		j->enter(j->map, code);
		p->clock = j->h.limit - j->h.room;
		if (!j->h.link) {
			break;
		}
		// A way on that isn't linked yet
		struct Link* const way = j->links[j->h.link - 1];
		j->exits[0]++;
		struct Block* const to = wanted(j, way->key);
		if (!to || j->killed) {
			break;                           // (the link may have gone)
		}
		if (!way->to) {
			way->to = to, way->next = to->incoming, to->incoming = way;
			armBackendLink(way->site, to->entry);
		}
		code = to->entry;
		if (p->clock >= armLimit()) {
			break;
		}
	}
	if (j->h.whole) {
		return true;
	}
	arrive(j);
	if (j->h.old || armDue()) {
		return true;
	}
	if (armLimit() - p->clock > MAX_INSTS * MOST) {
		return true;                         // nothing is due: a place without a block, which gets one or is run by the exact processor
	}
	if (++j->exits[1] % IDLE_SAMPLE == 0) {
		nominate(j, j->h.key);
	}
	if (p->clock >= armLimit()) {
		return true;
	}
	// Something is due inside of the block here, which has no careful copy yet
	struct Block* const b = find(j, j->h.key);
	if (b && !b->twin && ++b->fires >= CAREFUL_AFTER) {
		j->exits[2]++;
		j->pinned = b;
		struct Block* const twin = compile(j, j->h.key, true);
		j->pinned = NULL;
		if (twin) {
			b->twin = twin, twin->twin = b;
			armBackendLink(b->late, twin->entry);
			return true;                     // to go into it
		}
	}
	j->exits[3]++;
	return false;
}

static __attribute__((destructor)) void report(void) {
	const struct Jit* const j = &jit;
	if (!j->stats) {
		return;
	}
#define N(field) (unsigned long long) j->field
	fprintf(stderr, "jit: compiled %llu careful %llu back %llu gone %llu stretches emptied %llu flushed %llu; entered %llu, left unlinked %llu, for what is due %llu, for a careful copy"
		" %llu, inside %llu; loops passed over %llu, writes %llu, no block %llu; calls: loads %llu stores %llu the exact processor %llu\n", N(compiled), N(carefuls), N(revived),
		N(kills), N(reclaims), N(flushes), N(entries), N(exits[0]), N(exits[1]), N(exits[2]), N(exits[3]), N(skips), N(writes), N(refused), N(helped[0]), N(helped[1]), N(helped[2]));
#undef N
	fprintf(stderr, "jit: by the exact processor, by kind:");
	for (unsigned n = 0; n < 64; n++) {
		if (j->executed[n]) {
			fprintf(stderr, " %u:%llu", n, (unsigned long long) j->executed[n]);
		}
	}
	fprintf(stderr, "\njit: loops that wait:");
	for (unsigned n = 0; n < 64; n++) {
		if (j->idle[n] != 2) {
			fprintf(stderr, " %X", j->idle[n]);
		}
	}
	fprintf(stderr, "\n");
}

static void stopped(int signal) {
	(void) signal;
	report();
	_exit(99);
}

#endif
